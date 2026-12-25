#ifndef CMARKUP_DOM_H
#define CMARKUP_DOM_H

#include "json/buf.h"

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
 * the tests and the fuzzers take it as is.
 *
 * The tree can be changed (below: ts-engine.md's s0): nodes made, put in,
 * taken out, texts set. A node keeps its slot while it lives; a removed
 * one's slot is reused, its generation counted up, so a CMARKUP_DOM_REF
 * held from before says it's gone instead of naming the newcomer. Made
 * and taken-out nodes are detached (parent -1) until put in: what walks
 * the tree from node 0 never meets them, and slots aren't in document
 * order once it changed -- walk it (cmarkup_dom_next()) where order
 * matters. */

enum {
  CMARKUP_DOM_DOC = 0,
  CMARKUP_DOM_ELEM,
  CMARKUP_DOM_TEXT,
  CMARKUP_DOM_FREE, /* a removed node's slot, for the next one made */
};

typedef struct {
  uint8_t type; /* CMARKUP_DOM_* */
  uint8_t raw;  /* an element whose content is raw text (script, ...) */
  /* a text node whose text is its own (in the pool, as written: made or
   * set since the parse), not the source's */
  uint8_t own;
  uint32_t gen;   /* the slot's generation (CMARKUP_DOM_REF) */
  int32_t parent; /* -1 for the document, and a detached node */
  int32_t first, last, prev, next;
  /* an element: its name (lower case) in the pool, its attributes; the
   * nth element among its parent's (1-based) and how many there are */
  uint32_t name;
  uint32_t attr, nattr;
  int32_t nth, nelems;
  /* where it is in src: a text node's text (in the pool when own); an
   * element from its start tag to after its end tag (to its last child's
   * end if it has none) -- as parsed: 0, 0 for a made one */
  uint32_t off, len;
} CMARKUP_DOM_NODE;

typedef struct {
  uint32_t name;         /* in the pool, lower case */
  uint32_t value;        /* in the pool, entities decoded */
  uint32_t raw, raw_len; /* in src, as written */
} CMARKUP_DOM_ATTR;

typedef struct {
  char *src; /* the document's copy (NUL-terminated) */
  size_t len;
  CMARKUP_DOM_NODE *nodes;
  int nnodes, cap;
  CMARKUP_DOM_ATTR *attrs;
  int nattrs, acap;
  CTUI_BUF pool;  /* names and decoded values, NUL after each */
  int32_t target; /* the element the URL's fragment names (:target), 0
                   * none (markup.h's state sets it) */
  /* the element under the pointer (:hover: it and its ancestors) and the
   * one with the focus (:focus; :focus-within its ancestors too), 0 none
   * (markup.h's state sets them) */
  int32_t hover, focus;
  int32_t free; /* removed nodes' slots (linked by next), -1 none */
  /* changed since the parse (an attribute, a node): elements' source
   * ranges no longer show what they hold */
  int changed;
  uint32_t version; /* counted up by every change (an attribute, a node) */
  uint32_t seq;     /* the last of a state's edits made to it (markup.h) */
  struct CMARKUP_DOM_EARS *ears; /* its listeners (events.c), NULL none */
} CMARKUP_DOM;

/* text[0..len) parsed; NULL only without memory */
CMARKUP_DOM *cmarkup_dom_parse(const char *text, size_t len);
void cmarkup_dom_free(CMARKUP_DOM *dom);

/* an element's name ("" for a text node / the document) */
const char *cmarkup_dom_name(const CMARKUP_DOM *dom, int node);
/* an element's attribute (name in lower case), decoded; NULL if it has
 * none by that name */
const char *cmarkup_dom_attr(const CMARKUP_DOM *dom, int node,
                             const char *name);
/* element node's attribute name (lower case) set to value, or removed
 * (NULL): a page's controls as the user left them (markup.h's
 * CMARKUP_STATE). 0, or -1 (not an element, out of memory) */
int cmarkup_dom_set_attr(CMARKUP_DOM *dom, int node, const char *name,
                         const char *value);
/* 1 if the element's class list holds word */
int cmarkup_dom_has_class(const CMARKUP_DOM *dom, int node, const char *word);

/* the node after node in document order within root's subtree (root's
 * own children first), -1 at its end; skip = don't go into node's
 * children */
int cmarkup_dom_next(const CMARKUP_DOM *dom, int node, int root, int skip);
/* the node's element parent, previous / next element sibling, -1 = none */
int cmarkup_dom_parent_elem(const CMARKUP_DOM *dom, int node);
int cmarkup_dom_prev_elem(const CMARKUP_DOM *dom, int node);
int cmarkup_dom_next_elem(const CMARKUP_DOM *dom, int node);

/* node's text (a text node's, an element's descendants' -- not what's in a
 * script, style or template below it), entities decoded and white space
 * collapsed into single spaces, trimmed, appended to buf; at most max bytes
 * (0 = all) */
void cmarkup_dom_text(const CMARKUP_DOM *dom, int node, CTUI_BUF *buf,
                      size_t max);

/* a text node's text as written (entities not decoded), its length in
 * *len; "" for anything else */
const char *cmarkup_dom_chars(const CMARKUP_DOM *dom, int node, size_t *len);

/* an element's start tag, tidied (<div id="x" class="a b">: every
 * attribute, values decoded, quoted), appended to buf */
void cmarkup_dom_tag(const CMARKUP_DOM *dom, int node, CTUI_BUF *buf);

/* a selector that picks out node alone (css.h): its nearest ancestor (or
 * itself) with a unique id, then "tag:nth-child(n)" steps down --
 * "#main > div:nth-child(2) > p:nth-child(1)"; appended to buf (a detached
 * node's from its detached top, which nothing matches) */
void cmarkup_dom_path(const CMARKUP_DOM *dom, int node, CTUI_BUF *buf);

/* node's text as the DOM's textContent says it: every text node below it
 * (a script's and a style's too), entities decoded, white space as it
 * is; appended to buf */
void cmarkup_dom_text_content(const CMARKUP_DOM *dom, int node, CTUI_BUF *buf);

/* node's subtree as HTML (its start tag as dom_tag() writes it, its
 * children, its end tag; text as written), what the tree holds now --
 * changed or not -- appended to buf */
void cmarkup_dom_html(const CMARKUP_DOM *dom, int node, CTUI_BUF *buf);

/* --- changing it --- */

/* a node held across changes: its slot and the slot's generation */
typedef struct {
  int32_t node;
  uint32_t gen;
} CMARKUP_DOM_REF;

CMARKUP_DOM_REF cmarkup_dom_ref(const CMARKUP_DOM *dom, int node);
/* the node ref names, -1 if it was removed (or never was one of dom's) */
int cmarkup_dom_deref(const CMARKUP_DOM *dom, CMARKUP_DOM_REF ref);
/* 1 if node is a void element (br, img, input, ...: nothing goes in it) */
int cmarkup_dom_void(const CMARKUP_DOM *dom, int node);
/* 1 if node is in the document (node 0 up its parents) */
int cmarkup_dom_attached(const CMARKUP_DOM *dom, int node);

/* a new element named name (lower-cased; a raw-text one -- script,
 * style, ... -- as the parser makes them), a new text node of text (as
 * it reads: escaped where its parent takes markup), detached: the node,
 * -1 without memory or for a bad name */
int cmarkup_dom_create(CMARKUP_DOM *dom, const char *name);
int cmarkup_dom_create_text(CMARKUP_DOM *dom, const char *text);
/* node put into parent (an element or the document) before its child
 * before (-1: at its end), taken from where it was first: 0, or -1 --
 * not a node, parent no element (a void one, a text), before not
 * parent's child, node parent itself or above it, the tree too deep */
int cmarkup_dom_insert(CMARKUP_DOM *dom, int node, int parent, int before);
/* node taken out of its parent, kept (detached): 0, -1 for the document
 * or no node */
int cmarkup_dom_detach(CMARKUP_DOM *dom, int node);
/* node and all in it taken out and gone (their slots free, their
 * refs dead): 0, -1 for the document or no node */
int cmarkup_dom_remove(CMARKUP_DOM *dom, int node);
/* node of another tree (from's: a fragment parsed apart) copied into dom,
 * all below it too, detached: the copy, -1 without memory or past the
 * depth a parse goes */
int cmarkup_dom_import(CMARKUP_DOM *dom, const CMARKUP_DOM *from, int node);
/* a text node's text, or an element's children replaced by one text
 * node of text (none for ""; a void element refuses): as it reads --
 * escaped unless the element takes raw text. 0, or -1 */
int cmarkup_dom_set_text(CMARKUP_DOM *dom, int node, const char *text);

/* --- events (events.c) --- */

/* Something that happened to a node -- a click, a key, the focus coming
 * or going, a field's text, a form sent -- told to the listeners on it
 * and then on each element above it (bubbling; no capture phase), up to
 * the document; focus, blur, load, unload, scroll, mouseenter and
 * mouseleave only where they happened (focusin / focusout go up). A listener
 * can stop it going further up, and cancel what would follow by default (a link
 * followed, a box ticked, a form sent): the default action is the caller's to
 * do, once dispatch() says it may. Listeners may change the tree while it goes
 * up (the path is taken first: a node gone since is passed over). What listens
 * is C for now (the tests; a script host later: ts-engine.md's s1). */
typedef struct {
  char type[16];   /* "click", "keydown", "focus", "blur", "input",
                    * "change", "submit", ... */
  int target;      /* where it happened */
  int node;        /* whose listeners hear it now */
  const char *key; /* a keydown's: "Enter", "Escape", "a", ...; else NULL */
  unsigned mods;   /* the keys held: CMARKUP_DOM_SHIFT.. */
  int button;      /* a click's: 0 the main one, 1 middle, 2 the other */
  int x, y;        /* where a click was, in the page's cells; -1 not known */
  unsigned serial; /* dispatch()'s: one each time it's called */
  int stop;        /* a listener's: no further up */
  int cancel;      /* a listener's: no default action */
} CMARKUP_DOM_EVENT;

/* CMARKUP_DOM_EVENT.mods (ctui's CTUI_MOD_* values) */
enum {
  CMARKUP_DOM_SHIFT = 1 << 0,
  CMARKUP_DOM_ALT = 1 << 1,
  CMARKUP_DOM_CTRL = 1 << 2,
};

typedef void (*CMARKUP_DOM_LISTENER)(void *ctx, CMARKUP_DOM *d,
                                     CMARKUP_DOM_EVENT *ev);

/* fn(ctx) to hear type on node (the document: 0): 0, or -1 (no such
 * node, no memory). The same fn, ctx and type twice is one listener. */
int cmarkup_dom_listen(CMARKUP_DOM *dom, int node, const char *type,
                       CMARKUP_DOM_LISTENER fn, void *ctx);
/* that listener gone (none: nothing) */
void cmarkup_dom_unlisten(CMARKUP_DOM *dom, int node, const char *type,
                          CMARKUP_DOM_LISTENER fn, void *ctx);
/* 1 if something listens for type on node itself */
int cmarkup_dom_heard_at(const CMARKUP_DOM *dom, int node, const char *type);
/* 1 if anything listens for type anywhere in dom (a caller skips the work
 * of an event no one hears) */
int cmarkup_dom_heard(const CMARKUP_DOM *dom, const char *type);
/* event (its type and target set; key for a keydown) told to the listeners
 * from its target up: 1 if the default action may go ahead (no listener
 * cancelled it) */
int cmarkup_dom_dispatch(CMARKUP_DOM *dom, CMARKUP_DOM_EVENT *event);
/* every listener gone (dom_free()'s) */
void cmarkup_dom_ears_free(CMARKUP_DOM *dom);

#endif
