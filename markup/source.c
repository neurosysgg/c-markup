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
 * and !important red, numbers and colours cyan, comments green. */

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

/* s[from..to) as a stylesheet: its bytes' hues */
static void css_hues(const char *s, unsigned char *hue, size_t from,
                     size_t to) {
  CSS_LEX lx = {.s = s + from, .n = to - from};
  CSS_TOK t;
  int stack[CSS_DEPTH] = {RULES};
  int depth = 0;
  int at = 0;       /* in an at-rule's prelude */
  int at_block = 0; /* its block holds rules (@media) */
  int value = 0;    /* in a declaration, past its ':' */
  size_t last = 0;  /* where the last token ended (lx's offsets) */
  while (ctui_wm_css_lex(&lx, &t) != CSS_EOF) {
    css_gap(s, hue, from + last, from + t.start);
    last = t.end;
    size_t a = from + t.start, b = from + t.end;
    int in_decls = stack[depth] == DECLS;
    int h = 0;
    switch (t.type) {
    case CSS_WS:
      break;
    case CSS_AT:
      at = 1;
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
      at = value = 0;
      break;
    case CSS_RBRACE:
      depth -= depth > 0;
      at = value = 0;
      break;
    case CSS_SEMI:
      at = value = 0;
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

/* --- HTML --- */

static int is_ws(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

/* text: its entities */
static void text_hues(const char *s, unsigned char *hue, size_t from,
                      size_t to) {
  for (size_t i = from; i < to; i++) {
    char ent[8];
    size_t k = s[i] == '&' ? ctui_wm_markup_entity(s + i, to - i, ent) : 0;
    if (k) {
      paint(hue, i, i + k, ENTITY);
      i += k - 1;
    }
  }
}

/* a start or end tag at s[i] ('<') up to its '>' (or to): where it ends */
static size_t tag_hues(const char *s, unsigned char *hue, size_t i, size_t to) {
  size_t k = i + 1 + (i + 1 < to && s[i + 1] == '/');
  while (k < to && !is_ws(s[k]) && s[k] != '>' && s[k] != '/') {
    k++;
  }
  paint(hue, i, k, TAG);
  while (k < to && s[k] != '>') {
    if (is_ws(s[k])) {
      k++;
      continue;
    }
    if (s[k] == '/') {
      hue[k++] = TAG;
      continue;
    }
    size_t a = k;
    while (k < to && s[k] != '=' && s[k] != '>' && !is_ws(s[k]) &&
           !(s[k] == '/' && k + 1 < to && s[k + 1] == '>')) {
      k++;
    }
    paint(hue, a, k == a ? ++k : k, NAME);
    size_t e = k;
    while (e < to && is_ws(s[e])) {
      e++;
    }
    if (e >= to || s[e] != '=') {
      continue;
    }
    e++;
    while (e < to && is_ws(s[e])) {
      e++;
    }
    size_t v = e;
    if (e < to && (s[e] == '"' || s[e] == '\'')) {
      char q = s[e++];
      while (e < to && s[e] != q) {
        e++;
      }
      e += e < to;
    } else {
      while (e < to && !is_ws(s[e]) && s[e] != '>') {
        e++;
      }
    }
    paint(hue, v, e, VALUE);
    k = e;
  }
  if (k < to) {
    hue[k++] = TAG;
  }
  return k;
}

/* markup between text nodes, s[from..to): tags, comments, doctypes */
static void markup_hues(const char *s, unsigned char *hue, size_t from,
                        size_t to) {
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
      paint(hue, i, end, COMMENT);
      i = end;
    } else if (i + 1 < to && (s[i + 1] == '!' || s[i + 1] == '?')) {
      const char *e = memchr(s + i, '>', to - i);
      size_t end = e ? (size_t)(e - s) + 1 : to;
      paint(hue, i, end, DECL);
      i = end;
    } else {
      i = tag_hues(s, hue, i, to);
    }
  }
}

/* s's bytes' hues as HTML; -1 without memory */
static int html_hues(const char *s, size_t n, unsigned char *hue) {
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
    markup_hues(s, hue, at, t->off);
    const char *in = t->parent > 0 ? ctui_wm_dom_name(d, t->parent) : "";
    if (!strcmp(in, "style")) {
      css_hues(s, hue, t->off, t->off + t->len);
    } else if (!d->nodes[t->parent].raw) {
      text_hues(s, hue, t->off, t->off + t->len);
    }
    at = t->off + t->len;
  }
  markup_hues(s, hue, at, n);
  ctui_wm_dom_free(d);
  return 0;
}

/* --- the document --- */

CTUI_WM_MARKUP *ctui_wm_markup_source(const char *text, size_t len, int lang) {
  unsigned char *hue = lang ? calloc(len + 1, 1) : NULL;
  if (lang && hue == NULL) {
    return NULL;
  }
  if (lang == CTUI_WM_MARKUP_SOURCE_HTML && html_hues(text, len, hue) != 0) {
    free(hue);
    return NULL;
  }
  if (lang == CTUI_WM_MARKUP_SOURCE_CSS) {
    css_hues(text, hue, 0, len);
  }
  CTUI_WM_MARKUP *m = ctui_wm_markup_new();
  MU_NODE *code = m ? ctui_wm_markup_node(m->root, MU_CODE) : NULL;
  if (code == NULL) {
    free(hue);
    ctui_wm_markup_free(m);
    return NULL;
  }
  code->bare = 1;
  /* the bytes as lines: CRs before a line break dropped, tabs to the next
   * eighth column, each byte's hue going with it */
  ctui_wm_buf_add(&code->text, "", 0);
  if (hue) {
    ctui_wm_buf_add(&code->hues, "", 0);
  }
  int col = 0;
  for (size_t i = 0; i < len; i++) {
    char c = text[i];
    char h = hue ? (char)hue[i] : 0;
    if (c == '\r' && i + 1 < len && text[i + 1] == '\n') {
      continue;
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
  free(hue);
  code->open = 0;
  m->root->open = 0;
  ctui_logf(E_DBG, "[CTUI_WM:MARKUP] - source: %zu bytes (%s) @ tick %d\n", len,
            lang == CTUI_WM_MARKUP_SOURCE_HTML  ? "html"
            : lang == CTUI_WM_MARKUP_SOURCE_CSS ? "css"
                                                : "text",
            ctui_tick_advance());
  return m;
}
