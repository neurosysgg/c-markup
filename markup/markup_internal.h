#ifndef CMARKUP_INTERNAL_H
#define CMARKUP_INTERNAL_H

/* The document model every front end builds (md.c, html.c) and layout.c
 * draws: a block tree whose leaves (paragraphs, headings) hold styled
 * spans (a table cell is a container: HTML puts blocks in cells), kept in one
 * array for the whole document. Shared pieces live in markup.c: nodes, spans,
 * links, entities, and the HTML tag reader both front ends use for inline tags.
 */

#include "markup/dom.h"
#include "markup/markup.h"

#include "json/buf.h"

enum {
  MU_DOC,
  MU_DIV, /* a container that draws nothing of its own (HTML's div) */
  MU_QUOTE,
  MU_LIST,
  MU_ITEM,
  MU_PARA,
  MU_HEADING,
  MU_CODE, /* text: its lines as they are */
  MU_HR,
  MU_TABLE,
  MU_ROW,
  MU_CELL,
  MU_RAW, /* md, while parsing: a table's rows or an HTML block, as text */
};

enum { MU_ALIGN_NONE, MU_ALIGN_LEFT, MU_ALIGN_CENTER, MU_ALIGN_RIGHT };

#define MU_MAX_COLS 64

/* deeper than this, a front end adds no more containers: fuzzed input
 * can't nest without bound (the layout recurses) */
#define MU_MAX_DEPTH 32

/* a source's link: [from, to) of its code node's text */
typedef struct {
  uint32_t from, to;
  int32_t link;
} MU_LINKED;

typedef struct MU_NODE MU_NODE;
struct MU_NODE {
  int type;
  MU_NODE *parent;
  MU_NODE **kids;
  int nkids, cap;
  int open;
  CTUI_BUF text; /* code: its lines; md, while parsing: a leaf's */
  /* HTML code: a CMARKUP_CSS_HUE_* per byte of text, once one isn't 0
   * (those before it 0) */
  CTUI_BUF hues;
  CTUI_BUF linked; /* code: MU_LINKED, by from (a source's links) */
  int sp, nsp;     /* a leaf's spans in the document's */
  int level;       /* heading: 1-6; quote (text.c): its depth, coloured */
  int ordered;     /* list */
  long start;      /* ordered list: the first number */
  char marker;     /* md list: '-', '+', '*', or '.' / ')' after a number */
  int loose;       /* list: blank lines between its items */
  int indent;      /* md item: its content's column */
  int task;        /* item: -1 none, 0 [ ], 1 [x] */
  int alert;       /* quote: 0, or a CMARKUP_NOTE.. role */
  int titled;      /* alert: its title is in its content (GitHub's HTML) */
  char fence;      /* md code: '`' / '~', 0 = indented */
  int fence_len, fence_indent;
  char info[32]; /* code: its language */
  int bare;      /* code: drawn as text, no field round it (a source) */
  int marquee;   /* leaf: a <marquee>'s, CMARKUP_MARQUEE_* (0 none) */
  int ncols;     /* table */
  unsigned char align[MU_MAX_COLS]; /* table: MU_ALIGN_* per column */
  int header;                       /* row: a header row; cell: a <th> */
  int valign; /* HTML cell: CMARKUP_CSS_VALIGN_* (its content in the row) */
  int colspan, rowspan; /* HTML cell: the columns, rows it takes (0: 1) */
  int html;             /* raw: an HTML block, else a table */
  /* list item: its marker by CSS (list-style-type + 1: 1 none, ...; 0 =
   * the list's own: bullet by depth, or its number) */
  int mark;
  /* list item: its ::marker's content in place of mark's (NULL none),
   * its colour's hue (CMARKUP_CSS_HUE_*, 0 the marks' own) */
  char *mtext;
  int mhue;
  int talign; /* paragraph, heading: MU_ALIGN_* (text-align) */
  int floats; /* paragraph: holds a floated picture */
  /* HTML: the element's box by CSS (css.h) when it shows something of
   * its own -- padding, borders, a width, a flex row -- or is a flex
   * row's item; laid out around the node's own drawing (a div, a list,
   * a quote) */
  int boxed; /* 2: only where frames are drawn (CMARKUP_LAYOUT_
              * FRAMES: a background, a shadow, a fieldset), else as a div
              * without a box */
  CMARKUP_CSS_BOX box;
  /* HTML, where frames are drawn: the lines its margins (and, unframed,
   * its padding) leave above and below it (-1: not said; the blank
   * line between blocks), its own background (CMARKUP_CSS_PANEL_*: a
   * box's, a table cell's), and whether it's its fieldset's legend
   * (put in the frame's top edge) */
  int8_t space[2];
  uint8_t panel;
  uint8_t legend;
  uint8_t clear;    /* HTML: the floats it goes below (CSS's clear:
                     * CMARKUP_CSS_FLOAT_* bits) */
  uint8_t fieldset; /* a box for a <fieldset>: 95's group box (a 2 px
                     * groove where frames are drawn, unless it has a
                     * border) */
  /* list: its left padding + margin by CSS + 1 (the markers stand in it),
   * 0 unset */
  int css_indent;
};

typedef struct {
  uint32_t off, len; /* in the document's text */
  uint8_t role;
  uint16_t attr;       /* CTUI_ATTR_*, blink, the underline's (css.h's UL_*) */
  int16_t link;        /* -1 none */
  uint8_t brk;         /* a hard line break (no text) */
  uint8_t hue;         /* CMARKUP_CSS_HUE_* (html.c's) */
  uint8_t ctl, ctl_id; /* a form control's (CMARKUP_RUN's) */
  uint8_t bg;          /* CMARKUP_RUN's */
  int16_t img;         /* the picture it stands for (its alt text: the markup's
                        * images), -1 none */
} MU_SPAN;

typedef struct {
  char *label; /* normalized: lower case, blanks collapsed */
  char *url;
} MU_REF;

struct CMARKUP_MARKUP {
  MU_NODE *root;
  CTUI_BUF text;
  MU_SPAN *spans;
  int nspans, spans_cap;
  int leaf; /* where the leaf taking spans now began: spans join only
             * within one */
  char **links;
  char **link_titles;  /* each link's title= (entities decoded), NULL none */
  char **link_targets; /* each link's target= (a frame's name), NULL none */
  int nlinks, links_cap;
  MU_REF *refs; /* md's link reference definitions */
  int nrefs, refs_cap;
  char **anchors;   /* ids, decoded */
  int *anchor_span; /* the span each is before */
  int nanchors, anchors_cap;
  /* the anchors by their ids' hash (index + 1, 0 = free; a power of two
   * big, at most half full): a page has thousands */
  int *anchor_set;
  int anchor_set_cap;
  int nojoin; /* the next span starts anew (an anchor is before it) */
  /* the form control the spans added now are part of (html.c's):
   * CMARKUP_CTL_* bits, 0 none, and its number */
  int ctl, ctl_id;
  /* the background the spans added now have (CMARKUP_CSS_PANEL_*) */
  int bg;
  /* the pictures (<img>), and the one the spans added now stand for
   * (-1 none) */
  CMARKUP_IMAGE *images;
  int nimages, images_cap, img;
  CMARKUP_MENU *menus;
  int nmenus;
  /* the links that are form controls, <summary>s and labels (form.c):
   * each one's element */
  struct {
    int link, node;
  } *ctls;
  int nctls, ctls_cap;
  int forms; /* parsed with a state: controls are links (else not) */
  /* its scripts run (the state's scripted): a button that only a script
   * makes do something (type=button) is a control too */
  int scripted;
  int targets; /* its CSS has :target rules */
  /* its tree's elements whose hover / focus can change what its CSS
   * matches (css.h's CMARKUP_CSS_STYLES.live, live_all) */
  uint8_t *live; /* nlive of them: nodes made since can't be told */
  int nlive, live_all;
  /* HTML: the element tree it was made from, and each node's first span
   * and the one after its last (dom_span[node * 2], [node * 2 + 1]; -1
   * for nodes not shown) */
  CMARKUP_DOM *dom;
  int32_t *dom_span;
  /* each span's innermost element (hit.c), -1 none; NULL not made */
  int32_t *span_el;
  /* HTML: the grids' columns (a box's grid - 1) */
  CMARKUP_CSS_GRID *grids;
  int ngrids;
};

/* --- markup.c --- */

/* a picture (<img>) with src (len bytes, as written): its index, -1
 * without memory */
int cmarkup_image(CMARKUP_MARKUP *markup, const char *src, size_t len);

CMARKUP_MARKUP *cmarkup_new(void);
/* a new last child of parent (NULL: a root); NULL without memory */
MU_NODE *cmarkup_node(MU_NODE *parent, int type);
void cmarkup_node_free(MU_NODE *node);
int cmarkup_depth(const MU_NODE *node);

/* a leaf starts taking spans: their first index */
int cmarkup_leaf(CMARKUP_MARKUP *markup);
/* text[0..len) as a span (joined to the leaf's last one when its style
 * matches) */
void cmarkup_span(CMARKUP_MARKUP *markup, const char *text, size_t len,
                  int role, int attr, int link);
/* the same in a CSS colour's hue (CMARKUP_CSS_HUE_*) */
void cmarkup_span_hue(CMARKUP_MARKUP *markup, const char *text, size_t len,
                      int role, int attr, int link, int hue);
void cmarkup_break(CMARKUP_MARKUP *markup);
/* a link's index (URL text[0..len)), -1 without memory or past INT16_MAX */
int cmarkup_link(CMARKUP_MARKUP *markup, const char *text, size_t len);
/* an <img>'s width= / height= (text[0..len), quotes allowed): its pixels, or
 * a percentage (*pct set, at most 100); 0 when it isn't a number */
int cmarkup_px_attr(const char *text, size_t len, int *pct);
/* link's title (title= text[0..len), entities decoded, blanks folded; the first
 * said stays, an empty one is none) */
void cmarkup_link_title(CMARKUP_MARKUP *markup, int link, const char *text,
                        size_t len);
/* link's target= (text[0..len), entities decoded; empty: none) */
void cmarkup_link_target(CMARKUP_MARKUP *markup, int link, const char *text,
                         size_t len);

/* an anchor (id text[0..len), entities decoded) before the next span; a
 * repeated id keeps its first place */
void cmarkup_anchor(CMARKUP_MARKUP *markup, const char *text, size_t len);
/* a heading's GitHub slug (spans first_span.. to the last) as an anchor: lower
 * case, spaces to '-', punctuation dropped, "-1", "-2" after repeats */
void cmarkup_slug(CMARKUP_MARKUP *markup, int first_span);

/* an HTML tag (or comment, doctype, ...) at the start of a text */
typedef struct {
  char name[12]; /* lower case; "" for a comment/doctype/unknown */
  int close;     /* </x> */
  int self;      /* <x/> */
  /* attribute values, in the text (still with their entities) */
  const char *href, *src, *alt, *align, *id, *nm, *role, *cls, *equiv, *content,
      *width, *height, *title, *direction, *behavior, *target;
  size_t href_len, src_len, alt_len, align_len, id_len, nm_len, role_len,
      cls_len, equiv_len, content_len, width_len, height_len, title_len,
      direction_len, behavior_len, target_len;
} MU_TAG;
/* its length, 0 if text doesn't start one */
size_t cmarkup_tag(const char *text, size_t len, MU_TAG *tag);

/* what an inline tag does to text: CTUI_ATTR_* bits, *role set to CODE
 * for code/kbd/tt/samp; 0 and role untouched for anything else */
int cmarkup_tag_style(const char *name, int *role);

/* --- form.c --- */

/* a link (URL "") standing for element node, a control (form.c's
 * cmarkup_control()): its index, -1 without memory */
int cmarkup_control_link(CMARKUP_MARKUP *markup, int node);
/* select sel's options that can be chosen (not disabled), in order, into
 * options: how many (at most cap) */
int cmarkup_select_options(const CMARKUP_DOM *dom, int sel, int *options,
                           int cap);
/* state's edits made to dom (those out of its range left out) */
void cmarkup_state_apply(CMARKUP_DOM *dom, const CMARKUP_STATE *state);
/* node's attribute name as state has it now: its latest edit, else dom's */
const char *cmarkup_state_attr(const CMARKUP_DOM *dom,
                               const CMARKUP_STATE *state, int node,
                               const char *name);

/* --- hit.c --- */

/* markup's span_el made from its dom_span (after the walk) */
void cmarkup_hit_index(CMARKUP_MARKUP *markup);

/* --- widgets.c: sites' collapsibles and tab views (web v2's k1, k2) --- */
/* elem is a site widget's activator (a link its script takes): its row + 1,
 * 0 not one */
int cmarkup_widget(const CMARKUP_DOM *dom, int elem);
/* elem a part of a widget (a collapsible's halves, a tab bar, a tab's panel:
 * hidden or shown by the widget, not chrome): the widget's element, -1
 * not one */
int cmarkup_widget_part(const CMARKUP_DOM *dom, int elem);
/* the outermost widget elem is (in), -1 none */
int cmarkup_widget_around(const CMARKUP_DOM *dom, int elem);
/* activator elem followed: the widget's change made in state (CHANGED), or
 * NONE */
int cmarkup_widget_do(const CMARKUP_DOM *dom, CMARKUP_STATE *state, int elem);

/* --- md_inline.c: src[0..src_len) (a paragraph's, a cell's) as spans --- */
void cmarkup_md_inline(CMARKUP_MARKUP *markup, const char *src, size_t src_len,
                       int role, int attr);

/* --- html.c: text[0..len) as blocks under parent --- */
/* markup_html() with the sheets the page links to (NULL: none) */
CMARKUP_MARKUP *cmarkup_html_linked(const char *text, size_t len,
                                    const CMARKUP_CSS_LINKED *linked);
/* ... with state's edits made to its tree first (NULL: none) */
CMARKUP_MARKUP *cmarkup_html_state(const char *text, size_t len,
                                   const CMARKUP_CSS_LINKED *linked,
                                   const CMARKUP_STATE *state);
void cmarkup_html_into(CMARKUP_MARKUP *markup, MU_NODE *parent,
                       const char *text, size_t len);

/* --- md.c: link reference definitions --- */
const char *cmarkup_ref(const CMARKUP_MARKUP *markup, const char *text,
                        size_t len);

#endif
