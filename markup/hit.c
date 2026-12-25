/* What's where: the element under a cell, the element behind a link
 * (markup.h) -- a click's target, a link's for the focus and events. */
#include "markup/markup_internal.h"

#include "core/utf8.h"

#include <stdlib.h>
#include <string.h>

CMARKUP_DOM *cmarkup_dom_edit(CMARKUP_MARKUP *markup) {
  return markup ? markup->dom : NULL;
}

void cmarkup_hit_index(CMARKUP_MARKUP *markup) {
  const CMARKUP_DOM *dom = markup->dom;
  free(markup->span_el);
  markup->span_el = NULL;

  if (!dom || !markup->dom_span || markup->nspans <= 0 ||
      !(markup->span_el =
            malloc(sizeof *markup->span_el * (size_t)markup->nspans))) {
    return;
  }

  for (int i = 0; i < markup->nspans; i++) {
    markup->span_el[i] = -1;
  }

  /* in document order an element inside comes after the one round it:
   * the innermost one's is what stays */
  for (int elem = cmarkup_dom_next(dom, 0, 0, 0); elem >= 0;
       elem = cmarkup_dom_next(dom, elem, 0, 0)) {
    int32_t from = markup->dom_span[elem * 2];
    int32_t to = markup->dom_span[elem * 2 + 1];

    if (dom->nodes[elem].type != CMARKUP_DOM_ELEM || from < 0) {
      continue;
    }

    for (int32_t k = from; k < to && k < markup->nspans; k++) {
      markup->span_el[k] = elem;
    }
  }
}

/* the innermost element whose spans hold span, -1 none */
static int holding(const CMARKUP_MARKUP *markup, int32_t span) {
  return markup->span_el && span >= 0 && span < markup->nspans
             ? markup->span_el[span]
             : -1;
}

static int width_n(const char *text, size_t len) {
  int width = 0;
  size_t i = 0;

  while (i < len) {
    int cluster_w;
    size_t cluster_len = ctui_utf8_cluster(text + i, len - i, NULL, &cluster_w);

    if (cluster_len == 0) {
      break;
    }

    width += cluster_w;
    i += cluster_len;
  }

  return width;
}

int cmarkup_node_at(const CMARKUP_MARKUP *markup, const CMARKUP_LINES *lines,
                    int li, int col) {
  if (!markup || !markup->dom || !markup->dom_span || li < 0 ||
      li >= lines->nlines) {
    return -1;
  }

  const CMARKUP_LINE *line = &lines->lines[li];
  int at = 0;
  int hit = -1;
  int near = -1;
  int gap = 0;

  for (uint32_t r = line->run; r < line->run + line->nrun; r++) {
    const CMARKUP_RUN *run = &lines->runs[r];
    int width = width_n(lines->text + run->off, run->len);

    if (run->span >= 0) {
      if (col >= at && col < at + width) {
        hit = run->span;
        break;
      }

      int dist = col < at ? at - col : col - (at + width) + 1;
      if (near < 0 || dist < gap) {
        near = run->span;
        gap = dist;
      }
    }

    at += width;
  }

  int32_t span = hit >= 0 ? hit : near;
  return span >= 0 ? holding(markup, span) : -1;
}

int cmarkup_link_node(const CMARKUP_MARKUP *markup, const CMARKUP_LINES *lines,
                      int link) {
  if (!markup || !markup->dom || !markup->dom_span || link < 0 ||
      link >= lines->nlinks) {
    return -1;
  }

  int control = cmarkup_control(markup, link);
  if (control > 0) {
    return control;
  }

  int li = lines->link_line[link];
  if (li < 0 || li >= lines->nlines) {
    return -1;
  }

  const CMARKUP_LINE *line = &lines->lines[li];
  for (uint32_t r = line->run; r < line->run + line->nrun; r++) {
    const CMARKUP_RUN *run = &lines->runs[r];
    if (run->link != link || run->span < 0) {
      continue;
    }

    int elem = holding(markup, run->span);
    for (int above = elem; above > 0;
         above = cmarkup_dom_parent_elem(markup->dom, above)) {
      const char *name = cmarkup_dom_name(markup->dom, above);
      if (!strcmp(name, "a") || !strcmp(name, "area")) {
        return above;
      }
    }

    return elem;
  }

  return -1;
}
