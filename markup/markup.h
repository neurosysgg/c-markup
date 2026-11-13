#ifndef CTUI_WM_MARKUP_H
#define CTUI_WM_MARKUP_H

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

typedef struct CTUI_WM_MARKUP CTUI_WM_MARKUP;

/* text (len bytes, need not be NUL-terminated) parsed; NULL only without
 * memory */
CTUI_WM_MARKUP *ctui_wm_markup_md(const char *text, size_t len);
CTUI_WM_MARKUP *ctui_wm_markup_html(const char *text, size_t len);
/* plain text (a mail's): its lines kept, "> " quotes nested and coloured
 * by level, bare URLs linked, a signature (after "-- ") dimmed */
CTUI_WM_MARKUP *ctui_wm_markup_text(const char *text, size_t len);
/* a document's source (ctui-web's View > Document Source): its lines as
 * they are, as text, coloured as lang (CTUI_WM_MARKUP_SOURCE_*) by what
 * the HTML / CSS parsers make of it -- tags, attributes, comments,
 * entities; selectors, properties, values -- or not at all (PLAIN) */
enum {
  CTUI_WM_MARKUP_SOURCE_PLAIN = 0,
  CTUI_WM_MARKUP_SOURCE_HTML,
  CTUI_WM_MARKUP_SOURCE_CSS,
};
CTUI_WM_MARKUP *ctui_wm_markup_source(const char *text, size_t len, int lang);
void ctui_wm_markup_free(CTUI_WM_MARKUP *m);

/* the viewport HTML's CSS is told about (@media): a terminal cols x rows
 * big (8 x 16 px a cell; 0 = 80 x 25), its paper dark or not. For the
 * documents parsed from then on (the whole program's: one terminal). */
void ctui_wm_markup_set_viewport(int cols, int rows, int dark);
/* a cell's size in px on screen (0: 8 x 16): pictures are laid out at
 * their own size in it -- 320 px wide, 32 columns of 10 px -- while the
 * page's CSS keeps its 8 x 16 px a cell. For the layouts from then on
 * (the whole program's: one terminal) */
void ctui_wm_markup_set_cell(int cw, int ch);
/* the media pages are styled for (what set_viewport() made of it) */
CTUI_WM_CSS_MEDIA ctui_wm_markup_media(void);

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
} CTUI_WM_MARKUP_PAGE;

/* a web page's HTML parsed, info (NULL: not wanted) filled -- before
 * linked (NULL: none) is asked for the sheets the page links to, so its
 * <base> is known by then. reader: only
 * its content (reader mode, reader.c) -- an <article> if it has one,
 * <main> / role=main, else the block with the most paragraph text --
 * without nav, aside, footer, forms, buttons, hidden things (what the
 * page's sheets hide too) and comment sections, the title as a first heading
 * when the content has no h1; reader 0 or a page nothing is found in: all of
 * it, as markup_html() */
CTUI_WM_MARKUP *ctui_wm_markup_page(const char *text, size_t len, int reader,
                                    CTUI_WM_MARKUP_PAGE *info,
                                    const CTUI_WM_CSS_LINKED *linked);

/* a picture in a page (an <img>): where frames are drawn
 * (CTUI_WM_MARKUP_LAYOUT_FRAMES) laid out as a box of cells its size
 * (CTUI_WM_MARKUP_FRAME_IMAGE), a cell set_cell()'s px, no wider than its
 * column; elsewhere its alt text, "[a cat]" */
typedef struct {
  char *src; /* as written */
  /* the size the page says, in px (width= / height=, CSS's width and
   * height): 0 unsaid; pct: w is a percentage of its column instead */
  int w, h, pct;
  /* its own size once the app knows it (ctui_wm_markup_image_size()),
   * 0 unknown; failed: it won't come (its alt text stays) */
  int nw, nh, failed;
  /* nothing to say for it (an inline <svg> without a <title>, an
   * icon's): only where frames are drawn, the text tier leaves it out */
  int quiet;
  int fit; /* CSS's object-fit: CTUI_WM_CSS_FIT_* */
  /* CSS's float (CTUI_WM_CSS_FLOAT_*, 0 none): where frames are drawn,
   * beside the text after it */
  int floated;
  /* CSS's vertical-align (CTUI_WM_CSS_VALIGN_*, 0 unset): where a picture
   * 2-3 lines high sits by its line -- its bottom row on it (baseline,
   * bottom), the middle one, the top one */
  int valign;
  /* an <iframe>'s box (CTUI_WM_MARKUP_IFRAME_*), 0 a picture: its src
   * the framed page's, its size the page's (300 x 150 px unsaid) */
  int iframe;
  /* an iframe fitted to its page (ctui_wm_markup_iframe_rows()): that
   * many rows high, whatever the page says; 0 as it says */
  int rows;
} CTUI_WM_MARKUP_IMAGE;

enum {
  /* its box laid out where frames are drawn: the app draws the page
   * in it (its link line under it) */
  CTUI_WM_MARKUP_IFRAME_BOX = 1,
  /* its link line alone ("[embedded: ...]"), as in the text tier: an
   * app that doesn't draw it, a page that came back empty */
  CTUI_WM_MARKUP_IFRAME_TEXT,
};

/* m's pictures in document order (*out the model's): how many */
int ctui_wm_markup_images(const CTUI_WM_MARKUP *m,
                          const CTUI_WM_MARKUP_IMAGE **out);
/* iframe i (a picture of m's that is one) shown as its link line from
 * the next layout on (CTUI_WM_MARKUP_IFRAME_TEXT) */
void ctui_wm_markup_iframe_text(CTUI_WM_MARKUP *m, int i);
/* iframe i as high as its page is long, rows (0: as the page says) --
 * what Wikidot's own script does for an [[html]] block (we lay it out
 * ourselves): for the layouts from now on */
void ctui_wm_markup_iframe_rows(CTUI_WM_MARKUP *m, int i, int rows);
/* picture i's own size, w x h px (0 / negative: it failed), for the
 * layouts from now on */
void ctui_wm_markup_image_size(CTUI_WM_MARKUP *m, int i, int w, int h);

/* a page's CSS-only menu: a list its CSS hides until the pointer is over
 * (or the focus in) what it's in -- ".nav li:hover > ul" -- dropped down
 * from the link before it there (a 90s browser's drop-down) */
typedef struct {
  char *label; /* the link's text; NULL: a line between items (<hr>) */
  char *href;  /* as written */
} CTUI_WM_MARKUP_MENU_ITEM;

typedef struct {
  int link; /* the link it drops from (its index) */
  CTUI_WM_MARKUP_MENU_ITEM *items;
  int nitems;
} CTUI_WM_MARKUP_MENU;

#define CTUI_WM_MARKUP_MENU_ITEMS 48

/* m's menus (*out the model's): how many */
int ctui_wm_markup_menus(const CTUI_WM_MARKUP *m,
                         const CTUI_WM_MARKUP_MENU **out);
/* the menu dropping from link, NULL none */
const CTUI_WM_MARKUP_MENU *ctui_wm_markup_menu_of(const CTUI_WM_MARKUP *m,
                                                  int link);

/* A page's form controls, <details> and labels as the user works them
 * (form.c): each one a link (URL "") Tab stops on, which
 * ctui_wm_markup_control() knows from a link to follow. What they did is
 * kept as edits to the page's tree -- an attribute of an element set or
 * removed: checked, selected, open, value -- and so is what the inspector
 * changes (an attribute, a text, an element taken out). A document made
 * again from its own tree (ctui_wm_markup_restyle()) has the edits since
 * made to it; one parsed again from its source (ctui_wm_markup_page_as())
 * all of them, in order -- so its CSS (:checked, details[open]) sees them
 * too. A GET form submitted is a URL to go to. Only a page parsed with a
 * state has controls (a browser's page view): elsewhere -- a mail, a
 * README -- they stay as they are drawn. */
enum {
  CTUI_WM_MARKUP_EDIT_ATTR = 0, /* attribute name set to value (NULL:
                                 * removed) */
  CTUI_WM_MARKUP_EDIT_TEXT,     /* its text value (dom_set_text()) */
  CTUI_WM_MARKUP_EDIT_REMOVE,   /* taken out, gone */
};

typedef struct {
  int op;        /* CTUI_WM_MARKUP_EDIT_* */
  int node;      /* the node (the tree the page parses into), */
  uint32_t gen;  /* and its generation then (dom.h: a ref) */
  uint32_t seq;  /* its place in the edits (the state's count then) */
  char name[64]; /* ATTR's attribute */
  char *value;   /* ATTR's (NULL: removed), TEXT's */
} CTUI_WM_MARKUP_EDIT;

typedef struct {
  CTUI_WM_MARKUP_EDIT *edits; /* oldest first */
  int n, cap;
  uint32_t seq; /* the last edit's */
  /* the URL's fragment, decoded (NULL none): the element it names -- an
   * id, else an <a name> -- matches :target */
  char *target;
  /* the page's scripts run (web v2 set 4): it's shown as its markup says,
   * never as "an app" (CTUI_WM_MARKUP_PAGE.app) */
  int scripted;
  /* the element under the pointer and the one with the focus (the tree
   * the page parses into; node 0 none): :hover, :focus and :focus-within
   * match them (dom.h's hover, focus) */
  CTUI_WM_DOM_REF hover, focus;
} CTUI_WM_MARKUP_STATE;

/* an edit (CTUI_WM_MARKUP_EDIT_*) of node of d (the tree it's for, as
 * now) kept, an earlier one of the same (the attribute, the text) dropped:
 * 0, or -1 without memory, for a node d hasn't */
int ctui_wm_markup_state_edit(CTUI_WM_MARKUP_STATE *s, const CTUI_WM_DOM *d,
                              int op, int node, const char *name,
                              const char *value);
/* node's attribute name set to value (NULL: removed): an ATTR edit */
int ctui_wm_markup_state_set(CTUI_WM_MARKUP_STATE *s, const CTUI_WM_DOM *d,
                             int node, const char *name, const char *value);
/* every edit gone (s itself kept) */
void ctui_wm_markup_state_clear(CTUI_WM_MARKUP_STATE *s);
/* the fragment :target is from (as in a URL: %XX decoded here; NULL or
 * "" none): 1 if that's a change */
int ctui_wm_markup_state_target(CTUI_WM_MARKUP_STATE *s, const char *frag);
/* m's CSS has :target rules (a new fragment restyles it) */
int ctui_wm_markup_uses_target(const CTUI_WM_MARKUP *m);
/* the hover (bit CTUI_WM_CSS_LIVE_HOVER) or focus (_FOCUS) moving from
 * element was to now of m's tree (0 or -1: none) can change what m's CSS
 * matches: 1 if so (a restyle shows it), 0 if it can't */
int ctui_wm_markup_live_moved(const CTUI_WM_MARKUP *m, int bit, int was,
                              int now);

/* ctui_wm_markup_page() with state's edits made to its tree; with a
 * state (an empty one too) the controls are links, without (NULL, and
 * every other parse) they aren't */
CTUI_WM_MARKUP *ctui_wm_markup_page_as(const char *text, size_t len, int reader,
                                       CTUI_WM_MARKUP_PAGE *info,
                                       const CTUI_WM_CSS_LINKED *linked,
                                       const CTUI_WM_MARKUP_STATE *state);

/* m (an HTML document) made again from its own tree as it is now --
 * state's edits not yet made to it made first (NULL: none) -- its sheets
 * (linked's, as for m) cascaded anew: a restyle with no parse. m's tree
 * moves to the new document (m keeps none: free it); NULL without memory
 * (m as it was), and for a document with no tree */
CTUI_WM_MARKUP *ctui_wm_markup_restyle(CTUI_WM_MARKUP *m,
                                       const CTUI_WM_CSS_LINKED *linked,
                                       const CTUI_WM_MARKUP_STATE *state);
/* the element link stands for when it's a control (an input, a select,
 * a textarea, a button, a <summary>, a label), -1 for a plain link */
int ctui_wm_markup_control(const CTUI_WM_MARKUP *m, int link);

/* what a site widget's activator (a control: web v2's k1, k2) does */
enum {
  CTUI_WM_MARKUP_WIDGET_NONE = 0,
  CTUI_WM_MARKUP_WIDGET_OPEN,  /* unfolds a collapsible */
  CTUI_WM_MARKUP_WIDGET_CLOSE, /* folds it again */
  CTUI_WM_MARKUP_WIDGET_TAB,   /* shows its tab's panel */
};
/* element node of d as a site widget's activator: CTUI_WM_MARKUP_WIDGET_* */
int ctui_wm_markup_widget_kind(const CTUI_WM_DOM *d, int node);

/* 1 if element node of d is a text field (a text-like input, a
 * textarea): what's typed into */
int ctui_wm_markup_is_field(const CTUI_WM_DOM *d, int node);
/* the form control node belongs to (its form=, else the <form> round
 * it) in d, -1 none */
int ctui_wm_markup_form_of(const CTUI_WM_DOM *d, int node);
/* state's edits not yet made to m's tree made now (an event's listeners
 * read the tree as the user left it); restyle() does it too */
void ctui_wm_markup_state_make(CTUI_WM_MARKUP *m,
                               const CTUI_WM_MARKUP_STATE *state);

/* the control label element node is for (its for=, else the first
 * control in it) in d, -1 none */
int ctui_wm_markup_label_for(const CTUI_WM_DOM *d, int node);

/* what following a control does (ctui_wm_markup_control_do()) */
enum {
  CTUI_WM_MARKUP_DO_NONE = 0, /* nothing (a plain link, a disabled one) */
  CTUI_WM_MARKUP_DO_CHANGED,  /* state changed: the page parsed again */
  /* a text field: the app asks for its text (did->node's; its value now
   * ctui_wm_markup_control_value()), then ctui_wm_markup_control_text() */
  CTUI_WM_MARKUP_DO_TEXT,
  CTUI_WM_MARKUP_DO_CHOOSE, /* a select: its options are menu_of(link)'s,
                             * the one picked ctui_wm_markup_control_pick() */
  CTUI_WM_MARKUP_DO_GET,    /* a form sent: go to did->url (as written,
                             * relative to the page; its query the form's) */
  CTUI_WM_MARKUP_DO_POST,   /* a form sent by POST: did->url its action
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
} CTUI_WM_MARKUP_DID;

/* control link followed (a click, Enter) in m, a page parsed with state:
 * a check box or radio button (or its label) toggled, a <details> opened
 * or closed (its <summary>), a reset button's form back as it came --
 * state changed -- or what the app does next (CTUI_WM_MARKUP_DO_*) */
int ctui_wm_markup_control_do(const CTUI_WM_MARKUP *m, int link,
                              CTUI_WM_MARKUP_STATE *state,
                              CTUI_WM_MARKUP_DID *did);
/* text field node's value now, into out; its label (its placeholder, a
 * <label>'s text, its name) into label */
void ctui_wm_markup_control_value(const CTUI_WM_MARKUP *m, int node,
                                  CTUI_BUF *out, CTUI_BUF *label);
/* text field node given text: state changed (CHANGED), or, when its form
 * is sent by Enter in it (a submit button, or it alone to type in), GET
 * / POST as ctui_wm_markup_control_do() */
int ctui_wm_markup_control_text(const CTUI_WM_MARKUP *m, int node,
                                const char *text, CTUI_WM_MARKUP_STATE *state,
                                CTUI_WM_MARKUP_DID *did);
/* select link's option item (its menu's) chosen: CHANGED, or NONE */
int ctui_wm_markup_control_pick(const CTUI_WM_MARKUP *m, int link, int item,
                                CTUI_WM_MARKUP_STATE *state);

/* what a run is, for its colours (the view maps each to a cell) */
enum {
  CTUI_WM_MARKUP_TEXT = 0,
  CTUI_WM_MARKUP_HEADING,  /* h1-h2 */
  CTUI_WM_MARKUP_HEADING3, /* h3-h6 */
  CTUI_WM_MARKUP_CODE,     /* code spans and blocks (a background) */
  CTUI_WM_MARKUP_LINK,
  CTUI_WM_MARKUP_MARK, /* list bullets, quote bars, table borders */
  CTUI_WM_MARKUP_DIM,  /* rules, images, a code block's language */
  CTUI_WM_MARKUP_NOTE, /* GitHub's alerts: [!NOTE] ... [!CAUTION] */
  CTUI_WM_MARKUP_TIP,
  CTUI_WM_MARKUP_IMPORTANT,
  CTUI_WM_MARKUP_WARNING,
  CTUI_WM_MARKUP_CAUTION,
  CTUI_WM_MARKUP_QUOTE1, /* a mail's quoted text and its bar, by level */
  CTUI_WM_MARKUP_QUOTE2,
  CTUI_WM_MARKUP_QUOTE3, /* and every third level after */
  CTUI_WM_MARKUP_SEL,    /* the view's selected link */
  /* an author's colours (a run's hue, CTUI_WM_CSS_HUE_*), in the theme's
   * own: only their foregrounds count */
  CTUI_WM_MARKUP_RED,
  CTUI_WM_MARKUP_YELLOW,
  CTUI_WM_MARKUP_GREEN,
  CTUI_WM_MARKUP_CYAN,
  CTUI_WM_MARKUP_BLUE,
  CTUI_WM_MARKUP_MAGENTA,
  /* a form control's label where the view draws the control (its
   * controls): on the face or in the field */
  CTUI_WM_MARKUP_CONTROL,
  /* a link already followed (the view's visited), as Netscape's purple
   * beside LINK's blue */
  CTUI_WM_MARKUP_VISITED,
  CTUI_WM_MARKUP_ROLES
};

/* a run that is part of a page's form control (a run's ctl): its kind,
 * which a view drawing controls (the look, in kitty) draws under it */
enum {
  CTUI_WM_MARKUP_CTL_NONE = 0,
  CTUI_WM_MARKUP_CTL_BUTTON, /* a button, a submit / file input */
  CTUI_WM_MARKUP_CTL_FIELD,  /* a text input, a textarea */
  CTUI_WM_MARKUP_CTL_SELECT,
  CTUI_WM_MARKUP_CTL_CHECK,
  CTUI_WM_MARKUP_CTL_RADIO,
  /* a one-line bordered box laid out as a chip (CTUI_WM_MARKUP_LAYOUT_
   * CHIPS): its text keeps its own colours, a frame drawn under it */
  CTUI_WM_MARKUP_CTL_CHIP,
  /* the view's selected link where controls are drawn (only in its
   * ctls): 95's dotted focus rectangle round its text */
  CTUI_WM_MARKUP_CTL_FOCUS,
  CTUI_WM_MARKUP_CTL_KIND = 0x0f, /* the bits the kind takes */
  CTUI_WM_MARKUP_CTL_ON = 0x10,   /* checked */
  CTUI_WM_MARKUP_CTL_OFF = 0x20,  /* disabled */
  /* text that stands for the drawn one's edge -- "[ ", " ▾ ]", ☐, "( )":
   * blank where it is drawn */
  CTUI_WM_MARKUP_CTL_EDGE = 0x40,
  /* (a view's controls only) the selected link's check box or radio
   * button, no label after it to carry the focus rectangle */
  CTUI_WM_MARKUP_CTL_SEL = 0x80,
};

/* a run's attr bit of the markup's own, beside CTUI_ATTR_*: <blink>,
 * CSS's text-decoration: blink -- a view with a clock shows it every
 * other half second (never passed on to a cell) */
#define CTUI_WM_MARKUP_ATTR_BLINK CTUI_WM_CSS_ATTR_BLINK

typedef struct {
  uint32_t off, len; /* bytes of the lines' text */
  uint8_t role;      /* CTUI_WM_MARKUP_* */
  uint16_t attr;     /* CTUI_ATTR_*, CTUI_WM_MARKUP_ATTR_BLINK; the underline's
                      * style and hue above (css.h's CTUI_WM_CSS_UL_*) */
  /* what the page's CSS colour says (CTUI_WM_CSS_HUE_*, 0 none): the
   * view draws text and code in its role's colour (HUE_DIM: DIM's) */
  uint8_t hue;
  uint8_t ctl;    /* CTUI_WM_MARKUP_CTL_* bits, 0 = none */
  uint8_t ctl_id; /* which control: two in a row differ */
  /* its own background (an inline element's: a highlight, a badge) as
   * CTUI_WM_CSS_PANEL_*, which a view drawing controls paints */
  uint8_t bg;
  int16_t link; /* index into links, -1 = none */
  int32_t span; /* the last of the model's spans it shows (anchors
                 * find their line by it), -1 = drawn by the layout */
} CTUI_WM_MARKUP_RUN;

typedef struct {
  uint32_t run, nrun; /* its runs, left to right */
  uint8_t fill;       /* role the rest of the row is painted in (a code
                       * block's background); TEXT = none */
  /* a <marquee>'s line (laid out unwrapped): CTUI_WM_MARKUP_MARQUEE_*,
   * 0 none; a view with a clock scrolls its text (mq_len columns from
   * mq_col) through the mq_w columns from mq_col, what follows the text
   * after them */
  uint8_t marquee;
  int16_t mq_col, mq_w, mq_len;
} CTUI_WM_MARKUP_LINE;

enum {
  CTUI_WM_MARKUP_MARQUEE_LEFT = 1, /* comes in on the right (the default) */
  CTUI_WM_MARKUP_MARQUEE_RIGHT,
  CTUI_WM_MARKUP_MARQUEE_ALTERNATE, /* bounces between the sides */
};

/* what a frame is drawn as: CSS's border styles (CTUI_WM_CSS_BORDER_*,
 * the same numbers), then the layout's own */
enum {
  CTUI_WM_MARKUP_FRAME_FIELD = CTUI_WM_CSS_BORDER_OUTSET +
      1,                        /* a code
                                 * block: sunken, the field's colour inside */
  CTUI_WM_MARKUP_FRAME_INFO,    /* a message box's icon (2 rows high): an
                                 * alert's (note, tip, important) */
  CTUI_WM_MARKUP_FRAME_WARNING, /* (warning) */
  CTUI_WM_MARKUP_FRAME_ERROR,   /* (caution) */
  /* a picture's box (the frame's img): drawn by the app -- the picture
   * over its cells once it has it, else a sunken box with a broken
   * picture's icon in its first two columns and the alt text after a
   * blank, as laid out */
  CTUI_WM_MARKUP_FRAME_IMAGE,
};

/* something drawn under the text over more than a cell where controls
 * are drawn (CTUI_WM_MARKUP_LAYOUT_FRAMES): a box's border, a table and
 * its cells, a code block's field, a rule, an alert's box and icon --
 * where the text tier draws box drawing, which the layout leaves blank */
enum {
  CTUI_WM_MARKUP_FLUSH_ROWS = 1, /* top and bottom */
  CTUI_WM_MARKUP_FLUSH_COLS = 2,
  CTUI_WM_MARKUP_FLUSH_TOP = 4, /* the top edge alone (its padding) */
  CTUI_WM_MARKUP_FLUSH_BOTTOM = 8,
  /* one side alone (no border there: the background to the cells'
   * outer side, the bordered side's edge through its column) */
  CTUI_WM_MARKUP_FLUSH_LEFT = 16,
  CTUI_WM_MARKUP_FLUSH_RIGHT = 32,
};

typedef struct {
  int32_t first, last; /* its lines */
  int16_t col, cols;
  uint8_t style; /* CTUI_WM_CSS_BORDER_* / CTUI_WM_MARKUP_FRAME_* */
  uint8_t sides; /* the edges drawn: 1 << CTUI_WM_CSS_TOP, ... */
  uint8_t px;    /* the edges' width: 1 (thin) or 2 px and up */
  /* where its edges run: along its cells' outer side -- top and bottom
   * (CTUI_WM_MARKUP_FLUSH_ROWS), left and right (_COLS): a code block, a
   * table's cell -- else through the middle of its first and last line /
   * column, where box drawing's lines run (a bordered box, the table
   * round its cells, a rule) */
  uint8_t flush;
  uint8_t depth; /* how many frames it is in: drawn over those */
  /* inside its edges: a background (CTUI_WM_CSS_PANEL_*, 0 the paper
   * as it is); its edges' colour: a hue (CTUI_WM_CSS_HUE_RED..; 0 the
   * look's) */
  uint8_t fill, ink;
  /* its top edge left out over these columns (a fieldset's legend
   * there: the cells keep their background), 0 none */
  int16_t gap, gap_cols;
  int16_t img; /* a FRAME_IMAGE's picture (the model's images) */
} CTUI_WM_MARKUP_FRAME;

typedef struct {
  char *text; /* every run's bytes */
  CTUI_WM_MARKUP_RUN *runs;
  size_t nruns;
  CTUI_WM_MARKUP_LINE *lines;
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
  /* with CTUI_WM_MARKUP_LAYOUT_FRAMES: what is drawn under the text, by
   * their first line */
  CTUI_WM_MARKUP_FRAME *frames;
  int nframes;
} CTUI_WM_MARKUP_LINES;

/* m laid out at width columns (at least 1) into out (its old contents
 * freed first): 0, or -1 without memory (out empty) */
int ctui_wm_markup_layout(const CTUI_WM_MARKUP *m, int width,
                          CTUI_WM_MARKUP_LINES *out);

/* how a layout goes (flags) */
enum {
  /* controls are drawn under the text (the look, in kitty): a box
   * bordered all round whose content is one line -- a badge, a tag, a
   * bordered "Sign in" -- is that one line between two edge columns ("│",
   * CTUI_WM_MARKUP_CTL_EDGE), its runs a CTUI_WM_MARKUP_CTL_CHIP, the
   * frame drawn under it; without, three lines of box drawing */
  CTUI_WM_MARKUP_LAYOUT_CHIPS = 1,
  /* the same for what spans lines: borders, tables, code blocks, rules
   * and alerts are blank where the text tier draws them, and listed as
   * frames (CTUI_WM_MARKUP_LINES.frames) to be drawn under the text */
  CTUI_WM_MARKUP_LAYOUT_FRAMES = 2,
};

/* ctui_wm_markup_layout() with flags (CTUI_WM_MARKUP_LAYOUT_*) */
int ctui_wm_markup_layout_as(const CTUI_WM_MARKUP *m, int width, int flags,
                             CTUI_WM_MARKUP_LINES *out);
void ctui_wm_markup_lines_free(CTUI_WM_MARKUP_LINES *l);

/* the line the anchor id (a URL's fragment, without its '#'; %XX decoded
 * here) starts on, GitHub's "user-content-" prefix tried too; -1 if the
 * document has none */
int ctui_wm_markup_anchor_line(const CTUI_WM_MARKUP_LINES *l, const char *id);

/* an HTML document's element tree (dom.h: what CSS selectors match,
 * css.h), NULL for markdown and plain text; the document's */
const CTUI_WM_DOM *ctui_wm_markup_dom(const CTUI_WM_MARKUP *m);
/* the role a run's hue (CTUI_WM_CSS_HUE_*) is drawn in; TEXT for none */
int ctui_wm_markup_hue_role(int hue);
/* the model spans [*from, *to) the tree's node shows: 1, or 0 if it shows
 * nothing (hidden, dropped, empty) */
int ctui_wm_markup_node_spans(const CTUI_WM_MARKUP *m, int node, int *from,
                              int *to);
/* the lines node shows in m laid out as l, first to last: 1, or 0 if it
 * shows nothing */
int ctui_wm_markup_node_lines(const CTUI_WM_MARKUP *m,
                              const CTUI_WM_MARKUP_LINES *l, int node,
                              int *first, int *last);

/* the other way (hit.c): the element shown at line li, column col of m
 * laid out as l -- the innermost one whose text is there (a click's
 * target); on a cell the layout drew (a bullet, a border, blank) the
 * nearest text's on that line. -1 none (another line, no tree) */
int ctui_wm_markup_node_at(const CTUI_WM_MARKUP *m,
                           const CTUI_WM_MARKUP_LINES *l, int li, int col);
/* the element link stands for: a control's own, else the <a> (<area>)
 * it was made from (the innermost element of its text without one);
 * -1 none (not shown, no tree) */
int ctui_wm_markup_link_node(const CTUI_WM_MARKUP *m,
                             const CTUI_WM_MARKUP_LINES *l, int link);
/* m's tree to change (an event's listeners, which may change it), NULL
 * for markdown and text. What's changed so shows once m is made again
 * (restyle()); unlike a state's edits it isn't made again by a parse. */
CTUI_WM_DOM *ctui_wm_markup_dom_edit(CTUI_WM_MARKUP *m);

/* an entity at s ("&amp;", "&#233;", "&nbsp;", "&#x1F600;"): the bytes
 * it takes, its UTF-8 in out (NUL-terminated); 0 if s isn't one. HTML's
 * names, the ones pages use -- also what the XML from the net (feeds,
 * OPML, OpenSearch) is read with: ctui's json/xml.h's entity hook. */
size_t ctui_wm_markup_entity(const char *s, size_t n, char out[8]);

#endif
