#ifndef CTUI_WM_MARKUP_DOM_H
#define CTUI_WM_MARKUP_DOM_H

#include "base/buf.h"

#include <stddef.h>
#include <stdint.h>

/* An HTML document as its element tree (the web's common subset,
 * notes/web-subset.md): what CSS selectors match against (css.h) and what
 * html.c walks to make a markup document. Built leniently the way
 * browsers do it for the documents we meet: void elements, raw text
 * (script, style, textarea, title, template, ...), the end tags people
 * leave out (p before a block, li, dt/dd, tr/td/th, option, table
 * sections), a stray end tag ignored, one that closes several open
 * elements popping them all; svg/math's own self-closing tags honoured.
 * No html/head/body are made up: a fragment (a mail's, a feed item's)
 * stays one. Comments and doctypes are dropped.
 *
 * Nodes live in one array, node 0 the document; links are indexes (-1 =
 * none). Text is kept as written (entities not decoded: the source's
 * copy, dom->src), attribute values both as written and decoded. Pure:
 * the tests and the fuzzers take it as is. */

enum {
  CTUI_WM_DOM_DOC = 0,
  CTUI_WM_DOM_ELEM,
  CTUI_WM_DOM_TEXT,
};

typedef struct {
  uint8_t type;   /* CTUI_WM_DOM_* */
  uint8_t raw;    /* an element whose content is raw text (script, ...) */
  int32_t parent; /* -1 for the document */
  int32_t first, last, prev, next;
  /* an element: its name (lower case) in the pool, its attributes; the
   * nth element among its parent's (1-based) and how many there are */
  uint32_t name;
  uint32_t attr, nattr;
  int32_t nth, nelems;
  /* where it is in src: a text node's text; an element from its start
   * tag to after its end tag (to its last child's end if it has none) */
  uint32_t off, len;
} CTUI_WM_DOM_NODE;

typedef struct {
  uint32_t name;         /* in the pool, lower case */
  uint32_t value;        /* in the pool, entities decoded */
  uint32_t raw, raw_len; /* in src, as written */
} CTUI_WM_DOM_ATTR;

typedef struct {
  char *src; /* the document's copy (NUL-terminated) */
  size_t len;
  CTUI_WM_DOM_NODE *nodes;
  int nnodes, cap;
  CTUI_WM_DOM_ATTR *attrs;
  int nattrs, acap;
  CTUI_WM_BUF pool; /* names and decoded values, NUL after each */
  int32_t target;   /* the element the URL's fragment names (:target), 0
                     * none (markup.h's state sets it) */
} CTUI_WM_DOM;

/* s[0..n) parsed; NULL only without memory */
CTUI_WM_DOM *ctui_wm_dom_parse(const char *s, size_t n);
void ctui_wm_dom_free(CTUI_WM_DOM *d);

/* an element's name ("" for a text node / the document) */
const char *ctui_wm_dom_name(const CTUI_WM_DOM *d, int node);
/* an element's attribute (name in lower case), decoded; NULL if it has
 * none by that name */
const char *ctui_wm_dom_attr(const CTUI_WM_DOM *d, int node, const char *name);
/* element node's attribute name (lower case) set to value, or removed
 * (NULL): a page's controls as the user left them (markup.h's
 * CTUI_WM_MARKUP_STATE). 0, or -1 (not an element, out of memory) */
int ctui_wm_dom_set_attr(CTUI_WM_DOM *d, int node, const char *name,
                         const char *value);
/* 1 if the element's class list holds word */
int ctui_wm_dom_has_class(const CTUI_WM_DOM *d, int node, const char *word);

/* the node after node in document order within root's subtree (root's
 * own children first), -1 at its end; skip = don't go into node's
 * children */
int ctui_wm_dom_next(const CTUI_WM_DOM *d, int node, int root, int skip);
/* the node's element parent, previous / next element sibling, -1 = none */
int ctui_wm_dom_parent_elem(const CTUI_WM_DOM *d, int node);
int ctui_wm_dom_prev_elem(const CTUI_WM_DOM *d, int node);
int ctui_wm_dom_next_elem(const CTUI_WM_DOM *d, int node);

/* node's text (a text node's, an element's descendants' -- not what's in
 * a script, style or template below it), entities decoded and white space
 * collapsed into single spaces, trimmed, appended to b; at most max bytes (0 =
 * all) */
void ctui_wm_dom_text(const CTUI_WM_DOM *d, int node, CTUI_WM_BUF *b,
                      size_t max);

/* an element's start tag, tidied (<div id="x" class="a b">: every
 * attribute, values decoded, quoted), appended to b */
void ctui_wm_dom_tag(const CTUI_WM_DOM *d, int node, CTUI_WM_BUF *b);

/* a selector that picks out node alone (css.h): its nearest ancestor (or
 * itself) with a unique id, then "tag:nth-child(n)" steps down --
 * "#main > div:nth-child(2) > p:nth-child(1)"; appended to b */
void ctui_wm_dom_path(const CTUI_WM_DOM *d, int node, CTUI_WM_BUF *b);

#endif
