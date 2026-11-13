#ifndef CTUI_WM_MARKUP_CSS_H
#define CTUI_WM_MARKUP_CSS_H

#include "markup/dom.h"

#include <stddef.h>

/* CSS for the terminal (notes/web-subset.md, w1): selectors matched on a
 * document's element tree (dom.h), stylesheets parsed, and the cascade
 * that turns both into each element's computed style.
 *
 * Selectors: level 4's that mean something without a pointer or a
 * script -- type, *, #id, .class, [attr] with = ~= |= ^= $= *= (and " i"),
 * the combinators ' ' > + ~, :root :empty :first-/:last-/:only-child
 * :nth-child(an+b [of S]) :nth-last-child :*-of-type :not() :is()
 * :where() :has() :link :any-link :checked :disabled :enabled :required
 * :optional :lang() :defined :open :target; :hover :focus :focus-within
 * where the tree has them (dom.h's hover and focus: the pointer's element,
 * the selected link's) -- but a rule of them that shows what it matches
 * (display, visibility, opacity) never does: the menu it drops down is
 * one (CTUI_WM_CSS_STYLE.dropdown), not text pushed aside under the
 * pointer; :visited, :active and the like parse and never match;
 * ::before/::after (and :before/:after), ::marker
 * (its content and colour). One
 * extension for people, not pages: :contains(text) -- the element's text
 * holds text, any case. */

typedef struct CTUI_WM_CSS_SEL CTUI_WM_CSS_SEL;

/* a selector list parsed; NULL with why in err (cap bytes) */
CTUI_WM_CSS_SEL *ctui_wm_css_sel_parse(const char *s, char *err, size_t cap);
void ctui_wm_css_sel_free(CTUI_WM_CSS_SEL *sel);

/* 1 if element node matches one of the list's selectors */
int ctui_wm_css_sel_match(const CTUI_WM_CSS_SEL *sel, const CTUI_WM_DOM *d,
                          int node);
/* every element in root's subtree (root itself too) sel matches, in
 * document order, into *out (malloc'd; NULL when none): their count, -1
 * without memory. :scope is root there (an element's querySelectorAll:
 * ":scope > tbody > tr"), the document's root in a sheet */
int ctui_wm_css_select(const CTUI_WM_CSS_SEL *sel, const CTUI_WM_DOM *d,
                       int root, int **out);

/* --- stylesheets --- */

/* what @media asks about: the page's pretend viewport (a terminal's cells
 * as px: 8 x 16 each, so 80 columns are 640 px -- the mobile side of
 * most sites' breakpoints, one column, which is what a terminal wants)
 * and the paper's darkness (prefers-color-scheme). Motion is always
 * reduced, there's no hover and no fine pointer. */
typedef struct {
  int width, height; /* px */
  int dark;
} CTUI_WM_CSS_MEDIA;

typedef struct CTUI_WM_CSS_SHEET CTUI_WM_CSS_SHEET;

/* s[0..n) parsed (css-syntax-3's error recovery: what can't be read is
 * skipped a declaration or a rule at a time), @media / @supports / @layer
 * evaluated against media (NULL: 640 x 400, light), CSS nesting unfolded;
 * other at-rules skipped. NULL only without memory. */
CTUI_WM_CSS_SHEET *ctui_wm_css_sheet_parse(const char *s, size_t n,
                                           const CTUI_WM_CSS_MEDIA *media);
/* the same for a user's sheet shown on the page at url: its
 * @-moz-document / @document blocks kept where they hold for url (below);
 * a page's own sheets (sheet_parse()) leave them out, as Firefox does */
CTUI_WM_CSS_SHEET *ctui_wm_css_sheet_parse_doc(const char *s, size_t n,
                                               const CTUI_WM_CSS_MEDIA *media,
                                               const char *url);
/* 1 if @-moz-document's condition s[0..n) (after the name, before the
 * '{') holds for url: one of its url("whole URL"), url-prefix("start"),
 * domain("host or a parent of it"), regexp("a JavaScript regexp the whole
 * URL matches": what POSIX ERE can't say never matches), comma separated;
 * NULL url: 0 (css_doc.c) */
int ctui_wm_css_document_match(const char *s, size_t n, const char *url);
void ctui_wm_css_sheet_free(CTUI_WM_CSS_SHEET *sh);
/* 1 if a media query list (<style media>'s, @media's, matchMedia()'s)
 * holds for m */
int ctui_wm_css_media_match(const char *s, size_t n,
                            const CTUI_WM_CSS_MEDIA *m);
/* its rules (a selector list counts once per selector) */
int ctui_wm_css_sheet_rules(const CTUI_WM_CSS_SHEET *sh);

/* --- computed styles: what the terminal honours (notes/web-subset.md,
 * "has to be honoured" and "cheap and visible") --- */

enum {
  CTUI_WM_CSS_INLINE = 0, /* inline, inline-block, inline-flex, ... */
  CTUI_WM_CSS_BLOCK,      /* block, flex, grid, table, flow-root, ... */
  CTUI_WM_CSS_LIST_ITEM,
  CTUI_WM_CSS_TABLE_PART, /* table-row, table-cell, ...: the tag decides */
  CTUI_WM_CSS_CONTENTS,   /* no box of its own, only its children */
  CTUI_WM_CSS_NONE,
};

enum { /* white-space */
       CTUI_WM_CSS_WS_NORMAL = 0,
       CTUI_WM_CSS_WS_NOWRAP,
       CTUI_WM_CSS_WS_PRE, /* pre, pre-wrap, break-spaces: kept as written */
       CTUI_WM_CSS_WS_PRE_LINE,
};

enum { /* text-transform */
       CTUI_WM_CSS_TT_NONE = 0,
       CTUI_WM_CSS_TT_UPPER,
       CTUI_WM_CSS_TT_LOWER,
       CTUI_WM_CSS_TT_CAPITALIZE,
};

enum { /* list-style-type */
       CTUI_WM_CSS_LIST_DISC = 0,
       CTUI_WM_CSS_LIST_NONE,
       CTUI_WM_CSS_LIST_CIRCLE,
       CTUI_WM_CSS_LIST_SQUARE,
       CTUI_WM_CSS_LIST_DECIMAL,
       CTUI_WM_CSS_LIST_LOWER_ALPHA,
       CTUI_WM_CSS_LIST_UPPER_ALPHA,
       CTUI_WM_CSS_LIST_LOWER_ROMAN,
       CTUI_WM_CSS_LIST_UPPER_ROMAN,
};

enum { /* text-align */
       CTUI_WM_CSS_ALIGN_START = 0,
       CTUI_WM_CSS_ALIGN_CENTER,
       CTUI_WM_CSS_ALIGN_END,
};

/* what an author's colour says once the page is drawn in the terminal's
 * own colours (notes/web-subset.md: close to the system theme): nothing,
 * fainter than the page's text, or a hue the theme has a colour for */
enum {
  CTUI_WM_CSS_HUE_NONE = 0,
  CTUI_WM_CSS_HUE_DIM,
  CTUI_WM_CSS_HUE_RED,
  CTUI_WM_CSS_HUE_YELLOW, /* orange too */
  CTUI_WM_CSS_HUE_GREEN,
  CTUI_WM_CSS_HUE_CYAN,
  CTUI_WM_CSS_HUE_BLUE,
  CTUI_WM_CSS_HUE_MAGENTA, /* purple too */
};

/* text-decoration: blink, in CTUI_WM_CSS_STYLE.attr beside CTUI_ATTR_*
 * (a bit ctui doesn't use in this byte) */
#define CTUI_WM_CSS_ATTR_BLINK 0x80
/* the underline's style (text-decoration-style: CTUI_UL_*) and the hue
 * of its colour (text-decoration-color: CTUI_WM_CSS_HUE_*, 0 the text's)
 * in attr's high byte */
#define CTUI_WM_CSS_UL_SHIFT 8
#define CTUI_WM_CSS_UL_HUE_SHIFT 11
#define CTUI_WM_CSS_UL_STYLE(a) (((unsigned)(a) >> CTUI_WM_CSS_UL_SHIFT) & 7u)
#define CTUI_WM_CSS_UL_HUE(a)                                                  \
  (((unsigned)(a) >> CTUI_WM_CSS_UL_HUE_SHIFT) & 15u)

typedef struct {
  uint8_t display; /* CTUI_WM_CSS_* above */
  /* inline-block, -flex, -grid, -table: an inline box of its own (laid
   * out as a block where it's one of a row of them: the cascade makes
   * those a wrapping row) */
  uint8_t atomic;
  uint8_t gone; /* not shown at all: display none, or hidden the ways
                 * pages hide things from sight but not from screen
                 * readers (off-screen, clipped to nothing, 1 px or no
                 * height with overflow hidden), opacity 0 */
  /* gone, but a page's rule needing :hover / :focus(-within) shows it:
   * a menu that drops down from its parent (a CSS-only one) */
  uint8_t dropdown;
  uint8_t hidden;    /* visibility: hidden / collapse (inherited) */
  uint8_t ws;        /* white-space (inherited) */
  uint8_t transform; /* text-transform (inherited) */
  uint8_t list;      /* list-style-type (inherited) */
  uint16_t attr;     /* CTUI_ATTR_* from font-weight, -style, -size,
                      * text-decoration (inherited), and
                      * CTUI_WM_CSS_ATTR_BLINK; the underline's style and
                      * hue above (CTUI_WM_CSS_UL_*) */
  uint8_t mono;      /* font-family ends in monospace (inherited) */
  uint8_t align;     /* text-align: CTUI_WM_CSS_ALIGN_* (inherited) */
  float size;        /* font-size in px (inherited; the root's 16); text
                      * under half a px isn't shown */
  uint32_t color;    /* color as 0xRRGGBB (inherited; black at the root) */
  /* the paper behind it: the nearest background-color, those over it
   * blended in (0xRRGGBB; white at the root) */
  uint32_t bg;
  /* what its colour says (CTUI_WM_CSS_HUE_*), the page's own ink -- the
   * colour most of its text has, code aside -- saying nothing */
  uint8_t hue;
  /* what its background (bg) says against the page's own paper -- the
   * one most of its text is on: CTUI_WM_CSS_PANEL_* (NONE: that paper) */
  uint8_t panel;
  /* ::before / ::after's content as text, offsets into the styles' text
   * (0 = none) */
  uint32_t before, after;
  /* a list item's ::marker: its content (an offset like before's, 0 =
   * the list's own marker), none at all (content: none, display: none),
   * its colour (0x1000000 | 0xRRGGBB, 0 unsaid) and what that says
   * (CTUI_WM_CSS_HUE_*) */
  uint32_t marker;
  uint8_t marker_none;
  uint8_t marker_hue;
  uint32_t marker_rgb;
  /* text-decoration-color (0x1000000 | 0xRRGGBB, 0 unsaid: the text's;
   * inherited with the decoration) */
  uint32_t deco_rgb;
} CTUI_WM_CSS_STYLE;

/* a background as the look can paint it (where controls are drawn, n4):
 * the page's paper again (inside a panel of another kind), a light grey,
 * a grey (95's face), or a hue's pale tint */
enum {
  CTUI_WM_CSS_PANEL_NONE = 0,
  CTUI_WM_CSS_PANEL_PAPER,
  CTUI_WM_CSS_PANEL_LIGHT,
  CTUI_WM_CSS_PANEL_FACE,
  CTUI_WM_CSS_PANEL_RED, /* then a tint per CTUI_WM_CSS_HUE_RED.. */
  CTUI_WM_CSS_PANEL_YELLOW,
  CTUI_WM_CSS_PANEL_GREEN,
  CTUI_WM_CSS_PANEL_CYAN,
  CTUI_WM_CSS_PANEL_BLUE,
  CTUI_WM_CSS_PANEL_MAGENTA,
  CTUI_WM_CSS_PANELS
};

/* --- the box (w2): only what the page's CSS sets (HTML's own look sets
 * none of it, so markup draws an unstyled page as before), quantised to
 * the terminal: 8 px a column, 16 px a line, under ~3/4 of one nothing
 * --- */

enum { /* a box's sides, in CSS's order */
       CTUI_WM_CSS_TOP = 0,
       CTUI_WM_CSS_RIGHT,
       CTUI_WM_CSS_BOTTOM,
       CTUI_WM_CSS_LEFT,
};

enum { /* border-style (none and hidden are 0: no border) */
       CTUI_WM_CSS_BORDER_SOLID = 1,
       CTUI_WM_CSS_BORDER_DOUBLE,
       CTUI_WM_CSS_BORDER_DASHED,
       CTUI_WM_CSS_BORDER_DOTTED,
       CTUI_WM_CSS_BORDER_GROOVE,
       CTUI_WM_CSS_BORDER_RIDGE,
       CTUI_WM_CSS_BORDER_INSET,
       CTUI_WM_CSS_BORDER_OUTSET,
};

enum { /* how a container lays out its children */
       CTUI_WM_CSS_FLOW = 0,
       CTUI_WM_CSS_FLEX_ROW,    /* display: flex, a row: side by side */
       CTUI_WM_CSS_FLEX_COLUMN, /* flex in a column, grid: stacked, each
                                 * child a block of its own */
       CTUI_WM_CSS_GRID_FLOW,   /* display: grid with columns (box.grid):
                                 * its children placed in them, row by row */
};

enum { /* justify-content */
       CTUI_WM_CSS_JUSTIFY_START = 0,
       CTUI_WM_CSS_JUSTIFY_CENTER,
       CTUI_WM_CSS_JUSTIFY_END,
       CTUI_WM_CSS_JUSTIFY_BETWEEN,
       CTUI_WM_CSS_JUSTIFY_AROUND, /* space-around, space-evenly */
};

enum { /* align-items: start for stretch, baseline, normal too */
       CTUI_WM_CSS_ITEMS_START = 0,
       CTUI_WM_CSS_ITEMS_CENTER,
       CTUI_WM_CSS_ITEMS_END,
};

enum { /* float's side (inline-start / -end as left / right), clear's bits */
       CTUI_WM_CSS_FLOAT_LEFT = 1,
       CTUI_WM_CSS_FLOAT_RIGHT = 2,
};

enum { /* vertical-align (0: not said, inherit) */
       CTUI_WM_CSS_VALIGN_BASELINE = 1, /* baseline, sub, super, a length */
       CTUI_WM_CSS_VALIGN_TOP,          /* top, text-top */
       CTUI_WM_CSS_VALIGN_MIDDLE,
       CTUI_WM_CSS_VALIGN_BOTTOM, /* bottom, text-bottom */
};

enum {                           /* object-fit: how a picture fills its box */
       CTUI_WM_CSS_FIT_FILL = 0, /* stretched to it */
       CTUI_WM_CSS_FIT_CONTAIN,  /* all of it, its shape kept, room round it */
       CTUI_WM_CSS_FIT_COVER,    /* all the box, its shape kept, cut */
       CTUI_WM_CSS_FIT_NONE,     /* its own size, cut */
       CTUI_WM_CSS_FIT_SCALE_DOWN, /* contain, but never made bigger */
};

enum {                              /* a grid track's end (CTUI_WM_CSS_TRACK) */
       CTUI_WM_CSS_TRACK_CELLS = 0, /* columns */
       CTUI_WM_CSS_TRACK_PCT,       /* a percentage of the grid's width */
       CTUI_WM_CSS_TRACK_FR,   /* a share of the room left, in hundredths */
       CTUI_WM_CSS_TRACK_AUTO, /* its content's: lo its widest word, hi
                                * all of it on one line */
       CTUI_WM_CSS_TRACK_MIN,  /* hi only: min-content (its widest word) */
};

/* one column of a grid (grid-template-columns): the least it takes and
 * the most it grows to -- 200px is 25 and 25 columns, 1fr auto and a
 * share, minmax(0, 1fr) 0 and a share */
typedef struct {
  int16_t lo, hi;
  int16_t lo_off, hi_off;   /* a percentage's columns more (a calc()) */
  uint8_t lo_kind, hi_kind; /* CTUI_WM_CSS_TRACK_* */
} CTUI_WM_CSS_TRACK;

#define CTUI_WM_CSS_TRACKS 16
#define CTUI_WM_CSS_GRID_LINES 32

/* a grid's named line: the name's hash (ctui_wm_css_name_hash()), the line
 * (1 the first), and what it is -- 0 a line named so, 1 a NAME-start (a
 * line [content-start], or an area's from grid-template-areas: name is
 * NAME's hash), 2 a NAME-end; row: between rows, not columns */
typedef struct {
  uint32_t name;
  uint8_t line, kind, row;
} CTUI_WM_CSS_GRID_LINE;

/* a grid's columns (CTUI_WM_CSS_STYLES.grids, a box's grid) */
typedef struct {
  CTUI_WM_CSS_TRACK t[CTUI_WM_CSS_TRACKS];
  uint8_t n;    /* tracks (a repeat() spelled out) */
  uint8_t fill; /* 1 repeat(auto-fill, ...), 2 auto-fit: t[0..n) as many
                 * times as fit (auto-fit: no more than there are items) */
  /* the rows said (grid-template-rows, the areas' strings): only their
   * count and names -- a row is as high as what it holds */
  uint8_t nrows;
  CTUI_WM_CSS_GRID_LINE lines[CTUI_WM_CSS_GRID_LINES]; /* its named ones */
  uint8_t nlines;
} CTUI_WM_CSS_GRID;

/* a grid line's or area's name as kept (FNV-1a; never 0) */
uint32_t ctui_wm_css_name_hash(const char *s);

/* a width: cells, or a percentage of the containing block's and off
 * cells more (calc(100% - 2rem): 100, -4); -1 none */
typedef struct {
  int16_t v, off;
  uint8_t pct;
} CTUI_WM_CSS_SIZE;

typedef struct {
  /* columns left and right, lines top and bottom; margins may be
   * negative (pulled out: taken as 0) */
  int16_t pad[4], margin[4];
  uint8_t border[4];       /* a line drawn on that side (a style but none and
                            * hidden, a width over 0) */
  uint8_t border_style[4]; /* its CTUI_WM_CSS_BORDER_* (0 none) */
  uint8_t border_px[4];    /* its width in px (up to 255) */
  uint8_t collapse;        /* a table's border-collapse: collapse */
  uint8_t round;           /* border-radius: rounded corners */
  uint8_t auto_margin;     /* margin: auto, a bit per side (1 << side) */
  uint8_t left_set;        /* padding-left or margin-left set, to anything */
  uint8_t floated;         /* float: CTUI_WM_CSS_FLOAT_LEFT / _RIGHT, 0 none */
  uint8_t clear;           /* clear: CTUI_WM_CSS_FLOAT_* bits (both: both) */
  uint8_t contains;        /* the floats in it end with it: overflow other
                            * than visible, display: flow-root, a clearfix
                            * (an ::after with clear) */
  uint8_t valign;          /* vertical-align: CTUI_WM_CSS_VALIGN_*, 0 unset */
  uint8_t fit;             /* object-fit: CTUI_WM_CSS_FIT_* (a picture's) */
  uint8_t outline;         /* its border is its outline (it has none) */
  uint8_t icon;            /* a background image: its padding holds a picture
                            * (an external link's arrow), not a gap */
  /* the vertical sides in px (0-999, negative margins 0): margin top,
   * bottom, padding top, bottom; vset a bit for a margin set (1 top, 2
   * bottom), to anything */
  int16_t vpx[4];
  uint8_t vset;
  uint8_t shadow;      /* box-shadow: 1 an outer one (raised), 2 inset */
  uint8_t border_hue;  /* what border-color says (CTUI_WM_CSS_HUE_RED..,
                        * 0 nothing: a grey, none given) */
  uint32_t border_rgb; /* the colour given (0xRRGGBB | 1 << 24; 0 none) */
  /* each side's colour as border_rgb, and what it says as border_hue */
  uint32_t side_rgb[4];
  uint8_t side_hue[4];
  CTUI_WM_CSS_SIZE width, min_width, max_width, basis;
  int16_t hpx;        /* height in px (a picture's size), -1 none or auto */
  uint8_t flow;       /* CTUI_WM_CSS_FLOW / FLEX_* */
  uint8_t reverse;    /* row-reverse, column-reverse */
  uint8_t wrap;       /* flex-wrap: wrap */
  uint8_t justify;    /* CTUI_WM_CSS_JUSTIFY_* */
  uint8_t align;      /* CTUI_WM_CSS_ITEMS_* */
  int16_t gap[2];     /* row gap (lines), column gap (columns) */
  float grow, shrink; /* as a flex item (0 and 1 unset) */
  int16_t order;      /* as a flex item (a grid item too) */
  uint16_t grid;      /* flow CTUI_WM_CSS_GRID_FLOW: its columns, index + 1 in
                       * the styles' grids (0 none) */
  /* as a grid item: the lines it starts and ends at (grid-column; 1 the
   * first, -1 the last, 0 auto) and the columns it spans (0: 1) */
  int8_t col_start, col_end;
  uint8_t col_span;
  /* the same by name (grid-column: content, grid-area: main): the start
   * line's and the end line's name hashes (0 none) -- a line named so, or
   * an area's NAME-start / NAME-end */
  uint32_t col_name[2];
  /* and between rows (grid-row, grid-area's first and third) */
  int8_t row_start, row_end;
  uint8_t row_span;
  uint32_t row_name[2];
} CTUI_WM_CSS_BOX;

typedef struct {
  CTUI_WM_CSS_STYLE *el; /* per node of the tree (text nodes: their
                          * parent's) */
  CTUI_WM_CSS_BOX *box;  /* per node (text nodes: none) */
  int n;
  CTUI_BUF text; /* generated contents, NUL after each; offset 0 = "" */
  CTUI_WM_CSS_GRID *grids; /* the grids' columns (a box's grid - 1) */
  int ngrids;
  int targets; /* a rule asks for :target (a new fragment restyles) */
  /* per node (NULL: no rule needs :hover / :focus), CTUI_WM_CSS_LIVE_*:
   * its hover (focus) coming or going can change what a rule matches --
   * one of the rule's compounds with the pseudo-class (inside :is(),
   * :has(), ... too) matches it; live_all: any element's can (there was
   * no memory to say which) */
  uint8_t *live;
  int live_all;
} CTUI_WM_CSS_STYLES;

enum {
  CTUI_WM_CSS_LIVE_HOVER = 1,
  CTUI_WM_CSS_LIVE_FOCUS = 2,
};

/* the tree's computed styles from the user agent's sheet (HTML's own
 * look: display, bold, italic, ... per element), sheets (the page's, in
 * order) and each element's style attribute: 0, or -1 without memory
 * (out empty) */
int ctui_wm_css_cascade(const CTUI_WM_DOM *d, CTUI_WM_CSS_SHEET *const *sheets,
                        int nsheets, const CTUI_WM_CSS_MEDIA *media,
                        CTUI_WM_CSS_STYLES *out);
void ctui_wm_css_styles_free(CTUI_WM_CSS_STYLES *st);
/* why node (an element) looks as it does, as text appended to out: its
 * style attribute, the rules of sheets matching it from the strongest
 * down (selector, where the sheet came from, its declarations; those
 * that need :hover / :focus marked "on hover"), then
 * what was computed (display, colours, font, margins and padding); 0,
 * -1 for a node that isn't an element or without memory */
int ctui_wm_css_explain(const CTUI_WM_DOM *d, CTUI_WM_CSS_SHEET *const *sheets,
                        int nsheets, const CTUI_WM_CSS_MEDIA *media, int node,
                        CTUI_BUF *out);

/* --- colours (color.c) --- */

/* a CSS colour in v -- a name, #rgb[a] / #rrggbb[aa], rgb[a](), hsl[a](),
 * hwb(), oklab(), oklch(), light-dark() (by dark), transparent,
 * currentcolor (cur), Canvas / CanvasText; HTML's hex without '#' too
 * (bgcolor="FFFFFF") -- into *rgb (0xRRGGBB) and *alpha (0-255): 1, or 0
 * if v isn't one read. any: the first colour among other words (the
 * background shorthand's, a gradient's first), else v has to start with
 * it. */
int ctui_wm_css_color(const char *v, int any, uint32_t cur, int dark,
                      uint32_t *rgb, int *alpha);
/* over (alpha 0-255) blended onto under */
uint32_t ctui_wm_css_blend(uint32_t over, int alpha, uint32_t under);
/* what text in rgb on the paper bg says, body being the page's own text
 * colour (that one says nothing): a grey fainter than body's on bg is
 * CTUI_WM_CSS_HUE_DIM, another grey nothing, a colour its hue */
int ctui_wm_css_hue(uint32_t rgb, uint32_t bg, uint32_t body);
/* what a background rgb says on the page's paper: CTUI_WM_CSS_PANEL_NONE
 * (about the paper), LIGHT (a grey near it), FACE (a grey further off,
 * dark ones too), or a hue's tint (a colour, pale ones too) */
int ctui_wm_css_panel(uint32_t rgb, uint32_t paper);

/* the page's own sheet: every <style> in d (media="..." honoured) as one;
 * NULL if it has none (or without memory) */
CTUI_WM_CSS_SHEET *ctui_wm_css_page_sheet(const CTUI_WM_DOM *d,
                                          const CTUI_WM_CSS_MEDIA *media);

/* the sheets a page links to (<link rel=stylesheet href>) and those they
 * @import, by href as written: its text (len bytes, need not be
 * NUL-terminated), or NULL when there's none (not fetched yet, failed):
 * left out. from: the URL of the sheet href is in, as *url gave it (NULL:
 * the page's own); *url: where this sheet is, for its own imports (may stay
 * NULL; both must last until ctui_wm_css_page_sheets() returns) */
typedef struct {
  const char *(*get)(void *ctx, const char *from, const char *href, size_t *len,
                     const char **url);
  void *ctx;
  /* the user's sheet for the tree d (element hiding: rules with
   * display: none !important), after the page's -- the user's origin,
   * its !important over theirs --: its text (len bytes; lasting until
   * ctui_wm_css_page_sheets() returns), NULL none. NULL: no such sheet */
  const char *(*hide)(void *ctx, const CTUI_WM_DOM *d, size_t *len);
  /* the user's own sheets, i from 0: the text (len bytes; lasting until
   * ctui_wm_css_page_sheets() returns), the name F12's Styles gives it in
   * *name, the page's address its @-moz-document is judged on in *page;
   * NULL past the last. After the page's sheets as the page's own origin
   * (Stylus's way), before hide's. NULL: none */
  const char *(*user)(void *ctx, int i, size_t *len, const char **name,
                      const char **page);
} CTUI_WM_CSS_LINKED;

/* the page's sheets in its order: its <style>s (those in a row as one) and
 * the sheets it links to (through linked; NULL = none), each after the
 * sheets it @imports (whose media and supports() hold; 8 deep, 64 a page,
 * a cycle cut), media="..." honoured, rel="alternate stylesheet" and disabled
 * ones not. Their count into *out (malloc'd; NULL when none), -1 without memory
 */
int ctui_wm_css_page_sheets(const CTUI_WM_DOM *d,
                            const CTUI_WM_CSS_MEDIA *media,
                            const CTUI_WM_CSS_LINKED *linked,
                            CTUI_WM_CSS_SHEET ***out);
/* sheets[0..n) and the array freed */
void ctui_wm_css_sheets_free(CTUI_WM_CSS_SHEET **sheets, int n);

#endif
