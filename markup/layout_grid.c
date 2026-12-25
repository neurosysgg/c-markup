#include "markup/layout_internal.h"

#include <stdlib.h>
#include <string.h>

/* CSS grids in cells (w3): a grid's children placed in its columns
 * (grid-template-columns, css.h's CMARKUP_CSS_GRID) and rows, as CSS's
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
  const GI *left = a;
  const GI *right = b;
  return left->order != right->order
             ? (left->order > right->order) - (left->order < right->order)
             : left->at - right->at;
}

/* placed: by row, then column */
static int gi_place_cmp(const void *a, const void *b) {
  const GI *left = a;
  const GI *right = b;
  return left->row != right->row ? left->row - right->row
         : left->c0 != right->c0 ? left->c0 - right->c0
                                 : gi_cmp(a, b);
}

/* name's line in grid (end: an end's; a NAME-start / -end before a line
 * named so; row: between rows): 0 if it has none */
static int named(const CMARKUP_CSS_GRID *grid, uint32_t name, int end,
                 int row) {
  for (int pass = 0; pass < 2; pass++) {
    int kind = pass ? 0 : end ? 2 : 1;
    for (int i = 0; i < grid->nlines; i++) {
      if (grid->lines[i].name == name && grid->lines[i].kind == kind &&
          grid->lines[i].row == row) {
        return grid->lines[i].line;
      }
    }
  }

  return 0;
}

/* the given line (1 the first, negative from the end) of ntracks tracks'
 * lines; 0 auto */
static int line_at(int line, int ntracks) {
  int from_start = line < 0 ? ntracks + 2 + line : line;
  return line == 0 ? 0 : from_start < 1 ? 1 : from_start;
}

/* the track size of kind (lo or hi; a percentage off columns more) in
 * columns for a grid width wide (-1: the content's, a share's) */
static int sized(int size, int off, int kind, int width) {
  int pct_cols = width * size / 100 + off;
  return kind == CMARKUP_CSS_TRACK_CELLS ? size
         : kind == CMARKUP_CSS_TRACK_PCT ? (pct_cols > 0 ? pct_cols : 0)
                                         : -1;
}

/* how many columns: the tracks, or an auto-fill / auto-fit pattern as
 * often as it fits (nitems items: auto-fit no more than they fill) */
static int columns(const CMARKUP_CSS_GRID *grid, int width, int gap, int nitems,
                   int measuring) {
  if (!grid->fill || grid->n == 0) {
    return grid->n;
  }

  int least = 0;
  for (int i = 0; i < grid->n; i++) {
    int lo = sized(grid->t[i].lo, grid->t[i].lo_off, grid->t[i].lo_kind, width);
    int hi = sized(grid->t[i].hi, grid->t[i].hi_off, grid->t[i].hi_kind, width);

    /* a pattern's track repeats by its least, or else its most */
    least += (lo > 0 ? lo : hi > 0 ? hi : 1) + gap;
  }

  int per = grid->n; /* > 0 */
  int reps = measuring   ? (nitems + per - 1) / per
             : least > 0 ? (width + gap) / least
                         : 1;

  if (grid->fill == 2) {
    int need = (nitems + per - 1) / per;
    reps = reps > need ? need : reps;
  }

  reps = reps < 1 ? 1 : reps;
  int ncols = reps * grid->n;
  return ncols > 64 ? 64 / grid->n * grid->n : ncols;
}

/* an item's place along one axis from its lines (start, end: 0 auto, by name
 * if names[] is found) and span among ntracks tracks: *at its first track
 * (0-based; -1 auto), *spanned how many */
static void lines(const CMARKUP_CSS_GRID *grid, int start, int end, int span,
                  const uint32_t *names, int row, int ntracks, int *at,
                  int *spanned) {
  int first = line_at(start, ntracks);
  int last = line_at(end, ntracks);

  if (names[0]) {
    int by_name = named(grid, names[0], 0, row);
    first = by_name ? by_name : first;
  }

  if (names[1]) {
    int by_name = named(grid, names[1], 1, row);
    last = by_name ? by_name : last;
  }

  *spanned = span ? span : 1;
  if (first && last) {
    *spanned = last > first ? last - first : first > last ? first - last : 1;
    first = first < last ? first : last;
  }

  else if (last) {
    first = last - *spanned > 0 ? last - *spanned : 1;
  }

  *at = first ? first - 1 : -1;
}

/* the cells taken: rows x ncols, grown as rows are needed */
typedef struct {
  char *c;
  int rows, ncols;
} TAKEN;

static int taken_grow(TAKEN *taken, int rows) {
  if (rows <= taken->rows) {
    return 0;
  }

  int cap = rows > 2 * taken->rows ? rows : 2 * taken->rows;
  char *cells = realloc(taken->c, (size_t)cap * (size_t)taken->ncols);

  if (!cells) {
    return -1;
  }

  memset(cells + (size_t)taken->rows * (size_t)taken->ncols, 0,
         (size_t)(cap - taken->rows) * (size_t)taken->ncols);
  taken->c = cells;
  taken->rows = cap;

  return 0;
}

/* 1 if item's cells at row, col are free */
static int fits(TAKEN *taken, const GI *item, int row, int col) {
  if (taken_grow(taken, row + item->rows) != 0) {
    return 1; /* out of memory: overlapping beats looping */
  }

  for (int i = row; i < row + item->rows; i++) {
    for (int j = col; j < col + item->span; j++) {
      if (taken->c[i * taken->ncols + j]) {
        return 0;
      }
    }
  }

  return 1;
}

static void take(TAKEN *taken, GI *item, int row, int col) {
  item->row = row;
  item->c0 = col;

  if (taken_grow(taken, row + item->rows) != 0) {
    return;
  }

  for (int i = row; i < row + item->rows; i++) {
    memset(taken->c + i * taken->ncols + col, 1, (size_t)item->span);
  }
}

/* rows past this many are one more (an item at row 1000 or spanning 64
 * stays bounded) */
#define GRID_ROWS 256

/* the items placed in ncols columns (items[].c0, span, row, rows), as CSS's
 * auto-placement: those whose row is said first (their column too, or
 * the first free one in it), then the rest by a cursor going forward --
 * a column said behind it starts a row: the rows */
static int place(const CMARKUP_CSS_GRID *grid, GI *items, int nitems,
                 int ncols) {
  TAKEN taken = {.ncols = ncols};
  int nrow = grid->nrows;

  for (int i = 0; i < nitems; i++) {
    static const uint32_t none[2];
    const MU_NODE *box_node = cmarkup_item_box(items[i].n);
    const CMARKUP_CSS_BOX *box = box_node ? &box_node->box : NULL;

    lines(grid, box ? box->col_start : 0, box ? box->col_end : 0,
          box ? box->col_span : 0, box ? box->col_name : none, 0, ncols,
          &items[i].c0, &items[i].span);
    lines(grid, box ? box->row_start : 0, box ? box->row_end : 0,
          box ? box->row_span : 0, box ? box->row_name : none, 1, nrow,
          &items[i].row, &items[i].rows);
    GI *item = &items[i];

    item->span = item->span > ncols ? ncols : item->span;
    if (item->c0 >= ncols) {
      item->c0 = ncols - 1;
    }

    if (item->c0 >= 0 && item->c0 + item->span > ncols) {
      item->span = ncols - item->c0;
    }

    item->row = item->row >= GRID_ROWS ? GRID_ROWS - 1 : item->row;
    item->rows = item->rows > GRID_ROWS / 4 ? GRID_ROWS / 4 : item->rows;
  }

  /* the rows said: there (a column said, or each row's own cursor) */
  int *next_free = calloc(GRID_ROWS, sizeof *next_free);
  for (int i = 0; next_free && i < nitems; i++) {
    GI *item = &items[i];
    if (item->row < 0) {
      continue;
    }

    int at_col = item->c0;
    if (at_col < 0) {
      for (at_col = next_free[item->row];
           at_col + item->span <= ncols &&
           !fits(&taken, item, item->row, at_col);
           at_col++) {
      }

      at_col = at_col + item->span <= ncols ? at_col : ncols - item->span;
      next_free[item->row] = at_col + item->span;
    }

    take(&taken, item, item->row, at_col);
  }

  free(next_free);
  /* the rest: from the cursor */
  int row = 0;
  int col = 0;
  int end = 0;

  for (int i = 0; i < nitems; i++) {
    GI *item = &items[i];
    if (item->row >= 0 && item->c0 >= 0) {
      end = item->row + item->rows > end ? item->row + item->rows : end;
      continue;
    }

    if (item->c0 >= 0) {
      if (item->c0 < col) {
        row++; /* its place is behind the cursor: the next row */
      }

      col = item->c0;
      while (row < GRID_ROWS && !fits(&taken, item, row, col)) {
        row++;
      }
    }

    else {
      while (row < GRID_ROWS &&
             (col + item->span > ncols || !fits(&taken, item, row, col))) {
        if (++col + item->span > ncols) {
          row++;
          col = 0;
        }
      }
    }

    take(&taken, item, row < GRID_ROWS ? row : GRID_ROWS - 1, col);
    end = item->row + item->rows > end ? item->row + item->rows : end;
    col += item->span;
  }

  free(taken.c);
  return end;
}

/* the fr tracks' widths from left columns: each its share, a share
 * under its least kept at that and the rest shared again (CSS's "find
 * the size of an fr") */
static void shares(const int *fr, const int *lo, int *col_widths, int ncols,
                   int left) {
  char *fixed = calloc((size_t)ncols, 1);
  if (!fixed) {
    return;
  }

  for (int again = 1; again;) {
    again = 0;
    int weight = 0;
    int room = left;

    for (int i = 0; i < ncols; i++) {
      if (fr[i] > 0 && !fixed[i]) {
        weight += fr[i];
      }

      else if (fr[i] > 0) {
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

    int given = 0;
    int last = -1;

    room = room < 0 ? 0 : room;
    for (int i = 0; i < ncols; i++) {
      if (fr[i] > 0 && !fixed[i]) {
        col_widths[i] = room * fr[i] / weight;
        given += col_widths[i];
        last = i;
      }
    }

    if (last >= 0) {
      col_widths[last] += room - given;
    }
  }

  for (int i = 0; i < ncols; i++) {
    if (fr[i] > 0 && fixed[i]) {
      col_widths[i] = lo[i];
    }
  }

  free(fixed);
}

/* the columns' widths col_widths[0..ncols) in width, col_gaps[i] columns
 * after the i-th (measuring: each as wide as what it holds): 0, or -1 when
 * their least don't fit side by side */
static int widths(const MU_LAY *layout, const CMARKUP_CSS_GRID *grid,
                  const GI *items, int nitems, int ncols, int width,
                  const int *col_gaps, int measuring, int *col_widths) {
  int *lo = calloc((size_t)ncols, sizeof *lo);
  int *hi = calloc((size_t)ncols, sizeof *hi);
  int *fr = calloc((size_t)ncols, sizeof *fr);
  int *nat = calloc((size_t)ncols, sizeof *nat);
  int *word = calloc((size_t)ncols, sizeof *word);
  int *content = calloc((size_t)ncols, sizeof *content);
  int rc = 0;

  if (!lo || !hi || !fr || !nat || !word || !content) {
    rc = -1;
    goto out;
  }

  /* what the items in one column each hold: their widest word, all of
   * them on one line; for an auto column an item's own width is both
   * (GitHub's sidebar: width: 256px), never under its widest word */
  for (int i = 0; i < nitems; i++) {
    if (items[i].span == 1) {
      int at_col = items[i].c0;
      int word_w = cmarkup_longest(layout, items[i].n);
      int nat_w = cmarkup_natural(layout, items[i].n);
      int content_w = word_w;
      const MU_NODE *box_node = cmarkup_item_box(items[i].n);
      const CMARKUP_CSS_SIZE *size = box_node ? &box_node->box.width : NULL;

      if (size && size->v >= 0 && !size->pct) {
        content_w = nat_w = size->v > word_w ? size->v : word_w;
      }

      word[at_col] = word_w > word[at_col] ? word_w : word[at_col];
      content[at_col] =
          content_w > content[at_col] ? content_w : content[at_col];
      nat[at_col] = nat_w > nat[at_col] ? nat_w : nat[at_col];
    }
  }

  int avail = width;
  for (int i = 0; i < ncols; i++) {
    avail -= col_gaps[i];
  }

  for (int i = 0; i < ncols; i++) {
    const CMARKUP_CSS_TRACK *track = &grid->t[i % grid->n];
    lo[i] = track->lo_kind == CMARKUP_CSS_TRACK_AUTO
                ? content[i]
                : sized(track->lo, track->lo_off, track->lo_kind, avail);
    /* never under its widest word (a picture's alt text, a name): words
     * aren't cut here, a flex row's items aren't either */
    lo[i] = lo[i] >= word[i] ? lo[i] : word[i];
    hi[i] = track->hi_kind == CMARKUP_CSS_TRACK_MIN
                ? word[i]
                : sized(track->hi, track->hi_off, track->hi_kind, avail);

    if (track->hi_kind == CMARKUP_CSS_TRACK_FR) {
      fr[i] = track->hi > 0 ? track->hi : 0;
      hi[i] = fr[i] ? -1 : lo[i]; /* 0fr: its least */
    }

    else if (hi[i] < 0) {
      hi[i] = nat[i] < avail ? nat[i] : avail;
    }

    hi[i] = hi[i] >= 0 && hi[i] < lo[i] ? lo[i] : hi[i];
  }

  if (measuring) {
    for (int i = 0; i < ncols; i++) {
      int want = hi[i] >= 0 ? hi[i] : nat[i];
      col_widths[i] = want > lo[i] ? want : lo[i];
    }

    goto out;
  }

  int least = 0;
  for (int i = 0; i < ncols; i++) {
    least += lo[i];
    col_widths[i] = lo[i];
  }

  if (least > avail && ncols > 1) {
    rc = -1;
    goto out;
  }

  /* the fixed and the content's grow to their most, as far as there's
   * room; then the shares take what's left */
  int left = avail - least;
  int need = 0;

  for (int i = 0; i < ncols; i++) {
    need += fr[i] ? 0 : hi[i] - col_widths[i];
  }

  for (int i = 0; i < ncols && need > 0; i++) {
    if (!fr[i] && hi[i] > col_widths[i]) {
      col_widths[i] += need <= left
                           ? hi[i] - col_widths[i]
                           : (int)((long)(hi[i] - col_widths[i]) * left / need);
    }
  }

  int used = 0;
  for (int i = 0; i < ncols; i++) {
    used += fr[i] ? 0 : col_widths[i];
  }

  shares(fr, lo, col_widths, ncols, avail - used);
out:
  free(lo);
  free(hi);
  free(fr);
  free(nat);
  free(word);
  free(content);

  return rc;
}

/* items[0..nitems) of grid node in nrows rows from items[0]'s, some spanning
 * more than one, laid out together: each at its columns' width (pos, col_gaps
 * as the grid's), the rows as high as their items, one spanning rows making
 * its last one higher if it needs more, the row gap between; each line an
 * item's in its area (aligned by align-items) at its column */
static void band(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                 const GI *items, int nitems, int nrows, const int *pos,
                 const int *col_gaps, int measuring) {
  MU_OUT *sub = calloc((size_t)nitems, sizeof *sub);
  int *heights = calloc((size_t)nrows, sizeof *heights);
  int *top = calloc((size_t)nrows + 1, sizeof *top);
  int *by_col = malloc(sizeof *by_col * (size_t)nitems); /* by column */

  if (!sub || !heights || !top || !by_col) {
    for (int i = 0; i < nitems; i++) {
      if (i > 0) {
        cmarkup_line_new(out, 0);
      }

      cmarkup_block(layout, out, items[i].n, pos[items[i].c0 + items[i].span]);
    }

    goto done;
  }

  int first_row = items[0].row;
  int gap = node->box.gap[0];
  int right = 0;

  for (int i = 0; i < nitems; i++) {
    int end_col = items[i].c0 + items[i].span;
    cmarkup_block(layout, &sub[i], items[i].n,
                  pos[end_col] - col_gaps[end_col - 1] - pos[items[i].c0]);
    right = pos[end_col] - col_gaps[end_col - 1] > right
                ? pos[end_col] - col_gaps[end_col - 1]
                : right;
    by_col[i] = i;

    for (int j = i; j > 0 && items[by_col[j - 1]].c0 > items[i].c0; j--) {
      by_col[j] = by_col[j - 1];
      by_col[j - 1] = i;
    }
  }

  for (int pass = 0; pass < 2; pass++) {
    for (int i = 0; i < nitems; i++) {
      if ((items[i].rows > 1) != pass) {
        continue;
      }

      int from = items[i].row - first_row;
      int room = gap * (items[i].rows - 1);

      for (int r = from; r < from + items[i].rows; r++) {
        room += heights[r];
      }

      if (sub[i].nlines > room) {
        heights[from + items[i].rows - 1] += sub[i].nlines - room;
      }
    }
  }

  for (int r = 0; r < nrows; r++) {
    top[r + 1] = top[r] + heights[r] + (r + 1 < nrows ? gap : 0);
  }

  for (int li = 0; li < top[nrows]; li++) {
    cmarkup_line_new(out, 0);
    int at = 0; /* the columns put so far */

    for (int i = 0; i < nitems; i++) {
      const GI *item = &items[by_col[i]];
      const MU_OUT *laid = &sub[by_col[i]];
      int from = item->row - first_row;
      int to = from + item->rows;
      int high = top[to] - top[from] - (to < nrows ? gap : 0);
      int down = node->box.align == CMARKUP_CSS_ITEMS_CENTER
                     ? (high - laid->nlines) / 2
                 : node->box.align == CMARKUP_CSS_ITEMS_END
                     ? high - laid->nlines
                     : 0;
      int sub_li = li - top[from] - down;

      if (sub_li < 0 || sub_li >= laid->nlines) {
        continue;
      }

      cmarkup_repeat(out, " ", pos[item->c0] - at, CMARKUP_TEXT);
      cmarkup_copy_line(out, &sub[by_col[i]], sub_li);
      out->lines[out->nlines - 1].fill = 0;
      at = pos[item->c0] + cmarkup_line_width(laid, sub_li);
    }

    if (measuring) {
      cmarkup_repeat(out, " ", right - at, CMARKUP_TEXT);
    }

    else {
      cmarkup_trim(out);
    }
  }

done:
  for (int i = 0; sub && i < nitems; i++) {
    cmarkup_out_free(&sub[i]);
  }

  free(sub);
  free(heights);
  free(top);
  free(by_col);
}

/* 1 if item, one item without a box, is only a button's edge ("[ " a
 * <button> grid's first child, " ]" its last): laid out in *laid if so */
static int edge(const MU_LAY *layout, const MU_NODE *item, MU_OUT *laid) {
  if (cmarkup_item_box(item)) {
    return 0;
  }

  cmarkup_block(layout, laid, item, MEASURE);
  int edges = 0;

  for (int li = 0; li < laid->nlines; li++) {
    const CMARKUP_LINE *line = &laid->lines[li];
    for (uint32_t r = line->run; r < line->run + line->nrun; r++) {
      const CMARKUP_RUN *run = &laid->runs[r];
      if ((run->ctl & CMARKUP_CTL_EDGE) &&
          (run->ctl & CMARKUP_CTL_KIND) == CMARKUP_CTL_BUTTON) {
        edges = 1;
        continue;
      }

      for (uint32_t i = 0; i < run->len; i++) {
        if (laid->text.s[run->off + i] != ' ') {
          edges = -1;
        }
      }
    }
  }

  if (laid->nlines != 1 || edges != 1) {
    cmarkup_out_free(laid);
    return 0;
  }

  return 1;
}

static void grid(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                 GI *items, int nitems, int width);

void cmarkup_grid(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                  int width) {
  const CMARKUP_CSS_GRID *css_grid = &layout->m->grids[node->box.grid - 1];
  GI *items = malloc(sizeof *items * (size_t)(node->nkids ? node->nkids : 1));

  if (!items || css_grid->n == 0) {
    free(items);
    cmarkup_blocks(layout, out, node, width, 0);
    return;
  }

  int nitems = 0;
  for (int i = 0; i < node->nkids; i++) {
    const MU_NODE *kid = node->kids[i];
    const MU_NODE *box_node = cmarkup_item_box(kid);

    /* an empty item still takes its cell (a nav shown only on phones
     * keeps the next one out of its column) */
    if (!box_node && cmarkup_empty(layout, kid)) {
      continue;
    }

    items[nitems++] =
        (GI){.n = kid, .order = box_node ? box_node->box.order : 0, .at = i};
  }

  qsort(items, (size_t)nitems, sizeof *items, gi_cmp);
  /* a button's edges aren't the page's items: the grid between them,
   * they on its first line and its last */
  MU_OUT edges[2] = {0};
  MU_OUT inside = {0};
  int lead = nitems > 1 && edge(layout, items[0].n, &edges[0]);
  int tail = nitems > 1 + lead && edge(layout, items[nitems - 1].n, &edges[1]);

  if (!lead && !tail) {
    grid(layout, out, node, items, nitems, width);
    free(items);
    return;
  }

  /* a column between, as a flex row's items have */
  int edge_w[2] = {lead ? cmarkup_line_width(&edges[0], 0) + 1 : 0,
                   tail ? cmarkup_line_width(&edges[1], 0) + 1 : 0};
  int grid_w = width - edge_w[0] - edge_w[1];

  grid(layout, &inside, node, items + lead, nitems - lead - tail,
       grid_w > 1 ? grid_w : 1);
  for (int li = 0; li < (inside.nlines ? inside.nlines : 1); li++) {
    cmarkup_line_new(out, 0);
    int at = 0;

    if (li == 0 && lead) {
      cmarkup_copy_line(out, &edges[0], 0);
      at = edge_w[0] - 1;
    }

    if (li < inside.nlines && cmarkup_line_width(&inside, li) > 0) {
      cmarkup_repeat(out, " ", edge_w[0] - at, CMARKUP_TEXT);
      cmarkup_copy_line(out, &inside, li);
      out->lines[out->nlines - 1].fill = 0;
    }

    if (li + 1 >= inside.nlines && tail) {
      cmarkup_repeat(out, " ", 1, CMARKUP_TEXT);
      cmarkup_copy_line(out, &edges[1], 0);
    }
  }

  cmarkup_out_free(&inside);
  cmarkup_out_free(&edges[0]);
  cmarkup_out_free(&edges[1]);
  free(items);
}

/* the items[0..nitems) of grid node at width */
static void grid(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                 GI *items, int nitems, int width) {
  const CMARKUP_CSS_GRID *css_grid = &layout->m->grids[node->box.grid - 1];
  int measuring = MEASURING(width);
  /* at least a column between items, as in a flex row */
  int gap = node->box.gap[1] > 1 ? node->box.gap[1] : 1;
  int ncols = columns(css_grid, width, gap, nitems, measuring);

  ncols = ncols > 0 ? ncols : 1; /* css_grid has tracks: the caller saw */
  place(css_grid, items, nitems, ncols);
  qsort(items, (size_t)nitems, sizeof *items, gi_place_cmp);
  int *col_widths = calloc((size_t)ncols, sizeof *col_widths);
  int *pos = calloc((size_t)ncols + 1, sizeof *pos);
  const MU_NODE **nodes = malloc(sizeof *nodes * (size_t)(nitems ? nitems : 1));
  int *item_widths =
      malloc(sizeof *item_widths * (size_t)(nitems ? nitems : 1));
  int *gaps = malloc(sizeof *gaps * (size_t)(nitems ? nitems : 1));
  int *col_gaps = calloc((size_t)ncols, sizeof *col_gaps);
  /* the gaps: after each column something is in, up to the last such --
   * none round empty ones (a button's icon columns), so a grid measured
   * and laid out at what it measured agree */
  int last = -1;

  for (int i = 0; col_gaps && i < nitems; i++) {
    for (int c = items[i].c0; c < items[i].c0 + items[i].span; c++) {
      col_gaps[c] = 1;
      last = c > last ? c : last;
    }
  }

  for (int i = 0; col_gaps && i < ncols; i++) {
    col_gaps[i] = col_gaps[i] && i < last ? gap : 0;
  }

  if (!col_widths || !col_gaps || !pos || !nodes || !item_widths || !gaps ||
      widths(layout, css_grid, items, nitems, ncols, width, col_gaps, measuring,
             col_widths) != 0) {
    /* the columns don't fit: one under another, as blocks (in their
     * order, not their places) */
    qsort(items, (size_t)nitems, sizeof *items, gi_cmp);
    for (int i = 0; i < nitems; i++) {
      if (i > 0) {
        cmarkup_line_new(out, 0);
      }

      cmarkup_block(layout, out, items[i].n, width);
    }
  }

  else {
    /* columns narrower than the grid: placed by justify-content */
    int used = 0;
    for (int i = 0; i < ncols; i++) {
      used += col_widths[i] + col_gaps[i];
    }

    int room = measuring || used >= width ? 0 : width - used;
    pos[0] = node->box.justify == CMARKUP_CSS_JUSTIFY_CENTER ? room / 2
             : node->box.justify == CMARKUP_CSS_JUSTIFY_END  ? room
                                                             : 0;

    for (int i = 0; i < ncols; i++) {
      pos[i + 1] = pos[i] + col_widths[i] + col_gaps[i];
    }

    /* by rows; rows an item spans are one band, laid out together */
    for (int i = 0, any = 0; i < nitems;) {
      int band_end = i + 1;
      int end = items[i].row + items[i].rows;

      while (band_end < nitems && items[band_end].row < end) {
        end = items[band_end].row + items[band_end].rows > end
                  ? items[band_end].row + items[band_end].rows
                  : end;
        band_end++;
      }

      for (int blank = 0; any && blank < node->box.gap[0]; blank++) {
        cmarkup_line_new(out, 0);
      }

      any = 1;
      if (end - items[i].row > 1) {
        band(layout, out, node, items + i, band_end - i, end - items[i].row,
             pos, col_gaps, measuring);
        i = band_end;
        continue;
      }

      int count = 0;
      for (; i < band_end; i++, count++) {
        const GI *item = &items[i];
        nodes[count] = item->n;
        item_widths[count] = pos[item->c0 + item->span] -
                             col_gaps[item->c0 + item->span - 1] -
                             pos[item->c0];

        if (count > 0) {
          const GI *before = &items[i - 1];
          gaps[count - 1] =
              pos[item->c0] - (pos[before->c0 + before->span] -
                               col_gaps[before->c0 + before->span - 1]);
        }
      }

      cmarkup_row(layout, out, node, nodes, item_widths, count,
                  pos[items[i - count].c0], gaps, measuring);
    }
  }

  free(col_widths);
  free(col_gaps);
  free(pos);
  free(nodes);
  free(item_widths);
  free(gaps);
}
