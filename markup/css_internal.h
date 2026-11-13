#ifndef CTUI_WM_CSS_INTERNAL_H
#define CTUI_WM_CSS_INTERNAL_H

/* What css.c (the tokenizer, stylesheets), select.c (selectors) and
 * cascade.c (computed styles) share: tokens and the compiled selector. */

#include "markup/css.h"

#include <stddef.h>
#include <stdint.h>

/* --- css.c: tokens (css-syntax-3's, leniently) --- */

enum {
  CSS_EOF = 0,
  CSS_WS,
  CSS_IDENT,
  CSS_FUNCTION, /* v: its name, the '(' taken */
  CSS_AT,       /* v: the name after '@' */
  CSS_HASH,     /* v: after '#'; id: an identifier (an #id selector) */
  CSS_STRING,
  CSS_URL, /* url(unquoted) */
  CSS_NUMBER,
  CSS_PERCENT,
  CSS_DIMENSION, /* num + unit */
  CSS_COLON,
  CSS_SEMI,
  CSS_COMMA,
  CSS_LBRACK,
  CSS_RBRACK,
  CSS_LPAREN,
  CSS_RPAREN,
  CSS_LBRACE,
  CSS_RBRACE,
  CSS_DELIM, /* delim: the character */
  CSS_CDO,   /* <!-- and --> */
};

typedef struct {
  int type;
  char v[512]; /* an ident/function/at/hash/string/url's value, escapes
                * decoded (cut at 511 bytes) */
  char unit[16];
  double num;
  int integer; /* a number without '.' or 'e' */
  int id;      /* a hash that's an identifier */
  char delim;
  size_t start, end; /* in the text */
} CSS_TOK;

typedef struct {
  const char *s;
  size_t n, at;
} CSS_LEX;

/* the next token from lx (comments skipped): its type */
int ctui_wm_css_lex(CSS_LEX *lx, CSS_TOK *t);
/* the next token's type without taking it (t filled anyway) */
int ctui_wm_css_peek(CSS_LEX *lx, CSS_TOK *t);
/* white space taken */
void ctui_wm_css_skip_ws(CSS_LEX *lx);
/* after an opening '(' / '[' / '{' (or a function's): everything up to
 * and with its closing one taken, nested blocks and all */
void ctui_wm_css_skip_block(CSS_LEX *lx, int close);

/* --- select.c: a compiled selector list --- */

enum {
  SEL_ID,
  SEL_CLASS,
  SEL_ATTR,   /* op: SEL_OP_* */
  SEL_PSEUDO, /* pc: PC_* */
};

enum {
  SEL_OP_HAS, /* [x] */
  SEL_OP_EQ,
  SEL_OP_WORD,   /* ~= */
  SEL_OP_DASH,   /* |= */
  SEL_OP_PREFIX, /* ^= */
  SEL_OP_SUFFIX, /* $= */
  SEL_OP_SUB,    /* *= */
};

/* combinators: to the compound on the left */
enum { COMB_NONE, COMB_DESC, COMB_CHILD, COMB_NEXT, COMB_LATER };

/* pseudo-elements a rule can be for */
enum { PE_NONE, PE_BEFORE, PE_AFTER, PE_MARKER, PE_OTHER };

typedef struct {
  uint8_t kind, op, icase;
  int pc;               /* SEL_PSEUDO: which */
  char *name;           /* id, class, attribute name (lower case) */
  char *value;          /* attribute value; :contains / :lang's text */
  int a, b;             /* nth-*: an+b */
  CTUI_WM_CSS_SEL *sub; /* :not/:is/:where/:has, nth-child's "of S" */
} SEL_SIMPLE;

typedef struct {
  char *tag; /* lower case; NULL = any */
  SEL_SIMPLE *s;
  int ns;
  uint8_t comb; /* how the compound to its left relates (COMB_*) */
} SEL_COMPOUND;

typedef struct {
  SEL_COMPOUND *c; /* c[0] the rightmost (the subject) */
  int nc;
  uint32_t spec; /* specificity: ids << 20 | classes << 10 | types */
  uint8_t pe;    /* PE_* */
  uint8_t rel;   /* a relative selector's (:has) leading combinator */
} SEL_COMPLEX;

struct CTUI_WM_CSS_SEL {
  SEL_COMPLEX *x;
  int n;
};

/* one complex selector of a list, matched on node: 1 if it does */
int ctui_wm_css_complex_match(const SEL_COMPLEX *x, const CTUI_WM_DOM *d,
                              int node);
/* the same with :hover / :focus / :focus-within matching everything
 * (otherwise never) */
int ctui_wm_css_complex_match_hover(const SEL_COMPLEX *x, const CTUI_WM_DOM *d,
                                    int node);
/* the same with them matching nowhere (the DOM's hover and focus left
 * out) */
int ctui_wm_css_complex_match_still(const SEL_COMPLEX *x, const CTUI_WM_DOM *d,
                                    int node);
/* x needs one of them somewhere (in :is(), :not(), ... too) */
int ctui_wm_css_complex_hover(const SEL_COMPLEX *x);
/* which of x's compounds with :hover (CTUI_WM_CSS_LIVE_HOVER) or :focus /
 * :focus-within (_FOCUS) node matches (inside :is(), :has(), ... too;
 * the simple selectors needing them left out): the elements whose hover
 * or focus coming or going can change what x matches (css.h's live) */
int ctui_wm_css_complex_live(const SEL_COMPLEX *x, const CTUI_WM_DOM *d,
                             int node);
/* x needs :target or :target-within somewhere */
int ctui_wm_css_complex_target(const SEL_COMPLEX *x);
/* x written out as a selector ("ul.nav > li:nth-child(2n+1)"), appended
 * to b */
void ctui_wm_css_complex_text(const SEL_COMPLEX *x, CTUI_BUF *b);
/* a selector list parsed from lx up to (not with) a token of type stop
 * (CSS_EOF, CSS_LBRACE, CSS_RPAREN); relative: :has()'s, each may start
 * with a combinator. NULL with err filled on a mistake */
CTUI_WM_CSS_SEL *ctui_wm_css_sel_read(CSS_LEX *lx, int stop, int relative,
                                      int depth, char *err, size_t cap);

/* --- css.c: stylesheets --- */

/* the properties we read (the rest are dropped when parsed) */
enum {
  P_DISPLAY,
  P_VISIBILITY,
  P_WHITE_SPACE,
  P_TEXT_TRANSFORM,
  P_FONT_WEIGHT,
  P_FONT_STYLE,
  P_FONT_SIZE,
  P_FONT,
  P_FONT_FAMILY,
  P_TEXT_DECORATION,
  P_TEXT_DECORATION_LINE,
  P_TEXT_DECORATION_STYLE,
  P_TEXT_DECORATION_COLOR,
  P_CONTENT,
  P_LIST_STYLE,
  P_LIST_STYLE_TYPE,
  P_POSITION,
  P_LEFT,
  P_TOP,
  P_RIGHT,
  P_CLIP,
  P_CLIP_PATH,
  P_WIDTH,
  P_HEIGHT,
  P_MAX_HEIGHT,
  P_OVERFLOW,
  P_OPACITY,
  P_TEXT_INDENT,
  P_TEXT_ALIGN,
  P_QUOTES,
  P_COLOR,
  P_BACKGROUND_COLOR,
  P_BACKGROUND,
  P_BACKGROUND_IMAGE,
  P_COUNTER_RESET,
  P_COUNTER_INCREMENT,
  P_COUNTER_SET,
  /* the box (box.c): sides in CSS's order, top right bottom left */
  P_PADDING,
  P_PADDING_TOP,
  P_PADDING_RIGHT,
  P_PADDING_BOTTOM,
  P_PADDING_LEFT,
  P_PADDING_INLINE,
  P_PADDING_INLINE_START,
  P_PADDING_INLINE_END,
  P_MARGIN,
  P_MARGIN_TOP,
  P_MARGIN_RIGHT,
  P_MARGIN_BOTTOM,
  P_MARGIN_LEFT,
  P_MARGIN_INLINE,
  P_MARGIN_INLINE_START,
  P_MARGIN_INLINE_END,
  P_BORDER,
  P_BORDER_TOP,
  P_BORDER_RIGHT,
  P_BORDER_BOTTOM,
  P_BORDER_LEFT,
  P_BORDER_WIDTH,
  P_BORDER_STYLE,
  P_BORDER_RADIUS,
  P_BORDER_COLLAPSE,
  P_BORDER_COLOR,
  P_BOX_SHADOW,
  P_MIN_WIDTH,
  P_MAX_WIDTH,
  P_FLEX_DIRECTION,
  P_FLEX_WRAP,
  P_FLEX_FLOW,
  P_FLEX,
  P_FLEX_GROW,
  P_FLEX_SHRINK,
  P_FLEX_BASIS,
  P_GAP,
  P_ROW_GAP,
  P_COLUMN_GAP,
  P_JUSTIFY_CONTENT,
  P_ALIGN_ITEMS,
  P_ORDER,
  P_FLOAT,
  P_CLEAR,
  P_VERTICAL_ALIGN,
  P_OBJECT_FIT,
  P_OUTLINE,
  P_OUTLINE_STYLE,
  P_OUTLINE_WIDTH,
  P_OUTLINE_COLOR,
  P_GRID_TEMPLATE_COLUMNS,
  P_GRID_TEMPLATE_AREAS,
  P_GRID_TEMPLATE,
  P_GRID,
  P_GRID_COLUMN,
  P_GRID_COLUMN_START,
  P_GRID_COLUMN_END,
  P_GRID_AREA,
  P_GRID_TEMPLATE_ROWS,
  P_GRID_ROW,
  P_GRID_ROW_START,
  P_GRID_ROW_END,
  P_CUSTOM, /* --name: a custom property, for var() */
  P_COUNT
};

typedef struct {
  uint16_t prop;
  uint8_t important;
  uint32_t name;  /* a custom property's name, in the pool */
  uint32_t value; /* as written (trimmed, !important gone), in the pool */
} CSS_DECL;

typedef struct {
  const SEL_COMPLEX *x;
  uint32_t order; /* where it is in the sheet */
  uint32_t decl, ndecl;
} CSS_RULE;

struct CTUI_WM_CSS_SHEET {
  CSS_RULE *rules;
  int nrules, rcap;
  CSS_DECL *decls;
  int ndecls, dcap;
  CTUI_WM_CSS_SEL **sels; /* the selector lists the rules point into */
  int nsels, scap;
  CTUI_BUF pool;     /* names and values, NUL after each */
  uint32_t *imports; /* the @imports that hold for media, their URLs as
                      * written (in the pool) */
  int nimports, icap;
  CTUI_WM_CSS_MEDIA media;
  char *where;  /* the URL it came from, NULL a page's <style>s */
  uint8_t user; /* the user's (CTUI_WM_CSS_LINKED's hide): after the
                   page's, its !important over the page's */
};

/* a property's name ("text-decoration"), "?" for none */
const char *ctui_wm_css_prop_name(int prop);

/* a declaration list (a block's inside, a style attribute) into sh's
 * decls: the first one's index (their count in *n) */
uint32_t ctui_wm_css_decls(CTUI_WM_CSS_SHEET *sh, const char *s, size_t len,
                           uint32_t *n);

/* --- box.c: the box's values --- */

/* a length token in px against the font size (em) and the viewport: 1 if
 * it's one we read */
int ctui_wm_css_length(const CSS_TOK *t, float font, const CTUI_WM_CSS_MEDIA *m,
                       float *out);

/* a calc()'s value: a length, px plus pct percent of what the property's
 * percentages are of; or a plain number (num, in px) */
typedef struct {
  double px, pct;
  int num;
} CSS_CALC;

/* calc() / min() / max() / clamp() named name, lx just past its '(': 1
 * with *out, its ')' taken (a percentage in min() / max() is compared as
 * one of the viewport's width); 0 for any other name or what isn't read */
int ctui_wm_css_calc(CSS_LEX *lx, const char *name, float font,
                     const CTUI_WM_CSS_MEDIA *m, CSS_CALC *out);
/* a value's first word as a length in px, a calc() of px only too: 1 if
 * read */
int ctui_wm_css_length_of(const char *s, float font, const CTUI_WM_CSS_MEDIA *m,
                          float *out);
/* the box from the words its properties won (v: P_COUNT values, NULL
 * unset; var() already substituted), font: the element's font size */
void ctui_wm_css_box(const char *const *v, float font,
                     const CTUI_WM_CSS_MEDIA *m, CTUI_WM_CSS_BOX *b);
/* a grid container's columns from the same words: 1 with g filled
 * (display grid or inline-grid, its columns said, more than one or an
 * auto-fill / auto-fit repeat), else 0 */
int ctui_wm_css_grid(const char *const *v, float font,
                     const CTUI_WM_CSS_MEDIA *m, CTUI_WM_CSS_GRID *g);
/* a grid item's place from the same words (grid-column, -start, -end,
 * grid-area): b's col_start, col_end, col_span, col_name */
void ctui_wm_css_grid_item(const char *const *v, CTUI_WM_CSS_BOX *b);
/* rows of inline boxes (inline-block, ...) that hold blocks or have a
 * width -- cards, a gallery's pictures with their captions -- as a
 * wrapping flex row of their parent's: the row by its text-align, the
 * boxes by their vertical-align, each one a block in it */
void ctui_wm_css_inline_rows(const CTUI_WM_DOM *d, CTUI_WM_CSS_STYLES *st);

/* --- content.c: generated content, CSS counters along the cascade's walk
 * --- */

typedef struct {
  char name[64];
  long v;
  int scope; /* the node whose subtree it covers */
} CSS_COUNTER;

typedef struct {
  CSS_COUNTER *c; /* in scope, outermost first */
  int n, cap;
} CSS_COUNTERS;

/* element e reached in document order: the counters out of its scope gone */
void ctui_wm_css_counters_enter(CSS_COUNTERS *k, const CTUI_WM_DOM *d, int e);
/* counter-reset, -increment, -set's values (NULL: not set) applied, new
 * instances covering scope's subtree */
void ctui_wm_css_counters_apply(CSS_COUNTERS *k, int scope, const char *reset,
                                const char *incr, const char *set);
/* counter(name, style) (sep NULL) or counters(name, sep, style) as text,
 * appended to out; style NULL: decimal */
void ctui_wm_css_counter_text(const CSS_COUNTERS *k, const char *name,
                              const char *sep, const char *style,
                              CTUI_BUF *out);
/* ::before / ::after's content value v as text into out (appended): 1 if
 * there is some. node: the element (attr()); quotes: its quotes value,
 * depth: quotes open around it; *opened: 1 if it opens a quote; k: the
 * counters in scope */
int ctui_wm_css_content(const char *v, const CTUI_WM_DOM *d, int node,
                        const char *quotes, int depth, int *opened,
                        const CSS_COUNTERS *k, CTUI_BUF *out);

#endif
