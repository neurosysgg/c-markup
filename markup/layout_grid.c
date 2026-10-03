#include "markup/layout_internal.h"

#include <stdlib.h>
#include <string.h>

/* CSS grids in cells (w3): a grid's children placed in its columns
 * (grid-template-columns, css.h's CTUI_WM_CSS_GRID) and rows, as CSS's
 * auto-placement does (sparse: a cursor that only goes forward), each
 * item by its grid-column / grid-row / grid-area if it says (a line, a
 * span, a name); the columns sized from their tracks -- fixed, a
 * percentage, the content's (auto), minmax(), and the shares (fr) of
 * what's left, a share never under its least, no column under its widest
 * word -- then each row laid out as a flex row's items are, at the widths
 * of the columns they take. Rows are as high as their highest item; rows
 * an item spans are laid out together, its lines beside theirs (a table's
 * rowspan), the last one taller if it needs more. When even the columns'
 * least don't fit, the items go one under another. */

typedef struct {
  const MU_NODE *n;
  int order, at; /* CSS's order, then the document's */
  int c0, span;  /* the first column (0-based) and how many */
  int row, rows; /* the same in rows */
} GI;

static int gi_cmp(const void *a, const void *b) {
  const GI *x = a, *y = b;
  return x->order != y->order ? (x->order > y->order) - (x->order < y->order)
                              : x->at - y->at;
}

/* placed: by row, then column */
static int gi_place_cmp(const void *a, const void *b) {
  const GI *x = a, *y = b;
  return x->row != y->row ? x->row - y->row
         : x->c0 != y->c0 ? x->c0 - y->c0
                          : gi_cmp(a, b);
}

/* name's line in g (end: an end's; a NAME-start / -end before a line
 * named so; row: between rows): 0 if it has none */
static int named(const CTUI_WM_CSS_GRID *g, uint32_t name, int end, int row) {
  for (int pass = 0; pass < 2; pass++) {
    int kind = pass ? 0 : end ? 2 : 1;
    for (int i = 0; i < g->nlines; i++) {
      if (g->lines[i].name == name && g->lines[i].kind == kind &&
          g->lines[i].row == row) {
        return g->lines[i].line;
      }
    }
  }
  return 0;
}

/* line v (1 the first, negative from the end) of n tracks' lines; 0
 * auto */
static int line_at(int v, int n) {
  int l = v < 0 ? n + 2 + v : v;
  return v == 0 ? 0 : l < 1 ? 1 : l;
}

/* the track size v of kind (lo or hi; a percentage off columns more) in
 * columns for a grid width wide (-1: the content's, a share's) */
static int sized(int v, int off, int kind, int width) {
  int pc = width * v / 100 + off;
  return kind == CTUI_WM_CSS_TRACK_CELLS ? v
         : kind == CTUI_WM_CSS_TRACK_PCT ? (pc > 0 ? pc : 0)
                                         : -1;
}

/* how many columns: the tracks, or an auto-fill / auto-fit pattern as
 * often as it fits (k items: auto-fit no more than they fill) */
static int columns(const CTUI_WM_CSS_GRID *g, int width, int gap, int k,
                   int measuring) {
  if (!g->fill || g->n == 0) {
    return g->n;
  }
  int least = 0;
  for (int i = 0; i < g->n; i++) {
    int lo = sized(g->t[i].lo, g->t[i].lo_off, g->t[i].lo_kind, width);
    int hi = sized(g->t[i].hi, g->t[i].hi_off, g->t[i].hi_kind, width);
    /* a pattern's track repeats by its least, or else its most */
    least += (lo > 0 ? lo : hi > 0 ? hi : 1) + gap;
  }
  int per = g->n; /* > 0 */
  int reps = measuring   ? (k + per - 1) / per
             : least > 0 ? (width + gap) / least
                         : 1;
  if (g->fill == 2) {
    int need = (k + per - 1) / per;
    reps = reps > need ? need : reps;
  }
  reps = reps < 1 ? 1 : reps;
  int n = reps * g->n;
  return n > 64 ? 64 / g->n * g->n : n;
}

/* an item's place along one axis from its lines (s, e: 0 auto, by name
 * if nm[] is found) and span among n tracks: *at its first track
 * (0-based; -1 auto), *sp how many */
static void lines(const CTUI_WM_CSS_GRID *g, int s, int e, int span,
                  const uint32_t *nm, int row, int n, int *at, int *sp) {
  int ls = line_at(s, n), le = line_at(e, n);
  if (nm[0]) {
    int l = named(g, nm[0], 0, row);
    ls = l ? l : ls;
  }
  if (nm[1]) {
    int l = named(g, nm[1], 1, row);
    le = l ? l : le;
  }
  *sp = span ? span : 1;
  if (ls && le) {
    *sp = le > ls ? le - ls : ls > le ? ls - le : 1;
    ls = ls < le ? ls : le;
  } else if (le) {
    ls = le - *sp > 0 ? le - *sp : 1;
  }
  *at = ls ? ls - 1 : -1;
}

/* the cells taken: rows x ncols, grown as rows are needed */
typedef struct {
  char *c;
  int rows, ncols;
} TAKEN;

static int taken_grow(TAKEN *t, int rows) {
  if (rows <= t->rows) {
    return 0;
  }
  int cap = rows > 2 * t->rows ? rows : 2 * t->rows;
  char *c = realloc(t->c, (size_t)cap * (size_t)t->ncols);
  if (!c) {
    return -1;
  }
  memset(c + (size_t)t->rows * (size_t)t->ncols, 0,
         (size_t)(cap - t->rows) * (size_t)t->ncols);
  t->c = c;
  t->rows = cap;
  return 0;
}

/* 1 if x's cells at row r, column c are free */
static int fits(TAKEN *t, const GI *x, int r, int c) {
  if (taken_grow(t, r + x->rows) != 0) {
    return 1; /* out of memory: overlapping beats looping */
  }
  for (int i = r; i < r + x->rows; i++) {
    for (int j = c; j < c + x->span; j++) {
      if (t->c[i * t->ncols + j]) {
        return 0;
      }
    }
  }
  return 1;
}

static void take(TAKEN *t, GI *x, int r, int c) {
  x->row = r;
  x->c0 = c;
  if (taken_grow(t, r + x->rows) != 0) {
    return;
  }
  for (int i = r; i < r + x->rows; i++) {
    memset(t->c + i * t->ncols + c, 1, (size_t)x->span);
  }
}

/* rows past this many are one more (an item at row 1000 or spanning 64
 * stays bounded) */
#define GRID_ROWS 256

/* the items placed in ncols columns (it[].c0, span, row, rows), as CSS's
 * auto-placement: those whose row is said first (their column too, or
 * the first free one in it), then the rest by a cursor going forward --
 * a column said behind it starts a row: the rows */
static int place(const CTUI_WM_CSS_GRID *g, GI *it, int k, int ncols) {
  TAKEN t = {.ncols = ncols};
  int nrow = g->nrows;
  for (int i = 0; i < k; i++) {
    static const uint32_t none[2];
    const MU_NODE *bx = ctui_wm_markup_item_box(it[i].n);
    const CTUI_WM_CSS_BOX *b = bx ? &bx->box : NULL;
    lines(g, b ? b->col_start : 0, b ? b->col_end : 0, b ? b->col_span : 0,
          b ? b->col_name : none, 0, ncols, &it[i].c0, &it[i].span);
    lines(g, b ? b->row_start : 0, b ? b->row_end : 0, b ? b->row_span : 0,
          b ? b->row_name : none, 1, nrow, &it[i].row, &it[i].rows);
    GI *x = &it[i];
    x->span = x->span > ncols ? ncols : x->span;
    if (x->c0 >= ncols) {
      x->c0 = ncols - 1;
    }
    if (x->c0 >= 0 && x->c0 + x->span > ncols) {
      x->span = ncols - x->c0;
    }
    x->row = x->row >= GRID_ROWS ? GRID_ROWS - 1 : x->row;
    x->rows = x->rows > GRID_ROWS / 4 ? GRID_ROWS / 4 : x->rows;
  }
  /* the rows said: there (a column said, or each row's own cursor) */
  int *cur = calloc(GRID_ROWS, sizeof *cur);
  for (int i = 0; cur && i < k; i++) {
    GI *x = &it[i];
    if (x->row < 0) {
      continue;
    }
    int c = x->c0;
    if (c < 0) {
      for (c = cur[x->row]; c + x->span <= ncols && !fits(&t, x, x->row, c);
           c++) {
      }
      c = c + x->span <= ncols ? c : ncols - x->span;
      cur[x->row] = c + x->span;
    }
    take(&t, x, x->row, c);
  }
  free(cur);
  /* the rest: from the cursor */
  int row = 0, col = 0, end = 0;
  for (int i = 0; i < k; i++) {
    GI *x = &it[i];
    if (x->row >= 0 && x->c0 >= 0) {
      end = x->row + x->rows > end ? x->row + x->rows : end;
      continue;
    }
    if (x->c0 >= 0) {
      if (x->c0 < col) {
        row++; /* its place is behind the cursor: the next row */
      }
      col = x->c0;
      while (row < GRID_ROWS && !fits(&t, x, row, col)) {
        row++;
      }
    } else {
      while (row < GRID_ROWS &&
             (col + x->span > ncols || !fits(&t, x, row, col))) {
        if (++col + x->span > ncols) {
          row++;
          col = 0;
        }
      }
    }
    take(&t, x, row < GRID_ROWS ? row : GRID_ROWS - 1, col);
    end = x->row + x->rows > end ? x->row + x->rows : end;
    col += x->span;
  }
  free(t.c);
  return end;
}

/* the fr tracks' widths from left columns: each its share, a share
 * under its least kept at that and the rest shared again (CSS's "find
 * the size of an fr") */
static void shares(const int *fr, const int *lo, int *w, int ncols, int left) {
  char *fixed = calloc((size_t)ncols, 1);
  if (!fixed) {
    return;
  }
  for (int again = 1; again;) {
    again = 0;
    int weight = 0, room = left;
    for (int i = 0; i < ncols; i++) {
      if (fr[i] > 0 && !fixed[i]) {
        weight += fr[i];
      } else if (fr[i] > 0) {
        room -= lo[i];
      }
    }
    if (weight == 0) {
      break;
    }
    for (int i = 0; i < ncols; i++) {
      if (fr[i] > 0 && !fixed[i] && lo[i] * weight > room * fr[i]) {
        fixed[i] = 1;
        again = 1;
      }
    }
    if (again) {
      continue;
    }
    int given = 0, last = -1;
    room = room < 0 ? 0 : room;
    for (int i = 0; i < ncols; i++) {
      if (fr[i] > 0 && !fixed[i]) {
        w[i] = room * fr[i] / weight;
        given += w[i];
        last = i;
      }
    }
    if (last >= 0) {
      w[last] += room - given;
    }
  }
  for (int i = 0; i < ncols; i++) {
    if (fr[i] > 0 && fixed[i]) {
      w[i] = lo[i];
    }
  }
  free(fixed);
}

/* the columns' widths w[0..ncols) in width, cg[i] columns after the i-th
 * (measuring: each as wide as what it holds): 0, or -1 when their least
 * don't fit side by side */
static int widths(const MU_LAY *L, const CTUI_WM_CSS_GRID *g, const GI *it,
                  int k, int ncols, int width, const int *cg, int measuring,
                  int *w) {
  int *lo = calloc((size_t)ncols, sizeof *lo);
  int *hi = calloc((size_t)ncols, sizeof *hi);
  int *fr = calloc((size_t)ncols, sizeof *fr);
  int *nat = calloc((size_t)ncols, sizeof *nat);
  int *word = calloc((size_t)ncols, sizeof *word);
  int *cont = calloc((size_t)ncols, sizeof *cont);
  int rc = 0;
  if (!lo || !hi || !fr || !nat || !word || !cont) {
    rc = -1;
    goto out;
  }
  /* what the items in one column each hold: their widest word, all of
   * them on one line; for an auto column an item's own width is both
   * (GitHub's sidebar: width: 256px), never under its widest word */
  for (int i = 0; i < k; i++) {
    if (it[i].span == 1) {
      int c = it[i].c0, a = ctui_wm_markup_longest(L, it[i].n);
      int b = ctui_wm_markup_natural(L, it[i].n), m = a;
      const MU_NODE *bx = ctui_wm_markup_item_box(it[i].n);
      const CTUI_WM_CSS_SIZE *z = bx ? &bx->box.width : NULL;
      if (z && z->v >= 0 && !z->pct) {
        m = b = z->v > a ? z->v : a;
      }
      word[c] = a > word[c] ? a : word[c];
      cont[c] = m > cont[c] ? m : cont[c];
      nat[c] = b > nat[c] ? b : nat[c];
    }
  }
  int avail = width;
  for (int i = 0; i < ncols; i++) {
    avail -= cg[i];
  }
  for (int i = 0; i < ncols; i++) {
    const CTUI_WM_CSS_TRACK *t = &g->t[i % g->n];
    lo[i] = t->lo_kind == CTUI_WM_CSS_TRACK_AUTO
                ? cont[i]
                : sized(t->lo, t->lo_off, t->lo_kind, avail);
    /* never under its widest word (a picture's alt text, a name): words
     * aren't cut here, a flex row's items aren't either */
    lo[i] = lo[i] >= word[i] ? lo[i] : word[i];
    hi[i] = t->hi_kind == CTUI_WM_CSS_TRACK_MIN
                ? word[i]
                : sized(t->hi, t->hi_off, t->hi_kind, avail);
    if (t->hi_kind == CTUI_WM_CSS_TRACK_FR) {
      fr[i] = t->hi > 0 ? t->hi : 0;
      hi[i] = fr[i] ? -1 : lo[i]; /* 0fr: its least */
    } else if (hi[i] < 0) {
      hi[i] = nat[i] < avail ? nat[i] : avail;
    }
    hi[i] = hi[i] >= 0 && hi[i] < lo[i] ? lo[i] : hi[i];
  }
  if (measuring) {
    for (int i = 0; i < ncols; i++) {
      int h = hi[i] >= 0 ? hi[i] : nat[i];
      w[i] = h > lo[i] ? h : lo[i];
    }
    goto out;
  }
  int least = 0;
  for (int i = 0; i < ncols; i++) {
    least += lo[i];
    w[i] = lo[i];
  }
  if (least > avail && ncols > 1) {
    rc = -1;
    goto out;
  }
  /* the fixed and the content's grow to their most, as far as there's
   * room; then the shares take what's left */
  int left = avail - least, need = 0;
  for (int i = 0; i < ncols; i++) {
    need += fr[i] ? 0 : hi[i] - w[i];
  }
  for (int i = 0; i < ncols && need > 0; i++) {
    if (!fr[i] && hi[i] > w[i]) {
      w[i] += need <= left ? hi[i] - w[i]
                           : (int)((long)(hi[i] - w[i]) * left / need);
    }
  }
  int used = 0;
  for (int i = 0; i < ncols; i++) {
    used += fr[i] ? 0 : w[i];
  }
  shares(fr, lo, w, ncols, avail - used);
out:
  free(lo);
  free(hi);
  free(fr);
  free(nat);
  free(word);
  free(cont);
  return rc;
}

/* items it[0..k) of grid n in nr rows from it[0]'s, some spanning more
 * than one, laid out together: each at its columns' width (pos, cg as
 * the grid's), the rows as high as their items, one spanning rows making
 * its last one higher if it needs more, the row gap between; each line
 * an item's in its area (aligned by align-items) at its column */
static void band(const MU_LAY *L, MU_OUT *o, const MU_NODE *n, const GI *it,
                 int k, int nr, const int *pos, const int *cg, int measuring) {
  MU_OUT *sub = calloc((size_t)k, sizeof *sub);
  int *h = calloc((size_t)nr, sizeof *h);
  int *top = calloc((size_t)nr + 1, sizeof *top);
  int *by = malloc(sizeof *by * (size_t)k); /* by column */
  if (!sub || !h || !top || !by) {
    for (int i = 0; i < k; i++) {
      if (i > 0) {
        ctui_wm_markup_line_new(o, 0);
      }
      ctui_wm_markup_block(L, o, it[i].n, pos[it[i].c0 + it[i].span]);
    }
    goto out;
  }
  int r0 = it[0].row, gap = n->box.gap[0], right = 0;
  for (int i = 0; i < k; i++) {
    int e = it[i].c0 + it[i].span;
    ctui_wm_markup_block(L, &sub[i], it[i].n,
                         pos[e] - cg[e - 1] - pos[it[i].c0]);
    right = pos[e] - cg[e - 1] > right ? pos[e] - cg[e - 1] : right;
    by[i] = i;
    for (int j = i; j > 0 && it[by[j - 1]].c0 > it[i].c0; j--) {
      by[j] = by[j - 1];
      by[j - 1] = i;
    }
  }
  for (int pass = 0; pass < 2; pass++) {
    for (int i = 0; i < k; i++) {
      if ((it[i].rows > 1) != pass) {
        continue;
      }
      int a = it[i].row - r0, room = gap * (it[i].rows - 1);
      for (int r = a; r < a + it[i].rows; r++) {
        room += h[r];
      }
      if (sub[i].nlines > room) {
        h[a + it[i].rows - 1] += sub[i].nlines - room;
      }
    }
  }
  for (int r = 0; r < nr; r++) {
    top[r + 1] = top[r] + h[r] + (r + 1 < nr ? gap : 0);
  }
  for (int li = 0; li < top[nr]; li++) {
    ctui_wm_markup_line_new(o, 0);
    int at = 0; /* the columns put so far */
    for (int b = 0; b < k; b++) {
      const GI *x = &it[by[b]];
      const MU_OUT *s = &sub[by[b]];
      int a = x->row - r0, e = a + x->rows;
      int high = top[e] - top[a] - (e < nr ? gap : 0);
      int down = n->box.align == CTUI_WM_CSS_ITEMS_CENTER
                     ? (high - s->nlines) / 2
                 : n->box.align == CTUI_WM_CSS_ITEMS_END ? high - s->nlines
                                                         : 0;
      int sl = li - top[a] - down;
      if (sl < 0 || sl >= s->nlines) {
        continue;
      }
      ctui_wm_markup_repeat(o, " ", pos[x->c0] - at, CTUI_WM_MARKUP_TEXT);
      ctui_wm_markup_copy_line(o, &sub[by[b]], sl);
      o->lines[o->nlines - 1].fill = 0;
      at = pos[x->c0] + ctui_wm_markup_line_width(s, sl);
    }
    if (measuring) {
      ctui_wm_markup_repeat(o, " ", right - at, CTUI_WM_MARKUP_TEXT);
    } else {
      ctui_wm_markup_trim(o);
    }
  }
out:
  for (int i = 0; sub && i < k; i++) {
    ctui_wm_markup_out_free(&sub[i]);
  }
  free(sub);
  free(h);
  free(top);
  free(by);
}

/* 1 if c, an item without a box, is only a button's edge ("[ " a
 * <button> grid's first child, " ]" its last): laid out in *e if so */
static int edge(const MU_LAY *L, const MU_NODE *c, MU_OUT *e) {
  if (ctui_wm_markup_item_box(c)) {
    return 0;
  }
  ctui_wm_markup_block(L, e, c, MEASURE);
  int edges = 0;
  for (int li = 0; li < e->nlines; li++) {
    const CTUI_WM_MARKUP_LINE *l = &e->lines[li];
    for (uint32_t r = l->run; r < l->run + l->nrun; r++) {
      const CTUI_WM_MARKUP_RUN *x = &e->runs[r];
      if ((x->ctl & CTUI_WM_MARKUP_CTL_EDGE) &&
          (x->ctl & CTUI_WM_MARKUP_CTL_KIND) == CTUI_WM_MARKUP_CTL_BUTTON) {
        edges = 1;
        continue;
      }
      for (uint32_t i = 0; i < x->len; i++) {
        if (e->text.s[x->off + i] != ' ') {
          edges = -1;
        }
      }
    }
  }
  if (e->nlines != 1 || edges != 1) {
    ctui_wm_markup_out_free(e);
    return 0;
  }
  return 1;
}

static void grid(const MU_LAY *L, MU_OUT *o, const MU_NODE *n, GI *it, int k,
                 int width);

void ctui_wm_markup_grid(const MU_LAY *L, MU_OUT *o, const MU_NODE *n,
                         int width) {
  const CTUI_WM_CSS_GRID *g = &L->m->grids[n->box.grid - 1];
  GI *it = malloc(sizeof *it * (size_t)(n->nkids ? n->nkids : 1));
  if (!it || g->n == 0) {
    free(it);
    ctui_wm_markup_blocks(L, o, n, width, 0);
    return;
  }
  int k = 0;
  for (int i = 0; i < n->nkids; i++) {
    const MU_NODE *c = n->kids[i];
    const MU_NODE *bx = ctui_wm_markup_item_box(c);
    /* an empty item still takes its cell (a nav shown only on phones
     * keeps the next one out of its column) */
    if (!bx && ctui_wm_markup_empty(L, c)) {
      continue;
    }
    it[k++] = (GI){.n = c, .order = bx ? bx->box.order : 0, .at = i};
  }
  qsort(it, (size_t)k, sizeof *it, gi_cmp);
  /* a button's edges aren't the page's items: the grid between them,
   * they on its first line and its last */
  MU_OUT e[2] = {0}, in = {0};
  int lead = k > 1 && edge(L, it[0].n, &e[0]);
  int tail = k > 1 + lead && edge(L, it[k - 1].n, &e[1]);
  if (!lead && !tail) {
    grid(L, o, n, it, k, width);
    free(it);
    return;
  }
  /* a column between, as a flex row's items have */
  int ew[2] = {lead ? ctui_wm_markup_line_width(&e[0], 0) + 1 : 0,
               tail ? ctui_wm_markup_line_width(&e[1], 0) + 1 : 0};
  int gw = width - ew[0] - ew[1];
  grid(L, &in, n, it + lead, k - lead - tail, gw > 1 ? gw : 1);
  for (int li = 0; li < (in.nlines ? in.nlines : 1); li++) {
    ctui_wm_markup_line_new(o, 0);
    int at = 0;
    if (li == 0 && lead) {
      ctui_wm_markup_copy_line(o, &e[0], 0);
      at = ew[0] - 1;
    }
    if (li < in.nlines && ctui_wm_markup_line_width(&in, li) > 0) {
      ctui_wm_markup_repeat(o, " ", ew[0] - at, CTUI_WM_MARKUP_TEXT);
      ctui_wm_markup_copy_line(o, &in, li);
      o->lines[o->nlines - 1].fill = 0;
    }
    if (li + 1 >= in.nlines && tail) {
      ctui_wm_markup_repeat(o, " ", 1, CTUI_WM_MARKUP_TEXT);
      ctui_wm_markup_copy_line(o, &e[1], 0);
    }
  }
  ctui_wm_markup_out_free(&in);
  ctui_wm_markup_out_free(&e[0]);
  ctui_wm_markup_out_free(&e[1]);
  free(it);
}

/* the items it[0..k) of grid n at width */
static void grid(const MU_LAY *L, MU_OUT *o, const MU_NODE *n, GI *it, int k,
                 int width) {
  const CTUI_WM_CSS_GRID *g = &L->m->grids[n->box.grid - 1];
  int measuring = MEASURING(width);
  /* at least a column between items, as in a flex row */
  int gap = n->box.gap[1] > 1 ? n->box.gap[1] : 1;
  int ncols = columns(g, width, gap, k, measuring);
  ncols = ncols > 0 ? ncols : 1; /* g has tracks: the caller saw */
  place(g, it, k, ncols);
  qsort(it, (size_t)k, sizeof *it, gi_place_cmp);
  int *w = calloc((size_t)ncols, sizeof *w);
  int *pos = calloc((size_t)ncols + 1, sizeof *pos);
  const MU_NODE **items = malloc(sizeof *items * (size_t)(k ? k : 1));
  int *ws = malloc(sizeof *ws * (size_t)(k ? k : 1));
  int *gaps = malloc(sizeof *gaps * (size_t)(k ? k : 1));
  int *cg = calloc((size_t)ncols, sizeof *cg);
  /* the gaps: after each column something is in, up to the last such --
   * none round empty ones (a button's icon columns), so a grid measured
   * and laid out at what it measured agree */
  int last = -1;
  for (int i = 0; cg && i < k; i++) {
    for (int c = it[i].c0; c < it[i].c0 + it[i].span; c++) {
      cg[c] = 1;
      last = c > last ? c : last;
    }
  }
  for (int i = 0; cg && i < ncols; i++) {
    cg[i] = cg[i] && i < last ? gap : 0;
  }
  if (!w || !cg || !pos || !items || !ws || !gaps ||
      widths(L, g, it, k, ncols, width, cg, measuring, w) != 0) {
    /* the columns don't fit: one under another, as blocks (in their
     * order, not their places) */
    qsort(it, (size_t)k, sizeof *it, gi_cmp);
    for (int i = 0; i < k; i++) {
      if (i > 0) {
        ctui_wm_markup_line_new(o, 0);
      }
      ctui_wm_markup_block(L, o, it[i].n, width);
    }
  } else {
    /* columns narrower than the grid: placed by justify-content */
    int used = 0;
    for (int i = 0; i < ncols; i++) {
      used += w[i] + cg[i];
    }
    int room = measuring || used >= width ? 0 : width - used;
    pos[0] = n->box.justify == CTUI_WM_CSS_JUSTIFY_CENTER ? room / 2
             : n->box.justify == CTUI_WM_CSS_JUSTIFY_END  ? room
                                                          : 0;
    for (int i = 0; i < ncols; i++) {
      pos[i + 1] = pos[i] + w[i] + cg[i];
    }
    /* by rows; rows an item spans are one band, laid out together */
    for (int i = 0, any = 0; i < k;) {
      int j = i + 1, end = it[i].row + it[i].rows;
      while (j < k && it[j].row < end) {
        end = it[j].row + it[j].rows > end ? it[j].row + it[j].rows : end;
        j++;
      }
      for (int gl = 0; any && gl < n->box.gap[0]; gl++) {
        ctui_wm_markup_line_new(o, 0);
      }
      any = 1;
      if (end - it[i].row > 1) {
        band(L, o, n, it + i, j - i, end - it[i].row, pos, cg, measuring);
        i = j;
        continue;
      }
      int m = 0;
      for (; i < j; i++, m++) {
        const GI *x = &it[i];
        items[m] = x->n;
        ws[m] = pos[x->c0 + x->span] - cg[x->c0 + x->span - 1] - pos[x->c0];
        if (m > 0) {
          const GI *p = &it[i - 1];
          gaps[m - 1] =
              pos[x->c0] - (pos[p->c0 + p->span] - cg[p->c0 + p->span - 1]);
        }
      }
      ctui_wm_markup_row(L, o, n, items, ws, m, pos[it[i - m].c0], gaps,
                         measuring);
    }
  }
  free(w);
  free(cg);
  free(pos);
  free(items);
  free(ws);
  free(gaps);
}
