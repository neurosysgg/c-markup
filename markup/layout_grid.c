#include "markup/layout_internal.h"

#include <stdlib.h>
#include <string.h>

/* CSS grids in cells (w3): a grid's children placed in its columns
 * (grid-template-columns, css.h's CTUI_WM_CSS_GRID) row by row, as CSS's
 * auto-placement does (sparse: a cursor that only goes forward), each
 * item by its grid-column / grid-area if it says (a line, a span, a
 * name); the columns sized from their tracks -- fixed, a percentage, the
 * content's (auto), minmax(), and the shares (fr) of what's left, a
 * share never under its least, no column under its widest word -- then
 * each row laid out as a flex row's
 * items are, at the widths of the columns they take. Rows are as high as
 * their highest item; an item spanning rows takes one. When even the
 * columns' least don't fit, the items go one under another. */

typedef struct {
  const MU_NODE *n;
  int order, at; /* CSS's order, then the document's */
  int c0, span;  /* the first column (0-based) and how many */
  int row;
} GI;

static int gi_cmp(const void *a, const void *b) {
  const GI *x = a, *y = b;
  return x->order != y->order ? (x->order > y->order) - (x->order < y->order)
                              : x->at - y->at;
}

/* name's line in g (end: an end's; a NAME-start / -end before a line
 * named so): 0 if it has none */
static int named(const CTUI_WM_CSS_GRID *g, uint32_t name, int end) {
  for (int pass = 0; pass < 2; pass++) {
    int kind = pass ? 0 : end ? 2 : 1;
    for (int i = 0; i < g->nlines; i++) {
      if (g->lines[i].name == name && g->lines[i].kind == kind) {
        return g->lines[i].line;
      }
    }
  }
  return 0;
}

/* line v (1 the first, negative from the end) of ncols columns' lines; 0
 * auto */
static int line_at(int v, int ncols) {
  return v > 0 ? v : v < 0 ? ncols + 2 + v : 0;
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

/* the items placed in ncols columns (it[].c0, span, row): the rows */
static int place(const CTUI_WM_CSS_GRID *g, GI *it, int k, int ncols) {
  int row = 0, col = 0;
  for (int i = 0; i < k; i++) {
    const MU_NODE *bx = ctui_wm_markup_item_box(it[i].n);
    int ls = 0, le = 0, span = 0;
    if (bx) {
      ls = line_at(bx->box.col_start, ncols);
      le = line_at(bx->box.col_end, ncols);
      span = bx->box.col_span;
      if (bx->box.col_name[0]) {
        int l = named(g, bx->box.col_name[0], 0);
        ls = l ? l : ls;
      }
      if (bx->box.col_name[1]) {
        int l = named(g, bx->box.col_name[1], 1);
        le = l ? l : le;
      }
    }
    int sp = span ? span : 1;
    if (ls && le) {
      sp = le > ls ? le - ls : ls > le ? ls - le : 1;
      ls = ls < le ? ls : le;
    } else if (le) {
      ls = le - sp > 0 ? le - sp : 1;
    }
    sp = sp > ncols ? ncols : sp;
    if (ls) {
      int c0 = ls - 1 < ncols ? ls - 1 : ncols - 1;
      sp = c0 + sp > ncols ? ncols - c0 : sp;
      if (c0 < col) {
        row++; /* its place is behind the cursor: the next row */
      }
      col = c0;
    } else if (col + sp > ncols) {
      row++;
      col = 0;
    }
    it[i].c0 = col;
    it[i].span = sp;
    it[i].row = row;
    col += sp;
    if (col >= ncols) {
      row++;
      col = 0;
    }
  }
  return col ? row + 1 : row;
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
  int measuring = MEASURING(width);
  /* at least a column between items, as in a flex row */
  int gap = n->box.gap[1] > 1 ? n->box.gap[1] : 1;
  int ncols = columns(g, width, gap, k, measuring);
  int nrows = place(g, it, k, ncols);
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
    /* the columns don't fit: one under another, as blocks */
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
    for (int r = 0, i = 0; r < nrows; r++) {
      int m = 0;
      for (; i < k && it[i].row == r; i++, m++) {
        const GI *x = &it[i];
        items[m] = x->n;
        ws[m] = pos[x->c0 + x->span] - cg[x->c0 + x->span - 1] - pos[x->c0];
        if (m > 0) {
          const GI *p = &it[i - 1];
          gaps[m - 1] =
              pos[x->c0] - (pos[p->c0 + p->span] - cg[p->c0 + p->span - 1]);
        }
      }
      if (m == 0) {
        continue;
      }
      if (r > 0) {
        for (int gl = 0; gl < n->box.gap[0]; gl++) {
          ctui_wm_markup_line_new(o, 0);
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
  free(it);
}
