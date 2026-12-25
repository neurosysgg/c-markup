#include "markup/css.h"
#include "markup/layout_internal.h"
#include "markup/log.h"

#include "json/buf.h"

#include <stdlib.h>
#include <string.h>

/* The layout's result: the blocks' lines tidied (where controls are
 * drawn), the lines links, anchors and elements fall on, and what finds
 * them later. */

void cmarkup_lines_free(CMARKUP_LINES *lines) {
  free(lines->text);
  free(lines->runs);
  free(lines->lines);
  free(lines->link_line);
  free(lines->anchor_line);
  free(lines->line_span);
  free(lines->frames);
  memset(lines, 0, sizeof *lines);
}

/* each line's highest span so far (a table's cells interleave spans on
 * a line, so the running highest): what anchors and elements find their
 * lines by */
static int32_t *line_spans(const MU_OUT *out) {
  int32_t *top =
      malloc(sizeof(int32_t) * (size_t)(out->nlines ? out->nlines : 1));
  if (!top) {
    return NULL;
  }

  int32_t hi = -1;
  for (int li = 0; li < out->nlines; li++) {
    const CMARKUP_LINE *line = &out->lines[li];
    for (uint32_t r = line->run; r < line->run + line->nrun; r++) {
      if (out->runs[r].span > hi) {
        hi = out->runs[r].span;
      }
    }

    top[li] = hi;
  }

  return top;
}

/* the first line whose runs reach span (the last line if none do) */
static int span_line(const int32_t *top, int nlines, int32_t span) {
  int lo = 0;
  int up = nlines;

  while (lo < up) {
    int mid = lo + (up - lo) / 2;
    if (top[mid] >= span) {
      up = mid;
    }

    else {
      lo = mid + 1;
    }
  }

  return lo < nlines ? lo : nlines - 1;
}

static int *anchor_lines(const CMARKUP_MARKUP *markup, const MU_OUT *out,
                         const int32_t *top) {
  int *anchor_line =
      malloc(sizeof(int) * (size_t)(markup->nanchors ? markup->nanchors : 1));
  if (!anchor_line) {
    return NULL;
  }

  for (int i = 0; i < markup->nanchors; i++) {
    anchor_line[i] = span_line(top, out->nlines, markup->anchor_span[i]);
  }

  return anchor_line;
}

int cmarkup_hue_role(int hue) {
  return hue == CMARKUP_CSS_HUE_DIM ? CMARKUP_DIM
         : hue >= CMARKUP_CSS_HUE_RED && hue <= CMARKUP_CSS_HUE_MAGENTA
             ? CMARKUP_RED + hue - CMARKUP_CSS_HUE_RED
             : CMARKUP_TEXT;
}

const CMARKUP_DOM *cmarkup_dom(const CMARKUP_MARKUP *markup) {
  return markup ? markup->dom : NULL;
}

int cmarkup_node_spans(const CMARKUP_MARKUP *markup, int node, int *from,
                       int *to) {
  if (!markup || !markup->dom || !markup->dom_span || node < 0 ||
      node >= markup->dom->nnodes) {
    return 0;
  }

  *from = markup->dom_span[node * 2];
  *to = markup->dom_span[node * 2 + 1];
  return *from >= 0 && *to > *from;
}

int cmarkup_node_lines(const CMARKUP_MARKUP *markup, const CMARKUP_LINES *lines,
                       int node, int *first, int *last) {
  int from;
  int to;

  if (!cmarkup_node_spans(markup, node, &from, &to) || lines->nlines == 0 ||
      !lines->line_span) {
    return 0;
  }

  *first = span_line(lines->line_span, lines->nlines, from);
  *last = span_line(lines->line_span, lines->nlines, to - 1);
  return 1;
}

static int hexval(char ch) {
  return ch >= '0' && ch <= '9'   ? ch - '0'
         : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10
         : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10
                                  : -1;
}

int cmarkup_anchor_line(const CMARKUP_LINES *lines, const char *id) {
  char want[600];
  size_t len = 0;

  for (size_t i = 0; id[i] && len + 1 < sizeof want; i++) {
    int high;
    int low;

    if (id[i] == '%' && (high = hexval(id[i + 1])) >= 0 &&
        (low = hexval(id[i + 2])) >= 0) {
      want[len++] = (char)(high * 16 + low);
      i += 2;
    }

    else {
      want[len++] = id[i];
    }
  }

  want[len] = '\0';
  static const char prefix[] = "user-content-";

  for (int pass = 0; pass < 2; pass++) {
    for (int i = 0; i < lines->nanchors; i++) {
      const char *anchor = lines->anchors[i];
      if (pass && !strncmp(anchor, prefix, sizeof prefix - 1)) {
        anchor += sizeof prefix - 1;
      }

      else if (pass) {
        continue;
      }

      if (!strcmp(anchor, want)) {
        return lines->anchor_line[i];
      }
    }
  }

  return -1;
}

int cmarkup_layout(const CMARKUP_MARKUP *markup, int width,
                   CMARKUP_LINES *out) {
  return cmarkup_layout_as(markup, width, 0, out);
}

/* run shows a picture (its cells blank) */
static int pictured(const CMARKUP_MARKUP *markup, const CMARKUP_RUN *run) {
  return run->span >= 0 && (size_t)run->span < (size_t)markup->nspans &&
         markup->spans[run->span].img >= 0;
}

/* a line of nothing but a button's edges (and blanks): what's left of a
 * button whose label sits in blocks of its own (GitHub's) */
static int edges_only(const CMARKUP_MARKUP *markup, const MU_OUT *out, int li) {
  const CMARKUP_LINE *line = &out->lines[li];
  int edges = 0;

  for (uint32_t r = line->run; r < line->run + line->nrun; r++) {
    const CMARKUP_RUN *run = &out->runs[r];
    if (run->ctl & CMARKUP_CTL_EDGE) {
      if ((run->ctl & CMARKUP_CTL_KIND) != CMARKUP_CTL_BUTTON) {
        return 0; /* a check box's, a field's: all edge by nature */
      }

      edges = 1;
      continue;
    }

    if (run->link >= 0 || run->bg || pictured(markup, run)) {
      return 0;
    }

    for (uint32_t k = 0; k < run->len; k++) {
      if (out->text.s[run->off + k] != ' ') {
        return 0;
      }
    }
  }

  return edges;
}

/* a button's edges on line li with none of its text there (nor a picture
 * of it): blanks (its label elsewhere) */
static void orphan_edges(const CMARKUP_MARKUP *markup, MU_OUT *out, int li) {
  const CMARKUP_LINE *line = &out->lines[li];
  for (uint32_t r = line->run; r < line->run + line->nrun; r++) {
    CMARKUP_RUN *run = &out->runs[r];
    if (!(run->ctl & CMARKUP_CTL_EDGE) ||
        (run->ctl & CMARKUP_CTL_KIND) != CMARKUP_CTL_BUTTON) {
      continue;
    }

    int text = 0;
    for (uint32_t k = line->run; k < line->run + line->nrun && !text; k++) {
      const CMARKUP_RUN *other = &out->runs[k];
      if (other->ctl_id != run->ctl_id || !other->ctl ||
          (other->ctl & CMARKUP_CTL_EDGE)) {
        continue;
      }

      text = pictured(markup, other);
      for (uint32_t c = 0; c < other->len && !text; c++) {
        text = out->text.s[other->off + c] != ' ';
      }
    }

    if (!text) {
      /* the edge's columns kept, as blanks */
      int width = cmarkup_text_width(out->text.s + run->off, run->len);
      size_t at = out->text.len;

      for (int c = 0; c < width; c++) {
        ctui_buf_add(&out->text, " ", 1);
      }

      if (out->text.len == at + (size_t)width) {
        run->off = (uint32_t)at;
        run->len = (uint32_t)width;
        run->ctl = run->ctl_id = 0;
      }
    }
  }
}

/* line li held by a frame (one starting or ending on it) */
static int frame_held(const MU_OUT *out, int li) {
  for (int i = 0; i < out->nframes; i++) {
    if (out->frames[i].first == li || out->frames[i].last == li) {
      return 1;
    }
  }

  return 0;
}

/* line li empty: no runs, or blanks without a link or background */
static int blank_line(const MU_OUT *out, int li) {
  const CMARKUP_LINE *line = &out->lines[li];
  for (uint32_t r = line->run; r < line->run + line->nrun; r++) {
    const CMARKUP_RUN *run = &out->runs[r];
    if (run->link >= 0 || run->bg || run->ctl) {
      return 0;
    }

    for (uint32_t k = 0; k < run->len; k++) {
      if (out->text.s[run->off + k] != ' ') {
        return 0;
      }
    }
  }

  return !line->fill && !line->marquee;
}

/* line li taken out, its runs too, the frames below moved up */
static void line_drop(MU_OUT *out, int li) {
  CMARKUP_LINE gone = out->lines[li];
  memmove(out->runs + gone.run, out->runs + gone.run + gone.nrun,
          (out->nruns - gone.run - gone.nrun) * sizeof *out->runs);
  out->nruns -= gone.nrun;
  memmove(out->lines + li, out->lines + li + 1,
          (size_t)(out->nlines - li - 1) * sizeof *out->lines);
  out->nlines--;

  for (int k = li; k < out->nlines; k++) {
    out->lines[k].run -= gone.nrun;
  }

  for (int i = 0; i < out->nframes; i++) {
    CMARKUP_FRAME *frame = &out->frames[i];
    frame->first -= frame->first > li;
    frame->last -= frame->last >= li;
  }
}

/* run is blanks of no control, link or background */
static int bare_blank(const MU_OUT *out, const CMARKUP_RUN *run) {
  if (run->ctl || run->link >= 0 || run->bg) {
    return 0;
  }

  for (uint32_t k = 0; k < run->len; k++) {
    if (out->text.s[run->off + k] != ' ') {
      return 0;
    }
  }

  return 1;
}

/* on line li, blanks between two parts of the same button (its label,
 * its icon, its edge: a flex row's padding between them) become the
 * button's, so it's drawn as one */
static void bridge_controls(MU_OUT *out, int li) {
  const CMARKUP_LINE *line = &out->lines[li];
  uint32_t end = line->run + line->nrun;

  for (uint32_t i = line->run; i < end; i++) {
    const CMARKUP_RUN *run = &out->runs[i];
    if ((run->ctl & CMARKUP_CTL_KIND) != CMARKUP_CTL_BUTTON) {
      continue;
    }

    /* the next run of the same button past blanks only */
    uint32_t next = i + 1;
    while (next < end && bare_blank(out, &out->runs[next])) {
      next++;
    }

    if (next == i + 1 || next >= end || out->runs[next].ctl_id != run->ctl_id ||
        (out->runs[next].ctl & CMARKUP_CTL_KIND) != CMARKUP_CTL_BUTTON) {
      continue;
    }

    for (uint32_t k = i + 1; k < next; k++) {
      out->runs[k].ctl = (uint8_t)(run->ctl & ~CMARKUP_CTL_EDGE);
      out->runs[k].ctl_id = run->ctl_id;
    }

    i = next - 1;
  }
}

/* those lines dropped where controls are drawn (a frame starting or
 * ending on one keeps it) -- and one of the blank lines that meet there
 * -- the frames below moved up; edges left without their button's text
 * blank, the gaps inside a button bridged */
static void drop_edge_lines(const CMARKUP_MARKUP *markup, MU_OUT *out) {
  for (int li = out->nlines - 1; li >= 0; li--) {
    if (li >= out->nlines || !edges_only(markup, out, li) ||
        frame_held(out, li)) {
      continue;
    }

    line_drop(out, li);
    if (li > 0 && li < out->nlines && blank_line(out, li - 1) &&
        blank_line(out, li) && !frame_held(out, li)) {
      line_drop(out, li);
    }
  }

  for (int li = 0; li < out->nlines; li++) {
    orphan_edges(markup, out, li);
    bridge_controls(out, li);
  }
}

int cmarkup_layout_as(const CMARKUP_MARKUP *markup, int width, int flags,
                      CMARKUP_LINES *out) {
  cmarkup_lines_free(out);
  MU_MEMO memo = {0};
  int chip_id = 0;
  MU_LAY layout = {.m = markup,
                   .memo = &memo,
                   .chips = flags & CMARKUP_LAYOUT_CHIPS,
                   .chip_id = &chip_id,
                   .frames = (flags & CMARKUP_LAYOUT_FRAMES) != 0};
  MU_OUT laid = {0};

  ctui_buf_add(&laid.text, "", 0);
  cmarkup_blocks(&layout, &laid, markup->root, width, 0);
  free(memo.t);

  if (layout.frames) {
    drop_edge_lines(markup, &laid);
  }

  int *link_line =
      malloc(sizeof(int) * (size_t)(markup->nlinks ? markup->nlinks : 1));
  int32_t *line_span = line_spans(&laid);
  int *anchor_line = line_span ? anchor_lines(markup, &laid, line_span) : NULL;

  if (laid.text.s == NULL || link_line == NULL || anchor_line == NULL) {
    free(link_line);
    free(anchor_line);
    free(line_span);
    cmarkup_out_free(&laid);

    return -1;
  }

  for (int i = 0; i < markup->nlinks; i++) {
    link_line[i] = -1;
  }

  for (int li = laid.nlines - 1; li >= 0; li--) {
    const CMARKUP_LINE *line = &laid.lines[li];
    for (uint32_t r = line->run; r < line->run + line->nrun; r++) {
      if (laid.runs[r].link >= 0) {
        link_line[laid.runs[r].link] = li;
      }
    }
  }

  *out = (CMARKUP_LINES){
      .text = laid.text.s,
      .runs = laid.runs,
      .nruns = laid.nruns,
      .lines = laid.lines,
      .nlines = laid.nlines,
      .links = (const char *const *)markup->links,
      .link_titles = (const char *const *)markup->link_titles,
      .link_targets = (const char *const *)markup->link_targets,
      .link_line = link_line,
      .nlinks = markup->nlinks,
      .anchors = (const char *const *)markup->anchors,
      .anchor_line = anchor_line,
      .nanchors = markup->nanchors,
      .line_span = line_span,
      .width = width,
      .frames = laid.frames,
      .nframes = laid.nframes,
  };
  if (out->nframes) {
    qsort(out->frames, (size_t)out->nframes, sizeof *out->frames,
          cmarkup_frame_cmp);
  }

  cmarkup_logf(CMARKUP_LOG_DEBUG, "laid out at %d: %d lines, %zu runs", width,
               laid.nlines, laid.nruns);
  return 0;
}
