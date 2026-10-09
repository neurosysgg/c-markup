#include "markup/css.h"
#include "markup/layout_internal.h"

#include "ctui.h"

#include <stdlib.h>
#include <string.h>

/* The layout's result: the blocks' lines tidied (where controls are
 * drawn), the lines links, anchors and elements fall on, and what finds
 * them later. */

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
      int w = ctui_wm_markup_text_width(o->text.s + x->off, x->len);
      size_t at = o->text.len;
      for (int c = 0; c < w; c++) {
        ctui_buf_add(&o->text, " ", 1);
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
  ctui_buf_add(&o.text, "", 0);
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
      .link_targets = (const char *const *)m->link_targets,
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
    qsort(out->frames, (size_t)out->nframes, sizeof *out->frames,
          ctui_wm_markup_frame_cmp);
  }
  ctui_logf(E_DBG,
            "[CTUI_WM:MARKUP] - laid out at %d: %d lines, %zu runs @ tick %d\n",
            width, o.nlines, o.nruns, ctui_tick_advance());
  return 0;
}
