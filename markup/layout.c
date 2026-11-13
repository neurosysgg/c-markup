#include "markup/css.h"
#include "markup/layout_internal.h"

#include "ctui.h"

#include <stdlib.h>
#include <string.h>

/* The model at a width: every block becomes lines of runs. A container
 * lays its children out at its own width less what it draws beside them
 * (a quote's bar, an item's marker, a CSS box's padding and borders),
 * then puts that before each line; a table lays each cell out at its
 * column's width and zips them (layout_table.c), and so does a flex row
 * its items. So each block only knows its own width, however deep it
 * sits. */

void ctui_wm_markup_out_free(MU_OUT *o) {
  free(o->text.s);
  free(o->runs);
  free(o->lines);
  free(o->frames);
  memset(o, 0, sizeof *o);
}

void ctui_wm_markup_frame(MU_OUT *o, int first, int last, int col, int cols,
                          int style, int sides, int px, int flush) {
  if (cols < 1 || first < 0 || last < first || col < 0) {
    return;
  }
  if (o->nframes == o->frames_cap) {
    int cap = o->frames_cap ? o->frames_cap * 2 : 8;
    CTUI_WM_MARKUP_FRAME *f = realloc(o->frames, (size_t)cap * sizeof *f);
    if (f == NULL) {
      return;
    }
    o->frames = f;
    o->frames_cap = cap;
  }
  o->frames[o->nframes++] = (CTUI_WM_MARKUP_FRAME){
      .first = first,
      .last = last,
      .col = (int16_t)(col > INT16_MAX ? INT16_MAX : col),
      .cols = (int16_t)(cols > INT16_MAX ? INT16_MAX : cols),
      .style = (uint8_t)style,
      .sides = (uint8_t)sides,
      .px = (uint8_t)(px < 1   ? 1
                      : px > 2 ? 2
                               : px),
      .flush = (uint8_t)flush,
  };
}

void ctui_wm_markup_frames_in(MU_OUT *o, int from) {
  for (int i = from < 0 ? 0 : from; i < o->nframes; i++) {
    if (o->frames[i].depth < 32) {
      o->frames[i].depth++;
    }
  }
}

/* a total order: qsort isn't stable (musl's is smoothsort), so ties --
 * the cells of one table row -- go by column, as they were made */
int ctui_wm_markup_frame_cmp(const void *a, const void *b) {
  const CTUI_WM_MARKUP_FRAME *x = a, *y = b;
  int k[][2] = {{x->first, y->first}, {x->depth, y->depth},
                {x->col, y->col},     {x->last, y->last},
                {x->cols, y->cols},   {x->style, y->style}};
  for (size_t i = 0; i < sizeof k / sizeof *k; i++) {
    if (k[i][0] != k[i][1]) {
      return (k[i][0] > k[i][1]) - (k[i][0] < k[i][1]);
    }
  }
  return 0;
}

/* src's frames starting on line li put where it lands: dst's last line,
 * from column col */
static void frames_move(MU_OUT *dst, MU_OUT *src, int li, int col) {
  if (!src->fsorted) {
    qsort(src->frames, (size_t)src->nframes, sizeof *src->frames,
          ctui_wm_markup_frame_cmp);
    src->fsorted = 1;
    src->fnext = 0;
  }
  while (src->fnext < src->nframes && src->frames[src->fnext].first < li) {
    src->fnext++; /* its line wasn't copied: dropped */
  }
  for (; src->fnext < src->nframes && src->frames[src->fnext].first == li;
       src->fnext++) {
    const CTUI_WM_MARKUP_FRAME *f = &src->frames[src->fnext];
    int at = dst->nlines - 1, was = dst->nframes;
    ctui_wm_markup_frame(dst, at, at + f->last - f->first, col + f->col,
                         f->cols, f->style, f->sides, f->px, f->flush);
    if (dst->nframes > was) {
      CTUI_WM_MARKUP_FRAME *g = &dst->frames[dst->nframes - 1];
      g->depth = f->depth;
      g->fill = f->fill;
      g->ink = f->ink;
      g->gap = f->gap;
      g->gap_cols = f->gap_cols;
      g->img = f->img;
    }
  }
}

void ctui_wm_markup_line_new(MU_OUT *o, int fill) {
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

/* a run of the model's span (its index; -1 = the layout's own marks);
 * ctl a form control's bits | its number << 8 | its background << 16 */
void ctui_wm_markup_run_span(MU_OUT *o, const char *s, size_t n, int role,
                             int attr, int hue, int link, int32_t span,
                             int ctl) {
  if (n == 0) {
    return;
  }
  if (o->nlines == 0) {
    ctui_wm_markup_line_new(o, 0);
    if (o->nlines == 0) {
      return;
    }
  }
  CTUI_WM_MARKUP_LINE *line = &o->lines[o->nlines - 1];
  CTUI_WM_MARKUP_RUN *last = line->nrun ? &o->runs[o->nruns - 1] : NULL;
  ctui_buf_add(&o->text, s, n);
  if (last && last->role == role && last->attr == attr && last->hue == hue &&
      last->link == link && last->ctl == (ctl & 0xff) &&
      last->ctl_id == (ctl >> 8 & 0xff) && last->bg == (ctl >> 16 & 0xff) &&
      last->off + last->len == o->text.len - n &&
      /* another span's (an element of its own): a run of its own, so a
       * cell tells which one it is (hit.c) */
      (span < 0 || last->span < 0 || last->span == span)) {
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
      .attr = (uint16_t)attr,
      .hue = (uint8_t)hue,
      .ctl = (uint8_t)ctl,
      .ctl_id = (uint8_t)(ctl >> 8),
      .bg = (uint8_t)(ctl >> 16),
      .link = (int16_t)link,
      .span = span,
  };
  line->nrun++;
}

void ctui_wm_markup_run_add(MU_OUT *o, const char *s, size_t n, int role,
                            int attr, int link) {
  ctui_wm_markup_run_span(o, s, n, role, attr, 0, link, -1, 0);
}

void ctui_wm_markup_run_ctl(MU_OUT *o, const char *s, size_t n, int role,
                            int ctl) {
  ctui_wm_markup_run_span(o, s, n, role, 0, 0, -1, -1, ctl);
}

void ctui_wm_markup_repeat(MU_OUT *o, const char *s, int times, int role) {
  for (int i = 0; i < times; i++) {
    ctui_wm_markup_run_add(o, s, strlen(s), role, 0, -1);
  }
}

void ctui_wm_markup_copy_line(MU_OUT *dst, MU_OUT *src, int li) {
  ctui_wm_markup_copy_line_as(dst, src, li, 0);
}

void ctui_wm_markup_copy_line_as(MU_OUT *dst, MU_OUT *src, int li, int ctl) {
  const CTUI_WM_MARKUP_LINE *l = &src->lines[li];
  int at = dst->nlines ? ctui_wm_markup_line_width(dst, dst->nlines - 1) : 0;
  if (src->nframes && dst->nlines) {
    frames_move(dst, src, li, at);
  }
  if (dst->nlines && l->marquee) {
    /* its scrolling text where it lands in the line */
    CTUI_WM_MARKUP_LINE *d = &dst->lines[dst->nlines - 1];
    d->marquee = l->marquee;
    d->mq_col = (int16_t)(l->mq_col + at);
    d->mq_w = l->mq_w;
    d->mq_len = l->mq_len;
  }
  for (uint32_t r = l->run; r < l->run + l->nrun; r++) {
    const CTUI_WM_MARKUP_RUN *x = &src->runs[r];
    ctui_wm_markup_run_span(
        dst, src->text.s + x->off, x->len, x->role, x->attr, x->hue, x->link,
        x->span, (ctl ? ctl : x->ctl | x->ctl_id << 8) | x->bg << 16);
  }
  if (dst->nlines && l->fill) {
    dst->lines[dst->nlines - 1].fill = l->fill;
  }
}

int ctui_wm_markup_text_width(const char *s, size_t n) {
  /* printable ASCII is a column a byte, no cluster joining it (the
   * layout's own blanks: nested boxes' lines are mostly them, and widths
   * are asked line by line at every level) */
  size_t a = 0;
  while (a < n && (unsigned char)s[a] >= 0x20 && (unsigned char)s[a] < 0x7f) {
    a++;
  }
  if (a == n) {
    return (int)n;
  }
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

int ctui_wm_markup_line_width(const MU_OUT *o, int li) {
  const CTUI_WM_MARKUP_LINE *l = &o->lines[li];
  int w = 0;
  for (uint32_t r = l->run; r < l->run + l->nrun; r++) {
    w += ctui_wm_markup_text_width(o->text.s + o->runs[r].off, o->runs[r].len);
  }
  return w;
}

/* sp stands for a quiet picture (an icon's inline <svg>) the text tier
 * leaves out */
int ctui_wm_markup_quiet(const MU_LAY *L, const MU_SPAN *sp) {
  return !L->frames && sp->img >= 0 && sp->img < L->m->nimages &&
         L->m->images[sp->img].quiet;
}

int ctui_wm_markup_empty(const MU_LAY *L, const MU_NODE *n) {
  switch (n->type) {
  case MU_PARA:
  case MU_HEADING:
    for (int i = n->sp; i < n->sp + n->nsp; i++) {
      if (L->m->spans[i].len && !ctui_wm_markup_quiet(L, &L->m->spans[i])) {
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
      if (!ctui_wm_markup_empty(L, n->kids[i])) {
        return 0;
      }
    }
    return 1;
  }
}

/* --- blocks --- */

static void wrap(const MU_LAY *L, MU_OUT *o, const MU_NODE *n, int width) {
  ctui_wm_markup_wrap_beside(L, o, n, width, 0, width, NULL);
}

/* a frame's edges along its cells' outer side, all four */
#define BOTH (CTUI_WM_MARKUP_FLUSH_ROWS | CTUI_WM_MARKUP_FLUSH_COLS)

/* sub's lines, each after first (the first) or rest; an empty one after
 * blank, so no line ends in white space */
static void prefixed(MU_OUT *o, MU_OUT *sub, const char *first,
                     const char *rest, const char *blank, int role) {
  for (int i = 0; i < sub->nlines; i++) {
    ctui_wm_markup_line_new(o, 0);
    const char *p = i == 0 ? first : sub->lines[i].nrun ? rest : blank;
    ctui_wm_markup_run_add(o, p, strlen(p), role, 0, -1);
    ctui_wm_markup_copy_line(o, sub, i);
  }
}

/* the columns of the word s starts with (up to a blank) */
static int word_cols(const char *s, size_t n) {
  int cols = 0;
  for (size_t i = 0; i < n && s[i] != ' ';) {
    int cw;
    size_t k = ctui_utf8_cluster(s + i, n - i, NULL, &cw);
    if (k == 0) {
      break;
    }
    cols += cw;
    i += k;
  }
  return cols;
}

static void code(const MU_LAY *L, MU_OUT *o, const MU_NODE *n, int width) {
  int first = o->nlines;
  const char *s = n->text.s ? n->text.s : "";
  size_t len = n->text.s ? n->text.len : 0;
  size_t skip = 0; /* bytes of n->text before s (for its hues) */
  if (len && s[0] == '\n' && !n->fence && !n->bare) {
    s++; /* <pre>'s first line break isn't its */
    len--;
    skip = 1;
  }
  while (len && (s[len - 1] == '\n' || s[len - 1] == ' ')) {
    len--;
  }
  /* a source is text: no background, no margin, no field */
  int role = n->bare ? CTUI_WM_MARKUP_TEXT : CTUI_WM_MARKUP_CODE;
  int pad = !n->bare;
  int room = width > 1 + pad ? width - pad : 1;
  if (n->info[0]) {
    ctui_wm_markup_line_new(o, CTUI_WM_MARKUP_CODE);
    ctui_wm_markup_run_add(o, " ", 1, CTUI_WM_MARKUP_CODE, 0, -1);
    ctui_wm_markup_run_add(o, n->info, strlen(n->info), CTUI_WM_MARKUP_DIM, 0,
                           -1);
  }
  const MU_LINKED *linked = (const MU_LINKED *)n->linked.s;
  size_t nlk = n->linked.len / sizeof *linked, lk = 0;
  size_t i = 0;
  do {
    const char *nl = memchr(s + i, '\n', len - i);
    size_t e = nl ? (size_t)(nl - s) : len;
    ctui_wm_markup_line_new(o, role);
    if (pad) {
      ctui_wm_markup_run_add(o, " ", 1, role, 0, -1);
    }
    int col = 0;
    while (i < e) {
      int cw;
      size_t k = ctui_utf8_cluster(s + i, e - i, NULL, &cw);
      if (k == 0) {
        break;
      }
      /* a source wraps at blanks: a word that doesn't fit on what's
       * left of the line starts the next (one longer than a line is cut) */
      int wrap = col + cw > room;
      if (n->bare && !wrap && col > 0 && s[i] != ' ' && s[i - 1] == ' ') {
        wrap = col + word_cols(s + i, e - i) > room;
      }
      if (wrap && col > 0) {
        ctui_wm_markup_line_new(o, role);
        if (pad) {
          ctui_wm_markup_run_add(o, " ", 1, role, 0, -1);
        }
        col = 0;
        if (n->bare && s[i] == ' ') {
          i += k; /* the blank it wrapped at */
          continue;
        }
      }
      size_t at = skip + i;
      int hue = at < n->hues.len ? (unsigned char)n->hues.s[at] : 0;
      /* a source's link: underlined in its value's colour */
      while (lk < nlk && linked[lk].to <= at) {
        lk++;
      }
      int link = lk < nlk && linked[lk].from <= at ? linked[lk].link : -1;
      ctui_wm_markup_run_span(o, s + i, k, role,
                              link >= 0 ? CTUI_ATTR_UNDERLINE : 0, hue, link,
                              -1, 0);
      col += cw;
      i += k;
    }
    i = e + 1;
  } while (i <= len);
  if (L->frames && !MEASURING(width) && !n->bare) {
    ctui_wm_markup_frame(o, first, o->nlines - 1, 0, width,
                         CTUI_WM_MARKUP_FRAME_FIELD, 0xf, 2, BOTH);
  }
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
  *role =
      item->mhue ? ctui_wm_markup_hue_role(item->mhue) : CTUI_WM_MARKUP_MARK;
  *role = *role == CTUI_WM_MARKUP_TEXT ? CTUI_WM_MARKUP_MARK : *role;
  long v = n->start + i;
  if (item->type != MU_ITEM) {
    mark[0] = '\0';
  } else if (item->mtext && item->task < 0) {
    /* ::marker's content (its own spaces, as written) */
    snprintf(mark, cap, "%s", item->mtext);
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

static void list(const MU_LAY *L, MU_OUT *o, const MU_NODE *n, int width) {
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
    int w = ctui_wm_markup_text_width(mark, strlen(mark));
    mw = w > mw ? w : mw;
  }
  if (mw == 0 && (n->nkids == 0 || n->kids[0]->mark == 0)) {
    mw = n->ordered ? digits + 2 : 2;
  }
  /* the page's padding before the markers (they stand at its end, as a
   * browser's do); a list without markers in another list is indented
   * as a browser's 40 px would, quantised */
  int lead = n->css_indent                  ? n->css_indent - 1 - mw
             : mw == 0 && list_depth(n) > 0 ? 2
                                            : 0;
  lead = lead < 0 ? 0 : lead > 32 ? 32 : lead;
  if (lead > width / 4) {
    lead = width / 4;
  }
  mw += lead;
  if (mw >= width) {
    mw = width > 1 ? width - 1 : 0;
    lead = 0;
  }
  for (int i = 0; i < n->nkids; i++) {
    const MU_NODE *item = n->kids[i];
    if (i > 0 && n->loose) {
      ctui_wm_markup_line_new(o, 0);
    }
    MU_OUT sub = {0};
    if (item->type == MU_ITEM) {
      ctui_wm_markup_blocks(L, &sub, item, width - mw, !n->loose);
    } else {
      /* HTML's <ul><ul>: a list right in a list, under no marker */
      ctui_wm_markup_block(L, &sub, item, width - mw);
    }
    if (sub.nlines == 0) {
      ctui_wm_markup_line_new(&sub, 0);
    }
    /* the marker padded to mw (cut to it when there's no room) */
    char one[48], mark[96], pad[80];
    int role;
    marker(n, item, i, digits, one, sizeof one, &role);
    int w = ctui_wm_markup_text_width(one, strlen(one));
    snprintf(pad, sizeof pad, "%*s", mw, "");
    if (w > mw - lead) {
      snprintf(mark, sizeof mark, "%s", pad);
    } else {
      snprintf(mark, sizeof mark, "%*s%s%*s", lead, "", one, mw - lead - w, "");
    }
    prefixed(o, &sub, mark, pad, "", role);
    ctui_wm_markup_out_free(&sub);
  }
}

/* an alert's columns before its text where it is a message box: a
 * margin, its icon, a gap */
#define ALERT_PAD 6

static void quote(const MU_LAY *L, MU_OUT *o, const MU_NODE *n, int width) {
  static const char *const labels[] = {"Note", "Tip", "Important", "Warning",
                                       "Caution"};
  int role = n->alert   ? n->alert
             : n->level ? CTUI_WM_MARKUP_QUOTE1 + (n->level - 1) % 3
                        : CTUI_WM_MARKUP_MARK;
  MU_OUT sub = {0};
  if (n->alert && !n->titled) {
    const char *label = labels[n->alert - CTUI_WM_MARKUP_NOTE];
    ctui_wm_markup_line_new(&sub, 0);
    ctui_wm_markup_run_add(&sub, label, strlen(label), role, CTUI_ATTR_BOLD,
                           -1);
    if (n->nkids) {
      ctui_wm_markup_line_new(&sub, 0);
    }
  }
  if (n->alert && L->frames && !MEASURING(width) && width > ALERT_PAD + 8) {
    /* a message box: raised, its icon at the top left */
    ctui_wm_markup_blocks(L, &sub, n, width - ALERT_PAD - 1, 0);
    int first = o->nlines, mark = o->nframes;
    static const char pad[] = "      ";
    prefixed(o, &sub, pad, pad, pad, CTUI_WM_MARKUP_TEXT);
    ctui_wm_markup_frames_in(o, mark);
    ctui_wm_markup_frame(o, first, o->nlines - 1, 0, width,
                         CTUI_WM_CSS_BORDER_OUTSET, 0xf, 2, BOTH);
    static const int icons[] = {
        CTUI_WM_MARKUP_FRAME_INFO, CTUI_WM_MARKUP_FRAME_INFO,
        CTUI_WM_MARKUP_FRAME_INFO, CTUI_WM_MARKUP_FRAME_WARNING,
        CTUI_WM_MARKUP_FRAME_ERROR};
    int last = o->nlines - 1 > first ? first + 1 : first;
    int nf = o->nframes;
    ctui_wm_markup_frame(o, first, last, 1, ALERT_PAD - 2,
                         icons[n->alert - CTUI_WM_MARKUP_NOTE], 0, 1, BOTH);
    if (o->nframes > nf) {
      o->frames[nf].depth = 1;
    }
    ctui_wm_markup_out_free(&sub);
    return;
  }
  ctui_wm_markup_blocks(L, &sub, n, width > 3 ? width - 2 : 1, 0);
  prefixed(o, &sub, "▎ ", "▎ ", "▎", role);
  ctui_wm_markup_out_free(&sub);
}

/* a <marquee>'s text laid out this wide at most (a line of it) */
#define MARQUEE_W 2000

/* a paragraph wrapped, each line centred or put right (text-align); not
 * while a table measures its cells. A <marquee>'s isn't wrapped: its
 * lines scroll through the width */
static void aligned(const MU_LAY *L, MU_OUT *o, const MU_NODE *n, int width) {
  if (n->marquee && !MEASURING(width) && width > 0) {
    int first = o->nlines;
    wrap(L, o, n, MARQUEE_W);
    for (int i = first; i < o->nlines; i++) {
      CTUI_WM_MARKUP_LINE *l = &o->lines[i];
      l->marquee = (uint8_t)n->marquee;
      l->mq_col = 0;
      l->mq_w = (int16_t)width;
      l->mq_len = (int16_t)ctui_wm_markup_line_width(o, i);
    }
    return;
  }
  if ((n->talign != MU_ALIGN_CENTER && n->talign != MU_ALIGN_RIGHT) ||
      MEASURING(width)) {
    wrap(L, o, n, width);
    return;
  }
  MU_OUT sub = {0};
  wrap(L, &sub, n, width);
  for (int i = 0; i < sub.nlines; i++) {
    int pad = width - ctui_wm_markup_line_width(&sub, i);
    pad = n->talign == MU_ALIGN_CENTER ? pad / 2 : pad;
    ctui_wm_markup_line_new(o, 0);
    for (; pad > 0; pad--) {
      ctui_wm_markup_run_add(o, " ", 1, CTUI_WM_MARKUP_TEXT, 0, -1);
    }
    ctui_wm_markup_copy_line(o, &sub, i);
  }
  ctui_wm_markup_out_free(&sub);
}

/* what n draws itself, inside its box */
void ctui_wm_markup_content(const MU_LAY *L, MU_OUT *o, const MU_NODE *n,
                            int width) {
  if (n->boxed == 1 && n->box.flow == CTUI_WM_CSS_FLEX_ROW) {
    ctui_wm_markup_flex(L, o, n, width);
    return;
  }
  if (n->boxed == 1 && n->box.flow == CTUI_WM_CSS_GRID_FLOW &&
      n->box.grid > 0 && n->box.grid <= L->m->ngrids) {
    ctui_wm_markup_grid(L, o, n, width);
    return;
  }
  switch (n->type) {
  case MU_PARA:
    aligned(L, o, n, width);
    break;
  case MU_HEADING:
    aligned(L, o, n, width);
    if (n->level <= 2) {
      ctui_wm_markup_line_new(o, 0);
      ctui_wm_markup_repeat(
          o, n->level == 1 ? "━" : "─", MEASURING(width) ? 1 : width,
          n->level == 1 ? CTUI_WM_MARKUP_HEADING : CTUI_WM_MARKUP_DIM);
    }
    break;
  case MU_CODE:
    code(L, o, n, width);
    break;
  case MU_HR:
    ctui_wm_markup_line_new(o, 0);
    if (L->frames && !MEASURING(width)) {
      /* 95's etched line (a styled one flat) */
      ctui_wm_markup_repeat(o, " ", width, CTUI_WM_MARKUP_TEXT);
      ctui_wm_markup_frame(o, o->nlines - 1, o->nlines - 1, 0, width,
                           n->level ? CTUI_WM_CSS_BORDER_SOLID
                                    : CTUI_WM_CSS_BORDER_GROOVE,
                           1 << CTUI_WM_CSS_TOP, n->level ? 1 : 2, 0);
      break;
    }
    ctui_wm_markup_repeat(o, "─", MEASURING(width) ? 1 : width,
                          CTUI_WM_MARKUP_DIM);
    break;
  case MU_QUOTE:
    quote(L, o, n, width);
    break;
  case MU_LIST:
    list(L, o, n, width);
    break;
  case MU_TABLE:
    ctui_wm_markup_table(L, o, n, width);
    break;
  default: /* a div, an item or cell reached directly, a row; an item's
            * box keeps its list's tightness */
    ctui_wm_markup_blocks(L, o, n, width,
                          n->type == MU_DIV && n->parent &&
                              n->parent->type == MU_ITEM && n->parent->parent &&
                              !n->parent->parent->loose);
    break;
  }
}

void ctui_wm_markup_block(const MU_LAY *L, MU_OUT *o, const MU_NODE *n,
                          int width) {
  if (ctui_wm_markup_boxed(L, n)) {
    ctui_wm_markup_box(L, o, n, width);
  } else {
    ctui_wm_markup_content(L, o, n, width);
  }
}

/* the lines between two blocks where frames are drawn: the margins
 * said, collapsed (the more of the two; one not said counts as the
 * blank line), the blank line when neither is */
static int gap(int below, int above) {
  if (below < 0 && above < 0) {
    return 1;
  }
  below = below < 0 ? 1 : below;
  above = above < 0 ? 1 : above;
  return below > above ? below : above;
}

static void float_pad(MU_OUT *o, int to) {
  int w = o->nlines ? ctui_wm_markup_line_width(o, o->nlines - 1) : 0;
  for (; w < to; w++) {
    ctui_wm_markup_run_add(o, " ", 1, CTUI_WM_MARKUP_TEXT, 0, -1);
  }
}

/* sub's line li (NULL: none) as o's next line, with the float's next one
 * beside it while it has any */
static void float_line(MU_OUT *o, MU_FLOAT *fl, MU_OUT *sub, int li) {
  ctui_wm_markup_line_new(o, 0);
  int has = sub && sub->lines[li].nrun;
  if (fl->next >= fl->f.nlines) {
    if (sub) {
      ctui_wm_markup_copy_line(o, sub, li);
    }
    return;
  }
  if (fl->side == CTUI_WM_CSS_FLOAT_LEFT) {
    ctui_wm_markup_copy_line(o, &fl->f, fl->next);
    if (has) {
      float_pad(o, fl->cols);
      ctui_wm_markup_copy_line(o, sub, li);
    }
  } else {
    if (has) {
      ctui_wm_markup_copy_line(o, sub, li);
    }
    float_pad(o, fl->at);
    ctui_wm_markup_copy_line(o, &fl->f, fl->next);
  }
  o->lines[o->nlines - 1].fill = 0;
  fl->next++;
}

/* the float's lines left, alone */
static void float_end(MU_OUT *o, MU_FLOAT *fl) {
  while (fl->side && fl->next < fl->f.nlines) {
    float_line(o, fl, NULL, 0);
  }
  ctui_wm_markup_out_free(&fl->f);
  fl->side = 0;
  fl->next = 0;
}

/* 1 if k (a float) went beside what follows: laid out into fl at its
 * width -- its own, else what it holds --, with room for FLOAT_TEXT
 * columns of text beside it */
static int float_start(const MU_LAY *L, const MU_NODE *k, int width,
                       MU_FLOAT *fl) {
  if (!ctui_wm_markup_boxed(L, k) || !k->box.floated || MEASURING(width)) {
    return 0;
  }
  const CTUI_WM_CSS_BOX *b = &k->box;
  int ml = b->margin[CTUI_WM_CSS_LEFT] > 0 ? b->margin[CTUI_WM_CSS_LEFT] : 0;
  int mr = b->margin[CTUI_WM_CSS_RIGHT] > 0 ? b->margin[CTUI_WM_CSS_RIGHT] : 0;
  ml = ml > 4 ? 4 : ml;
  mr = mr > 4 ? 4 : mr;
  int cols = -1;
  const CTUI_WM_CSS_SIZE *z[] = {&b->width, &b->max_width};
  for (int i = 0; i < 2; i++) {
    if (z[i]->v >= 0) {
      int c =
          z[i]->pct ? (int)((long)width * z[i]->v / 100) + z[i]->off : z[i]->v;
      c = c > 0 ? c : 0;
      cols = cols < 0 || c < cols ? c : cols;
    }
  }
  cols = cols >= 0 ? cols : ctui_wm_markup_natural(L, k);
  /* a table: at least room for its grid (table()'s three a column) */
  const MU_NODE *t = k->nkids ? k->kids[0] : NULL;
  for (int r = 0; t && t->type == MU_TABLE && r < t->nkids; r++) {
    int grid = t->kids[r]->nkids * 6 + 1;
    cols = grid > cols ? grid : cols;
  }
  cols += ml + mr;
  /* the side towards the text keeps a column from it */
  int side = b->floated == CTUI_WM_CSS_FLOAT_LEFT ? CTUI_WM_CSS_FLOAT_LEFT
                                                  : CTUI_WM_CSS_FLOAT_RIGHT;
  int apart = (side == CTUI_WM_CSS_FLOAT_LEFT ? mr : ml) > 0 ? 0 : 1;
  if (cols < 1 || cols + apart + FLOAT_TEXT > width ||
      cols * 100 > width * FLOAT_MOST) {
    return 0;
  }
  MU_OUT f = {0};
  ctui_wm_markup_block(L, &f, k, cols);
  if (f.nlines == 0) {
    ctui_wm_markup_out_free(&f);
    return 0;
  }
  fl->f = f;
  fl->side = side;
  fl->cols = cols + (side == CTUI_WM_CSS_FLOAT_LEFT ? apart : 0);
  fl->text = width - cols - apart;
  fl->at = width - cols;
  fl->next = 0;
  return 1;
}

/* k laid out beside the float, after lines blank ones: a paragraph as
 * wide as there's room for (wider below the float), anything else in
 * the columns beside it. With no float there, a paragraph whose picture
 * floats starts one. */
static void float_beside(const MU_LAY *L, MU_OUT *o, const MU_NODE *k,
                         int width, MU_FLOAT *fl, int lines) {
  MU_OUT sub = {0};
  for (int g = 0; g < lines; g++) {
    ctui_wm_markup_line_new(&sub, 0);
  }
  int was = fl->side;
  int left = fl->f.nlines - fl->next - lines;
  int column = 0; /* past the float's end, k's lines stay in its column */
  fl->from = 0;
  if (k->type == MU_PARA && !ctui_wm_markup_boxed(L, k) && !k->marquee &&
      k->talign != MU_ALIGN_CENTER && k->talign != MU_ALIGN_RIGHT) {
    ctui_wm_markup_wrap_beside(L, &sub, k, was ? fl->text : width,
                               was && left > 0 ? left : 0, width,
                               was ? NULL : fl);
  } else {
    ctui_wm_markup_block(L, &sub, k, was ? fl->text : width);
    column = was == CTUI_WM_CSS_FLOAT_LEFT ? fl->cols : 0;
  }
  for (int i = 0; i < sub.nlines; i++) {
    if (fl->side && i >= fl->from && fl->next < fl->f.nlines) {
      float_line(o, fl, &sub, i);
    } else {
      ctui_wm_markup_line_new(o, 0);
      if (column && sub.lines[i].nrun) {
        float_pad(o, column);
        ctui_wm_markup_copy_line(o, &sub, i);
        o->lines[o->nlines - 1].fill = 0;
      } else {
        ctui_wm_markup_copy_line(o, &sub, i);
      }
    }
  }
  ctui_wm_markup_out_free(&sub);
}

/* n's children one after another, a blank line between (none in a tight
 * list's item; the margins' lines where frames are drawn); a div's
 * children count as n's own. *below: the last block's bottom margin, or
 * those of the empty ones after it (-1 none said); -2 before the first.
 * A float goes beside the blocks after it (fl). */
static void kids(const MU_LAY *L, MU_OUT *o, const MU_NODE *n, int width,
                 int tight, int *below, MU_FLOAT *fl) {
  for (int i = 0; i < n->nkids; i++) {
    const MU_NODE *k = n->kids[i];
    if (k == L->skip) {
      continue;
    }
    if (ctui_wm_markup_empty(L, k)) {
      /* its margins collapse through it */
      if (*below > -2 && k->space[0] > *below) {
        *below = k->space[0];
      }
      if (*below > -2 && k->space[1] > *below) {
        *below = k->space[1];
      }
      continue;
    }
    if (fl->side && (fl->next >= fl->f.nlines || (k->clear & fl->side))) {
      float_end(o, fl);
    }
    if (k->type == MU_DIV && !ctui_wm_markup_boxed(L, k)) {
      kids(L, o, k, width, tight, below, fl);
      continue;
    }
    int lines = 0;
    if (*below > -2 && !tight) {
      lines = L->frames ? gap(*below, k->space[0]) : 1;
    }
    MU_FLOAT next = {0};
    if (float_start(L, k, width, &next)) {
      if (fl->side == next.side && next.cols <= fl->cols) {
        /* under the one still there, a line apart */
        ctui_wm_markup_line_new(&fl->f, 0);
        for (int li = 0; li < next.f.nlines; li++) {
          ctui_wm_markup_line_new(&fl->f, 0);
          if (fl->side == CTUI_WM_CSS_FLOAT_RIGHT) {
            float_pad(&fl->f, fl->cols - next.cols);
          }
          ctui_wm_markup_copy_line(&fl->f, &next.f, li);
        }
        ctui_wm_markup_out_free(&next.f);
        continue;
      }
      float_end(o, fl);
      for (int g = 0; g < lines; g++) {
        ctui_wm_markup_line_new(o, 0);
      }
      *fl = next;
      *below = -2; /* the next block starts on its first line */
      continue;
    }
    if (fl->side && fl->f.nlines - fl->next <= lines) {
      /* it ends beside the lines before k */
      for (; fl->next < fl->f.nlines; lines--) {
        float_line(o, fl, NULL, 0);
      }
      float_end(o, fl);
    }
    if (fl->side ||
        (k->floats && L->frames && k->type == MU_PARA && !MEASURING(width))) {
      float_beside(L, o, k, width, fl, lines);
    } else {
      for (int g = 0; g < lines; g++) {
        ctui_wm_markup_line_new(o, 0);
      }
      ctui_wm_markup_block(L, o, k, width);
    }
    *below = k->space[1];
  }
}

void ctui_wm_markup_blocks(const MU_LAY *L, MU_OUT *o, const MU_NODE *n,
                           int width, int tight) {
  int below = -2;
  MU_FLOAT fl = {0};
  kids(L, o, n, width < 1 ? 1 : width, tight, &below, &fl);
  float_end(o, &fl);
}
