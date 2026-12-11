/* strncasecmp, strndup are POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/css_internal.h"
#include "markup/log.h"

#include "core/cell.h"
#include "json/buf.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* The cascade (css.h): each element's matching rules found through an
 * index on their rightmost compound (an id, a class, a tag, or any), put
 * in order -- the user agent's sheet, the page's by specificity and place,
 * the style attribute, the user's (a filter list's hiding), then the
 * !important ones (the user's last) -- and the last word on
 * each property kept; custom properties along the way for var(). Then
 * the few values the terminal honours computed from those words. */

/* HTML's own look, as far as the terminal cares */
static const char UA[] =
    "head, script, style, title, template, meta, link, base, noembed,"
    "noframes, param, rp, datalist, area, map, [hidden], dialog:not([open])"
    "{display: none}"
    "html, body, address, blockquote, center, dialog, div, figure,"
    "figcaption, footer, form, header, hr, legend, listing, main, p, "
    "plaintext, pre, search, xmp, article, aside, h1, h2, h3, h4, h5, h6,"
    "hgroup, nav, section, dir, dd, dl, dt, menu, ol, ul, fieldset, details,"
    "summary, optgroup, option, frameset, frame, marquee {display: block}"
    "li {display: list-item}"
    "table {display: table} caption {display: table-caption}"
    "thead, tbody, tfoot {display: table-row-group} tr {display: table-row}"
    "td, th {display: table-cell} col, colgroup {display: table-column}"
    "b, strong, th, h1, h2, h3, h4, h5, h6, dt, summary {font-weight: bold}"
    "i, em, cite, var, dfn, address {font-style: italic}"
    "u, ins {text-decoration: underline}"
    "abbr[title], acronym[title] {text-decoration: underline dotted}"
    "s, strike, del {text-decoration: line-through}"
    "blink {text-decoration: blink}"
    "small, sub, sup {font-size: smaller}"
    "big {font-size: larger}"
    "pre, xmp, listing, plaintext, textarea {white-space: pre}"
    "code, kbd, samp, tt, pre, xmp, listing, plaintext {font-family: "
    "monospace}"
    "ol {list-style-type: decimal}"
    "ul ul, ol ul, ul ol ul {list-style-type: circle}"
    "ul ul ul, ol ul ul {list-style-type: square}"
    "nobr {white-space: nowrap}"
    "details > summary::before {content: '▸ '}"
    "details[open] > summary::before {content: '▾ '}"
    "legend {font-weight: bold}"
    "center {text-align: center}"
    "q::before {content: open-quote} q::after {content: close-quote}";

#define MAX_VAR_DEPTH 8

/* a custom property set on an element: a chain to its parent's */
typedef struct VAR VAR;
struct VAR {
  const char *name, *value;
  VAR *next;
};

/* a rule in the index: which sheet's (0 = the user agent's) */
typedef struct {
  const CSS_RULE *r;
  const CMARKUP_CSS_SHEET *sh;
  uint8_t origin; /* 0 the user agent's, 1 the page's, 2 the user's */
  /* it needs :hover / :focus(-within): live, matched where the DOM has
   * them; or still, never matched there -- it shows what it matches
   * (dropdowns(): a menu that drops down, not text shoved aside under the
   * pointer) */
  uint8_t live, still;
  uint32_t seq; /* place across all sheets */
} IR;

static int shows(const IR *ir);

typedef struct {
  char *key; /* "#id", ".class", "tag", "*" */
  int *ir;
  int n, cap;
} BUCKET;

/* an absolute or fixed box with a width and a left (right): where it
 * starts and ends from that side, in columns */
typedef struct {
  uint8_t side; /* CMARKUP_CSS_FLOAT_*, 0 none */
  int16_t at, end;
} ASIDE;

typedef struct {
  const CMARKUP_DOM *d;
  const CMARKUP_CSS_MEDIA *media;
  IR *ir;
  int nir;
  BUCKET *b;
  int nb;           /* a power of two */
  VAR **vars;       /* per node: its chain */
  uint32_t *quotes; /* per node: its quotes' value in qtext (0: auto) */
  uint8_t *qdepth;  /* per node: quotes open around its children */
  CTUI_BUF qtext;
  VAR *pool;        /* every VAR, in blocks */
  int npool, cpool; /* in the current block */
  VAR **blocks;
  int nblocks;
  float base;       /* body's font size */
  CSS_COUNTERS cnt; /* in scope where the walk is */
  int failed;
  ASIDE *aside; /* per node: a placed box that may be a float (asides()) */
} CX;

static uint32_t hash(const char *s) {
  uint32_t h = 2166136261u;
  for (; *s; s++) {
    h = (h ^ (unsigned char)*s) * 16777619u;
  }
  return h;
}

static BUCKET *bucket(CX *c, const char *key, int make) {
  uint32_t i = hash(key) & (uint32_t)(c->nb - 1);
  for (;;) {
    BUCKET *b = &c->b[i];
    if (!b->key) {
      if (!make || !(b->key = strdup(key))) {
        return NULL;
      }
      return b;
    }
    if (!strcmp(b->key, key)) {
      return b;
    }
    i = (i + 1) & (uint32_t)(c->nb - 1);
  }
}

/* an attribute value's keys in the index (the filter lists' hiding:
 * hundreds of a[href^="https://ad.example/"]): "@NAME:" and the scheme
 * and host when v names them whole (a '/' after the host), "@NAME^" and
 * its first VALUE_KEY bytes when it's that long. A value starting with
 * another has the same keys as far as the other's go, so a rule keyed by
 * its [NAME^=v] or [NAME=v] is found from each element it can match.
 * How many keys (0-2) into k1, k2 */
#define VALUE_KEY 16
#define ATTR_KEYS 96 /* an element's attributes' keys looked up, at most */
static int value_keys(const char *name, const char *v, char *k1, char *k2,
                      size_t cap) {
  int n = 0;
  const char *h = !strncmp(v, "https://", 8)  ? v + 8
                  : !strncmp(v, "http://", 7) ? v + 7
                                              : NULL;
  const char *sl = h ? strchr(h, '/') : NULL;
  if (sl && sl > h &&
      snprintf(k1, cap, "@%s:%.*s", name, (int)(sl - v), v) < (int)cap) {
    n++;
  }
  if (strlen(v) >= VALUE_KEY &&
      snprintf(n ? k2 : k1, cap, "@%s^%.*s", name, VALUE_KEY, v) < (int)cap) {
    n++;
  }
  return n;
}

/* the rightmost compound's most telling part: an id, a class, an
 * attribute's value, a tag, an attribute's name, or none ("*") */
static void key_of(const SEL_COMPLEX *x, char *key, size_t cap) {
  const SEL_COMPOUND *c = &x->c[0];
  for (int i = 0; i < c->ns; i++) {
    if (c->s[i].kind == SEL_ID) {
      snprintf(key, cap, "#%s", c->s[i].name);
      return;
    }
  }
  for (int i = 0; i < c->ns; i++) {
    if (c->s[i].kind == SEL_CLASS) {
      snprintf(key, cap, ".%s", c->s[i].name);
      return;
    }
  }
  const SEL_SIMPLE *attr = NULL;
  for (int i = 0; i < c->ns; i++) {
    const SEL_SIMPLE *s = &c->s[i];
    if (s->kind != SEL_ATTR) {
      continue;
    }
    char k2[256];
    /* the narrower of its keys: the host's when it names one */
    if ((s->op == SEL_OP_PREFIX || s->op == SEL_OP_EQ) && !s->icase &&
        s->value && value_keys(s->name, s->value, key, k2, cap)) {
      return;
    }
    attr = attr ? attr : s;
  }
  if (c->tag) {
    snprintf(key, cap, "%s", c->tag);
  } else if (attr) {
    snprintf(key, cap, "[%s", attr->name);
  } else {
    snprintf(key, cap, "*");
  }
}

static int index_rules(CX *c, CMARKUP_CSS_SHEET *const *sheets, int nsheets) {
  int total = 0;
  for (int s = 0; s < nsheets; s++) {
    total += sheets[s] ? sheets[s]->nrules : 0;
  }
  c->ir = calloc((size_t)(total ? total : 1), sizeof *c->ir);
  c->nb = 64;
  while (c->nb < total * 2) {
    c->nb *= 2;
  }
  c->b = calloc((size_t)c->nb, sizeof *c->b);
  if (!c->ir || !c->b) {
    return -1;
  }
  uint32_t seq = 0;
  for (int s = 0; s < nsheets; s++) {
    const CMARKUP_CSS_SHEET *sh = sheets[s];
    for (int r = 0; sh && r < sh->nrules; r++) {
      if (sh->rules[r].x->nc == 0) {
        continue;
      }
      char key[256];
      key_of(sh->rules[r].x, key, sizeof key);
      BUCKET *b = bucket(c, key, 1);
      if (!b) {
        return -1;
      }
      if (b->n == b->cap) {
        int cap = b->cap ? b->cap * 2 : 4;
        int *x = realloc(b->ir, (size_t)cap * sizeof *x);
        if (!x) {
          return -1;
        }
        b->ir = x;
        b->cap = cap;
      }
      c->ir[c->nir] = (IR){.r = &sh->rules[r],
                           .sh = sh,
                           .origin = s == 0     ? 0
                                     : sh->user ? 2
                                                : 1,
                           .seq = seq + sh->rules[r].order};
      IR *ir = &c->ir[c->nir];
      /* (one with nothing the terminal honours changes nothing) */
      if (ir->r->ndecl && cmarkup_css_complex_hover(ir->r->x)) {
        ir->still = (uint8_t)shows(ir);
        ir->live = !ir->still;
      }
      b->ir[b->n++] = c->nir++;
    }
    seq += sh ? (uint32_t)sh->nrules + 1 : 0;
  }
  return 0;
}

static VAR *var_new(CX *c, const char *name, const char *value, VAR *next) {
  if (c->npool == c->cpool) {
    VAR **bl = realloc(c->blocks, (size_t)(c->nblocks + 1) * sizeof *bl);
    if (!bl) {
      return next;
    }
    c->blocks = bl;
    if (!(bl[c->nblocks] = malloc(256 * sizeof(VAR)))) {
      return next;
    }
    c->pool = bl[c->nblocks++];
    c->npool = 0;
    c->cpool = 256;
  }
  VAR *v = &c->pool[c->npool++];
  *v = (VAR){.name = name, .value = value, .next = next};
  return v;
}

static const char *var_get(const VAR *v, const char *name, size_t n) {
  for (; v; v = v->next) {
    if (strlen(v->name) == n && !memcmp(v->name, name, n)) {
      return v->value;
    }
  }
  return NULL;
}

/* s with its var()s filled in from vars, into out; 0, or -1 if one had
 * neither a value nor a fallback (the declaration is then invalid) */
static int subst(const char *s, const VAR *vars, CTUI_BUF *out, int depth) {
  if (depth > MAX_VAR_DEPTH) {
    return -1;
  }
  const char *p = s;
  while (*p) {
    const char *v = strstr(p, "var(");
    if (!v || (v > s && (isalnum((unsigned char)v[-1]) || v[-1] == '-'))) {
      if (!v) {
        ctui_buf_add(out, p, strlen(p));
        break;
      }
      ctui_buf_add(out, p, (size_t)(v - p) + 4);
      p = v + 4;
      continue;
    }
    ctui_buf_add(out, p, (size_t)(v - p));
    const char *a = v + 4;
    while (*a == ' ' || *a == '\t' || *a == '\n') {
      a++;
    }
    const char *e = a;
    while (*e && *e != ',' && *e != ')' && *e != ' ' && *e != '\t' &&
           *e != '\n') {
      e++;
    }
    /* its end: the matching ')' */
    const char *end = e;
    int depth2 = 1;
    const char *fb = NULL;
    for (; *end; end++) {
      if (*end == '(') {
        depth2++;
      } else if (*end == ')' && --depth2 == 0) {
        break;
      } else if (*end == ',' && depth2 == 1 && !fb) {
        fb = end + 1;
      }
    }
    const char *val = var_get(vars, a, (size_t)(e - a));
    if (val) {
      if (subst(val, vars, out, depth + 1) != 0) {
        return -1;
      }
    } else if (fb) {
      char *f = strndup(fb, (size_t)(end - fb));
      int r = f ? subst(f, vars, out, depth + 1) : -1;
      free(f);
      if (r != 0) {
        return -1;
      }
    } else {
      return -1;
    }
    p = *end ? end + 1 : end;
  }
  ctui_buf_add(out, "", 0);
  return 0;
}

/* --- values --- */

typedef struct {
  const char *win[P_COUNT]; /* the last word on each, NULL = none */
} WORDS;

/* the first token of value that isn't white space */
static int first(const char *value, CSS_TOK *t) {
  CSS_LEX lx = {.s = value, .n = strlen(value)};
  cmarkup_css_skip_ws(&lx);
  return cmarkup_css_lex(&lx, t);
}

static int kw(const char *value, const char *word) {
  CSS_TOK t;
  return first(value, &t) == CSS_IDENT && !strcasecmp(t.v, word);
}

/* display v's kind (CMARKUP_CSS_*), *atomic set for an inline box of
 * its own (inline-block, inline-flex, ...) */
static int display_of(const char *v, int parent, uint8_t *atomic) {
  CSS_LEX lx = {.s = v, .n = strlen(v)};
  CSS_TOK t;
  int outer = -1, inner = -1;
  while (cmarkup_css_lex(&lx, &t) != CSS_EOF) {
    if (t.type != CSS_IDENT) {
      continue;
    }
    const char *w = t.v;
    if (!strcasecmp(w, "none")) {
      return CMARKUP_CSS_NONE;
    }
    if (!strcasecmp(w, "contents")) {
      return CMARKUP_CSS_CONTENTS;
    }
    if (!strcasecmp(w, "inherit")) {
      return parent;
    }
    if (!strcasecmp(w, "initial") || !strcasecmp(w, "unset") ||
        !strcasecmp(w, "revert")) {
      return CMARKUP_CSS_INLINE;
    }
    if (!strcasecmp(w, "list-item")) {
      inner = CMARKUP_CSS_LIST_ITEM;
    } else if (!strncasecmp(w, "inline", 6) || !strcasecmp(w, "ruby")) {
      outer = CMARKUP_CSS_INLINE;
      *atomic = w[6] == '-';
    } else if (!strcasecmp(w, "block") || !strcasecmp(w, "flex") ||
               !strcasecmp(w, "grid") || !strcasecmp(w, "flow-root") ||
               !strcasecmp(w, "flow") || !strcasecmp(w, "table") ||
               !strcasecmp(w, "-webkit-box") || !strcasecmp(w, "-ms-flexbox")) {
      if (outer < 0) {
        outer = CMARKUP_CSS_BLOCK;
      }
    } else if (!strncasecmp(w, "table-", 6)) {
      inner = CMARKUP_CSS_TABLE_PART;
    }
  }
  if (outer == CMARKUP_CSS_INLINE) {
    return CMARKUP_CSS_INLINE;
  }
  if (inner >= 0) {
    return inner;
  }
  return outer >= 0 ? outer : parent;
}

/* a text-decoration-style word as ctui's underline style (CTUI_UL_*):
 * 1 when it is one */
static int deco_style(const char *w, unsigned *style) {
  static const struct {
    const char *name;
    unsigned style;
  } k[] = {{"solid", CTUI_UL_SINGLE},
           {"double", CTUI_UL_DOUBLE},
           {"wavy", CTUI_UL_CURLY},
           {"dotted", CTUI_UL_DOTTED},
           {"dashed", CTUI_UL_DASHED}};
  for (size_t i = 0; i < sizeof k / sizeof *k; i++) {
    if (!strcasecmp(w, k[i].name)) {
      *style = k[i].style;
      return 1;
    }
  }
  return 0;
}

static float font_size(const char *v, float parent,
                       const CMARKUP_CSS_MEDIA *m) {
  static const struct {
    const char *w;
    float px;
  } sizes[] = {{"xx-small", 9},  {"x-small", 10},  {"small", 13},
               {"medium", 16},   {"large", 18},    {"x-large", 24},
               {"xx-large", 32}, {"xxx-large", 48}};
  CSS_TOK t;
  int type = first(v, &t);
  if (type == CSS_IDENT) {
    for (size_t i = 0; i < sizeof sizes / sizeof *sizes; i++) {
      if (!strcasecmp(t.v, sizes[i].w)) {
        return sizes[i].px;
      }
    }
    if (!strcasecmp(t.v, "smaller")) {
      return parent / 1.2f;
    }
    if (!strcasecmp(t.v, "larger")) {
      return parent * 1.2f;
    }
    return parent;
  }
  if (type == CSS_PERCENT) {
    return (float)(t.num * parent / 100);
  }
  float px;
  return cmarkup_css_length(&t, parent, m, &px) ? px : parent;
}

/* the words for one target of an element (the element or a
 * pseudo-element) put into their cascade order and applied */
typedef struct {
  const IR *ir;
  uint32_t spec;
} MATCH;

static int by_order(const void *a, const void *b) {
  const MATCH *x = a, *y = b;
  if (x->ir->origin != y->ir->origin) {
    return x->ir->origin - y->ir->origin;
  }
  if (x->spec != y->spec) {
    return x->spec < y->spec ? -1 : 1;
  }
  return x->ir->seq < y->ir->seq ? -1 : x->ir->seq > y->ir->seq;
}

static void apply(CX *c, const CSS_DECL *dl, const CMARKUP_CSS_SHEET *sh,
                  WORDS *w, VAR **vars, int important) {
  if (dl->important != important) {
    return;
  }
  const char *v = sh->pool.s + dl->value;
  /* a shorthand sets its longhands: those before it lose */
  static const int longhands[][10] = {
      {P_LIST_STYLE, P_LIST_STYLE_TYPE, -1},
      {P_FONT, P_FONT_WEIGHT, P_FONT_STYLE, P_FONT_SIZE, P_FONT_FAMILY, -1},
      {P_TEXT_DECORATION, P_TEXT_DECORATION_LINE, P_TEXT_DECORATION_STYLE,
       P_TEXT_DECORATION_COLOR, -1},
      {P_BACKGROUND, P_BACKGROUND_COLOR, P_BACKGROUND_IMAGE, -1},
      {P_PADDING, P_PADDING_TOP, P_PADDING_RIGHT, P_PADDING_BOTTOM,
       P_PADDING_LEFT, P_PADDING_INLINE, P_PADDING_INLINE_START,
       P_PADDING_INLINE_END, -1},
      {P_MARGIN, P_MARGIN_TOP, P_MARGIN_RIGHT, P_MARGIN_BOTTOM, P_MARGIN_LEFT,
       P_MARGIN_INLINE, P_MARGIN_INLINE_START, P_MARGIN_INLINE_END, -1},
      {P_PADDING_INLINE, P_PADDING_INLINE_START, P_PADDING_INLINE_END, -1},
      {P_MARGIN_INLINE, P_MARGIN_INLINE_START, P_MARGIN_INLINE_END, -1},
      {P_BORDER, P_BORDER_TOP, P_BORDER_RIGHT, P_BORDER_BOTTOM, P_BORDER_LEFT,
       P_BORDER_WIDTH, P_BORDER_STYLE, P_BORDER_COLOR, -1},
      {P_FLEX, P_FLEX_GROW, P_FLEX_SHRINK, P_FLEX_BASIS, -1},
      {P_FLEX_FLOW, P_FLEX_DIRECTION, P_FLEX_WRAP, -1},
      {P_GAP, P_ROW_GAP, P_COLUMN_GAP, -1},
      {P_GRID, P_GRID_TEMPLATE, P_GRID_TEMPLATE_COLUMNS, P_GRID_TEMPLATE_AREAS,
       P_GRID_TEMPLATE_ROWS, -1},
      {P_GRID_TEMPLATE, P_GRID_TEMPLATE_COLUMNS, P_GRID_TEMPLATE_AREAS,
       P_GRID_TEMPLATE_ROWS, -1},
      {P_GRID_AREA, P_GRID_COLUMN, P_GRID_COLUMN_START, P_GRID_COLUMN_END,
       P_GRID_ROW, P_GRID_ROW_START, P_GRID_ROW_END, -1},
      {P_GRID_COLUMN, P_GRID_COLUMN_START, P_GRID_COLUMN_END, -1},
      {P_GRID_ROW, P_GRID_ROW_START, P_GRID_ROW_END, -1}};
  if (dl->prop == P_CUSTOM) {
    *vars = var_new(c, sh->pool.s + dl->name, v, *vars);
    return;
  }
  w->win[dl->prop] = v;
  for (size_t i = 0; i < sizeof longhands / sizeof *longhands; i++) {
    for (int k = 1; longhands[i][0] == (int)dl->prop && longhands[i][k] >= 0;
         k++) {
      w->win[longhands[i][k]] = NULL;
    }
  }
}

/* e's quotes from the value v (NULL: its parent's, kept) */
static void quotes_set(CX *c, int e, const char *v, const VAR *vars) {
  CTUI_BUF sub = {0};
  if (v && strstr(v, "var(")) {
    v = subst(v, vars, &sub, 0) == 0 ? sub.s : NULL;
  }
  if (!v || kw(v, "inherit") || kw(v, "unset") || kw(v, "revert") ||
      kw(v, "revert-layer")) {
    free(sub.s);
    return;
  }
  if (kw(v, "auto") || kw(v, "initial") || kw(v, "match-parent")) {
    c->quotes[e] = 0;
  } else {
    size_t at = c->qtext.len;
    ctui_buf_add(&c->qtext, v, strlen(v) + 1);
    c->quotes[e] = c->qtext.s ? (uint32_t)at : 0;
  }
  free(sub.s);
}

/* counter-reset, -increment, -set from w applied, new ones covering
 * scope's subtree */
static void counters(CX *c, const WORDS *w, const VAR *vars, int scope) {
  CTUI_BUF sub[3] = {{0}, {0}, {0}};
  const char *v[3];
  for (int i = 0; i < 3; i++) {
    v[i] = w->win[P_COUNTER_RESET + i];
    if (v[i] && strstr(v[i], "var(")) {
      v[i] = subst(v[i], vars, &sub[i], 0) == 0 ? sub[i].s : NULL;
    }
  }
  if (v[0] || v[1] || v[2]) {
    cmarkup_css_counters_apply(&c->cnt, scope, v[0], v[1], v[2]);
  }
  for (int i = 0; i < 3; i++) {
    free(sub[i].s);
  }
}

/* --- per element --- */

/* a list of 1-4 values (border-color's) into vals, a function's call
 * whole: how many */
static int side_values(const char *v, char vals[4][96]) {
  CSS_LEX lx = {.s = v, .n = strlen(v)};
  CSS_TOK t;
  int n = 0;
  while (n < 4 && cmarkup_css_lex(&lx, &t) != CSS_EOF) {
    if (t.type == CSS_WS) {
      continue;
    }
    size_t from = t.start;
    if (t.type == CSS_FUNCTION) {
      cmarkup_css_skip_block(&lx, CSS_RPAREN);
    }
    size_t to = lx.at;
    snprintf(vals[n++], sizeof vals[0], "%.*s", (int)(to - from), v + from);
  }
  return n;
}

static void compute(CX *c, CMARKUP_CSS_STYLES *out, int e, const WORDS *w,
                    VAR *vars, const CMARKUP_CSS_STYLE *parent, uint8_t *bold,
                    uint8_t *pbold) {
  CMARKUP_CSS_STYLE *st = &out->el[e];
  *st = *parent;
  st->display = CMARKUP_CSS_INLINE;
  st->atomic = 0;
  st->gone = 0;
  st->before = st->after = 0;
  st->marker = st->marker_rgb = 0;
  st->marker_none = 0;
  *bold = *pbold;
  CTUI_BUF buf[P_COUNT];
  const char *v[P_COUNT];
  for (int p = 0; p < P_CUSTOM; p++) {
    v[p] = NULL;
    buf[p] = (CTUI_BUF){0};
    if (!w->win[p]) {
      continue;
    }
    if (!strstr(w->win[p], "var(")) {
      v[p] = w->win[p];
    } else if (subst(w->win[p], vars, &buf[p], 0) == 0 && buf[p].s) {
      v[p] = buf[p].s;
    }
    /* inherit / unset on an inherited property: the parent's, as is */
    if (v[p] && (kw(v[p], "inherit") || kw(v[p], "unset") ||
                 kw(v[p], "revert") || kw(v[p], "revert-layer"))) {
      v[p] = p == P_DISPLAY ? v[p] : NULL;
    }
  }
  const CMARKUP_CSS_MEDIA *m = c->media;
  if (v[P_DISPLAY]) {
    st->display =
        (uint8_t)display_of(v[P_DISPLAY], parent->display, &st->atomic);
  }
  if (v[P_VISIBILITY]) {
    st->hidden =
        kw(v[P_VISIBILITY], "hidden") || kw(v[P_VISIBILITY], "collapse");
  }
  if (v[P_WHITE_SPACE]) {
    CSS_TOK t;
    first(v[P_WHITE_SPACE], &t);
    st->ws = !strcasecmp(t.v, "pre") || !strcasecmp(t.v, "pre-wrap") ||
                     !strcasecmp(t.v, "break-spaces") ||
                     !strcasecmp(t.v, "preserve")
                 ? CMARKUP_CSS_WS_PRE
             : !strcasecmp(t.v, "pre-line") ? CMARKUP_CSS_WS_PRE_LINE
             : !strcasecmp(t.v, "nowrap")   ? CMARKUP_CSS_WS_NOWRAP
             : !strcasecmp(t.v, "initial") || !strcasecmp(t.v, "normal") ||
                     !strcasecmp(t.v, "collapse")
                 ? CMARKUP_CSS_WS_NORMAL
                 : st->ws;
  }
  if (v[P_TEXT_TRANSFORM]) {
    CSS_TOK t;
    first(v[P_TEXT_TRANSFORM], &t);
    st->transform = !strcasecmp(t.v, "uppercase")    ? CMARKUP_CSS_TT_UPPER
                    : !strcasecmp(t.v, "lowercase")  ? CMARKUP_CSS_TT_LOWER
                    : !strcasecmp(t.v, "capitalize") ? CMARKUP_CSS_TT_CAPITALIZE
                    : !strcasecmp(t.v, "none") || !strcasecmp(t.v, "initial")
                        ? CMARKUP_CSS_TT_NONE
                        : st->transform;
  }
  /* font: the shorthand first, the longhands over it */
  int italic = (st->attr & CTUI_ATTR_ITALIC) != 0;
  int under = (st->attr & CTUI_ATTR_UNDERLINE) != 0;
  int strike = (st->attr & CTUI_ATTR_STRIKE) != 0;
  int blink = (st->attr & CMARKUP_CSS_ATTR_BLINK) != 0;
  unsigned ul_style = CMARKUP_CSS_UL_STYLE(st->attr);
  if (v[P_FONT]) {
    CSS_LEX lx = {.s = v[P_FONT], .n = strlen(v[P_FONT])};
    CSS_TOK t;
    int sized = 0, weight = 0, it = 0;
    while (!sized && cmarkup_css_lex(&lx, &t) != CSS_EOF) {
      if (t.type == CSS_IDENT) {
        if (!strcasecmp(t.v, "bold") || !strcasecmp(t.v, "bolder")) {
          weight = 1;
        } else if (!strcasecmp(t.v, "italic") || !strcasecmp(t.v, "oblique")) {
          it = 1;
        } else if (strcasecmp(t.v, "normal") && strcasecmp(t.v, "lighter") &&
                   strcasecmp(t.v, "small-caps")) {
          char one[64];
          snprintf(one, sizeof one, "%s", t.v);
          float px = font_size(one, parent->size, m);
          if (px != parent->size || !strcasecmp(t.v, "medium")) {
            st->size = px;
            sized = 1;
          } else {
            break; /* a family name, or a system font: not ours */
          }
        }
      } else if (t.type == CSS_NUMBER && t.integer && t.num >= 1 &&
                 t.num <= 1000) {
        weight = t.num >= 600;
      } else if (t.type == CSS_DIMENSION || t.type == CSS_PERCENT) {
        char one[80];
        snprintf(one, sizeof one, "%.*s", (int)(t.end - t.start),
                 v[P_FONT] + t.start);
        st->size = font_size(one, parent->size, m);
        sized = 1;
      }
    }
    if (sized) {
      *bold = (uint8_t)weight;
      italic = it;
      /* the family after the size (past a "/line-height") */
      st->mono = strstr(v[P_FONT] + lx.at, "monospace") != NULL;
    }
  }
  if (v[P_FONT_WEIGHT]) {
    CSS_TOK t;
    int type = first(v[P_FONT_WEIGHT], &t);
    if (type == CSS_NUMBER) {
      *bold = t.num >= 600;
    } else if (type == CSS_IDENT) {
      *bold = !strcasecmp(t.v, "bold") || !strcasecmp(t.v, "bolder") ? 1
              : !strcasecmp(t.v, "normal") || !strcasecmp(t.v, "lighter") ||
                      !strcasecmp(t.v, "initial")
                  ? 0
                  : *bold;
    }
  }
  if (v[P_FONT_STYLE]) {
    italic = kw(v[P_FONT_STYLE], "italic") || kw(v[P_FONT_STYLE], "oblique");
  }
  if (v[P_FONT_SIZE]) {
    st->size = font_size(v[P_FONT_SIZE], parent->size, m);
  }
  if (v[P_FONT_FAMILY]) {
    st->mono = strstr(v[P_FONT_FAMILY], "monospace") != NULL;
  }
  const char *deco = v[P_TEXT_DECORATION_LINE] ? v[P_TEXT_DECORATION_LINE]
                                               : v[P_TEXT_DECORATION];
  if (deco && deco == v[P_TEXT_DECORATION]) {
    /* the shorthand sets its style and colour too: solid, the text's,
     * unless it says */
    ul_style = CTUI_UL_SINGLE;
    st->deco_rgb = 0;
  }
  if (deco) {
    CSS_LEX lx = {.s = deco, .n = strlen(deco)};
    CSS_TOK t;
    while (cmarkup_css_lex(&lx, &t) != CSS_EOF) {
      if (t.type != CSS_IDENT) {
        continue;
      }
      if (!strcasecmp(t.v, "none") || !strcasecmp(t.v, "initial")) {
        under = strike = blink = 0;
        ul_style = CTUI_UL_SINGLE;
        st->deco_rgb = 0;
      } else if (deco_style(t.v, &ul_style)) {
        /* the shorthand's style (underline wavy) */
      } else if (!strcasecmp(t.v, "blink")) {
        blink = 1;
      } else if (!strcasecmp(t.v, "underline")) {
        under = 1;
      } else if (!strcasecmp(t.v, "line-through")) {
        strike = 1;
      }
    }
  }
  /* the decoration's style and colour: the shorthand's (underline wavy
   * red), the longhands over it */
  uint32_t drgb;
  int dalpha;
  if (v[P_TEXT_DECORATION] && !v[P_TEXT_DECORATION_LINE] &&
      cmarkup_css_color(v[P_TEXT_DECORATION], 1, parent->color, m->dark, &drgb,
                        &dalpha)) {
    st->deco_rgb = 0x1000000u | (drgb & 0xffffffu);
  }
  if (v[P_TEXT_DECORATION_STYLE]) {
    CSS_TOK t;
    first(v[P_TEXT_DECORATION_STYLE], &t);
    deco_style(t.v, &ul_style);
  }
  if (v[P_TEXT_DECORATION_COLOR]) {
    st->deco_rgb = cmarkup_css_color(v[P_TEXT_DECORATION_COLOR], 0,
                                     parent->color, m->dark, &drgb, &dalpha)
                       ? 0x1000000u | (drgb & 0xffffffu)
                       : 0;
  }
  /* the paper first (a translucent one over its parent's), then the ink
   * on it; the longhand over the shorthand */
  uint32_t rgb;
  int alpha;
  const char *bg =
      v[P_BACKGROUND_COLOR] ? v[P_BACKGROUND_COLOR] : v[P_BACKGROUND];
  if (bg && cmarkup_css_color(bg, bg == v[P_BACKGROUND], parent->color, m->dark,
                              &rgb, &alpha)) {
    st->bg = cmarkup_css_blend(rgb, alpha, parent->bg);
  }
  if (v[P_COLOR] &&
      cmarkup_css_color(v[P_COLOR], 0, parent->color, m->dark, &rgb, &alpha)) {
    st->color = cmarkup_css_blend(rgb, alpha, st->bg);
  }
  if (!strcmp(cmarkup_dom_name(c->d, e), "body") && c->base == 0) {
    c->base = st->size > 0 ? st->size : 16;
  }
  float base = c->base > 0 ? c->base : 16;
  st->attr =
      (uint16_t)((*bold || st->size >= base * 1.25f ? CTUI_ATTR_BOLD : 0) |
                 (italic ? CTUI_ATTR_ITALIC : 0) |
                 (under ? CTUI_ATTR_UNDERLINE : 0) |
                 (strike ? CTUI_ATTR_STRIKE : 0) |
                 (blink ? CMARKUP_CSS_ATTR_BLINK : 0) |
                 (st->size < base * 0.85f && st->size > 0.5f ? CTUI_ATTR_DIM
                                                             : 0) |
                 ul_style << CMARKUP_CSS_UL_SHIFT);
  if (v[P_TEXT_ALIGN]) {
    CSS_TOK t;
    first(v[P_TEXT_ALIGN], &t);
    st->align = !strcasecmp(t.v, "center") || !strcasecmp(t.v, "-webkit-center")
                    ? CMARKUP_CSS_ALIGN_CENTER
                : !strcasecmp(t.v, "right") || !strcasecmp(t.v, "end") ||
                        !strcasecmp(t.v, "-webkit-right")
                    ? CMARKUP_CSS_ALIGN_END
                : !strcasecmp(t.v, "left") || !strcasecmp(t.v, "start") ||
                        !strcasecmp(t.v, "justify") ||
                        !strcasecmp(t.v, "initial")
                    ? CMARKUP_CSS_ALIGN_START
                    : st->align;
  }
  const char *ls =
      v[P_LIST_STYLE_TYPE] ? v[P_LIST_STYLE_TYPE] : v[P_LIST_STYLE];
  if (ls) {
    static const struct {
      const char *w;
      int type;
    } types[] = {{"none", CMARKUP_CSS_LIST_NONE},
                 {"disc", CMARKUP_CSS_LIST_DISC},
                 {"circle", CMARKUP_CSS_LIST_CIRCLE},
                 {"square", CMARKUP_CSS_LIST_SQUARE},
                 {"decimal", CMARKUP_CSS_LIST_DECIMAL},
                 {"decimal-leading-zero", CMARKUP_CSS_LIST_DECIMAL},
                 {"lower-alpha", CMARKUP_CSS_LIST_LOWER_ALPHA},
                 {"lower-latin", CMARKUP_CSS_LIST_LOWER_ALPHA},
                 {"upper-alpha", CMARKUP_CSS_LIST_UPPER_ALPHA},
                 {"upper-latin", CMARKUP_CSS_LIST_UPPER_ALPHA},
                 {"lower-roman", CMARKUP_CSS_LIST_LOWER_ROMAN},
                 {"upper-roman", CMARKUP_CSS_LIST_UPPER_ROMAN}};
    CSS_LEX lx = {.s = ls, .n = strlen(ls)};
    CSS_TOK t;
    while (cmarkup_css_lex(&lx, &t) != CSS_EOF) {
      if (t.type == CSS_FUNCTION) {
        cmarkup_css_skip_block(&lx, CSS_RPAREN);
      }
      for (size_t i = 0;
           t.type == CSS_IDENT && i < sizeof types / sizeof *types; i++) {
        if (!strcasecmp(t.v, types[i].w)) {
          st->list = (uint8_t)types[i].type;
        }
      }
    }
  }
  /* what pages hide from the eye but not from screen readers */
  int placed = v[P_POSITION] &&
               (kw(v[P_POSITION], "absolute") || kw(v[P_POSITION], "fixed"));
  float x;
  CSS_TOK t;
  /* left: -9999px; top: calc(20em * -1) (MDN's skip links): a dozen
   * lines up is out of sight above the page */
  if (placed &&
      ((v[P_LEFT] && cmarkup_css_length_of(v[P_LEFT], st->size, m, &x) &&
        x <= -500) ||
       (v[P_TOP] && cmarkup_css_length_of(v[P_TOP], st->size, m, &x) &&
        x <= -200))) {
    st->gone = 1;
  }
  /* left: -25rem; width: 15rem (a slide-in drawer, SCP's sidebar at 767px
   * or less): the whole box is past an edge */
  float wd, ht;
  if (placed && v[P_WIDTH] &&
      cmarkup_css_length_of(v[P_WIDTH], st->size, m, &wd) &&
      ((v[P_LEFT] && cmarkup_css_length_of(v[P_LEFT], st->size, m, &x) &&
        x + wd <= 0) ||
       (v[P_RIGHT] && cmarkup_css_length_of(v[P_RIGHT], st->size, m, &x) &&
        x + wd <= 0))) {
    st->gone = 1;
  }
  int sides[] = {P_LEFT, CMARKUP_CSS_FLOAT_LEFT, P_RIGHT,
                 CMARKUP_CSS_FLOAT_RIGHT};
  for (int i = 0; i < 4 && placed && v[P_WIDTH] && !st->gone; i += 2) {
    if (v[sides[i]] && cmarkup_css_length_of(v[P_WIDTH], st->size, m, &wd) &&
        cmarkup_css_length_of(v[sides[i]], st->size, m, &x) && x >= 0 &&
        wd > 0 && x + wd < 8000) {
      c->aside[e] = (ASIDE){.side = (uint8_t)sides[i + 1],
                            .at = (int16_t)(x / 8 + 0.25f),
                            .end = (int16_t)((x + wd) / 8 + 0.25f)};
      break;
    }
  }
  if (placed && v[P_HEIGHT] && v[P_TOP] &&
      cmarkup_css_length_of(v[P_HEIGHT], st->size, m, &ht) &&
      cmarkup_css_length_of(v[P_TOP], st->size, m, &x) && x + ht <= 0) {
    st->gone = 1;
  }
  if (placed && v[P_CLIP] && strstr(v[P_CLIP], "rect")) {
    /* rect(0 0 0 0), rect(1px, 1px, 1px, 1px): nothing left to see */
    CSS_LEX lx = {.s = v[P_CLIP], .n = strlen(v[P_CLIP])};
    int small = 1, n = 0;
    while (cmarkup_css_lex(&lx, &t) != CSS_EOF) {
      if (t.type == CSS_NUMBER || t.type == CSS_DIMENSION) {
        n++;
        small &= t.num <= 1 && t.num >= 0;
      }
    }
    st->gone |= n == 4 && small;
  }
  if (v[P_CLIP_PATH] && (strstr(v[P_CLIP_PATH], "inset(50%") ||
                         strstr(v[P_CLIP_PATH], "inset(100%") ||
                         strstr(v[P_CLIP_PATH], "circle(0"))) {
    st->gone = 1;
  }
  if (v[P_WIDTH] && v[P_HEIGHT] && v[P_OVERFLOW] &&
      kw(v[P_OVERFLOW], "hidden")) {
    CSS_TOK a, b;
    first(v[P_WIDTH], &a);
    first(v[P_HEIGHT], &b);
    if (cmarkup_css_length(&a, st->size, m, &wd) &&
        cmarkup_css_length(&b, st->size, m, &ht) && wd <= 1 && ht <= 1) {
      st->gone = 1;
    }
  }
  /* no height and nothing overflowing: a mail's hidden preheader */
  if (v[P_OVERFLOW] && kw(v[P_OVERFLOW], "hidden")) {
    for (int p = P_HEIGHT; p <= P_MAX_HEIGHT; p++) {
      if (v[p] && first(v[p], &t) && cmarkup_css_length(&t, st->size, m, &x) &&
          x < 0.5f) {
        st->gone = 1;
      }
    }
  }
  if (v[P_OPACITY] && first(v[P_OPACITY], &t) == CSS_NUMBER && t.num <= 0) {
    st->gone = 1;
  }
  if (v[P_TEXT_INDENT] &&
      cmarkup_css_length_of(v[P_TEXT_INDENT], st->size, m, &x) && x <= -500) {
    st->gone = 1;
  }
  /* the box; a flex or grid container's children are blocks */
  int pe = c->d->nodes[e].parent;
  cmarkup_css_box(v, st->size, m, &out->box[e]);
  CMARKUP_CSS_GRID g;
  if (out->ngrids < 0xfffe && cmarkup_css_grid(v, st->size, m, &g)) {
    CMARKUP_CSS_GRID *gs =
        realloc(out->grids, sizeof *gs * (size_t)(out->ngrids + 1));
    if (gs) {
      out->grids = gs;
      gs[out->ngrids++] = g;
      out->box[e].grid = (uint16_t)out->ngrids;
      out->box[e].flow = CMARKUP_CSS_GRID_FLOW;
    }
  }
  /* the border's colour: border-color's first, else a drawn side's or
   * the shorthand's (none given: nothing said) */
  const char *ink = v[P_BORDER_COLOR];
  for (int i = 0; !ink && i < 4 && !out->box[e].outline; i++) {
    ink = out->box[e].border[i] ? v[P_BORDER_TOP + i] : NULL;
  }
  ink = ink ? ink : v[P_BORDER];
  if (out->box[e].outline) {
    ink = v[P_OUTLINE_COLOR] ? v[P_OUTLINE_COLOR] : v[P_OUTLINE];
  }
  if (ink && cmarkup_css_color(ink, 1, st->color, m->dark, &rgb, &alpha) &&
      alpha > 0) {
    out->box[e].border_rgb = cmarkup_css_blend(rgb, alpha, st->bg) | 1u << 24;
  }
  /* each side's: its own shorthand's, else border-color's value for it
   * (1-4 of them), else border's */
  const char *per[4] = {0};
  char vals[4][96];
  int nv = v[P_BORDER_COLOR] && !out->box[e].outline
               ? side_values(v[P_BORDER_COLOR], vals)
               : 0;
  static const int at[5][4] = {
      {0}, {0, 0, 0, 0}, {0, 1, 0, 1}, {0, 1, 2, 1}, {0, 1, 2, 3}};
  for (int i = 0; i < 4; i++) {
    per[i] = out->box[e].outline   ? ink
             : v[P_BORDER_TOP + i] ? v[P_BORDER_TOP + i]
             : nv                  ? vals[at[nv][i]]
                                   : v[P_BORDER];
    out->box[e].side_rgb[i] =
        per[i] &&
                cmarkup_css_color(per[i], 1, st->color, m->dark, &rgb,
                                  &alpha) &&
                alpha > 0
            ? cmarkup_css_blend(rgb, alpha, st->bg) | 1u << 24
            : 0;
  }
  /* through display: contents, whose children are its parent's */
  while (pe >= 0 && out->el[pe].display == CMARKUP_CSS_CONTENTS) {
    pe = c->d->nodes[pe].parent;
  }
  if (pe >= 0 && out->box[pe].flow != CMARKUP_CSS_FLOW &&
      st->display == CMARKUP_CSS_INLINE) {
    st->display = CMARKUP_CSS_BLOCK;
  }
  if (st->display == CMARKUP_CSS_NONE) {
    st->gone = 1;
  }
  for (int p = 0; p < P_CUSTOM; p++) {
    free(buf[p].s);
  }
}

/* each element's hue (what its colour says) against the page's own ink:
 * the colour most of its shown text has, code aside (wrapper elements set
 * it as often as body does) */
static void hues(const CMARKUP_DOM *d, CMARKUP_CSS_STYLES *out) {
  enum { MAX_INKS = 64 };
  uint32_t ink[MAX_INKS], paper[MAX_INKS];
  size_t bytes[MAX_INKS], on[MAX_INKS];
  int n = 0, most = -1, np = 0, most_p = -1;
  for (int e = cmarkup_dom_next(d, 0, 0, 0); e >= 0;
       e = cmarkup_dom_next(d, e, 0, 0)) {
    const CMARKUP_CSS_STYLE *st = &out->el[e];
    if (d->nodes[e].type != CMARKUP_DOM_TEXT || st->gone || st->hidden ||
        st->mono) {
      continue;
    }
    int k = 0;
    while (k < n && ink[k] != st->color) {
      k++;
    }
    if (k == n && n == MAX_INKS) {
      continue;
    }
    if (k == n) {
      ink[n] = st->color;
      bytes[n++] = 0;
    }
    bytes[k] += d->nodes[e].len;
    most = most < 0 || bytes[k] > bytes[most] ? k : most;
    /* the paper it is on, the same way */
    int p = 0;
    while (p < np && paper[p] != st->bg) {
      p++;
    }
    if (p == np && np < MAX_INKS) {
      paper[np] = st->bg;
      on[np++] = 0;
    }
    if (p < np) {
      on[p] += d->nodes[e].len;
      most_p = most_p < 0 || on[p] > on[most_p] ? p : most_p;
    }
  }
  uint32_t page = most >= 0 ? ink[most] : 0;
  uint32_t sheet = most_p >= 0 ? paper[most_p] : 0xffffff;
  for (int e = 0; e < d->nnodes; e++) {
    CMARKUP_CSS_STYLE *st = &out->el[e];
    st->hue = (uint8_t)cmarkup_css_hue(st->color, st->bg, page);
    /* the decoration's own colour as a hue too (0: the text's) */
    unsigned dh =
        st->deco_rgb
            ? (unsigned)cmarkup_css_hue(st->deco_rgb & 0xffffffu, st->bg, page)
            : 0;
    st->attr = (uint16_t)((st->attr & ~(15u << CMARKUP_CSS_UL_HUE_SHIFT)) |
                          (dh & 15u) << CMARKUP_CSS_UL_HUE_SHIFT);
    st->marker_hue =
        st->marker_rgb
            ? (uint8_t)cmarkup_css_hue(st->marker_rgb & 0xffffffu, st->bg, page)
            : 0;
    st->panel = (uint8_t)cmarkup_css_panel(st->bg, sheet);
    CMARKUP_CSS_BOX *b = &out->box[e];
    int h = b->border_rgb
                ? cmarkup_css_hue(b->border_rgb & 0xffffffu, st->bg, page)
                : 0;
    b->border_hue = (uint8_t)(h >= CMARKUP_CSS_HUE_RED ? h : 0);
    for (int i = 0; i < 4; i++) {
      h = b->side_rgb[i]
              ? cmarkup_css_hue(b->side_rgb[i] & 0xffffffu, st->bg, page)
              : 0;
      b->side_hue[i] = (uint8_t)(h >= CMARKUP_CSS_HUE_RED ? h : 0);
    }
  }
}

/* HTML's presentational attributes, under any rule of the page's: align=
 * on blocks and cells (on a picture or table: left / right float it,
 * on a picture else its vertical-align), valign= on cells and rows,
 * <font color>, <body text>, bgcolor= (mails are
 * made of them) */
static void hints(const CMARKUP_DOM *d, int e, WORDS *w) {
  static const char *const aligns[] = {"p",  "div", "h1", "h2", "h3", "h4",
                                       "h5", "h6",  "td", "th", "tr", NULL};
  static const char *const papers[] = {"body", "table", "tr", "td", "th", NULL};
  const char *nm = cmarkup_dom_name(d, e);
  const char *al = cmarkup_dom_attr(d, e, "align");
  const char *bg = cmarkup_dom_attr(d, e, "bgcolor");
  const char *ink = !strcmp(nm, "font")   ? cmarkup_dom_attr(d, e, "color")
                    : !strcmp(nm, "body") ? cmarkup_dom_attr(d, e, "text")
                                          : NULL;
  for (const char *const *k = aligns; al && *k; k++) {
    if (!strcmp(nm, *k)) {
      w->win[P_TEXT_ALIGN] = al;
    }
  }
  for (const char *const *k = papers; bg && *k; k++) {
    if (!strcmp(nm, *k)) {
      w->win[P_BACKGROUND_COLOR] = bg;
    }
  }
  if (ink) {
    w->win[P_COLOR] = ink;
  }
  static const char *const valigns[] = {"td",    "th",    "tr", "tbody",
                                        "thead", "tfoot", NULL};
  const char *va = cmarkup_dom_attr(d, e, "valign");
  for (const char *const *k = valigns; va && *k; k++) {
    if (!strcmp(nm, *k)) {
      w->win[P_VERTICAL_ALIGN] = va;
    }
  }
  if (al && (!strcmp(nm, "img") || !strcmp(nm, "table")) &&
      (!strcasecmp(al, "left") || !strcasecmp(al, "right"))) {
    w->win[P_FLOAT] = al; /* a picture or table beside the text */
  } else if (al && !strcmp(nm, "img")) {
    w->win[P_VERTICAL_ALIGN] = al; /* top, middle, absmiddle, ... */
  }
}

/* list item e's ::marker (its words w): content -- a string, quotes,
 * counters, attr(); none -- display: none, and color */
static void marker(CX *c, const CMARKUP_DOM *d, int e, WORDS *w, VAR *vars,
                   const char *quotes, CMARKUP_CSS_STYLES *out) {
  CMARKUP_CSS_STYLE *st = &out->el[e];
  const char *cv = w->win[P_CONTENT], *dsp = w->win[P_DISPLAY];
  const char *col = w->win[P_COLOR];
  if ((dsp && kw(dsp, "none")) || (cv && kw(cv, "none"))) {
    st->marker_none = 1;
    return;
  }
  CTUI_BUF sub = {0};
  if (cv && strstr(cv, "var(") && subst(cv, vars, &sub, 0) == 0 && sub.s) {
    cv = sub.s;
  }
  if (cv && !kw(cv, "normal")) {
    size_t at = out->text.len;
    int opened = 0;
    if (cmarkup_css_content(cv, d, e, quotes, 0, &opened, &c->cnt,
                            &out->text)) {
      if (out->text.len == at) {
        st->marker_none = 1; /* content: "" */
      } else {
        ctui_buf_add(&out->text, "", 1);
        st->marker = (uint32_t)at;
      }
    } else if (out->text.s) {
      out->text.len = at;
    }
  }
  free(sub.s);
  uint32_t rgb;
  int alpha;
  if (col &&
      cmarkup_css_color(col, 0, st->color, c->media->dark, &rgb, &alpha) &&
      alpha > 0) {
    st->marker_rgb = 0x1000000u | (rgb & 0xffffffu);
  }
}

static void targets(CX *c, CMARKUP_CSS_STYLES *out, int e,
                    const CMARKUP_CSS_SHEET *attr_sheet, uint32_t attr_decl,
                    uint32_t attr_n, uint8_t *bold, uint8_t *pbold) {
  const CMARKUP_DOM *d = c->d;
  /* the candidates: the element's id, classes, tag, and any */
  MATCH stack[256];
  MATCH *mt = stack;
  int nm = 0, cap = 256;
  char key[300];
  const char *keys[64 + ATTR_KEYS];
  int nkeys = 0;
  const char *id = cmarkup_dom_attr(d, e, "id");
  char idkey[300];
  if (id && *id) {
    snprintf(idkey, sizeof idkey, "#%s", id);
    keys[nkeys++] = idkey;
  }
  char classes[64][128];
  int ncls = 0;
  const char *cls = cmarkup_dom_attr(d, e, "class");
  const char *cl = cls ? cls : "";
  while (*cl && ncls < 60) {
    while (*cl == ' ' || *cl == '\t' || *cl == '\n' || *cl == '\r' ||
           *cl == '\f') {
      cl++;
    }
    const char *ce = cl;
    while (*ce && *ce != ' ' && *ce != '\t' && *ce != '\n' && *ce != '\r' &&
           *ce != '\f') {
      ce++;
    }
    if (ce > cl && ce - cl < 126) {
      snprintf(classes[ncls], sizeof classes[ncls], ".%.*s", (int)(ce - cl),
               cl);
      int dup = 0;
      for (int k = 0; k < ncls; k++) {
        dup |= !strcmp(classes[k], classes[ncls]);
      }
      if (!dup) {
        keys[nkeys++] = classes[ncls++];
      }
    }
    cl = ce;
  }
  snprintf(key, sizeof key, "%s", cmarkup_dom_name(d, e));
  keys[nkeys++] = key;
  keys[nkeys++] = "*";
  /* its attributes': their names, their values' (value_keys()) */
  char akeys[ATTR_KEYS][300];
  int nak = 0;
  const CMARKUP_DOM_NODE *nd = &d->nodes[e];
  for (uint32_t a = nd->attr; a < nd->attr + nd->nattr && nak + 3 <= ATTR_KEYS;
       a++) {
    const char *an = d->pool.s + d->attrs[a].name;
    const char *av = d->pool.s + d->attrs[a].value;
    snprintf(akeys[nak], sizeof akeys[nak], "[%s", an);
    keys[nkeys++] = akeys[nak++];
    int nv = value_keys(an, av, akeys[nak], akeys[nak + 1], sizeof akeys[nak]);
    for (int v = 0; v < nv; v++) {
      keys[nkeys++] = akeys[nak++];
    }
  }
  for (int k = 0; k < nkeys; k++) {
    BUCKET *b = bucket(c, keys[k], 0);
    for (int i = 0; b && i < b->n; i++) {
      const IR *ir = &c->ir[b->ir[i]];
      if (!(ir->still ? cmarkup_css_complex_match_still(ir->r->x, d, e)
                      : cmarkup_css_complex_match(ir->r->x, d, e))) {
        continue;
      }
      if (nm == cap) {
        int ncap = cap * 2;
        MATCH *x = mt == stack ? malloc((size_t)ncap * sizeof *x)
                               : realloc(mt, (size_t)ncap * sizeof *x);
        if (!x) {
          break;
        }
        if (mt == stack) {
          memcpy(x, stack, sizeof stack);
        }
        mt = x;
        cap = ncap;
      }
      mt[nm++] = (MATCH){.ir = ir, .spec = ir->r->x->spec};
    }
  }
  qsort(mt, (size_t)nm, sizeof *mt, by_order);
  int pe_of[4] = {PE_NONE, PE_BEFORE, PE_AFTER, PE_MARKER};
  WORDS w[4];
  memset(w, 0, sizeof w);
  int parent = d->nodes[e].parent;
  VAR *vars = parent >= 0 ? c->vars[parent] : NULL;
  VAR *pvars[4] = {vars, NULL, NULL, NULL};
  int hinted = 0;
  for (int imp = 0; imp < 2; imp++) {
    for (int i = 0; i < nm; i++) {
      if (!imp && !hinted && mt[i].ir->origin == 1) {
        hints(d, e, &w[0]);
        hinted = 1;
      }
      const CSS_RULE *r = mt[i].ir->r;
      for (int k = 0; k < 4; k++) {
        if (r->x->pe != pe_of[k]) {
          continue;
        }
        for (uint32_t dl = r->decl; dl < r->decl + r->ndecl; dl++) {
          apply(c, &mt[i].ir->sh->decls[dl], mt[i].ir->sh, &w[k],
                k ? &pvars[k] : &vars, imp);
        }
      }
    }
    if (!imp && !hinted) {
      hints(d, e, &w[0]);
      hinted = 1;
    }
    for (uint32_t dl = attr_decl; dl < attr_decl + attr_n; dl++) {
      apply(c, &attr_sheet->decls[dl], attr_sheet, &w[0], &vars, imp);
    }
  }
  if (mt != stack) {
    free(mt);
  }
  c->vars[e] = vars;
  const CMARKUP_CSS_STYLE *ps = &out->el[parent >= 0 ? parent : 0];
  compute(c, out, e, &w[0], vars, ps, bold, pbold);
  CMARKUP_CSS_STYLE *st = &out->el[e];
  int pq = parent >= 0 ? parent : 0;
  c->quotes[e] = c->quotes[pq];
  quotes_set(c, e, w[0].win[P_QUOTES], vars);
  const char *quotes = c->quotes[e] ? c->qtext.s + c->quotes[e] : NULL;
  /* counters: the element's own (scope: its parent's subtree), then its
   * pseudo-elements' (the element's) as their content is made */
  int shown = !st->gone && (parent < 0 || !out->el[parent].gone);
  if (shown) {
    cmarkup_css_counters_enter(&c->cnt, d, e);
    counters(c, &w[0], vars, parent >= 0 ? parent : 0);
  }
  int depth = c->qdepth[pq], opened = 0;
  for (int k = 1; k < 3 && shown; k++) {
    const char *cv = w[k].win[P_CONTENT];
    if (!cv) {
      continue;
    }
    if (k == 2 && w[k].win[P_CLEAR] && !kw(cv, "none")) {
      out->box[e].contains = 1; /* a clearfix */
    }
    CTUI_BUF sub = {0};
    if (strstr(cv, "var(") && subst(cv, vars, &sub, 0) == 0 && sub.s) {
      cv = sub.s;
    }
    size_t at = out->text.len;
    /* its padding or margin towards the element's text: a space */
    CMARKUP_CSS_BOX pb;
    cmarkup_css_box(w[k].win, st->size, c->media, &pb);
    int s = k == 1 ? CMARKUP_CSS_RIGHT : CMARKUP_CSS_LEFT;
    int gap = pb.pad[s] + (pb.margin[s] > 0 ? pb.margin[s] : 0) > 0;
    if (gap && k == 2) {
      ctui_buf_add(&out->text, " ", 1);
    }
    /* ::after closes what ::before opened */
    counters(c, &w[k], vars, e);
    /* one that's hidden (GitHub's bold label as a ::before, kept for its
     * width) or not displayed shows nothing */
    const char *vis = w[k].win[P_VISIBILITY], *dsp = w[k].win[P_DISPLAY];
    /* nor does one of no height that hides what overflows (a clearfix's
     * ". .", XenForo's) */
    const char *ov = w[k].win[P_OVERFLOW], *ht = w[k].win[P_HEIGHT];
    CSS_TOK t;
    float h;
    int flat = ov && kw(ov, "hidden") && ht && first(ht, &t) &&
               cmarkup_css_length(&t, st->size, c->media, &h) && h < 0.5f;
    if ((vis && (kw(vis, "hidden") || kw(vis, "collapse"))) ||
        (dsp && kw(dsp, "none")) || flat) {
      out->text.len = at;
      free(sub.s);
      continue;
    }
    if (cmarkup_css_content(cv, d, e, quotes, k == 1 ? depth : depth + opened,
                            &opened, &c->cnt, &out->text)) {
      if (gap && k == 1) {
        ctui_buf_add(&out->text, " ", 1);
      }
      ctui_buf_add(&out->text, "", 1);
      if (k == 1) {
        st->before = (uint32_t)at;
      } else {
        st->after = (uint32_t)at;
      }
    } else if (out->text.s) {
      out->text.len = at; /* no content: no space before it either */
    }
    free(sub.s);
  }
  c->qdepth[e] = (uint8_t)(depth + (opened && depth < 255));
  if (shown && st->display == CMARKUP_CSS_LIST_ITEM) {
    marker(c, d, e, &w[3], vars, quotes, out);
  }
}

void cmarkup_css_styles_free(CMARKUP_CSS_STYLES *st) {
  free(st->el);
  free(st->live);
  free(st->box);
  free(st->text.s);
  free(st->grids);
  memset(st, 0, sizeof *st);
}

static void cx_free(CX *c) {
  for (int i = 0; i < c->nb; i++) {
    free(c->b[i].key);
    free(c->b[i].ir);
  }
  free(c->b);
  free(c->ir);
  free(c->vars);
  free(c->quotes);
  free(c->qdepth);
  free(c->qtext.s);
  free(c->cnt.c);
  for (int i = 0; i < c->nblocks; i++) {
    free(c->blocks[i]);
  }
  free(c->blocks);
  free(c->aside);
}

/* l2: a placed box in the gap the next block's margin leaves for it
 * (SCP's sidebar: left 1.5rem, 13.75rem wide, the article's margin-left
 * 17rem) floats there, moved over by its left (right), so the block
 * goes beside it as in a browser. Real positioning (out of flow, drawn
 * on top) isn't wanted (web-subset.md, w3); the gap keeps dropdowns,
 * badges and tooltips out of this. */
static void asides(const CX *c, CMARKUP_CSS_STYLES *out) {
  const CMARKUP_DOM *d = c->d;
  for (int e = 1; e < d->nnodes; e++) {
    const ASIDE *a = &c->aside[e];
    if (!a->side || out->el[e].gone) {
      continue;
    }
    int k = cmarkup_dom_next_elem(d, e);
    /* past what isn't laid out here: hidden, or placed itself */
    while (k >= 0 &&
           (out->el[k].gone || out->el[k].display == CMARKUP_CSS_NONE ||
            c->aside[k].side)) {
      k = cmarkup_dom_next_elem(d, k);
    }
    int s = a->side == CMARKUP_CSS_FLOAT_LEFT ? CMARKUP_CSS_LEFT
                                              : CMARKUP_CSS_RIGHT;
    if (k < 0 || out->box[k].floated || out->box[k].margin[s] < a->end) {
      continue;
    }
    out->box[e].floated = a->side;
    out->box[e].margin[s] = a->at;
    if (out->el[e].display != CMARKUP_CSS_BLOCK) {
      out->el[e].display = CMARKUP_CSS_BLOCK;
    }
  }
}

/* a rule shows what it matches: display other than none, visibility
 * visible, opacity above 0 */
static int shows(const IR *ir) {
  for (uint32_t k = 0; k < ir->r->ndecl; k++) {
    const CSS_DECL *dl = &ir->sh->decls[ir->r->decl + k];
    const char *v = ir->sh->pool.s + dl->value;
    if ((dl->prop == P_DISPLAY && !kw(v, "none")) ||
        (dl->prop == P_VISIBILITY && kw(v, "visible")) ||
        (dl->prop == P_OPACITY && strtod(v, NULL) > 0)) {
      return 1;
    }
  }
  return 0;
}

/* the elements whose hover or focus coming or going can change what the
 * live rules match (out->live; without memory to say, live_all: any) */
static void lives(CX *c, CMARKUP_CSS_STYLES *out) {
  const CMARKUP_DOM *d = c->d;
  for (int i = 0; i < c->nir; i++) {
    const IR *ir = &c->ir[i];
    if (!ir->live) {
      continue;
    }
    if (!out->live && !(out->live = calloc((size_t)d->nnodes, 1))) {
      out->live_all = CMARKUP_CSS_LIVE_HOVER | CMARKUP_CSS_LIVE_FOCUS;
      return;
    }
    for (int e = cmarkup_dom_next(d, 0, 0, 0); e >= 0;
         e = cmarkup_dom_next(d, e, 0, 0)) {
      if (d->nodes[e].type == CMARKUP_DOM_ELEM) {
        out->live[e] |= (uint8_t)cmarkup_css_complex_live(ir->r->x, d, e);
      }
    }
  }
}

/* the page's menus that drop down on hover: an element gone (or
 * invisible) whose parent isn't, which a rule of the page's needing
 * :hover / :focus shows
 * (".nav li:hover > ul {display: block}") -- matched with those assumed */
static void dropdowns(CX *c, CMARKUP_CSS_STYLES *out) {
  const CMARKUP_DOM *d = c->d;
  int *hov = NULL, n = 0;
  for (int i = 0; i < c->nir; i++) {
    const IR *ir = &c->ir[i];
    if (ir->origin && ir->r->x->pe == PE_NONE &&
        cmarkup_css_complex_hover(ir->r->x) && shows(ir)) {
      int *g = realloc(hov, sizeof *g * (size_t)(n + 1));
      if (!g) {
        break;
      }
      hov = g;
      hov[n++] = i;
    }
  }
  for (int e = n ? cmarkup_dom_next(d, 0, 0, 0) : -1; e >= 0;
       e = cmarkup_dom_next(d, e, 0, 0)) {
    const CMARKUP_DOM_NODE *x = &d->nodes[e];
    const CMARKUP_CSS_STYLE *ps = &out->el[x->parent];
    if (x->type != CMARKUP_DOM_ELEM || ps->gone || ps->hidden ||
        (!out->el[e].gone && !out->el[e].hidden)) {
      continue;
    }
    for (int k = 0; k < n && !out->el[e].dropdown; k++) {
      out->el[e].dropdown =
          (uint8_t)cmarkup_css_complex_match_hover(c->ir[hov[k]].r->x, d, e);
    }
    /* an invisible one is out of the text too: it drops down */
    out->el[e].gone |= out->el[e].dropdown;
  }
  free(hov);
}

int cmarkup_css_cascade(const CMARKUP_DOM *d, CMARKUP_CSS_SHEET *const *sheets,
                        int nsheets, const CMARKUP_CSS_MEDIA *media,
                        CMARKUP_CSS_STYLES *out) {
  memset(out, 0, sizeof *out);
  CMARKUP_CSS_MEDIA m =
      media ? *media : (CMARKUP_CSS_MEDIA){.width = 640, .height = 400};
  CMARKUP_CSS_SHEET *ua = cmarkup_css_sheet_parse(UA, sizeof UA - 1, &m);
  CMARKUP_CSS_SHEET **all = malloc(sizeof *all * (size_t)(nsheets + 1));
  int n = 0;
  if (all) {
    all[n++] = ua;
    for (int i = 0; i < nsheets; i++) {
      all[n++] = sheets[i];
    }
  }
  CX c = {.d = d, .media = &m};
  /* the style attributes: a sheet of their own, declarations only */
  CMARKUP_CSS_SHEET *attrs = calloc(1, sizeof *attrs);
  out->el = calloc((size_t)d->nnodes, sizeof *out->el);
  out->box = calloc((size_t)d->nnodes, sizeof *out->box);
  uint8_t *bold = calloc((size_t)d->nnodes, 1);
  c.vars = calloc((size_t)d->nnodes, sizeof *c.vars);
  c.quotes = calloc((size_t)d->nnodes, sizeof *c.quotes);
  c.qdepth = calloc((size_t)d->nnodes, 1);
  c.aside = calloc((size_t)d->nnodes, sizeof *c.aside);
  /* offset 0 = auto */
  ctui_buf_add(&c.qtext, "", 1);
  if (!ua || !all || !attrs || !out->el || !out->box || !bold || !c.vars ||
      !c.quotes || !c.qdepth || !c.aside || !c.qtext.s ||
      index_rules(&c, all, n) != 0) {
    free(all);
    cmarkup_css_sheet_free(ua);
    cmarkup_css_sheet_free(attrs);
    free(bold);
    cx_free(&c);
    cmarkup_css_styles_free(out);
    return -1;
  }
  ctui_buf_add(&attrs->pool, "", 1);
  ctui_buf_add(&out->text, "", 1);
  out->n = d->nnodes;
  for (int e = 0; e < d->nnodes; e++) {
    cmarkup_css_box((const char *const[P_COUNT]){0}, 16, &m, &out->box[e]);
  }
  out->el[0] = (CMARKUP_CSS_STYLE){
      .display = CMARKUP_CSS_BLOCK, .size = 16, .bg = 0xffffff};
  /* in document order, parents first (a changed tree's slots aren't);
   * what isn't in it (detached, free) is gone */
  for (int e = 1; e < d->nnodes; e++) {
    out->el[e].gone = 1;
    out->el[e].display = CMARKUP_CSS_NONE;
  }
  for (int e = cmarkup_dom_next(d, 0, 0, 0); e >= 0;
       e = cmarkup_dom_next(d, e, 0, 0)) {
    const CMARKUP_DOM_NODE *x = &d->nodes[e];
    if (x->type != CMARKUP_DOM_ELEM) {
      out->el[e] = out->el[x->parent];
      out->el[e].before = out->el[e].after = 0;
      c.vars[e] = c.vars[x->parent];
      c.quotes[e] = c.quotes[x->parent];
      c.qdepth[e] = c.qdepth[x->parent];
      continue;
    }
    const char *style = cmarkup_dom_attr(d, e, "style");
    uint32_t an = 0, a0 = 0;
    if (style && *style) {
      a0 = cmarkup_css_decls(attrs, style, strlen(style), &an);
    }
    targets(&c, out, e, attrs, a0, an, &bold[e], &bold[x->parent]);
    /* a gone parent takes its children along */
    if (out->el[x->parent].gone) {
      out->el[e].gone = 1;
    }
  }
  hues(d, out);
  asides(&c, out);
  for (int i = 0; i < c.nir && !out->targets; i++) {
    out->targets = c.ir[i].r && cmarkup_css_complex_target(c.ir[i].r->x);
  }
  dropdowns(&c, out);
  lives(&c, out);
  cmarkup_css_inline_rows(d, out);
  cmarkup_logf(CMARKUP_LOG_DEBUG, "cascade: %d nodes, %d rules", d->nnodes,
               c.nir);
  free(all);
  cmarkup_css_sheet_free(ua);
  cmarkup_css_sheet_free(attrs);
  free(bold);
  cx_free(&c);
  if (!out->text.s) {
    cmarkup_css_styles_free(out);
    return -1;
  }
  return 0;
}

/* --- why an element looks as it does (ctui-web's dev console) --- */

typedef struct {
  const CMARKUP_CSS_SHEET *sh;
  const CSS_RULE *r;
  int sheet;
  int hover; /* it matches only under the pointer (or the focus) */
} WHY;

static int why_order(const void *a, const void *b) {
  const WHY *x = a, *y = b;
  if (x->r->x->spec != y->r->x->spec) {
    return x->r->x->spec < y->r->x->spec ? -1 : 1;
  }
  if (x->sheet != y->sheet) {
    return x->sheet - y->sheet;
  }
  return x->r->order < y->r->order ? -1 : x->r->order > y->r->order;
}

static void decls_text(const CMARKUP_CSS_SHEET *sh, uint32_t from, uint32_t n,
                       CTUI_BUF *out) {
  for (uint32_t k = 0; k < n; k++) {
    const CSS_DECL *dl = &sh->decls[from + k];
    const char *name = dl->prop == P_CUSTOM ? sh->pool.s + dl->name
                                            : cmarkup_css_prop_name(dl->prop);
    const char *v = sh->pool.s + dl->value;
    ctui_buf_add(out, "  ", 2);
    ctui_buf_add(out, name, strlen(name));
    ctui_buf_add(out, ": ", 2);
    ctui_buf_add(out, v, strlen(v));
    ctui_buf_add(out, dl->important ? " !important;\n" : ";\n",
                 dl->important ? 13 : 2);
  }
}

static void say(CTUI_BUF *out, const char *fmt, ...) {
  char line[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof line, fmt, ap);
  va_end(ap);
  ctui_buf_add(out, line, strlen(line));
}

int cmarkup_css_explain(const CMARKUP_DOM *d, CMARKUP_CSS_SHEET *const *sheets,
                        int nsheets, const CMARKUP_CSS_MEDIA *media, int node,
                        CTUI_BUF *out) {
  if (node <= 0 || node >= d->nnodes ||
      d->nodes[node].type != CMARKUP_DOM_ELEM) {
    return -1;
  }
  WHY *w = NULL;
  int n = 0, cap = 0;
  for (int s = 0; s < nsheets; s++) {
    for (int r = 0; sheets[s] && r < sheets[s]->nrules; r++) {
      const CSS_RULE *rule = &sheets[s]->rules[r];
      int hover = 0;
      if (rule->x->nc && !cmarkup_css_complex_match(rule->x, d, node) &&
          cmarkup_css_complex_hover(rule->x)) {
        hover = cmarkup_css_complex_match_hover(rule->x, d, node);
      }
      if (!rule->x->nc ||
          (!hover && !cmarkup_css_complex_match(rule->x, d, node))) {
        continue;
      }
      if (n == cap) {
        cap = cap ? cap * 2 : 16;
        WHY *g = realloc(w, sizeof *g * (size_t)cap);
        if (!g) {
          free(w);
          return -1;
        }
        w = g;
      }
      w[n++] = (WHY){sheets[s], rule, s, hover};
    }
  }
  if (n) {
    qsort(w, (size_t)n, sizeof *w, why_order);
  }
  /* the style attribute wins over them all, then the rules from the
   * strongest down */
  const char *style = cmarkup_dom_attr(d, node, "style");
  if (style && *style) {
    CMARKUP_CSS_SHEET *a = calloc(1, sizeof *a);
    uint32_t an = 0, a0 = 0;
    if (a) {
      ctui_buf_add(&a->pool, "", 1);
      a0 = cmarkup_css_decls(a, style, strlen(style), &an);
      say(out, "element style=\n");
      decls_text(a, a0, an, out);
      cmarkup_css_sheet_free(a);
    }
  }
  for (int i = n - 1; i >= 0; i--) {
    CTUI_BUF sel = {0};
    cmarkup_css_complex_text(w[i].r->x, &sel);
    say(out, "%s  (%s)%s\n", sel.s ? sel.s : "?",
        w[i].sh->where ? w[i].sh->where : "<style>",
        w[i].hover ? "  on hover" : "");
    free(sel.s);
    decls_text(w[i].sh, w[i].r->decl, w[i].r->ndecl, out);
  }
  if (!n && !(style && *style)) {
    say(out, "no rule of the page's matches it\n");
  }
  free(w);
  /* what came of it */
  CMARKUP_CSS_STYLES st;
  if (cmarkup_css_cascade(d, sheets, nsheets, media, &st) != 0) {
    return -1;
  }
  static const char *const disp[] = {"inline",     "block",    "list-item",
                                     "table part", "contents", "none"};
  const CMARKUP_CSS_STYLE *e = &st.el[node];
  const CMARKUP_CSS_BOX *b = &st.box[node];
  say(out, "\ncomputed\n  display: %s%s%s%s%s\n",
      e->display < sizeof disp / sizeof *disp ? disp[e->display] : "?",
      e->atomic ? " (an inline box)" : "", e->gone ? " (gone)" : "",
      e->hidden ? " (invisible)" : "",
      e->dropdown ? " (drops down on hover)" : "");
  say(out, "  color: #%06x on #%06x\n", e->color & 0xffffff, e->bg & 0xffffff);
  say(out, "  font: %.4gpx%s%s%s%s%s%s\n", (double)e->size,
      e->attr & CTUI_ATTR_BOLD ? " bold" : "",
      e->attr & CTUI_ATTR_ITALIC ? " italic" : "",
      e->attr & CTUI_ATTR_UNDERLINE
          ? (const char *[]){" underline", " underline double",
                             " underline wavy", " underline dotted",
                             " underline dashed",
                             " underline"}[CMARKUP_CSS_UL_STYLE(e->attr) < 5
                                               ? CMARKUP_CSS_UL_STYLE(e->attr)
                                               : 5]
          : "",
      e->attr & CTUI_ATTR_STRIKE ? " line-through" : "",
      e->attr & CMARKUP_CSS_ATTR_BLINK ? " blink" : "",
      e->mono ? " monospace" : "");
  say(out, "  margin: %d %d %d %d px / padding: %d %d %d %d px\n", b->vpx[0],
      b->margin[CMARKUP_CSS_RIGHT] * 8, b->vpx[1],
      b->margin[CMARKUP_CSS_LEFT] * 8, b->vpx[2], b->pad[CMARKUP_CSS_RIGHT] * 8,
      b->vpx[3], b->pad[CMARKUP_CSS_LEFT] * 8);
  if (b->border[0] || b->border[1] || b->border[2] || b->border[3]) {
    say(out, "  border: %d %d %d %d px\n", b->border_px[0], b->border_px[1],
        b->border_px[2], b->border_px[3]);
  }
  if (b->width.v >= 0 && b->width.pct && b->width.off) {
    say(out, "  width: calc(%d%% %c %dpx)\n", b->width.v,
        b->width.off < 0 ? '-' : '+', abs(b->width.off) * 8);
  } else if (b->width.v >= 0) {
    say(out, "  width: %d%s\n", b->width.pct ? b->width.v : b->width.v * 8,
        b->width.pct ? "%" : "px");
  }
  cmarkup_css_styles_free(&st);
  return 0;
}
