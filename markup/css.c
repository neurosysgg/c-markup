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

static int at(const CSS_LEX *lex, size_t ahead) {
  return lex->at + ahead < lex->n ? (unsigned char)lex->s[lex->at + ahead] : -1;
}

static int is_name_start(int ch) {
  return ch >= 0 && (isalpha(ch) || ch == '_' || ch >= 0x80);
}

static int is_name(int ch) {
  return is_name_start(ch) || (ch >= 0 && isdigit(ch)) || ch == '-';
}

static int is_space(int ch) {
  return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f';
}

static int escape_at(const CSS_LEX *lex, size_t ahead) {
  return at(lex, ahead) == '\\' && at(lex, ahead + 1) >= 0 &&
         at(lex, ahead + 1) != '\n';
}

static int ident_at(const CSS_LEX *lex, size_t ahead) {
  int ch = at(lex, ahead);
  if (ch == '-') {
    return is_name_start(at(lex, ahead + 1)) || at(lex, ahead + 1) == '-' ||
           escape_at(lex, ahead + 1);
  }

  return is_name_start(ch) || escape_at(lex, ahead);
}

static int number_at(const CSS_LEX *lex, size_t ahead) {
  int ch = at(lex, ahead);
  if (ch == '+' || ch == '-') {
    ahead++;
    ch = at(lex, ahead);
  }

  return (ch >= 0 && isdigit(ch)) ||
         (ch == '.' && at(lex, ahead + 1) >= 0 && isdigit(at(lex, ahead + 1)));
}

static void put(char *out, size_t cap, size_t *len, const char *text,
                size_t text_len) {
  if (*len + text_len < cap) {
    memcpy(out + *len, text, text_len);
    *len += text_len;
  }

  out[*len < cap ? *len : cap - 1] = '\0';
}

/* an escape at lex->at ('\\'): its character appended */
static void escape(CSS_LEX *lex, char *out, size_t cap, size_t *len) {
  lex->at++;
  int next = at(lex, 0);

  if (next < 0) {
    return;
  }

  if (isxdigit(next)) {
    uint32_t codepoint = 0;
    for (int k = 0; k < 6 && at(lex, 0) >= 0 && isxdigit(at(lex, 0)); k++) {
      int digit = at(lex, 0);
      codepoint = codepoint * 16 +
                  (uint32_t)(isdigit(digit) ? digit - '0'
                                            : (tolower(digit) - 'a' + 10));
      lex->at++;
    }

    if (is_space(at(lex, 0))) {
      lex->at++;
    }

    if (codepoint == 0 || codepoint > 0x10ffff ||
        (codepoint >= 0xd800 && codepoint <= 0xdfff)) {
      codepoint = 0xfffd;
    }

    char encoded[8];
    int encoded_len = ctui_utf8_encode(codepoint, encoded);

    put(out, cap, len, encoded, (size_t)encoded_len);
    return;
  }

  char ch = (char)next;
  put(out, cap, len, &ch, 1);
  lex->at++;
}

static void name(CSS_LEX *lex, char *out, size_t cap) {
  size_t len = 0;
  out[0] = '\0';

  while (lex->at < lex->n) {
    if (escape_at(lex, 0)) {
      escape(lex, out, cap, &len);
    }

    else if (is_name(at(lex, 0))) {
      char ch = (char)at(lex, 0);
      put(out, cap, &len, &ch, 1);
      lex->at++;
    }

    else {
      break;
    }
  }
}

static void string(CSS_LEX *lex, CSS_TOK *token) {
  int quote = at(lex, 0);
  lex->at++;
  size_t len = 0;

  token->v[0] = '\0';
  while (lex->at < lex->n) {
    int next = at(lex, 0);
    if (next == quote) {
      lex->at++;
      return;
    }

    if (next == '\n') {
      return; /* a bad string: it ends here */
    }

    if (next == '\\') {
      if (at(lex, 1) == '\n') {
        lex->at += 2;
      }

      else {
        escape(lex, token->v, sizeof token->v, &len);
      }

      continue;
    }

    char ch = (char)next;
    put(token->v, sizeof token->v, &len, &ch, 1);
    lex->at++;
  }
}

static void number(CSS_LEX *lex, CSS_TOK *token) {
  size_t start = lex->at;
  token->integer = 1;

  if (at(lex, 0) == '+' || at(lex, 0) == '-') {
    lex->at++;
  }

  while (at(lex, 0) >= 0 && isdigit(at(lex, 0))) {
    lex->at++;
  }

  if (at(lex, 0) == '.' && at(lex, 1) >= 0 && isdigit(at(lex, 1))) {
    token->integer = 0;
    lex->at++;

    while (at(lex, 0) >= 0 && isdigit(at(lex, 0))) {
      lex->at++;
    }
  }

  if ((at(lex, 0) == 'e' || at(lex, 0) == 'E') &&
      ((at(lex, 1) >= 0 && isdigit(at(lex, 1))) ||
       ((at(lex, 1) == '+' || at(lex, 1) == '-') && at(lex, 2) >= 0 &&
        isdigit(at(lex, 2))))) {
    token->integer = 0;
    lex->at += 2;

    while (at(lex, 0) >= 0 && isdigit(at(lex, 0))) {
      lex->at++;
    }
  }

  char buf[64];
  size_t len =
      lex->at - start < sizeof buf - 1 ? lex->at - start : sizeof buf - 1;

  memcpy(buf, lex->s + start, len);
  buf[len] = '\0';
  token->num = strtod(buf, NULL);

  if (at(lex, 0) == '%') {
    lex->at++;
    token->type = CSS_PERCENT;
  }

  else if (ident_at(lex, 0)) {
    name(lex, token->unit, sizeof token->unit);
    for (char *cur = token->unit; *cur; cur++) {
      *cur = (char)tolower((unsigned char)*cur);
    }

    token->type = CSS_DIMENSION;
  }

  else {
    token->type = CSS_NUMBER;
  }
}

static void url(CSS_LEX *lex, CSS_TOK *token) {
  size_t len = 0;
  token->v[0] = '\0';

  while (is_space(at(lex, 0))) {
    lex->at++;
  }

  while (lex->at < lex->n && at(lex, 0) != ')') {
    if (escape_at(lex, 0)) {
      escape(lex, token->v, sizeof token->v, &len);
      continue;
    }

    if (!is_space(at(lex, 0))) {
      char ch = (char)at(lex, 0);
      put(token->v, sizeof token->v, &len, &ch, 1);
    }

    lex->at++;
  }

  if (lex->at < lex->n) {
    lex->at++;
  }

  token->type = CSS_URL;
}

int cmarkup_css_lex(CSS_LEX *lex, CSS_TOK *token) {
  for (;;) {
    if (at(lex, 0) == '/' && at(lex, 1) == '*') {
      const char *comment_end = NULL;
      for (size_t k = lex->at + 2; k + 1 < lex->n && !comment_end; k++) {
        if (lex->s[k] == '*' && lex->s[k + 1] == '/') {
          comment_end = lex->s + k;
        }
      }

      lex->at = comment_end ? (size_t)(comment_end - lex->s) + 2 : lex->n;
      continue;
    }

    break;
  }

  token->start = lex->at;
  token->v[0] = token->unit[0] = '\0';
  token->num = 0;
  token->integer = token->id = 0;
  token->delim = 0;
  int ch = at(lex, 0);

  if (ch < 0) {
    token->type = CSS_EOF;
  }

  else if (is_space(ch)) {
    while (is_space(at(lex, 0))) {
      lex->at++;
    }

    token->type = CSS_WS;
  }

  else if (ch == '"' || ch == '\'') {
    string(lex, token);
    token->type = CSS_STRING;
  }

  else if (ch == '#' && (is_name(at(lex, 1)) || escape_at(lex, 1))) {
    lex->at++;
    token->id = ident_at(lex, 0);
    name(lex, token->v, sizeof token->v);
    token->type = CSS_HASH;
  }

  else if (number_at(lex, 0)) {
    number(lex, token);
  }

  else if (ch == '-' && at(lex, 1) == '-' && at(lex, 2) == '>') {
    lex->at += 3;
    token->type = CSS_CDO;
  }

  else if (ch == '<' && at(lex, 1) == '!' && at(lex, 2) == '-' &&
           at(lex, 3) == '-') {
    lex->at += 4;
    token->type = CSS_CDO;
  }

  else if (ident_at(lex, 0)) {
    name(lex, token->v, sizeof token->v);
    token->type = CSS_IDENT;

    if (at(lex, 0) == '(') {
      lex->at++;
      token->type = CSS_FUNCTION;

      if (!strcasecmp(token->v, "url")) {
        size_t first = lex->at;
        while (first < lex->n && is_space((unsigned char)lex->s[first])) {
          first++;
        }

        if (first >= lex->n ||
            (lex->s[first] != '"' && lex->s[first] != '\'')) {
          url(lex, token);
        }
      }
    }
  }

  else if (ch == '@' && ident_at(lex, 1)) {
    lex->at++;
    name(lex, token->v, sizeof token->v);
    token->type = CSS_AT;
  }

  else {
    static const char simple[] = ":;,[](){}";
    static const int types[] = {CSS_COLON,  CSS_SEMI,   CSS_COMMA,
                                CSS_LBRACK, CSS_RBRACK, CSS_LPAREN,
                                CSS_RPAREN, CSS_LBRACE, CSS_RBRACE};
    const char *found = strchr(simple, ch);

    lex->at++;
    if (found && ch) {
      token->type = types[found - simple];
    }

    else {
      token->type = CSS_DELIM;
      token->delim = (char)ch;
    }
  }

  token->end = lex->at;
  return token->type;
}

int cmarkup_css_peek(CSS_LEX *lex, CSS_TOK *token) {
  size_t keep = lex->at;
  int type = cmarkup_css_lex(lex, token);

  lex->at = keep;
  return type;
}

void cmarkup_css_skip_ws(CSS_LEX *lex) {
  CSS_TOK token;
  while (cmarkup_css_peek(lex, &token) == CSS_WS) {
    cmarkup_css_lex(lex, &token);
  }
}

void cmarkup_css_skip_block(CSS_LEX *lex, int close) {
  int want[64];
  int depth = 0;
  want[depth++] = close;
  CSS_TOK token;

  while (depth > 0) {
    int type = cmarkup_css_lex(lex, &token);
    if (type == CSS_EOF) {
      return;
    }

    if (type == want[depth - 1]) {
      depth--;
    }

    else if (type == CSS_LPAREN || type == CSS_FUNCTION) {
      if (depth < 64) {
        want[depth++] = CSS_RPAREN;
      }
    }

    else if (type == CSS_LBRACK) {
      if (depth < 64) {
        want[depth++] = CSS_RBRACK;
      }
    }

    else if (type == CSS_LBRACE) {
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

static uint32_t sheet_str(CMARKUP_CSS_SHEET *sheet, const char *text,
                          size_t len) {
  size_t at = sheet->pool.len;
  ctui_buf_add(&sheet->pool, text, len);
  ctui_buf_add(&sheet->pool, "", 1);

  return sheet->pool.s ? (uint32_t)at : 0;
}

/* where a string or comment starting at i ends (the offset after it); i
 * itself if none starts there */
static size_t skip_quoted(const char *text, size_t len, size_t i) {
  if (i >= len) {
    return i;
  }

  if (text[i] == '"' || text[i] == '\'') {
    char quote = text[i++];
    while (i < len && text[i] != quote && text[i] != '\n') {
      i += text[i] == '\\' && i + 1 < len ? 2 : 1;
    }

    return i < len ? i + 1 : len;
  }

  if (text[i] == '/' && i + 1 < len && text[i + 1] == '*') {
    for (i += 2; i + 1 < len; i++) {
      if (text[i] == '*' && text[i + 1] == '/') {
        return i + 2;
      }
    }

    return len;
  }

  return i;
}

/* from i on, the first of stops at nesting depth 0 (brackets, parens and
 * braces counted, strings and comments skipped): its offset, or len */
static size_t find_top(const char *text, size_t len, size_t i,
                       const char *stops) {
  int depth = 0;
  while (i < len) {
    size_t past = skip_quoted(text, len, i);
    if (past != i) {
      i = past;
      continue;
    }

    char ch = text[i];
    if (depth == 0 && strchr(stops, ch) && ch) {
      return i;
    }

    if (ch == '(' || ch == '[' || ch == '{') {
      depth++;
    }

    else if ((ch == ')' || ch == ']' || ch == '}') && depth > 0) {
      depth--;
    }

    else if (ch == '}' && depth == 0) {
      return strchr(stops, '}') ? i : len;
    }

    i++;
  }

  return len;
}

/* the '}' closing the '{' at open, or len */
static size_t block_end(const char *text, size_t len, size_t open) {
  int depth = 0;
  for (size_t i = open; i < len;) {
    size_t past = skip_quoted(text, len, i);
    if (past != i) {
      i = past;
      continue;
    }

    if (text[i] == '{') {
      depth++;
    }

    else if (text[i] == '}' && --depth == 0) {
      return i;
    }

    i++;
  }

  return len;
}

static void trim(const char *text, size_t *begin, size_t *end) {
  for (;;) {
    while (*begin < *end && is_space((unsigned char)text[*begin])) {
      (*begin)++;
    }

    while (*end > *begin && is_space((unsigned char)text[*end - 1])) {
      (*end)--;
    }

    /* comments at either end go too */
    if (*end - *begin >= 4 && text[*begin] == '/' && text[*begin + 1] == '*') {
      size_t past = skip_quoted(text, *end, *begin);
      if (past > *begin && past <= *end) {
        *begin = past;
        continue;
      }
    }

    if (*end - *begin >= 4 && text[*end - 1] == '/' && text[*end - 2] == '*') {
      size_t start = *end - 2;
      while (start > *begin + 1 &&
             !(text[start - 1] == '*' && text[start - 2] == '/')) {
        start--;
      }

      if (start > *begin + 1) {
        *end = start - 2;
        continue;
      }
    }

    return;
  }
}

static int prop_of(const char *name) {
  for (int prop = 0; prop < P_CUSTOM; prop++) {
    if (!strcmp(name, props[prop])) {
      return prop;
    }
  }

  /* CSS Grid's first names for the gaps, still around */
  return !strcmp(name, "grid-gap")          ? P_GAP
         : !strcmp(name, "grid-row-gap")    ? P_ROW_GAP
         : !strcmp(name, "grid-column-gap") ? P_COLUMN_GAP
                                            : -1;
}

/* display's value value[0..len) is one CSS knows (a word of an engine's own
 * too): -moz-inline-stack, an old Gecko's, would otherwise win over the
 * inline-block before it (Wikidot's tab bars) where a browser drops it */
static int display_ok(const char *value, size_t len) {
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
  CSS_LEX lex = {.s = value, .n = len};
  CSS_TOK token;
  int type;
  int any = 0;

  while ((type = cmarkup_css_lex(&lex, &token)) != CSS_EOF) {
    if (type == CSS_FUNCTION) {
      return 1; /* var(): known only when it's used */
    }

    if (type == CSS_WS) {
      continue;
    }

    int known = 0;
    for (int i = 0; type == CSS_IDENT && words[i] && !known; i++) {
      known = !strcasecmp(token.v, words[i]);
    }

    if (!known) {
      return 0;
    }

    any = 1;
  }

  return any;
}

/* one declaration, text[begin..end) */
static void decl(CMARKUP_CSS_SHEET *sheet, const char *text, size_t begin,
                 size_t end) {
  size_t colon = find_top(text, end, begin, ":");
  if (colon >= end) {
    return;
  }

  size_t name_begin = begin;
  size_t name_end = colon;
  size_t value_begin = colon + 1;
  size_t value_end = end;

  trim(text, &name_begin, &name_end);
  trim(text, &value_begin, &value_end);

  if (name_end == name_begin || name_end - name_begin > 128) {
    return;
  }

  char name[130];
  memcpy(name, text + name_begin, name_end - name_begin);
  name[name_end - name_begin] = '\0';
  int custom = name_end - name_begin > 2 && name[0] == '-' && name[1] == '-';

  if (!custom) {
    for (char *cur = name; *cur; cur++) {
      *cur = (char)tolower((unsigned char)*cur);
    }
  }

  int prop = custom ? P_CUSTOM : prop_of(name);
  if (prop < 0) {
    return;
  }

  /* "!important" at its end, any case, blanks allowed after the '!' */
  int important = 0;
  if (value_end - value_begin >= 10 &&
      !strncasecmp(text + value_end - 9, "important", 9)) {
    size_t bang = value_end - 9;
    while (bang > value_begin && is_space((unsigned char)text[bang - 1])) {
      bang--;
    }

    if (bang > value_begin && text[bang - 1] == '!') {
      important = 1;
      value_end = bang - 1;
      trim(text, &value_begin, &value_end);
    }
  }

  if ((value_end == value_begin && !custom) ||
      (prop == P_DISPLAY &&
       !display_ok(text + value_begin, value_end - value_begin))) {
    return;
  }

  if (sheet->ndecls == sheet->dcap) {
    int cap = sheet->dcap ? sheet->dcap * 2 : 64;
    CSS_DECL *grown = realloc(sheet->decls, (size_t)cap * sizeof *grown);

    if (!grown) {
      return;
    }

    sheet->decls = grown;
    sheet->dcap = cap;
  }

  sheet->decls[sheet->ndecls++] = (CSS_DECL){
      .prop = (uint16_t)prop,
      .important = (uint8_t)important,
      .name = custom ? sheet_str(sheet, name, strlen(name)) : 0,
      .value = sheet_str(sheet, text + value_begin, value_end - value_begin)};
}

uint32_t cmarkup_css_decls(CMARKUP_CSS_SHEET *sheet, const char *text,
                           size_t len, uint32_t *count) {
  uint32_t first = (uint32_t)sheet->ndecls;
  for (size_t i = 0; i < len;) {
    size_t end = find_top(text, len, i, ";");
    decl(sheet, text, i, end);
    i = end + 1;
  }

  *count = (uint32_t)sheet->ndecls - first;
  return first;
}

/* --- @media and @supports --- */

typedef struct {
  CSS_LEX lx;
  const CMARKUP_CSS_MEDIA *m;
  int bad;
} MQ;

static int mq_tok(MQ *query, CSS_TOK *token) {
  cmarkup_css_skip_ws(&query->lx);
  return cmarkup_css_lex(&query->lx, token);
}

static int mq_peek(MQ *query, CSS_TOK *token) {
  cmarkup_css_skip_ws(&query->lx);
  return cmarkup_css_peek(&query->lx, token);
}

/* a length in px: 1 if it is one we know */
static int px(const CSS_TOK *token, double *out) {
  if (token->type == CSS_NUMBER && token->num == 0) {
    *out = 0;
    return 1;
  }

  if (token->type != CSS_DIMENSION) {
    return 0;
  }

  if (!strcmp(token->unit, "px")) {
    *out = token->num;
  }

  else if (!strcmp(token->unit, "em") || !strcmp(token->unit, "rem")) {
    *out = token->num * 16;
  }

  else if (!strcmp(token->unit, "pt")) {
    *out = token->num * 4 / 3;
  }

  else {
    return 0;
  }

  return 1;
}

/* left < right by op ("<", "<=", ">", ">=", "=") */
static int compare(double left, const char *op, double right) {
  return !strcmp(op, "<")    ? left < right
         : !strcmp(op, "<=") ? left <= right
         : !strcmp(op, ">")  ? left > right
         : !strcmp(op, ">=") ? left >= right
                             : left == right;
}

/* a feature's value for the query's media: 1 with *number for a length one, 2
 * for a keyword (its match against word in *ok), 0 unknown */
static int feature(const MQ *query, const char *name, const CSS_TOK *value,
                   double *number) {
  if (!strcmp(name, "width") || !strcmp(name, "device-width")) {
    *number = query->m->width;
    return 1;
  }

  if (!strcmp(name, "height") || !strcmp(name, "device-height")) {
    *number = query->m->height;
    return 1;
  }

  const char *word = value ? value->v : "";
  if (!strcmp(name, "orientation")) {
    return 2 + !strcasecmp(word, query->m->width >= query->m->height
                                     ? "landscape"
                                     : "portrait");
  }

  if (!strcmp(name, "prefers-color-scheme")) {
    return 2 + !strcasecmp(word, query->m->dark ? "dark" : "light");
  }

  if (!strcmp(name, "prefers-reduced-motion")) {
    return 2 + (!value || !strcasecmp(word, "reduce"));
  }

  if (!strcmp(name, "hover") || !strcmp(name, "any-hover") ||
      !strcmp(name, "pointer") || !strcmp(name, "any-pointer")) {
    return 2 + (value && !strcasecmp(word, "none"));
  }

  if (!strcmp(name, "color") || !strcmp(name, "grid") ||
      !strcmp(name, "scripting")) {
    return 2 + (!strcmp(name, "color")
                    ? !value
                    : (value &&
                       !strcasecmp(word,
                                   !strcmp(name, "scripting") ? "none" : "0")));
  }

  return 0;
}

/* inside "( ... )" after its '(': a feature, the ')' taken */
static int mq_feature(MQ *query) {
  CSS_TOK tokens[6];
  int count = 0;
  char ops[2][3] = {"", ""};
  int nops = 0;

  for (;;) {
    CSS_TOK token;
    int type = mq_tok(query, &token);

    if (type == CSS_RPAREN || type == CSS_EOF) {
      break;
    }

    if (type == CSS_DELIM &&
        (token.delim == '<' || token.delim == '>' || token.delim == '=')) {
      if (nops < 2) {
        size_t op_len = strlen(ops[nops]);
        if (op_len < 2) {
          ops[nops][op_len] = token.delim;
          ops[nops][op_len + 1] = '\0';
        }

        CSS_TOK next;
        if (!(cmarkup_css_peek(&query->lx, &next) == CSS_DELIM &&
              next.delim == '=')) {
          nops++;
        }
      }

      continue;
    }

    if (type == CSS_FUNCTION) {
      /* calc() (min, max, clamp): its value as a length in px */
      char name[16];
      snprintf(name, sizeof name, "%s", token.v);
      size_t at = query->lx.at;
      CSS_CALC calc;

      if (cmarkup_css_calc(&query->lx, name, 16, query->m, &calc) &&
          calc.pct == 0) {
        token = (CSS_TOK){.type = CSS_DIMENSION, .num = calc.px};
        snprintf(token.unit, sizeof token.unit, "px");

        if (count < 6) {
          tokens[count++] = token;
        }

        continue;
      }

      query->lx.at = at;
    }

    if (type == CSS_LPAREN || type == CSS_FUNCTION) {
      cmarkup_css_skip_block(&query->lx, CSS_RPAREN);
      query->bad = 1;
      continue;
    }

    if (count < 6) {
      tokens[count++] = token;
    }
  }

  double value;
  double limit;

  if (count == 1 && tokens[0].type == CSS_IDENT && nops == 0) {
    int kind = feature(query, tokens[0].v, NULL, &value);
    return kind == 1 ? value != 0 : kind == 3;
  }

  if (count == 3 && tokens[0].type == CSS_IDENT &&
      tokens[1].type == CSS_COLON) {
    const char *name = tokens[0].v;
    int limit_sign = 0;

    if (!strncmp(name, "min-", 4) || !strncmp(name, "max-", 4)) {
      limit_sign = name[1] == 'i' ? 1 : -1;
      name += 4;
    }

    int kind = feature(query, name, &tokens[2], &value);
    if (kind == 1) {
      return px(&tokens[2], &limit) && (limit_sign > 0   ? value >= limit
                                        : limit_sign < 0 ? value <= limit
                                                         : value == limit);
    }

    return kind == 3;
  }

  /* ranges: "width < 600px", "600px <= width", "400px < width < 700px" */
  if (count == 2 && nops == 1) {
    int name_first = tokens[0].type == CSS_IDENT;
    const CSS_TOK *name_token = name_first ? &tokens[0] : &tokens[1];
    const CSS_TOK *value_token = name_first ? &tokens[1] : &tokens[0];

    if (feature(query, name_token->v, NULL, &value) != 1 ||
        !px(value_token, &limit)) {
      return 0;
    }

    return name_first ? compare(value, ops[0], limit)
                      : compare(limit, ops[0], value);
  }

  if (count == 3 && nops == 2 && tokens[1].type == CSS_IDENT) {
    double lo;
    double hi;

    if (feature(query, tokens[1].v, NULL, &value) != 1 ||
        !px(&tokens[0], &lo) || !px(&tokens[2], &hi)) {
      return 0;
    }

    return compare(lo, ops[0], value) && compare(value, ops[1], hi);
  }

  return 0;
}

static int mq_cond(MQ *query, int depth);

/* "(...)" or "not (...)": its truth */
static int mq_in_parens(MQ *query, int depth) {
  CSS_TOK token;
  int type = mq_tok(query, &token);

  if (type == CSS_IDENT && !strcasecmp(token.v, "not")) {
    return !mq_in_parens(query, depth + 1);
  }

  if (type != CSS_LPAREN || depth > 16) {
    query->bad = 1;
    return 0;
  }

  CSS_TOK first;
  CSS_TOK second;
  mq_peek(query, &first);
  size_t keep = query->lx.at;
  int nested = first.type == CSS_LPAREN;

  if (first.type == CSS_IDENT && !strcasecmp(first.v, "not")) {
    cmarkup_css_skip_ws(&query->lx);
    cmarkup_css_lex(&query->lx, &second);
    nested = mq_peek(query, &second) == CSS_LPAREN;
    query->lx.at = keep;
  }

  if (nested) {
    int holds = mq_cond(query, depth + 1);
    if (mq_tok(query, &token) != CSS_RPAREN) {
      query->bad = 1;
    }

    return holds;
  }

  return mq_feature(query);
}

/* conditions joined by and / or */
static int mq_cond(MQ *query, int depth) {
  int holds = mq_in_parens(query, depth);
  CSS_TOK token;

  while (mq_peek(query, &token) == CSS_IDENT &&
         (!strcasecmp(token.v, "and") || !strcasecmp(token.v, "or"))) {
    int is_and = !strcasecmp(token.v, "and");
    mq_tok(query, &token);
    int next_holds = mq_in_parens(query, depth);

    holds = is_and ? holds && next_holds : holds || next_holds;
  }

  return holds;
}

/* one query up to a ',' or the end */
static int mq_query(MQ *query) {
  CSS_TOK token;
  int type = mq_peek(query, &token);
  int negated = 0;

  if (type == CSS_IDENT && !strcasecmp(token.v, "not")) {
    CSS_LEX save = query->lx;
    mq_tok(query, &token);

    if (mq_peek(query, &token) == CSS_LPAREN) {
      query->lx = save; /* "not (...)": a condition */
    }

    else {
      negated = 1;
    }

    type = mq_peek(query, &token);
  }

  if (type == CSS_IDENT && !strcasecmp(token.v, "only")) {
    mq_tok(query, &token);
    type = mq_peek(query, &token);
  }

  int holds;
  if (type == CSS_IDENT && strcasecmp(token.v, "not")) {
    mq_tok(query, &token);
    holds = !strcasecmp(token.v, "all") || !strcasecmp(token.v, "screen");

    while (mq_peek(query, &token) == CSS_IDENT && !strcasecmp(token.v, "and")) {
      mq_tok(query, &token);
      int next_holds = mq_in_parens(query, 0);

      holds = holds && next_holds;
    }
  }

  else {
    holds = mq_cond(query, 0);
  }

  if (mq_peek(query, &token) != CSS_COMMA && token.type != CSS_EOF) {
    query->bad = 1;
  }

  return negated ? !holds : holds;
}

int cmarkup_css_media_match(const char *text, size_t len,
                            const CMARKUP_CSS_MEDIA *media) {
  MQ query = {.lx = {.s = text, .n = len}, .m = media};
  CSS_TOK token;

  if (mq_peek(&query, &token) == CSS_EOF) {
    return 1;
  }

  for (;;) {
    query.bad = 0;
    int holds = mq_query(&query);

    /* a query that can't be read is "not all"; the list goes on */
    if (!query.bad && holds) {
      return 1;
    }

    while (mq_peek(&query, &token) != CSS_COMMA && token.type != CSS_EOF) {
      mq_tok(&query, &token);
      if (token.type == CSS_LPAREN || token.type == CSS_FUNCTION) {
        cmarkup_css_skip_block(&query.lx, CSS_RPAREN);
      }
    }

    if (mq_tok(&query, &token) != CSS_COMMA) {
      return 0;
    }
  }
}

static int sup_cond(MQ *query, int depth);

/* "(prop: value)" holds (a browser has nearly all), "(cond)", "not ...",
 * selector(S) if we parse S */
static int sup_in_parens(MQ *query, int depth) {
  CSS_TOK token;
  int type = mq_tok(query, &token);

  if (depth > 16) {
    return 0;
  }

  if (type == CSS_IDENT && !strcasecmp(token.v, "not")) {
    return !sup_in_parens(query, depth + 1);
  }

  if (type == CSS_FUNCTION && !strcasecmp(token.v, "selector")) {
    size_t begin = query->lx.at;
    cmarkup_css_skip_block(&query->lx, CSS_RPAREN);
    size_t end = query->lx.at > begin ? query->lx.at - 1 : begin;
    char buf[512];

    if (end - begin >= sizeof buf) {
      return 0;
    }

    memcpy(buf, query->lx.s + begin, end - begin);
    buf[end - begin] = '\0';
    CMARKUP_CSS_SEL *sel = cmarkup_css_sel_parse(buf, NULL, 0);

    cmarkup_css_sel_free(sel);
    return sel != NULL;
  }

  if (type == CSS_FUNCTION) {
    cmarkup_css_skip_block(&query->lx, CSS_RPAREN);
    return 0;
  }

  if (type != CSS_LPAREN) {
    return 0;
  }

  CSS_TOK first;
  int nested = mq_peek(query, &first) == CSS_LPAREN ||
               (first.type == CSS_IDENT && !strcasecmp(first.v, "not")) ||
               first.type == CSS_FUNCTION;

  if (nested) {
    int holds = sup_cond(query, depth + 1);
    mq_tok(query, &token);
    return holds;
  }

  cmarkup_css_skip_block(&query->lx, CSS_RPAREN);
  return first.type == CSS_IDENT;
}

static int sup_cond(MQ *query, int depth) {
  int holds = sup_in_parens(query, depth);
  CSS_TOK token;

  while (mq_peek(query, &token) == CSS_IDENT &&
         (!strcasecmp(token.v, "and") || !strcasecmp(token.v, "or"))) {
    int is_and = !strcasecmp(token.v, "and");
    mq_tok(query, &token);
    int next_holds = sup_in_parens(query, depth);

    holds = is_and ? holds && next_holds : holds || next_holds;
  }

  return holds;
}

/* --- rules --- */

static int rule_add(CMARKUP_CSS_SHEET *sheet, const SEL_COMPLEX *complex,
                    uint32_t order, uint32_t first_decl, uint32_t ndecl) {
  if (sheet->nrules == sheet->rcap) {
    int cap = sheet->rcap ? sheet->rcap * 2 : 64;
    CSS_RULE *grown = realloc(sheet->rules, (size_t)cap * sizeof *grown);

    if (!grown) {
      return -1;
    }

    sheet->rules = grown;
    sheet->rcap = cap;
  }

  sheet->rules[sheet->nrules++] = (CSS_RULE){
      .x = complex, .order = order, .decl = first_decl, .ndecl = ndecl};
  return 0;
}

static int sel_keep(CMARKUP_CSS_SHEET *sheet, CMARKUP_CSS_SEL *sel) {
  if (sheet->nsels == sheet->scap) {
    int cap = sheet->scap ? sheet->scap * 2 : 64;
    CMARKUP_CSS_SEL **grown = realloc(sheet->sels, (size_t)cap * sizeof *grown);

    if (!grown) {
      return -1;
    }

    sheet->sels = grown;
    sheet->scap = cap;
  }

  sheet->sels[sheet->nsels++] = sel;
  return 0;
}

/* 1 if text[begin..end) holds an '&' outside its strings */
static int has_amp(const char *text, size_t begin, size_t end) {
  for (size_t i = begin; i < end;) {
    size_t past = skip_quoted(text, end, i);
    if (past != i) {
      i = past;
    }

    else if (text[i++] == '&') {
      return 1;
    }
  }

  return 0;
}

/* a nested rule's selector made whole: each of child's selectors with
 * '&' as :is(parent), or parent's descendant when it has none */
static void nest(const char *parent, const char *child, CTUI_BUF *out) {
  size_t len = strlen(child);
  int first = 1;

  for (size_t i = 0; i <= len;) {
    size_t comma = find_top(child, len, i, ",");
    size_t begin = i;
    size_t end = comma;

    trim(child, &begin, &end);
    if (end > begin) {
      ctui_buf_add(out, ", ", first ? 0 : 2);
      first = 0;

      if (!has_amp(child, begin, end)) {
        ctui_buf_printf(out, ":is(%s) ", parent);
      }

      for (size_t k = begin; k < end;) {
        size_t past = skip_quoted(child, end, k);
        if (past != k) {
          ctui_buf_add(out, child + k, past - k);
          k = past;
        }

        else if (child[k] == '&') {
          ctui_buf_printf(out, ":is(%s)", parent);
          k++;
        }

        else {
          ctui_buf_add(out, child + k, 1);
          k++;
        }
      }
    }

    i = comma + 1;
  }

  ctui_buf_add(out, "", 0);
}

static void rules(SP *parser, size_t from, size_t to, const char *parent,
                  int depth);

/* a style rule's block text[from..to) for the selector text sel_text: its
 * declarations, then its nested rules and conditions */
static void style_block(SP *parser, size_t from, size_t to,
                        const char *sel_text, int depth) {
  CMARKUP_CSS_SHEET *sheet = parser->sh;
  CMARKUP_CSS_SEL *sel = cmarkup_css_sel_parse(sel_text, NULL, 0);

  if (!sel) {
    return;
  }

  if (sel_keep(sheet, sel) != 0) {
    cmarkup_css_sel_free(sel);
    parser->failed = 1;
    return;
  }

  uint32_t first = (uint32_t)sheet->ndecls;
  /* the nested rules' places, taken after the declarations */
  size_t nested[64][4];
  int nnested = 0;
  const char *text = parser->s;

  for (size_t i = from; i < to;) {
    while (i < to && (is_space((unsigned char)text[i]) || text[i] == ';')) {
      i++;
    }

    if (i >= to) {
      break;
    }

    size_t past = skip_quoted(text, to, i);
    if (past != i && text[i] == '/') {
      i = past;
      continue;
    }

    size_t head_end = find_top(text, to, i, ";{");
    if (head_end < to && text[head_end] == '{') {
      size_t close = block_end(text, to, head_end);
      if (nnested < 64) {
        nested[nnested][0] = i;
        nested[nnested][1] = head_end;
        nested[nnested][2] = head_end + 1;
        nested[nnested][3] = close;
        nnested++;
      }

      i = close + 1;
      continue;
    }

    decl(sheet, text, i, head_end);
    i = head_end + 1;
  }

  uint32_t ndecls = (uint32_t)sheet->ndecls - first;
  uint32_t order = parser->order++;

  for (int i = 0; ndecls && i < sel->n; i++) {
    if (rule_add(sheet, &sel->x[i], order, first, ndecls) != 0) {
      parser->failed = 1;
    }
  }

  for (int k = 0; k < nnested && depth < SHEET_MAX_DEPTH; k++) {
    size_t begin = nested[k][0];
    size_t end = nested[k][1];

    trim(text, &begin, &end);
    if (begin < end && text[begin] == '@') {
      /* a condition around declarations for the same selector */
      rules(parser, begin, nested[k][3] < to ? nested[k][3] + 1 : to, sel_text,
            depth + 1);
      continue;
    }

    char *child = strndup(text + begin, end - begin);
    CTUI_BUF whole = {0};

    if (child) {
      nest(sel_text, child, &whole);
    }

    if (whole.s) {
      style_block(parser, nested[k][2], nested[k][3], whole.s, depth + 1);
    }

    free(whole.s);
    free(child);
  }
}

static int at_is(const char *text, size_t begin, size_t end, const char *name) {
  size_t name_len = strlen(name);
  return end - begin >= name_len + 1 &&
         !strncasecmp(text + begin + 1, name, name_len) &&
         (begin + 1 + name_len == end ||
          !is_name((unsigned char)text[begin + 1 + name_len]));
}

/* supports(...)'s inside from query: a declaration (which we say we have) or a
 * condition */
static int import_supports(MQ *query) {
  CSS_LEX ahead = query->lx;
  CSS_TOK token;

  cmarkup_css_skip_ws(&ahead);
  if (cmarkup_css_lex(&ahead, &token) == CSS_IDENT) {
    cmarkup_css_skip_ws(&ahead);
    if (cmarkup_css_peek(&ahead, &token) == CSS_COLON) {
      return 1;
    }
  }

  return sup_cond(query, 0);
}

/* "@import" text[begin..end): url("x") / "x", then layer / layer(name),
 * supports(...) and a media query list; kept when they hold */
static void import_rule(SP *parser, size_t begin, size_t end) {
  CMARKUP_CSS_SHEET *sheet = parser->sh;
  MQ query = {.lx = {.s = parser->s, .n = end, .at = begin},
              .m = &sheet->media};
  CSS_TOK token;
  int type = mq_tok(&query, &token);
  char href[sizeof token.v];

  if (type == CSS_FUNCTION && !strcasecmp(token.v, "url")) {
    if (mq_tok(&query, &token) != CSS_STRING) {
      return;
    }

    snprintf(href, sizeof href, "%s", token.v);
    if (mq_tok(&query, &token) != CSS_RPAREN) {
      return;
    }
  }

  else if (type == CSS_STRING || type == CSS_URL) {
    snprintf(href, sizeof href, "%s", token.v);
  }

  else {
    return;
  }

  if (!href[0]) {
    return;
  }

  if (mq_peek(&query, &token) == CSS_IDENT && !strcasecmp(token.v, "layer")) {
    mq_tok(&query, &token);
  }

  else if (token.type == CSS_FUNCTION && !strcasecmp(token.v, "layer")) {
    mq_tok(&query, &token);
    cmarkup_css_skip_block(&query.lx, CSS_RPAREN);
  }

  if (mq_peek(&query, &token) == CSS_FUNCTION &&
      !strcasecmp(token.v, "supports")) {
    mq_tok(&query, &token);
    size_t inside = query.lx.at;
    cmarkup_css_skip_block(&query.lx, CSS_RPAREN);
    MQ supports = {.lx = {.s = parser->s,
                          .n = query.lx.at > inside ? query.lx.at - 1 : inside,
                          .at = inside},
                   .m = &sheet->media};

    if (!import_supports(&supports)) {
      return;
    }
  }

  cmarkup_css_skip_ws(&query.lx);
  if (!cmarkup_css_media_match(parser->s + query.lx.at, end - query.lx.at,
                               &sheet->media)) {
    return;
  }

  if (sheet->nimports == sheet->icap) {
    int cap = sheet->icap ? sheet->icap * 2 : 4;
    uint32_t *grown = realloc(sheet->imports, sizeof *grown * (size_t)cap);

    if (!grown) {
      parser->failed = 1;
      return;
    }

    sheet->imports = grown;
    sheet->icap = cap;
  }

  uint32_t at = sheet_str(sheet, href, strlen(href));
  if (!at) {
    parser->failed = 1;
    return;
  }

  sheet->imports[sheet->nimports++] = at;
}

/* rules in text[from..to): style rules and at-rules; parent: the selector
 * text they nest in (NULL at the top) */
static void rules(SP *parser, size_t from, size_t to, const char *parent,
                  int depth) {
  const char *text = parser->s;
  for (size_t i = from; i < to && !parser->failed;) {
    size_t past = skip_quoted(text, to, i);
    if (past != i && text[i] == '/') {
      i = past;
      continue;
    }

    if (is_space((unsigned char)text[i]) || text[i] == ';' || text[i] == '}') {
      i++;
      continue;
    }

    if (i + 4 <= to && !memcmp(text + i, "<!--", 4)) {
      i += 4;
      continue;
    }

    if (i + 3 <= to && !memcmp(text + i, "-->", 3)) {
      i += 3;
      continue;
    }

    size_t head_end = find_top(text, to, i, text[i] == '@' ? ";{" : "{");
    if (head_end >= to && text[i] != '@') {
      return;
    }

    /* an at-statement may end with the sheet */
    if (head_end >= to || text[head_end] == ';') {
      /* @import (only before any rule), @charset, @layer a, b; ... */
      size_t name_end = i + 1;
      while (name_end < head_end && is_name((unsigned char)text[name_end])) {
        name_end++;
      }

      if (at_is(text, i, name_end, "import")) {
        if (!parser->body && !parent && depth == 0) {
          import_rule(parser, name_end, head_end);
        }
      }

      else if (!at_is(text, i, name_end, "charset") &&
               !at_is(text, i, name_end, "layer")) {
        parser->body = 1;
      }

      i = head_end + 1;
      continue;
    }

    parser->body = 1;
    size_t close = block_end(text, to, head_end);

    if (text[i] == '@') {
      size_t name_end = i + 1;
      while (name_end < head_end && is_name((unsigned char)text[name_end])) {
        name_end++;
      }

      int ok = 0;
      if (depth >= SHEET_MAX_DEPTH) {
        ok = 0;
      }

      else if (at_is(text, i, name_end, "media")) {
        ok = cmarkup_css_media_match(text + name_end, head_end - name_end,
                                     &parser->sh->media);
      }

      else if (at_is(text, i, name_end, "supports")) {
        MQ query = {.lx = {.s = text + name_end, .n = head_end - name_end},
                    .m = &parser->sh->media};
        ok = sup_cond(&query, 0);
      }

      else if (at_is(text, i, name_end, "layer")) {
        ok = 1;
      }

      else if (at_is(text, i, name_end, "-moz-document") ||
               at_is(text, i, name_end, "document")) {
        ok = cmarkup_css_document_match(text + name_end, head_end - name_end,
                                        parser->doc);
      }

      if (ok && parent) {
        /* inside a style rule: declarations for it, and nested rules */
        style_block(parser, head_end + 1, close, parent, depth + 1);
      }

      else if (ok) {
        rules(parser, head_end + 1, close, NULL, depth + 1);
      }
    }

    else {
      size_t begin = i;
      size_t end = head_end;
      trim(text, &begin, &end);
      char *sel = strndup(text + begin, end - begin);

      if (sel && parent) {
        CTUI_BUF whole = {0};
        nest(parent, sel, &whole);

        if (whole.s) {
          style_block(parser, head_end + 1, close, whole.s, depth + 1);
        }

        free(whole.s);
      }

      else if (sel) {
        style_block(parser, head_end + 1, close, sel, depth);
      }

      free(sel);
    }

    i = close + 1;
  }
}

void cmarkup_css_sheet_free(CMARKUP_CSS_SHEET *sheet) {
  if (!sheet) {
    return;
  }

  for (int i = 0; i < sheet->nsels; i++) {
    cmarkup_css_sel_free(sheet->sels[i]);
  }

  free(sheet->sels);
  free(sheet->rules);
  free(sheet->decls);
  free(sheet->imports);
  free(sheet->pool.s);
  free(sheet->where);
  free(sheet);
}

int cmarkup_css_sheet_rules(const CMARKUP_CSS_SHEET *sheet) {
  return sheet ? sheet->nrules : 0;
}

CMARKUP_CSS_SHEET *cmarkup_css_sheet_parse(const char *text, size_t len,
                                           const CMARKUP_CSS_MEDIA *media) {
  return cmarkup_css_sheet_parse_doc(text, len, media, NULL);
}

CMARKUP_CSS_SHEET *cmarkup_css_sheet_parse_doc(const char *text, size_t len,
                                               const CMARKUP_CSS_MEDIA *media,
                                               const char *url) {
  CMARKUP_CSS_SHEET *sheet = calloc(1, sizeof *sheet);
  if (!sheet) {
    return NULL;
  }

  sheet->media =
      media ? *media : (CMARKUP_CSS_MEDIA){.width = 640, .height = 400};
  sheet_str(sheet, "", 0);
  SP parser = {.sh = sheet, .s = text, .n = len, .doc = url};

  rules(&parser, 0, len, NULL, 0);
  if (parser.failed || !sheet->pool.s) {
    cmarkup_css_sheet_free(sheet);
    return NULL;
  }

  cmarkup_logf(CMARKUP_LOG_DEBUG, "css: %zu bytes, %d rules, %d declarations",
               len, sheet->nrules, sheet->ndecls);
  return sheet;
}
