#include "markup/css.h"
#include "markup/layout_internal.h"

#include "ctui.h"

#include <stdlib.h>
#include <string.h>

/* Paragraphs: a leaf's spans word-wrapped into lines, the pictures among
 * them laid out as boxes (in the line, on lines of their own, or floated
 * beside the paragraph) where frames are drawn. */

/* --- paragraphs: spans word-wrapped --- */

typedef struct {
  const MU_SPAN *sp;
  const char *s; /* in the document's text */
  size_t n;
  int w;
} SEG;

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
    ctui_wm_markup_run_span(w->o, g->s, g->n, g->sp->role, g->sp->attr,
                            g->sp->hue, g->sp->link, span, CTL(g->sp));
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
    ctui_wm_markup_run_span(w->o, g->s + i, k, g->sp->role, g->sp->attr,
                            g->sp->hue, g->sp->link, span, CTL(g->sp));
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
        ctui_wm_markup_run_span(
            w->o, " ", 1, w->space->role, w->space->attr, w->space->hue,
            w->space->link, (int32_t)(w->space - w->spans), w->space->bg << 16);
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
/* the most a framed page fitted to its length is (a fuzzed one can't
 * ask for more) */
#define IFRAME_ROWS 4000

/* a cell on screen, px (set_cell()): the whole program's, one terminal */
static int g_cw = 8, g_ch = 16;

void ctui_wm_markup_set_cell(int cw, int ch) {
  int ok = cw > 0 && ch > 0 && cw < 256 && ch < 512;
  g_cw = ok ? cw : 8;
  g_ch = ok ? ch : 16;
}

/* picture im's box at width, a cell g_cw x g_ch px: 1 with *cols x *rows,
 * 0 when its size isn't known (its alt text then, in a box of its own),
 * -1 when there's nothing to see (a spacer, a tracking pixel) */
static int img_cells(const CTUI_WM_MARKUP_IMAGE *im, int width, int *cols,
                     int *rows) {
  long w = im->pct ? 0 : im->w, h = im->h;
  if (im->pct && im->w > 0 && !MEASURING(width)) {
    w = (long)im->w * width * g_cw / 100;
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
  if (h > g_ch && h <= g_ch * 3 / 2 && !im->iframe) {
    /* an icon, a badge: a line high, in the line */
    w = w * g_ch / h;
    h = g_ch;
  }
  long c = (w + g_cw / 2) / g_cw, r = (h + g_ch / 2) / g_ch;
  c = c < 1 ? 1 : c;
  r = r < 1 ? 1 : r;
  if (c > width) {
    /* a picture keeps its shape, a framed page its height */
    r = im->iframe ? r : r * width / c;
    c = width;
  }
  if (im->iframe && im->rows > 0) {
    /* fitted to its page: all of it, no scrolling inside */
    *cols = (int)c;
    *rows = im->rows < IFRAME_ROWS ? im->rows : IFRAME_ROWS;
    return 1;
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
    ctui_wm_markup_run_span(o, "   ", (size_t)k, CTUI_WM_MARKUP_TEXT, 0, 0,
                            sp->link, span, ctl);
    col = k;
    size_t i = 0;
    while (i < altn) {
      int cw;
      size_t c = ctui_utf8_cluster(alt + i, altn - i, NULL, &cw);
      if (c == 0 || col + cw > cols) {
        break;
      }
      ctui_wm_markup_run_span(o, alt + i, c, sp->role, sp->attr, sp->hue,
                              sp->link, span, ctl);
      col += cw;
      i += c;
    }
  }
  for (; col < cols; col++) {
    ctui_wm_markup_run_span(o, " ", 1, CTUI_WM_MARKUP_TEXT, 0, 0, sp->link,
                            span, ctl);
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
    have +=
        ctui_wm_markup_text_width(o->text.s + o->runs[r].off, o->runs[r].len);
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
      ctui_buf_add(&o->text, " ", 1);
    }
    memmove(moved + 1, moved, n * sizeof *moved);
    moved[0] = (CTUI_WM_MARKUP_RUN){.off = (uint32_t)at,
                                    .len = (uint32_t)(col - have),
                                    .role = CTUI_WM_MARKUP_TEXT,
                                    .link = -1,
                                    .span = -1};
  }
  o->nruns = sl.run;
  if (o->nruns + n + pad > o->runs_cap) { /* the blanks' run: one more */
    size_t cap = o->runs_cap ? o->runs_cap * 2 : 64;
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
    cols = 3 + ctui_wm_markup_text_width(alt, altn) + (altn > 0);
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
    ctui_wm_markup_run_span(o, " ", 1, w->space->role, w->space->attr,
                            w->space->hue, w->space->link,
                            (int32_t)(w->space - w->spans), w->space->bg << 16);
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
void ctui_wm_markup_wrap_beside(const MU_LAY *L, MU_OUT *o, const MU_NODE *n,
                                int width, int narrow, int wide, MU_FLOAT *fl) {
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
    if (ctui_wm_markup_quiet(L, sp)) {
      continue;
    }
    if (sp->img >= 0 && L->frames && sp->img < L->m->nimages &&
        L->m->images[sp->img].iframe != CTUI_WM_MARKUP_IFRAME_TEXT) {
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
