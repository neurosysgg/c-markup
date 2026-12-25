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

static int shows(const IR *entry);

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

static uint32_t hash(const char *text) {
  uint32_t hash = 2166136261u;
  for (; *text; text++) {
    hash = (hash ^ (unsigned char)*text) * 16777619u;
  }

  return hash;
}

static BUCKET *bucket(CX *cascade, const char *key, int make) {
  uint32_t i = hash(key) & (uint32_t)(cascade->nb - 1);
  for (;;) {
    BUCKET *slot = &cascade->b[i];
    if (!slot->key) {
      if (!make || !(slot->key = strdup(key))) {
        return NULL;
      }

      return slot;
    }

    if (!strcmp(slot->key, key)) {
      return slot;
    }

    i = (i + 1) & (uint32_t)(cascade->nb - 1);
  }
}

/* an attribute value's keys in the index (the filter lists' hiding:
 * hundreds of a[href^="https://ad.example/"]): "@NAME:" and the scheme
 * and host when v names them whole (a '/' after the host), "@NAME^" and
 * its first VALUE_KEY bytes when it's that long. A value starting with
 * another has the same keys as far as the other's go, so a rule keyed by
 * its [NAME^=v] or [NAME=v] is found from each element it can match.
 * How many keys (0-2) into first_key, second_key */
#define VALUE_KEY 16
#define ATTR_KEYS 96 /* an element's attributes' keys looked up, at most */
static int value_keys(const char *name, const char *value, char *first_key,
                      char *second_key, size_t cap) {
  int nkeys = 0;
  const char *host = !strncmp(value, "https://", 8)  ? value + 8
                     : !strncmp(value, "http://", 7) ? value + 7
                                                     : NULL;
  const char *slash = host ? strchr(host, '/') : NULL;

  if (slash && slash > host &&
      snprintf(first_key, cap, "@%s:%.*s", name, (int)(slash - value), value) <
          (int)cap) {
    nkeys++;
  }

  if (strlen(value) >= VALUE_KEY &&
      snprintf(nkeys ? second_key : first_key, cap, "@%s^%.*s", name, VALUE_KEY,
               value) < (int)cap) {
    nkeys++;
  }

  return nkeys;
}

/* the rightmost compound's most telling part: an id, a class, an
 * attribute's value, a tag, an attribute's name, or none ("*") */
static void key_of(const SEL_COMPLEX *complex, char *key, size_t cap) {
  const SEL_COMPOUND *compound = &complex->c[0];
  for (int i = 0; i < compound->ns; i++) {
    if (compound->s[i].kind == SEL_ID) {
      snprintf(key, cap, "#%s", compound->s[i].name);
      return;
    }
  }

  for (int i = 0; i < compound->ns; i++) {
    if (compound->s[i].kind == SEL_CLASS) {
      snprintf(key, cap, ".%s", compound->s[i].name);
      return;
    }
  }

  const SEL_SIMPLE *attr = NULL;
  for (int i = 0; i < compound->ns; i++) {
    const SEL_SIMPLE *simple = &compound->s[i];
    if (simple->kind != SEL_ATTR) {
      continue;
    }

    char second_key[256];
    /* the narrower of its keys: the host's when it names one */
    if ((simple->op == SEL_OP_PREFIX || simple->op == SEL_OP_EQ) &&
        !simple->icase && simple->value &&
        value_keys(simple->name, simple->value, key, second_key, cap)) {
      return;
    }

    attr = attr ? attr : simple;
  }

  if (compound->tag) {
    snprintf(key, cap, "%s", compound->tag);
  }

  else if (attr) {
    snprintf(key, cap, "[%s", attr->name);
  }

  else {
    snprintf(key, cap, "*");
  }
}

static int index_rules(CX *cascade, CMARKUP_CSS_SHEET *const *sheets,
                       int nsheets) {
  int total = 0;
  for (int i = 0; i < nsheets; i++) {
    total += sheets[i] ? sheets[i]->nrules : 0;
  }

  cascade->ir = calloc((size_t)(total ? total : 1), sizeof *cascade->ir);
  cascade->nb = 64;

  while (cascade->nb < total * 2) {
    cascade->nb *= 2;
  }

  cascade->b = calloc((size_t)cascade->nb, sizeof *cascade->b);
  if (!cascade->ir || !cascade->b) {
    return -1;
  }

  uint32_t seq = 0;
  for (int i = 0; i < nsheets; i++) {
    const CMARKUP_CSS_SHEET *sheet = sheets[i];
    for (int r = 0; sheet && r < sheet->nrules; r++) {
      if (sheet->rules[r].x->nc == 0) {
        continue;
      }

      char key[256];
      key_of(sheet->rules[r].x, key, sizeof key);
      BUCKET *slot = bucket(cascade, key, 1);

      if (!slot) {
        return -1;
      }

      if (slot->n == slot->cap) {
        int cap = slot->cap ? slot->cap * 2 : 4;
        int *grown = realloc(slot->ir, (size_t)cap * sizeof *grown);

        if (!grown) {
          return -1;
        }

        slot->ir = grown;
        slot->cap = cap;
      }

      cascade->ir[cascade->nir] = (IR){.r = &sheet->rules[r],
                                       .sh = sheet,
                                       .origin = i == 0        ? 0
                                                 : sheet->user ? 2
                                                               : 1,
                                       .seq = seq + sheet->rules[r].order};
      IR *entry = &cascade->ir[cascade->nir];

      /* (one with nothing the terminal honours changes nothing) */
      if (entry->r->ndecl && cmarkup_css_complex_hover(entry->r->x)) {
        entry->still = (uint8_t)shows(entry);
        entry->live = !entry->still;
      }

      slot->ir[slot->n++] = cascade->nir++;
    }

    seq += sheet ? (uint32_t)sheet->nrules + 1 : 0;
  }

  return 0;
}

static VAR *var_new(CX *cascade, const char *name, const char *value,
                    VAR *next) {
  if (cascade->npool == cascade->cpool) {
    VAR **blocks = realloc(cascade->blocks,
                           (size_t)(cascade->nblocks + 1) * sizeof *blocks);
    if (!blocks) {
      return next;
    }

    cascade->blocks = blocks;
    if (!(blocks[cascade->nblocks] = malloc(256 * sizeof(VAR)))) {
      return next;
    }

    cascade->pool = blocks[cascade->nblocks++];
    cascade->npool = 0;
    cascade->cpool = 256;
  }

  VAR *var = &cascade->pool[cascade->npool++];
  *var = (VAR){.name = name, .value = value, .next = next};
  return var;
}

static const char *var_get(const VAR *var, const char *name, size_t name_len) {
  for (; var; var = var->next) {
    if (strlen(var->name) == name_len && !memcmp(var->name, name, name_len)) {
      return var->value;
    }
  }

  return NULL;
}

/* text with its var()s filled in from vars, into out; 0, or -1 if one had
 * neither a value nor a fallback (the declaration is then invalid) */
static int subst(const char *text, const VAR *vars, CTUI_BUF *out, int depth) {
  if (depth > MAX_VAR_DEPTH) {
    return -1;
  }

  const char *at = text;
  while (*at) {
    const char *found = strstr(at, "var(");
    if (!found || (found > text &&
                   (isalnum((unsigned char)found[-1]) || found[-1] == '-'))) {
      if (!found) {
        ctui_buf_add(out, at, strlen(at));
        break;
      }

      ctui_buf_add(out, at, (size_t)(found - at) + 4);
      at = found + 4;
      continue;
    }

    ctui_buf_add(out, at, (size_t)(found - at));
    const char *name = found + 4;

    while (*name == ' ' || *name == '\t' || *name == '\n') {
      name++;
    }

    const char *name_end = name;
    while (*name_end && *name_end != ',' && *name_end != ')' &&
           *name_end != ' ' && *name_end != '\t' && *name_end != '\n') {
      name_end++;
    }

    /* its end: the matching ')' */
    const char *end = name_end;
    int parens = 1;
    const char *fallback = NULL;

    for (; *end; end++) {
      if (*end == '(') {
        parens++;
      }

      else if (*end == ')' && --parens == 0) {
        break;
      }

      else if (*end == ',' && parens == 1 && !fallback) {
        fallback = end + 1;
      }
    }

    const char *value = var_get(vars, name, (size_t)(name_end - name));
    if (value) {
      if (subst(value, vars, out, depth + 1) != 0) {
        return -1;
      }
    }

    else if (fallback) {
      char *fallback_copy = strndup(fallback, (size_t)(end - fallback));
      int result =
          fallback_copy ? subst(fallback_copy, vars, out, depth + 1) : -1;

      free(fallback_copy);
      if (result != 0) {
        return -1;
      }
    }

    else {
      return -1;
    }

    at = *end ? end + 1 : end;
  }

  ctui_buf_add(out, "", 0);
  return 0;
}

/* --- values --- */

typedef struct {
  const char *win[P_COUNT]; /* the last word on each, NULL = none */
} WORDS;

/* the first token of value that isn't white space */
static int first(const char *value, CSS_TOK *token) {
  CSS_LEX lex = {.s = value, .n = strlen(value)};
  cmarkup_css_skip_ws(&lex);
  return cmarkup_css_lex(&lex, token);
}

static int kw(const char *value, const char *word) {
  CSS_TOK token;
  return first(value, &token) == CSS_IDENT && !strcasecmp(token.v, word);
}

/* display value's kind (CMARKUP_CSS_*), *atomic set for an inline box of
 * its own (inline-block, inline-flex, ...) */
static int display_of(const char *value, int parent, uint8_t *atomic) {
  CSS_LEX lex = {.s = value, .n = strlen(value)};
  CSS_TOK token;
  int outer = -1;
  int inner = -1;

  while (cmarkup_css_lex(&lex, &token) != CSS_EOF) {
    if (token.type != CSS_IDENT) {
      continue;
    }

    const char *word = token.v;
    if (!strcasecmp(word, "none")) {
      return CMARKUP_CSS_NONE;
    }

    if (!strcasecmp(word, "contents")) {
      return CMARKUP_CSS_CONTENTS;
    }

    if (!strcasecmp(word, "inherit")) {
      return parent;
    }

    if (!strcasecmp(word, "initial") || !strcasecmp(word, "unset") ||
        !strcasecmp(word, "revert")) {
      return CMARKUP_CSS_INLINE;
    }

    if (!strcasecmp(word, "list-item")) {
      inner = CMARKUP_CSS_LIST_ITEM;
    }

    else if (!strncasecmp(word, "inline", 6) || !strcasecmp(word, "ruby")) {
      outer = CMARKUP_CSS_INLINE;
      *atomic = word[6] == '-';
    }

    else if (!strcasecmp(word, "block") || !strcasecmp(word, "flex") ||
             !strcasecmp(word, "grid") || !strcasecmp(word, "flow-root") ||
             !strcasecmp(word, "flow") || !strcasecmp(word, "table") ||
             !strcasecmp(word, "-webkit-box") ||
             !strcasecmp(word, "-ms-flexbox")) {
      if (outer < 0) {
        outer = CMARKUP_CSS_BLOCK;
      }
    }

    else if (!strncasecmp(word, "table-", 6)) {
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
static int deco_style(const char *word, unsigned *style) {
  static const struct {
    const char *name;
    unsigned style;
  } known[] = {{"solid", CTUI_UL_SINGLE},
               {"double", CTUI_UL_DOUBLE},
               {"wavy", CTUI_UL_CURLY},
               {"dotted", CTUI_UL_DOTTED},
               {"dashed", CTUI_UL_DASHED}};
  for (size_t i = 0; i < sizeof known / sizeof *known; i++) {
    if (!strcasecmp(word, known[i].name)) {
      *style = known[i].style;
      return 1;
    }
  }

  return 0;
}

static float font_size(const char *value, float parent,
                       const CMARKUP_CSS_MEDIA *media) {
  static const struct {
    const char *w;
    float px;
  } sizes[] = {{"xx-small", 9},  {"x-small", 10},  {"small", 13},
               {"medium", 16},   {"large", 18},    {"x-large", 24},
               {"xx-large", 32}, {"xxx-large", 48}};
  CSS_TOK token;
  int type = first(value, &token);

  if (type == CSS_IDENT) {
    for (size_t i = 0; i < sizeof sizes / sizeof *sizes; i++) {
      if (!strcasecmp(token.v, sizes[i].w)) {
        return sizes[i].px;
      }
    }

    if (!strcasecmp(token.v, "smaller")) {
      return parent / 1.2f;
    }

    if (!strcasecmp(token.v, "larger")) {
      return parent * 1.2f;
    }

    return parent;
  }

  if (type == CSS_PERCENT) {
    return (float)(token.num * parent / 100);
  }

  float px;
  return cmarkup_css_length(&token, parent, media, &px) ? px : parent;
}

/* the words for one target of an element (the element or a
 * pseudo-element) put into their cascade order and applied */
typedef struct {
  const IR *ir;
  uint32_t spec;
} MATCH;

static int by_order(const void *a, const void *b) {
  const MATCH *left = a;
  const MATCH *right = b;

  if (left->ir->origin != right->ir->origin) {
    return left->ir->origin - right->ir->origin;
  }

  if (left->spec != right->spec) {
    return left->spec < right->spec ? -1 : 1;
  }

  return left->ir->seq < right->ir->seq ? -1 : left->ir->seq > right->ir->seq;
}

static void apply(CX *cascade, const CSS_DECL *decl,
                  const CMARKUP_CSS_SHEET *sheet, WORDS *words, VAR **vars,
                  int important) {
  if (decl->important != important) {
    return;
  }

  const char *value = sheet->pool.s + decl->value;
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

  if (decl->prop == P_CUSTOM) {
    *vars = var_new(cascade, sheet->pool.s + decl->name, value, *vars);
    return;
  }

  words->win[decl->prop] = value;
  for (size_t i = 0; i < sizeof longhands / sizeof *longhands; i++) {
    for (int k = 1; longhands[i][0] == (int)decl->prop && longhands[i][k] >= 0;
         k++) {
      words->win[longhands[i][k]] = NULL;
    }
  }
}

/* elem's quotes from value (NULL: its parent's, kept) */
static void quotes_set(CX *cascade, int elem, const char *value,
                       const VAR *vars) {
  CTUI_BUF sub = {0};
  if (value && strstr(value, "var(")) {
    value = subst(value, vars, &sub, 0) == 0 ? sub.s : NULL;
  }

  if (!value || kw(value, "inherit") || kw(value, "unset") ||
      kw(value, "revert") || kw(value, "revert-layer")) {
    free(sub.s);
    return;
  }

  if (kw(value, "auto") || kw(value, "initial") || kw(value, "match-parent")) {
    cascade->quotes[elem] = 0;
  }

  else {
    size_t at = cascade->qtext.len;
    ctui_buf_add(&cascade->qtext, value, strlen(value) + 1);
    cascade->quotes[elem] = cascade->qtext.s ? (uint32_t)at : 0;
  }

  free(sub.s);
}

/* counter-reset, -increment, -set from words applied, new ones covering
 * scope's subtree */
static void counters(CX *cascade, const WORDS *words, const VAR *vars,
                     int scope) {
  CTUI_BUF sub[3] = {{0}, {0}, {0}};
  const char *values[3];

  for (int i = 0; i < 3; i++) {
    values[i] = words->win[P_COUNTER_RESET + i];
    if (values[i] && strstr(values[i], "var(")) {
      values[i] = subst(values[i], vars, &sub[i], 0) == 0 ? sub[i].s : NULL;
    }
  }

  if (values[0] || values[1] || values[2]) {
    cmarkup_css_counters_apply(&cascade->cnt, scope, values[0], values[1],
                               values[2]);
  }

  for (int i = 0; i < 3; i++) {
    free(sub[i].s);
  }
}

/* --- per element --- */

/* a list of 1-4 values (border-color's) into values, a function's call
 * whole: how many */
static int side_values(const char *value, char values[4][96]) {
  CSS_LEX lex = {.s = value, .n = strlen(value)};
  CSS_TOK token;
  int count = 0;

  while (count < 4 && cmarkup_css_lex(&lex, &token) != CSS_EOF) {
    if (token.type == CSS_WS) {
      continue;
    }

    size_t from = token.start;
    if (token.type == CSS_FUNCTION) {
      cmarkup_css_skip_block(&lex, CSS_RPAREN);
    }

    size_t to = lex.at;
    snprintf(values[count++], sizeof values[0], "%.*s", (int)(to - from),
             value + from);
  }

  return count;
}

static void compute(CX *cascade, CMARKUP_CSS_STYLES *out, int elem,
                    const WORDS *words, VAR *vars,
                    const CMARKUP_CSS_STYLE *parent, uint8_t *bold,
                    uint8_t *parent_bold) {
  CMARKUP_CSS_STYLE *style = &out->el[elem];
  *style = *parent;
  style->display = CMARKUP_CSS_INLINE;
  style->atomic = 0;
  style->gone = 0;
  style->before = style->after = 0;
  style->marker = style->marker_rgb = 0;
  style->marker_none = 0;
  *bold = *parent_bold;
  CTUI_BUF buf[P_COUNT];
  const char *values[P_COUNT];

  for (int prop = 0; prop < P_CUSTOM; prop++) {
    values[prop] = NULL;
    buf[prop] = (CTUI_BUF){0};

    if (!words->win[prop]) {
      continue;
    }

    if (!strstr(words->win[prop], "var(")) {
      values[prop] = words->win[prop];
    }

    else if (subst(words->win[prop], vars, &buf[prop], 0) == 0 && buf[prop].s) {
      values[prop] = buf[prop].s;
    }

    /* inherit / unset on an inherited property: the parent's, as is */
    if (values[prop] &&
        (kw(values[prop], "inherit") || kw(values[prop], "unset") ||
         kw(values[prop], "revert") || kw(values[prop], "revert-layer"))) {
      values[prop] = prop == P_DISPLAY ? values[prop] : NULL;
    }
  }

  const CMARKUP_CSS_MEDIA *media = cascade->media;
  if (values[P_DISPLAY]) {
    style->display =
        (uint8_t)display_of(values[P_DISPLAY], parent->display, &style->atomic);
  }

  if (values[P_VISIBILITY]) {
    style->hidden = kw(values[P_VISIBILITY], "hidden") ||
                    kw(values[P_VISIBILITY], "collapse");
  }

  if (values[P_WHITE_SPACE]) {
    CSS_TOK token;
    first(values[P_WHITE_SPACE], &token);
    style->ws =
        !strcasecmp(token.v, "pre") || !strcasecmp(token.v, "pre-wrap") ||
                !strcasecmp(token.v, "break-spaces") ||
                !strcasecmp(token.v, "preserve")
            ? CMARKUP_CSS_WS_PRE
        : !strcasecmp(token.v, "pre-line") ? CMARKUP_CSS_WS_PRE_LINE
        : !strcasecmp(token.v, "nowrap")   ? CMARKUP_CSS_WS_NOWRAP
        : !strcasecmp(token.v, "initial") || !strcasecmp(token.v, "normal") ||
                !strcasecmp(token.v, "collapse")
            ? CMARKUP_CSS_WS_NORMAL
            : style->ws;
  }

  if (values[P_TEXT_TRANSFORM]) {
    CSS_TOK token;
    first(values[P_TEXT_TRANSFORM], &token);
    style->transform =
        !strcasecmp(token.v, "uppercase")    ? CMARKUP_CSS_TT_UPPER
        : !strcasecmp(token.v, "lowercase")  ? CMARKUP_CSS_TT_LOWER
        : !strcasecmp(token.v, "capitalize") ? CMARKUP_CSS_TT_CAPITALIZE
        : !strcasecmp(token.v, "none") || !strcasecmp(token.v, "initial")
            ? CMARKUP_CSS_TT_NONE
            : style->transform;
  }

  /* font: the shorthand first, the longhands over it */
  int italic = (style->attr & CTUI_ATTR_ITALIC) != 0;
  int under = (style->attr & CTUI_ATTR_UNDERLINE) != 0;
  int strike = (style->attr & CTUI_ATTR_STRIKE) != 0;
  int blink = (style->attr & CMARKUP_CSS_ATTR_BLINK) != 0;
  unsigned ul_style = CMARKUP_CSS_UL_STYLE(style->attr);

  if (values[P_FONT]) {
    CSS_LEX lex = {.s = values[P_FONT], .n = strlen(values[P_FONT])};
    CSS_TOK token;
    int sized = 0;
    int weight = 0;
    int is_italic = 0;

    while (!sized && cmarkup_css_lex(&lex, &token) != CSS_EOF) {
      if (token.type == CSS_IDENT) {
        if (!strcasecmp(token.v, "bold") || !strcasecmp(token.v, "bolder")) {
          weight = 1;
        }

        else if (!strcasecmp(token.v, "italic") ||
                 !strcasecmp(token.v, "oblique")) {
          is_italic = 1;
        }

        else if (strcasecmp(token.v, "normal") &&
                 strcasecmp(token.v, "lighter") &&
                 strcasecmp(token.v, "small-caps")) {
          char one[64];
          snprintf(one, sizeof one, "%s", token.v);
          float px = font_size(one, parent->size, media);

          if (px != parent->size || !strcasecmp(token.v, "medium")) {
            style->size = px;
            sized = 1;
          }

          else {
            break; /* a family name, or a system font: not ours */
          }
        }
      }

      else if (token.type == CSS_NUMBER && token.integer && token.num >= 1 &&
               token.num <= 1000) {
        weight = token.num >= 600;
      }

      else if (token.type == CSS_DIMENSION || token.type == CSS_PERCENT) {
        char one[80];
        snprintf(one, sizeof one, "%.*s", (int)(token.end - token.start),
                 values[P_FONT] + token.start);
        style->size = font_size(one, parent->size, media);
        sized = 1;
      }
    }

    if (sized) {
      *bold = (uint8_t)weight;
      italic = is_italic;
      /* the family after the size (past a "/line-height") */
      style->mono = strstr(values[P_FONT] + lex.at, "monospace") != NULL;
    }
  }

  if (values[P_FONT_WEIGHT]) {
    CSS_TOK token;
    int type = first(values[P_FONT_WEIGHT], &token);

    if (type == CSS_NUMBER) {
      *bold = token.num >= 600;
    }

    else if (type == CSS_IDENT) {
      *bold = !strcasecmp(token.v, "bold") || !strcasecmp(token.v, "bolder") ? 1
              : !strcasecmp(token.v, "normal") ||
                      !strcasecmp(token.v, "lighter") ||
                      !strcasecmp(token.v, "initial")
                  ? 0
                  : *bold;
    }
  }

  if (values[P_FONT_STYLE]) {
    italic = kw(values[P_FONT_STYLE], "italic") ||
             kw(values[P_FONT_STYLE], "oblique");
  }

  if (values[P_FONT_SIZE]) {
    style->size = font_size(values[P_FONT_SIZE], parent->size, media);
  }

  if (values[P_FONT_FAMILY]) {
    style->mono = strstr(values[P_FONT_FAMILY], "monospace") != NULL;
  }

  const char *deco = values[P_TEXT_DECORATION_LINE]
                         ? values[P_TEXT_DECORATION_LINE]
                         : values[P_TEXT_DECORATION];
  if (deco && deco == values[P_TEXT_DECORATION]) {
    /* the shorthand sets its style and colour too: solid, the text's,
     * unless it says */
    ul_style = CTUI_UL_SINGLE;
    style->deco_rgb = 0;
  }

  if (deco) {
    CSS_LEX lex = {.s = deco, .n = strlen(deco)};
    CSS_TOK token;

    while (cmarkup_css_lex(&lex, &token) != CSS_EOF) {
      if (token.type != CSS_IDENT) {
        continue;
      }

      if (!strcasecmp(token.v, "none") || !strcasecmp(token.v, "initial")) {
        under = strike = blink = 0;
        ul_style = CTUI_UL_SINGLE;
        style->deco_rgb = 0;
      }

      else if (deco_style(token.v, &ul_style)) {
        /* the shorthand's style (underline wavy) */
      }

      else if (!strcasecmp(token.v, "blink")) {
        blink = 1;
      }

      else if (!strcasecmp(token.v, "underline")) {
        under = 1;
      }

      else if (!strcasecmp(token.v, "line-through")) {
        strike = 1;
      }
    }
  }

  /* the decoration's style and colour: the shorthand's (underline wavy
   * red), the longhands over it */
  uint32_t deco_rgb;
  int deco_alpha;

  if (values[P_TEXT_DECORATION] && !values[P_TEXT_DECORATION_LINE] &&
      cmarkup_css_color(values[P_TEXT_DECORATION], 1, parent->color,
                        media->dark, &deco_rgb, &deco_alpha)) {
    style->deco_rgb = 0x1000000u | (deco_rgb & 0xffffffu);
  }

  if (values[P_TEXT_DECORATION_STYLE]) {
    CSS_TOK token;
    first(values[P_TEXT_DECORATION_STYLE], &token);
    deco_style(token.v, &ul_style);
  }

  if (values[P_TEXT_DECORATION_COLOR]) {
    style->deco_rgb =
        cmarkup_css_color(values[P_TEXT_DECORATION_COLOR], 0, parent->color,
                          media->dark, &deco_rgb, &deco_alpha)
            ? 0x1000000u | (deco_rgb & 0xffffffu)
            : 0;
  }

  /* the paper first (a translucent one over its parent's), then the ink
   * on it; the longhand over the shorthand */
  uint32_t rgb;
  int alpha;
  const char *bg = values[P_BACKGROUND_COLOR] ? values[P_BACKGROUND_COLOR]
                                              : values[P_BACKGROUND];

  if (bg && cmarkup_css_color(bg, bg == values[P_BACKGROUND], parent->color,
                              media->dark, &rgb, &alpha)) {
    style->bg = cmarkup_css_blend(rgb, alpha, parent->bg);
  }

  if (values[P_COLOR] && cmarkup_css_color(values[P_COLOR], 0, parent->color,
                                           media->dark, &rgb, &alpha)) {
    style->color = cmarkup_css_blend(rgb, alpha, style->bg);
  }

  if (!strcmp(cmarkup_dom_name(cascade->d, elem), "body") &&
      cascade->base == 0) {
    cascade->base = style->size > 0 ? style->size : 16;
  }

  float base = cascade->base > 0 ? cascade->base : 16;
  style->attr =
      (uint16_t)((*bold || style->size >= base * 1.25f ? CTUI_ATTR_BOLD : 0) |
                 (italic ? CTUI_ATTR_ITALIC : 0) |
                 (under ? CTUI_ATTR_UNDERLINE : 0) |
                 (strike ? CTUI_ATTR_STRIKE : 0) |
                 (blink ? CMARKUP_CSS_ATTR_BLINK : 0) |
                 (style->size < base * 0.85f && style->size > 0.5f
                      ? CTUI_ATTR_DIM
                      : 0) |
                 ul_style << CMARKUP_CSS_UL_SHIFT);

  if (values[P_TEXT_ALIGN]) {
    CSS_TOK token;
    first(values[P_TEXT_ALIGN], &token);
    style->align =
        !strcasecmp(token.v, "center") || !strcasecmp(token.v, "-webkit-center")
            ? CMARKUP_CSS_ALIGN_CENTER
        : !strcasecmp(token.v, "right") || !strcasecmp(token.v, "end") ||
                !strcasecmp(token.v, "-webkit-right")
            ? CMARKUP_CSS_ALIGN_END
        : !strcasecmp(token.v, "left") || !strcasecmp(token.v, "start") ||
                !strcasecmp(token.v, "justify") ||
                !strcasecmp(token.v, "initial")
            ? CMARKUP_CSS_ALIGN_START
            : style->align;
  }

  const char *list_style = values[P_LIST_STYLE_TYPE] ? values[P_LIST_STYLE_TYPE]
                                                     : values[P_LIST_STYLE];
  if (list_style) {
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
    CSS_LEX lex = {.s = list_style, .n = strlen(list_style)};
    CSS_TOK token;

    while (cmarkup_css_lex(&lex, &token) != CSS_EOF) {
      if (token.type == CSS_FUNCTION) {
        cmarkup_css_skip_block(&lex, CSS_RPAREN);
      }

      for (size_t i = 0;
           token.type == CSS_IDENT && i < sizeof types / sizeof *types; i++) {
        if (!strcasecmp(token.v, types[i].w)) {
          style->list = (uint8_t)types[i].type;
        }
      }
    }
  }

  /* what pages hide from the eye but not from screen readers */
  int placed = values[P_POSITION] && (kw(values[P_POSITION], "absolute") ||
                                      kw(values[P_POSITION], "fixed"));
  float offset;
  CSS_TOK token;

  /* left: -9999px; top: calc(20em * -1) (MDN's skip links): a dozen
   * lines up is out of sight above the page */
  if (placed &&
      ((values[P_LEFT] &&
        cmarkup_css_length_of(values[P_LEFT], style->size, media, &offset) &&
        offset <= -500) ||
       (values[P_TOP] &&
        cmarkup_css_length_of(values[P_TOP], style->size, media, &offset) &&
        offset <= -200))) {
    style->gone = 1;
  }

  /* left: -25rem; width: 15rem (a slide-in drawer, SCP's sidebar at 767px
   * or less): the whole box is past an edge */
  float width;
  float height;

  if (placed && values[P_WIDTH] &&
      cmarkup_css_length_of(values[P_WIDTH], style->size, media, &width) &&
      ((values[P_LEFT] &&
        cmarkup_css_length_of(values[P_LEFT], style->size, media, &offset) &&
        offset + width <= 0) ||
       (values[P_RIGHT] &&
        cmarkup_css_length_of(values[P_RIGHT], style->size, media, &offset) &&
        offset + width <= 0))) {
    style->gone = 1;
  }

  int sides[] = {P_LEFT, CMARKUP_CSS_FLOAT_LEFT, P_RIGHT,
                 CMARKUP_CSS_FLOAT_RIGHT};
  for (int i = 0; i < 4 && placed && values[P_WIDTH] && !style->gone; i += 2) {
    if (values[sides[i]] &&
        cmarkup_css_length_of(values[P_WIDTH], style->size, media, &width) &&
        cmarkup_css_length_of(values[sides[i]], style->size, media, &offset) &&
        offset >= 0 && width > 0 && offset + width < 8000) {
      cascade->aside[elem] =
          (ASIDE){.side = (uint8_t)sides[i + 1],
                  .at = (int16_t)(offset / 8 + 0.25f),
                  .end = (int16_t)((offset + width) / 8 + 0.25f)};
      break;
    }
  }

  if (placed && values[P_HEIGHT] && values[P_TOP] &&
      cmarkup_css_length_of(values[P_HEIGHT], style->size, media, &height) &&
      cmarkup_css_length_of(values[P_TOP], style->size, media, &offset) &&
      offset + height <= 0) {
    style->gone = 1;
  }

  if (placed && values[P_CLIP] && strstr(values[P_CLIP], "rect")) {
    /* rect(0 0 0 0), rect(1px, 1px, 1px, 1px): nothing left to see */
    CSS_LEX lex = {.s = values[P_CLIP], .n = strlen(values[P_CLIP])};
    int small = 1;
    int count = 0;

    while (cmarkup_css_lex(&lex, &token) != CSS_EOF) {
      if (token.type == CSS_NUMBER || token.type == CSS_DIMENSION) {
        count++;
        small &= token.num <= 1 && token.num >= 0;
      }
    }

    style->gone |= count == 4 && small;
  }

  if (values[P_CLIP_PATH] && (strstr(values[P_CLIP_PATH], "inset(50%") ||
                              strstr(values[P_CLIP_PATH], "inset(100%") ||
                              strstr(values[P_CLIP_PATH], "circle(0"))) {
    style->gone = 1;
  }

  if (values[P_WIDTH] && values[P_HEIGHT] && values[P_OVERFLOW] &&
      kw(values[P_OVERFLOW], "hidden")) {
    CSS_TOK width_token;
    CSS_TOK height_token;

    first(values[P_WIDTH], &width_token);
    first(values[P_HEIGHT], &height_token);

    if (cmarkup_css_length(&width_token, style->size, media, &width) &&
        cmarkup_css_length(&height_token, style->size, media, &height) &&
        width <= 1 && height <= 1) {
      style->gone = 1;
    }
  }

  /* no height and nothing overflowing: a mail's hidden preheader */
  if (values[P_OVERFLOW] && kw(values[P_OVERFLOW], "hidden")) {
    for (int prop = P_HEIGHT; prop <= P_MAX_HEIGHT; prop++) {
      if (values[prop] && first(values[prop], &token) &&
          cmarkup_css_length(&token, style->size, media, &offset) &&
          offset < 0.5f) {
        style->gone = 1;
      }
    }
  }

  if (values[P_OPACITY] && first(values[P_OPACITY], &token) == CSS_NUMBER &&
      token.num <= 0) {
    style->gone = 1;
  }

  if (values[P_TEXT_INDENT] &&
      cmarkup_css_length_of(values[P_TEXT_INDENT], style->size, media,
                            &offset) &&
      offset <= -500) {
    style->gone = 1;
  }

  /* the box; a flex or grid container's children are blocks */
  int box_parent = cascade->d->nodes[elem].parent;
  cmarkup_css_box(values, style->size, media, &out->box[elem]);
  CMARKUP_CSS_GRID grid;

  if (out->ngrids < 0xfffe &&
      cmarkup_css_grid(values, style->size, media, &grid)) {
    CMARKUP_CSS_GRID *grids =
        realloc(out->grids, sizeof *grids * (size_t)(out->ngrids + 1));
    if (grids) {
      out->grids = grids;
      grids[out->ngrids++] = grid;
      out->box[elem].grid = (uint16_t)out->ngrids;
      out->box[elem].flow = CMARKUP_CSS_GRID_FLOW;
    }
  }

  /* the border's colour: border-color's first, else a drawn side's or
   * the shorthand's (none given: nothing said) */
  const char *ink = values[P_BORDER_COLOR];
  for (int i = 0; !ink && i < 4 && !out->box[elem].outline; i++) {
    ink = out->box[elem].border[i] ? values[P_BORDER_TOP + i] : NULL;
  }

  ink = ink ? ink : values[P_BORDER];
  if (out->box[elem].outline) {
    ink = values[P_OUTLINE_COLOR] ? values[P_OUTLINE_COLOR] : values[P_OUTLINE];
  }

  if (ink &&
      cmarkup_css_color(ink, 1, style->color, media->dark, &rgb, &alpha) &&
      alpha > 0) {
    out->box[elem].border_rgb =
        cmarkup_css_blend(rgb, alpha, style->bg) | 1u << 24;
  }

  /* each side's: its own shorthand's, else border-color's value for it
   * (1-4 of them), else border's */
  const char *side_ink[4] = {0};
  char given[4][96];
  int ngiven = values[P_BORDER_COLOR] && !out->box[elem].outline
                   ? side_values(values[P_BORDER_COLOR], given)
                   : 0;
  static const int given_at[5][4] = {
      {0}, {0, 0, 0, 0}, {0, 1, 0, 1}, {0, 1, 2, 1}, {0, 1, 2, 3}};

  for (int i = 0; i < 4; i++) {
    side_ink[i] = out->box[elem].outline     ? ink
                  : values[P_BORDER_TOP + i] ? values[P_BORDER_TOP + i]
                  : ngiven                   ? given[given_at[ngiven][i]]
                                             : values[P_BORDER];
    out->box[elem].side_rgb[i] =
        side_ink[i] &&
                cmarkup_css_color(side_ink[i], 1, style->color, media->dark,
                                  &rgb, &alpha) &&
                alpha > 0
            ? cmarkup_css_blend(rgb, alpha, style->bg) | 1u << 24
            : 0;
  }

  /* through display: contents, whose children are its parent's */
  while (box_parent >= 0 &&
         out->el[box_parent].display == CMARKUP_CSS_CONTENTS) {
    box_parent = cascade->d->nodes[box_parent].parent;
  }

  if (box_parent >= 0 && out->box[box_parent].flow != CMARKUP_CSS_FLOW &&
      style->display == CMARKUP_CSS_INLINE) {
    style->display = CMARKUP_CSS_BLOCK;
  }

  if (style->display == CMARKUP_CSS_NONE) {
    style->gone = 1;
  }

  for (int prop = 0; prop < P_CUSTOM; prop++) {
    free(buf[prop].s);
  }
}

/* each element's hue (what its colour says) against the page's own ink:
 * the colour most of its shown text has, code aside (wrapper elements set
 * it as often as body does) */
static void hues(const CMARKUP_DOM *dom, CMARKUP_CSS_STYLES *out) {
  enum { MAX_INKS = 64 };
  uint32_t ink[MAX_INKS];
  uint32_t paper[MAX_INKS];
  size_t bytes[MAX_INKS];
  size_t on[MAX_INKS];
  int ninks = 0;
  int most_ink = -1;
  int npapers = 0;
  int most_paper = -1;

  for (int elem = cmarkup_dom_next(dom, 0, 0, 0); elem >= 0;
       elem = cmarkup_dom_next(dom, elem, 0, 0)) {
    const CMARKUP_CSS_STYLE *style = &out->el[elem];
    if (dom->nodes[elem].type != CMARKUP_DOM_TEXT || style->gone ||
        style->hidden || style->mono) {
      continue;
    }

    int ink_at = 0;
    while (ink_at < ninks && ink[ink_at] != style->color) {
      ink_at++;
    }

    if (ink_at == ninks && ninks == MAX_INKS) {
      continue;
    }

    if (ink_at == ninks) {
      ink[ninks] = style->color;
      bytes[ninks++] = 0;
    }

    bytes[ink_at] += dom->nodes[elem].len;
    most_ink =
        most_ink < 0 || bytes[ink_at] > bytes[most_ink] ? ink_at : most_ink;
    /* the paper it is on, the same way */
    int paper_at = 0;

    while (paper_at < npapers && paper[paper_at] != style->bg) {
      paper_at++;
    }

    if (paper_at == npapers && npapers < MAX_INKS) {
      paper[npapers] = style->bg;
      on[npapers++] = 0;
    }

    if (paper_at < npapers) {
      on[paper_at] += dom->nodes[elem].len;
      most_paper = most_paper < 0 || on[paper_at] > on[most_paper] ? paper_at
                                                                   : most_paper;
    }
  }

  uint32_t page = most_ink >= 0 ? ink[most_ink] : 0;
  uint32_t sheet = most_paper >= 0 ? paper[most_paper] : 0xffffff;

  for (int elem = 0; elem < dom->nnodes; elem++) {
    CMARKUP_CSS_STYLE *style = &out->el[elem];
    style->hue = (uint8_t)cmarkup_css_hue(style->color, style->bg, page);
    /* the decoration's own colour as a hue too (0: the text's) */
    unsigned deco_hue =
        style->deco_rgb ? (unsigned)cmarkup_css_hue(style->deco_rgb & 0xffffffu,
                                                    style->bg, page)
                        : 0;

    style->attr =
        (uint16_t)((style->attr & ~(15u << CMARKUP_CSS_UL_HUE_SHIFT)) |
                   (deco_hue & 15u) << CMARKUP_CSS_UL_HUE_SHIFT);
    style->marker_hue =
        style->marker_rgb ? (uint8_t)cmarkup_css_hue(
                                style->marker_rgb & 0xffffffu, style->bg, page)
                          : 0;
    style->panel = (uint8_t)cmarkup_css_panel(style->bg, sheet);
    CMARKUP_CSS_BOX *box = &out->box[elem];
    int hue = box->border_rgb ? cmarkup_css_hue(box->border_rgb & 0xffffffu,
                                                style->bg, page)
                              : 0;

    box->border_hue = (uint8_t)(hue >= CMARKUP_CSS_HUE_RED ? hue : 0);
    for (int i = 0; i < 4; i++) {
      hue = box->side_rgb[i]
                ? cmarkup_css_hue(box->side_rgb[i] & 0xffffffu, style->bg, page)
                : 0;
      box->side_hue[i] = (uint8_t)(hue >= CMARKUP_CSS_HUE_RED ? hue : 0);
    }
  }
}

/* HTML's presentational attributes, under any rule of the page's: align=
 * on blocks and cells (on a picture or table: left / right float it,
 * on a picture else its vertical-align), valign= on cells and rows,
 * <font color>, <body text>, bgcolor= (mails are
 * made of them) */
static void hints(const CMARKUP_DOM *dom, int elem, WORDS *words) {
  static const char *const aligns[] = {"p",  "div", "h1", "h2", "h3", "h4",
                                       "h5", "h6",  "td", "th", "tr", NULL};
  static const char *const papers[] = {"body", "table", "tr", "td", "th", NULL};
  const char *name = cmarkup_dom_name(dom, elem);
  const char *align = cmarkup_dom_attr(dom, elem, "align");
  const char *bg = cmarkup_dom_attr(dom, elem, "bgcolor");
  const char *ink = !strcmp(name, "font") ? cmarkup_dom_attr(dom, elem, "color")
                    : !strcmp(name, "body")
                        ? cmarkup_dom_attr(dom, elem, "text")
                        : NULL;

  for (const char *const *tag = aligns; align && *tag; tag++) {
    if (!strcmp(name, *tag)) {
      words->win[P_TEXT_ALIGN] = align;
    }
  }

  for (const char *const *tag = papers; bg && *tag; tag++) {
    if (!strcmp(name, *tag)) {
      words->win[P_BACKGROUND_COLOR] = bg;
    }
  }

  if (ink) {
    words->win[P_COLOR] = ink;
  }

  static const char *const valigns[] = {"td",    "th",    "tr", "tbody",
                                        "thead", "tfoot", NULL};
  const char *valign = cmarkup_dom_attr(dom, elem, "valign");

  for (const char *const *tag = valigns; valign && *tag; tag++) {
    if (!strcmp(name, *tag)) {
      words->win[P_VERTICAL_ALIGN] = valign;
    }
  }

  if (align && (!strcmp(name, "img") || !strcmp(name, "table")) &&
      (!strcasecmp(align, "left") || !strcasecmp(align, "right"))) {
    words->win[P_FLOAT] = align; /* a picture or table beside the text */
  }

  else if (align && !strcmp(name, "img")) {
    words->win[P_VERTICAL_ALIGN] = align; /* top, middle, absmiddle, ... */
  }
}

/* list item elem's ::marker (its words): content -- a string, quotes,
 * counters, attr(); none -- display: none, and color */
static void marker(CX *cascade, const CMARKUP_DOM *dom, int elem, WORDS *words,
                   VAR *vars, const char *quotes, CMARKUP_CSS_STYLES *out) {
  CMARKUP_CSS_STYLE *style = &out->el[elem];
  const char *content = words->win[P_CONTENT];
  const char *display = words->win[P_DISPLAY];
  const char *color = words->win[P_COLOR];

  if ((display && kw(display, "none")) || (content && kw(content, "none"))) {
    style->marker_none = 1;
    return;
  }

  CTUI_BUF sub = {0};
  if (content && strstr(content, "var(") &&
      subst(content, vars, &sub, 0) == 0 && sub.s) {
    content = sub.s;
  }

  if (content && !kw(content, "normal")) {
    size_t at = out->text.len;
    int opened = 0;

    if (cmarkup_css_content(content, dom, elem, quotes, 0, &opened,
                            &cascade->cnt, &out->text)) {
      if (out->text.len == at) {
        style->marker_none = 1; /* content: "" */
      }

      else {
        ctui_buf_add(&out->text, "", 1);
        style->marker = (uint32_t)at;
      }
    }

    else if (out->text.s) {
      out->text.len = at;
    }
  }

  free(sub.s);
  uint32_t rgb;
  int alpha;

  if (color &&
      cmarkup_css_color(color, 0, style->color, cascade->media->dark, &rgb,
                        &alpha) &&
      alpha > 0) {
    style->marker_rgb = 0x1000000u | (rgb & 0xffffffu);
  }
}

static void targets(CX *cascade, CMARKUP_CSS_STYLES *out, int elem,
                    const CMARKUP_CSS_SHEET *attr_sheet, uint32_t attr_decl,
                    uint32_t attr_ndecls, uint8_t *bold, uint8_t *parent_bold) {
  const CMARKUP_DOM *dom = cascade->d;
  /* the candidates: the element's id, classes, tag, and any */
  MATCH stack[256];
  MATCH *matches = stack;
  int nmatches = 0;
  int cap = 256;
  char key[300];
  const char *keys[64 + ATTR_KEYS];
  int nkeys = 0;
  const char *id = cmarkup_dom_attr(dom, elem, "id");
  char idkey[300];

  if (id && *id) {
    snprintf(idkey, sizeof idkey, "#%s", id);
    keys[nkeys++] = idkey;
  }

  char classes[64][128];
  int nclasses = 0;
  const char *class_attr = cmarkup_dom_attr(dom, elem, "class");
  const char *cur = class_attr ? class_attr : "";

  while (*cur && nclasses < 60) {
    while (*cur == ' ' || *cur == '\t' || *cur == '\n' || *cur == '\r' ||
           *cur == '\f') {
      cur++;
    }

    const char *end = cur;
    while (*end && *end != ' ' && *end != '\t' && *end != '\n' &&
           *end != '\r' && *end != '\f') {
      end++;
    }

    if (end > cur && end - cur < 126) {
      snprintf(classes[nclasses], sizeof classes[nclasses], ".%.*s",
               (int)(end - cur), cur);
      int seen = 0;

      for (int k = 0; k < nclasses; k++) {
        seen |= !strcmp(classes[k], classes[nclasses]);
      }

      if (!seen) {
        keys[nkeys++] = classes[nclasses++];
      }
    }

    cur = end;
  }

  snprintf(key, sizeof key, "%s", cmarkup_dom_name(dom, elem));
  keys[nkeys++] = key;
  keys[nkeys++] = "*";
  /* its attributes': their names, their values' (value_keys()) */
  char attr_keys[ATTR_KEYS][300];
  int nattr_keys = 0;
  const CMARKUP_DOM_NODE *record = &dom->nodes[elem];

  for (uint32_t i = record->attr;
       i < record->attr + record->nattr && nattr_keys + 3 <= ATTR_KEYS; i++) {
    const char *attr_name = dom->pool.s + dom->attrs[i].name;
    const char *attr_value = dom->pool.s + dom->attrs[i].value;

    snprintf(attr_keys[nattr_keys], sizeof attr_keys[nattr_keys], "[%s",
             attr_name);
    keys[nkeys++] = attr_keys[nattr_keys++];
    int nvalue_keys =
        value_keys(attr_name, attr_value, attr_keys[nattr_keys],
                   attr_keys[nattr_keys + 1], sizeof attr_keys[nattr_keys]);

    for (int j = 0; j < nvalue_keys; j++) {
      keys[nkeys++] = attr_keys[nattr_keys++];
    }
  }

  for (int k = 0; k < nkeys; k++) {
    BUCKET *slot = bucket(cascade, keys[k], 0);
    for (int i = 0; slot && i < slot->n; i++) {
      const IR *entry = &cascade->ir[slot->ir[i]];
      if (!(entry->still
                ? cmarkup_css_complex_match_still(entry->r->x, dom, elem)
                : cmarkup_css_complex_match(entry->r->x, dom, elem))) {
        continue;
      }

      if (nmatches == cap) {
        int new_cap = cap * 2;
        MATCH *grown = matches == stack
                           ? malloc((size_t)new_cap * sizeof *grown)
                           : realloc(matches, (size_t)new_cap * sizeof *grown);

        if (!grown) {
          break;
        }

        if (matches == stack) {
          memcpy(grown, stack, sizeof stack);
        }

        matches = grown;
        cap = new_cap;
      }

      matches[nmatches++] = (MATCH){.ir = entry, .spec = entry->r->x->spec};
    }
  }

  qsort(matches, (size_t)nmatches, sizeof *matches, by_order);
  int pe_of[4] = {PE_NONE, PE_BEFORE, PE_AFTER, PE_MARKER};
  WORDS words[4];
  memset(words, 0, sizeof words);
  int parent = dom->nodes[elem].parent;
  VAR *vars = parent >= 0 ? cascade->vars[parent] : NULL;
  VAR *pvars[4] = {vars, NULL, NULL, NULL};
  int hinted = 0;

  for (int important = 0; important < 2; important++) {
    for (int i = 0; i < nmatches; i++) {
      if (!important && !hinted && matches[i].ir->origin == 1) {
        hints(dom, elem, &words[0]);
        hinted = 1;
      }

      const CSS_RULE *rule = matches[i].ir->r;
      for (int k = 0; k < 4; k++) {
        if (rule->x->pe != pe_of[k]) {
          continue;
        }

        for (uint32_t decl_at = rule->decl; decl_at < rule->decl + rule->ndecl;
             decl_at++) {
          apply(cascade, &matches[i].ir->sh->decls[decl_at], matches[i].ir->sh,
                &words[k], k ? &pvars[k] : &vars, important);
        }
      }
    }

    if (!important && !hinted) {
      hints(dom, elem, &words[0]);
      hinted = 1;
    }

    for (uint32_t decl_at = attr_decl; decl_at < attr_decl + attr_ndecls;
         decl_at++) {
      apply(cascade, &attr_sheet->decls[decl_at], attr_sheet, &words[0], &vars,
            important);
    }
  }

  if (matches != stack) {
    free(matches);
  }

  cascade->vars[elem] = vars;
  const CMARKUP_CSS_STYLE *parent_style = &out->el[parent >= 0 ? parent : 0];
  compute(cascade, out, elem, &words[0], vars, parent_style, bold, parent_bold);
  CMARKUP_CSS_STYLE *style = &out->el[elem];
  int quotes_parent = parent >= 0 ? parent : 0;

  cascade->quotes[elem] = cascade->quotes[quotes_parent];
  quotes_set(cascade, elem, words[0].win[P_QUOTES], vars);
  const char *quotes =
      cascade->quotes[elem] ? cascade->qtext.s + cascade->quotes[elem] : NULL;
  /* counters: the element's own (scope: its parent's subtree), then its
   * pseudo-elements' (the element's) as their content is made */
  int shown = !style->gone && (parent < 0 || !out->el[parent].gone);

  if (shown) {
    cmarkup_css_counters_enter(&cascade->cnt, dom, elem);
    counters(cascade, &words[0], vars, parent >= 0 ? parent : 0);
  }

  int depth = cascade->qdepth[quotes_parent];
  int opened = 0;

  for (int k = 1; k < 3 && shown; k++) {
    const char *content = words[k].win[P_CONTENT];
    if (!content) {
      continue;
    }

    if (k == 2 && words[k].win[P_CLEAR] && !kw(content, "none")) {
      out->box[elem].contains = 1; /* a clearfix */
    }

    CTUI_BUF sub = {0};
    if (strstr(content, "var(") && subst(content, vars, &sub, 0) == 0 &&
        sub.s) {
      content = sub.s;
    }

    size_t at = out->text.len;
    /* its padding or margin towards the element's text: a space */
    CMARKUP_CSS_BOX pseudo_box;
    cmarkup_css_box(words[k].win, style->size, cascade->media, &pseudo_box);

    int side = k == 1 ? CMARKUP_CSS_RIGHT : CMARKUP_CSS_LEFT;
    int gap = pseudo_box.pad[side] +
                  (pseudo_box.margin[side] > 0 ? pseudo_box.margin[side] : 0) >
              0;

    if (gap && k == 2) {
      ctui_buf_add(&out->text, " ", 1);
    }

    /* ::after closes what ::before opened */
    counters(cascade, &words[k], vars, elem);
    /* one that's hidden (GitHub's bold label as a ::before, kept for its
     * width) or not displayed shows nothing */
    const char *visibility = words[k].win[P_VISIBILITY];
    const char *display = words[k].win[P_DISPLAY];
    /* nor does one of no height that hides what overflows (a clearfix's
     * ". .", XenForo's) */
    const char *overflow = words[k].win[P_OVERFLOW];
    const char *height = words[k].win[P_HEIGHT];
    CSS_TOK token;
    float height_px;
    int flat =
        overflow && kw(overflow, "hidden") && height && first(height, &token) &&
        cmarkup_css_length(&token, style->size, cascade->media, &height_px) &&
        height_px < 0.5f;

    if ((visibility &&
         (kw(visibility, "hidden") || kw(visibility, "collapse"))) ||
        (display && kw(display, "none")) || flat) {
      out->text.len = at;
      free(sub.s);
      continue;
    }

    if (cmarkup_css_content(content, dom, elem, quotes,
                            k == 1 ? depth : depth + opened, &opened,
                            &cascade->cnt, &out->text)) {
      if (gap && k == 1) {
        ctui_buf_add(&out->text, " ", 1);
      }

      ctui_buf_add(&out->text, "", 1);
      if (k == 1) {
        style->before = (uint32_t)at;
      }

      else {
        style->after = (uint32_t)at;
      }
    }

    else if (out->text.s) {
      out->text.len = at; /* no content: no space before it either */
    }

    free(sub.s);
  }

  cascade->qdepth[elem] = (uint8_t)(depth + (opened && depth < 255));
  if (shown && style->display == CMARKUP_CSS_LIST_ITEM) {
    marker(cascade, dom, elem, &words[3], vars, quotes, out);
  }
}

void cmarkup_css_styles_free(CMARKUP_CSS_STYLES *styles) {
  free(styles->el);
  free(styles->live);
  free(styles->box);
  free(styles->text.s);
  free(styles->grids);
  memset(styles, 0, sizeof *styles);
}

static void cx_free(CX *cascade) {
  for (int i = 0; i < cascade->nb; i++) {
    free(cascade->b[i].key);
    free(cascade->b[i].ir);
  }

  free(cascade->b);
  free(cascade->ir);
  free(cascade->vars);
  free(cascade->quotes);
  free(cascade->qdepth);
  free(cascade->qtext.s);
  free(cascade->cnt.c);

  for (int i = 0; i < cascade->nblocks; i++) {
    free(cascade->blocks[i]);
  }

  free(cascade->blocks);
  free(cascade->aside);
}

/* l2: a placed box in the gap the next block's margin leaves for it
 * (SCP's sidebar: left 1.5rem, 13.75rem wide, the article's margin-left
 * 17rem) floats there, moved over by its left (right), so the block
 * goes beside it as in a browser. Real positioning (out of flow, drawn
 * on top) isn't wanted (web-subset.md, w3); the gap keeps dropdowns,
 * badges and tooltips out of this. */
static void asides(const CX *cascade, CMARKUP_CSS_STYLES *out) {
  const CMARKUP_DOM *dom = cascade->d;
  for (int elem = 1; elem < dom->nnodes; elem++) {
    const ASIDE *aside = &cascade->aside[elem];
    if (!aside->side || out->el[elem].gone) {
      continue;
    }

    int next = cmarkup_dom_next_elem(dom, elem);
    /* past what isn't laid out here: hidden, or placed itself */
    while (next >= 0 &&
           (out->el[next].gone || out->el[next].display == CMARKUP_CSS_NONE ||
            cascade->aside[next].side)) {
      next = cmarkup_dom_next_elem(dom, next);
    }

    int side = aside->side == CMARKUP_CSS_FLOAT_LEFT ? CMARKUP_CSS_LEFT
                                                     : CMARKUP_CSS_RIGHT;
    if (next < 0 || out->box[next].floated ||
        out->box[next].margin[side] < aside->end) {
      continue;
    }

    out->box[elem].floated = aside->side;
    out->box[elem].margin[side] = aside->at;

    if (out->el[elem].display != CMARKUP_CSS_BLOCK) {
      out->el[elem].display = CMARKUP_CSS_BLOCK;
    }
  }
}

/* a rule shows what it matches: display other than none, visibility
 * visible, opacity above 0 */
static int shows(const IR *entry) {
  for (uint32_t k = 0; k < entry->r->ndecl; k++) {
    const CSS_DECL *decl = &entry->sh->decls[entry->r->decl + k];
    const char *value = entry->sh->pool.s + decl->value;

    if ((decl->prop == P_DISPLAY && !kw(value, "none")) ||
        (decl->prop == P_VISIBILITY && kw(value, "visible")) ||
        (decl->prop == P_OPACITY && strtod(value, NULL) > 0)) {
      return 1;
    }
  }

  return 0;
}

/* the elements whose hover or focus coming or going can change what the
 * live rules match (out->live; without memory to say, live_all: any) */
static void lives(CX *cascade, CMARKUP_CSS_STYLES *out) {
  const CMARKUP_DOM *dom = cascade->d;
  for (int i = 0; i < cascade->nir; i++) {
    const IR *entry = &cascade->ir[i];
    if (!entry->live) {
      continue;
    }

    if (!out->live && !(out->live = calloc((size_t)dom->nnodes, 1))) {
      out->live_all = CMARKUP_CSS_LIVE_HOVER | CMARKUP_CSS_LIVE_FOCUS;
      return;
    }

    for (int elem = cmarkup_dom_next(dom, 0, 0, 0); elem >= 0;
         elem = cmarkup_dom_next(dom, elem, 0, 0)) {
      if (dom->nodes[elem].type == CMARKUP_DOM_ELEM) {
        out->live[elem] |=
            (uint8_t)cmarkup_css_complex_live(entry->r->x, dom, elem);
      }
    }
  }
}

/* the page's menus that drop down on hover: an element gone (or
 * invisible) whose parent isn't, which a rule of the page's needing
 * :hover / :focus shows
 * (".nav li:hover > ul {display: block}") -- matched with those assumed */
static void dropdowns(CX *cascade, CMARKUP_CSS_STYLES *out) {
  const CMARKUP_DOM *dom = cascade->d;
  int *hovering = NULL;
  int count = 0;

  for (int i = 0; i < cascade->nir; i++) {
    const IR *entry = &cascade->ir[i];
    if (entry->origin && entry->r->x->pe == PE_NONE &&
        cmarkup_css_complex_hover(entry->r->x) && shows(entry)) {
      int *grown = realloc(hovering, sizeof *grown * (size_t)(count + 1));
      if (!grown) {
        break;
      }

      hovering = grown;
      hovering[count++] = i;
    }
  }

  for (int elem = count ? cmarkup_dom_next(dom, 0, 0, 0) : -1; elem >= 0;
       elem = cmarkup_dom_next(dom, elem, 0, 0)) {
    const CMARKUP_DOM_NODE *record = &dom->nodes[elem];
    const CMARKUP_CSS_STYLE *parent_style = &out->el[record->parent];

    if (record->type != CMARKUP_DOM_ELEM || parent_style->gone ||
        parent_style->hidden ||
        (!out->el[elem].gone && !out->el[elem].hidden)) {
      continue;
    }

    for (int k = 0; k < count && !out->el[elem].dropdown; k++) {
      out->el[elem].dropdown = (uint8_t)cmarkup_css_complex_match_hover(
          cascade->ir[hovering[k]].r->x, dom, elem);
    }

    /* an invisible one is out of the text too: it drops down */
    out->el[elem].gone |= out->el[elem].dropdown;
  }

  free(hovering);
}

int cmarkup_css_cascade(const CMARKUP_DOM *dom,
                        CMARKUP_CSS_SHEET *const *sheets, int nsheets,
                        const CMARKUP_CSS_MEDIA *media,
                        CMARKUP_CSS_STYLES *out) {
  memset(out, 0, sizeof *out);
  CMARKUP_CSS_MEDIA viewport =
      media ? *media : (CMARKUP_CSS_MEDIA){.width = 640, .height = 400};
  CMARKUP_CSS_SHEET *ua = cmarkup_css_sheet_parse(UA, sizeof UA - 1, &viewport);
  CMARKUP_CSS_SHEET **all = malloc(sizeof *all * (size_t)(nsheets + 1));
  int nall = 0;

  if (all) {
    all[nall++] = ua;
    for (int i = 0; i < nsheets; i++) {
      all[nall++] = sheets[i];
    }
  }

  CX cascade = {.d = dom, .media = &viewport};
  /* the style attributes: a sheet of their own, declarations only */
  CMARKUP_CSS_SHEET *attrs = calloc(1, sizeof *attrs);

  out->el = calloc((size_t)dom->nnodes, sizeof *out->el);
  out->box = calloc((size_t)dom->nnodes, sizeof *out->box);
  uint8_t *bold = calloc((size_t)dom->nnodes, 1);

  cascade.vars = calloc((size_t)dom->nnodes, sizeof *cascade.vars);
  cascade.quotes = calloc((size_t)dom->nnodes, sizeof *cascade.quotes);
  cascade.qdepth = calloc((size_t)dom->nnodes, 1);
  cascade.aside = calloc((size_t)dom->nnodes, sizeof *cascade.aside);
  /* offset 0 = auto */
  ctui_buf_add(&cascade.qtext, "", 1);

  if (!ua || !all || !attrs || !out->el || !out->box || !bold ||
      !cascade.vars || !cascade.quotes || !cascade.qdepth || !cascade.aside ||
      !cascade.qtext.s || index_rules(&cascade, all, nall) != 0) {
    free(all);
    cmarkup_css_sheet_free(ua);
    cmarkup_css_sheet_free(attrs);
    free(bold);
    cx_free(&cascade);
    cmarkup_css_styles_free(out);

    return -1;
  }

  ctui_buf_add(&attrs->pool, "", 1);
  ctui_buf_add(&out->text, "", 1);
  out->n = dom->nnodes;

  for (int elem = 0; elem < dom->nnodes; elem++) {
    cmarkup_css_box((const char *const[P_COUNT]){0}, 16, &viewport,
                    &out->box[elem]);
  }

  out->el[0] = (CMARKUP_CSS_STYLE){
      .display = CMARKUP_CSS_BLOCK, .size = 16, .bg = 0xffffff};
  /* in document order, parents first (a changed tree's slots aren't);
   * what isn't in it (detached, free) is gone */
  for (int elem = 1; elem < dom->nnodes; elem++) {
    out->el[elem].gone = 1;
    out->el[elem].display = CMARKUP_CSS_NONE;
  }

  for (int elem = cmarkup_dom_next(dom, 0, 0, 0); elem >= 0;
       elem = cmarkup_dom_next(dom, elem, 0, 0)) {
    const CMARKUP_DOM_NODE *record = &dom->nodes[elem];
    if (record->type != CMARKUP_DOM_ELEM) {
      out->el[elem] = out->el[record->parent];
      out->el[elem].before = out->el[elem].after = 0;
      cascade.vars[elem] = cascade.vars[record->parent];
      cascade.quotes[elem] = cascade.quotes[record->parent];
      cascade.qdepth[elem] = cascade.qdepth[record->parent];
      continue;
    }

    const char *style = cmarkup_dom_attr(dom, elem, "style");
    uint32_t ndecls = 0;
    uint32_t first_decl = 0;

    if (style && *style) {
      first_decl = cmarkup_css_decls(attrs, style, strlen(style), &ndecls);
    }

    targets(&cascade, out, elem, attrs, first_decl, ndecls, &bold[elem],
            &bold[record->parent]);
    /* a gone parent takes its children along */
    if (out->el[record->parent].gone) {
      out->el[elem].gone = 1;
    }
  }

  hues(dom, out);
  asides(&cascade, out);

  for (int i = 0; i < cascade.nir && !out->targets; i++) {
    out->targets =
        cascade.ir[i].r && cmarkup_css_complex_target(cascade.ir[i].r->x);
  }

  dropdowns(&cascade, out);
  lives(&cascade, out);
  cmarkup_css_inline_rows(dom, out);
  cmarkup_logf(CMARKUP_LOG_DEBUG, "cascade: %d nodes, %d rules", dom->nnodes,
               cascade.nir);
  free(all);
  cmarkup_css_sheet_free(ua);
  cmarkup_css_sheet_free(attrs);
  free(bold);
  cx_free(&cascade);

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
  const WHY *left = a;
  const WHY *right = b;

  if (left->r->x->spec != right->r->x->spec) {
    return left->r->x->spec < right->r->x->spec ? -1 : 1;
  }

  if (left->sheet != right->sheet) {
    return left->sheet - right->sheet;
  }

  return left->r->order < right->r->order ? -1
                                          : left->r->order > right->r->order;
}

static void decls_text(const CMARKUP_CSS_SHEET *sheet, uint32_t from,
                       uint32_t count, CTUI_BUF *out) {
  for (uint32_t k = 0; k < count; k++) {
    const CSS_DECL *decl = &sheet->decls[from + k];
    const char *name = decl->prop == P_CUSTOM
                           ? sheet->pool.s + decl->name
                           : cmarkup_css_prop_name(decl->prop);
    const char *value = sheet->pool.s + decl->value;

    ctui_buf_add(out, "  ", 2);
    ctui_buf_add(out, name, strlen(name));
    ctui_buf_add(out, ": ", 2);
    ctui_buf_add(out, value, strlen(value));
    ctui_buf_add(out, decl->important ? " !important;\n" : ";\n",
                 decl->important ? 13 : 2);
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

int cmarkup_css_explain(const CMARKUP_DOM *dom,
                        CMARKUP_CSS_SHEET *const *sheets, int nsheets,
                        const CMARKUP_CSS_MEDIA *media, int node,
                        CTUI_BUF *out) {
  if (node <= 0 || node >= dom->nnodes ||
      dom->nodes[node].type != CMARKUP_DOM_ELEM) {
    return -1;
  }

  WHY *reasons = NULL;
  int count = 0;
  int cap = 0;

  for (int i = 0; i < nsheets; i++) {
    for (int r = 0; sheets[i] && r < sheets[i]->nrules; r++) {
      const CSS_RULE *rule = &sheets[i]->rules[r];
      int hover = 0;

      if (rule->x->nc && !cmarkup_css_complex_match(rule->x, dom, node) &&
          cmarkup_css_complex_hover(rule->x)) {
        hover = cmarkup_css_complex_match_hover(rule->x, dom, node);
      }

      if (!rule->x->nc ||
          (!hover && !cmarkup_css_complex_match(rule->x, dom, node))) {
        continue;
      }

      if (count == cap) {
        cap = cap ? cap * 2 : 16;
        WHY *grown = realloc(reasons, sizeof *grown * (size_t)cap);

        if (!grown) {
          free(reasons);
          return -1;
        }

        reasons = grown;
      }

      reasons[count++] = (WHY){sheets[i], rule, i, hover};
    }
  }

  if (count) {
    qsort(reasons, (size_t)count, sizeof *reasons, why_order);
  }

  /* the style attribute wins over them all, then the rules from the
   * strongest down */
  const char *style = cmarkup_dom_attr(dom, node, "style");
  if (style && *style) {
    CMARKUP_CSS_SHEET *attrs = calloc(1, sizeof *attrs);
    uint32_t ndecls = 0;
    uint32_t first_decl = 0;

    if (attrs) {
      ctui_buf_add(&attrs->pool, "", 1);
      first_decl = cmarkup_css_decls(attrs, style, strlen(style), &ndecls);
      say(out, "element style=\n");
      decls_text(attrs, first_decl, ndecls, out);
      cmarkup_css_sheet_free(attrs);
    }
  }

  for (int i = count - 1; i >= 0; i--) {
    CTUI_BUF sel = {0};
    cmarkup_css_complex_text(reasons[i].r->x, &sel);
    say(out, "%s  (%s)%s\n", sel.s ? sel.s : "?",
        reasons[i].sh->where ? reasons[i].sh->where : "<style>",
        reasons[i].hover ? "  on hover" : "");
    free(sel.s);
    decls_text(reasons[i].sh, reasons[i].r->decl, reasons[i].r->ndecl, out);
  }

  if (!count && !(style && *style)) {
    say(out, "no rule of the page's matches it\n");
  }

  free(reasons);
  /* what came of it */
  CMARKUP_CSS_STYLES styles;

  if (cmarkup_css_cascade(dom, sheets, nsheets, media, &styles) != 0) {
    return -1;
  }

  static const char *const displays[] = {"inline",     "block",    "list-item",
                                         "table part", "contents", "none"};
  const CMARKUP_CSS_STYLE *computed = &styles.el[node];
  const CMARKUP_CSS_BOX *box = &styles.box[node];

  say(out, "\ncomputed\n  display: %s%s%s%s%s\n",
      computed->display < sizeof displays / sizeof *displays
          ? displays[computed->display]
          : "?",
      computed->atomic ? " (an inline box)" : "",
      computed->gone ? " (gone)" : "", computed->hidden ? " (invisible)" : "",
      computed->dropdown ? " (drops down on hover)" : "");
  say(out, "  color: #%06x on #%06x\n", computed->color & 0xffffff,
      computed->bg & 0xffffff);
  say(out, "  font: %.4gpx%s%s%s%s%s%s\n", (double)computed->size,
      computed->attr & CTUI_ATTR_BOLD ? " bold" : "",
      computed->attr & CTUI_ATTR_ITALIC ? " italic" : "",
      computed->attr & CTUI_ATTR_UNDERLINE
          ? (const char
                 *[]){" underline", " underline double", " underline wavy",
                      " underline dotted", " underline dashed",
                      " underline"}[CMARKUP_CSS_UL_STYLE(computed->attr) < 5
                                        ? CMARKUP_CSS_UL_STYLE(computed->attr)
                                        : 5]
          : "",
      computed->attr & CTUI_ATTR_STRIKE ? " line-through" : "",
      computed->attr & CMARKUP_CSS_ATTR_BLINK ? " blink" : "",
      computed->mono ? " monospace" : "");
  say(out, "  margin: %d %d %d %d px / padding: %d %d %d %d px\n", box->vpx[0],
      box->margin[CMARKUP_CSS_RIGHT] * 8, box->vpx[1],
      box->margin[CMARKUP_CSS_LEFT] * 8, box->vpx[2],
      box->pad[CMARKUP_CSS_RIGHT] * 8, box->vpx[3],
      box->pad[CMARKUP_CSS_LEFT] * 8);

  if (box->border[0] || box->border[1] || box->border[2] || box->border[3]) {
    say(out, "  border: %d %d %d %d px\n", box->border_px[0], box->border_px[1],
        box->border_px[2], box->border_px[3]);
  }

  if (box->width.v >= 0 && box->width.pct && box->width.off) {
    say(out, "  width: calc(%d%% %c %dpx)\n", box->width.v,
        box->width.off < 0 ? '-' : '+', abs(box->width.off) * 8);
  }

  else if (box->width.v >= 0) {
    say(out, "  width: %d%s\n",
        box->width.pct ? box->width.v : box->width.v * 8,
        box->width.pct ? "%" : "px");
  }

  cmarkup_css_styles_free(&styles);
  return 0;
}
