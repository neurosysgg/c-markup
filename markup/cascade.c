/* strncasecmp, strndup are POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/css_internal.h"

#include "ctui.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* The cascade (css.h): each element's matching rules found through an
 * index on their rightmost compound (an id, a class, a tag, or any), put
 * in order -- the user agent's sheet, the page's by specificity and place,
 * the style attribute, then the !important ones -- and the last word on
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
    "summary, optgroup, option, frameset, frame {display: block}"
    "li {display: list-item}"
    "table {display: table} caption {display: table-caption}"
    "thead, tbody, tfoot {display: table-row-group} tr {display: table-row}"
    "td, th {display: table-cell} col, colgroup {display: table-column}"
    "b, strong, th, h1, h2, h3, h4, h5, h6, dt, summary {font-weight: bold}"
    "i, em, cite, var, dfn, address {font-style: italic}"
    "u, ins {text-decoration: underline}"
    "s, strike, del {text-decoration: line-through}"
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
  const CTUI_WM_CSS_SHEET *sh;
  uint8_t origin; /* 0 the user agent's, 1 the page's */
  uint32_t seq;   /* place across all sheets */
} IR;

typedef struct {
  char *key; /* "#id", ".class", "tag", "*" */
  int *ir;
  int n, cap;
} BUCKET;

typedef struct {
  const CTUI_WM_DOM *d;
  const CTUI_WM_CSS_MEDIA *media;
  IR *ir;
  int nir;
  BUCKET *b;
  int nb;           /* a power of two */
  VAR **vars;       /* per node: its chain */
  uint32_t *quotes; /* per node: its quotes' value in qtext (0: auto) */
  uint8_t *qdepth;  /* per node: quotes open around its children */
  CTUI_WM_BUF qtext;
  VAR *pool;        /* every VAR, in blocks */
  int npool, cpool; /* in the current block */
  VAR **blocks;
  int nblocks;
  float base; /* body's font size */
  int failed;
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

/* the rightmost compound's most telling part */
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
  snprintf(key, cap, "%s", c->tag ? c->tag : "*");
}

static int index_rules(CX *c, CTUI_WM_CSS_SHEET *const *sheets, int nsheets) {
  int total = 0;
  for (int s = 0; s < nsheets; s++) {
    total += sheets[s] ? sheets[s]->nrules : 0;
  }
  c->ir = malloc(sizeof *c->ir * (size_t)(total ? total : 1));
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
    const CTUI_WM_CSS_SHEET *sh = sheets[s];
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
                           .origin = s > 0,
                           .seq = seq + sh->rules[r].order};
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
static int subst(const char *s, const VAR *vars, CTUI_WM_BUF *out, int depth) {
  if (depth > MAX_VAR_DEPTH) {
    return -1;
  }
  const char *p = s;
  while (*p) {
    const char *v = strstr(p, "var(");
    if (!v || (v > s && (isalnum((unsigned char)v[-1]) || v[-1] == '-'))) {
      if (!v) {
        ctui_wm_buf_add(out, p, strlen(p));
        break;
      }
      ctui_wm_buf_add(out, p, (size_t)(v - p) + 4);
      p = v + 4;
      continue;
    }
    ctui_wm_buf_add(out, p, (size_t)(v - p));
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
  ctui_wm_buf_add(out, "", 0);
  return 0;
}

/* --- values --- */

typedef struct {
  const char *win[P_COUNT]; /* the last word on each, NULL = none */
} WORDS;

/* the first token of value that isn't white space */
static int first(const char *value, CSS_TOK *t) {
  CSS_LEX lx = {.s = value, .n = strlen(value)};
  ctui_wm_css_skip_ws(&lx);
  return ctui_wm_css_lex(&lx, t);
}

static int kw(const char *value, const char *word) {
  CSS_TOK t;
  return first(value, &t) == CSS_IDENT && !strcasecmp(t.v, word);
}

/* a length in px against the font size (em) and the viewport; 1 if it's
 * one we read */
static int length(const CSS_TOK *t, float font, const CTUI_WM_CSS_MEDIA *m,
                  float *out) {
  if (t->type == CSS_NUMBER && t->num == 0) {
    *out = 0;
    return 1;
  }
  if (t->type != CSS_DIMENSION) {
    return 0;
  }
  double v = t->num;
  const char *u = t->unit;
  if (!strcmp(u, "px")) {
    *out = (float)v;
  } else if (!strcmp(u, "em")) {
    *out = (float)(v * font);
  } else if (!strcmp(u, "rem")) {
    *out = (float)(v * 16);
  } else if (!strcmp(u, "pt")) {
    *out = (float)(v * 4 / 3);
  } else if (!strcmp(u, "vw")) {
    *out = (float)(v * m->width / 100);
  } else if (!strcmp(u, "vh")) {
    *out = (float)(v * m->height / 100);
  } else if (!strcmp(u, "ex") || !strcmp(u, "ch")) {
    *out = (float)(v * font / 2);
  } else {
    return 0;
  }
  return 1;
}

static int display_of(const char *v, int parent) {
  CSS_LEX lx = {.s = v, .n = strlen(v)};
  CSS_TOK t;
  int outer = -1, inner = -1;
  while (ctui_wm_css_lex(&lx, &t) != CSS_EOF) {
    if (t.type != CSS_IDENT) {
      continue;
    }
    const char *w = t.v;
    if (!strcasecmp(w, "none")) {
      return CTUI_WM_CSS_NONE;
    }
    if (!strcasecmp(w, "contents")) {
      return CTUI_WM_CSS_CONTENTS;
    }
    if (!strcasecmp(w, "inherit")) {
      return parent;
    }
    if (!strcasecmp(w, "initial") || !strcasecmp(w, "unset") ||
        !strcasecmp(w, "revert")) {
      return CTUI_WM_CSS_INLINE;
    }
    if (!strcasecmp(w, "list-item")) {
      inner = CTUI_WM_CSS_LIST_ITEM;
    } else if (!strncasecmp(w, "inline", 6) || !strcasecmp(w, "ruby")) {
      outer = CTUI_WM_CSS_INLINE;
    } else if (!strcasecmp(w, "block") || !strcasecmp(w, "flex") ||
               !strcasecmp(w, "grid") || !strcasecmp(w, "flow-root") ||
               !strcasecmp(w, "flow") || !strcasecmp(w, "table") ||
               !strcasecmp(w, "-webkit-box") || !strcasecmp(w, "-ms-flexbox")) {
      if (outer < 0) {
        outer = CTUI_WM_CSS_BLOCK;
      }
    } else if (!strncasecmp(w, "table-", 6)) {
      inner = CTUI_WM_CSS_TABLE_PART;
    }
  }
  if (outer == CTUI_WM_CSS_INLINE) {
    return CTUI_WM_CSS_INLINE;
  }
  if (inner >= 0) {
    return inner;
  }
  return outer >= 0 ? outer : parent;
}

static float font_size(const char *v, float parent,
                       const CTUI_WM_CSS_MEDIA *m) {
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
  return length(&t, parent, m, &px) ? px : parent;
}

/* the open (or close) quote at depth from a quotes value (NULL / "auto":
 * the typographic ones, the inner pair from the second level on) into buf */
static const char *quote_at(const char *quotes, int depth, int close, char *buf,
                            size_t cap) {
  static const char *const dflt[2][2] = {{"“", "”"}, {"‘", "’"}};
  if (!quotes || !*quotes) {
    return dflt[depth > 0][close];
  }
  CSS_LEX lx = {.s = quotes, .n = strlen(quotes)};
  CSS_TOK t;
  int n = 0, want = -1;
  /* the strings in pairs; past the last pair, the last again */
  while (ctui_wm_css_lex(&lx, &t) != CSS_EOF) {
    if (t.type == CSS_IDENT) {
      return kw(quotes, "none") ? "" : dflt[depth > 0][close];
    }
    if (t.type != CSS_STRING) {
      continue;
    }
    if (n / 2 <= depth && n % 2 == close) {
      snprintf(buf, cap, "%s", t.v);
      want = n;
    }
    n++;
  }
  return want >= 0 && n % 2 == 0 ? buf : "";
}

/* ::before / ::after's content as text into out (appended): 1 if there
 * is some. quotes: the element's quotes value, depth: quotes open around
 * it; *opened: 1 if it opens a quote */
static int content(const char *v, const CTUI_WM_DOM *d, int node,
                   const char *quotes, int depth, int *opened,
                   CTUI_WM_BUF *out) {
  CSS_LEX lx = {.s = v, .n = strlen(v)};
  CSS_TOK t;
  size_t start = out->len;
  char q[sizeof t.v];
  while (ctui_wm_css_lex(&lx, &t) != CSS_EOF) {
    const char *add = NULL;
    if (t.type == CSS_STRING) {
      add = t.v;
    } else if (t.type == CSS_IDENT) {
      if (!strcasecmp(t.v, "none") || !strcasecmp(t.v, "normal")) {
        out->len = start;
        return 0;
      }
      int open = !strcasecmp(t.v, "open-quote");
      int close = !strcasecmp(t.v, "close-quote");
      if (open || close) {
        add =
            quote_at(quotes, depth > 0 ? depth - close : 0, close, q, sizeof q);
      }
      *opened |= open || !strcasecmp(t.v, "no-open-quote");
    } else if (t.type == CSS_FUNCTION) {
      if (!strcasecmp(t.v, "attr")) {
        CSS_TOK a;
        ctui_wm_css_skip_ws(&lx);
        if (ctui_wm_css_lex(&lx, &a) == CSS_IDENT) {
          for (char *c = a.v; *c; c++) {
            *c = (char)tolower((unsigned char)*c);
          }
          add = ctui_wm_dom_attr(d, node, a.v);
        }
      }
      ctui_wm_css_skip_block(&lx, CSS_RPAREN);
    } else if (t.type == CSS_DELIM && t.delim == '/') {
      break; /* the alternative text after it: not shown */
    }
    if (!add) {
      continue;
    }
    /* icon fonts' private-use glyphs mean nothing here */
    for (const char *c = add; *c;) {
      uint32_t cp;
      int k = ctui_utf8_decode(c, &cp);
      if (k <= 0) {
        break;
      }
      if (!((cp >= 0xe000 && cp <= 0xf8ff) || cp >= 0xf0000)) {
        ctui_wm_buf_add(out, c, (size_t)k);
      }
      c += k;
    }
  }
  int any = 0;
  for (size_t i = start; i < out->len; i++) {
    any |= out->s[i] != ' ' && out->s[i] != '\n' && out->s[i] != '\t';
  }
  if (!any) {
    out->len = start;
    if (out->s) {
      out->s[start] = '\0';
    }
  }
  return any;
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

static void apply(CX *c, const CSS_DECL *dl, const CTUI_WM_CSS_SHEET *sh,
                  WORDS *w, VAR **vars, int important) {
  if (dl->important != important) {
    return;
  }
  const char *v = sh->pool.s + dl->value;
  if (dl->prop == P_CUSTOM) {
    *vars = var_new(c, sh->pool.s + dl->name, v, *vars);
  } else {
    w->win[dl->prop] = v;
  }
}

/* e's quotes from the value v (NULL: its parent's, kept) */
static void quotes_set(CX *c, int e, const char *v, const VAR *vars) {
  CTUI_WM_BUF sub = {0};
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
    ctui_wm_buf_add(&c->qtext, v, strlen(v) + 1);
    c->quotes[e] = c->qtext.s ? (uint32_t)at : 0;
  }
  free(sub.s);
}

/* --- per element --- */

static void compute(CX *c, CTUI_WM_CSS_STYLES *out, int e, const WORDS *w,
                    VAR *vars, const CTUI_WM_CSS_STYLE *parent, uint8_t *bold,
                    uint8_t *pbold) {
  CTUI_WM_CSS_STYLE *st = &out->el[e];
  *st = *parent;
  st->display = CTUI_WM_CSS_INLINE;
  st->gone = 0;
  st->before = st->after = 0;
  *bold = *pbold;
  CTUI_WM_BUF buf[P_COUNT];
  const char *v[P_COUNT];
  for (int p = 0; p < P_CUSTOM; p++) {
    v[p] = NULL;
    buf[p] = (CTUI_WM_BUF){0};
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
  const CTUI_WM_CSS_MEDIA *m = c->media;
  if (v[P_DISPLAY]) {
    st->display = (uint8_t)display_of(v[P_DISPLAY], parent->display);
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
                 ? CTUI_WM_CSS_WS_PRE
             : !strcasecmp(t.v, "pre-line") ? CTUI_WM_CSS_WS_PRE_LINE
             : !strcasecmp(t.v, "nowrap")   ? CTUI_WM_CSS_WS_NOWRAP
             : !strcasecmp(t.v, "initial") || !strcasecmp(t.v, "normal") ||
                     !strcasecmp(t.v, "collapse")
                 ? CTUI_WM_CSS_WS_NORMAL
                 : st->ws;
  }
  if (v[P_TEXT_TRANSFORM]) {
    CSS_TOK t;
    first(v[P_TEXT_TRANSFORM], &t);
    st->transform = !strcasecmp(t.v, "uppercase")    ? CTUI_WM_CSS_TT_UPPER
                    : !strcasecmp(t.v, "lowercase")  ? CTUI_WM_CSS_TT_LOWER
                    : !strcasecmp(t.v, "capitalize") ? CTUI_WM_CSS_TT_CAPITALIZE
                    : !strcasecmp(t.v, "none") || !strcasecmp(t.v, "initial")
                        ? CTUI_WM_CSS_TT_NONE
                        : st->transform;
  }
  /* font: the shorthand first, the longhands over it */
  int italic = (st->attr & CTUI_ATTR_ITALIC) != 0;
  int under = (st->attr & CTUI_ATTR_UNDERLINE) != 0;
  int strike = (st->attr & CTUI_ATTR_STRIKE) != 0;
  if (v[P_FONT]) {
    CSS_LEX lx = {.s = v[P_FONT], .n = strlen(v[P_FONT])};
    CSS_TOK t;
    int sized = 0, weight = 0, it = 0;
    while (!sized && ctui_wm_css_lex(&lx, &t) != CSS_EOF) {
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
  if (deco) {
    CSS_LEX lx = {.s = deco, .n = strlen(deco)};
    CSS_TOK t;
    while (ctui_wm_css_lex(&lx, &t) != CSS_EOF) {
      if (t.type != CSS_IDENT) {
        continue;
      }
      if (!strcasecmp(t.v, "none") || !strcasecmp(t.v, "initial")) {
        under = strike = 0;
      } else if (!strcasecmp(t.v, "underline")) {
        under = 1;
      } else if (!strcasecmp(t.v, "line-through")) {
        strike = 1;
      }
    }
  }
  if (!strcmp(ctui_wm_dom_name(c->d, e), "body") && c->base == 0) {
    c->base = st->size > 0 ? st->size : 16;
  }
  float base = c->base > 0 ? c->base : 16;
  st->attr =
      (uint8_t)((*bold || st->size >= base * 1.25f ? CTUI_ATTR_BOLD : 0) |
                (italic ? CTUI_ATTR_ITALIC : 0) |
                (under ? CTUI_ATTR_UNDERLINE : 0) |
                (strike ? CTUI_ATTR_STRIKE : 0) |
                (st->size < base * 0.85f && st->size > 0.5f ? CTUI_ATTR_DIM
                                                            : 0));
  if (v[P_TEXT_ALIGN]) {
    CSS_TOK t;
    first(v[P_TEXT_ALIGN], &t);
    st->align = !strcasecmp(t.v, "center") || !strcasecmp(t.v, "-webkit-center")
                    ? CTUI_WM_CSS_ALIGN_CENTER
                : !strcasecmp(t.v, "right") || !strcasecmp(t.v, "end") ||
                        !strcasecmp(t.v, "-webkit-right")
                    ? CTUI_WM_CSS_ALIGN_END
                : !strcasecmp(t.v, "left") || !strcasecmp(t.v, "start") ||
                        !strcasecmp(t.v, "justify") ||
                        !strcasecmp(t.v, "initial")
                    ? CTUI_WM_CSS_ALIGN_START
                    : st->align;
  }
  const char *ls =
      v[P_LIST_STYLE_TYPE] ? v[P_LIST_STYLE_TYPE] : v[P_LIST_STYLE];
  if (ls) {
    static const struct {
      const char *w;
      int type;
    } types[] = {{"none", CTUI_WM_CSS_LIST_NONE},
                 {"disc", CTUI_WM_CSS_LIST_DISC},
                 {"circle", CTUI_WM_CSS_LIST_CIRCLE},
                 {"square", CTUI_WM_CSS_LIST_SQUARE},
                 {"decimal", CTUI_WM_CSS_LIST_DECIMAL},
                 {"decimal-leading-zero", CTUI_WM_CSS_LIST_DECIMAL},
                 {"lower-alpha", CTUI_WM_CSS_LIST_LOWER_ALPHA},
                 {"lower-latin", CTUI_WM_CSS_LIST_LOWER_ALPHA},
                 {"upper-alpha", CTUI_WM_CSS_LIST_UPPER_ALPHA},
                 {"upper-latin", CTUI_WM_CSS_LIST_UPPER_ALPHA},
                 {"lower-roman", CTUI_WM_CSS_LIST_LOWER_ROMAN},
                 {"upper-roman", CTUI_WM_CSS_LIST_UPPER_ROMAN}};
    CSS_LEX lx = {.s = ls, .n = strlen(ls)};
    CSS_TOK t;
    while (ctui_wm_css_lex(&lx, &t) != CSS_EOF) {
      if (t.type == CSS_FUNCTION) {
        ctui_wm_css_skip_block(&lx, CSS_RPAREN);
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
  if (placed && ((v[P_LEFT] && first(v[P_LEFT], &t) &&
                  length(&t, st->size, m, &x) && x <= -500) ||
                 (v[P_TOP] && first(v[P_TOP], &t) &&
                  length(&t, st->size, m, &x) && x <= -500))) {
    st->gone = 1;
  }
  if (placed && v[P_CLIP] && strstr(v[P_CLIP], "rect")) {
    /* rect(0 0 0 0), rect(1px, 1px, 1px, 1px): nothing left to see */
    CSS_LEX lx = {.s = v[P_CLIP], .n = strlen(v[P_CLIP])};
    int small = 1, n = 0;
    while (ctui_wm_css_lex(&lx, &t) != CSS_EOF) {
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
    float wd, ht;
    CSS_TOK a, b;
    first(v[P_WIDTH], &a);
    first(v[P_HEIGHT], &b);
    if (length(&a, st->size, m, &wd) && length(&b, st->size, m, &ht) &&
        wd <= 1 && ht <= 1) {
      st->gone = 1;
    }
  }
  /* no height and nothing overflowing: a mail's hidden preheader */
  if (v[P_OVERFLOW] && kw(v[P_OVERFLOW], "hidden")) {
    for (int p = P_HEIGHT; p <= P_MAX_HEIGHT; p++) {
      if (v[p] && first(v[p], &t) && length(&t, st->size, m, &x) && x < 0.5f) {
        st->gone = 1;
      }
    }
  }
  if (v[P_OPACITY] && first(v[P_OPACITY], &t) == CSS_NUMBER && t.num <= 0) {
    st->gone = 1;
  }
  if (v[P_TEXT_INDENT] && first(v[P_TEXT_INDENT], &t) &&
      length(&t, st->size, m, &x) && x <= -500) {
    st->gone = 1;
  }
  if (st->display == CTUI_WM_CSS_NONE) {
    st->gone = 1;
  }
  for (int p = 0; p < P_CUSTOM; p++) {
    free(buf[p].s);
  }
}

static void targets(CX *c, CTUI_WM_CSS_STYLES *out, int e,
                    const CTUI_WM_CSS_SHEET *attr_sheet, uint32_t attr_decl,
                    uint32_t attr_n, uint8_t *bold, uint8_t *pbold) {
  const CTUI_WM_DOM *d = c->d;
  /* the candidates: the element's id, classes, tag, and any */
  MATCH stack[256];
  MATCH *mt = stack;
  int nm = 0, cap = 256;
  char key[300];
  const char *keys[64];
  int nkeys = 0;
  const char *id = ctui_wm_dom_attr(d, e, "id");
  char idkey[300];
  if (id && *id) {
    snprintf(idkey, sizeof idkey, "#%s", id);
    keys[nkeys++] = idkey;
  }
  char classes[64][128];
  int ncls = 0;
  const char *cls = ctui_wm_dom_attr(d, e, "class");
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
  snprintf(key, sizeof key, "%s", ctui_wm_dom_name(d, e));
  keys[nkeys++] = key;
  keys[nkeys++] = "*";
  for (int k = 0; k < nkeys; k++) {
    BUCKET *b = bucket(c, keys[k], 0);
    for (int i = 0; b && i < b->n; i++) {
      const IR *ir = &c->ir[b->ir[i]];
      if (!ctui_wm_css_complex_match(ir->r->x, d, e)) {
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
  int pe_of[3] = {PE_NONE, PE_BEFORE, PE_AFTER};
  WORDS w[3];
  memset(w, 0, sizeof w);
  int parent = d->nodes[e].parent;
  VAR *vars = parent >= 0 ? c->vars[parent] : NULL;
  VAR *pvars[3] = {vars, NULL, NULL};
  /* HTML's align= on blocks and cells: under any rule's text-align */
  const char *al = ctui_wm_dom_attr(d, e, "align");
  static const char *const aligns[] = {"p",  "div", "h1", "h2", "h3", "h4",
                                       "h5", "h6",  "td", "th", "tr", NULL};
  int aligned = 0;
  for (const char *const *k = aligns; al && *k && !aligned; k++) {
    aligned = !strcmp(ctui_wm_dom_name(d, e), *k);
  }
  for (int imp = 0; imp < 2; imp++) {
    for (int i = 0; i < nm; i++) {
      if (!imp && aligned && mt[i].ir->origin == 1) {
        w[0].win[P_TEXT_ALIGN] = al;
        aligned = 0;
      }
      const CSS_RULE *r = mt[i].ir->r;
      for (int k = 0; k < 3; k++) {
        if (r->x->pe != pe_of[k]) {
          continue;
        }
        for (uint32_t dl = r->decl; dl < r->decl + r->ndecl; dl++) {
          apply(c, &mt[i].ir->sh->decls[dl], mt[i].ir->sh, &w[k],
                k ? &pvars[k] : &vars, imp);
        }
      }
    }
    if (!imp && aligned) {
      w[0].win[P_TEXT_ALIGN] = al;
      aligned = 0;
    }
    for (uint32_t dl = attr_decl; dl < attr_decl + attr_n; dl++) {
      apply(c, &attr_sheet->decls[dl], attr_sheet, &w[0], &vars, imp);
    }
  }
  if (mt != stack) {
    free(mt);
  }
  c->vars[e] = vars;
  const CTUI_WM_CSS_STYLE *ps = &out->el[parent >= 0 ? parent : 0];
  compute(c, out, e, &w[0], vars, ps, bold, pbold);
  CTUI_WM_CSS_STYLE *st = &out->el[e];
  int pq = parent >= 0 ? parent : 0;
  c->quotes[e] = c->quotes[pq];
  quotes_set(c, e, w[0].win[P_QUOTES], vars);
  const char *quotes = c->quotes[e] ? c->qtext.s + c->quotes[e] : NULL;
  int depth = c->qdepth[pq], opened = 0;
  for (int k = 1; k < 3 && !st->gone; k++) {
    const char *cv = w[k].win[P_CONTENT];
    if (!cv) {
      continue;
    }
    CTUI_WM_BUF sub = {0};
    if (strstr(cv, "var(") && subst(cv, vars, &sub, 0) == 0 && sub.s) {
      cv = sub.s;
    }
    size_t at = out->text.len;
    /* ::after closes what ::before opened */
    if (content(cv, d, e, quotes, k == 1 ? depth : depth + opened, &opened,
                &out->text)) {
      ctui_wm_buf_add(&out->text, "", 1);
      if (k == 1) {
        st->before = (uint32_t)at;
      } else {
        st->after = (uint32_t)at;
      }
    }
    free(sub.s);
  }
  c->qdepth[e] = (uint8_t)(depth + (opened && depth < 255));
}

void ctui_wm_css_styles_free(CTUI_WM_CSS_STYLES *st) {
  free(st->el);
  free(st->text.s);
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
  for (int i = 0; i < c->nblocks; i++) {
    free(c->blocks[i]);
  }
  free(c->blocks);
}

int ctui_wm_css_cascade(const CTUI_WM_DOM *d, CTUI_WM_CSS_SHEET *const *sheets,
                        int nsheets, const CTUI_WM_CSS_MEDIA *media,
                        CTUI_WM_CSS_STYLES *out) {
  memset(out, 0, sizeof *out);
  CTUI_WM_CSS_MEDIA m =
      media ? *media : (CTUI_WM_CSS_MEDIA){.width = 640, .height = 400};
  CTUI_WM_CSS_SHEET *ua = ctui_wm_css_sheet_parse(UA, sizeof UA - 1, &m);
  CTUI_WM_CSS_SHEET **all = malloc(sizeof *all * (size_t)(nsheets + 1));
  int n = 0;
  if (all) {
    all[n++] = ua;
    for (int i = 0; i < nsheets; i++) {
      all[n++] = sheets[i];
    }
  }
  CX c = {.d = d, .media = &m};
  /* the style attributes: a sheet of their own, declarations only */
  CTUI_WM_CSS_SHEET *attrs = calloc(1, sizeof *attrs);
  out->el = calloc((size_t)d->nnodes, sizeof *out->el);
  uint8_t *bold = calloc((size_t)d->nnodes, 1);
  c.vars = calloc((size_t)d->nnodes, sizeof *c.vars);
  c.quotes = calloc((size_t)d->nnodes, sizeof *c.quotes);
  c.qdepth = calloc((size_t)d->nnodes, 1);
  /* offset 0 = auto */
  ctui_wm_buf_add(&c.qtext, "", 1);
  if (!ua || !all || !attrs || !out->el || !bold || !c.vars || !c.quotes ||
      !c.qdepth || !c.qtext.s || index_rules(&c, all, n) != 0) {
    free(all);
    ctui_wm_css_sheet_free(ua);
    ctui_wm_css_sheet_free(attrs);
    free(bold);
    cx_free(&c);
    ctui_wm_css_styles_free(out);
    return -1;
  }
  ctui_wm_buf_add(&attrs->pool, "", 1);
  ctui_wm_buf_add(&out->text, "", 1);
  out->n = d->nnodes;
  out->el[0] = (CTUI_WM_CSS_STYLE){.display = CTUI_WM_CSS_BLOCK, .size = 16};
  for (int e = 1; e < d->nnodes; e++) {
    const CTUI_WM_DOM_NODE *x = &d->nodes[e];
    if (x->type != CTUI_WM_DOM_ELEM) {
      out->el[e] = out->el[x->parent];
      out->el[e].before = out->el[e].after = 0;
      c.vars[e] = c.vars[x->parent];
      c.quotes[e] = c.quotes[x->parent];
      c.qdepth[e] = c.qdepth[x->parent];
      continue;
    }
    const char *style = ctui_wm_dom_attr(d, e, "style");
    uint32_t an = 0, a0 = 0;
    if (style && *style) {
      a0 = ctui_wm_css_decls(attrs, style, strlen(style), &an);
    }
    targets(&c, out, e, attrs, a0, an, &bold[e], &bold[x->parent]);
    /* a gone parent takes its children along */
    if (out->el[x->parent].gone) {
      out->el[e].gone = 1;
    }
  }
  ctui_logf(E_DBG, "[CTUI_WM:MARKUP] - cascade: %d nodes, %d rules @ tick %d\n",
            d->nnodes, c.nir, ctui_tick_advance());
  free(all);
  ctui_wm_css_sheet_free(ua);
  ctui_wm_css_sheet_free(attrs);
  free(bold);
  cx_free(&c);
  if (!out->text.s) {
    ctui_wm_css_styles_free(out);
    return -1;
  }
  return 0;
}

/* word one of v's blank-separated words (any case) */
static int word_in(const char *v, const char *word) {
  size_t k = strlen(word);
  while (*v) {
    v += strspn(v, " \t\n\r\f");
    size_t n = strcspn(v, " \t\n\r\f");
    if (n == k && !strncasecmp(v, word, k)) {
      return 1;
    }
    v += n;
  }
  return 0;
}

/* a <style> or <link> d's page takes its sheet from: 1 = a <style>, 2 = a
 * linked sheet, 0 = neither (another type, media that doesn't match, an
 * alternate or disabled sheet) */
static int sheet_el(const CTUI_WM_DOM *d, int e, const CTUI_WM_CSS_MEDIA *m) {
  if (d->nodes[e].type != CTUI_WM_DOM_ELEM) {
    return 0;
  }
  const char *nm = ctui_wm_dom_name(d, e);
  int kind = !strcmp(nm, "style") ? 1 : !strcmp(nm, "link") ? 2 : 0;
  if (kind == 2) {
    const char *rel = ctui_wm_dom_attr(d, e, "rel");
    const char *href = ctui_wm_dom_attr(d, e, "href");
    if (!rel || !href || !*href || !word_in(rel, "stylesheet") ||
        word_in(rel, "alternate") || ctui_wm_dom_attr(d, e, "disabled")) {
      return 0;
    }
  }
  const char *type = ctui_wm_dom_attr(d, e, "type");
  const char *med = ctui_wm_dom_attr(d, e, "media");
  if (!kind || (type && *type && strcasecmp(type, "text/css")) ||
      (med && !ctui_wm_css_media_match(med, strlen(med), m))) {
    return 0;
  }
  return kind;
}

/* a <style>'s text onto b */
static void style_text(const CTUI_WM_DOM *d, int e, CTUI_WM_BUF *b) {
  for (int t = d->nodes[e].first; t >= 0; t = d->nodes[t].next) {
    if (d->nodes[t].type == CTUI_WM_DOM_TEXT) {
      ctui_wm_buf_add(b, d->src + d->nodes[t].off, d->nodes[t].len);
    }
  }
  ctui_wm_buf_add(b, "\n", 1);
}

CTUI_WM_CSS_SHEET *ctui_wm_css_page_sheet(const CTUI_WM_DOM *d,
                                          const CTUI_WM_CSS_MEDIA *media) {
  CTUI_WM_CSS_MEDIA m =
      media ? *media : (CTUI_WM_CSS_MEDIA){.width = 640, .height = 400};
  CTUI_WM_BUF all = {0};
  for (int e = 1; e < d->nnodes; e++) {
    if (sheet_el(d, e, &m) == 1) {
      style_text(d, e, &all);
    }
  }
  if (!all.s) {
    return NULL;
  }
  CTUI_WM_CSS_SHEET *sh = ctui_wm_css_sheet_parse(all.s, all.len, media);
  free(all.s);
  return sh;
}

/* @import chains followed this deep, this many imported sheets a page */
#define IMPORT_DEPTH 8
#define IMPORT_MAX 64

/* the page's sheets as they're gathered */
typedef struct {
  CTUI_WM_CSS_SHEET **list;
  int n, cap;
  int imported;
  const CTUI_WM_CSS_MEDIA *media;
  const CTUI_WM_CSS_LINKED *linked;
  const char *chain[IMPORT_DEPTH]; /* the importing sheets' URLs */
} GATHER;

/* sh onto the list (NULL: nothing); -1 without memory (sh freed) */
static int sheets_add(GATHER *g, CTUI_WM_CSS_SHEET *sh) {
  if (!sh) {
    return 0;
  }
  if (g->n == g->cap) {
    int c = g->cap ? g->cap * 2 : 8;
    CTUI_WM_CSS_SHEET **l = realloc(g->list, sizeof *l * (size_t)c);
    if (!l) {
      ctui_wm_css_sheet_free(sh);
      return -1;
    }
    g->list = l;
    g->cap = c;
  }
  g->list[g->n++] = sh;
  return 0;
}

static int sheet_gather(GATHER *g, const char *text, size_t len,
                        const char *from, int depth);

/* sh's imports (sh got from from; NULL = the page), then sh, onto the
 * list: what an @import brings comes before the rules after it */
static int imports_then(GATHER *g, CTUI_WM_CSS_SHEET *sh, const char *from,
                        int depth) {
  if (depth < IMPORT_DEPTH) {
    g->chain[depth] = from;
  }
  for (int i = 0; i < sh->nimports && g->linked && depth < IMPORT_DEPTH &&
                  g->imported < IMPORT_MAX;
       i++) {
    size_t len = 0;
    const char *url = NULL;
    const char *text = g->linked->get(g->linked->ctx, from,
                                      sh->pool.s + sh->imports[i], &len, &url);
    /* a sheet importing itself, or one that imports it */
    for (int k = 0; text && url && k <= depth; k++) {
      text = g->chain[k] && !strcmp(g->chain[k], url) ? NULL : text;
    }
    if (text) {
      g->imported++;
      if (sheet_gather(g, text, len, url, depth + 1) != 0) {
        ctui_wm_css_sheet_free(sh);
        return -1;
      }
    }
  }
  return sheets_add(g, sh);
}

/* text's sheet, imports first, onto the list */
static int sheet_gather(GATHER *g, const char *text, size_t len,
                        const char *from, int depth) {
  CTUI_WM_CSS_SHEET *sh = ctui_wm_css_sheet_parse(text, len, g->media);
  return sh ? imports_then(g, sh, from, depth) : -1;
}

/* the <style>s gathered so far as one sheet onto the list */
static int styles_flush(GATHER *g, CTUI_WM_BUF *b) {
  if (!b->s) {
    return 0;
  }
  int rc = sheet_gather(g, b->s, b->len, NULL, 0);
  free(b->s);
  *b = (CTUI_WM_BUF){0};
  return rc;
}

/* an @import in s[0..n), any case */
static int has_import(const char *s, size_t n) {
  for (size_t i = 0; i + 7 <= n; i++) {
    if (s[i] == '@' && !strncasecmp(s + i + 1, "import", 6)) {
      return 1;
    }
  }
  return 0;
}

int ctui_wm_css_page_sheets(const CTUI_WM_DOM *d,
                            const CTUI_WM_CSS_MEDIA *media,
                            const CTUI_WM_CSS_LINKED *linked,
                            CTUI_WM_CSS_SHEET ***out) {
  CTUI_WM_CSS_MEDIA m =
      media ? *media : (CTUI_WM_CSS_MEDIA){.width = 640, .height = 400};
  GATHER g = {.media = &m, .linked = linked};
  int rc = 0;
  CTUI_WM_BUF styles = {0};
  for (int e = 1; e < d->nnodes && rc == 0; e++) {
    int kind = sheet_el(d, e, &m);
    if (kind == 1) {
      /* <style>s in a row are one sheet, but one with an @import starts
       * its own (an @import only counts at a sheet's top) */
      CTUI_WM_BUF one = {0};
      style_text(d, e, &one);
      if (one.s && has_import(one.s, one.len)) {
        rc = styles_flush(&g, &styles);
      }
      if (one.s) {
        ctui_wm_buf_add(&styles, one.s, one.len);
      }
      free(one.s);
      continue;
    }
    size_t len = 0;
    const char *url = NULL;
    const char *text =
        kind == 2 && linked
            ? linked->get(linked->ctx, NULL, ctui_wm_dom_attr(d, e, "href"),
                          &len, &url)
            : NULL;
    if (!text) {
      continue;
    }
    /* each sheet its own: one cut short can't swallow the next */
    rc = styles_flush(&g, &styles);
    if (rc == 0) {
      rc = sheet_gather(&g, text, len, url, 0);
    }
  }
  if (rc == 0) {
    rc = styles_flush(&g, &styles);
  }
  free(styles.s);
  if (rc != 0) {
    ctui_wm_css_sheets_free(g.list, g.n);
    *out = NULL;
    return -1;
  }
  *out = g.list;
  return g.n;
}

void ctui_wm_css_sheets_free(CTUI_WM_CSS_SHEET **sheets, int n) {
  for (int i = 0; i < n; i++) {
    ctui_wm_css_sheet_free(sheets[i]);
  }
  free(sheets);
}
