/* strncasecmp is POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/css_internal.h"
#include "markup/log.h"
#include "markup/markup_internal.h"

#include "json/buf.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* A document's source as text in colours (ctui-web's View > Document
 * Source): one bare code block whose bytes carry hues, Firefox's
 * view-source colours in the theme's own -- tags purple, attribute names
 * orange, their values blue, comments green, doctypes grey, entities
 * red. What is text and what is a tag is the DOM's call (dom.c's, the
 * one the page was read with), so the colours say what the browser made
 * of it; a <style>'s text and a stylesheet go through the CSS lexer
 * (css.c's): selectors purple, properties orange, values blue, at-rules
 * and !important red, numbers and colours cyan, comments green; a style=
 * attribute's value as declarations. A <script>'s text is lexed as
 * JavaScript: keywords purple, strings and regular expressions blue,
 * numbers cyan, comments green. An href= / src= value, a stylesheet's
 * url() and @import are links (Firefox's view-source follows them). */

static int is_blank(char ch) {
  return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f';
}

enum {
  TAG = CMARKUP_CSS_HUE_MAGENTA,
  NAME = CMARKUP_CSS_HUE_YELLOW,
  VALUE = CMARKUP_CSS_HUE_BLUE,
  COMMENT = CMARKUP_CSS_HUE_GREEN,
  DECL = CMARKUP_CSS_HUE_DIM,
  ENTITY = CMARKUP_CSS_HUE_RED,
  AT = CMARKUP_CSS_HUE_RED,
  NUMBER = CMARKUP_CSS_HUE_CYAN,
};

static void paint(unsigned char *hue, size_t from, size_t to, int color) {
  memset(hue + from, color, to - from);
}

/* what the colouring writes: each byte's hue, its link (-1 none; NULL
 * when there's no document to hold links) */
typedef struct {
  const char *s;
  unsigned char *hue;
  int32_t *link;
  CMARKUP_MARKUP *m;
} SRC;

/* the source's bytes [from..to) a link to url[0..len) */
static void link_to(const SRC *source, size_t from, size_t to, const char *url,
                    size_t len) {
  while (len && is_blank(*url)) {
    url++;
    len--;
  }

  while (len && is_blank(url[len - 1])) {
    len--;
  }

  /* a NUL in it: no address */
  if (!source->link || !len || from >= to || memchr(url, '\0', len)) {
    return;
  }

  int link = cmarkup_link(source->m, url, len);
  for (size_t i = from; link >= 0 && i < to; i++) {
    source->link[i] = link;
  }
}

/* --- CSS --- */

/* the comments in text[from..to) (what the lexer skipped between tokens) */
static void css_gap(const char *text, unsigned char *hue, size_t from,
                    size_t to) {
  for (size_t i = from; i + 1 < to; i++) {
    if (text[i] == '/' && text[i + 1] == '*') {
      size_t end = i + 2;
      while (end + 1 < to && !(text[end] == '*' && text[end + 1] == '/')) {
        end++;
      }

      end = end + 1 < to ? end + 2 : to;
      paint(hue, i, end, COMMENT);
      i = end - 1;
    }
  }
}

/* what a block holds: rules (the sheet, @media's), or declarations (a
 * rule's, @font-face's) */
enum { RULES, DECLS };

#define CSS_DEPTH 32

/* text[from..to) as a stylesheet (decls: as a block's declarations, a
 * style= attribute's): its bytes' hues, its url()s and @imports links */
static void css_hues(const SRC *source, size_t from, size_t to, int decls) {
  const char *text = source->s;
  unsigned char *hue = source->hue;
  CSS_LEX lex = {.s = text + from, .n = to - from};
  CSS_TOK token;
  int stack[CSS_DEPTH] = {decls ? DECLS : RULES};
  int depth = 0;
  int at = 0;       /* in an at-rule's prelude */
  int at_block = 0; /* its block holds rules (@media) */
  int import = 0;   /* that prelude is an @import's */
  int value = 0;    /* in a declaration, past its ':' */
  int url_fn = 0;   /* the last token was "url(" */
  size_t last = 0;  /* where the last token ended (lex's offsets) */

  while (cmarkup_css_lex(&lex, &token) != CSS_EOF) {
    css_gap(text, hue, from + last, from + token.start);
    last = token.end;
    size_t begin = from + token.start;
    size_t end = from + token.end;
    int in_decls = stack[depth] == DECLS;
    int color = 0;

    /* url(x), url("x"), @import "x": the address a link */
    if (token.type == CSS_URL ||
        (token.type == CSS_STRING && (url_fn || import))) {
      /* inside the quotes, or "url(" ... ")" */
      size_t url_begin = begin + (token.type == CSS_STRING ? 1 : 4);
      size_t url_end = end;

      url_end -= url_end > url_begin &&
                 (text[url_end - 1] == ')' || text[url_end - 1] == text[begin]);
      link_to(source, url_begin, url_end, token.v, strlen(token.v));
    }

    url_fn = token.type == CSS_FUNCTION ? !strcasecmp(token.v, "url")
             : token.type == CSS_WS     ? url_fn
                                        : 0;
    switch (token.type) {
    case CSS_WS:
      break;
    case CSS_AT:
      at = 1;
      import = !strcasecmp(token.v, "import");
      at_block =
          !strcasecmp(token.v, "media") || !strcasecmp(token.v, "supports") ||
          !strcasecmp(token.v, "layer") || !strcasecmp(token.v, "container") ||
          !strcasecmp(token.v, "document") || !strcasecmp(token.v, "scope") ||
          !strcasecmp(token.v, "starting-style") ||
          strstr(token.v, "keyframes") != NULL; /* -webkit- too */
      color = AT;
      break;
    case CSS_LBRACE:
      if (depth + 1 < CSS_DEPTH) {
        depth++;
      }

      /* a rule's block (a nested one's too) holds declarations */
      stack[depth] = at && at_block ? RULES : DECLS;
      at = value = import = 0;
      break;
    case CSS_RBRACE:
      depth -= depth > 0;
      at = value = import = 0;
      break;
    case CSS_SEMI:
      at = value = import = 0;
      break;
    case CSS_COLON:
      if (in_decls && !at && !value) {
        value = 1;
        break;
      }

      color = at ? 0 : in_decls ? VALUE : TAG;
      break;
    case CSS_NUMBER:
    case CSS_PERCENT:
    case CSS_DIMENSION:
      color = at || in_decls ? NUMBER : TAG;
      break;
    case CSS_HASH:
      color = in_decls && !at ? NUMBER : TAG;
      break;
    case CSS_DELIM:
      color = token.delim == '!' && in_decls ? AT
              : at                           ? 0
              : in_decls                     ? VALUE
                                             : TAG;
      break;
    case CSS_CDO:
      color = COMMENT;
      break;
    default:
      if (at) {
        color = token.type == CSS_STRING || token.type == CSS_URL ? VALUE : 0;
      }

      else if (!in_decls) {
        color = TAG; /* a selector */
      }

      else if (token.type == CSS_IDENT && !strcasecmp(token.v, "important") &&
               begin > from && text[begin - 1] == '!') {
        color = AT;
      }

      else {
        color = value ? VALUE : NAME;
      }

      break;
    }

    if (color) {
      paint(hue, begin, end, color);
    }
  }

  css_gap(text, hue, from + last, to);
}

/* --- JavaScript --- */

static int js_word(char ch) {
  return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
         (ch >= '0' && ch <= '9') || ch == '_' || ch == '$' ||
         (unsigned char)ch >= 0x80;
}

static int js_keyword(const char *word, size_t len) {
  static const char *const keywords[] = {
      "async",     "await",    "break",    "case",    "catch",      "class",
      "const",     "continue", "debugger", "default", "delete",     "do",
      "else",      "export",   "extends",  "false",   "finally",    "for",
      "function",  "if",       "import",   "in",      "instanceof", "let",
      "new",       "null",     "of",       "return",  "static",     "super",
      "switch",    "this",     "throw",    "true",    "try",        "typeof",
      "undefined", "var",      "void",     "while",   "with",       "yield"};
  for (size_t i = 0; i < sizeof keywords / sizeof *keywords; i++) {
    if (strlen(keywords[i]) == len && !memcmp(keywords[i], word, len)) {
      return 1;
    }
  }

  return 0;
}

/* text[from..to) as JavaScript (or JSON): its bytes' hues. A '/' starts a
 * regular expression where a value is due (after an operator, an opening
 * bracket, a keyword like return, or at the start), else it divides */
static void js_hues(const SRC *source, size_t from, size_t to) {
  const char *text = source->s;
  unsigned char *hue = source->hue;
  int value_due = 1;

  for (size_t i = from; i < to;) {
    char ch = text[i];
    if (is_blank(ch)) {
      i++;
      continue;
    }

    size_t end = i + 1;
    if (ch == '/' && end < to && text[end] == '/') {
      while (end < to && text[end] != '\n') {
        end++;
      }

      paint(hue, i, end, COMMENT);
    }

    else if (ch == '/' && end < to && text[end] == '*') {
      end++;
      while (end + 1 < to && !(text[end] == '*' && text[end + 1] == '/')) {
        end++;
      }

      end = end + 1 < to ? end + 2 : to;
      paint(hue, i, end, COMMENT);
    }

    else if (ch == '"' || ch == '\'' || ch == '`' || (ch == '/' && value_due)) {
      /* a string, a template, a regular expression ([/] in a class) */
      int in_class = 0;
      while (end < to && (text[end] != ch || in_class) &&
             (ch == '`' || text[end] != '\n')) {
        in_class = ch == '/' && (text[end] == '['   ? 1
                                 : text[end] == ']' ? 0
                                                    : in_class);
        end += text[end] == '\\' && end + 1 < to ? 2 : 1;
      }

      end += end < to && text[end] == ch;
      while (ch == '/' && end < to && js_word(text[end])) {
        end++; /* its flags */
      }

      paint(hue, i, end, VALUE);
      value_due = 0;
    }

    else if ((ch >= '0' && ch <= '9') ||
             (ch == '.' && end < to && text[end] >= '0' && text[end] <= '9')) {
      while (end < to && (js_word(text[end]) || text[end] == '.')) {
        end++;
      }

      paint(hue, i, end, NUMBER);
      value_due = 0;
    }

    else if (js_word(ch)) {
      while (end < to && js_word(text[end])) {
        end++;
      }

      int is_keyword =
          (i == from || text[i - 1] != '.') && js_keyword(text + i, end - i);
      if (is_keyword) {
        paint(hue, i, end, TAG);
      }

      /* "return /x/" divides nothing; "this / 2" does */
      value_due = is_keyword && strncmp(text + i, "this", end - i) &&
                  strncmp(text + i, "super", end - i) &&
                  strncmp(text + i, "true", end - i) &&
                  strncmp(text + i, "false", end - i) &&
                  strncmp(text + i, "null", end - i) &&
                  strncmp(text + i, "undefined", end - i);
    }

    else {
      value_due = ch != ')' && ch != ']' && ch != '}';
    }

    i = end;
  }
}

/* --- HTML --- */

/* text: its entities */
static void text_hues(const SRC *source, size_t from, size_t to) {
  const char *text = source->s;
  for (size_t i = from; i < to; i++) {
    char entity[8];
    size_t entity_len =
        text[i] == '&' ? cmarkup_entity(text + i, to - i, entity) : 0;

    if (entity_len) {
      paint(source->hue, i, i + entity_len, ENTITY);
      i += entity_len - 1;
    }
  }
}

/* a start or end tag at text[i] ('<') up to its '>' (or to): where it ends.
 * An href= / src= value is a link, a style= value declarations */
static size_t tag_hues(const SRC *source, size_t i, size_t to) {
  const char *text = source->s;
  unsigned char *hue = source->hue;
  size_t at = i + 1 + (i + 1 < to && text[i + 1] == '/');

  while (at < to && !is_blank(text[at]) && text[at] != '>' && text[at] != '/') {
    at++;
  }

  paint(hue, i, at, TAG);
  while (at < to && text[at] != '>') {
    if (is_blank(text[at])) {
      at++;
      continue;
    }

    if (text[at] == '/') {
      hue[at++] = TAG;
      continue;
    }

    size_t name_begin = at;
    while (at < to && text[at] != '=' && text[at] != '>' &&
           !is_blank(text[at]) &&
           !(text[at] == '/' && at + 1 < to && text[at + 1] == '>')) {
      at++;
    }

    size_t name_len = at - name_begin;
    paint(hue, name_begin, at == name_begin ? ++at : at, NAME);
    size_t end = at;

    while (end < to && is_blank(text[end])) {
      end++;
    }

    if (end >= to || text[end] != '=') {
      continue;
    }

    end++;
    while (end < to && is_blank(text[end])) {
      end++;
    }

    /* the value, inside its quotes */
    size_t value_at = end;
    size_t value_begin;
    size_t value_end;

    if (end < to && (text[end] == '"' || text[end] == '\'')) {
      char quote = text[end++];
      value_begin = end;

      while (end < to && text[end] != quote) {
        end++;
      }

      value_end = end;
      end += end < to;
    }

    else {
      value_begin = end;
      while (end < to && !is_blank(text[end]) && text[end] != '>') {
        end++;
      }

      value_end = end;
    }

    paint(hue, value_at, end, VALUE);
    if ((name_len == 4 && !strncasecmp(text + name_begin, "href", 4)) ||
        (name_len == 3 && !strncasecmp(text + name_begin, "src", 3))) {
      link_to(source, value_begin, value_end, text + value_begin,
              value_end - value_begin);
    }

    else if (name_len == 5 && !strncasecmp(text + name_begin, "style", 5)) {
      css_hues(source, value_begin, value_end, 1);
    }

    at = end;
  }

  if (at < to) {
    hue[at++] = TAG;
  }

  return at;
}

/* markup between text nodes, text[from..to): tags, comments, doctypes */
static void markup_hues(const SRC *source, size_t from, size_t to) {
  const char *text = source->s;
  size_t i = from;

  while (i < to) {
    if (text[i] != '<') {
      i++;
    }

    else if (i + 3 < to && !memcmp(text + i, "<!--", 4)) {
      const char *comment_end = NULL;
      for (size_t k = i + 4; k + 2 < to && !comment_end; k++) {
        comment_end = memcmp(text + k, "-->", 3) ? NULL : text + k;
      }

      size_t end = comment_end ? (size_t)(comment_end - text) + 3 : to;
      paint(source->hue, i, end, COMMENT);
      i = end;
    }

    else if (i + 1 < to && (text[i + 1] == '!' || text[i + 1] == '?')) {
      const char *decl_end = memchr(text + i, '>', to - i);
      size_t end = decl_end ? (size_t)(decl_end - text) + 1 : to;

      paint(source->hue, i, end, DECL);
      i = end;
    }

    else {
      i = tag_hues(source, i, to);
    }
  }
}

/* a <script>'s type= is JavaScript or JSON (none is) */
static int script_js(const CMARKUP_DOM *dom, int elem) {
  const char *type = cmarkup_dom_attr(dom, elem, "type");
  return !type || !type[0] || strstr(type, "javascript") ||
         strstr(type, "ecmascript") || strstr(type, "json") ||
         !strcasecmp(type, "module");
}

/* the source's bytes' hues as HTML; -1 without memory */
static int html_hues(const SRC *source, size_t len) {
  const char *text = source->s;
  CMARKUP_DOM *dom = cmarkup_dom_parse(text, len);

  if (dom == NULL) {
    return -1;
  }

  size_t at = 0; /* the markup not coloured yet starts here */
  for (int i = 1; i < dom->nnodes; i++) {
    const CMARKUP_DOM_NODE *record = &dom->nodes[i];
    if (record->type != CMARKUP_DOM_TEXT || record->off < at) {
      continue;
    }

    markup_hues(source, at, record->off);
    const char *inside =
        record->parent > 0 ? cmarkup_dom_name(dom, record->parent) : "";

    if (!strcmp(inside, "style")) {
      css_hues(source, record->off, record->off + record->len, 0);
    }

    else if (!strcmp(inside, "script") && script_js(dom, record->parent)) {
      js_hues(source, record->off, record->off + record->len);
    }

    else if (!dom->nodes[record->parent].raw) {
      text_hues(source, record->off, record->off + record->len);
    }

    at = record->off + record->len;
  }

  markup_hues(source, at, len);
  cmarkup_dom_free(dom);
  return 0;
}

/* --- the document --- */

/* the code node's link ranges: [from, to) of its text a link */
static void range_add(MU_NODE *code, uint32_t from, uint32_t to, int32_t link) {
  MU_LINKED range = {.from = from, .to = to, .link = link};
  ctui_buf_add(&code->linked, (const char *)&range, sizeof range);
}

CMARKUP_MARKUP *cmarkup_source(const char *text, size_t len, int lang) {
  CMARKUP_MARKUP *markup = cmarkup_new();
  MU_NODE *code = markup ? cmarkup_node(markup->root, MU_CODE) : NULL;
  unsigned char *hue = lang ? calloc(len + 1, 1) : NULL;
  int32_t *link = lang ? malloc((len + 1) * sizeof *link) : NULL;
  SRC source = {.s = text, .hue = hue, .link = link, .m = markup};

  if (code == NULL || (lang && (hue == NULL || link == NULL))) {
    free(hue);
    free(link);
    cmarkup_free(markup);

    return NULL;
  }

  for (size_t i = 0; link && i <= len; i++) {
    link[i] = -1;
  }

  if (lang == CMARKUP_SOURCE_HTML && html_hues(&source, len) != 0) {
    free(hue);
    free(link);
    cmarkup_free(markup);

    return NULL;
  }

  if (lang == CMARKUP_SOURCE_CSS) {
    css_hues(&source, 0, len, 0);
  }

  code->bare = 1;
  /* the bytes as lines: CRs before a line break dropped, tabs to the next
   * eighth column, each byte's hue and link going with it */
  ctui_buf_add(&code->text, "", 0);

  if (hue) {
    ctui_buf_add(&code->hues, "", 0);
  }

  int col = 0;
  int32_t cur = -1; /* the link the text written last is in */
  uint32_t cur_at = 0;

  for (size_t i = 0; i < len; i++) {
    char ch = text[i];
    char hue_byte = hue ? (char)hue[i] : 0;

    if (ch == '\r' && i + 1 < len && text[i + 1] == '\n') {
      continue;
    }

    int32_t byte_link = link ? link[i] : -1;
    if (byte_link != cur) {
      if (cur >= 0) {
        range_add(code, cur_at, (uint32_t)code->text.len, cur);
      }

      cur = byte_link;
      cur_at = (uint32_t)code->text.len;
    }

    int repeat = 1;
    if (ch == '\t') {
      repeat = 8 - col % 8;
      ch = ' ';
    }

    for (int k = 0; k < repeat; k++) {
      ctui_buf_add(&code->text, &ch, 1);
      if (hue) {
        ctui_buf_add(&code->hues, &hue_byte, 1);
      }
    }

    col = ch == '\n'                           ? 0
          : ((unsigned char)ch & 0xc0) == 0x80 ? col
                                               : col + repeat;
  }

  if (cur >= 0) {
    range_add(code, cur_at, (uint32_t)code->text.len, cur);
  }

  free(hue);
  free(link);
  code->open = 0;
  markup->root->open = 0;
  cmarkup_logf(CMARKUP_LOG_DEBUG, "source: %zu bytes (%s)", len,
               lang == CMARKUP_SOURCE_HTML  ? "html"
               : lang == CMARKUP_SOURCE_CSS ? "css"
                                            : "text");

  return markup;
}
