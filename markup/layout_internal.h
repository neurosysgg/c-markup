#ifndef CTUI_WM_LAYOUT_INTERNAL_H
#define CTUI_WM_LAYOUT_INTERNAL_H

/* What layout.c (blocks: lists, quotes, code, floats), layout_wrap.c
 * (paragraphs and their pictures), layout_box.c (CSS boxes and flex
 * rows, w2), layout_grid.c (grids, w3), layout_table.c (tables) and
 * layout_lines.c (the result) share: the lines being made, the layout's
 * state, and the blocks laid out by each. */

#include "markup/markup_internal.h"

typedef struct {
  CTUI_BUF text;
  CTUI_WM_MARKUP_RUN *runs;
  size_t nruns, runs_cap;
  CTUI_WM_MARKUP_LINE *lines;
  int nlines, lines_cap;
  /* frames (CTUI_WM_MARKUP_LAYOUT_FRAMES); while being copied into
   * another: sorted by first line, the next one to go */
  CTUI_WM_MARKUP_FRAME *frames;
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
  const CTUI_WM_MARKUP *m;
  MU_MEMO *memo;
  /* CTUI_WM_MARKUP_LAYOUT_CHIPS: a one-line bordered box as a chip; the
   * last chip's number (two in a row differ) */
  int chips;
  int *chip_id;
  /* CTUI_WM_MARKUP_LAYOUT_FRAMES: borders blank, listed as frames;
   * the margins said (MU_NODE.space) make the lines between blocks */
  int frames;
  /* a fieldset's legend its box puts in its top edge: not laid out
   * again among its blocks */
  const MU_NODE *skip;
} MU_LAY;

/* n laid out in a box: its CSS's (boxed 1), or one only frames draw */
static inline int ctui_wm_markup_boxed(const MU_LAY *L, const MU_NODE *n) {
  return n->boxed == 1 || (n->boxed == 2 && L->frames);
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
  int side; /* CTUI_WM_CSS_FLOAT_*, 0 none */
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
void ctui_wm_markup_out_free(MU_OUT *o);
/* a new line, its rest painted in fill (a role; TEXT none) */
void ctui_wm_markup_line_new(MU_OUT *o, int fill);
/* s[0..n) as a run of the last line (the layout's own: no span) */
void ctui_wm_markup_run_add(MU_OUT *o, const char *s, size_t n, int role,
                            int attr, int link);
/* the same as a form control's: ctl its bits | its number << 8 */
void ctui_wm_markup_run_ctl(MU_OUT *o, const char *s, size_t n, int role,
                            int ctl);
/* a run of the model's span (its index; -1 = the layout's own marks);
 * ctl a form control's bits | its number << 8 | its background << 16 */
void ctui_wm_markup_run_span(MU_OUT *o, const char *s, size_t n, int role,
                             int attr, int hue, int link, int32_t span,
                             int ctl);
void ctui_wm_markup_repeat(MU_OUT *o, const char *s, int times, int role);
/* src's line li appended to dst's last line; src's frames that start on
 * it go along (where it lands in dst; src's lines are copied in order,
 * each onto a line of its own: its frames end as many lines down) */
void ctui_wm_markup_copy_line(MU_OUT *dst, MU_OUT *src, int li);
/* the same, its runs made ctl's (bits | number << 8; 0 = as they are) */
void ctui_wm_markup_copy_line_as(MU_OUT *dst, MU_OUT *src, int li, int ctl);
/* a frame over o's lines first..last from column col (style a
 * CTUI_WM_CSS_BORDER_* / CTUI_WM_MARKUP_FRAME_*, sides a bit per side) */
void ctui_wm_markup_frame(MU_OUT *o, int first, int last, int col, int cols,
                          int style, int sides, int px, int flush);
/* the frames from index from on one deeper: inside one added after them */
void ctui_wm_markup_frames_in(MU_OUT *o, int from);
int ctui_wm_markup_line_width(const MU_OUT *o, int li);
/* the columns s[0..n) takes */
int ctui_wm_markup_text_width(const char *s, size_t n);
/* frames in order of their first line (qsort) */
int ctui_wm_markup_frame_cmp(const void *a, const void *b);
/* sp stands for a quiet picture (an icon's inline <svg>) the text tier
 * leaves out */
int ctui_wm_markup_quiet(const MU_LAY *L, const MU_SPAN *sp);
/* 1 if n draws nothing */
int ctui_wm_markup_empty(const MU_LAY *L, const MU_NODE *n);

/* n at width: its box around what it draws (block), or only that
 * (content); n's children one after another (blocks; tight: no blank
 * line between) */
void ctui_wm_markup_block(const MU_LAY *L, MU_OUT *o, const MU_NODE *n,
                          int width);
void ctui_wm_markup_content(const MU_LAY *L, MU_OUT *o, const MU_NODE *n,
                            int width);
void ctui_wm_markup_blocks(const MU_LAY *L, MU_OUT *o, const MU_NODE *n,
                           int width, int tight);

/* layout_wrap.c: leaf n's spans wrapped at width -- its first narrow
 * lines (beside a float) width wide, those after wide; fl (where frames
 * are drawn, else NULL) a float a floated picture may start */
void ctui_wm_markup_wrap_beside(const MU_LAY *L, MU_OUT *o, const MU_NODE *n,
                                int width, int narrow, int wide, MU_FLOAT *fl);

/* layout_box.c */
/* widths w[0..n) for things nat[] wide in avail columns: all of theirs
 * if they fit, else the narrow ones keep theirs and the rest share */
void ctui_wm_markup_share(const int *nat, int n, int avail, int *w);
/* n's widest line laid out unwrapped (memoized in L) */
int ctui_wm_markup_natural(const MU_LAY *L, const MU_NODE *n);
/* n's content in its CSS box (n->boxed) */
void ctui_wm_markup_box(const MU_LAY *L, MU_OUT *o, const MU_NODE *n,
                        int width);
/* n's children as a flex row's items */
void ctui_wm_markup_flex(const MU_LAY *L, MU_OUT *o, const MU_NODE *n,
                         int width);
/* items[0..k) of container n laid out at widths w[] side by side, gaps[i]
 * columns after the i-th (and lead before the first) -- their lines
 * zipped like a table's cells, each aligned in the row by n's
 * align-items; measure: the blanks after the last kept (the row's width
 * is what it measures) */
void ctui_wm_markup_row(const MU_LAY *L, MU_OUT *o, const MU_NODE *n,
                        const MU_NODE *const *items, const int *w, int k,
                        int lead, const int *gaps, int measure);
/* the last line's white space at its end gone (the layout's own: padding
 * put after what ended short) */
void ctui_wm_markup_trim(MU_OUT *o);
/* about the widest word in n (its min-content: what it can't be laid out
 * narrower than without cutting words), at most 24 columns */
int ctui_wm_markup_longest(const MU_LAY *L, const MU_NODE *n);
/* the node holding a flex or grid item c's box: its own, or a list
 * item's (its box is inside it, the marker outside); NULL when it has
 * none */
const MU_NODE *ctui_wm_markup_item_box(const MU_NODE *c);

/* layout_grid.c: n's children placed in its grid's columns (w3) */
void ctui_wm_markup_grid(const MU_LAY *L, MU_OUT *o, const MU_NODE *n,
                         int width);

/* layout_table.c: table n's rows and cells (colspan, rowspan) */
void ctui_wm_markup_table(const MU_LAY *L, MU_OUT *o, const MU_NODE *n,
                          int width);

#endif
