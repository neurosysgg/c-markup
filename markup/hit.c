/* What's where: the element under a cell, the element behind a link
 * (markup.h) -- a click's target, a link's for the focus and events. */
#include "markup/markup_internal.h"

#include "ctui.h"

#include <stdlib.h>
#include <string.h>

CTUI_WM_DOM *ctui_wm_markup_dom_edit(CTUI_WM_MARKUP *m) {
  return m ? m->dom : NULL;
}

void ctui_wm_markup_hit_index(CTUI_WM_MARKUP *m) {
  const CTUI_WM_DOM *d = m->dom;
  free(m->span_el);
  m->span_el = NULL;
  if (!d || !m->dom_span || m->nspans <= 0 ||
      !(m->span_el = malloc(sizeof *m->span_el * (size_t)m->nspans))) {
    return;
  }
  for (int i = 0; i < m->nspans; i++) {
    m->span_el[i] = -1;
  }
  /* in document order an element inside comes after the one round it:
   * the innermost one's is what stays */
  for (int e = ctui_wm_dom_next(d, 0, 0, 0); e >= 0;
       e = ctui_wm_dom_next(d, e, 0, 0)) {
    int32_t from = m->dom_span[e * 2], to = m->dom_span[e * 2 + 1];
    if (d->nodes[e].type != CTUI_WM_DOM_ELEM || from < 0) {
      continue;
    }
    for (int32_t k = from; k < to && k < m->nspans; k++) {
      m->span_el[k] = e;
    }
  }
}

/* the innermost element whose spans hold span s, -1 none */
static int holding(const CTUI_WM_MARKUP *m, int32_t s) {
  return m->span_el && s >= 0 && s < m->nspans ? m->span_el[s] : -1;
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

int ctui_wm_markup_node_at(const CTUI_WM_MARKUP *m,
                           const CTUI_WM_MARKUP_LINES *l, int li, int col) {
  if (!m || !m->dom || !m->dom_span || li < 0 || li >= l->nlines) {
    return -1;
  }
  const CTUI_WM_MARKUP_LINE *line = &l->lines[li];
  int at = 0, hit = -1, near = -1, gap = 0;
  for (uint32_t r = line->run; r < line->run + line->nrun; r++) {
    const CTUI_WM_MARKUP_RUN *x = &l->runs[r];
    int w = width_n(l->text + x->off, x->len);
    if (x->span >= 0) {
      if (col >= at && col < at + w) {
        hit = x->span;
        break;
      }
      int dist = col < at ? at - col : col - (at + w) + 1;
      if (near < 0 || dist < gap) {
        near = x->span;
        gap = dist;
      }
    }
    at += w;
  }
  int32_t s = hit >= 0 ? hit : near;
  return s >= 0 ? holding(m, s) : -1;
}

int ctui_wm_markup_link_node(const CTUI_WM_MARKUP *m,
                             const CTUI_WM_MARKUP_LINES *l, int link) {
  if (!m || !m->dom || !m->dom_span || link < 0 || link >= l->nlinks) {
    return -1;
  }
  int c = ctui_wm_markup_control(m, link);
  if (c > 0) {
    return c;
  }
  int li = l->link_line[link];
  if (li < 0 || li >= l->nlines) {
    return -1;
  }
  const CTUI_WM_MARKUP_LINE *line = &l->lines[li];
  for (uint32_t r = line->run; r < line->run + line->nrun; r++) {
    const CTUI_WM_MARKUP_RUN *x = &l->runs[r];
    if (x->link != link || x->span < 0) {
      continue;
    }
    int e = holding(m, x->span);
    for (int a = e; a > 0; a = ctui_wm_dom_parent_elem(m->dom, a)) {
      const char *nm = ctui_wm_dom_name(m->dom, a);
      if (!strcmp(nm, "a") || !strcmp(nm, "area")) {
        return a;
      }
    }
    return e;
  }
  return -1;
}
