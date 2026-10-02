/* strncasecmp is POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/css_internal.h"
#include "markup/markup_internal.h"

#include "ctui.h"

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

static int is_blank(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

enum {
  TAG = CTUI_WM_CSS_HUE_MAGENTA,
  NAME = CTUI_WM_CSS_HUE_YELLOW,
  VALUE = CTUI_WM_CSS_HUE_BLUE,
  COMMENT = CTUI_WM_CSS_HUE_GREEN,
  DECL = CTUI_WM_CSS_HUE_DIM,
  ENTITY = CTUI_WM_CSS_HUE_RED,
  AT = CTUI_WM_CSS_HUE_RED,
  NUMBER = CTUI_WM_CSS_HUE_CYAN,
};

static void paint(unsigned char *hue, size_t from, size_t to, int h) {
  memset(hue + from, h, to - from);
}

/* what the colouring writes: each byte's hue, its link (-1 none; NULL
 * when there's no document to hold links) */
typedef struct {
  const char *s;
  unsigned char *hue;
  int32_t *link;
  CTUI_WM_MARKUP *m;
} SRC;

/* s[from..to) a link to url[0..n) */
static void link_to(const SRC *x, size_t from, size_t to, const char *url,
                    size_t n) {
  while (n && is_blank(*url)) {
    url++;
    n--;
  }
  while (n && is_blank(url[n - 1])) {
    n--;
  }
  /* a NUL in it: no address */
  if (!x->link || !n || from >= to || memchr(url, '\0', n)) {
    return;
  }
  int l = ctui_wm_markup_link(x->m, url, n);
  for (size_t i = from; l >= 0 && i < to; i++) {
    x->link[i] = l;
  }
}

/* --- CSS --- */

/* the comments in s[from..to) (what the lexer skipped between tokens) */
static void css_gap(const char *s, unsigned char *hue, size_t from, size_t to) {
  for (size_t i = from; i + 1 < to; i++) {
    if (s[i] == '/' && s[i + 1] == '*') {
      size_t e = i + 2;
      while (e + 1 < to && !(s[e] == '*' && s[e + 1] == '/')) {
        e++;
      }
      e = e + 1 < to ? e + 2 : to;
      paint(hue, i, e, COMMENT);
      i = e - 1;
    }
  }
}

/* what a block holds: rules (the sheet, @media's), or declarations (a
 * rule's, @font-face's) */
enum { RULES, DECLS };

#define CSS_DEPTH 32

/* s[from..to) as a stylesheet (decls: as a block's declarations, a
 * style= attribute's): its bytes' hues, its url()s and @imports links */
static void css_hues(const SRC *x, size_t from, size_t to, int decls) {
  const char *s = x->s;
  unsigned char *hue = x->hue;
  CSS_LEX lx = {.s = s + from, .n = to - from};
  CSS_TOK t;
  int stack[CSS_DEPTH] = {decls ? DECLS : RULES};
  int depth = 0;
  int at = 0;       /* in an at-rule's prelude */
  int at_block = 0; /* its block holds rules (@media) */
  int import = 0;   /* that prelude is an @import's */
  int value = 0;    /* in a declaration, past its ':' */
  int url_fn = 0;   /* the last token was "url(" */
  size_t last = 0;  /* where the last token ended (lx's offsets) */
  while (ctui_wm_css_lex(&lx, &t) != CSS_EOF) {
    css_gap(s, hue, from + last, from + t.start);
    last = t.end;
    size_t a = from + t.start, b = from + t.end;
    int in_decls = stack[depth] == DECLS;
    int h = 0;
    /* url(x), url("x"), @import "x": the address a link */
    if (t.type == CSS_URL || (t.type == CSS_STRING && (url_fn || import))) {
      /* inside the quotes, or "url(" ... ")" */
      size_t ia = a + (t.type == CSS_STRING ? 1 : 4), ib = b;
      ib -= ib > ia && (s[ib - 1] == ')' || s[ib - 1] == s[a]);
      link_to(x, ia, ib, t.v, strlen(t.v));
    }
    url_fn = t.type == CSS_FUNCTION ? !strcasecmp(t.v, "url")
             : t.type == CSS_WS     ? url_fn
                                    : 0;
    switch (t.type) {
    case CSS_WS:
      break;
    case CSS_AT:
      at = 1;
      import = !strcasecmp(t.v, "import");
      at_block = !strcasecmp(t.v, "media") || !strcasecmp(t.v, "supports") ||
                 !strcasecmp(t.v, "layer") || !strcasecmp(t.v, "container") ||
                 !strcasecmp(t.v, "document") || !strcasecmp(t.v, "scope") ||
                 !strcasecmp(t.v, "starting-style") ||
                 strstr(t.v, "keyframes") != NULL; /* -webkit- too */
      h = AT;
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
      h = at ? 0 : in_decls ? VALUE : TAG;
      break;
    case CSS_NUMBER:
    case CSS_PERCENT:
    case CSS_DIMENSION:
      h = at || in_decls ? NUMBER : TAG;
      break;
    case CSS_HASH:
      h = in_decls && !at ? NUMBER : TAG;
      break;
    case CSS_DELIM:
      h = t.delim == '!' && in_decls ? AT : at ? 0 : in_decls ? VALUE : TAG;
      break;
    case CSS_CDO:
      h = COMMENT;
      break;
    default:
      if (at) {
        h = t.type == CSS_STRING || t.type == CSS_URL ? VALUE : 0;
      } else if (!in_decls) {
        h = TAG; /* a selector */
      } else if (t.type == CSS_IDENT && !strcasecmp(t.v, "important") &&
                 a > from && s[a - 1] == '!') {
        h = AT;
      } else {
        h = value ? VALUE : NAME;
      }
      break;
    }
    if (h) {
      paint(hue, a, b, h);
    }
  }
  css_gap(s, hue, from + last, to);
}

/* --- JavaScript --- */

static int js_word(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
         (c >= '0' && c <= '9') || c == '_' || c == '$' ||
         (unsigned char)c >= 0x80;
}

static int js_keyword(const char *w, size_t n) {
  static const char *const kw[] = {
      "async",     "await",    "break",    "case",    "catch",      "class",
      "const",     "continue", "debugger", "default", "delete",     "do",
      "else",      "export",   "extends",  "false",   "finally",    "for",
      "function",  "if",       "import",   "in",      "instanceof", "let",
      "new",       "null",     "of",       "return",  "static",     "super",
      "switch",    "this",     "throw",    "true",    "try",        "typeof",
      "undefined", "var",      "void",     "while",   "with",       "yield"};
  for (size_t i = 0; i < sizeof kw / sizeof *kw; i++) {
    if (strlen(kw[i]) == n && !memcmp(kw[i], w, n)) {
      return 1;
    }
  }
  return 0;
}

/* s[from..to) as JavaScript (or JSON): its bytes' hues. A '/' starts a
 * regular expression where a value is due (after an operator, an opening
 * bracket, a keyword like return, or at the start), else it divides */
static void js_hues(const SRC *x, size_t from, size_t to) {
  const char *s = x->s;
  unsigned char *hue = x->hue;
  int value_due = 1;
  for (size_t i = from; i < to;) {
    char c = s[i];
    if (is_blank(c)) {
      i++;
      continue;
    }
    size_t e = i + 1;
    if (c == '/' && e < to && s[e] == '/') {
      while (e < to && s[e] != '\n') {
        e++;
      }
      paint(hue, i, e, COMMENT);
    } else if (c == '/' && e < to && s[e] == '*') {
      e++;
      while (e + 1 < to && !(s[e] == '*' && s[e + 1] == '/')) {
        e++;
      }
      e = e + 1 < to ? e + 2 : to;
      paint(hue, i, e, COMMENT);
    } else if (c == '"' || c == '\'' || c == '`' || (c == '/' && value_due)) {
      /* a string, a template, a regular expression ([/] in a class) */
      int klass = 0;
      while (e < to && (s[e] != c || klass) && (c == '`' || s[e] != '\n')) {
        klass = c == '/' && (s[e] == '[' ? 1 : s[e] == ']' ? 0 : klass);
        e += s[e] == '\\' && e + 1 < to ? 2 : 1;
      }
      e += e < to && s[e] == c;
      while (c == '/' && e < to && js_word(s[e])) {
        e++; /* its flags */
      }
      paint(hue, i, e, VALUE);
      value_due = 0;
    } else if ((c >= '0' && c <= '9') ||
               (c == '.' && e < to && s[e] >= '0' && s[e] <= '9')) {
      while (e < to && (js_word(s[e]) || s[e] == '.')) {
        e++;
      }
      paint(hue, i, e, NUMBER);
      value_due = 0;
    } else if (js_word(c)) {
      while (e < to && js_word(s[e])) {
        e++;
      }
      int kw = (i == from || s[i - 1] != '.') && js_keyword(s + i, e - i);
      if (kw) {
        paint(hue, i, e, TAG);
      }
      /* "return /x/" divides nothing; "this / 2" does */
      value_due =
          kw && strncmp(s + i, "this", e - i) &&
          strncmp(s + i, "super", e - i) && strncmp(s + i, "true", e - i) &&
          strncmp(s + i, "false", e - i) && strncmp(s + i, "null", e - i) &&
          strncmp(s + i, "undefined", e - i);
    } else {
      value_due = c != ')' && c != ']' && c != '}';
    }
    i = e;
  }
}

/* --- HTML --- */

/* text: its entities */
static void text_hues(const SRC *x, size_t from, size_t to) {
  const char *s = x->s;
  for (size_t i = from; i < to; i++) {
    char ent[8];
    size_t k = s[i] == '&' ? ctui_wm_markup_entity(s + i, to - i, ent) : 0;
    if (k) {
      paint(x->hue, i, i + k, ENTITY);
      i += k - 1;
    }
  }
}

/* a start or end tag at s[i] ('<') up to its '>' (or to): where it ends.
 * An href= / src= value is a link, a style= value declarations */
static size_t tag_hues(const SRC *x, size_t i, size_t to) {
  const char *s = x->s;
  unsigned char *hue = x->hue;
  size_t k = i + 1 + (i + 1 < to && s[i + 1] == '/');
  while (k < to && !is_blank(s[k]) && s[k] != '>' && s[k] != '/') {
    k++;
  }
  paint(hue, i, k, TAG);
  while (k < to && s[k] != '>') {
    if (is_blank(s[k])) {
      k++;
      continue;
    }
    if (s[k] == '/') {
      hue[k++] = TAG;
      continue;
    }
    size_t a = k;
    while (k < to && s[k] != '=' && s[k] != '>' && !is_blank(s[k]) &&
           !(s[k] == '/' && k + 1 < to && s[k + 1] == '>')) {
      k++;
    }
    size_t an = k - a;
    paint(hue, a, k == a ? ++k : k, NAME);
    size_t e = k;
    while (e < to && is_blank(s[e])) {
      e++;
    }
    if (e >= to || s[e] != '=') {
      continue;
    }
    e++;
    while (e < to && is_blank(s[e])) {
      e++;
    }
    size_t v = e, va, vb; /* the value, inside its quotes */
    if (e < to && (s[e] == '"' || s[e] == '\'')) {
      char q = s[e++];
      va = e;
      while (e < to && s[e] != q) {
        e++;
      }
      vb = e;
      e += e < to;
    } else {
      va = e;
      while (e < to && !is_blank(s[e]) && s[e] != '>') {
        e++;
      }
      vb = e;
    }
    paint(hue, v, e, VALUE);
    if ((an == 4 && !strncasecmp(s + a, "href", 4)) ||
        (an == 3 && !strncasecmp(s + a, "src", 3))) {
      link_to(x, va, vb, s + va, vb - va);
    } else if (an == 5 && !strncasecmp(s + a, "style", 5)) {
      css_hues(x, va, vb, 1);
    }
    k = e;
  }
  if (k < to) {
    hue[k++] = TAG;
  }
  return k;
}

/* markup between text nodes, s[from..to): tags, comments, doctypes */
static void markup_hues(const SRC *x, size_t from, size_t to) {
  const char *s = x->s;
  size_t i = from;
  while (i < to) {
    if (s[i] != '<') {
      i++;
    } else if (i + 3 < to && !memcmp(s + i, "<!--", 4)) {
      const char *e = NULL;
      for (size_t k = i + 4; k + 2 < to && !e; k++) {
        e = memcmp(s + k, "-->", 3) ? NULL : s + k;
      }
      size_t end = e ? (size_t)(e - s) + 3 : to;
      paint(x->hue, i, end, COMMENT);
      i = end;
    } else if (i + 1 < to && (s[i + 1] == '!' || s[i + 1] == '?')) {
      const char *e = memchr(s + i, '>', to - i);
      size_t end = e ? (size_t)(e - s) + 1 : to;
      paint(x->hue, i, end, DECL);
      i = end;
    } else {
      i = tag_hues(x, i, to);
    }
  }
}

/* a <script>'s type= is JavaScript or JSON (none is) */
static int script_js(const CTUI_WM_DOM *d, int e) {
  const char *t = ctui_wm_dom_attr(d, e, "type");
  return !t || !t[0] || strstr(t, "javascript") || strstr(t, "ecmascript") ||
         strstr(t, "json") || !strcasecmp(t, "module");
}

/* the source's bytes' hues as HTML; -1 without memory */
static int html_hues(const SRC *x, size_t n) {
  const char *s = x->s;
  CTUI_WM_DOM *d = ctui_wm_dom_parse(s, n);
  if (d == NULL) {
    return -1;
  }
  size_t at = 0; /* the markup not coloured yet starts here */
  for (int i = 1; i < d->nnodes; i++) {
    const CTUI_WM_DOM_NODE *t = &d->nodes[i];
    if (t->type != CTUI_WM_DOM_TEXT || t->off < at) {
      continue;
    }
    markup_hues(x, at, t->off);
    const char *in = t->parent > 0 ? ctui_wm_dom_name(d, t->parent) : "";
    if (!strcmp(in, "style")) {
      css_hues(x, t->off, t->off + t->len, 0);
    } else if (!strcmp(in, "script") && script_js(d, t->parent)) {
      js_hues(x, t->off, t->off + t->len);
    } else if (!d->nodes[t->parent].raw) {
      text_hues(x, t->off, t->off + t->len);
    }
    at = t->off + t->len;
  }
  markup_hues(x, at, n);
  ctui_wm_dom_free(d);
  return 0;
}

/* --- the document --- */

/* the code node's link ranges: [from, to) of its text a link */
static void range_add(MU_NODE *code, uint32_t from, uint32_t to, int32_t l) {
  MU_LINKED r = {.from = from, .to = to, .link = l};
  ctui_wm_buf_add(&code->linked, (const char *)&r, sizeof r);
}

CTUI_WM_MARKUP *ctui_wm_markup_source(const char *text, size_t len, int lang) {
  CTUI_WM_MARKUP *m = ctui_wm_markup_new();
  MU_NODE *code = m ? ctui_wm_markup_node(m->root, MU_CODE) : NULL;
  unsigned char *hue = lang ? calloc(len + 1, 1) : NULL;
  int32_t *link = lang ? malloc((len + 1) * sizeof *link) : NULL;
  SRC x = {.s = text, .hue = hue, .link = link, .m = m};
  if (code == NULL || (lang && (hue == NULL || link == NULL))) {
    free(hue);
    free(link);
    ctui_wm_markup_free(m);
    return NULL;
  }
  for (size_t i = 0; link && i <= len; i++) {
    link[i] = -1;
  }
  if (lang == CTUI_WM_MARKUP_SOURCE_HTML && html_hues(&x, len) != 0) {
    free(hue);
    free(link);
    ctui_wm_markup_free(m);
    return NULL;
  }
  if (lang == CTUI_WM_MARKUP_SOURCE_CSS) {
    css_hues(&x, 0, len, 0);
  }
  code->bare = 1;
  /* the bytes as lines: CRs before a line break dropped, tabs to the next
   * eighth column, each byte's hue and link going with it */
  ctui_wm_buf_add(&code->text, "", 0);
  if (hue) {
    ctui_wm_buf_add(&code->hues, "", 0);
  }
  int col = 0;
  int32_t cur = -1; /* the link the text written last is in */
  uint32_t cur_at = 0;
  for (size_t i = 0; i < len; i++) {
    char c = text[i];
    char h = hue ? (char)hue[i] : 0;
    if (c == '\r' && i + 1 < len && text[i + 1] == '\n') {
      continue;
    }
    int32_t l = link ? link[i] : -1;
    if (l != cur) {
      if (cur >= 0) {
        range_add(code, cur_at, (uint32_t)code->text.len, cur);
      }
      cur = l;
      cur_at = (uint32_t)code->text.len;
    }
    int n = 1;
    if (c == '\t') {
      n = 8 - col % 8;
      c = ' ';
    }
    for (int k = 0; k < n; k++) {
      ctui_wm_buf_add(&code->text, &c, 1);
      if (hue) {
        ctui_wm_buf_add(&code->hues, &h, 1);
      }
    }
    col = c == '\n' ? 0 : ((unsigned char)c & 0xc0) == 0x80 ? col : col + n;
  }
  if (cur >= 0) {
    range_add(code, cur_at, (uint32_t)code->text.len, cur);
  }
  free(hue);
  free(link);
  code->open = 0;
  m->root->open = 0;
  ctui_logf(E_DBG, "[CTUI_WM:MARKUP] - source: %zu bytes (%s) @ tick %d\n", len,
            lang == CTUI_WM_MARKUP_SOURCE_HTML  ? "html"
            : lang == CTUI_WM_MARKUP_SOURCE_CSS ? "css"
                                                : "text",
            ctui_tick_advance());
  return m;
}
