#ifndef CMARKUP_H
#define CMARKUP_H

#include "markup/css.h"
#include "markup/dom.h"

#include <stddef.h>
#include <stdint.h>

/* Markup for the terminal: a document parsed from markdown or HTML into
 * one model (blocks -- paragraphs, headings, lists, quotes, code, tables
 * -- holding styled text), then laid out at a width into lines of styled
 * runs, which view.h draws (laid out again when the width changes).
 *
 * Markdown: CommonMark's blocks and inlines plus GitHub's tables, task
 * lists, strikethrough, autolinks and alerts; its HTML goes through the
 * HTML side. HTML: lenient, the tags that shape text (p, div, h1-h6,
 * lists, blockquote, pre, table, br, img, a, b/i/u/s/code); script,
 * style and head dropped. Images show as their alt text. Pure (no
 * drawing, no terminal): the tests and the fuzzers take it as is. */

typedef struct CMARKUP_MARKUP CMARKUP_MARKUP;

/* text (len bytes, need not be NUL-terminated) parsed; NULL only without
 * memory */
CMARKUP_MARKUP *cmarkup_md(const char *text, size_t len);
CMARKUP_MARKUP *cmarkup_html(const char *text, size_t len);
/* plain text (a mail's): its lines kept, "> " quotes nested and coloured
 * by level, bare URLs linked, a signature (after "-- ") dimmed */
CMARKUP_MARKUP *cmarkup_text(const char *text, size_t len);
/* a document's source (ctui-web's View > Document Source): its lines as
 * they are, as text, coloured as lang (CMARKUP_SOURCE_*) by what
 * the HTML / CSS parsers make of it -- tags, attributes, comments,
 * entities; selectors, properties, values -- or not at all (PLAIN) */
enum {
  CMARKUP_SOURCE_PLAIN = 0,
  CMARKUP_SOURCE_HTML,
  CMARKUP_SOURCE_CSS,
};
CMARKUP_MARKUP *cmarkup_source(const char *text, size_t len, int lang);
void cmarkup_free(CMARKUP_MARKUP *markup);

/* the viewport HTML's CSS is told about (@media): a terminal cols x rows
 * big (8 x 16 px a cell; 0 = 80 x 25), its paper dark or not. For the
 * documents parsed from then on (the whole program's: one terminal). */
void cmarkup_set_viewport(int cols, int rows, int dark);
/* a cell's size in px on screen (0: 8 x 16): pictures are laid out at
 * their own size in it -- 320 px wide, 32 columns of 10 px -- while the
 * page's CSS keeps its 8 x 16 px a cell. For the layouts from then on
 * (the whole program's: one terminal) */
void cmarkup_set_cell(int cell_w, int cell_h);
/* the media pages are styled for (what set_viewport() made of it) */
CMARKUP_CSS_MEDIA cmarkup_media(void);

/* what a web page says about itself */
typedef struct {
  char title[256]; /* <title>, entities decoded, blanks collapsed */
  char base[2048]; /* <base href>, as written; "" = none */
  char target[64]; /* <base target> (links' default frame); "" = none */
  /* <meta http-equiv=refresh> within 10 s: where to, as written ("" =
   * none; "" too for a reload of itself) */
  char refresh[2048];
  /* an app (js-subset.md j0): no text of its own outside <noscript>, and
   * scripts to build it -- shown with a header of what its metadata says
   * (application/ld+json, og: and author metas): its name, by whom, a
   * line about it ("" none) */
  int app;
  char about[256], by[128], blurb[512];
} CMARKUP_PAGE;

/* a web page's HTML parsed, info (NULL: not wanted) filled -- before
 * linked (NULL: none) is asked for the sheets the page links to, so its
 * <base> is known by then. reader: only
 * its content (reader mode, reader.c) -- an <article> if it has one,
 * <main> / role=main, else the block with the most paragraph text --
 * without nav, aside, footer, forms, buttons, hidden things (what the
 * page's sheets hide too) and comment sections, the title as a first heading
 * when the content has no h1; reader 0 or a page nothing is found in: all of
 * it, as cmarkup_html() */
CMARKUP_MARKUP *cmarkup_page(const char *text, size_t len, int reader,
                             CMARKUP_PAGE *info,
                             const CMARKUP_CSS_LINKED *linked);

/* a picture in a page (an <img>): where frames are drawn
 * (CMARKUP_LAYOUT_FRAMES) laid out as a box of cells its size
 * (CMARKUP_FRAME_IMAGE), a cell set_cell()'s px, no wider than its
 * column; elsewhere its alt text, "[a cat]" */
typedef struct {
  char *src; /* as written */
  /* the size the page says, in px (width= / height=, CSS's width and
   * height): 0 unsaid; pct: w is a percentage of its column instead */
  int w, h, pct;
  /* its own size once the app knows it (cmarkup_image_size()),
   * 0 unknown; failed: it won't come (its alt text stays) */
  int nw, nh, failed;
  /* nothing to say for it (an inline <svg> without a <title>, an
   * icon's): only where frames are drawn, the text tier leaves it out */
  int quiet;
  int fit; /* CSS's object-fit: CMARKUP_CSS_FIT_* */
  /* CSS's float (CMARKUP_CSS_FLOAT_*, 0 none): where frames are drawn,
   * beside the text after it */
  int floated;
  /* CSS's vertical-align (CMARKUP_CSS_VALIGN_*, 0 unset): where a picture
   * 2-3 lines high sits by its line -- its bottom row on it (baseline,
   * bottom), the middle one, the top one */
  int valign;
  /* an <iframe>'s box (CMARKUP_IFRAME_*), 0 a picture: its src
   * the framed page's, its size the page's (300 x 150 px unsaid) */
  int iframe;
  /* an iframe fitted to its page (cmarkup_iframe_rows()): that
   * many rows high, whatever the page says; 0 as it says */
  int rows;
} CMARKUP_IMAGE;

enum {
  /* its box laid out where frames are drawn: the app draws the page
   * in it (its link line under it) */
  CMARKUP_IFRAME_BOX = 1,
  /* its link line alone ("[embedded: ...]"), as in the text tier: an
   * app that doesn't draw it, a page that came back empty */
  CMARKUP_IFRAME_TEXT,
};

/* markup's pictures in document order (*out the model's): how many */
int cmarkup_images(const CMARKUP_MARKUP *markup, const CMARKUP_IMAGE **out);
/* iframe i (a picture of markup's that is one) shown as its link line from
 * the next layout on (CMARKUP_IFRAME_TEXT) */
void cmarkup_iframe_text(CMARKUP_MARKUP *markup, int i);
/* iframe i as high as its page is long, rows (0: as the page says) --
 * what Wikidot's own script does for an [[html]] block (we lay it out
 * ourselves): for the layouts from now on */
void cmarkup_iframe_rows(CMARKUP_MARKUP *markup, int i, int rows);
/* picture i's own size, w x h px (0 / negative: it failed), for the
 * layouts from now on */
void cmarkup_image_size(CMARKUP_MARKUP *markup, int i, int w, int h);

/* a page's CSS-only menu: a list its CSS hides until the pointer is over
 * (or the focus in) what it's in -- ".nav li:hover > ul" -- dropped down
 * from the link before it there (a 90s browser's drop-down) */
typedef struct {
  char *label; /* the link's text; NULL: a line between items (<hr>) */
  char *href;  /* as written */
} CMARKUP_MENU_ITEM;

typedef struct {
  int link; /* the link it drops from (its index) */
  CMARKUP_MENU_ITEM *items;
  int nitems;
} CMARKUP_MENU;

#define CMARKUP_MENU_ITEMS 48

/* markup's menus (*out the model's): how many */
int cmarkup_menus(const CMARKUP_MARKUP *markup, const CMARKUP_MENU **out);
/* the menu dropping from link, NULL none */
const CMARKUP_MENU *cmarkup_menu_of(const CMARKUP_MARKUP *markup, int link);

/* A page's form controls, <details> and labels as the user works them
 * (form.c): each one a link (URL "") Tab stops on, which
 * cmarkup_control() knows from a link to follow. What they did is
 * kept as edits to the page's tree -- an attribute of an element set or
 * removed: checked, selected, open, value -- and so is what the inspector
 * changes (an attribute, a text, an element taken out). A document made
 * again from its own tree (cmarkup_restyle()) has the edits since
 * made to it; one parsed again from its source (cmarkup_page_as())
 * all of them, in order -- so its CSS (:checked, details[open]) sees them
 * too. A GET form submitted is a URL to go to. Only a page parsed with a
 * state has controls (a browser's page view): elsewhere -- a mail, a
 * README -- they stay as they are drawn. */
enum {
  CMARKUP_EDIT_ATTR = 0, /* attribute name set to value (NULL:
                          * removed) */
  CMARKUP_EDIT_TEXT,     /* its text value (dom_set_text()) */
  CMARKUP_EDIT_REMOVE,   /* taken out, gone */
};

typedef struct {
  int op;        /* CMARKUP_EDIT_* */
  int node;      /* the node (the tree the page parses into), */
  uint32_t gen;  /* and its generation then (dom.h: a ref) */
  uint32_t seq;  /* its place in the edits (the state's count then) */
  char name[64]; /* ATTR's attribute */
  char *value;   /* ATTR's (NULL: removed), TEXT's */
} CMARKUP_EDIT;

typedef struct {
  CMARKUP_EDIT *edits; /* oldest first */
  int n, cap;
  uint32_t seq; /* the last edit's */
  /* the URL's fragment, decoded (NULL none): the element it names -- an
   * id, else an <a name> -- matches :target */
  char *target;
  /* the page's scripts run (web v2 set 4): it's shown as its markup says,
   * never as "an app" (CMARKUP_PAGE.app) */
  int scripted;
  /* the element under the pointer and the one with the focus (the tree
   * the page parses into; node 0 none): :hover, :focus and :focus-within
   * match them (dom.h's hover, focus) */
  CMARKUP_DOM_REF hover, focus;
} CMARKUP_STATE;

/* an edit (CMARKUP_EDIT_*) of node of dom (the tree it's for, as
 * now) kept, an earlier one of the same (the attribute, the text) dropped:
 * 0, or -1 without memory, for a node dom hasn't */
int cmarkup_state_edit(CMARKUP_STATE *state, const CMARKUP_DOM *dom, int op,
                       int node, const char *name, const char *value);
/* node's attribute name set to value (NULL: removed): an ATTR edit */
int cmarkup_state_set(CMARKUP_STATE *state, const CMARKUP_DOM *dom, int node,
                      const char *name, const char *value);
/* every edit gone (state itself kept) */
void cmarkup_state_clear(CMARKUP_STATE *state);
/* the fragment :target is from (as in a URL: %XX decoded here; NULL or
 * "" none): 1 if that's a change */
int cmarkup_state_target(CMARKUP_STATE *state, const char *frag);
/* markup's CSS has :target rules (a new fragment restyles it) */
int cmarkup_uses_target(const CMARKUP_MARKUP *markup);
/* the hover (bit CMARKUP_CSS_LIVE_HOVER) or focus (_FOCUS) moving from
 * element was to now of markup's tree (0 or -1: none) can change what its CSS
 * matches: 1 if so (a restyle shows it), 0 if it can't */
int cmarkup_live_moved(const CMARKUP_MARKUP *markup, int bit, int was, int now);

/* cmarkup_page() with state's edits made to its tree; with a
 * state (an empty one too) the controls are links, without (NULL, and
 * every other parse) they aren't */
CMARKUP_MARKUP *cmarkup_page_as(const char *text, size_t len, int reader,
                                CMARKUP_PAGE *info,
                                const CMARKUP_CSS_LINKED *linked,
                                const CMARKUP_STATE *state);

/* markup (an HTML document) made again from its own tree as it is now --
 * state's edits not yet made to it made first (NULL: none) -- its sheets
 * (linked's, as for markup) cascaded anew: a restyle with no parse. markup's
 * tree moves to the new document (markup keeps none: free it); NULL without
 * memory (markup as it was), and for a document with no tree */
CMARKUP_MARKUP *cmarkup_restyle(CMARKUP_MARKUP *markup,
                                const CMARKUP_CSS_LINKED *linked,
                                const CMARKUP_STATE *state);
/* the element link stands for when it's a control (an input, a select,
 * a textarea, a button, a <summary>, a label), -1 for a plain link */
int cmarkup_control(const CMARKUP_MARKUP *markup, int link);

/* what a site widget's activator (a control: web v2's k1, k2) does */
enum {
  CMARKUP_WIDGET_NONE = 0,
  CMARKUP_WIDGET_OPEN,  /* unfolds a collapsible */
  CMARKUP_WIDGET_CLOSE, /* folds it again */
  CMARKUP_WIDGET_TAB,   /* shows its tab's panel */
};
/* element node of dom as a site widget's activator: CMARKUP_WIDGET_* */
int cmarkup_widget_kind(const CMARKUP_DOM *dom, int node);

/* 1 if element node of dom is a text field (a text-like input, a
 * textarea): what's typed into */
int cmarkup_is_field(const CMARKUP_DOM *dom, int node);
/* the form control node belongs to (its form=, else the <form> round
 * it) in dom, -1 none */
int cmarkup_form_of(const CMARKUP_DOM *dom, int node);
/* state's edits not yet made to markup's tree made now (an event's listeners
 * read the tree as the user left it); restyle() does it too */
void cmarkup_state_make(CMARKUP_MARKUP *markup, const CMARKUP_STATE *state);

/* the control label element node is for (its for=, else the first
 * control in it) in dom, -1 none */
int cmarkup_label_for(const CMARKUP_DOM *dom, int node);

/* what following a control does (cmarkup_control_do()) */
enum {
  CMARKUP_DO_NONE = 0, /* nothing (a plain link, a disabled one) */
  CMARKUP_DO_CHANGED,  /* state changed: the page parsed again */
  /* a text field: the app asks for its text (did->node's; its value now
   * cmarkup_control_value()), then cmarkup_control_text() */
  CMARKUP_DO_TEXT,
  CMARKUP_DO_CHOOSE, /* a select: its options are menu_of(link)'s,
                      * the one picked cmarkup_control_pick() */
  CMARKUP_DO_GET,    /* a form sent: go to did->url (as written,
                      * relative to the page; its query the form's) */
  CMARKUP_DO_POST,   /* a form sent by POST: did->url its action
                      * (its query kept), did->body what to send,
                      * did->type its Content-Type */
};

typedef struct {
  int node;     /* the control it acted on (a label's: its control) */
  CTUI_BUF url; /* GET / POST's (the caller frees url.s) */
  /* POST's: the form's entries as its enctype says -- urlencoded,
   * multipart/form-data (a file input sent empty), text/plain -- in
   * UTF-8 (the caller frees body.s) */
  CTUI_BUF body;
  char type[96];
} CMARKUP_DID;

/* control link followed (a click, Enter) in markup, a page parsed with state:
 * a check box or radio button (or its label) toggled, a <details> opened
 * or closed (its <summary>), a reset button's form back as it came --
 * state changed -- or what the app does next (CMARKUP_DO_*) */
int cmarkup_control_do(const CMARKUP_MARKUP *markup, int link,
                       CMARKUP_STATE *state, CMARKUP_DID *did);
/* text field node's value now, into out; its label (its placeholder, a
 * <label>'s text, its name) into label */
void cmarkup_control_value(const CMARKUP_MARKUP *markup, int node,
                           CTUI_BUF *out, CTUI_BUF *label);
/* text field node given text: state changed (CHANGED), or, when its form
 * is sent by Enter in it (a submit button, or it alone to type in), GET
 * / POST as cmarkup_control_do() */
int cmarkup_control_text(const CMARKUP_MARKUP *markup, int node,
                         const char *text, CMARKUP_STATE *state,
                         CMARKUP_DID *did);
/* select link's option item (its menu's) chosen: CHANGED, or NONE */
int cmarkup_control_pick(const CMARKUP_MARKUP *markup, int link, int item,
                         CMARKUP_STATE *state);

/* what a run is, for its colours (the view maps each to a cell) */
enum {
  CMARKUP_TEXT = 0,
  CMARKUP_HEADING,  /* h1-h2 */
  CMARKUP_HEADING3, /* h3-h6 */
  CMARKUP_CODE,     /* code spans and blocks (a background) */
  CMARKUP_LINK,
  CMARKUP_MARK, /* list bullets, quote bars, table borders */
  CMARKUP_DIM,  /* rules, images, a code block's language */
  CMARKUP_NOTE, /* GitHub's alerts: [!NOTE] ... [!CAUTION] */
  CMARKUP_TIP,
  CMARKUP_IMPORTANT,
  CMARKUP_WARNING,
  CMARKUP_CAUTION,
  CMARKUP_QUOTE1, /* a mail's quoted text and its bar, by level */
  CMARKUP_QUOTE2,
  CMARKUP_QUOTE3, /* and every third level after */
  CMARKUP_SEL,    /* the view's selected link */
  /* an author's colours (a run's hue, CMARKUP_CSS_HUE_*), in the theme's
   * own: only their foregrounds count */
  CMARKUP_RED,
  CMARKUP_YELLOW,
  CMARKUP_GREEN,
  CMARKUP_CYAN,
  CMARKUP_BLUE,
  CMARKUP_MAGENTA,
  /* a form control's label where the view draws the control (its
   * controls): on the face or in the field */
  CMARKUP_CONTROL,
  /* a link already followed (the view's visited), as Netscape's purple
   * beside LINK's blue */
  CMARKUP_VISITED,
  CMARKUP_ROLES
};

/* a run that is part of a page's form control (a run's ctl): its kind,
 * which a view drawing controls (the look, in kitty) draws under it */
enum {
  CMARKUP_CTL_NONE = 0,
  CMARKUP_CTL_BUTTON, /* a button, a submit / file input */
  CMARKUP_CTL_FIELD,  /* a text input, a textarea */
  CMARKUP_CTL_SELECT,
  CMARKUP_CTL_CHECK,
  CMARKUP_CTL_RADIO,
  /* a one-line bordered box laid out as a chip (CMARKUP_LAYOUT_
   * CHIPS): its text keeps its own colours, a frame drawn under it */
  CMARKUP_CTL_CHIP,
  /* the view's selected link where controls are drawn (only in its
   * ctls): 95's dotted focus rectangle round its text */
  CMARKUP_CTL_FOCUS,
  CMARKUP_CTL_KIND = 0x0f, /* the bits the kind takes */
  CMARKUP_CTL_ON = 0x10,   /* checked */
  CMARKUP_CTL_OFF = 0x20,  /* disabled */
  /* text that stands for the drawn one's edge -- "[ ", " ▾ ]", ☐, "( )":
   * blank where it is drawn */
  CMARKUP_CTL_EDGE = 0x40,
  /* (a view's controls only) the selected link's check box or radio
   * button, no label after it to carry the focus rectangle */
  CMARKUP_CTL_SEL = 0x80,
};

/* a run's attr bit of the markup's own, beside CTUI_ATTR_*: <blink>,
 * CSS's text-decoration: blink -- a view with a clock shows it every
 * other half second (never passed on to a cell) */
#define CMARKUP_ATTR_BLINK CMARKUP_CSS_ATTR_BLINK

typedef struct {
  uint32_t off, len; /* bytes of the lines' text */
  uint8_t role;      /* CMARKUP_* */
  uint16_t attr;     /* CTUI_ATTR_*, CMARKUP_ATTR_BLINK; the underline's
                      * style and hue above (css.h's CMARKUP_CSS_UL_*) */
  /* what the page's CSS colour says (CMARKUP_CSS_HUE_*, 0 none): the
   * view draws text and code in its role's colour (HUE_DIM: DIM's) */
  uint8_t hue;
  uint8_t ctl;    /* CMARKUP_CTL_* bits, 0 = none */
  uint8_t ctl_id; /* which control: two in a row differ */
  /* its own background (an inline element's: a highlight, a badge) as
   * CMARKUP_CSS_PANEL_*, which a view drawing controls paints */
  uint8_t bg;
  int16_t link; /* index into links, -1 = none */
  int32_t span; /* the last of the model's spans it shows (anchors
                 * find their line by it), -1 = drawn by the layout */
} CMARKUP_RUN;

typedef struct {
  uint32_t run, nrun; /* its runs, left to right */
  uint8_t fill;       /* role the rest of the row is painted in (a code
                       * block's background); TEXT = none */
  /* a <marquee>'s line (laid out unwrapped): CMARKUP_MARQUEE_*,
   * 0 none; a view with a clock scrolls its text (mq_len columns from
   * mq_col) through the mq_w columns from mq_col, what follows the text
   * after them */
  uint8_t marquee;
  int16_t mq_col, mq_w, mq_len;
} CMARKUP_LINE;

enum {
  CMARKUP_MARQUEE_LEFT = 1, /* comes in on the right (the default) */
  CMARKUP_MARQUEE_RIGHT,
  CMARKUP_MARQUEE_ALTERNATE, /* bounces between the sides */
};

/* what a frame is drawn as: CSS's border styles (CMARKUP_CSS_BORDER_*,
 * the same numbers), then the layout's own */
enum {
  CMARKUP_FRAME_FIELD = CMARKUP_CSS_BORDER_OUTSET +
      1,                 /* a code
                          * block: sunken, the field's colour inside */
  CMARKUP_FRAME_INFO,    /* a message box's icon (2 rows high): an
                          * alert's (note, tip, important) */
  CMARKUP_FRAME_WARNING, /* (warning) */
  CMARKUP_FRAME_ERROR,   /* (caution) */
  /* a picture's box (the frame's img): drawn by the app -- the picture
   * over its cells once it has it, else a sunken box with a broken
   * picture's icon in its first two columns and the alt text after a
   * blank, as laid out */
  CMARKUP_FRAME_IMAGE,
};

/* something drawn under the text over more than a cell where controls
 * are drawn (CMARKUP_LAYOUT_FRAMES): a box's border, a table and
 * its cells, a code block's field, a rule, an alert's box and icon --
 * where the text tier draws box drawing, which the layout leaves blank */
enum {
  CMARKUP_FLUSH_ROWS = 1, /* top and bottom */
  CMARKUP_FLUSH_COLS = 2,
  CMARKUP_FLUSH_TOP = 4, /* the top edge alone (its padding) */
  CMARKUP_FLUSH_BOTTOM = 8,
  /* one side alone (no border there: the background to the cells'
   * outer side, the bordered side's edge through its column) */
  CMARKUP_FLUSH_LEFT = 16,
  CMARKUP_FLUSH_RIGHT = 32,
};

typedef struct {
  int32_t first, last; /* its lines */
  int16_t col, cols;
  uint8_t style; /* CMARKUP_CSS_BORDER_* / CMARKUP_FRAME_* */
  uint8_t sides; /* the edges drawn: 1 << CMARKUP_CSS_TOP, ... */
  uint8_t px;    /* the edges' width: 1 (thin) or 2 px and up */
  /* where its edges run: along its cells' outer side -- top and bottom
   * (CMARKUP_FLUSH_ROWS), left and right (_COLS): a code block, a
   * table's cell -- else through the middle of its first and last line /
   * column, where box drawing's lines run (a bordered box, the table
   * round its cells, a rule) */
  uint8_t flush;
  uint8_t depth; /* how many frames it is in: drawn over those */
  /* inside its edges: a background (CMARKUP_CSS_PANEL_*, 0 the paper
   * as it is); its edges' colour: a hue (CMARKUP_CSS_HUE_RED..; 0 the
   * look's) */
  uint8_t fill, ink;
  /* its top edge left out over these columns (a fieldset's legend
   * there: the cells keep their background), 0 none */
  int16_t gap, gap_cols;
  int16_t img; /* a FRAME_IMAGE's picture (the model's images) */
} CMARKUP_FRAME;

typedef struct {
  char *text; /* every run's bytes */
  CMARKUP_RUN *runs;
  size_t nruns;
  CMARKUP_LINE *lines;
  int nlines;
  const char *const *links;        /* each link's URL as written (relative ones
                                    * too); the document's, valid while it is */
  const char *const *link_titles;  /* each one's title=, NULL = none */
  const char *const *link_targets; /* each one's target=, NULL = none */
  int *link_line; /* the line each link starts on, -1 = not shown */
  int nlinks;
  /* the places a "#name" link goes to: HTML's id= (and <a name=>),
   * markdown headings' GitHub slugs ("## Build it" -> build-it); the
   * document's, valid while it is */
  const char *const *anchors;
  int *anchor_line; /* the line each starts on */
  int nanchors;
  int32_t *line_span; /* each line's highest model span so far */
  int width;          /* the width it was laid out at */
  /* with CMARKUP_LAYOUT_FRAMES: what is drawn under the text, by
   * their first line */
  CMARKUP_FRAME *frames;
  int nframes;
} CMARKUP_LINES;

/* markup laid out at width columns (at least 1) into out (its old contents
 * freed first): 0, or -1 without memory (out empty) */
int cmarkup_layout(const CMARKUP_MARKUP *markup, int width, CMARKUP_LINES *out);

/* how a layout goes (flags) */
enum {
  /* controls are drawn under the text (the look, in kitty): a box
   * bordered all round whose content is one line -- a badge, a tag, a
   * bordered "Sign in" -- is that one line between two edge columns ("│",
   * CMARKUP_CTL_EDGE), its runs a CMARKUP_CTL_CHIP, the
   * frame drawn under it; without, three lines of box drawing */
  CMARKUP_LAYOUT_CHIPS = 1,
  /* the same for what spans lines: borders, tables, code blocks, rules
   * and alerts are blank where the text tier draws them, and listed as
   * frames (CMARKUP_LINES.frames) to be drawn under the text */
  CMARKUP_LAYOUT_FRAMES = 2,
};

/* cmarkup_layout() with flags (CMARKUP_LAYOUT_*) */
int cmarkup_layout_as(const CMARKUP_MARKUP *markup, int width, int flags,
                      CMARKUP_LINES *out);
void cmarkup_lines_free(CMARKUP_LINES *lines);

/* the lines as plain text, for a reader that isn't a screen (a language
 * model, a dump): each line as laid out, its trailing blanks dropped and
 * runs of blank lines kept to one, lines of box drawing alone (rules,
 * borders) left out; a heading's lines start "# " (h1-h2)
 * or "## " (h3-h6); each link shown gets "[n]" after its text, numbered
 * from 1 in reading order, and its URL (as written: relative ones too)
 * listed after the text as "[n] URL", one a line, under "Links:". Lists,
 * quotes and code come as the layout set them. Appended to out: 0, or -1
 * out of memory */
int cmarkup_plain(const CMARKUP_LINES *lines, CTUI_BUF *out);

/* the line the anchor id (a URL's fragment, without its '#'; %XX decoded
 * here) starts on, GitHub's "user-content-" prefix tried too; -1 if the
 * document has none */
int cmarkup_anchor_line(const CMARKUP_LINES *lines, const char *id);

/* an HTML document's element tree (dom.h: what CSS selectors match,
 * css.h), NULL for markdown and plain text; the document's */
const CMARKUP_DOM *cmarkup_dom(const CMARKUP_MARKUP *markup);
/* the role a run's hue (CMARKUP_CSS_HUE_*) is drawn in; TEXT for none */
int cmarkup_hue_role(int hue);
/* the model spans [*from, *to) the tree's node shows: 1, or 0 if it shows
 * nothing (hidden, dropped, empty) */
int cmarkup_node_spans(const CMARKUP_MARKUP *markup, int node, int *from,
                       int *to);
/* the lines node shows in markup laid out as lines, first to last: 1, or 0 if
 * it shows nothing */
int cmarkup_node_lines(const CMARKUP_MARKUP *markup, const CMARKUP_LINES *lines,
                       int node, int *first, int *last);

/* the other way (hit.c): the element shown at line li, column col of markup
 * laid out as lines -- the innermost one whose text is there (a click's
 * target); on a cell the layout drew (a bullet, a border, blank) the
 * nearest text's on that line. -1 none (another line, no tree) */
int cmarkup_node_at(const CMARKUP_MARKUP *markup, const CMARKUP_LINES *lines,
                    int li, int col);
/* the element link stands for: a control's own, else the <a> (<area>)
 * it was made from (the innermost element of its text without one);
 * -1 none (not shown, no tree) */
int cmarkup_link_node(const CMARKUP_MARKUP *markup, const CMARKUP_LINES *lines,
                      int link);
/* markup's tree to change (an event's listeners, which may change it), NULL
 * for markdown and text. What's changed so shows once markup is made again
 * (restyle()); unlike a state's edits it isn't made again by a parse. */
CMARKUP_DOM *cmarkup_dom_edit(CMARKUP_MARKUP *markup);

/* an entity at text ("&amp;", "&#233;", "&nbsp;", "&#x1F600;"): the bytes
 * it takes, its UTF-8 in out (NUL-terminated); 0 if text isn't one. HTML's
 * names, the ones pages use -- also what the XML from the net (feeds,
 * OPML, OpenSearch) is read with: ctui's json/xml.h's entity hook. */
size_t cmarkup_entity(const char *text, size_t len, char out[8]);

#endif
