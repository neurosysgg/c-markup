/* the element tree changed (dom.h's edits, web v2's set 3): the input's
 * first byte says how many edits (up to 31), each of the next four bytes
 * an edit -- what (make an element / a text, put a node in, take one out,
 * remove it, set a text, an attribute), and three node picks / names --
 * the rest is a page (parsed as a browser's page view does). The edits
 * go to its tree as they are, then the document is made again from it
 * (markup.h's restyle: the cascade and the walk on a tree whose slots
 * aren't in document order) and laid out; the tree read back (as HTML,
 * as text, paths) and its refs checked. Listeners (that change the tree
 * as they hear, stop, cancel) on some nodes hear events dispatched from
 * others; every cell of the layout and every link asked for its
 * element. */
#include "fuzz.h"

#include "markup/markup.h"

#include "ctui.h"

static const char *const NAMES[] = {
    "div", "p",     "span",   "style",  "li",     "ul",  "table",  "tr",
    "td",  "br",    "img",    "input",  "a",      "svg", "pre",    "details",
    "b",   "label", "select", "option", "script", "h1",  "iframe", "summary"};
static const char *const ATTRS[] = {"class", "id",      "style", "open",
                                    "href",  "checked", "value", "hidden"};
static const char *const VALUES[] = {"a",
                                     "display:none",
                                     "b c",
                                     "",
                                     "x",
                                     "#t",
                                     "color:red",
                                     "float:left;width:9em",
                                     "position:absolute",
                                     "p > i { }",
                                     "a & b < c",
                                     "2",
                                     ".a{display:flex}"};

#define N(a) ((int)(sizeof(a) / sizeof *(a)))

/* a listener: the edit its byte says, made as it hears */
static void ear(void *ctx, CTUI_WM_DOM *d, CTUI_WM_DOM_EVENT *ev) {
  uint8_t b = (uint8_t)(uintptr_t)ctx;
  int n = (int)b % d->nnodes;
  switch (b % 7) {
  case 0:
    ctui_wm_dom_remove(d, n);
    break;
  case 1:
    ctui_wm_dom_set_text(d, ev->node, "heard");
    break;
  case 2:
    ev->stop = 1;
    break;
  case 3:
    ev->cancel = 1;
    break;
  case 4:
    ctui_wm_dom_listen(d, n, ev->type, ear, ctx);
    break;
  case 5:
    ctui_wm_dom_unlisten(d, ev->node, ev->type, ear, ctx);
    break;
  default:
    ctui_wm_dom_insert(d, ctui_wm_dom_create(d, "b"), n, -1);
  }
}

/* a node of d's from a byte: any slot (a free one too: the calls must
 * refuse it), now and then -1 */
static int pick(const CTUI_WM_DOM *d, uint8_t b) {
  return b == 255 ? -1 : (int)b % d->nnodes;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  static int init;
  if (!init) {
    ctui_log_init(0);
    init = 1;
  }
  if (size < 1) {
    return 0;
  }
  size_t nops = data[0] % 32;
  if (size < 1 + nops * 4) {
    return 0;
  }
  const uint8_t *ops = data + 1;
  size_t at = 1 + nops * 4;
  char *buf = malloc(size - at + 1);
  memcpy(buf, data + at, size - at);
  CTUI_WM_MARKUP_STATE st = {0};
  CTUI_WM_MARKUP *m =
      ctui_wm_markup_page_as(buf, size - at, 0, NULL, NULL, &st);
  /* the tree is the document's to change here (the inspector goes
   * through the state; a script, later, will change it so) */
  CTUI_WM_DOM *d = m ? (CTUI_WM_DOM *)ctui_wm_markup_dom(m) : NULL;
  CTUI_WM_DOM_REF refs[32];
  int nrefs = 0;
  for (size_t i = 0; d && i < nops; i++) {
    const uint8_t *o = ops + i * 4;
    int a = pick(d, o[1]), b = pick(d, o[2]), c = pick(d, o[3]);
    switch (o[0] & 7) {
    case 0:
      a = ctui_wm_dom_create(d, NAMES[o[1] % N(NAMES)]);
      break;
    case 1:
      a = ctui_wm_dom_create_text(d, VALUES[o[1] % N(VALUES)]);
      break;
    case 2:
      if (a >= 0 && b >= 0) {
        ctui_wm_dom_insert(d, a, b, c);
      }
      break;
    case 3:
      if (a >= 0) {
        ctui_wm_dom_detach(d, a);
      }
      break;
    case 4:
      if (a >= 0) {
        ctui_wm_dom_remove(d, a);
      }
      break;
    case 5:
      if (a >= 0) {
        ctui_wm_dom_set_text(d, a, VALUES[o[2] % N(VALUES)]);
      }
      break;
    case 6:
      if (a >= 0) {
        ctui_wm_dom_set_attr(d, a, ATTRS[o[2] % N(ATTRS)],
                             o[3] & 1 ? NULL : VALUES[o[3] % N(VALUES)]);
      }
      break;
    case 7:
      /* an edit as the inspector makes it: through the state */
      if (a >= 0) {
        ctui_wm_markup_state_edit(&st, d, o[2] % 3, a, ATTRS[o[3] % N(ATTRS)],
                                  VALUES[o[3] % N(VALUES)]);
      }
      break;
    }
    /* now and then a listener, now and then an event */
    if (o[0] & 0x10 && a >= 0) {
      ctui_wm_dom_listen(d, a, o[0] & 0x20 ? "click" : "focus", ear,
                         (void *)(uintptr_t)o[3]);
    }
    if (o[0] & 0x40 && b >= 0) {
      CTUI_WM_DOM_EVENT ev = {.target = b};
      snprintf(ev.type, sizeof ev.type, "%s", o[0] & 0x80 ? "click" : "focus");
      ctui_wm_dom_dispatch(d, &ev);
    }
    if (a >= 0 && nrefs < 32) {
      refs[nrefs++] = ctui_wm_dom_ref(d, a);
    }
  }
  if (d) {
    /* the tree's links agree with each other, and stay inside it */
    for (int n = 0; n < d->nnodes; n++) {
      const CTUI_WM_DOM_NODE *x = &d->nodes[n];
      if (x->type == CTUI_WM_DOM_FREE) {
        continue;
      }
      FUZZ_CHECK(x->parent >= -1 && x->parent < d->nnodes && x->first >= -1 &&
                     x->first < d->nnodes && x->next >= -1 &&
                     x->next < d->nnodes,
                 "node %d's links out of the tree", n);
      FUZZ_CHECK(x->next < 0 || d->nodes[x->next].prev == n,
                 "node %d's next doesn't come back", n);
      FUZZ_CHECK(x->first < 0 || d->nodes[x->first].parent == n,
                 "node %d's first child isn't its", n);
    }
    for (int i = 0; i < nrefs; i++) {
      int n = ctui_wm_dom_deref(d, refs[i]);
      FUZZ_CHECK(n < 0 || d->nodes[n].type != CTUI_WM_DOM_FREE,
                 "a ref names a free slot");
    }
    CTUI_WM_BUF b = {0};
    ctui_wm_dom_html(d, 0, &b);
    ctui_wm_dom_text(d, 0, &b, 0);
    for (int n = 1; n < d->nnodes; n += 7) {
      if (d->nodes[n].type == CTUI_WM_DOM_ELEM) {
        ctui_wm_dom_path(d, n, &b);
      }
    }
    free(b.s);
  }
  CTUI_WM_MARKUP *again = m ? ctui_wm_markup_restyle(m, NULL, &st) : NULL;
  if (again) {
    ctui_wm_markup_free(m);
    m = again;
  }
  if (m) {
    CTUI_WM_MARKUP_LINES l = {0};
    ctui_wm_markup_layout_as(
        m, 40, CTUI_WM_MARKUP_LAYOUT_CHIPS | CTUI_WM_MARKUP_LAYOUT_FRAMES, &l);
    /* what's where (hit.c): each cell's element, each link's */
    const CTUI_WM_DOM *t = ctui_wm_markup_dom(m);
    for (int li = 0; li < l.nlines && li < 64; li++) {
      for (int col = -1; col <= 41; col += 3) {
        int e = ctui_wm_markup_node_at(m, &l, li, col);
        FUZZ_CHECK(e == -1 || (t && e > 0 && e < t->nnodes &&
                               t->nodes[e].type == CTUI_WM_DOM_ELEM),
                   "line %d col %d: element %d", li, col, e);
      }
    }
    for (int k = 0; k < l.nlinks; k++) {
      int e = ctui_wm_markup_link_node(m, &l, k);
      FUZZ_CHECK(e == -1 || (t && e > 0 && e < t->nnodes &&
                             t->nodes[e].type == CTUI_WM_DOM_ELEM),
                 "link %d: element %d", k, e);
    }
    ctui_wm_markup_layout(m, 7, &l);
    ctui_wm_markup_lines_free(&l);
    ctui_wm_markup_free(m);
  }
  /* parsed again, the state's edits made in order */
  m = ctui_wm_markup_page_as(buf, size - at, 0, NULL, NULL, &st);
  ctui_wm_markup_free(m);
  ctui_wm_markup_state_clear(&st);
  free(buf);
  return 0;
}
