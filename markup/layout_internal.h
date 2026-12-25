#ifndef CMARKUP_LAYOUT_INTERNAL_H
#define CMARKUP_LAYOUT_INTERNAL_H

/* What layout.c (blocks: lists, quotes, code, floats), layout_wrap.c
 * (paragraphs and their pictures), layout_box.c (CSS boxes and flex
 * rows, w2), layout_grid.c (grids, w3), layout_table.c (tables) and
 * layout_lines.c (the result) share: the lines being made, the layout's
 * state, and the blocks laid out by each. */

#include "markup/markup_internal.h"

typedef struct {
  CTUI_BUF text;
  CMARKUP_RUN *runs;
  size_t nruns, runs_cap;
  CMARKUP_LINE *lines;
  int nlines, lines_cap;
  /* frames (CMARKUP_LAYOUT_FRAMES); while being copied into
   * another: sorted by first line, the next one to go */
  CMARKUP_FRAME *frames;
  int nframes, frames_cap, fsorted, fnext;
} MU_OUT;

/* the natural widths found (a node's laid out unwrapped): tables and flex
 * rows measure what they hold, and nested ones would measure the same
 * nodes again at every level */
typedef struct {
  const MU_NODE *n;
  int w;
} MU_NAT;

typedef struct {
  MU_NAT *t;
  int cap, used; /* cap a power of two */
} MU_MEMO;

typedef struct {
  const CMARKUP_MARKUP *m;
  MU_MEMO *memo;
  /* CMARKUP_LAYOUT_CHIPS: a one-line bordered box as a chip; the
   * last chip's number (two in a row differ) */
  int chips;
  int *chip_id;
  /* CMARKUP_LAYOUT_FRAMES: borders blank, listed as frames;
   * the margins said (MU_NODE.space) make the lines between blocks */
  int frames;
  /* a fieldset's legend its box puts in its top edge: not laid out
   * again among its blocks */
  const MU_NODE *skip;
} MU_LAY;

/* node laid out in a box: its CSS's (boxed 1), or one only frames draw */
static inline int cmarkup_boxed(const MU_LAY *layout, const MU_NODE *node) {
  return node->boxed == 1 || (node->boxed == 2 && layout->frames);
}

/* the width a table lays its cells out at to see how wide they are; what
 * is laid out wider than half of it is being measured (nothing centred,
 * no rules drawn across) */
#define MEASURE (1 << 14)
#define MEASURING(w) ((w) >= MEASURE / 2)

/* a float (w2b): laid out at its width, its lines put beside those of
 * the blocks after it (in its container) until they run out */
typedef struct {
  MU_OUT f;
  int side; /* CMARKUP_CSS_FLOAT_*, 0 none */
  int cols; /* its own columns (on the left: and the one apart) */
  int text; /* the columns the text beside it has */
  int at;   /* on the right: its column */
  int next; /* its next line to put */
  int from; /* a picture's (float_beside()): the paragraph's line it
             * starts beside */
} MU_FLOAT;

/* the blocks beside a float have at least this many columns, and a
 * float takes at most FLOAT_MOST percent of the width, else it goes in
 * among them as a block (an infobox beside 40 columns of text is a
 * squeeze) */
#define FLOAT_TEXT 24
#define FLOAT_MOST 40

/* lines and runs (layout.c) */
void cmarkup_out_free(MU_OUT *out);
/* a new line, its rest painted in fill (a role; TEXT none) */
void cmarkup_line_new(MU_OUT *out, int fill);
/* text[0..len) as a run of the last line (the layout's own: no span) */
void cmarkup_run_add(MU_OUT *out, const char *text, size_t len, int role,
                     int attr, int link);
/* the same as a form control's: ctl its bits | its number << 8 */
void cmarkup_run_ctl(MU_OUT *out, const char *text, size_t len, int role,
                     int ctl);
/* a run of the model's span (its index; -1 = the layout's own marks);
 * ctl a form control's bits | its number << 8 | its background << 16 */
void cmarkup_run_span(MU_OUT *out, const char *text, size_t len, int role,
                      int attr, int hue, int link, int32_t span, int ctl);
void cmarkup_repeat(MU_OUT *out, const char *text, int times, int role);
/* src's line li appended to dst's last line; src's frames that start on
 * it go along (where it lands in dst; src's lines are copied in order,
 * each onto a line of its own: its frames end as many lines down) */
void cmarkup_copy_line(MU_OUT *dst, MU_OUT *src, int li);
/* the same, its runs made ctl's (bits | number << 8; 0 = as they are) */
void cmarkup_copy_line_as(MU_OUT *dst, MU_OUT *src, int li, int ctl);
/* a frame over out's lines first..last from column col (style a
 * CMARKUP_CSS_BORDER_* / CMARKUP_FRAME_*, sides a bit per side) */
void cmarkup_frame(MU_OUT *out, int first, int last, int col, int cols,
                   int style, int sides, int px, int flush);
/* the frames from index from on one deeper: inside one added after them */
void cmarkup_frames_in(MU_OUT *out, int from);
int cmarkup_line_width(const MU_OUT *out, int li);
/* the columns text[0..len) takes */
int cmarkup_text_width(const char *text, size_t len);
/* frames in order of their first line (qsort) */
int cmarkup_frame_cmp(const void *a, const void *b);
/* span stands for a quiet picture (an icon's inline <svg>) the text tier
 * leaves out */
int cmarkup_quiet(const MU_LAY *layout, const MU_SPAN *span);
/* 1 if node draws nothing */
int cmarkup_empty(const MU_LAY *layout, const MU_NODE *node);

/* node at width: its box around what it draws (block), or only that
 * (content); node's children one after another (blocks; tight: no blank
 * line between) */
void cmarkup_block(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                   int width);
void cmarkup_content(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                     int width);
void cmarkup_blocks(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                    int width, int tight);

/* layout_wrap.c: leaf node's spans wrapped at width -- its first narrow
 * lines (beside a float) width wide, those after wide; floated (where frames
 * are drawn, else NULL) a float a floated picture may start */
void cmarkup_wrap_beside(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                         int width, int narrow, int wide, MU_FLOAT *floated);

/* layout_box.c */
/* widths[0..count) for things nat[] wide in avail columns: all of theirs
 * if they fit, else the narrow ones keep theirs and the rest share */
void cmarkup_share(const int *nat, int count, int avail, int *widths);
/* node's widest line laid out unwrapped (memoized in layout) */
int cmarkup_natural(const MU_LAY *layout, const MU_NODE *node);
/* node's content in its CSS box (node->boxed) */
void cmarkup_box(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                 int width);
/* node's children as a flex row's items */
void cmarkup_flex(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                  int width);
/* items[0..nitems) of container node laid out at widths[] side by side, gaps[i]
 * columns after the i-th (and lead before the first) -- their lines
 * zipped like a table's cells, each aligned in the row by node's
 * align-items; measure: the blanks after the last kept (the row's width
 * is what it measures) */
void cmarkup_row(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                 const MU_NODE *const *items, const int *widths, int nitems,
                 int lead, const int *gaps, int measure);
/* the last line's white space at its end gone (the layout's own: padding
 * put after what ended short) */
void cmarkup_trim(MU_OUT *out);
/* about the widest word in node (its min-content: what it can't be laid out
 * narrower than without cutting words), at most 24 columns */
int cmarkup_longest(const MU_LAY *layout, const MU_NODE *node);
/* the node holding a flex or grid item's box: its own, or a list
 * item's (its box is inside it, the marker outside); NULL when it has
 * none */
const MU_NODE *cmarkup_item_box(const MU_NODE *item);

/* layout_grid.c: node's children placed in its grid's columns (w3) */
void cmarkup_grid(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                  int width);

/* layout_table.c: table node's rows and cells (colspan, rowspan) */
void cmarkup_table(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                   int width);

#endif
