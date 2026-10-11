#ifndef CTUI_WM_MARKUP_INTERNAL_H
#define CTUI_WM_MARKUP_INTERNAL_H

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
  /* HTML code: a CTUI_WM_CSS_HUE_* per byte of text, once one isn't 0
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
  int alert;       /* quote: 0, or a CTUI_WM_MARKUP_NOTE.. role */
  int titled;      /* alert: its title is in its content (GitHub's HTML) */
  char fence;      /* md code: '`' / '~', 0 = indented */
  int fence_len, fence_indent;
  char info[32]; /* code: its language */
  int bare;      /* code: drawn as text, no field round it (a source) */
  int marquee;   /* leaf: a <marquee>'s, CTUI_WM_MARKUP_MARQUEE_* (0 none) */
  int ncols;     /* table */
  unsigned char align[MU_MAX_COLS]; /* table: MU_ALIGN_* per column */
  int header;                       /* row: a header row; cell: a <th> */
  int valign; /* HTML cell: CTUI_WM_CSS_VALIGN_* (its content in the row) */
  int colspan, rowspan; /* HTML cell: the columns, rows it takes (0: 1) */
  int html;             /* raw: an HTML block, else a table */
  /* list item: its marker by CSS (list-style-type + 1: 1 none, ...; 0 =
   * the list's own: bullet by depth, or its number) */
  int mark;
  /* list item: its ::marker's content in place of mark's (NULL none),
   * its colour's hue (CTUI_WM_CSS_HUE_*, 0 the marks' own) */
  char *mtext;
  int mhue;
  int talign; /* paragraph, heading: MU_ALIGN_* (text-align) */
  int floats; /* paragraph: holds a floated picture */
  /* HTML: the element's box by CSS (css.h) when it shows something of
   * its own -- padding, borders, a width, a flex row -- or is a flex
   * row's item; laid out around the node's own drawing (a div, a list,
   * a quote) */
  int boxed; /* 2: only where frames are drawn (CTUI_WM_MARKUP_LAYOUT_
              * FRAMES: a background, a shadow, a fieldset), else as a div
              * without a box */
  CTUI_WM_CSS_BOX box;
  /* HTML, where frames are drawn: the lines its margins (and, unframed,
   * its padding) leave above and below it (-1: not said; the blank
   * line between blocks), its own background (CTUI_WM_CSS_PANEL_*: a
   * box's, a table cell's), and whether it's its fieldset's legend
   * (put in the frame's top edge) */
  int8_t space[2];
  uint8_t panel;
  uint8_t legend;
  uint8_t clear;    /* HTML: the floats it goes below (CSS's clear:
                     * CTUI_WM_CSS_FLOAT_* bits) */
  uint8_t fieldset; /* a box for a <fieldset>: 95's group box (a 2 px
                     * groove where frames are drawn, unless it has a
                     * border) */
  /* list: its left padding + margin by CSS + 1 (the markers stand in it),
   * 0 unset */
  int css_indent;
};

typedef struct {
  uint32_t off, len; /* in the document's text */
  uint8_t role, attr;
  int16_t link;        /* -1 none */
  uint8_t brk;         /* a hard line break (no text) */
  uint8_t hue;         /* CTUI_WM_CSS_HUE_* (html.c's) */
  uint8_t ctl, ctl_id; /* a form control's (CTUI_WM_MARKUP_RUN's) */
  uint8_t bg;          /* CTUI_WM_MARKUP_RUN's */
  int16_t img;         /* the picture it stands for (its alt text: m's
                        * images), -1 none */
} MU_SPAN;

typedef struct {
  char *label; /* normalized: lower case, blanks collapsed */
  char *url;
} MU_REF;

struct CTUI_WM_MARKUP {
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
   * CTUI_WM_MARKUP_CTL_* bits, 0 none, and its number */
  int ctl, ctl_id;
  /* the background the spans added now have (CTUI_WM_CSS_PANEL_*) */
  int bg;
  /* the pictures (<img>), and the one the spans added now stand for
   * (-1 none) */
  CTUI_WM_MARKUP_IMAGE *images;
  int nimages, images_cap, img;
  CTUI_WM_MARKUP_MENU *menus;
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
   * matches (css.h's CTUI_WM_CSS_STYLES.live, live_all) */
  uint8_t *live; /* nlive of them: nodes made since can't be told */
  int nlive, live_all;
  /* HTML: the element tree it was made from, and each node's first span
   * and the one after its last (dom_span[node * 2], [node * 2 + 1]; -1
   * for nodes not shown) */
  CTUI_WM_DOM *dom;
  int32_t *dom_span;
  /* each span's innermost element (hit.c), -1 none; NULL not made */
  int32_t *span_el;
  /* HTML: the grids' columns (a box's grid - 1) */
  CTUI_WM_CSS_GRID *grids;
  int ngrids;
};

/* --- markup.c --- */

/* a picture (<img>) with src (n bytes, as written): its index, -1
 * without memory */
int ctui_wm_markup_image(CTUI_WM_MARKUP *m, const char *src, size_t n);

CTUI_WM_MARKUP *ctui_wm_markup_new(void);
/* a new last child of parent (NULL: a root); NULL without memory */
MU_NODE *ctui_wm_markup_node(MU_NODE *parent, int type);
void ctui_wm_markup_node_free(MU_NODE *n);
int ctui_wm_markup_depth(const MU_NODE *n);

/* a leaf starts taking spans: their first index */
int ctui_wm_markup_leaf(CTUI_WM_MARKUP *m);
/* s[0..n) as a span (joined to the leaf's last one when its style
 * matches) */
void ctui_wm_markup_span(CTUI_WM_MARKUP *m, const char *s, size_t n, int role,
                         int attr, int link);
/* the same in a CSS colour's hue (CTUI_WM_CSS_HUE_*) */
void ctui_wm_markup_span_hue(CTUI_WM_MARKUP *m, const char *s, size_t n,
                             int role, int attr, int link, int hue);
void ctui_wm_markup_break(CTUI_WM_MARKUP *m);
/* a link's index (URL s[0..n)), -1 without memory or past INT16_MAX */
int ctui_wm_markup_link(CTUI_WM_MARKUP *m, const char *s, size_t n);
/* an <img>'s width= / height= (s[0..n), quotes allowed): its pixels, or
 * a percentage (*pct set, at most 100); 0 when it isn't a number */
int ctui_wm_markup_px_attr(const char *s, size_t n, int *pct);
/* link's title (title= s[0..n), entities decoded, blanks folded; the first
 * said stays, an empty one is none) */
void ctui_wm_markup_link_title(CTUI_WM_MARKUP *m, int link, const char *s,
                               size_t n);
/* link's target= (s[0..n), entities decoded; empty: none) */
void ctui_wm_markup_link_target(CTUI_WM_MARKUP *m, int link, const char *s,
                                size_t n);

/* an anchor (id s[0..n), entities decoded) before the next span; a
 * repeated id keeps its first place */
void ctui_wm_markup_anchor(CTUI_WM_MARKUP *m, const char *s, size_t n);
/* a heading's GitHub slug (spans sp.. to the last) as an anchor: lower
 * case, spaces to '-', punctuation dropped, "-1", "-2" after repeats */
void ctui_wm_markup_slug(CTUI_WM_MARKUP *m, int sp);

/* an entity at s ("&amp;", "&#233;", "&#x1F600;"): the bytes it takes,
 * its UTF-8 in out (NUL-terminated); 0 if s isn't one */
size_t ctui_wm_markup_entity(const char *s, size_t n, char out[8]);

/* an HTML tag (or comment, doctype, ...) at s */
typedef struct {
  char name[12]; /* lower case; "" for a comment/doctype/unknown */
  int close;     /* </x> */
  int self;      /* <x/> */
  /* attribute values, in s (still with their entities) */
  const char *href, *src, *alt, *align, *id, *nm, *role, *cls, *equiv, *content,
      *width, *height, *title, *direction, *behavior, *target;
  size_t href_len, src_len, alt_len, align_len, id_len, nm_len, role_len,
      cls_len, equiv_len, content_len, width_len, height_len, title_len,
      direction_len, behavior_len, target_len;
} MU_TAG;
/* its length, 0 if s doesn't start one */
size_t ctui_wm_markup_tag(const char *s, size_t n, MU_TAG *t);

/* what an inline tag does to text: CTUI_ATTR_* bits, *role set to CODE
 * for code/kbd/tt/samp; 0 and role untouched for anything else */
int ctui_wm_markup_tag_style(const char *name, int *role);

/* --- form.c --- */

/* a link (URL "") standing for element node, a control (form.c's
 * ctui_wm_markup_control()): its index, -1 without memory */
int ctui_wm_markup_control_link(CTUI_WM_MARKUP *m, int node);
/* select sel's options that can be chosen (not disabled), in order, into
 * opts: how many (at most cap) */
int ctui_wm_markup_select_options(const CTUI_WM_DOM *d, int sel, int *opts,
                                  int cap);
/* state's edits made to d (those out of its range left out) */
void ctui_wm_markup_state_apply(CTUI_WM_DOM *d,
                                const CTUI_WM_MARKUP_STATE *state);
/* node's attribute name as state has it now: its latest edit, else d's */
const char *ctui_wm_markup_state_attr(const CTUI_WM_DOM *d,
                                      const CTUI_WM_MARKUP_STATE *st, int node,
                                      const char *name);

/* --- hit.c --- */

/* m's span_el made from its dom_span (after the walk) */
void ctui_wm_markup_hit_index(CTUI_WM_MARKUP *m);

/* --- widgets.c: sites' collapsibles and tab views (web v2's k1, k2) --- */
/* e is a site widget's activator (a link its script takes): its row + 1,
 * 0 not one */
int ctui_wm_markup_widget(const CTUI_WM_DOM *d, int e);
/* e a part of a widget (a collapsible's halves, a tab bar, a tab's panel:
 * hidden or shown by the widget, not chrome): the widget's element, -1
 * not one */
int ctui_wm_markup_widget_part(const CTUI_WM_DOM *d, int e);
/* the outermost widget e is (in), -1 none */
int ctui_wm_markup_widget_around(const CTUI_WM_DOM *d, int e);
/* activator e followed: the widget's change made in st (CHANGED), or
 * NONE */
int ctui_wm_markup_widget_do(const CTUI_WM_DOM *d, CTUI_WM_MARKUP_STATE *st,
                             int e);

/* --- md_inline.c: s[0..n) (a paragraph, heading or cell) as spans --- */
void ctui_wm_markup_md_inline(CTUI_WM_MARKUP *m, const char *s, size_t n,
                              int role, int attr);

/* --- html.c: s[0..n) as blocks under parent --- */
/* markup_html() with the sheets the page links to (NULL: none) */
CTUI_WM_MARKUP *ctui_wm_markup_html_linked(const char *text, size_t len,
                                           const CTUI_WM_CSS_LINKED *linked);
/* ... with state's edits made to its tree first (NULL: none) */
CTUI_WM_MARKUP *ctui_wm_markup_html_state(const char *text, size_t len,
                                          const CTUI_WM_CSS_LINKED *linked,
                                          const CTUI_WM_MARKUP_STATE *state);
void ctui_wm_markup_html_into(CTUI_WM_MARKUP *m, MU_NODE *parent, const char *s,
                              size_t n);

/* --- md.c: link reference definitions --- */
const char *ctui_wm_markup_ref(const CTUI_WM_MARKUP *m, const char *s,
                               size_t n);

#endif
