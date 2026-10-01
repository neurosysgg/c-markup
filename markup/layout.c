#include "markup/css.h"
#include "markup/markup_internal.h"

#include "ctui.h"

#include <stdlib.h>
#include <string.h>

/* The model at a width: every block becomes lines of runs. A container
 * lays its children out at its own width less what it draws beside them
 * (a quote's bar, an item's marker), then puts that before each line; a
 * table lays each cell out at its column's width and zips them. So each
 * block only knows its own width, however deep it sits. */

typedef struct {
  CTUI_WM_BUF text;
  CTUI_WM_MARKUP_RUN *runs;
  size_t nruns, runs_cap;
  CTUI_WM_MARKUP_LINE *lines;
  int nlines, lines_cap;
} OUT;

typedef struct {
  const CTUI_WM_MARKUP *m;
} L;

static void out_free(OUT *o) {
  free(o->text.s);
  free(o->runs);
  free(o->lines);
  memset(o, 0, sizeof *o);
}

static void line_new(OUT *o, int fill) {
  if (o->nlines == o->lines_cap) {
    int cap = o->lines_cap ? o->lines_cap * 2 : 32;
    CTUI_WM_MARKUP_LINE *l = realloc(o->lines, (size_t)cap * sizeof *l);
    if (l == NULL) {
      return;
    }
    o->lines = l;
    o->lines_cap = cap;
  }
  o->lines[o->nlines++] =
      (CTUI_WM_MARKUP_LINE){.run = (uint32_t)o->nruns, .fill = (uint8_t)fill};
}

/* a run of the model's span (its index; -1 = the layout's own marks) */
static void run_span(OUT *o, const char *s, size_t n, int role, int attr,
                     int hue, int link, int32_t span) {
  if (n == 0) {
    return;
  }
  if (o->nlines == 0) {
    line_new(o, 0);
    if (o->nlines == 0) {
      return;
    }
  }
  CTUI_WM_MARKUP_LINE *line = &o->lines[o->nlines - 1];
  CTUI_WM_MARKUP_RUN *last = line->nrun ? &o->runs[o->nruns - 1] : NULL;
  ctui_wm_buf_add(&o->text, s, n);
  if (last && last->role == role && last->attr == attr && last->hue == hue &&
      last->link == link && last->off + last->len == o->text.len - n) {
    last->len += (uint32_t)n;
    if (span >= 0) {
      last->span = span;
    }
    return;
  }
  if (o->nruns == o->runs_cap) {
    size_t cap = o->runs_cap ? o->runs_cap * 2 : 64;
    CTUI_WM_MARKUP_RUN *r = realloc(o->runs, cap * sizeof *r);
    if (r == NULL) {
      return;
    }
    o->runs = r;
    o->runs_cap = cap;
  }
  o->runs[o->nruns++] = (CTUI_WM_MARKUP_RUN){
      .off = (uint32_t)(o->text.len - n),
      .len = (uint32_t)n,
      .role = (uint8_t)role,
      .attr = (uint8_t)attr,
      .hue = (uint8_t)hue,
      .link = (int16_t)link,
      .span = span,
  };
  line->nrun++;
}

static void run_add(OUT *o, const char *s, size_t n, int role, int attr,
                    int link) {
  run_span(o, s, n, role, attr, 0, link, -1);
}

static void repeat(OUT *o, const char *s, int times, int role) {
  for (int i = 0; i < times; i++) {
    run_add(o, s, strlen(s), role, 0, -1);
  }
}

/* src's line li appended to dst's last line */
static void copy_line(OUT *dst, const OUT *src, int li) {
  const CTUI_WM_MARKUP_LINE *l = &src->lines[li];
  for (uint32_t r = l->run; r < l->run + l->nrun; r++) {
    const CTUI_WM_MARKUP_RUN *x = &src->runs[r];
    run_span(dst, src->text.s + x->off, x->len, x->role, x->attr, x->hue,
             x->link, x->span);
  }
  if (dst->nlines && l->fill) {
    dst->lines[dst->nlines - 1].fill = l->fill;
  }
}

/* the width a table lays its cells out at to see how wide they are */
#define MEASURE (1 << 14)

static int width_n(const char *s, size_t n) {
  int w = 0;
  size_t i = 0;
  while (i < n) {
    int cw;
    size_t k = ctui_utf8_cluster(s + i, n - i, NULL, &cw);
    if (k == 0) {
      break;
    }
    w += cw;
    i += k;
  }
  return w;
}

static int line_width(const OUT *o, int li) {
  const CTUI_WM_MARKUP_LINE *l = &o->lines[li];
  int w = 0;
  for (uint32_t r = l->run; r < l->run + l->nrun; r++) {
    w += width_n(o->text.s + o->runs[r].off, o->runs[r].len);
  }
  return w;
}

static int empty(const L *L, const MU_NODE *n) {
  switch (n->type) {
  case MU_PARA:
  case MU_HEADING:
    for (int i = n->sp; i < n->sp + n->nsp; i++) {
      if (L->m->spans[i].len) {
        return 0; /* breaks alone draw nothing */
      }
    }
    return 1;
  case MU_CODE:
  case MU_HR:
  case MU_ITEM:
    return 0;
  default:
    for (int i = 0; i < n->nkids; i++) {
      if (!empty(L, n->kids[i])) {
        return 0;
      }
    }
    return 1;
  }
}

/* --- paragraphs: spans word-wrapped --- */

typedef struct {
  const MU_SPAN *sp;
  const char *s; /* in the document's text */
  size_t n;
  int w;
} SEG;

typedef struct {
  const MU_SPAN *spans; /* the model's, for a segment's index */
  OUT *o;
  int width, col;
  const MU_SPAN *space; /* a space seen since the last word, its style */
  SEG *seg;
  int nseg, seg_cap, word_w;
} WRAP;

static void seg_emit(WRAP *w, const SEG *g) {
  int32_t span = (int32_t)(g->sp - w->spans);
  if (w->col + g->w <= w->width) {
    run_span(w->o, g->s, g->n, g->sp->role, g->sp->attr, g->sp->hue,
             g->sp->link, span);
    w->col += g->w;
    return;
  }
  /* longer than what's left: cut by clusters */
  size_t i = 0;
  while (i < g->n) {
    int cw;
    size_t k = ctui_utf8_cluster(g->s + i, g->n - i, NULL, &cw);
    if (k == 0) {
      break;
    }
    if (w->col + cw > w->width && w->col > 0) {
      line_new(w->o, 0);
      w->col = 0;
    }
    run_span(w->o, g->s + i, k, g->sp->role, g->sp->attr, g->sp->hue,
             g->sp->link, span);
    w->col += cw;
    i += k;
  }
}

static void word_flush(WRAP *w) {
  if (w->nseg == 0) {
    return;
  }
  if (w->col > 0) {
    int sp = w->space != NULL;
    if (w->col + sp + w->word_w <= w->width) {
      if (sp) {
        run_span(w->o, " ", 1, w->space->role, w->space->attr, w->space->hue,
                 w->space->link, (int32_t)(w->space - w->spans));
        w->col++;
      }
    } else if (sp || w->word_w <= w->width) {
      line_new(w->o, 0);
      w->col = 0;
    }
  }
  for (int i = 0; i < w->nseg; i++) {
    seg_emit(w, &w->seg[i]);
  }
  w->nseg = 0;
  w->word_w = 0;
  w->space = NULL;
}

static void seg_add(WRAP *w, const MU_SPAN *sp, const char *s, size_t n,
                    int cw) {
  if (w->nseg && w->seg[w->nseg - 1].sp == sp &&
      w->seg[w->nseg - 1].s + w->seg[w->nseg - 1].n == s) {
    w->seg[w->nseg - 1].n += n;
    w->seg[w->nseg - 1].w += cw;
  } else {
    if (w->nseg == w->seg_cap) {
      int cap = w->seg_cap ? w->seg_cap * 2 : 16;
      SEG *g = realloc(w->seg, (size_t)cap * sizeof *g);
      if (g == NULL) {
        return;
      }
      w->seg = g;
      w->seg_cap = cap;
    }
    w->seg[w->nseg++] = (SEG){sp, s, n, cw};
  }
  w->word_w += cw;
}

/* breaks at a leaf's start and end draw nothing, and more than two in a
 * row one empty line (as in a browser: HTML mail and READMEs pile up
 * <br>s around their blocks) */
static void wrap(const L *L, OUT *o, const MU_NODE *n, int width) {
  WRAP w = {.spans = L->m->spans, .o = o, .width = width};
  line_new(o, 0);
  int first = o->nlines - 1;
  for (int i = n->sp; i < n->sp + n->nsp; i++) {
    const MU_SPAN *sp = &L->m->spans[i];
    if (sp->brk) {
      word_flush(&w);
      int cur_empty = o->lines[o->nlines - 1].nrun == 0;
      if ((cur_empty && o->nlines - 1 == first) ||
          (cur_empty && o->nlines - 2 >= first &&
           o->lines[o->nlines - 2].nrun == 0)) {
        continue;
      }
      line_new(o, 0);
      w.col = 0;
      w.space = NULL;
      continue;
    }
    const char *s = L->m->text.s + sp->off;
    size_t k = 0;
    while (k < sp->len) {
      int cw;
      size_t c = ctui_utf8_cluster(s + k, sp->len - k, NULL, &cw);
      if (c == 0) {
        break;
      }
      /* a code span's spaces are its own: no break there */
      if (s[k] == ' ' && sp->role != CTUI_WM_MARKUP_CODE) {
        word_flush(&w);
        if (w.col > 0) {
          w.space = sp;
        }
      } else {
        seg_add(&w, sp, s + k, c, cw);
      }
      k += c;
    }
  }
  word_flush(&w);
  free(w.seg);
  while (o->nlines - 1 > first && o->lines[o->nlines - 1].nrun == 0) {
    o->nlines--;
  }
}

/* --- blocks --- */

static void blocks(const L *L, OUT *o, const MU_NODE *n, int width, int tight);
static void block(const L *L, OUT *o, const MU_NODE *n, int width);

/* sub's lines, each after first (the first) or rest; an empty one after
 * blank, so no line ends in white space */
static void prefixed(OUT *o, const OUT *sub, const char *first,
                     const char *rest, const char *blank, int role) {
  for (int i = 0; i < sub->nlines; i++) {
    line_new(o, 0);
    const char *p = i == 0 ? first : sub->lines[i].nrun ? rest : blank;
    run_add(o, p, strlen(p), role, 0, -1);
    copy_line(o, sub, i);
  }
}

static void code(OUT *o, const MU_NODE *n, int width) {
  const char *s = n->text.s ? n->text.s : "";
  size_t len = n->text.s ? n->text.len : 0;
  size_t skip = 0; /* bytes of n->text before s (for its hues) */
  if (len && s[0] == '\n' && !n->fence) {
    s++; /* <pre>'s first line break isn't its */
    len--;
    skip = 1;
  }
  while (len && (s[len - 1] == '\n' || s[len - 1] == ' ')) {
    len--;
  }
  int room = width > 2 ? width - 1 : 1;
  if (n->info[0]) {
    line_new(o, CTUI_WM_MARKUP_CODE);
    run_add(o, " ", 1, CTUI_WM_MARKUP_CODE, 0, -1);
    run_add(o, n->info, strlen(n->info), CTUI_WM_MARKUP_DIM, 0, -1);
  }
  size_t i = 0;
  do {
    const char *nl = memchr(s + i, '\n', len - i);
    size_t e = nl ? (size_t)(nl - s) : len;
    line_new(o, CTUI_WM_MARKUP_CODE);
    run_add(o, " ", 1, CTUI_WM_MARKUP_CODE, 0, -1);
    int col = 0;
    while (i < e) {
      int cw;
      size_t k = ctui_utf8_cluster(s + i, e - i, NULL, &cw);
      if (k == 0) {
        break;
      }
      if (col + cw > room && col > 0) {
        line_new(o, CTUI_WM_MARKUP_CODE);
        run_add(o, " ", 1, CTUI_WM_MARKUP_CODE, 0, -1);
        col = 0;
      }
      size_t at = skip + i;
      int hue = at < n->hues.len ? (unsigned char)n->hues.s[at] : 0;
      run_span(o, s + i, k, CTUI_WM_MARKUP_CODE, 0, hue, -1, -1);
      col += cw;
      i += k;
    }
    i = e + 1;
  } while (i <= len);
}

static int list_depth(const MU_NODE *n) {
  int d = 0;
  for (n = n->parent; n; n = n->parent) {
    d += n->type == MU_LIST;
  }
  return d;
}

/* v as a roman numeral (1..3999; else in digits) into out */
static void roman(long v, int upper, char *out, size_t cap) {
  static const struct {
    int v;
    const char *s;
  } r[] = {{1000, "m"}, {900, "cm"}, {500, "d"}, {400, "cd"}, {100, "c"},
           {90, "xc"},  {50, "l"},   {40, "xl"}, {10, "x"},   {9, "ix"},
           {5, "v"},    {4, "iv"},   {1, "i"}};
  if (v < 1 || v > 3999) {
    snprintf(out, cap, "%ld", v);
    return;
  }
  size_t n = 0;
  out[0] = '\0';
  for (size_t i = 0; i < sizeof r / sizeof *r; i++) {
    while (v >= r[i].v && n + 3 < cap) {
      for (const char *c = r[i].s; *c; c++) {
        out[n++] = upper ? (char)(*c - 'a' + 'A') : *c;
      }
      v -= r[i].v;
    }
  }
  out[n] = '\0';
}

/* item i's marker (without the padding), its role in *role */
static void marker(const MU_NODE *n, const MU_NODE *item, int i, int digits,
                   char *mark, size_t cap, int *role) {
  static const char *const bullets[] = {"• ", "◦ ", "▪ "};
  *role = CTUI_WM_MARKUP_MARK;
  long v = n->start + i;
  if (item->type != MU_ITEM) {
    mark[0] = '\0';
  } else if (item->task >= 0) {
    snprintf(mark, cap, "%s ", item->task ? "☑" : "☐");
    *role = item->task ? CTUI_WM_MARKUP_TIP : CTUI_WM_MARKUP_MARK;
  } else if (item->mark) {
    char num[32];
    switch (item->mark - 1) {
    case CTUI_WM_CSS_LIST_NONE:
      mark[0] = '\0';
      return;
    case CTUI_WM_CSS_LIST_DISC:
      snprintf(mark, cap, "%s", bullets[0]);
      return;
    case CTUI_WM_CSS_LIST_CIRCLE:
      snprintf(mark, cap, "%s", bullets[1]);
      return;
    case CTUI_WM_CSS_LIST_SQUARE:
      snprintf(mark, cap, "%s", bullets[2]);
      return;
    case CTUI_WM_CSS_LIST_LOWER_ALPHA:
    case CTUI_WM_CSS_LIST_UPPER_ALPHA: {
      char a = item->mark - 1 == CTUI_WM_CSS_LIST_LOWER_ALPHA ? 'a' : 'A';
      size_t k = 0;
      char rev[16];
      for (long x = v > 0 ? v : 1; x > 0 && k < sizeof rev; x = (x - 1) / 26) {
        rev[k++] = (char)(a + (x - 1) % 26);
      }
      for (size_t j = 0; j < k; j++) {
        num[j] = rev[k - 1 - j];
      }
      num[k] = '\0';
      snprintf(mark, cap, "%s. ", num);
      return;
    }
    case CTUI_WM_CSS_LIST_LOWER_ROMAN:
    case CTUI_WM_CSS_LIST_UPPER_ROMAN:
      roman(v, item->mark - 1 == CTUI_WM_CSS_LIST_UPPER_ROMAN, num, sizeof num);
      snprintf(mark, cap, "%s. ", num);
      return;
    default:
      snprintf(mark, cap, "%*ld. ", digits, v);
      return;
    }
  } else if (n->ordered) {
    snprintf(mark, cap, "%*ld. ", digits, v);
  } else {
    snprintf(mark, cap, "%s", bullets[list_depth(n) % 3]);
  }
}

static void list(const L *L, OUT *o, const MU_NODE *n, int width) {
  long last = n->start + n->nkids - 1;
  int digits = 1;
  for (long v = last > 0 ? last : 1; v >= 10; v /= 10) {
    digits++;
  }
  /* the markers' column: the widest one's */
  int mw = 0;
  for (int i = 0; i < n->nkids; i++) {
    char mark[48];
    int role;
    marker(n, n->kids[i], i, digits, mark, sizeof mark, &role);
    int w = width_n(mark, strlen(mark));
    mw = w > mw ? w : mw;
  }
  if (mw == 0 && (n->nkids == 0 || n->kids[0]->mark == 0)) {
    mw = n->ordered ? digits + 2 : 2;
  }
  if (mw >= width) {
    mw = width > 1 ? width - 1 : 0;
  }
  for (int i = 0; i < n->nkids; i++) {
    const MU_NODE *item = n->kids[i];
    if (i > 0 && n->loose) {
      line_new(o, 0);
    }
    OUT sub = {0};
    if (item->type == MU_ITEM) {
      blocks(L, &sub, item, width - mw, !n->loose);
    } else {
      /* HTML's <ul><ul>: a list right in a list, under no marker */
      block(L, &sub, item, width - mw);
    }
    if (sub.nlines == 0) {
      line_new(&sub, 0);
    }
    /* the marker padded to mw (cut to it when there's no room) */
    char mark[48], pad[32];
    int role;
    marker(n, item, i, digits, mark, sizeof mark, &role);
    int w = width_n(mark, strlen(mark));
    snprintf(pad, sizeof pad, "%*s", mw, "");
    if (w > mw) {
      snprintf(mark, sizeof mark, "%s", pad);
    } else {
      size_t len = strlen(mark);
      snprintf(mark + len, sizeof mark - len, "%*s", mw - w, "");
    }
    prefixed(o, &sub, mark, pad, "", role);
    out_free(&sub);
  }
}

static void quote(const L *L, OUT *o, const MU_NODE *n, int width) {
  static const char *const labels[] = {"Note", "Tip", "Important", "Warning",
                                       "Caution"};
  int role = n->alert   ? n->alert
             : n->level ? CTUI_WM_MARKUP_QUOTE1 + (n->level - 1) % 3
                        : CTUI_WM_MARKUP_MARK;
  OUT sub = {0};
  if (n->alert) {
    const char *label = labels[n->alert - CTUI_WM_MARKUP_NOTE];
    line_new(&sub, 0);
    run_add(&sub, label, strlen(label), role, CTUI_ATTR_BOLD, -1);
    if (n->nkids) {
      line_new(&sub, 0);
    }
  }
  blocks(L, &sub, n, width > 3 ? width - 2 : 1, 0);
  prefixed(o, &sub, "▎ ", "▎ ", "▎", role);
  out_free(&sub);
}

static int has_table(const MU_NODE *n) {
  for (int i = 0; i < n->nkids; i++) {
    if (n->kids[i]->type == MU_TABLE || has_table(n->kids[i])) {
      return 1;
    }
  }
  return 0;
}

/* a table used for layout (one column, tables in cells: mail) or too
 * narrow to draw: its cells one after another */
static void table_flat(const L *L, OUT *o, const MU_NODE *n, int width) {
  int first = 1;
  for (int r = 0; r < n->nkids; r++) {
    const MU_NODE *row = n->kids[r];
    for (int c = 0; c < row->nkids; c++) {
      if (empty(L, row->kids[c])) {
        continue;
      }
      if (!first) {
        line_new(o, 0);
      }
      first = 0;
      blocks(L, o, row->kids[c], width, 0);
    }
  }
}

static void border(OUT *o, const int *w, int ncols, const char *l,
                   const char *mid, const char *r) {
  line_new(o, 0);
  run_add(o, l, strlen(l), CTUI_WM_MARKUP_MARK, 0, -1);
  for (int c = 0; c < ncols; c++) {
    repeat(o, "─", w[c] + 2, CTUI_WM_MARKUP_MARK);
    const char *j = c + 1 < ncols ? mid : r;
    run_add(o, j, strlen(j), CTUI_WM_MARKUP_MARK, 0, -1);
  }
}

static void table(const L *L, OUT *o, const MU_NODE *n, int width) {
  int ncols = 0;
  for (int r = 0; r < n->nkids; r++) {
    if (n->kids[r]->nkids > ncols) {
      ncols = n->kids[r]->nkids;
    }
  }
  if (ncols == 0) {
    return;
  }
  int avail = width - (ncols + 1) - 2 * ncols;
  if (ncols == 1 || ncols > MU_MAX_COLS || has_table(n) || avail < ncols * 3) {
    table_flat(L, o, n, width);
    return;
  }
  /* each column's natural width: its widest cell laid out unwrapped */
  int nat[MU_MAX_COLS] = {0}, w[MU_MAX_COLS];
  for (int r = 0; r < n->nkids; r++) {
    const MU_NODE *row = n->kids[r];
    for (int c = 0; c < row->nkids; c++) {
      OUT sub = {0};
      blocks(L, &sub, row->kids[c], MEASURE, 0);
      for (int i = 0; i < sub.nlines; i++) {
        int lw = line_width(&sub, i);
        nat[c] = lw > nat[c] ? lw : nat[c];
      }
      out_free(&sub);
    }
  }
  /* too wide: the narrow columns keep theirs, the rest share what's left
   * evenly (water filling) */
  int sum = 0;
  for (int c = 0; c < ncols; c++) {
    nat[c] = nat[c] < 1 ? 1 : nat[c];
    sum += nat[c];
    w[c] = nat[c];
  }
  if (sum > avail) {
    int left = avail, open = ncols;
    int done[MU_MAX_COLS] = {0};
    for (int changed = 1; changed && open > 0;) {
      changed = 0;
      int fair = left / open;
      for (int c = 0; c < ncols; c++) {
        if (!done[c] && nat[c] <= fair) {
          done[c] = 1;
          left -= nat[c];
          open--;
          changed = 1;
        }
      }
    }
    int extra = open ? left % open : 0;
    for (int c = 0; c < ncols; c++) {
      if (!done[c]) {
        w[c] = left / open + (extra-- > 0);
        w[c] = w[c] < 1 ? 1 : w[c];
      }
    }
  }
  border(o, w, ncols, "┌", "┬", "┐");
  for (int r = 0; r < n->nkids; r++) {
    const MU_NODE *row = n->kids[r];
    OUT cells[MU_MAX_COLS];
    memset(cells, 0, sizeof(OUT) * (size_t)ncols);
    int h = 1;
    for (int c = 0; c < row->nkids; c++) {
      blocks(L, &cells[c], row->kids[c], w[c], 0);
      h = cells[c].nlines > h ? cells[c].nlines : h;
    }
    for (int li = 0; li < h; li++) {
      line_new(o, 0);
      run_add(o, "│", strlen("│"), CTUI_WM_MARKUP_MARK, 0, -1);
      for (int c = 0; c < ncols; c++) {
        int lw = li < cells[c].nlines ? line_width(&cells[c], li) : 0;
        int gap = w[c] - lw > 0 ? w[c] - lw : 0;
        int align = n->align[c];
        int before = align == MU_ALIGN_RIGHT    ? gap
                     : align == MU_ALIGN_CENTER ? gap / 2
                                                : 0;
        repeat(o, " ", 1 + before, CTUI_WM_MARKUP_TEXT);
        if (li < cells[c].nlines) {
          copy_line(o, &cells[c], li);
          o->lines[o->nlines - 1].fill = 0;
        }
        repeat(o, " ", gap - before + 1, CTUI_WM_MARKUP_TEXT);
        run_add(o, "│", strlen("│"), CTUI_WM_MARKUP_MARK, 0, -1);
      }
    }
    for (int c = 0; c < ncols; c++) {
      out_free(&cells[c]);
    }
    if (row->header && r + 1 < n->nkids) {
      border(o, w, ncols, "├", "┼", "┤");
    }
  }
  border(o, w, ncols, "└", "┴", "┘");
}

/* a paragraph wrapped, each line centred or put right (text-align); not
 * while a table measures its cells */
static void aligned(const L *L, OUT *o, const MU_NODE *n, int width) {
  if ((n->talign != MU_ALIGN_CENTER && n->talign != MU_ALIGN_RIGHT) ||
      width >= MEASURE) {
    wrap(L, o, n, width);
    return;
  }
  OUT sub = {0};
  wrap(L, &sub, n, width);
  for (int i = 0; i < sub.nlines; i++) {
    int pad = width - line_width(&sub, i);
    pad = n->talign == MU_ALIGN_CENTER ? pad / 2 : pad;
    line_new(o, 0);
    for (; pad > 0; pad--) {
      run_add(o, " ", 1, CTUI_WM_MARKUP_TEXT, 0, -1);
    }
    copy_line(o, &sub, i);
  }
  out_free(&sub);
}

static void block(const L *L, OUT *o, const MU_NODE *n, int width) {
  switch (n->type) {
  case MU_PARA:
    aligned(L, o, n, width);
    break;
  case MU_HEADING:
    aligned(L, o, n, width);
    if (n->level <= 2) {
      line_new(o, 0);
      repeat(o, n->level == 1 ? "━" : "─", width,
             n->level == 1 ? CTUI_WM_MARKUP_HEADING : CTUI_WM_MARKUP_DIM);
    }
    break;
  case MU_CODE:
    code(o, n, width);
    break;
  case MU_HR:
    line_new(o, 0);
    repeat(o, "─", width, CTUI_WM_MARKUP_DIM);
    break;
  case MU_QUOTE:
    quote(L, o, n, width);
    break;
  case MU_LIST:
    list(L, o, n, width);
    break;
  case MU_TABLE:
    table(L, o, n, width);
    break;
  default: /* a div, an item or cell reached directly, a row */
    blocks(L, o, n, width, 0);
    break;
  }
}

/* n's children one after another, a blank line between (none in a tight
 * list's item); a div's children count as n's own */
static void kids(const L *L, OUT *o, const MU_NODE *n, int width, int tight,
                 int *first) {
  for (int i = 0; i < n->nkids; i++) {
    const MU_NODE *k = n->kids[i];
    if (empty(L, k)) {
      continue;
    }
    if (k->type == MU_DIV) {
      kids(L, o, k, width, tight, first);
      continue;
    }
    if (!*first && !tight) {
      line_new(o, 0);
    }
    *first = 0;
    block(L, o, k, width);
  }
}

static void blocks(const L *L, OUT *o, const MU_NODE *n, int width, int tight) {
  int first = 1;
  kids(L, o, n, width < 1 ? 1 : width, tight, &first);
}

void ctui_wm_markup_lines_free(CTUI_WM_MARKUP_LINES *l) {
  free(l->text);
  free(l->runs);
  free(l->lines);
  free(l->link_line);
  free(l->anchor_line);
  free(l->line_span);
  memset(l, 0, sizeof *l);
}

/* each line's highest span so far (a table's cells interleave spans on
 * a line, so the running highest): what anchors and elements find their
 * lines by */
static int32_t *line_spans(const OUT *o) {
  int32_t *top = malloc(sizeof(int32_t) * (size_t)(o->nlines ? o->nlines : 1));
  if (!top) {
    return NULL;
  }
  int32_t hi = -1;
  for (int li = 0; li < o->nlines; li++) {
    const CTUI_WM_MARKUP_LINE *l = &o->lines[li];
    for (uint32_t r = l->run; r < l->run + l->nrun; r++) {
      if (o->runs[r].span > hi) {
        hi = o->runs[r].span;
      }
    }
    top[li] = hi;
  }
  return top;
}

/* the first line whose runs reach span (the last line if none do) */
static int span_line(const int32_t *top, int nlines, int32_t span) {
  int lo = 0, up = nlines;
  while (lo < up) {
    int mid = lo + (up - lo) / 2;
    if (top[mid] >= span) {
      up = mid;
    } else {
      lo = mid + 1;
    }
  }
  return lo < nlines ? lo : nlines - 1;
}

static int *anchor_lines(const CTUI_WM_MARKUP *m, const OUT *o,
                         const int32_t *top) {
  int *al = malloc(sizeof(int) * (size_t)(m->nanchors ? m->nanchors : 1));
  if (!al) {
    return NULL;
  }
  for (int a = 0; a < m->nanchors; a++) {
    al[a] = span_line(top, o->nlines, m->anchor_span[a]);
  }
  return al;
}

int ctui_wm_markup_hue_role(int hue) {
  return hue == CTUI_WM_CSS_HUE_DIM ? CTUI_WM_MARKUP_DIM
         : hue >= CTUI_WM_CSS_HUE_RED && hue <= CTUI_WM_CSS_HUE_MAGENTA
             ? CTUI_WM_MARKUP_RED + hue - CTUI_WM_CSS_HUE_RED
             : CTUI_WM_MARKUP_TEXT;
}

const CTUI_WM_DOM *ctui_wm_markup_dom(const CTUI_WM_MARKUP *m) {
  return m ? m->dom : NULL;
}

int ctui_wm_markup_node_spans(const CTUI_WM_MARKUP *m, int node, int *from,
                              int *to) {
  if (!m || !m->dom || !m->dom_span || node < 0 || node >= m->dom->nnodes) {
    return 0;
  }
  *from = m->dom_span[node * 2];
  *to = m->dom_span[node * 2 + 1];
  return *from >= 0 && *to > *from;
}

int ctui_wm_markup_node_lines(const CTUI_WM_MARKUP *m,
                              const CTUI_WM_MARKUP_LINES *l, int node,
                              int *first, int *last) {
  int from, to;
  if (!ctui_wm_markup_node_spans(m, node, &from, &to) || l->nlines == 0 ||
      !l->line_span) {
    return 0;
  }
  *first = span_line(l->line_span, l->nlines, from);
  *last = span_line(l->line_span, l->nlines, to - 1);
  return 1;
}

static int hexval(char c) {
  return c >= '0' && c <= '9'   ? c - '0'
         : c >= 'a' && c <= 'f' ? c - 'a' + 10
         : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                : -1;
}

int ctui_wm_markup_anchor_line(const CTUI_WM_MARKUP_LINES *l, const char *id) {
  char want[600];
  size_t n = 0;
  for (size_t i = 0; id[i] && n + 1 < sizeof want; i++) {
    int h1, h2;
    if (id[i] == '%' && (h1 = hexval(id[i + 1])) >= 0 &&
        (h2 = hexval(id[i + 2])) >= 0) {
      want[n++] = (char)(h1 * 16 + h2);
      i += 2;
    } else {
      want[n++] = id[i];
    }
  }
  want[n] = '\0';
  static const char gh[] = "user-content-";
  for (int pass = 0; pass < 2; pass++) {
    for (int a = 0; a < l->nanchors; a++) {
      const char *x = l->anchors[a];
      if (pass && !strncmp(x, gh, sizeof gh - 1)) {
        x += sizeof gh - 1;
      } else if (pass) {
        continue;
      }
      if (!strcmp(x, want)) {
        return l->anchor_line[a];
      }
    }
  }
  return -1;
}

int ctui_wm_markup_layout(const CTUI_WM_MARKUP *m, int width,
                          CTUI_WM_MARKUP_LINES *out) {
  ctui_wm_markup_lines_free(out);
  L L = {.m = m};
  OUT o = {0};
  ctui_wm_buf_add(&o.text, "", 0);
  blocks(&L, &o, m->root, width, 0);
  int *link_line = malloc(sizeof(int) * (size_t)(m->nlinks ? m->nlinks : 1));
  int32_t *line_span = line_spans(&o);
  int *anchor_line = line_span ? anchor_lines(m, &o, line_span) : NULL;
  if (o.text.s == NULL || link_line == NULL || anchor_line == NULL) {
    free(link_line);
    free(anchor_line);
    free(line_span);
    out_free(&o);
    return -1;
  }
  for (int i = 0; i < m->nlinks; i++) {
    link_line[i] = -1;
  }
  for (int li = o.nlines - 1; li >= 0; li--) {
    const CTUI_WM_MARKUP_LINE *l = &o.lines[li];
    for (uint32_t r = l->run; r < l->run + l->nrun; r++) {
      if (o.runs[r].link >= 0) {
        link_line[o.runs[r].link] = li;
      }
    }
  }
  *out = (CTUI_WM_MARKUP_LINES){
      .text = o.text.s,
      .runs = o.runs,
      .nruns = o.nruns,
      .lines = o.lines,
      .nlines = o.nlines,
      .links = (const char *const *)m->links,
      .link_line = link_line,
      .nlinks = m->nlinks,
      .anchors = (const char *const *)m->anchors,
      .anchor_line = anchor_line,
      .nanchors = m->nanchors,
      .line_span = line_span,
      .width = width,
  };
  ctui_logf(E_DBG,
            "[CTUI_WM:MARKUP] - laid out at %d: %d lines, %zu runs @ tick %d\n",
            width, o.nlines, o.nruns, ctui_tick_advance());
  return 0;
}
