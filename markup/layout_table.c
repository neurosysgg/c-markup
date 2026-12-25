#include "markup/css.h"
#include "markup/layout_internal.h"

#include <stdlib.h>
#include <string.h>

/* Tables at a width: the cells put on a grid (colspan, rowspan), each
 * column as wide as its widest cell would like (a spanning cell's want
 * shared out over its columns), narrowed to the width as the columns
 * share it; each cell laid out at its columns' width, the rows as tall
 * as their cells, and their lines zipped between the bars. */

/* a frame's edges along its cells' outer side, all four */
#define BOTH (CMARKUP_FLUSH_ROWS | CMARKUP_FLUSH_COLS)

static int has_table(const MU_NODE *node) {
  for (int i = 0; i < node->nkids; i++) {
    if (node->kids[i]->type == MU_TABLE || has_table(node->kids[i])) {
      return 1;
    }
  }

  return 0;
}

/* a table used for layout (one column, tables in cells: mail) or too
 * narrow to draw: its cells one after another */
static void table_flat(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                       int width) {
  int first = 1;
  for (int r = 0; r < node->nkids; r++) {
    const MU_NODE *row = node->kids[r];
    for (int c = 0; c < row->nkids; c++) {
      const MU_NODE *cell = row->kids[c];
      if (cmarkup_empty(layout, cell)) {
        continue;
      }

      if (!first) {
        cmarkup_line_new(out, 0);
      }

      first = 0;
      int from = out->nlines;
      int mark = out->nframes;

      cmarkup_blocks(layout, out, cell, width, 0);
      if (layout->frames && cell->panel && !MEASURING(width) &&
          out->nlines > from) {
        /* its background as a panel across the width (HN's bar) */
        cmarkup_frames_in(out, mark);
        cmarkup_frame(out, from, out->nlines - 1, 0, width,
                      CMARKUP_CSS_BORDER_SOLID, 0, 1, BOTH);

        if (out->nframes > mark) {
          out->frames[out->nframes - 1].fill = cell->panel;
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

static int grid_at(const GRID *grid, int row, int col) {
  return grid->at[(size_t)row * MU_MAX_COLS + (size_t)col];
}

/* 1 if a line divides columns col and col + 1 on row: a cell ends there */
static int splits(const GRID *grid, int row, int col) {
  return grid_at(grid, row, col) < 0 ||
         grid_at(grid, row, col) != grid_at(grid, row, col + 1);
}

/* node's cells on grid: each in the first free column from its row's last
 * one, over its colspan x rowspan (cut where another is already, or the
 * table ends); 0, -1 without memory or when one would go past
 * MU_MAX_COLS */
static int grid_place(const MU_NODE *node, GRID *grid) {
  memset(grid, 0, sizeof *grid);
  grid->nrows = node->nkids;
  int total = 0;

  for (int r = 0; r < node->nkids; r++) {
    total += node->kids[r]->nkids;
  }

  grid->cell = calloc((size_t)(total ? total : 1), sizeof *grid->cell);
  grid->at = malloc(sizeof *grid->at * (size_t)(grid->nrows ? grid->nrows : 1) *
                    MU_MAX_COLS);

  if (!grid->cell || !grid->at) {
    return -1;
  }

  for (size_t i = 0; i < (size_t)grid->nrows * MU_MAX_COLS; i++) {
    grid->at[i] = -1;
  }

  for (int r = 0; r < node->nkids; r++) {
    const MU_NODE *row = node->kids[r];
    int col = 0;

    for (int k = 0; k < row->nkids; k++) {
      while (col < MU_MAX_COLS && grid_at(grid, r, col) >= 0) {
        col++;
      }

      const MU_NODE *node_cell = row->kids[k];
      int colspan = node_cell->colspan > 1 ? node_cell->colspan : 1;
      int rowspan = node_cell->rowspan > 1 ? node_cell->rowspan : 1;

      if (col + colspan > MU_MAX_COLS) {
        return -1;
      }

      rowspan = r + rowspan > grid->nrows ? grid->nrows - r : rowspan;
      for (int c = 1; c < colspan; c++) {
        if (grid_at(grid, r, col + c) >= 0) {
          colspan = c;
          break;
        }
      }

      CELL *cell = &grid->cell[grid->ncells];
      *cell = (CELL){.n = node_cell,
                     .r0 = r,
                     .r1 = r + rowspan - 1,
                     .c0 = col,
                     .cs = colspan};

      for (int at_row = r; at_row < r + rowspan; at_row++) {
        for (int c = col; c < col + colspan; c++) {
          int *slot = &grid->at[(size_t)at_row * MU_MAX_COLS + (size_t)c];
          *slot = *slot < 0 ? grid->ncells : *slot;
        }
      }

      grid->ncells++;
      col += colspan;
      grid->ncols = col > grid->ncols ? col : grid->ncols;
    }
  }

  /* a column no cell starts in is only a span's: none (a browser's is
   * as wide as nothing) */
  int map[MU_MAX_COLS + 1] = {0};
  int starts[MU_MAX_COLS] = {0};
  int nkept = 0;

  for (int i = 0; i < grid->ncells; i++) {
    starts[grid->cell[i].c0] = 1;
  }

  for (int c = 0; c < grid->ncols; c++) {
    map[c] = nkept;
    nkept += starts[c];
  }

  map[grid->ncols] = nkept;
  if (nkept == grid->ncols) {
    return 0;
  }

  for (size_t i = 0; i < (size_t)grid->nrows * MU_MAX_COLS; i++) {
    grid->at[i] = -1;
  }

  for (int i = 0; i < grid->ncells; i++) {
    CELL *cell = &grid->cell[i];
    int end = map[cell->c0 + cell->cs];

    cell->c0 = map[cell->c0];
    cell->cs = end - cell->c0;

    for (int at_row = cell->r0; at_row <= cell->r1; at_row++) {
      for (int c = cell->c0; c < cell->c0 + cell->cs; c++) {
        int *slot = &grid->at[(size_t)at_row * MU_MAX_COLS + (size_t)c];
        *slot = *slot < 0 ? i : *slot;
      }
    }
  }

  grid->ncols = nkept;
  return 0;
}

static void grid_free(GRID *grid) {
  for (int i = 0; grid->cell && i < grid->ncells; i++) {
    cmarkup_out_free(&grid->cell[i].out);
  }

  free(grid->cell);
  free(grid->at);
}

/* a rule across the table above row (row == nrows: below the last; the
 * rows on either side decide its joins) */
static void border(const MU_LAY *layout, MU_OUT *out, const GRID *grid,
                   int row) {
  cmarkup_line_new(out, 0);
  int table_w = 1;

  for (int c = 0; c < grid->ncols; c++) {
    table_w += grid->w[c] + 3;
  }

  if (layout->frames) {
    /* the table's frame runs through it: blank */
    cmarkup_repeat(out, " ", table_w, CMARKUP_TEXT);
    return;
  }

  int top = row == 0;
  int bottom = row == grid->nrows;
  const char *left = top ? "┌" : bottom ? "└" : "├";
  const char *right = top ? "┐" : bottom ? "┘" : "┤";

  cmarkup_run_add(out, left, strlen(left), CMARKUP_MARK, 0, -1);
  for (int c = 0; c < grid->ncols; c++) {
    cmarkup_repeat(out, "─", grid->w[c] + 2, CMARKUP_MARK);
    const char *join = right;

    if (c + 1 < grid->ncols) {
      int up = !top && splits(grid, row - 1, c);
      int down = !bottom && splits(grid, row, c);

      join = up && down ? "┼" : up ? "┴" : down ? "┬" : "─";
    }

    cmarkup_run_add(out, join, strlen(join), CMARKUP_MARK, 0, -1);
  }
}

void cmarkup_table(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                   int width) {
  GRID grid;
  if (grid_place(node, &grid) != 0) {
    grid_free(&grid);
    table_flat(layout, out, node, width);
    return;
  }

  int ncols = grid.ncols;
  if (ncols == 0) {
    grid_free(&grid);
    return;
  }

  int avail = width - (ncols + 1) - 2 * ncols;
  if (ncols == 1 || has_table(node) || avail < ncols * 3) {
    grid_free(&grid);
    table_flat(layout, out, node, width);
    return;
  }

  /* each column's natural width: its widest cell laid out unwrapped; a
   * spanning cell wider than its columns widens them all alike */
  int nat[MU_MAX_COLS] = {0};
  int *col_widths = grid.w;

  for (int pass = 0; pass < 2; pass++) {
    for (int i = 0; i < grid.ncells; i++) {
      CELL *cell = &grid.cell[i];
      if ((cell->cs > 1) != pass) {
        continue;
      }

      int want = cmarkup_natural(layout, cell->n) - 3 * (cell->cs - 1);
      for (int c = cell->c0; c < cell->c0 + cell->cs; c++) {
        want -= nat[c];
      }

      for (int c = 0; c < cell->cs && want > 0; c++) {
        nat[cell->c0 + c] += want / cell->cs + (c < want % cell->cs);
      }
    }
  }

  cmarkup_share(nat, ncols, avail, col_widths);
  /* each cell laid out at its columns' width; each row as tall as its
   * cells, one spanning rows making its last one taller if it has to */
  int *heights = calloc((size_t)grid.nrows + 1, sizeof *heights);
  int *top_of = calloc((size_t)grid.nrows + 1, sizeof *top_of);
  int *first = calloc((size_t)grid.nrows + 1, sizeof *first); /* its line */

  if (!heights || !top_of || !first) {
    free(heights);
    free(top_of);
    free(first);
    grid_free(&grid);
    table_flat(layout, out, node, width);

    return;
  }

  for (int r = 0; r < grid.nrows; r++) {
    heights[r] = 1;
  }

  for (int pass = 0; pass < 2; pass++) {
    for (int i = 0; i < grid.ncells; i++) {
      CELL *cell = &grid.cell[i];
      if ((cell->r1 > cell->r0) != pass) {
        continue;
      }

      cell->w = 3 * (cell->cs - 1);
      for (int c = cell->c0; c < cell->c0 + cell->cs; c++) {
        cell->w += col_widths[c];
      }

      cmarkup_blocks(layout, &cell->out, cell->n, cell->w, 0);
      int room = 0;

      for (int r = cell->r0; r <= cell->r1; r++) {
        room += heights[r];
      }

      if (cell->out.nlines > room) {
        heights[cell->r1] += cell->out.nlines - room;
      }
    }
  }

  for (int r = 0; r < grid.nrows; r++) {
    top_of[r + 1] = top_of[r] + heights[r];
  }

  for (int i = 0; i < grid.ncells; i++) {
    CELL *cell = &grid.cell[i];
    int valign = cell->n->valign;
    int room = top_of[cell->r1 + 1] - top_of[cell->r0] - cell->out.nlines;

    cell->down = valign == CMARKUP_CSS_VALIGN_MIDDLE   ? room / 2
                 : valign == CMARKUP_CSS_VALIGN_BOTTOM ? room
                                                       : 0;
  }

  /* drawn (frames): the table raised round its cells, each sunken
   * (Netscape's); collapsed borders a flat line each */
  int framed = layout->frames && !MEASURING(width);
  const char *bar = framed ? " " : "│";
  int bar_role = framed ? CMARKUP_TEXT : CMARKUP_MARK;
  int top = out->nlines;
  int mark = out->nframes;
  /* collapsed and drawn: the cells' own lines are its edges, flush on
   * their rows -- no rows above and below for them */
  int edge_rows = !(framed && node->box.collapse);

  if (edge_rows) {
    border(layout, out, &grid, 0);
  }

  for (int r = 0; r < grid.nrows; r++) {
    int row_mark = out->nframes;
    first[r] = out->nlines;

    for (int row_li = 0; row_li < heights[r]; row_li++) {
      cmarkup_line_new(out, 0);
      cmarkup_run_add(out, bar, strlen(bar), bar_role, 0, -1);

      for (int c = 0; c < ncols;) {
        int cell_at = grid_at(&grid, r, c);
        CELL *cell = cell_at >= 0 ? &grid.cell[cell_at] : NULL;
        int cell_w = cell ? cell->w : col_widths[c];
        int li = cell ? top_of[r] - top_of[cell->r0] + row_li - cell->down : -1;
        int has_text = cell && li >= 0 && li < cell->out.nlines;
        int line_w = has_text ? cmarkup_line_width(&cell->out, li) : 0;
        int gap = cell_w - line_w > 0 ? cell_w - line_w : 0;
        int align = node->align[c];
        int before = align == MU_ALIGN_RIGHT    ? gap
                     : align == MU_ALIGN_CENTER ? gap / 2
                                                : 0;

        cmarkup_repeat(out, " ", 1 + before, CMARKUP_TEXT);
        if (has_text) {
          cmarkup_copy_line(out, &cell->out, li);
          out->lines[out->nlines - 1].fill = 0;
        }

        cmarkup_repeat(out, " ", gap - before + 1, CMARKUP_TEXT);
        cmarkup_run_add(out, bar, strlen(bar), bar_role, 0, -1);
        c += cell ? cell->cs : 1;
      }
    }

    if (framed) {
      /* the cells ending on this row, sunken round their rows */
      cmarkup_frames_in(out, row_mark);
      for (int i = 0; i < grid.ncells; i++) {
        const CELL *cell = &grid.cell[i];
        if (cell->r1 != r) {
          continue;
        }

        int at = 1;
        for (int c = 0; c < cell->c0; c++) {
          at += col_widths[c] + 3;
        }

        int was = out->nframes;
        if (node->box.collapse) {
          /* a line between cells, shared: through the bars' columns,
           * the row above's bottom its top */
          cmarkup_frame(out, first[cell->r0], out->nlines - 1, at - 1,
                        cell->w + 4, CMARKUP_CSS_BORDER_SOLID,
                        cell->r0 ? 0xf & ~(1 << CMARKUP_CSS_TOP) : 0xf, 1,
                        CMARKUP_FLUSH_ROWS);
        }

        else {
          cmarkup_frame(out, first[cell->r0], out->nlines - 1, at, cell->w + 2,
                        CMARKUP_CSS_BORDER_INSET, 0xf, 1, BOTH);
        }

        if (out->nframes > was) {
          out->frames[out->nframes - 1].fill = cell->n->panel;
        }
      }
    }

    else if (!framed && node->kids[r]->header && r + 1 < grid.nrows) {
      border(layout, out, &grid, r + 1);
    }
  }

  if (edge_rows) {
    border(layout, out, &grid, grid.nrows);
  }

  if (framed && !node->box.collapse) {
    int table_w = 1;
    for (int c = 0; c < ncols; c++) {
      table_w += col_widths[c] + 3;
    }

    cmarkup_frames_in(out, mark);
    cmarkup_frame(out, top, out->nlines - 1, 0, table_w,
                  CMARKUP_CSS_BORDER_OUTSET, 0xf, 2, 0);
  }

  free(first);
  free(heights);
  free(top_of);
  grid_free(&grid);
}
