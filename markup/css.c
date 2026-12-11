/* strcasecmp is POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/css_internal.h"
#include "markup/log.h"

#include "core/utf8.h"
#include "json/buf.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* --- tokens --- */

static int at(const CSS_LEX *lx, size_t k) {
  return lx->at + k < lx->n ? (unsigned char)lx->s[lx->at + k] : -1;
}

static int is_name_start(int c) {
  return c >= 0 && (isalpha(c) || c == '_' || c >= 0x80);
}

static int is_name(int c) {
  return is_name_start(c) || (c >= 0 && isdigit(c)) || c == '-';
}

static int is_space(int c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static int escape_at(const CSS_LEX *lx, size_t k) {
  return at(lx, k) == '\\' && at(lx, k + 1) >= 0 && at(lx, k + 1) != '\n';
}

static int ident_at(const CSS_LEX *lx, size_t k) {
  int c = at(lx, k);
  if (c == '-') {
    return is_name_start(at(lx, k + 1)) || at(lx, k + 1) == '-' ||
           escape_at(lx, k + 1);
  }
  return is_name_start(c) || escape_at(lx, k);
}

static int number_at(const CSS_LEX *lx, size_t k) {
  int c = at(lx, k);
  if (c == '+' || c == '-') {
    k++;
    c = at(lx, k);
  }
  return (c >= 0 && isdigit(c)) ||
         (c == '.' && at(lx, k + 1) >= 0 && isdigit(at(lx, k + 1)));
}

static void put(char *v, size_t cap, size_t *len, const char *s, size_t n) {
  if (*len + n < cap) {
    memcpy(v + *len, s, n);
    *len += n;
  }
  v[*len < cap ? *len : cap - 1] = '\0';
}

/* an escape at lx->at ('\\'): its character appended */
static void escape(CSS_LEX *lx, char *v, size_t cap, size_t *len) {
  lx->at++;
  int c = at(lx, 0);
  if (c < 0) {
    return;
  }
  if (isxdigit(c)) {
    uint32_t cp = 0;
    for (int k = 0; k < 6 && at(lx, 0) >= 0 && isxdigit(at(lx, 0)); k++) {
      int h = at(lx, 0);
      cp = cp * 16 + (uint32_t)(isdigit(h) ? h - '0' : (tolower(h) - 'a' + 10));
      lx->at++;
    }
    if (is_space(at(lx, 0))) {
      lx->at++;
    }
    if (cp == 0 || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) {
      cp = 0xfffd;
    }
    char u[8];
    int k = ctui_utf8_encode(cp, u);
    put(v, cap, len, u, (size_t)k);
    return;
  }
  char ch = (char)c;
  put(v, cap, len, &ch, 1);
  lx->at++;
}

static void name(CSS_LEX *lx, char *v, size_t cap) {
  size_t len = 0;
  v[0] = '\0';
  while (lx->at < lx->n) {
    if (escape_at(lx, 0)) {
      escape(lx, v, cap, &len);
    } else if (is_name(at(lx, 0))) {
      char ch = (char)at(lx, 0);
      put(v, cap, &len, &ch, 1);
      lx->at++;
    } else {
      break;
    }
  }
}

static void string(CSS_LEX *lx, CSS_TOK *t) {
  int q = at(lx, 0);
  lx->at++;
  size_t len = 0;
  t->v[0] = '\0';
  while (lx->at < lx->n) {
    int c = at(lx, 0);
    if (c == q) {
      lx->at++;
      return;
    }
    if (c == '\n') {
      return; /* a bad string: it ends here */
    }
    if (c == '\\') {
      if (at(lx, 1) == '\n') {
        lx->at += 2;
      } else {
        escape(lx, t->v, sizeof t->v, &len);
      }
      continue;
    }
    char ch = (char)c;
    put(t->v, sizeof t->v, &len, &ch, 1);
    lx->at++;
  }
}

static void number(CSS_LEX *lx, CSS_TOK *t) {
  size_t start = lx->at;
  t->integer = 1;
  if (at(lx, 0) == '+' || at(lx, 0) == '-') {
    lx->at++;
  }
  while (at(lx, 0) >= 0 && isdigit(at(lx, 0))) {
    lx->at++;
  }
  if (at(lx, 0) == '.' && at(lx, 1) >= 0 && isdigit(at(lx, 1))) {
    t->integer = 0;
    lx->at++;
    while (at(lx, 0) >= 0 && isdigit(at(lx, 0))) {
      lx->at++;
    }
  }
  if ((at(lx, 0) == 'e' || at(lx, 0) == 'E') &&
      ((at(lx, 1) >= 0 && isdigit(at(lx, 1))) ||
       ((at(lx, 1) == '+' || at(lx, 1) == '-') && at(lx, 2) >= 0 &&
        isdigit(at(lx, 2))))) {
    t->integer = 0;
    lx->at += 2;
    while (at(lx, 0) >= 0 && isdigit(at(lx, 0))) {
      lx->at++;
    }
  }
  char buf[64];
  size_t n = lx->at - start < sizeof buf - 1 ? lx->at - start : sizeof buf - 1;
  memcpy(buf, lx->s + start, n);
  buf[n] = '\0';
  t->num = strtod(buf, NULL);
  if (at(lx, 0) == '%') {
    lx->at++;
    t->type = CSS_PERCENT;
  } else if (ident_at(lx, 0)) {
    name(lx, t->unit, sizeof t->unit);
    for (char *c = t->unit; *c; c++) {
      *c = (char)tolower((unsigned char)*c);
    }
    t->type = CSS_DIMENSION;
  } else {
    t->type = CSS_NUMBER;
  }
}

static void url(CSS_LEX *lx, CSS_TOK *t) {
  size_t len = 0;
  t->v[0] = '\0';
  while (is_space(at(lx, 0))) {
    lx->at++;
  }
  while (lx->at < lx->n && at(lx, 0) != ')') {
    if (escape_at(lx, 0)) {
      escape(lx, t->v, sizeof t->v, &len);
      continue;
    }
    if (!is_space(at(lx, 0))) {
      char ch = (char)at(lx, 0);
      put(t->v, sizeof t->v, &len, &ch, 1);
    }
    lx->at++;
  }
  if (lx->at < lx->n) {
    lx->at++;
  }
  t->type = CSS_URL;
}

int cmarkup_css_lex(CSS_LEX *lx, CSS_TOK *t) {
  for (;;) {
    if (at(lx, 0) == '/' && at(lx, 1) == '*') {
      const char *e = NULL;
      for (size_t k = lx->at + 2; k + 1 < lx->n && !e; k++) {
        if (lx->s[k] == '*' && lx->s[k + 1] == '/') {
          e = lx->s + k;
        }
      }
      lx->at = e ? (size_t)(e - lx->s) + 2 : lx->n;
      continue;
    }
    break;
  }
  t->start = lx->at;
  t->v[0] = t->unit[0] = '\0';
  t->num = 0;
  t->integer = t->id = 0;
  t->delim = 0;
  int c = at(lx, 0);
  if (c < 0) {
    t->type = CSS_EOF;
  } else if (is_space(c)) {
    while (is_space(at(lx, 0))) {
      lx->at++;
    }
    t->type = CSS_WS;
  } else if (c == '"' || c == '\'') {
    string(lx, t);
    t->type = CSS_STRING;
  } else if (c == '#' && (is_name(at(lx, 1)) || escape_at(lx, 1))) {
    lx->at++;
    t->id = ident_at(lx, 0);
    name(lx, t->v, sizeof t->v);
    t->type = CSS_HASH;
  } else if (number_at(lx, 0)) {
    number(lx, t);
  } else if (c == '-' && at(lx, 1) == '-' && at(lx, 2) == '>') {
    lx->at += 3;
    t->type = CSS_CDO;
  } else if (c == '<' && at(lx, 1) == '!' && at(lx, 2) == '-' &&
             at(lx, 3) == '-') {
    lx->at += 4;
    t->type = CSS_CDO;
  } else if (ident_at(lx, 0)) {
    name(lx, t->v, sizeof t->v);
    t->type = CSS_IDENT;
    if (at(lx, 0) == '(') {
      lx->at++;
      t->type = CSS_FUNCTION;
      if (!strcasecmp(t->v, "url")) {
        size_t k = lx->at;
        while (k < lx->n && is_space((unsigned char)lx->s[k])) {
          k++;
        }
        if (k >= lx->n || (lx->s[k] != '"' && lx->s[k] != '\'')) {
          url(lx, t);
        }
      }
    }
  } else if (c == '@' && ident_at(lx, 1)) {
    lx->at++;
    name(lx, t->v, sizeof t->v);
    t->type = CSS_AT;
  } else {
    static const char simple[] = ":;,[](){}";
    static const int types[] = {CSS_COLON,  CSS_SEMI,   CSS_COMMA,
                                CSS_LBRACK, CSS_RBRACK, CSS_LPAREN,
                                CSS_RPAREN, CSS_LBRACE, CSS_RBRACE};
    const char *p = strchr(simple, c);
    lx->at++;
    if (p && c) {
      t->type = types[p - simple];
    } else {
      t->type = CSS_DELIM;
      t->delim = (char)c;
    }
  }
  t->end = lx->at;
  return t->type;
}

int cmarkup_css_peek(CSS_LEX *lx, CSS_TOK *t) {
  size_t keep = lx->at;
  int type = cmarkup_css_lex(lx, t);
  lx->at = keep;
  return type;
}

void cmarkup_css_skip_ws(CSS_LEX *lx) {
  CSS_TOK t;
  while (cmarkup_css_peek(lx, &t) == CSS_WS) {
    cmarkup_css_lex(lx, &t);
  }
}

void cmarkup_css_skip_block(CSS_LEX *lx, int close) {
  int want[64];
  int depth = 0;
  want[depth++] = close;
  CSS_TOK t;
  while (depth > 0) {
    int type = cmarkup_css_lex(lx, &t);
    if (type == CSS_EOF) {
      return;
    }
    if (type == want[depth - 1]) {
      depth--;
    } else if (type == CSS_LPAREN || type == CSS_FUNCTION) {
      if (depth < 64) {
        want[depth++] = CSS_RPAREN;
      }
    } else if (type == CSS_LBRACK) {
      if (depth < 64) {
        want[depth++] = CSS_RBRACK;
      }
    } else if (type == CSS_LBRACE) {
      if (depth < 64) {
        want[depth++] = CSS_RBRACE;
      }
    }
  }
}

/* --- stylesheets --- */

static const char *const props[P_COUNT];

const char *cmarkup_css_prop_name(int prop) {
  return prop >= 0 && prop < P_COUNT && props[prop] ? props[prop] : "?";
}

static const char *const props[P_COUNT] = {
    [P_DISPLAY] = "display",
    [P_VISIBILITY] = "visibility",
    [P_WHITE_SPACE] = "white-space",
    [P_TEXT_TRANSFORM] = "text-transform",
    [P_FONT_WEIGHT] = "font-weight",
    [P_FONT_STYLE] = "font-style",
    [P_FONT_SIZE] = "font-size",
    [P_FONT] = "font",
    [P_FONT_FAMILY] = "font-family",
    [P_TEXT_DECORATION] = "text-decoration",
    [P_TEXT_DECORATION_LINE] = "text-decoration-line",
    [P_TEXT_DECORATION_STYLE] = "text-decoration-style",
    [P_TEXT_DECORATION_COLOR] = "text-decoration-color",
    [P_CONTENT] = "content",
    [P_LIST_STYLE] = "list-style",
    [P_LIST_STYLE_TYPE] = "list-style-type",
    [P_POSITION] = "position",
    [P_LEFT] = "left",
    [P_TOP] = "top",
    [P_RIGHT] = "right",
    [P_CLIP] = "clip",
    [P_CLIP_PATH] = "clip-path",
    [P_WIDTH] = "width",
    [P_HEIGHT] = "height",
    [P_MAX_HEIGHT] = "max-height",
    [P_OVERFLOW] = "overflow",
    [P_OPACITY] = "opacity",
    [P_TEXT_INDENT] = "text-indent",
    [P_TEXT_ALIGN] = "text-align",
    [P_QUOTES] = "quotes",
    [P_COLOR] = "color",
    [P_BACKGROUND_COLOR] = "background-color",
    [P_BACKGROUND] = "background",
    [P_BACKGROUND_IMAGE] = "background-image",
    [P_COUNTER_RESET] = "counter-reset",
    [P_COUNTER_INCREMENT] = "counter-increment",
    [P_COUNTER_SET] = "counter-set",
    [P_PADDING] = "padding",
    [P_PADDING_TOP] = "padding-top",
    [P_PADDING_RIGHT] = "padding-right",
    [P_PADDING_BOTTOM] = "padding-bottom",
    [P_PADDING_LEFT] = "padding-left",
    [P_PADDING_INLINE] = "padding-inline",
    [P_PADDING_INLINE_START] = "padding-inline-start",
    [P_PADDING_INLINE_END] = "padding-inline-end",
    [P_MARGIN] = "margin",
    [P_MARGIN_TOP] = "margin-top",
    [P_MARGIN_RIGHT] = "margin-right",
    [P_MARGIN_BOTTOM] = "margin-bottom",
    [P_MARGIN_LEFT] = "margin-left",
    [P_MARGIN_INLINE] = "margin-inline",
    [P_MARGIN_INLINE_START] = "margin-inline-start",
    [P_MARGIN_INLINE_END] = "margin-inline-end",
    [P_BORDER] = "border",
    [P_BORDER_TOP] = "border-top",
    [P_BORDER_RIGHT] = "border-right",
    [P_BORDER_BOTTOM] = "border-bottom",
    [P_BORDER_LEFT] = "border-left",
    [P_BORDER_WIDTH] = "border-width",
    [P_BORDER_STYLE] = "border-style",
    [P_BORDER_RADIUS] = "border-radius",
    [P_BORDER_COLLAPSE] = "border-collapse",
    [P_BORDER_COLOR] = "border-color",
    [P_BOX_SHADOW] = "box-shadow",
    [P_MIN_WIDTH] = "min-width",
    [P_MAX_WIDTH] = "max-width",
    [P_FLEX_DIRECTION] = "flex-direction",
    [P_FLEX_WRAP] = "flex-wrap",
    [P_FLEX_FLOW] = "flex-flow",
    [P_FLEX] = "flex",
    [P_FLEX_GROW] = "flex-grow",
    [P_FLEX_SHRINK] = "flex-shrink",
    [P_FLEX_BASIS] = "flex-basis",
    [P_GAP] = "gap",
    [P_ROW_GAP] = "row-gap",
    [P_COLUMN_GAP] = "column-gap",
    [P_JUSTIFY_CONTENT] = "justify-content",
    [P_ALIGN_ITEMS] = "align-items",
    [P_ORDER] = "order",
    [P_FLOAT] = "float",
    [P_CLEAR] = "clear",
    [P_VERTICAL_ALIGN] = "vertical-align",
    [P_OBJECT_FIT] = "object-fit",
    [P_OUTLINE] = "outline",
    [P_OUTLINE_STYLE] = "outline-style",
    [P_OUTLINE_WIDTH] = "outline-width",
    [P_OUTLINE_COLOR] = "outline-color",
    [P_GRID_TEMPLATE_COLUMNS] = "grid-template-columns",
    [P_GRID_TEMPLATE_AREAS] = "grid-template-areas",
    [P_GRID_TEMPLATE] = "grid-template",
    [P_GRID] = "grid",
    [P_GRID_COLUMN] = "grid-column",
    [P_GRID_COLUMN_START] = "grid-column-start",
    [P_GRID_COLUMN_END] = "grid-column-end",
    [P_GRID_AREA] = "grid-area",
    [P_GRID_TEMPLATE_ROWS] = "grid-template-rows",
    [P_GRID_ROW] = "grid-row",
    [P_GRID_ROW_START] = "grid-row-start",
    [P_GRID_ROW_END] = "grid-row-end",
};

/* nesting and at-rules deeper than this are skipped */
#define SHEET_MAX_DEPTH 16

typedef struct {
  CMARKUP_CSS_SHEET *sh;
  const char *s;
  size_t n;
  uint32_t order;
  int failed;
  int body;        /* past where @import may be: a rule or other at-rule seen */
  const char *doc; /* a user's sheet's page: @-moz-document judged on it */
} SP;

static uint32_t sheet_str(CMARKUP_CSS_SHEET *sh, const char *s, size_t n) {
  size_t at = sh->pool.len;
  ctui_buf_add(&sh->pool, s, n);
  ctui_buf_add(&sh->pool, "", 1);
  return sh->pool.s ? (uint32_t)at : 0;
}

/* where a string or comment starting at i ends (the offset after it); i
 * itself if none starts there */
static size_t skip_quoted(const char *s, size_t n, size_t i) {
  if (i >= n) {
    return i;
  }
  if (s[i] == '"' || s[i] == '\'') {
    char q = s[i++];
    while (i < n && s[i] != q && s[i] != '\n') {
      i += s[i] == '\\' && i + 1 < n ? 2 : 1;
    }
    return i < n ? i + 1 : n;
  }
  if (s[i] == '/' && i + 1 < n && s[i + 1] == '*') {
    for (i += 2; i + 1 < n; i++) {
      if (s[i] == '*' && s[i + 1] == '/') {
        return i + 2;
      }
    }
    return n;
  }
  return i;
}

/* from i on, the first of stops at nesting depth 0 (brackets, parens and
 * braces counted, strings and comments skipped): its offset, or n */
static size_t find_top(const char *s, size_t n, size_t i, const char *stops) {
  int depth = 0;
  while (i < n) {
    size_t k = skip_quoted(s, n, i);
    if (k != i) {
      i = k;
      continue;
    }
    char c = s[i];
    if (depth == 0 && strchr(stops, c) && c) {
      return i;
    }
    if (c == '(' || c == '[' || c == '{') {
      depth++;
    } else if ((c == ')' || c == ']' || c == '}') && depth > 0) {
      depth--;
    } else if (c == '}' && depth == 0) {
      return strchr(stops, '}') ? i : n;
    }
    i++;
  }
  return n;
}

/* the '}' closing the '{' at open, or n */
static size_t block_end(const char *s, size_t n, size_t open) {
  int depth = 0;
  for (size_t i = open; i < n;) {
    size_t k = skip_quoted(s, n, i);
    if (k != i) {
      i = k;
      continue;
    }
    if (s[i] == '{') {
      depth++;
    } else if (s[i] == '}' && --depth == 0) {
      return i;
    }
    i++;
  }
  return n;
}

static void trim(const char *s, size_t *a, size_t *b) {
  for (;;) {
    while (*a < *b && is_space((unsigned char)s[*a])) {
      (*a)++;
    }
    while (*b > *a && is_space((unsigned char)s[*b - 1])) {
      (*b)--;
    }
    /* comments at either end go too */
    if (*b - *a >= 4 && s[*a] == '/' && s[*a + 1] == '*') {
      size_t k = skip_quoted(s, *b, *a);
      if (k > *a && k <= *b) {
        *a = k;
        continue;
      }
    }
    if (*b - *a >= 4 && s[*b - 1] == '/' && s[*b - 2] == '*') {
      size_t k = *b - 2;
      while (k > *a + 1 && !(s[k - 1] == '*' && s[k - 2] == '/')) {
        k--;
      }
      if (k > *a + 1) {
        *b = k - 2;
        continue;
      }
    }
    return;
  }
}

static int prop_of(const char *name) {
  for (int p = 0; p < P_CUSTOM; p++) {
    if (!strcmp(name, props[p])) {
      return p;
    }
  }
  /* CSS Grid's first names for the gaps, still around */
  return !strcmp(name, "grid-gap")          ? P_GAP
         : !strcmp(name, "grid-row-gap")    ? P_ROW_GAP
         : !strcmp(name, "grid-column-gap") ? P_COLUMN_GAP
                                            : -1;
}

/* display's value v[0..n) is one CSS knows (a word of an engine's own
 * too): -moz-inline-stack, an old Gecko's, would otherwise win over the
 * inline-block before it (Wikidot's tab bars) where a browser drops it */
static int display_ok(const char *v, size_t n) {
  static const char *const words[] = {"none",
                                      "contents",
                                      "block",
                                      "inline",
                                      "inline-block",
                                      "inline-flex",
                                      "inline-grid",
                                      "inline-table",
                                      "flex",
                                      "grid",
                                      "flow",
                                      "flow-root",
                                      "list-item",
                                      "table",
                                      "table-row",
                                      "table-cell",
                                      "table-caption",
                                      "table-column",
                                      "table-column-group",
                                      "table-header-group",
                                      "table-footer-group",
                                      "table-row-group",
                                      "run-in",
                                      "ruby",
                                      "ruby-base",
                                      "ruby-text",
                                      "ruby-base-container",
                                      "ruby-text-container",
                                      "math",
                                      "-webkit-box",
                                      "-webkit-inline-box",
                                      "-webkit-flex",
                                      "-webkit-inline-flex",
                                      "-ms-flexbox",
                                      "-ms-inline-flexbox",
                                      "-ms-grid",
                                      "-ms-inline-grid",
                                      "inherit",
                                      "initial",
                                      "unset",
                                      "revert",
                                      "revert-layer",
                                      NULL};
  CSS_LEX lx = {.s = v, .n = n};
  CSS_TOK t;
  int type, any = 0;
  while ((type = cmarkup_css_lex(&lx, &t)) != CSS_EOF) {
    if (type == CSS_FUNCTION) {
      return 1; /* var(): known only when it's used */
    }
    if (type == CSS_WS) {
      continue;
    }
    int known = 0;
    for (int i = 0; type == CSS_IDENT && words[i] && !known; i++) {
      known = !strcasecmp(t.v, words[i]);
    }
    if (!known) {
      return 0;
    }
    any = 1;
  }
  return any;
}

/* one declaration, s[a..b) */
static void decl(CMARKUP_CSS_SHEET *sh, const char *s, size_t a, size_t b) {
  size_t colon = find_top(s, b, a, ":");
  if (colon >= b) {
    return;
  }
  size_t na = a, nb = colon, va = colon + 1, vb = b;
  trim(s, &na, &nb);
  trim(s, &va, &vb);
  if (nb == na || nb - na > 128) {
    return;
  }
  char name[130];
  memcpy(name, s + na, nb - na);
  name[nb - na] = '\0';
  int custom = nb - na > 2 && name[0] == '-' && name[1] == '-';
  if (!custom) {
    for (char *c = name; *c; c++) {
      *c = (char)tolower((unsigned char)*c);
    }
  }
  int prop = custom ? P_CUSTOM : prop_of(name);
  if (prop < 0) {
    return;
  }
  /* "!important" at its end, any case, blanks allowed after the '!' */
  int important = 0;
  if (vb - va >= 10 && !strncasecmp(s + vb - 9, "important", 9)) {
    size_t k = vb - 9;
    while (k > va && is_space((unsigned char)s[k - 1])) {
      k--;
    }
    if (k > va && s[k - 1] == '!') {
      important = 1;
      vb = k - 1;
      trim(s, &va, &vb);
    }
  }
  if ((vb == va && !custom) ||
      (prop == P_DISPLAY && !display_ok(s + va, vb - va))) {
    return;
  }
  if (sh->ndecls == sh->dcap) {
    int cap = sh->dcap ? sh->dcap * 2 : 64;
    CSS_DECL *d = realloc(sh->decls, (size_t)cap * sizeof *d);
    if (!d) {
      return;
    }
    sh->decls = d;
    sh->dcap = cap;
  }
  sh->decls[sh->ndecls++] =
      (CSS_DECL){.prop = (uint16_t)prop,
                 .important = (uint8_t)important,
                 .name = custom ? sheet_str(sh, name, strlen(name)) : 0,
                 .value = sheet_str(sh, s + va, vb - va)};
}

uint32_t cmarkup_css_decls(CMARKUP_CSS_SHEET *sh, const char *s, size_t len,
                           uint32_t *n) {
  uint32_t first = (uint32_t)sh->ndecls;
  for (size_t i = 0; i < len;) {
    size_t e = find_top(s, len, i, ";");
    decl(sh, s, i, e);
    i = e + 1;
  }
  *n = (uint32_t)sh->ndecls - first;
  return first;
}

/* --- @media and @supports --- */

typedef struct {
  CSS_LEX lx;
  const CMARKUP_CSS_MEDIA *m;
  int bad;
} MQ;

static int mq_tok(MQ *q, CSS_TOK *t) {
  cmarkup_css_skip_ws(&q->lx);
  return cmarkup_css_lex(&q->lx, t);
}

static int mq_peek(MQ *q, CSS_TOK *t) {
  cmarkup_css_skip_ws(&q->lx);
  return cmarkup_css_peek(&q->lx, t);
}

/* a length in px: 1 if it is one we know */
static int px(const CSS_TOK *t, double *v) {
  if (t->type == CSS_NUMBER && t->num == 0) {
    *v = 0;
    return 1;
  }
  if (t->type != CSS_DIMENSION) {
    return 0;
  }
  if (!strcmp(t->unit, "px")) {
    *v = t->num;
  } else if (!strcmp(t->unit, "em") || !strcmp(t->unit, "rem")) {
    *v = t->num * 16;
  } else if (!strcmp(t->unit, "pt")) {
    *v = t->num * 4 / 3;
  } else {
    return 0;
  }
  return 1;
}

/* a < b by op ("<", "<=", ">", ">=", "=") */
static int compare(double a, const char *op, double b) {
  return !strcmp(op, "<")    ? a < b
         : !strcmp(op, "<=") ? a <= b
         : !strcmp(op, ">")  ? a > b
         : !strcmp(op, ">=") ? a >= b
                             : a == b;
}

/* a feature's value for m: 1 with *v for a length one, 2 for a keyword
 * (its match against word in *ok), 0 unknown */
static int feature(const MQ *q, const char *name, const CSS_TOK *val,
                   double *v) {
  if (!strcmp(name, "width") || !strcmp(name, "device-width")) {
    *v = q->m->width;
    return 1;
  }
  if (!strcmp(name, "height") || !strcmp(name, "device-height")) {
    *v = q->m->height;
    return 1;
  }
  const char *w = val ? val->v : "";
  if (!strcmp(name, "orientation")) {
    return 2 + !strcasecmp(w, q->m->width >= q->m->height ? "landscape"
                                                          : "portrait");
  }
  if (!strcmp(name, "prefers-color-scheme")) {
    return 2 + !strcasecmp(w, q->m->dark ? "dark" : "light");
  }
  if (!strcmp(name, "prefers-reduced-motion")) {
    return 2 + (!val || !strcasecmp(w, "reduce"));
  }
  if (!strcmp(name, "hover") || !strcmp(name, "any-hover") ||
      !strcmp(name, "pointer") || !strcmp(name, "any-pointer")) {
    return 2 + (val && !strcasecmp(w, "none"));
  }
  if (!strcmp(name, "color") || !strcmp(name, "grid") ||
      !strcmp(name, "scripting")) {
    return 2 +
           (!strcmp(name, "color")
                ? !val
                : (val &&
                   !strcasecmp(w, !strcmp(name, "scripting") ? "none" : "0")));
  }
  return 0;
}

/* inside "( ... )" after its '(': a feature, the ')' taken */
static int mq_feature(MQ *q) {
  CSS_TOK t[6];
  int n = 0;
  char ops[2][3] = {"", ""};
  int nop = 0;
  for (;;) {
    CSS_TOK x;
    int type = mq_tok(q, &x);
    if (type == CSS_RPAREN || type == CSS_EOF) {
      break;
    }
    if (type == CSS_DELIM &&
        (x.delim == '<' || x.delim == '>' || x.delim == '=')) {
      if (nop < 2) {
        size_t l = strlen(ops[nop]);
        if (l < 2) {
          ops[nop][l] = x.delim;
          ops[nop][l + 1] = '\0';
        }
        CSS_TOK y;
        if (!(cmarkup_css_peek(&q->lx, &y) == CSS_DELIM && y.delim == '=')) {
          nop++;
        }
      }
      continue;
    }
    if (type == CSS_FUNCTION) {
      /* calc() (min, max, clamp): its value as a length in px */
      char name[16];
      snprintf(name, sizeof name, "%s", x.v);
      size_t at = q->lx.at;
      CSS_CALC cv;
      if (cmarkup_css_calc(&q->lx, name, 16, q->m, &cv) && cv.pct == 0) {
        x = (CSS_TOK){.type = CSS_DIMENSION, .num = cv.px};
        snprintf(x.unit, sizeof x.unit, "px");
        if (n < 6) {
          t[n++] = x;
        }
        continue;
      }
      q->lx.at = at;
    }
    if (type == CSS_LPAREN || type == CSS_FUNCTION) {
      cmarkup_css_skip_block(&q->lx, CSS_RPAREN);
      q->bad = 1;
      continue;
    }
    if (n < 6) {
      t[n++] = x;
    }
  }
  double v, x;
  if (n == 1 && t[0].type == CSS_IDENT && nop == 0) {
    int f = feature(q, t[0].v, NULL, &v);
    return f == 1 ? v != 0 : f == 3;
  }
  if (n == 3 && t[0].type == CSS_IDENT && t[1].type == CSS_COLON) {
    const char *nm = t[0].v;
    int lim = 0;
    if (!strncmp(nm, "min-", 4) || !strncmp(nm, "max-", 4)) {
      lim = nm[1] == 'i' ? 1 : -1;
      nm += 4;
    }
    int f = feature(q, nm, &t[2], &v);
    if (f == 1) {
      return px(&t[2], &x) && (lim > 0 ? v >= x : lim < 0 ? v <= x : v == x);
    }
    return f == 3;
  }
  /* ranges: "width < 600px", "600px <= width", "400px < width < 700px" */
  if (n == 2 && nop == 1) {
    int name_first = t[0].type == CSS_IDENT;
    const CSS_TOK *nt = name_first ? &t[0] : &t[1];
    const CSS_TOK *vt = name_first ? &t[1] : &t[0];
    if (feature(q, nt->v, NULL, &v) != 1 || !px(vt, &x)) {
      return 0;
    }
    return name_first ? compare(v, ops[0], x) : compare(x, ops[0], v);
  }
  if (n == 3 && nop == 2 && t[1].type == CSS_IDENT) {
    double lo, hi;
    if (feature(q, t[1].v, NULL, &v) != 1 || !px(&t[0], &lo) ||
        !px(&t[2], &hi)) {
      return 0;
    }
    return compare(lo, ops[0], v) && compare(v, ops[1], hi);
  }
  return 0;
}

static int mq_cond(MQ *q, int depth);

/* "(...)" or "not (...)": its truth */
static int mq_in_parens(MQ *q, int depth) {
  CSS_TOK t;
  int type = mq_tok(q, &t);
  if (type == CSS_IDENT && !strcasecmp(t.v, "not")) {
    return !mq_in_parens(q, depth + 1);
  }
  if (type != CSS_LPAREN || depth > 16) {
    q->bad = 1;
    return 0;
  }
  CSS_TOK a, b;
  mq_peek(q, &a);
  size_t keep = q->lx.at;
  int nested = a.type == CSS_LPAREN;
  if (a.type == CSS_IDENT && !strcasecmp(a.v, "not")) {
    cmarkup_css_skip_ws(&q->lx);
    cmarkup_css_lex(&q->lx, &b);
    nested = mq_peek(q, &b) == CSS_LPAREN;
    q->lx.at = keep;
  }
  if (nested) {
    int v = mq_cond(q, depth + 1);
    if (mq_tok(q, &t) != CSS_RPAREN) {
      q->bad = 1;
    }
    return v;
  }
  return mq_feature(q);
}

/* conditions joined by and / or */
static int mq_cond(MQ *q, int depth) {
  int v = mq_in_parens(q, depth);
  CSS_TOK t;
  while (mq_peek(q, &t) == CSS_IDENT &&
         (!strcasecmp(t.v, "and") || !strcasecmp(t.v, "or"))) {
    int and = !strcasecmp(t.v, "and");
    mq_tok(q, &t);
    int w = mq_in_parens(q, depth);
    v = and ? v && w : v || w;
  }
  return v;
}

/* one query up to a ',' or the end */
static int mq_query(MQ *q) {
  CSS_TOK t;
  int type = mq_peek(q, &t);
  int neg = 0;
  if (type == CSS_IDENT && !strcasecmp(t.v, "not")) {
    CSS_LEX save = q->lx;
    mq_tok(q, &t);
    if (mq_peek(q, &t) == CSS_LPAREN) {
      q->lx = save; /* "not (...)": a condition */
    } else {
      neg = 1;
    }
    type = mq_peek(q, &t);
  }
  if (type == CSS_IDENT && !strcasecmp(t.v, "only")) {
    mq_tok(q, &t);
    type = mq_peek(q, &t);
  }
  int v;
  if (type == CSS_IDENT && strcasecmp(t.v, "not")) {
    mq_tok(q, &t);
    v = !strcasecmp(t.v, "all") || !strcasecmp(t.v, "screen");
    while (mq_peek(q, &t) == CSS_IDENT && !strcasecmp(t.v, "and")) {
      mq_tok(q, &t);
      int w = mq_in_parens(q, 0);
      v = v && w;
    }
  } else {
    v = mq_cond(q, 0);
  }
  if (mq_peek(q, &t) != CSS_COMMA && t.type != CSS_EOF) {
    q->bad = 1;
  }
  return neg ? !v : v;
}

int cmarkup_css_media_match(const char *s, size_t n,
                            const CMARKUP_CSS_MEDIA *m) {
  MQ q = {.lx = {.s = s, .n = n}, .m = m};
  CSS_TOK t;
  if (mq_peek(&q, &t) == CSS_EOF) {
    return 1;
  }
  for (;;) {
    q.bad = 0;
    int v = mq_query(&q);
    /* a query that can't be read is "not all"; the list goes on */
    if (!q.bad && v) {
      return 1;
    }
    while (mq_peek(&q, &t) != CSS_COMMA && t.type != CSS_EOF) {
      mq_tok(&q, &t);
      if (t.type == CSS_LPAREN || t.type == CSS_FUNCTION) {
        cmarkup_css_skip_block(&q.lx, CSS_RPAREN);
      }
    }
    if (mq_tok(&q, &t) != CSS_COMMA) {
      return 0;
    }
  }
}

static int sup_cond(MQ *q, int depth);

/* "(prop: value)" holds (a browser has nearly all), "(cond)", "not ...",
 * selector(S) if we parse S */
static int sup_in_parens(MQ *q, int depth) {
  CSS_TOK t;
  int type = mq_tok(q, &t);
  if (depth > 16) {
    return 0;
  }
  if (type == CSS_IDENT && !strcasecmp(t.v, "not")) {
    return !sup_in_parens(q, depth + 1);
  }
  if (type == CSS_FUNCTION && !strcasecmp(t.v, "selector")) {
    size_t a = q->lx.at;
    cmarkup_css_skip_block(&q->lx, CSS_RPAREN);
    size_t b = q->lx.at > a ? q->lx.at - 1 : a;
    char buf[512];
    if (b - a >= sizeof buf) {
      return 0;
    }
    memcpy(buf, q->lx.s + a, b - a);
    buf[b - a] = '\0';
    CMARKUP_CSS_SEL *sel = cmarkup_css_sel_parse(buf, NULL, 0);
    cmarkup_css_sel_free(sel);
    return sel != NULL;
  }
  if (type == CSS_FUNCTION) {
    cmarkup_css_skip_block(&q->lx, CSS_RPAREN);
    return 0;
  }
  if (type != CSS_LPAREN) {
    return 0;
  }
  CSS_TOK a;
  int nested = mq_peek(q, &a) == CSS_LPAREN ||
               (a.type == CSS_IDENT && !strcasecmp(a.v, "not")) ||
               a.type == CSS_FUNCTION;
  if (nested) {
    int v = sup_cond(q, depth + 1);
    mq_tok(q, &t);
    return v;
  }
  cmarkup_css_skip_block(&q->lx, CSS_RPAREN);
  return a.type == CSS_IDENT;
}

static int sup_cond(MQ *q, int depth) {
  int v = sup_in_parens(q, depth);
  CSS_TOK t;
  while (mq_peek(q, &t) == CSS_IDENT &&
         (!strcasecmp(t.v, "and") || !strcasecmp(t.v, "or"))) {
    int and = !strcasecmp(t.v, "and");
    mq_tok(q, &t);
    int w = sup_in_parens(q, depth);
    v = and ? v && w : v || w;
  }
  return v;
}

/* --- rules --- */

static int rule_add(CMARKUP_CSS_SHEET *sh, const SEL_COMPLEX *x, uint32_t order,
                    uint32_t decl0, uint32_t ndecl) {
  if (sh->nrules == sh->rcap) {
    int cap = sh->rcap ? sh->rcap * 2 : 64;
    CSS_RULE *r = realloc(sh->rules, (size_t)cap * sizeof *r);
    if (!r) {
      return -1;
    }
    sh->rules = r;
    sh->rcap = cap;
  }
  sh->rules[sh->nrules++] =
      (CSS_RULE){.x = x, .order = order, .decl = decl0, .ndecl = ndecl};
  return 0;
}

static int sel_keep(CMARKUP_CSS_SHEET *sh, CMARKUP_CSS_SEL *sel) {
  if (sh->nsels == sh->scap) {
    int cap = sh->scap ? sh->scap * 2 : 64;
    CMARKUP_CSS_SEL **s = realloc(sh->sels, (size_t)cap * sizeof *s);
    if (!s) {
      return -1;
    }
    sh->sels = s;
    sh->scap = cap;
  }
  sh->sels[sh->nsels++] = sel;
  return 0;
}

/* 1 if s[a..b) holds an '&' outside its strings */
static int has_amp(const char *s, size_t a, size_t b) {
  for (size_t k = a; k < b;) {
    size_t q = skip_quoted(s, b, k);
    if (q != k) {
      k = q;
    } else if (s[k++] == '&') {
      return 1;
    }
  }
  return 0;
}

/* a nested rule's selector made whole: each of child's selectors with
 * '&' as :is(parent), or parent's descendant when it has none */
static void nest(const char *parent, const char *child, CTUI_BUF *out) {
  size_t n = strlen(child);
  int first = 1;
  for (size_t i = 0; i <= n;) {
    size_t e = find_top(child, n, i, ",");
    size_t a = i, b = e;
    trim(child, &a, &b);
    if (b > a) {
      ctui_buf_add(out, ", ", first ? 0 : 2);
      first = 0;
      if (!has_amp(child, a, b)) {
        ctui_buf_printf(out, ":is(%s) ", parent);
      }
      for (size_t k = a; k < b;) {
        size_t q = skip_quoted(child, b, k);
        if (q != k) {
          ctui_buf_add(out, child + k, q - k);
          k = q;
        } else if (child[k] == '&') {
          ctui_buf_printf(out, ":is(%s)", parent);
          k++;
        } else {
          ctui_buf_add(out, child + k, 1);
          k++;
        }
      }
    }
    i = e + 1;
  }
  ctui_buf_add(out, "", 0);
}

static void rules(SP *p, size_t from, size_t to, const char *parent, int depth);

/* a style rule's block s[from..to) for the selector text sel: its
 * declarations, then its nested rules and conditions */
static void style_block(SP *p, size_t from, size_t to, const char *sel_text,
                        int depth) {
  CMARKUP_CSS_SHEET *sh = p->sh;
  CMARKUP_CSS_SEL *sel = cmarkup_css_sel_parse(sel_text, NULL, 0);
  if (!sel) {
    return;
  }
  if (sel_keep(sh, sel) != 0) {
    cmarkup_css_sel_free(sel);
    p->failed = 1;
    return;
  }
  uint32_t first = (uint32_t)sh->ndecls;
  /* the nested rules' places, taken after the declarations */
  size_t nested[64][4];
  int nn = 0;
  const char *s = p->s;
  for (size_t i = from; i < to;) {
    while (i < to && (is_space((unsigned char)s[i]) || s[i] == ';')) {
      i++;
    }
    if (i >= to) {
      break;
    }
    size_t k = skip_quoted(s, to, i);
    if (k != i && s[i] == '/') {
      i = k;
      continue;
    }
    size_t e = find_top(s, to, i, ";{");
    if (e < to && s[e] == '{') {
      size_t close = block_end(s, to, e);
      if (nn < 64) {
        nested[nn][0] = i;
        nested[nn][1] = e;
        nested[nn][2] = e + 1;
        nested[nn][3] = close;
        nn++;
      }
      i = close + 1;
      continue;
    }
    decl(sh, s, i, e);
    i = e + 1;
  }
  uint32_t n = (uint32_t)sh->ndecls - first;
  uint32_t order = p->order++;
  for (int i = 0; n && i < sel->n; i++) {
    if (rule_add(sh, &sel->x[i], order, first, n) != 0) {
      p->failed = 1;
    }
  }
  for (int k = 0; k < nn && depth < SHEET_MAX_DEPTH; k++) {
    size_t a = nested[k][0], b = nested[k][1];
    trim(s, &a, &b);
    if (a < b && s[a] == '@') {
      /* a condition around declarations for the same selector */
      rules(p, a, nested[k][3] < to ? nested[k][3] + 1 : to, sel_text,
            depth + 1);
      continue;
    }
    char *child = strndup(s + a, b - a);
    CTUI_BUF whole = {0};
    if (child) {
      nest(sel_text, child, &whole);
    }
    if (whole.s) {
      style_block(p, nested[k][2], nested[k][3], whole.s, depth + 1);
    }
    free(whole.s);
    free(child);
  }
}

static int at_is(const char *s, size_t a, size_t b, const char *name) {
  size_t l = strlen(name);
  return b - a >= l + 1 && !strncasecmp(s + a + 1, name, l) &&
         (a + 1 + l == b || !is_name((unsigned char)s[a + 1 + l]));
}

/* supports(...)'s inside from q: a declaration (which we say we have) or a
 * condition */
static int import_supports(MQ *q) {
  CSS_LEX ahead = q->lx;
  CSS_TOK t;
  cmarkup_css_skip_ws(&ahead);
  if (cmarkup_css_lex(&ahead, &t) == CSS_IDENT) {
    cmarkup_css_skip_ws(&ahead);
    if (cmarkup_css_peek(&ahead, &t) == CSS_COLON) {
      return 1;
    }
  }
  return sup_cond(q, 0);
}

/* "@import" s[a..b): url("x") / "x", then layer / layer(name),
 * supports(...) and a media query list; kept when they hold */
static void import_rule(SP *p, size_t a, size_t b) {
  CMARKUP_CSS_SHEET *sh = p->sh;
  MQ q = {.lx = {.s = p->s, .n = b, .at = a}, .m = &sh->media};
  CSS_TOK t;
  int type = mq_tok(&q, &t);
  char href[sizeof t.v];
  if (type == CSS_FUNCTION && !strcasecmp(t.v, "url")) {
    if (mq_tok(&q, &t) != CSS_STRING) {
      return;
    }
    snprintf(href, sizeof href, "%s", t.v);
    if (mq_tok(&q, &t) != CSS_RPAREN) {
      return;
    }
  } else if (type == CSS_STRING || type == CSS_URL) {
    snprintf(href, sizeof href, "%s", t.v);
  } else {
    return;
  }
  if (!href[0]) {
    return;
  }
  if (mq_peek(&q, &t) == CSS_IDENT && !strcasecmp(t.v, "layer")) {
    mq_tok(&q, &t);
  } else if (t.type == CSS_FUNCTION && !strcasecmp(t.v, "layer")) {
    mq_tok(&q, &t);
    cmarkup_css_skip_block(&q.lx, CSS_RPAREN);
  }
  if (mq_peek(&q, &t) == CSS_FUNCTION && !strcasecmp(t.v, "supports")) {
    mq_tok(&q, &t);
    size_t in = q.lx.at;
    cmarkup_css_skip_block(&q.lx, CSS_RPAREN);
    MQ sq = {.lx = {.s = p->s, .n = q.lx.at > in ? q.lx.at - 1 : in, .at = in},
             .m = &sh->media};
    if (!import_supports(&sq)) {
      return;
    }
  }
  cmarkup_css_skip_ws(&q.lx);
  if (!cmarkup_css_media_match(p->s + q.lx.at, b - q.lx.at, &sh->media)) {
    return;
  }
  if (sh->nimports == sh->icap) {
    int cap = sh->icap ? sh->icap * 2 : 4;
    uint32_t *g = realloc(sh->imports, sizeof *g * (size_t)cap);
    if (!g) {
      p->failed = 1;
      return;
    }
    sh->imports = g;
    sh->icap = cap;
  }
  uint32_t at = sheet_str(sh, href, strlen(href));
  if (!at) {
    p->failed = 1;
    return;
  }
  sh->imports[sh->nimports++] = at;
}

/* rules in s[from..to): style rules and at-rules; parent: the selector
 * text they nest in (NULL at the top) */
static void rules(SP *p, size_t from, size_t to, const char *parent,
                  int depth) {
  const char *s = p->s;
  for (size_t i = from; i < to && !p->failed;) {
    size_t k = skip_quoted(s, to, i);
    if (k != i && s[i] == '/') {
      i = k;
      continue;
    }
    if (is_space((unsigned char)s[i]) || s[i] == ';' || s[i] == '}') {
      i++;
      continue;
    }
    if (i + 4 <= to && !memcmp(s + i, "<!--", 4)) {
      i += 4;
      continue;
    }
    if (i + 3 <= to && !memcmp(s + i, "-->", 3)) {
      i += 3;
      continue;
    }
    size_t e = find_top(s, to, i, s[i] == '@' ? ";{" : "{");
    if (e >= to && s[i] != '@') {
      return;
    }
    /* an at-statement may end with the sheet */
    if (e >= to || s[e] == ';') {
      /* @import (only before any rule), @charset, @layer a, b; ... */
      size_t na = i + 1;
      while (na < e && is_name((unsigned char)s[na])) {
        na++;
      }
      if (at_is(s, i, na, "import")) {
        if (!p->body && !parent && depth == 0) {
          import_rule(p, na, e);
        }
      } else if (!at_is(s, i, na, "charset") && !at_is(s, i, na, "layer")) {
        p->body = 1;
      }
      i = e + 1;
      continue;
    }
    p->body = 1;
    size_t close = block_end(s, to, e);
    if (s[i] == '@') {
      size_t na = i + 1;
      while (na < e && is_name((unsigned char)s[na])) {
        na++;
      }
      int ok = 0;
      if (depth >= SHEET_MAX_DEPTH) {
        ok = 0;
      } else if (at_is(s, i, na, "media")) {
        ok = cmarkup_css_media_match(s + na, e - na, &p->sh->media);
      } else if (at_is(s, i, na, "supports")) {
        MQ q = {.lx = {.s = s + na, .n = e - na}, .m = &p->sh->media};
        ok = sup_cond(&q, 0);
      } else if (at_is(s, i, na, "layer")) {
        ok = 1;
      } else if (at_is(s, i, na, "-moz-document") ||
                 at_is(s, i, na, "document")) {
        ok = cmarkup_css_document_match(s + na, e - na, p->doc);
      }
      if (ok && parent) {
        /* inside a style rule: declarations for it, and nested rules */
        style_block(p, e + 1, close, parent, depth + 1);
      } else if (ok) {
        rules(p, e + 1, close, NULL, depth + 1);
      }
    } else {
      size_t a = i, b = e;
      trim(s, &a, &b);
      char *sel = strndup(s + a, b - a);
      if (sel && parent) {
        CTUI_BUF whole = {0};
        nest(parent, sel, &whole);
        if (whole.s) {
          style_block(p, e + 1, close, whole.s, depth + 1);
        }
        free(whole.s);
      } else if (sel) {
        style_block(p, e + 1, close, sel, depth);
      }
      free(sel);
    }
    i = close + 1;
  }
}

void cmarkup_css_sheet_free(CMARKUP_CSS_SHEET *sh) {
  if (!sh) {
    return;
  }
  for (int i = 0; i < sh->nsels; i++) {
    cmarkup_css_sel_free(sh->sels[i]);
  }
  free(sh->sels);
  free(sh->rules);
  free(sh->decls);
  free(sh->imports);
  free(sh->pool.s);
  free(sh->where);
  free(sh);
}

int cmarkup_css_sheet_rules(const CMARKUP_CSS_SHEET *sh) {
  return sh ? sh->nrules : 0;
}

CMARKUP_CSS_SHEET *cmarkup_css_sheet_parse(const char *s, size_t n,
                                           const CMARKUP_CSS_MEDIA *media) {
  return cmarkup_css_sheet_parse_doc(s, n, media, NULL);
}

CMARKUP_CSS_SHEET *cmarkup_css_sheet_parse_doc(const char *s, size_t n,
                                               const CMARKUP_CSS_MEDIA *media,
                                               const char *url) {
  CMARKUP_CSS_SHEET *sh = calloc(1, sizeof *sh);
  if (!sh) {
    return NULL;
  }
  sh->media = media ? *media : (CMARKUP_CSS_MEDIA){.width = 640, .height = 400};
  sheet_str(sh, "", 0);
  SP p = {.sh = sh, .s = s, .n = n, .doc = url};
  rules(&p, 0, n, NULL, 0);
  if (p.failed || !sh->pool.s) {
    cmarkup_css_sheet_free(sh);
    return NULL;
  }
  cmarkup_logf(CMARKUP_LOG_DEBUG, "css: %zu bytes, %d rules, %d declarations",
               n, sh->nrules, sh->ndecls);
  return sh;
}
