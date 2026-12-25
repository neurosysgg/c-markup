#include "markup/css.h"
#include "markup/layout_internal.h"

#include "core/utf8.h"
#include "json/buf.h"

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
   * line first of out) are width wide, those after it wide */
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
static int ww(const WRAP *wrap) {
  return wrap->o->nlines - 1 - wrap->first < wrap->narrow ? wrap->width
                                                          : wrap->wide;
}

static void img_row(MU_OUT *out, const MU_SPAN *span, int32_t span_at,
                    const char *alt, size_t alt_len, int cols);

/* the rows hanging below the line just ended, on lines of their own */
static void sink_flush(WRAP *wrap) {
  int most = 0;
  for (int i = 0; i < wrap->nsink; i++) {
    most = wrap->sink[i].rows > most ? wrap->sink[i].rows : most;
  }

  for (int r = 0; r < most; r++) {
    cmarkup_line_new(wrap->o, 0);
    int at = 0;

    for (int i = 0; i < wrap->nsink; i++) {
      if (r >= wrap->sink[i].rows) {
        continue;
      }

      for (; at < wrap->sink[i].col; at++) {
        cmarkup_run_add(wrap->o, " ", 1, CMARKUP_TEXT, 0, -1);
      }

      img_row(wrap->o, wrap->sink[i].sp, wrap->sink[i].span, NULL, 0,
              wrap->sink[i].cols);
      at += wrap->sink[i].cols;
    }
  }

  wrap->nsink = 0;
}

/* the line being written ends: the next one begins */
static void wrap_line(WRAP *wrap) {
  sink_flush(wrap);
  cmarkup_line_new(wrap->o, 0);
  wrap->col = 0;
}

#define CTL(sp) ((sp)->ctl | (sp)->ctl_id << 8 | (sp)->bg << 16)

/* first and second are the same inline chip's */
static int same_chip(const MU_SPAN *first, const MU_SPAN *second) {
  return first && second && first->ctl_id == second->ctl_id &&
         (first->ctl & CMARKUP_CTL_KIND) == CMARKUP_CTL_CHIP &&
         (second->ctl & CMARKUP_CTL_KIND) == CMARKUP_CTL_CHIP;
}

static void seg_emit(WRAP *wrap, const SEG *seg) {
  int32_t span_at = (int32_t)(seg->sp - wrap->spans);
  if (wrap->col + seg->w <= ww(wrap)) {
    cmarkup_run_span(wrap->o, seg->s, seg->n, seg->sp->role, seg->sp->attr,
                     seg->sp->hue, seg->sp->link, span_at, CTL(seg->sp));
    wrap->col += seg->w;
    return;
  }

  /* longer than what's left: cut by clusters */
  size_t i = 0;
  while (i < seg->n) {
    int cluster_w;
    size_t cluster_len =
        ctui_utf8_cluster(seg->s + i, seg->n - i, NULL, &cluster_w);

    if (cluster_len == 0) {
      break;
    }

    if (wrap->col + cluster_w > ww(wrap) && wrap->col > 0) {
      wrap_line(wrap);
    }

    cmarkup_run_span(wrap->o, seg->s + i, cluster_len, seg->sp->role,
                     seg->sp->attr, seg->sp->hue, seg->sp->link, span_at,
                     CTL(seg->sp));
    wrap->col += cluster_w;
    i += cluster_len;
  }
}

static void word_flush(WRAP *wrap) {
  if (wrap->nseg == 0) {
    return;
  }

  if (wrap->col > 0) {
    int has_space = wrap->space != NULL;
    if (wrap->col + has_space + wrap->word_w <= ww(wrap)) {
      if (has_space) {
        cmarkup_run_span(wrap->o, " ", 1, wrap->space->role, wrap->space->attr,
                         wrap->space->hue, wrap->space->link,
                         (int32_t)(wrap->space - wrap->spans),
                         wrap->space->bg << 16);
        wrap->col++;
      }
    }

    else if (has_space || wrap->word_w <= ww(wrap)) {
      wrap_line(wrap);
    }
  }

  for (int i = 0; i < wrap->nseg; i++) {
    seg_emit(wrap, &wrap->seg[i]);
  }

  wrap->nseg = 0;
  wrap->word_w = 0;
  wrap->space = NULL;
}

static void seg_add(WRAP *wrap, const MU_SPAN *span, const char *text,
                    size_t len, int cluster_w) {
  if (wrap->nseg && wrap->seg[wrap->nseg - 1].sp == span &&
      wrap->seg[wrap->nseg - 1].s + wrap->seg[wrap->nseg - 1].n == text) {
    wrap->seg[wrap->nseg - 1].n += len;
    wrap->seg[wrap->nseg - 1].w += cluster_w;
  }

  else {
    if (wrap->nseg == wrap->seg_cap) {
      int cap = wrap->seg_cap ? wrap->seg_cap * 2 : 16;
      SEG *grown = realloc(wrap->seg, (size_t)cap * sizeof *grown);

      if (grown == NULL) {
        return;
      }

      wrap->seg = grown;
      wrap->seg_cap = cap;
    }

    wrap->seg[wrap->nseg++] = (SEG){span, text, len, cluster_w};
  }

  wrap->word_w += cluster_w;
}

/* --- pictures (where frames are drawn) --- */

/* the most lines a picture takes */
#define IMG_ROWS 200
/* the most a framed page fitted to its length is (a fuzzed one can't
 * ask for more) */
#define IFRAME_ROWS 4000

/* a cell on screen, px (set_cell()): the whole program's, one terminal */
static int g_cw = 8, g_ch = 16;

void cmarkup_set_cell(int cell_w, int cell_h) {
  int ok = cell_w > 0 && cell_h > 0 && cell_w < 256 && cell_h < 512;
  g_cw = ok ? cell_w : 8;
  g_ch = ok ? cell_h : 16;
}

/* picture image's box at width, a cell g_cw x g_ch px: 1 with *cols x *rows,
 * 0 when its size isn't known (its alt text then, in a box of its own),
 * -1 when there's nothing to see (a spacer, a tracking pixel) */
static int img_cells(const CMARKUP_IMAGE *image, int width, int *cols,
                     int *rows) {
  long w = image->pct ? 0 : image->w;
  long h = image->h;

  if (image->pct && image->w > 0 && !MEASURING(width)) {
    w = (long)image->w * width * g_cw / 100;
  }

  if (w > 0 && h > 0) {
    /* the page's own */
  }

  else if (w > 0 && image->nw > 0) {
    h = (long)image->nh * w / image->nw;
  }

  else if (h > 0 && image->nh > 0) {
    w = (long)image->nw * h / image->nh;
  }

  else if (!w && !h && image->nw > 0) {
    w = image->nw;
    h = image->nh;
  }

  if ((w > 0 && w <= 2) || (h > 0 && h <= 2)) {
    return -1;
  }

  if (w <= 0 || h <= 0) {
    return 0;
  }

  if (h > g_ch && h <= g_ch * 3 / 2 && !image->iframe) {
    /* an icon, a badge: a line high, in the line */
    w = w * g_ch / h;
    h = g_ch;
  }

  long wide = (w + g_cw / 2) / g_cw;
  long high = (h + g_ch / 2) / g_ch;

  wide = wide < 1 ? 1 : wide;
  high = high < 1 ? 1 : high;

  if (wide > width) {
    /* a picture keeps its shape, a framed page its height */
    high = image->iframe ? high : high * width / wide;
    wide = width;
  }

  if (image->iframe && image->rows > 0) {
    /* fitted to its page: all of it, no scrolling inside */
    *cols = (int)wide;
    *rows = image->rows < IFRAME_ROWS ? image->rows : IFRAME_ROWS;
    return 1;
  }

  if (high > IMG_ROWS) {
    wide = wide * IMG_ROWS / high;
    high = IMG_ROWS;
  }

  *cols = wide < 1 ? 1 : (int)wide;
  *rows = high < 1 ? 1 : (int)high;
  return 1;
}

/* a row of a picture's box: blanks, its first one the alt text after the
 * icon's two columns and a blank (cut to the box) */
static void img_row(MU_OUT *out, const MU_SPAN *span, int32_t span_at,
                    const char *alt, size_t alt_len, int cols) {
  int col = 0;
  /* in a control (a button's icon): its cells are the control's */
  int ctl = CTL(span) & 0xffff;

  if (alt) {
    int icon_cols = cols < 3 ? cols : 3;
    cmarkup_run_span(out, "   ", (size_t)icon_cols, CMARKUP_TEXT, 0, 0,
                     span->link, span_at, ctl);
    col = icon_cols;
    size_t i = 0;

    while (i < alt_len) {
      int cluster_w;
      size_t cluster_len =
          ctui_utf8_cluster(alt + i, alt_len - i, NULL, &cluster_w);

      if (cluster_len == 0 || col + cluster_w > cols) {
        break;
      }

      cmarkup_run_span(out, alt + i, cluster_len, span->role, span->attr,
                       span->hue, span->link, span_at, ctl);
      col += cluster_w;
      i += cluster_len;
    }
  }

  for (; col < cols; col++) {
    cmarkup_run_span(out, " ", 1, CMARKUP_TEXT, 0, 0, span->link, span_at, ctl);
  }
}

/* a picture this many lines high or less sits in the line (an 88x31
 * button: 2), its bottom row on the text's line */
#define IMG_INLINE_ROWS 3

/* the scratch line (the last, from line_new) moved to the end of line line_at's
 * runs, after the blanks that bring it to col; the lines after it keep
 * theirs */
static void scratch_to(MU_OUT *out, int line_at, int col) {
  CMARKUP_LINE scratch = out->lines[--out->nlines];
  int have = 0;

  for (uint32_t r = out->lines[line_at].run;
       r < out->lines[line_at].run + out->lines[line_at].nrun; r++) {
    have +=
        cmarkup_text_width(out->text.s + out->runs[r].off, out->runs[r].len);
  }

  size_t nmoved = scratch.nrun;
  CMARKUP_RUN *moved = malloc((nmoved + 1) * sizeof *moved);

  if (moved == NULL) {
    out->nruns = scratch.run; /* dropped */
    return;
  }

  memcpy(moved, out->runs + scratch.run, nmoved * sizeof *moved);
  size_t pad = 0;

  if (have < col) {
    /* the gap: a run of blanks of its own */
    pad = 1;
    size_t at = out->text.len;

    for (int i = have; i < col; i++) {
      ctui_buf_add(&out->text, " ", 1);
    }

    memmove(moved + 1, moved, nmoved * sizeof *moved);
    moved[0] = (CMARKUP_RUN){.off = (uint32_t)at,
                             .len = (uint32_t)(col - have),
                             .role = CMARKUP_TEXT,
                             .link = -1,
                             .span = -1};
  }

  out->nruns = scratch.run;
  if (out->nruns + nmoved + pad >
      out->runs_cap) { /* the blanks' run: one more */
    size_t cap = out->runs_cap ? out->runs_cap * 2 : 64;
    CMARKUP_RUN *grown = realloc(out->runs, cap * sizeof *grown);

    if (grown == NULL) {
      free(moved);
      return;
    }

    out->runs = grown;
    out->runs_cap = cap;
  }

  size_t at = out->lines[line_at].run + out->lines[line_at].nrun;
  size_t add = nmoved + pad;

  memmove(out->runs + at + add, out->runs + at,
          (out->nruns - at) * sizeof *moved);
  memcpy(out->runs + at, moved, add * sizeof *moved);
  out->nruns += add;
  out->lines[line_at].nrun += (uint32_t)add;

  for (int j = line_at + 1; j < out->nlines; j++) {
    out->lines[j].run += (uint32_t)add;
  }

  free(moved);
}

/* the line being written gets rise lines above it (new empty ones on
 * top of those it has, painted as it is; what's on them and their frames
 * moving down) */
static void rise_to(WRAP *wrap, int rise) {
  MU_OUT *out = wrap->o;
  int last = out->nlines - 1;

  if (wrap->rise_line != last) {
    wrap->rise = 0;
  }

  int more = rise - wrap->rise;
  wrap->rise_line = last;

  if (more <= 0) {
    return;
  }

  int fill = out->lines[last].fill;
  for (int i = 0; i < more; i++) {
    cmarkup_line_new(out, fill);
  }

  if (out->nlines != last + 1 + more) {
    out->nlines = last + 1; /* without memory: no rise */
    return;
  }

  int top = last - wrap->rise;
  memmove(out->lines + top + more, out->lines + top,
          (size_t)(last + 1 - top) * sizeof *out->lines);

  for (int i = 0; i < more; i++) {
    out->lines[top + i] = (CMARKUP_LINE){.run = out->lines[top + more].run,
                                         .fill = (uint8_t)fill};
  }

  for (int i = 0; i < out->nframes; i++) {
    if (out->frames[i].first >= top) {
      out->frames[i].first += more;
      out->frames[i].last += more;
    }
  }

  wrap->rise = rise;
  wrap->rise_line = last + more;
}

/* the picture spans[from..to) stand for, floated: 1 if it went into a
 * float of its own (wrap->fl), from the line being written when it's
 * empty, else from the next; the paragraph's lines beside it narrower */
static int img_float(const MU_LAY *layout, WRAP *wrap, int from, int to) {
  const MU_SPAN *span = &layout->m->spans[from];
  const CMARKUP_IMAGE *image = &layout->m->images[span->img];
  MU_FLOAT *floated = wrap->fl;
  int cols;
  int rows;
  int full = wrap->wide;

  if (!floated || floated->side || !image->floated || wrap->narrow ||
      img_cells(image, full, &cols, &rows) <= 0 ||
      cols + 1 + FLOAT_TEXT > full || cols * 100 > full * FLOAT_MOST) {
    return 0;
  }

  MU_OUT *laid = &floated->f;
  for (int r = 0; r < rows; r++) {
    cmarkup_line_new(laid, 0);
    img_row(laid, span, to - 1, NULL, 0, cols);
  }

  if (laid->nlines != rows) {
    cmarkup_out_free(laid);
    return 0;
  }

  cmarkup_frame(laid, 0, rows - 1, 0, cols, CMARKUP_FRAME_IMAGE, 0xf, 1,
                CMARKUP_FLUSH_ROWS | CMARKUP_FLUSH_COLS);
  if (laid->nframes) {
    laid->frames[0].img = span->img;
  }

  floated->side = image->floated == CMARKUP_CSS_FLOAT_LEFT
                      ? CMARKUP_CSS_FLOAT_LEFT
                      : CMARKUP_CSS_FLOAT_RIGHT;
  floated->cols = floated->side == CMARKUP_CSS_FLOAT_LEFT ? cols + 1 : cols;
  floated->text = full - cols - 1;
  floated->at = full - cols;
  floated->next = 0;
  floated->from = wrap->o->nlines - (wrap->col == 0);
  wrap->first = floated->from;
  wrap->narrow = rows;
  wrap->width = floated->text;

  return 1;
}

/* the picture spans[from..to) stand for (its alt text, "[...]") laid out
 * as its box: inline when it's up to IMG_INLINE_ROWS lines high (its rows
 * above the line rising over it), else on lines of its own */
static void img_emit(const MU_LAY *layout, WRAP *wrap, int from, int to) {
  const MU_SPAN *span = &layout->m->spans[from];
  const CMARKUP_IMAGE *image = &layout->m->images[span->img];
  /* the alt text without its brackets */
  const char *alt = layout->m->text.s + span->off;
  size_t alt_len =
      layout->m->spans[to - 1].off + layout->m->spans[to - 1].len - span->off;

  if (alt_len >= 2 && alt[0] == '[' && alt[alt_len - 1] == ']') {
    alt++;
    alt_len -= 2;
  }

  alt_len = image->quiet ? 0 : alt_len; /* "image" says nothing */
  int cols;
  int rows;
  int known = img_cells(image, ww(wrap), &cols, &rows);

  if (known < 0) {
    return;
  }

  if (!known) {
    /* the icon, the alt text: a line */
    rows = 1;
    cols = 3 + cmarkup_text_width(alt, alt_len) + (alt_len > 0);
    cols = cols > ww(wrap) ? ww(wrap) : cols;
  }

  MU_OUT *out = wrap->o;
  int32_t span_at = to - 1;
  /* a quiet picture (an icon) had its blank after it folded into the one
   * before it: given back after it */
  const MU_SPAN *before = image->quiet ? wrap->space : NULL;
  int inline_rows = rows > 1 && rows <= IMG_INLINE_ROWS && cols < ww(wrap);

  if (rows > 1 && !inline_rows && wrap->col > 0) {
    wrap_line(wrap);
  }

  else if (wrap->col > 0 && wrap->space && wrap->col + 1 + cols <= ww(wrap)) {
    cmarkup_run_span(out, " ", 1, wrap->space->role, wrap->space->attr,
                     wrap->space->hue, wrap->space->link,
                     (int32_t)(wrap->space - wrap->spans),
                     wrap->space->bg << 16);
    wrap->col++;
  }

  else if (wrap->col > 0 && wrap->col + cols > ww(wrap)) {
    wrap_line(wrap);
  }

  wrap->space = NULL;
  int first = out->nlines - 1;
  int col = wrap->col;

  if (inline_rows) {
    /* by vertical-align: its rows above the line (each written on a
     * scratch line and moved into place), its row on it, those below
     * it hanging (sink_flush()) -- its bottom row on the line unless the
     * page says otherwise */
    int valign = image->valign;
    int above = valign == CMARKUP_CSS_VALIGN_TOP      ? 0
                : valign == CMARKUP_CSS_VALIGN_MIDDLE ? rows / 2
                                                      : rows - 1;

    if (above < rows - 1 &&
        wrap->nsink == (int)(sizeof wrap->sink / sizeof *wrap->sink)) {
      above = rows - 1;
    }

    int below = rows - 1 - above;
    rise_to(wrap, above);
    int base = out->nlines - 1;

    if (wrap->rise_line == base && wrap->rise >= above) {
      for (int r = 0; r < above; r++) {
        cmarkup_line_new(out, 0);
        if (out->nlines != base + 2) {
          break;
        }

        img_row(out, span, span_at, r == 0 ? alt : NULL, alt_len, cols);
        scratch_to(out, base - above + r, col);
      }

      first = base - above;
      img_row(out, span, span_at, above == 0 ? alt : NULL,
              above == 0 ? alt_len : 0, cols);

      if (below) {
        wrap->sink[wrap->nsink].sp = span;
        wrap->sink[wrap->nsink].span = span_at;
        wrap->sink[wrap->nsink].col = col;
        wrap->sink[wrap->nsink].cols = cols;
        wrap->sink[wrap->nsink++].rows = below;
      }

      int frame_at = out->nframes;
      cmarkup_frame(out, first, base + below, col, cols, CMARKUP_FRAME_IMAGE,
                    0xf, 1, CMARKUP_FLUSH_ROWS | CMARKUP_FLUSH_COLS);

      if (out->nframes > frame_at) {
        out->frames[frame_at].img = span->img;
      }

      wrap->col = col + cols;
      wrap->space = before;
      return;
    }

    rows = 1; /* without memory: a line of it */
  }

  for (int r = 0; r < rows; r++) {
    if (r) {
      cmarkup_line_new(out, 0);
    }

    img_row(out, span, span_at, r == 0 ? alt : NULL, alt_len, cols);
  }

  int frame_at = out->nframes;
  cmarkup_frame(out, first, first + rows - 1, col, cols, CMARKUP_FRAME_IMAGE,
                0xf, 1, CMARKUP_FLUSH_ROWS | CMARKUP_FLUSH_COLS);

  if (out->nframes > frame_at) {
    out->frames[frame_at].img = span->img;
  }

  wrap->col = col + cols;
  if (rows > 1) {
    wrap_line(wrap);
  }

  else {
    wrap->space = before;
  }
}

/* breaks at a leaf's start and end draw nothing, and more than two in a
 * row one empty line (as in a browser: HTML mail and READMEs pile up
 * <br>s around their blocks) */
void cmarkup_wrap_beside(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                         int width, int narrow, int wide, MU_FLOAT *floated) {
  WRAP wrap = {.spans = layout->m->spans,
               .o = out,
               .width = width,
               .rise_line = -1,
               .narrow = narrow,
               .wide = wide,
               .fl = floated};
  cmarkup_line_new(out, 0);

  if (out->nlines == 0) {
    return; /* without memory */
  }

  int first = out->nlines - 1;
  wrap.first = first;

  for (int i = node->sp; i < node->sp + node->nsp; i++) {
    const MU_SPAN *span = &layout->m->spans[i];
    if (cmarkup_quiet(layout, span)) {
      continue;
    }

    if (span->img >= 0 && layout->frames && span->img < layout->m->nimages &&
        layout->m->images[span->img].iframe != CMARKUP_IFRAME_TEXT) {
      /* a picture: its spans as one box */
      int to = i + 1;
      while (to < node->sp + node->nsp &&
             layout->m->spans[to].img == span->img) {
        to++;
      }

      word_flush(&wrap);
      wrap.glued = NULL;

      if (!img_float(layout, &wrap, i, to)) {
        img_emit(layout, &wrap, i, to);
      }

      i = to - 1;
      continue;
    }

    if (span->brk) {
      word_flush(&wrap);
      int cur_empty = out->lines[out->nlines - 1].nrun == 0;

      if ((cur_empty && out->nlines - 1 == first) ||
          (cur_empty && out->nlines - 2 >= first &&
           out->lines[out->nlines - 2].nrun == 0)) {
        continue;
      }

      wrap_line(&wrap);
      wrap.space = NULL;
      continue;
    }

    if ((span->ctl & (CMARKUP_CTL_KIND | CMARKUP_CTL_EDGE)) ==
        (CMARKUP_CTL_CHIP | CMARKUP_CTL_EDGE)) {
      /* an inline chip's edge: only round a drawn frame, which a word
       * glued to it would touch -- a space between them there */
      if (!layout->chips) {
        continue;
      }

      const SEG *last = wrap.nseg ? &wrap.seg[wrap.nseg - 1] : NULL;
      if (last && !same_chip(last->sp, span)) {
        word_flush(&wrap);
        wrap.space = wrap.col > 0 ? span : NULL;
      }

      else if (last) {
        wrap.glued = span; /* its right edge */
      }
    }

    else if (wrap.glued && span->len && !same_chip(span, wrap.glued) &&
             layout->m->text.s[span->off] != ' ') {
      word_flush(&wrap);
      wrap.space = wrap.col > 0 ? wrap.glued : NULL;
    }

    if (span->len && !same_chip(span, wrap.glued)) {
      wrap.glued = NULL;
    }

    const char *text = layout->m->text.s + span->off;
    size_t at = 0;

    while (at < span->len) {
      int cluster_w;
      size_t cluster_len =
          ctui_utf8_cluster(text + at, span->len - at, NULL, &cluster_w);

      if (cluster_len == 0) {
        break;
      }

      /* a code span's spaces are its own, a control's: no break there */
      if (text[at] == ' ' && span->role != CMARKUP_CODE && !span->ctl) {
        word_flush(&wrap);
        if (wrap.col > 0) {
          wrap.space = span;
        }
      }

      else {
        seg_add(&wrap, span, text + at, cluster_len, cluster_w);
      }

      at += cluster_len;
    }
  }

  word_flush(&wrap);
  sink_flush(&wrap);
  free(wrap.seg);

  while (out->nlines - 1 > first && out->lines[out->nlines - 1].nrun == 0) {
    out->nlines--;
  }
}
