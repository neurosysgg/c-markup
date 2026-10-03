#include "markup/css.h"
#include "markup/layout_internal.h"

#include "ctui.h"

#include <stdlib.h>
#include <string.h>

/* Tables at a width: the cells put on a grid (colspan, rowspan), each
 * column as wide as its widest cell would like (a spanning cell's want
 * shared out over its columns), narrowed to the width as the columns
 * share it; each cell laid out at its columns' width, the rows as tall
 * as their cells, and their lines zipped between the bars. */

/* a frame's edges along its cells' outer side, all four */
#define BOTH (CTUI_WM_MARKUP_FLUSH_ROWS | CTUI_WM_MARKUP_FLUSH_COLS)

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
static void table_flat(const MU_LAY *L, MU_OUT *o, const MU_NODE *n,
                       int width) {
  int first = 1;
  for (int r = 0; r < n->nkids; r++) {
    const MU_NODE *row = n->kids[r];
    for (int c = 0; c < row->nkids; c++) {
      const MU_NODE *cell = row->kids[c];
      if (ctui_wm_markup_empty(L, cell)) {
        continue;
      }
      if (!first) {
        ctui_wm_markup_line_new(o, 0);
      }
      first = 0;
      int from = o->nlines, mark = o->nframes;
      ctui_wm_markup_blocks(L, o, cell, width, 0);
      if (L->frames && cell->panel && !MEASURING(width) && o->nlines > from) {
        /* its background as a panel across the width (HN's bar) */
        ctui_wm_markup_frames_in(o, mark);
        ctui_wm_markup_frame(o, from, o->nlines - 1, 0, width,
                             CTUI_WM_CSS_BORDER_SOLID, 0, 1, BOTH);
        if (o->nframes > mark) {
          o->frames[o->nframes - 1].fill = cell->panel;
        }
      }
    }
  }
}

/* a cell on the grid: rows r0..r1, columns c0..c0 + cs - 1 */
typedef struct {
  const MU_NODE *n;
  int r0, r1, c0, cs;
  int w;    /* its columns' width, the bars between them in it */
  int down; /* its lines below its first row's top (vertical-align) */
  MU_OUT out;
} CELL;

typedef struct {
  CELL *cell;
  int ncells;
  int *at; /* rows x MU_MAX_COLS: the cell there, -1 none */
  int nrows, ncols;
  int w[MU_MAX_COLS];
} GRID;

static int grid_at(const GRID *g, int r, int c) {
  return g->at[(size_t)r * MU_MAX_COLS + (size_t)c];
}

/* 1 if a line divides columns c and c + 1 on row r: a cell ends there */
static int splits(const GRID *g, int r, int c) {
  return grid_at(g, r, c) < 0 || grid_at(g, r, c) != grid_at(g, r, c + 1);
}

/* n's cells on g: each in the first free column from its row's last
 * one, over its colspan x rowspan (cut where another is already, or the
 * table ends); 0, -1 without memory or when one would go past
 * MU_MAX_COLS */
static int grid_place(const MU_NODE *n, GRID *g) {
  memset(g, 0, sizeof *g);
  g->nrows = n->nkids;
  int total = 0;
  for (int r = 0; r < n->nkids; r++) {
    total += n->kids[r]->nkids;
  }
  g->cell = calloc((size_t)(total ? total : 1), sizeof *g->cell);
  g->at =
      malloc(sizeof *g->at * (size_t)(g->nrows ? g->nrows : 1) * MU_MAX_COLS);
  if (!g->cell || !g->at) {
    return -1;
  }
  for (size_t i = 0; i < (size_t)g->nrows * MU_MAX_COLS; i++) {
    g->at[i] = -1;
  }
  for (int r = 0; r < n->nkids; r++) {
    const MU_NODE *row = n->kids[r];
    int col = 0;
    for (int k = 0; k < row->nkids; k++) {
      while (col < MU_MAX_COLS && grid_at(g, r, col) >= 0) {
        col++;
      }
      const MU_NODE *x = row->kids[k];
      int cs = x->colspan > 1 ? x->colspan : 1;
      int rs = x->rowspan > 1 ? x->rowspan : 1;
      if (col + cs > MU_MAX_COLS) {
        return -1;
      }
      rs = r + rs > g->nrows ? g->nrows - r : rs;
      for (int c = 1; c < cs; c++) {
        if (grid_at(g, r, col + c) >= 0) {
          cs = c;
          break;
        }
      }
      CELL *cl = &g->cell[g->ncells];
      *cl = (CELL){.n = x, .r0 = r, .r1 = r + rs - 1, .c0 = col, .cs = cs};
      for (int q = r; q < r + rs; q++) {
        for (int c = col; c < col + cs; c++) {
          int *p = &g->at[(size_t)q * MU_MAX_COLS + (size_t)c];
          *p = *p < 0 ? g->ncells : *p;
        }
      }
      g->ncells++;
      col += cs;
      g->ncols = col > g->ncols ? col : g->ncols;
    }
  }
  /* a column no cell starts in is only a span's: none (a browser's is
   * as wide as nothing) */
  int map[MU_MAX_COLS + 1] = {0}, starts[MU_MAX_COLS] = {0}, nc = 0;
  for (int i = 0; i < g->ncells; i++) {
    starts[g->cell[i].c0] = 1;
  }
  for (int c = 0; c < g->ncols; c++) {
    map[c] = nc;
    nc += starts[c];
  }
  map[g->ncols] = nc;
  if (nc == g->ncols) {
    return 0;
  }
  for (size_t i = 0; i < (size_t)g->nrows * MU_MAX_COLS; i++) {
    g->at[i] = -1;
  }
  for (int i = 0; i < g->ncells; i++) {
    CELL *cl = &g->cell[i];
    int end = map[cl->c0 + cl->cs];
    cl->c0 = map[cl->c0];
    cl->cs = end - cl->c0;
    for (int q = cl->r0; q <= cl->r1; q++) {
      for (int c = cl->c0; c < cl->c0 + cl->cs; c++) {
        int *p = &g->at[(size_t)q * MU_MAX_COLS + (size_t)c];
        *p = *p < 0 ? i : *p;
      }
    }
  }
  g->ncols = nc;
  return 0;
}

static void grid_free(GRID *g) {
  for (int i = 0; g->cell && i < g->ncells; i++) {
    ctui_wm_markup_out_free(&g->cell[i].out);
  }
  free(g->cell);
  free(g->at);
}

/* a rule across the table above row r (r == nrows: below the last; the
 * rows on either side decide its joins) */
static void border(const MU_LAY *L, MU_OUT *o, const GRID *g, int r) {
  ctui_wm_markup_line_new(o, 0);
  int tw = 1;
  for (int c = 0; c < g->ncols; c++) {
    tw += g->w[c] + 3;
  }
  if (L->frames) {
    /* the table's frame runs through it: blank */
    ctui_wm_markup_repeat(o, " ", tw, CTUI_WM_MARKUP_TEXT);
    return;
  }
  int top = r == 0, bottom = r == g->nrows;
  const char *l = top ? "┌" : bottom ? "└" : "├";
  const char *e = top ? "┐" : bottom ? "┘" : "┤";
  ctui_wm_markup_run_add(o, l, strlen(l), CTUI_WM_MARKUP_MARK, 0, -1);
  for (int c = 0; c < g->ncols; c++) {
    ctui_wm_markup_repeat(o, "─", g->w[c] + 2, CTUI_WM_MARKUP_MARK);
    const char *j = e;
    if (c + 1 < g->ncols) {
      int up = !top && splits(g, r - 1, c), dn = !bottom && splits(g, r, c);
      j = up && dn ? "┼" : up ? "┴" : dn ? "┬" : "─";
    }
    ctui_wm_markup_run_add(o, j, strlen(j), CTUI_WM_MARKUP_MARK, 0, -1);
  }
}

void ctui_wm_markup_table(const MU_LAY *L, MU_OUT *o, const MU_NODE *n,
                          int width) {
  GRID g;
  if (grid_place(n, &g) != 0) {
    grid_free(&g);
    table_flat(L, o, n, width);
    return;
  }
  int ncols = g.ncols;
  if (ncols == 0) {
    grid_free(&g);
    return;
  }
  int avail = width - (ncols + 1) - 2 * ncols;
  if (ncols == 1 || has_table(n) || avail < ncols * 3) {
    grid_free(&g);
    table_flat(L, o, n, width);
    return;
  }
  /* each column's natural width: its widest cell laid out unwrapped; a
   * spanning cell wider than its columns widens them all alike */
  int nat[MU_MAX_COLS] = {0}, *w = g.w;
  for (int pass = 0; pass < 2; pass++) {
    for (int i = 0; i < g.ncells; i++) {
      CELL *cl = &g.cell[i];
      if ((cl->cs > 1) != pass) {
        continue;
      }
      int cw = ctui_wm_markup_natural(L, cl->n) - 3 * (cl->cs - 1);
      for (int c = cl->c0; c < cl->c0 + cl->cs; c++) {
        cw -= nat[c];
      }
      for (int c = 0; c < cl->cs && cw > 0; c++) {
        nat[cl->c0 + c] += cw / cl->cs + (c < cw % cl->cs);
      }
    }
  }
  ctui_wm_markup_share(nat, ncols, avail, w);
  /* each cell laid out at its columns' width; each row as tall as its
   * cells, one spanning rows making its last one taller if it has to */
  int *h = calloc((size_t)g.nrows + 1, sizeof *h);
  int *top_of = calloc((size_t)g.nrows + 1, sizeof *top_of);
  int *first = calloc((size_t)g.nrows + 1, sizeof *first); /* its line */
  if (!h || !top_of || !first) {
    free(h);
    free(top_of);
    free(first);
    grid_free(&g);
    table_flat(L, o, n, width);
    return;
  }
  for (int r = 0; r < g.nrows; r++) {
    h[r] = 1;
  }
  for (int pass = 0; pass < 2; pass++) {
    for (int i = 0; i < g.ncells; i++) {
      CELL *cl = &g.cell[i];
      if ((cl->r1 > cl->r0) != pass) {
        continue;
      }
      cl->w = 3 * (cl->cs - 1);
      for (int c = cl->c0; c < cl->c0 + cl->cs; c++) {
        cl->w += w[c];
      }
      ctui_wm_markup_blocks(L, &cl->out, cl->n, cl->w, 0);
      int room = 0;
      for (int r = cl->r0; r <= cl->r1; r++) {
        room += h[r];
      }
      if (cl->out.nlines > room) {
        h[cl->r1] += cl->out.nlines - room;
      }
    }
  }
  for (int r = 0; r < g.nrows; r++) {
    top_of[r + 1] = top_of[r] + h[r];
  }
  for (int i = 0; i < g.ncells; i++) {
    CELL *cl = &g.cell[i];
    int va = cl->n->valign;
    int room = top_of[cl->r1 + 1] - top_of[cl->r0] - cl->out.nlines;
    cl->down = va == CTUI_WM_CSS_VALIGN_MIDDLE   ? room / 2
               : va == CTUI_WM_CSS_VALIGN_BOTTOM ? room
                                                 : 0;
  }
  /* drawn (frames): the table raised round its cells, each sunken
   * (Netscape's); collapsed borders a flat line each */
  int framed = L->frames && !MEASURING(width);
  const char *bar = framed ? " " : "│";
  int bar_role = framed ? CTUI_WM_MARKUP_TEXT : CTUI_WM_MARKUP_MARK;
  int top = o->nlines, mark = o->nframes;
  /* collapsed and drawn: the cells' own lines are its edges, flush on
   * their rows -- no rows above and below for them */
  int edge_rows = !(framed && n->box.collapse);
  if (edge_rows) {
    border(L, o, &g, 0);
  }
  for (int r = 0; r < g.nrows; r++) {
    int row_mark = o->nframes;
    first[r] = o->nlines;
    for (int row_li = 0; row_li < h[r]; row_li++) {
      ctui_wm_markup_line_new(o, 0);
      ctui_wm_markup_run_add(o, bar, strlen(bar), bar_role, 0, -1);
      for (int c = 0; c < ncols;) {
        int k = grid_at(&g, r, c);
        CELL *cl = k >= 0 ? &g.cell[k] : NULL;
        int cw = cl ? cl->w : w[c];
        int li = cl ? top_of[r] - top_of[cl->r0] + row_li - cl->down : -1;
        int has = cl && li >= 0 && li < cl->out.nlines;
        int lw = has ? ctui_wm_markup_line_width(&cl->out, li) : 0;
        int gap = cw - lw > 0 ? cw - lw : 0;
        int align = n->align[c];
        int before = align == MU_ALIGN_RIGHT    ? gap
                     : align == MU_ALIGN_CENTER ? gap / 2
                                                : 0;
        ctui_wm_markup_repeat(o, " ", 1 + before, CTUI_WM_MARKUP_TEXT);
        if (has) {
          ctui_wm_markup_copy_line(o, &cl->out, li);
          o->lines[o->nlines - 1].fill = 0;
        }
        ctui_wm_markup_repeat(o, " ", gap - before + 1, CTUI_WM_MARKUP_TEXT);
        ctui_wm_markup_run_add(o, bar, strlen(bar), bar_role, 0, -1);
        c += cl ? cl->cs : 1;
      }
    }
    if (framed) {
      /* the cells ending on this row, sunken round their rows */
      ctui_wm_markup_frames_in(o, row_mark);
      for (int i = 0; i < g.ncells; i++) {
        const CELL *cl = &g.cell[i];
        if (cl->r1 != r) {
          continue;
        }
        int at = 1;
        for (int c = 0; c < cl->c0; c++) {
          at += w[c] + 3;
        }
        int was = o->nframes;
        if (n->box.collapse) {
          /* a line between cells, shared: through the bars' columns,
           * the row above's bottom its top */
          ctui_wm_markup_frame(o, first[cl->r0], o->nlines - 1, at - 1,
                               cl->w + 4, CTUI_WM_CSS_BORDER_SOLID,
                               cl->r0 ? 0xf & ~(1 << CTUI_WM_CSS_TOP) : 0xf, 1,
                               CTUI_WM_MARKUP_FLUSH_ROWS);
        } else {
          ctui_wm_markup_frame(o, first[cl->r0], o->nlines - 1, at, cl->w + 2,
                               CTUI_WM_CSS_BORDER_INSET, 0xf, 1, BOTH);
        }
        if (o->nframes > was) {
          o->frames[o->nframes - 1].fill = cl->n->panel;
        }
      }
    } else if (!framed && n->kids[r]->header && r + 1 < g.nrows) {
      border(L, o, &g, r + 1);
    }
  }
  if (edge_rows) {
    border(L, o, &g, g.nrows);
  }
  if (framed && !n->box.collapse) {
    int tw = 1;
    for (int c = 0; c < ncols; c++) {
      tw += w[c] + 3;
    }
    ctui_wm_markup_frames_in(o, mark);
    ctui_wm_markup_frame(o, top, o->nlines - 1, 0, tw,
                         CTUI_WM_CSS_BORDER_OUTSET, 0xf, 2, 0);
  }
  free(first);
  free(h);
  free(top_of);
  grid_free(&g);
}
