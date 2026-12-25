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

#include "json/buf.h"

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
static void ear(void *ctx, CMARKUP_DOM *dom, CMARKUP_DOM_EVENT *event) {
  uint8_t byte = (uint8_t)(uintptr_t)ctx;
  int node = (int)byte % dom->nnodes;

  switch (byte % 7) {
  case 0:
    cmarkup_dom_remove(dom, node);
    break;
  case 1:
    cmarkup_dom_set_text(dom, event->node, "heard");
    break;
  case 2:
    event->stop = 1;
    break;
  case 3:
    event->cancel = 1;
    break;
  case 4:
    cmarkup_dom_listen(dom, node, event->type, ear, ctx);
    break;
  case 5:
    cmarkup_dom_unlisten(dom, event->node, event->type, ear, ctx);
    break;
  default:
    cmarkup_dom_insert(dom, cmarkup_dom_create(dom, "b"), node, -1);
  }
}

/* a node of dom's from a byte: any slot (a free one too: the calls must
 * refuse it), now and then -1 */
static int pick(const CMARKUP_DOM *dom, uint8_t byte) {
  return byte == 255 ? -1 : (int)byte % dom->nnodes;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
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
  CMARKUP_STATE state = {0};
  CMARKUP_MARKUP *markup =
      cmarkup_page_as(buf, size - at, 0, NULL, NULL, &state);
  /* the tree is the document's to change here (the inspector goes
   * through the state; a script, later, will change it so) */
  CMARKUP_DOM *dom = markup ? (CMARKUP_DOM *)cmarkup_dom(markup) : NULL;
  CMARKUP_DOM_REF refs[32];
  int nrefs = 0;

  for (size_t i = 0; dom && i < nops; i++) {
    const uint8_t *op = ops + i * 4;
    int node = pick(dom, op[1]);
    int parent = pick(dom, op[2]);
    int before = pick(dom, op[3]);

    switch (op[0] & 7) {
    case 0:
      node = cmarkup_dom_create(dom, NAMES[op[1] % N(NAMES)]);
      break;
    case 1:
      node = cmarkup_dom_create_text(dom, VALUES[op[1] % N(VALUES)]);
      break;
    case 2:
      if (node >= 0 && parent >= 0) {
        cmarkup_dom_insert(dom, node, parent, before);
      }

      break;
    case 3:
      if (node >= 0) {
        cmarkup_dom_detach(dom, node);
      }

      break;
    case 4:
      if (node >= 0) {
        cmarkup_dom_remove(dom, node);
      }

      break;
    case 5:
      if (node >= 0) {
        cmarkup_dom_set_text(dom, node, VALUES[op[2] % N(VALUES)]);
      }

      break;
    case 6:
      if (node >= 0) {
        cmarkup_dom_set_attr(dom, node, ATTRS[op[2] % N(ATTRS)],
                             op[3] & 1 ? NULL : VALUES[op[3] % N(VALUES)]);
      }

      break;
    case 7:
      /* an edit as the inspector makes it: through the state */
      if (node >= 0) {
        cmarkup_state_edit(&state, dom, op[2] % 3, node,
                           ATTRS[op[3] % N(ATTRS)], VALUES[op[3] % N(VALUES)]);
      }

      break;
    }

    /* now and then a listener, now and then an event */
    if (op[0] & 0x10 && node >= 0) {
      cmarkup_dom_listen(dom, node, op[0] & 0x20 ? "click" : "focus", ear,
                         (void *)(uintptr_t)op[3]);
    }

    if (op[0] & 0x40 && parent >= 0) {
      CMARKUP_DOM_EVENT event = {.target = parent};
      snprintf(event.type, sizeof event.type, "%s",
               op[0] & 0x80 ? "click" : "focus");
      cmarkup_dom_dispatch(dom, &event);
    }

    if (node >= 0 && nrefs < 32) {
      refs[nrefs++] = cmarkup_dom_ref(dom, node);
    }
  }

  if (dom) {
    /* the tree's links agree with each other, and stay inside it */
    for (int node = 0; node < dom->nnodes; node++) {
      const CMARKUP_DOM_NODE *record = &dom->nodes[node];
      if (record->type == CMARKUP_DOM_FREE) {
        continue;
      }

      FUZZ_CHECK(record->parent >= -1 && record->parent < dom->nnodes &&
                     record->first >= -1 && record->first < dom->nnodes &&
                     record->next >= -1 && record->next < dom->nnodes,
                 "node %d's links out of the tree", node);
      FUZZ_CHECK(record->next < 0 || dom->nodes[record->next].prev == node,
                 "node %d's next doesn't come back", node);
      FUZZ_CHECK(record->first < 0 || dom->nodes[record->first].parent == node,
                 "node %d's first child isn't its", node);
    }

    for (int i = 0; i < nrefs; i++) {
      int node = cmarkup_dom_deref(dom, refs[i]);
      FUZZ_CHECK(node < 0 || dom->nodes[node].type != CMARKUP_DOM_FREE,
                 "a ref names a free slot");
    }

    CTUI_BUF written = {0};
    cmarkup_dom_html(dom, 0, &written);
    cmarkup_dom_text(dom, 0, &written, 0);

    for (int node = 1; node < dom->nnodes; node += 7) {
      if (dom->nodes[node].type == CMARKUP_DOM_ELEM) {
        cmarkup_dom_path(dom, node, &written);
      }
    }

    free(written.s);
  }

  CMARKUP_MARKUP *again = markup ? cmarkup_restyle(markup, NULL, &state) : NULL;
  if (again) {
    cmarkup_free(markup);
    markup = again;
  }

  if (markup) {
    CMARKUP_LINES lines = {0};
    cmarkup_layout_as(markup, 40, CMARKUP_LAYOUT_CHIPS | CMARKUP_LAYOUT_FRAMES,
                      &lines);
    /* what's where (hit.c): each cell's element, each link's */
    const CMARKUP_DOM *tree = cmarkup_dom(markup);

    for (int li = 0; li < lines.nlines && li < 64; li++) {
      for (int col = -1; col <= 41; col += 3) {
        int elem = cmarkup_node_at(markup, &lines, li, col);
        FUZZ_CHECK(elem == -1 || (tree && elem > 0 && elem < tree->nnodes &&
                                  tree->nodes[elem].type == CMARKUP_DOM_ELEM),
                   "line %d col %d: element %d", li, col, elem);
      }
    }

    for (int k = 0; k < lines.nlinks; k++) {
      int elem = cmarkup_link_node(markup, &lines, k);
      FUZZ_CHECK(elem == -1 || (tree && elem > 0 && elem < tree->nnodes &&
                                tree->nodes[elem].type == CMARKUP_DOM_ELEM),
                 "link %d: element %d", k, elem);
    }

    cmarkup_layout(markup, 7, &lines);
    cmarkup_lines_free(&lines);
    cmarkup_free(markup);
  }

  /* parsed again, the state's edits made in order */
  markup = cmarkup_page_as(buf, size - at, 0, NULL, NULL, &state);
  cmarkup_free(markup);
  cmarkup_state_clear(&state);
  free(buf);

  return 0;
}
