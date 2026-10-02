#include "markup/css.h"
#include "markup/layout_internal.h"

#include "ctui.h"

#include <stdlib.h>
#include <string.h>

/* The model at a width: every block becomes lines of runs. A container
 * lays its children out at its own width less what it draws beside them
 * (a quote's bar, an item's marker, a CSS box's padding and borders),
 * then puts that before each line; a table lays each cell out at its
 * column's width and zips them, and so does a flex row its items. So each
 * block only knows its own width, however deep it sits. */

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

static int frame_cmp(const void *a, const void *b) {
  const CTUI_WM_MARKUP_FRAME *x = a, *y = b;
  return x->first != y->first ? (x->first > y->first) - (x->first < y->first)
                              : (x->depth > y->depth) - (x->depth < y->depth);
}

/* src's frames starting on line li put where it lands: dst's last line,
 * from column col */
static void frames_move(MU_OUT *dst, MU_OUT *src, int li, int col) {
  if (!src->fsorted) {
    qsort(src->frames, (size_t)src->nframes, sizeof *src->frames, frame_cmp);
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
static void run_span(MU_OUT *o, const char *s, size_t n, int role, int attr,
                     int hue, int link, int32_t span, int ctl) {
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
  ctui_wm_buf_add(&o->text, s, n);
  if (last && last->role == role && last->attr == attr && last->hue == hue &&
      last->link == link && last->ctl == (ctl & 0xff) &&
      last->ctl_id == (ctl >> 8 & 0xff) && last->bg == (ctl >> 16 & 0xff) &&
      last->off + last->len == o->text.len - n) {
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
  run_span(o, s, n, role, attr, 0, link, -1, 0);
}

void ctui_wm_markup_run_ctl(MU_OUT *o, const char *s, size_t n, int role,
                            int ctl) {
  run_span(o, s, n, role, 0, 0, -1, -1, ctl);
}

void ctui_wm_markup_repeat(MU_OUT *o, const char *s, int times, int role) {
  for (int i = 0; i < times; i++) {
    ctui_wm_markup_run_add(o, s, strlen(s), role, 0, -1);
  }
}

static int width_n(const char *s, size_t n);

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
    run_span(dst, src->text.s + x->off, x->len, x->role, x->attr, x->hue,
             x->link, x->span,
             (ctl ? ctl : x->ctl | x->ctl_id << 8) | x->bg << 16);
  }
  if (dst->nlines && l->fill) {
    dst->lines[dst->nlines - 1].fill = l->fill;
  }
}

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

int ctui_wm_markup_line_width(const MU_OUT *o, int li) {
  const CTUI_WM_MARKUP_LINE *l = &o->lines[li];
  int w = 0;
  for (uint32_t r = l->run; r < l->run + l->nrun; r++) {
    w += width_n(o->text.s + o->runs[r].off, o->runs[r].len);
  }
  return w;
}

/* sp stands for a quiet picture (an icon's inline <svg>) the text tier
 * leaves out */
static int quiet(const MU_LAY *L, const MU_SPAN *sp) {
  return !L->frames && sp->img >= 0 && sp->img < L->m->nimages &&
         L->m->images[sp->img].quiet;
}

int ctui_wm_markup_empty(const MU_LAY *L, const MU_NODE *n) {
  switch (n->type) {
  case MU_PARA:
  case MU_HEADING:
    for (int i = n->sp; i < n->sp + n->nsp; i++) {
      if (L->m->spans[i].len && !quiet(L, &L->m->spans[i])) {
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

/* --- paragraphs: spans word-wrapped --- */

typedef struct {
  const MU_SPAN *sp;
  const char *s; /* in the document's text */
  size_t n;
  int w;
} SEG;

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

typedef struct {
  const MU_SPAN *spans; /* the model's, for a segment's index */
  MU_OUT *o;
  int width, col;
  const MU_SPAN *space; /* a space seen since the last word, its style */
  const MU_SPAN *glued; /* a chip's right edge, what follows not yet seen */
  SEG *seg;
  int nseg, seg_cap, word_w;
  /* a picture 2-3 lines high in the line: the line it sits in (the
   * last) and how many lines above it are its upper rows */
  int rise_line, rise;
  /* beside a float: the first narrow lines (from the paragraph's first,
   * line first of o) are width wide, those after it wide */
  int first, narrow, wide;
  /* where frames are drawn: a floated picture with no float there yet
   * starts one in it (NULL: laid out in the line) */
  MU_FLOAT *fl;
  /* pictures in the line being written whose lower rows hang below it
   * (vertical-align top, middle): rows of them put on the lines after it
   * once it ends, in column order */
  struct {
    const MU_SPAN *sp;
    int32_t span;
    int col, cols, rows;
  } sink[4];
  int nsink;
} WRAP;

/* the columns the line being written has */
static int ww(const WRAP *w) {
  return w->o->nlines - 1 - w->first < w->narrow ? w->width : w->wide;
}

static void img_row(MU_OUT *o, const MU_SPAN *sp, int32_t span, const char *alt,
                    size_t altn, int cols);

/* the rows hanging below the line just ended, on lines of their own */
static void sink_flush(WRAP *w) {
  int most = 0;
  for (int i = 0; i < w->nsink; i++) {
    most = w->sink[i].rows > most ? w->sink[i].rows : most;
  }
  for (int r = 0; r < most; r++) {
    ctui_wm_markup_line_new(w->o, 0);
    int at = 0;
    for (int i = 0; i < w->nsink; i++) {
      if (r >= w->sink[i].rows) {
        continue;
      }
      for (; at < w->sink[i].col; at++) {
        ctui_wm_markup_run_add(w->o, " ", 1, CTUI_WM_MARKUP_TEXT, 0, -1);
      }
      img_row(w->o, w->sink[i].sp, w->sink[i].span, NULL, 0, w->sink[i].cols);
      at += w->sink[i].cols;
    }
  }
  w->nsink = 0;
}

/* the line being written ends: the next one begins */
static void wrap_line(WRAP *w) {
  sink_flush(w);
  ctui_wm_markup_line_new(w->o, 0);
  w->col = 0;
}

#define CTL(sp) ((sp)->ctl | (sp)->ctl_id << 8 | (sp)->bg << 16)

/* a and b are the same inline chip's */
static int same_chip(const MU_SPAN *a, const MU_SPAN *b) {
  return a && b && a->ctl_id == b->ctl_id &&
         (a->ctl & CTUI_WM_MARKUP_CTL_KIND) == CTUI_WM_MARKUP_CTL_CHIP &&
         (b->ctl & CTUI_WM_MARKUP_CTL_KIND) == CTUI_WM_MARKUP_CTL_CHIP;
}

static void seg_emit(WRAP *w, const SEG *g) {
  int32_t span = (int32_t)(g->sp - w->spans);
  if (w->col + g->w <= ww(w)) {
    run_span(w->o, g->s, g->n, g->sp->role, g->sp->attr, g->sp->hue,
             g->sp->link, span, CTL(g->sp));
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
    if (w->col + cw > ww(w) && w->col > 0) {
      wrap_line(w);
    }
    run_span(w->o, g->s + i, k, g->sp->role, g->sp->attr, g->sp->hue,
             g->sp->link, span, CTL(g->sp));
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
    if (w->col + sp + w->word_w <= ww(w)) {
      if (sp) {
        run_span(w->o, " ", 1, w->space->role, w->space->attr, w->space->hue,
                 w->space->link, (int32_t)(w->space - w->spans),
                 w->space->bg << 16);
        w->col++;
      }
    } else if (sp || w->word_w <= ww(w)) {
      wrap_line(w);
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

/* --- pictures (where frames are drawn) --- */

/* the most lines a picture takes */
#define IMG_ROWS 200

/* picture im's box at width, 8 x 16 px a cell: 1 with *cols x *rows, 0
 * when its size isn't known (its alt text then, in a box of its own),
 * -1 when there's nothing to see (a spacer, a tracking pixel) */
static int img_cells(const CTUI_WM_MARKUP_IMAGE *im, int width, int *cols,
                     int *rows) {
  long w = im->pct ? 0 : im->w, h = im->h;
  if (im->pct && im->w > 0 && !MEASURING(width)) {
    w = (long)im->w * width * 8 / 100;
  }
  if (w > 0 && h > 0) {
    /* the page's own */
  } else if (w > 0 && im->nw > 0) {
    h = (long)im->nh * w / im->nw;
  } else if (h > 0 && im->nh > 0) {
    w = (long)im->nw * h / im->nh;
  } else if (!w && !h && im->nw > 0) {
    w = im->nw;
    h = im->nh;
  }
  if ((w > 0 && w <= 2) || (h > 0 && h <= 2)) {
    return -1;
  }
  if (w <= 0 || h <= 0) {
    return 0;
  }
  if (h > 16 && h <= 24) {
    /* an icon, a badge: a line high, in the line */
    w = w * 16 / h;
    h = 16;
  }
  long c = (w + 4) / 8, r = (h + 8) / 16;
  c = c < 1 ? 1 : c;
  r = r < 1 ? 1 : r;
  if (c > width) {
    r = r * width / c;
    c = width;
  }
  if (r > IMG_ROWS) {
    c = c * IMG_ROWS / r;
    r = IMG_ROWS;
  }
  *cols = c < 1 ? 1 : (int)c;
  *rows = r < 1 ? 1 : (int)r;
  return 1;
}

/* a row of a picture's box: blanks, its first one the alt text after the
 * icon's two columns and a blank (cut to the box) */
static void img_row(MU_OUT *o, const MU_SPAN *sp, int32_t span, const char *alt,
                    size_t altn, int cols) {
  int col = 0;
  /* in a control (a button's icon): its cells are the control's */
  int ctl = CTL(sp) & 0xffff;
  if (alt) {
    int k = cols < 3 ? cols : 3;
    run_span(o, "   ", (size_t)k, CTUI_WM_MARKUP_TEXT, 0, 0, sp->link, span,
             ctl);
    col = k;
    size_t i = 0;
    while (i < altn) {
      int cw;
      size_t c = ctui_utf8_cluster(alt + i, altn - i, NULL, &cw);
      if (c == 0 || col + cw > cols) {
        break;
      }
      run_span(o, alt + i, c, sp->role, sp->attr, sp->hue, sp->link, span, ctl);
      col += cw;
      i += c;
    }
  }
  for (; col < cols; col++) {
    run_span(o, " ", 1, CTUI_WM_MARKUP_TEXT, 0, 0, sp->link, span, ctl);
  }
}

/* a picture this many lines high or less sits in the line (an 88x31
 * button: 2), its bottom row on the text's line */
#define IMG_INLINE_ROWS 3

/* the scratch line (the last, from line_new) moved to the end of line k's
 * runs, after the blanks that bring k to col; the lines after k keep
 * theirs */
static void scratch_to(MU_OUT *o, int k, int col) {
  CTUI_WM_MARKUP_LINE sl = o->lines[--o->nlines];
  int have = 0;
  for (uint32_t r = o->lines[k].run; r < o->lines[k].run + o->lines[k].nrun;
       r++) {
    have += width_n(o->text.s + o->runs[r].off, o->runs[r].len);
  }
  size_t n = sl.nrun;
  CTUI_WM_MARKUP_RUN *moved = malloc((n + 1) * sizeof *moved);
  if (moved == NULL) {
    o->nruns = sl.run; /* dropped */
    return;
  }
  memcpy(moved, o->runs + sl.run, n * sizeof *moved);
  size_t pad = 0;
  if (have < col) {
    /* the gap: a run of blanks of its own */
    pad = 1;
    size_t at = o->text.len;
    for (int i = have; i < col; i++) {
      ctui_wm_buf_add(&o->text, " ", 1);
    }
    memmove(moved + 1, moved, n * sizeof *moved);
    moved[0] = (CTUI_WM_MARKUP_RUN){.off = (uint32_t)at,
                                    .len = (uint32_t)(col - have),
                                    .role = CTUI_WM_MARKUP_TEXT,
                                    .link = -1,
                                    .span = -1};
  }
  o->nruns = sl.run;
  if (pad && o->nruns == o->runs_cap) {
    size_t cap = o->runs_cap * 2;
    CTUI_WM_MARKUP_RUN *r = realloc(o->runs, cap * sizeof *r);
    if (r == NULL) {
      free(moved);
      return;
    }
    o->runs = r;
    o->runs_cap = cap;
  }
  size_t at = o->lines[k].run + o->lines[k].nrun, add = n + pad;
  memmove(o->runs + at + add, o->runs + at, (o->nruns - at) * sizeof *moved);
  memcpy(o->runs + at, moved, add * sizeof *moved);
  o->nruns += add;
  o->lines[k].nrun += (uint32_t)add;
  for (int j = k + 1; j < o->nlines; j++) {
    o->lines[j].run += (uint32_t)add;
  }
  free(moved);
}

/* the line being written gets rise lines above it (new empty ones on
 * top of those it has, painted as it is; what's on them and their frames
 * moving down) */
static void rise_to(WRAP *w, int rise) {
  MU_OUT *o = w->o;
  int cur = o->nlines - 1;
  if (w->rise_line != cur) {
    w->rise = 0;
  }
  int more = rise - w->rise;
  w->rise_line = cur;
  if (more <= 0) {
    return;
  }
  int fill = o->lines[cur].fill;
  for (int i = 0; i < more; i++) {
    ctui_wm_markup_line_new(o, fill);
  }
  if (o->nlines != cur + 1 + more) {
    o->nlines = cur + 1; /* without memory: no rise */
    return;
  }
  int top = cur - w->rise;
  memmove(o->lines + top + more, o->lines + top,
          (size_t)(cur + 1 - top) * sizeof *o->lines);
  for (int i = 0; i < more; i++) {
    o->lines[top + i] = (CTUI_WM_MARKUP_LINE){.run = o->lines[top + more].run,
                                              .fill = (uint8_t)fill};
  }
  for (int f = 0; f < o->nframes; f++) {
    if (o->frames[f].first >= top) {
      o->frames[f].first += more;
      o->frames[f].last += more;
    }
  }
  w->rise = rise;
  w->rise_line = cur + more;
}

/* the picture spans[from..to) stand for, floated: 1 if it went into a
 * float of its own (w->fl), from the line being written when it's
 * empty, else from the next; the paragraph's lines beside it narrower */
static int img_float(const MU_LAY *L, WRAP *w, int from, int to) {
  const MU_SPAN *sp = &L->m->spans[from];
  const CTUI_WM_MARKUP_IMAGE *im = &L->m->images[sp->img];
  MU_FLOAT *fl = w->fl;
  int cols, rows, full = w->wide;
  if (!fl || fl->side || !im->floated || w->narrow ||
      img_cells(im, full, &cols, &rows) <= 0 || cols + 1 + FLOAT_TEXT > full ||
      cols * 100 > full * FLOAT_MOST) {
    return 0;
  }
  MU_OUT *f = &fl->f;
  for (int r = 0; r < rows; r++) {
    ctui_wm_markup_line_new(f, 0);
    img_row(f, sp, to - 1, NULL, 0, cols);
  }
  if (f->nlines != rows) {
    ctui_wm_markup_out_free(f);
    return 0;
  }
  ctui_wm_markup_frame(f, 0, rows - 1, 0, cols, CTUI_WM_MARKUP_FRAME_IMAGE, 0xf,
                       1,
                       CTUI_WM_MARKUP_FLUSH_ROWS | CTUI_WM_MARKUP_FLUSH_COLS);
  if (f->nframes) {
    f->frames[0].img = sp->img;
  }
  fl->side = im->floated == CTUI_WM_CSS_FLOAT_LEFT ? CTUI_WM_CSS_FLOAT_LEFT
                                                   : CTUI_WM_CSS_FLOAT_RIGHT;
  fl->cols = fl->side == CTUI_WM_CSS_FLOAT_LEFT ? cols + 1 : cols;
  fl->text = full - cols - 1;
  fl->at = full - cols;
  fl->next = 0;
  fl->from = w->o->nlines - (w->col == 0);
  w->first = fl->from;
  w->narrow = rows;
  w->width = fl->text;
  return 1;
}

/* the picture spans[from..to) stand for (its alt text, "[...]") laid out
 * as its box: inline when it's up to IMG_INLINE_ROWS lines high (its rows
 * above the line rising over it), else on lines of its own */
static void img_emit(const MU_LAY *L, WRAP *w, int from, int to) {
  const MU_SPAN *sp = &L->m->spans[from];
  const CTUI_WM_MARKUP_IMAGE *im = &L->m->images[sp->img];
  /* the alt text without its brackets */
  const char *alt = L->m->text.s + sp->off;
  size_t altn = L->m->spans[to - 1].off + L->m->spans[to - 1].len - sp->off;
  if (altn >= 2 && alt[0] == '[' && alt[altn - 1] == ']') {
    alt++;
    altn -= 2;
  }
  altn = im->quiet ? 0 : altn; /* "image" says nothing */
  int cols, rows;
  int known = img_cells(im, ww(w), &cols, &rows);
  if (known < 0) {
    return;
  }
  if (!known) {
    /* the icon, the alt text: a line */
    rows = 1;
    cols = 3 + width_n(alt, altn) + (altn > 0);
    cols = cols > ww(w) ? ww(w) : cols;
  }
  MU_OUT *o = w->o;
  int32_t span = to - 1;
  /* a quiet picture (an icon) had its blank after it folded into the one
   * before it: given back after it */
  const MU_SPAN *before = im->quiet ? w->space : NULL;
  int inline_rows = rows > 1 && rows <= IMG_INLINE_ROWS && cols < ww(w);
  if (rows > 1 && !inline_rows && w->col > 0) {
    wrap_line(w);
  } else if (w->col > 0 && w->space && w->col + 1 + cols <= ww(w)) {
    run_span(o, " ", 1, w->space->role, w->space->attr, w->space->hue,
             w->space->link, (int32_t)(w->space - w->spans),
             w->space->bg << 16);
    w->col++;
  } else if (w->col > 0 && w->col + cols > ww(w)) {
    wrap_line(w);
  }
  w->space = NULL;
  int first = o->nlines - 1, col = w->col;
  if (inline_rows) {
    /* by vertical-align: its rows above the line (each written on a
     * scratch line and moved into place), its row on it, those below
     * it hanging (sink_flush()) -- its bottom row on the line unless the
     * page says otherwise */
    int va = im->valign;
    int above = va == CTUI_WM_CSS_VALIGN_TOP      ? 0
                : va == CTUI_WM_CSS_VALIGN_MIDDLE ? rows / 2
                                                  : rows - 1;
    if (above < rows - 1 &&
        w->nsink == (int)(sizeof w->sink / sizeof *w->sink)) {
      above = rows - 1;
    }
    int below = rows - 1 - above;
    rise_to(w, above);
    int base = o->nlines - 1;
    if (w->rise_line == base && w->rise >= above) {
      for (int r = 0; r < above; r++) {
        ctui_wm_markup_line_new(o, 0);
        if (o->nlines != base + 2) {
          break;
        }
        img_row(o, sp, span, r == 0 ? alt : NULL, altn, cols);
        scratch_to(o, base - above + r, col);
      }
      first = base - above;
      img_row(o, sp, span, above == 0 ? alt : NULL, above == 0 ? altn : 0,
              cols);
      if (below) {
        w->sink[w->nsink].sp = sp;
        w->sink[w->nsink].span = span;
        w->sink[w->nsink].col = col;
        w->sink[w->nsink].cols = cols;
        w->sink[w->nsink++].rows = below;
      }
      int nf = o->nframes;
      ctui_wm_markup_frame(
          o, first, base + below, col, cols, CTUI_WM_MARKUP_FRAME_IMAGE, 0xf, 1,
          CTUI_WM_MARKUP_FLUSH_ROWS | CTUI_WM_MARKUP_FLUSH_COLS);
      if (o->nframes > nf) {
        o->frames[nf].img = sp->img;
      }
      w->col = col + cols;
      w->space = before;
      return;
    }
    rows = 1; /* without memory: a line of it */
  }
  for (int r = 0; r < rows; r++) {
    if (r) {
      ctui_wm_markup_line_new(o, 0);
    }
    img_row(o, sp, span, r == 0 ? alt : NULL, altn, cols);
  }
  int nf = o->nframes;
  ctui_wm_markup_frame(o, first, first + rows - 1, col, cols,
                       CTUI_WM_MARKUP_FRAME_IMAGE, 0xf, 1,
                       CTUI_WM_MARKUP_FLUSH_ROWS | CTUI_WM_MARKUP_FLUSH_COLS);
  if (o->nframes > nf) {
    o->frames[nf].img = sp->img;
  }
  w->col = col + cols;
  if (rows > 1) {
    wrap_line(w);
  } else {
    w->space = before;
  }
}

/* breaks at a leaf's start and end draw nothing, and more than two in a
 * row one empty line (as in a browser: HTML mail and READMEs pile up
 * <br>s around their blocks) */
static void wrap_beside(const MU_LAY *L, MU_OUT *o, const MU_NODE *n, int width,
                        int narrow, int wide, MU_FLOAT *fl) {
  WRAP w = {.spans = L->m->spans,
            .o = o,
            .width = width,
            .rise_line = -1,
            .narrow = narrow,
            .wide = wide,
            .fl = fl};
  ctui_wm_markup_line_new(o, 0);
  if (o->nlines == 0) {
    return; /* without memory */
  }
  int first = o->nlines - 1;
  w.first = first;
  for (int i = n->sp; i < n->sp + n->nsp; i++) {
    const MU_SPAN *sp = &L->m->spans[i];
    if (quiet(L, sp)) {
      continue;
    }
    if (sp->img >= 0 && L->frames && sp->img < L->m->nimages) {
      /* a picture: its spans as one box */
      int to = i + 1;
      while (to < n->sp + n->nsp && L->m->spans[to].img == sp->img) {
        to++;
      }
      word_flush(&w);
      w.glued = NULL;
      if (!img_float(L, &w, i, to)) {
        img_emit(L, &w, i, to);
      }
      i = to - 1;
      continue;
    }
    if (sp->brk) {
      word_flush(&w);
      int cur_empty = o->lines[o->nlines - 1].nrun == 0;
      if ((cur_empty && o->nlines - 1 == first) ||
          (cur_empty && o->nlines - 2 >= first &&
           o->lines[o->nlines - 2].nrun == 0)) {
        continue;
      }
      wrap_line(&w);
      w.space = NULL;
      continue;
    }
    if ((sp->ctl & (CTUI_WM_MARKUP_CTL_KIND | CTUI_WM_MARKUP_CTL_EDGE)) ==
        (CTUI_WM_MARKUP_CTL_CHIP | CTUI_WM_MARKUP_CTL_EDGE)) {
      /* an inline chip's edge: only round a drawn frame, which a word
       * glued to it would touch -- a space between them there */
      if (!L->chips) {
        continue;
      }
      const SEG *last = w.nseg ? &w.seg[w.nseg - 1] : NULL;
      if (last && !same_chip(last->sp, sp)) {
        word_flush(&w);
        w.space = w.col > 0 ? sp : NULL;
      } else if (last) {
        w.glued = sp; /* its right edge */
      }
    } else if (w.glued && sp->len && !same_chip(sp, w.glued) &&
               L->m->text.s[sp->off] != ' ') {
      word_flush(&w);
      w.space = w.col > 0 ? w.glued : NULL;
    }
    if (sp->len && !same_chip(sp, w.glued)) {
      w.glued = NULL;
    }
    const char *s = L->m->text.s + sp->off;
    size_t k = 0;
    while (k < sp->len) {
      int cw;
      size_t c = ctui_utf8_cluster(s + k, sp->len - k, NULL, &cw);
      if (c == 0) {
        break;
      }
      /* a code span's spaces are its own, a control's: no break there */
      if (s[k] == ' ' && sp->role != CTUI_WM_MARKUP_CODE && !sp->ctl) {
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
  sink_flush(&w);
  free(w.seg);
  while (o->nlines - 1 > first && o->lines[o->nlines - 1].nrun == 0) {
    o->nlines--;
  }
}

static void wrap(const MU_LAY *L, MU_OUT *o, const MU_NODE *n, int width) {
  wrap_beside(L, o, n, width, 0, width, NULL);
}

/* --- blocks --- */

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
      run_span(o, s + i, k, role, link >= 0 ? CTUI_ATTR_UNDERLINE : 0, hue,
               link, -1, 0);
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
    int w = width_n(mark, strlen(mark));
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
    int w = width_n(one, strlen(one));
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
    ctui_wm_markup_frame(o, first, last, 1, ALERT_PAD - 2,
                         icons[n->alert - CTUI_WM_MARKUP_NOTE], 0, 1, BOTH);
    o->frames[o->nframes - 1].depth = 1;
    ctui_wm_markup_out_free(&sub);
    return;
  }
  ctui_wm_markup_blocks(L, &sub, n, width > 3 ? width - 2 : 1, 0);
  prefixed(o, &sub, "▎ ", "▎ ", "▎", role);
  ctui_wm_markup_out_free(&sub);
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

static void border(const MU_LAY *L, MU_OUT *o, const int *w, int ncols,
                   const char *l, const char *mid, const char *r) {
  ctui_wm_markup_line_new(o, 0);
  if (L->frames) {
    /* the table's frame runs through it: blank */
    int tw = 1;
    for (int c = 0; c < ncols; c++) {
      tw += w[c] + 3;
    }
    ctui_wm_markup_repeat(o, " ", tw, CTUI_WM_MARKUP_TEXT);
    return;
  }
  ctui_wm_markup_run_add(o, l, strlen(l), CTUI_WM_MARKUP_MARK, 0, -1);
  for (int c = 0; c < ncols; c++) {
    ctui_wm_markup_repeat(o, "─", w[c] + 2, CTUI_WM_MARKUP_MARK);
    const char *j = c + 1 < ncols ? mid : r;
    ctui_wm_markup_run_add(o, j, strlen(j), CTUI_WM_MARKUP_MARK, 0, -1);
  }
}

static void table(const MU_LAY *L, MU_OUT *o, const MU_NODE *n, int width) {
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
      int cw = ctui_wm_markup_natural(L, row->kids[c]);
      nat[c] = cw > nat[c] ? cw : nat[c];
    }
  }
  ctui_wm_markup_share(nat, ncols, avail, w);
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
    border(L, o, w, ncols, "┌", "┬", "┐");
  }
  for (int r = 0; r < n->nkids; r++) {
    const MU_NODE *row = n->kids[r];
    MU_OUT cells[MU_MAX_COLS];
    memset(cells, 0, sizeof(MU_OUT) * (size_t)ncols);
    int h = 1, first = o->nlines, row_mark = o->nframes;
    for (int c = 0; c < row->nkids; c++) {
      ctui_wm_markup_blocks(L, &cells[c], row->kids[c], w[c], 0);
      h = cells[c].nlines > h ? cells[c].nlines : h;
    }
    int down[MU_MAX_COLS] = {0}; /* each cell's lines below the row's top */
    for (int c = 0; c < row->nkids; c++) {
      int va = row->kids[c]->valign, room = h - cells[c].nlines;
      down[c] = va == CTUI_WM_CSS_VALIGN_MIDDLE   ? room / 2
                : va == CTUI_WM_CSS_VALIGN_BOTTOM ? room
                                                  : 0;
    }
    for (int row_li = 0; row_li < h; row_li++) {
      ctui_wm_markup_line_new(o, 0);
      ctui_wm_markup_run_add(o, bar, strlen(bar), bar_role, 0, -1);
      for (int c = 0; c < ncols; c++) {
        int li = row_li - down[c];
        int has = li >= 0 && li < cells[c].nlines;
        int lw = has ? ctui_wm_markup_line_width(&cells[c], li) : 0;
        int gap = w[c] - lw > 0 ? w[c] - lw : 0;
        int align = n->align[c];
        int before = align == MU_ALIGN_RIGHT    ? gap
                     : align == MU_ALIGN_CENTER ? gap / 2
                                                : 0;
        ctui_wm_markup_repeat(o, " ", 1 + before, CTUI_WM_MARKUP_TEXT);
        if (has) {
          ctui_wm_markup_copy_line(o, &cells[c], li);
          o->lines[o->nlines - 1].fill = 0;
        }
        ctui_wm_markup_repeat(o, " ", gap - before + 1, CTUI_WM_MARKUP_TEXT);
        ctui_wm_markup_run_add(o, bar, strlen(bar), bar_role, 0, -1);
      }
    }
    for (int c = 0; c < ncols; c++) {
      ctui_wm_markup_out_free(&cells[c]);
    }
    if (framed) {
      ctui_wm_markup_frames_in(o, row_mark);
      for (int c = 0, at = 1; c < row->nkids; at += w[c] + 3, c++) {
        int was = o->nframes;
        if (n->box.collapse) {
          /* a line between cells, shared: through the bars' columns,
           * the row above's bottom its top */
          ctui_wm_markup_frame(o, first, o->nlines - 1, at - 1, w[c] + 4,
                               CTUI_WM_CSS_BORDER_SOLID,
                               r ? 0xf & ~(1 << CTUI_WM_CSS_TOP) : 0xf, 1,
                               CTUI_WM_MARKUP_FLUSH_ROWS);
        } else {
          ctui_wm_markup_frame(o, first, o->nlines - 1, at, w[c] + 2,
                               CTUI_WM_CSS_BORDER_INSET, 0xf, 1, BOTH);
        }
        if (o->nframes > was) {
          o->frames[o->nframes - 1].fill = row->kids[c]->panel;
        }
      }
    } else if (row->header && r + 1 < n->nkids) {
      border(L, o, w, ncols, "├", "┼", "┤");
    }
  }
  if (edge_rows) {
    border(L, o, w, ncols, "└", "┴", "┘");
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
    table(L, o, n, width);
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
      int c = z[i]->pct ? (int)((long)width * z[i]->v / 100) : z[i]->v;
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
  fl->from = 0;
  if (k->type == MU_PARA && !ctui_wm_markup_boxed(L, k) && !k->marquee &&
      k->talign != MU_ALIGN_CENTER && k->talign != MU_ALIGN_RIGHT) {
    wrap_beside(L, &sub, k, was ? fl->text : width, was && left > 0 ? left : 0,
                width, was ? NULL : fl);
  } else {
    ctui_wm_markup_block(L, &sub, k, was ? fl->text : width);
  }
  for (int i = 0; i < sub.nlines; i++) {
    if (fl->side && i >= fl->from) {
      float_line(o, fl, &sub, i);
    } else {
      ctui_wm_markup_line_new(o, 0);
      ctui_wm_markup_copy_line(o, &sub, i);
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

void ctui_wm_markup_lines_free(CTUI_WM_MARKUP_LINES *l) {
  free(l->text);
  free(l->runs);
  free(l->lines);
  free(l->link_line);
  free(l->anchor_line);
  free(l->line_span);
  free(l->frames);
  memset(l, 0, sizeof *l);
}

/* each line's highest span so far (a table's cells interleave spans on
 * a line, so the running highest): what anchors and elements find their
 * lines by */
static int32_t *line_spans(const MU_OUT *o) {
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

static int *anchor_lines(const CTUI_WM_MARKUP *m, const MU_OUT *o,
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
  return ctui_wm_markup_layout_as(m, width, 0, out);
}

/* run x shows a picture (its cells blank) */
static int pictured(const CTUI_WM_MARKUP *m, const CTUI_WM_MARKUP_RUN *x) {
  return x->span >= 0 && (size_t)x->span < (size_t)m->nspans &&
         m->spans[x->span].img >= 0;
}

/* a line of nothing but a button's edges (and blanks): what's left of a
 * button whose label sits in blocks of its own (GitHub's) */
static int edges_only(const CTUI_WM_MARKUP *m, const MU_OUT *o, int li) {
  const CTUI_WM_MARKUP_LINE *l = &o->lines[li];
  int edges = 0;
  for (uint32_t r = l->run; r < l->run + l->nrun; r++) {
    const CTUI_WM_MARKUP_RUN *x = &o->runs[r];
    if (x->ctl & CTUI_WM_MARKUP_CTL_EDGE) {
      if ((x->ctl & CTUI_WM_MARKUP_CTL_KIND) != CTUI_WM_MARKUP_CTL_BUTTON) {
        return 0; /* a check box's, a field's: all edge by nature */
      }
      edges = 1;
      continue;
    }
    if (x->link >= 0 || x->bg || pictured(m, x)) {
      return 0;
    }
    for (uint32_t k = 0; k < x->len; k++) {
      if (o->text.s[x->off + k] != ' ') {
        return 0;
      }
    }
  }
  return edges;
}

/* a button's edges on line li with none of its text there (nor a picture
 * of it): blanks (its label elsewhere) */
static void orphan_edges(const CTUI_WM_MARKUP *m, MU_OUT *o, int li) {
  const CTUI_WM_MARKUP_LINE *l = &o->lines[li];
  for (uint32_t r = l->run; r < l->run + l->nrun; r++) {
    CTUI_WM_MARKUP_RUN *x = &o->runs[r];
    if (!(x->ctl & CTUI_WM_MARKUP_CTL_EDGE) ||
        (x->ctl & CTUI_WM_MARKUP_CTL_KIND) != CTUI_WM_MARKUP_CTL_BUTTON) {
      continue;
    }
    int text = 0;
    for (uint32_t k = l->run; k < l->run + l->nrun && !text; k++) {
      const CTUI_WM_MARKUP_RUN *y = &o->runs[k];
      if (y->ctl_id != x->ctl_id || !y->ctl ||
          (y->ctl & CTUI_WM_MARKUP_CTL_EDGE)) {
        continue;
      }
      text = pictured(m, y);
      for (uint32_t c = 0; c < y->len && !text; c++) {
        text = o->text.s[y->off + c] != ' ';
      }
    }
    if (!text) {
      /* the edge's columns kept, as blanks */
      int w = width_n(o->text.s + x->off, x->len);
      size_t at = o->text.len;
      for (int c = 0; c < w; c++) {
        ctui_wm_buf_add(&o->text, " ", 1);
      }
      if (o->text.len == at + (size_t)w) {
        x->off = (uint32_t)at;
        x->len = (uint32_t)w;
        x->ctl = x->ctl_id = 0;
      }
    }
  }
}

/* line li held by a frame (one starting or ending on it) */
static int frame_held(const MU_OUT *o, int li) {
  for (int f = 0; f < o->nframes; f++) {
    if (o->frames[f].first == li || o->frames[f].last == li) {
      return 1;
    }
  }
  return 0;
}

/* line li empty: no runs, or blanks without a link or background */
static int blank_line(const MU_OUT *o, int li) {
  const CTUI_WM_MARKUP_LINE *l = &o->lines[li];
  for (uint32_t r = l->run; r < l->run + l->nrun; r++) {
    const CTUI_WM_MARKUP_RUN *x = &o->runs[r];
    if (x->link >= 0 || x->bg || x->ctl) {
      return 0;
    }
    for (uint32_t k = 0; k < x->len; k++) {
      if (o->text.s[x->off + k] != ' ') {
        return 0;
      }
    }
  }
  return !l->fill && !l->marquee;
}

/* line li taken out, its runs too, the frames below moved up */
static void line_drop(MU_OUT *o, int li) {
  CTUI_WM_MARKUP_LINE gone = o->lines[li];
  memmove(o->runs + gone.run, o->runs + gone.run + gone.nrun,
          (o->nruns - gone.run - gone.nrun) * sizeof *o->runs);
  o->nruns -= gone.nrun;
  memmove(o->lines + li, o->lines + li + 1,
          (size_t)(o->nlines - li - 1) * sizeof *o->lines);
  o->nlines--;
  for (int k = li; k < o->nlines; k++) {
    o->lines[k].run -= gone.nrun;
  }
  for (int f = 0; f < o->nframes; f++) {
    CTUI_WM_MARKUP_FRAME *x = &o->frames[f];
    x->first -= x->first > li;
    x->last -= x->last >= li;
  }
}

/* run x is blanks of no control, link or background */
static int bare_blank(const MU_OUT *o, const CTUI_WM_MARKUP_RUN *x) {
  if (x->ctl || x->link >= 0 || x->bg) {
    return 0;
  }
  for (uint32_t k = 0; k < x->len; k++) {
    if (o->text.s[x->off + k] != ' ') {
      return 0;
    }
  }
  return 1;
}

/* on line li, blanks between two parts of the same button (its label,
 * its icon, its edge: a flex row's padding between them) become the
 * button's, so it's drawn as one */
static void bridge_controls(MU_OUT *o, int li) {
  const CTUI_WM_MARKUP_LINE *l = &o->lines[li];
  uint32_t end = l->run + l->nrun;
  for (uint32_t a = l->run; a < end; a++) {
    const CTUI_WM_MARKUP_RUN *x = &o->runs[a];
    if ((x->ctl & CTUI_WM_MARKUP_CTL_KIND) != CTUI_WM_MARKUP_CTL_BUTTON) {
      continue;
    }
    /* the next run of the same button past blanks only */
    uint32_t b = a + 1;
    while (b < end && bare_blank(o, &o->runs[b])) {
      b++;
    }
    if (b == a + 1 || b >= end || o->runs[b].ctl_id != x->ctl_id ||
        (o->runs[b].ctl & CTUI_WM_MARKUP_CTL_KIND) !=
            CTUI_WM_MARKUP_CTL_BUTTON) {
      continue;
    }
    for (uint32_t k = a + 1; k < b; k++) {
      o->runs[k].ctl = (uint8_t)(x->ctl & ~CTUI_WM_MARKUP_CTL_EDGE);
      o->runs[k].ctl_id = x->ctl_id;
    }
    a = b - 1;
  }
}

/* those lines dropped where controls are drawn (a frame starting or
 * ending on one keeps it) -- and one of the blank lines that meet there
 * -- the frames below moved up; edges left without their button's text
 * blank, the gaps inside a button bridged */
static void drop_edge_lines(const CTUI_WM_MARKUP *m, MU_OUT *o) {
  for (int li = o->nlines - 1; li >= 0; li--) {
    if (li >= o->nlines || !edges_only(m, o, li) || frame_held(o, li)) {
      continue;
    }
    line_drop(o, li);
    if (li > 0 && li < o->nlines && blank_line(o, li - 1) &&
        blank_line(o, li) && !frame_held(o, li)) {
      line_drop(o, li);
    }
  }
  for (int li = 0; li < o->nlines; li++) {
    orphan_edges(m, o, li);
    bridge_controls(o, li);
  }
}

int ctui_wm_markup_layout_as(const CTUI_WM_MARKUP *m, int width, int flags,
                             CTUI_WM_MARKUP_LINES *out) {
  ctui_wm_markup_lines_free(out);
  MU_MEMO memo = {0};
  int chip_id = 0;
  MU_LAY L = {.m = m,
              .memo = &memo,
              .chips = flags & CTUI_WM_MARKUP_LAYOUT_CHIPS,
              .chip_id = &chip_id,
              .frames = (flags & CTUI_WM_MARKUP_LAYOUT_FRAMES) != 0};
  MU_OUT o = {0};
  ctui_wm_buf_add(&o.text, "", 0);
  ctui_wm_markup_blocks(&L, &o, m->root, width, 0);
  free(memo.t);
  if (L.frames) {
    drop_edge_lines(m, &o);
  }
  int *link_line = malloc(sizeof(int) * (size_t)(m->nlinks ? m->nlinks : 1));
  int32_t *line_span = line_spans(&o);
  int *anchor_line = line_span ? anchor_lines(m, &o, line_span) : NULL;
  if (o.text.s == NULL || link_line == NULL || anchor_line == NULL) {
    free(link_line);
    free(anchor_line);
    free(line_span);
    ctui_wm_markup_out_free(&o);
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
      .link_titles = (const char *const *)m->link_titles,
      .link_line = link_line,
      .nlinks = m->nlinks,
      .anchors = (const char *const *)m->anchors,
      .anchor_line = anchor_line,
      .nanchors = m->nanchors,
      .line_span = line_span,
      .width = width,
      .frames = o.frames,
      .nframes = o.nframes,
  };
  if (out->nframes) {
    qsort(out->frames, (size_t)out->nframes, sizeof *out->frames, frame_cmp);
  }
  ctui_logf(E_DBG,
            "[CTUI_WM:MARKUP] - laid out at %d: %d lines, %zu runs @ tick %d\n",
            width, o.nlines, o.nruns, ctui_tick_advance());
  return 0;
}
