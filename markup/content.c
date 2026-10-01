/* strcasecmp is POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/css_internal.h"

#include "ctui.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Generated content (::before / ::after's `content`) and what goes into
 * it: quotes by nesting, CSS counters (css-lists-3) along the cascade's
 * walk in document order:
 * each instance covers a node's subtree (a reset on an element: its
 * parent's, from the element on; on a pseudo-element: the element's), so
 * the instances in scope form a stack along the path to the root. */

/* is a an ancestor of e (or e)? */
static int covers(const CTUI_WM_DOM *d, int a, int e) {
  for (; e >= 0; e = d->nodes[e].parent) {
    if (e == a) {
      return 1;
    }
  }
  return 0;
}

void ctui_wm_css_counters_enter(CSS_COUNTERS *k, const CTUI_WM_DOM *d, int e) {
  while (k->n > 0 && !covers(d, k->c[k->n - 1].scope, d->nodes[e].parent)) {
    k->n--;
  }
}

static CSS_COUNTER *innermost(CSS_COUNTERS *k, const char *name) {
  for (int i = k->n - 1; i >= 0; i--) {
    if (!strcmp(k->c[i].name, name)) {
      return &k->c[i];
    }
  }
  return NULL;
}

/* a new instance: on top, or at the bottom for the root's scope (it covers
 * every other) */
static CSS_COUNTER *push(CSS_COUNTERS *k, const char *name, int scope) {
  if (k->n == k->cap) {
    int cap = k->cap ? k->cap * 2 : 16;
    if (cap > 4096) {
      return NULL; /* a page making counters without end */
    }
    CSS_COUNTER *c = realloc(k->c, (size_t)cap * sizeof *c);
    if (!c) {
      return NULL;
    }
    k->c = c;
    k->cap = cap;
  }
  CSS_COUNTER *c = &k->c[k->n];
  if (scope == 0) {
    memmove(k->c + 1, k->c, (size_t)k->n * sizeof *k->c);
    c = &k->c[0];
  }
  k->n++;
  snprintf(c->name, sizeof c->name, "%s", name);
  c->v = 0;
  c->scope = scope;
  return c;
}

/* one of counter-reset (0), -increment (1), -set (2): names, each with an
 * optional integer */
static void apply(CSS_COUNTERS *k, int what, const char *v, int scope) {
  CSS_LEX lx = {.s = v, .n = strlen(v)};
  CSS_TOK t, num;
  for (;;) {
    ctui_wm_css_skip_ws(&lx);
    if (ctui_wm_css_lex(&lx, &t) == CSS_EOF) {
      return;
    }
    if (t.type != CSS_IDENT || !strcasecmp(t.v, "none") ||
        !strcasecmp(t.v, "list-item") || !strcasecmp(t.v, "inherit") ||
        !strcasecmp(t.v, "initial") || !strcasecmp(t.v, "unset")) {
      continue; /* list-item: the lists number themselves */
    }
    long by = what == 1 ? 1 : 0;
    ctui_wm_css_skip_ws(&lx);
    if (ctui_wm_css_peek(&lx, &num) == CSS_NUMBER && num.integer) {
      ctui_wm_css_lex(&lx, &num);
      by = (long)num.num;
    }
    CSS_COUNTER *c = innermost(k, t.v);
    if (what == 0) {
      /* a sibling's reset of the same counter takes its place */
      c = c && c->scope == scope ? c : push(k, t.v, scope);
    } else if (!c) {
      /* used before any reset: one made, the root's (as browsers do: a
       * h2::before's increment alone numbers every h2) */
      c = push(k, t.v, 0);
    }
    if (c) {
      c->v = what == 1 ? c->v + by : by;
    }
  }
}

void ctui_wm_css_counters_apply(CSS_COUNTERS *k, int scope, const char *reset,
                                const char *incr, const char *set) {
  if (reset) {
    apply(k, 0, reset, scope);
  }
  if (incr) {
    apply(k, 1, incr, scope);
  }
  if (set) {
    apply(k, 2, set, scope);
  }
}

/* v in a counter style (a list-style-type's name) */
static void format(long v, const char *style, CTUI_WM_BUF *out) {
  char b[64];
  int upper = style[0] == 'u';
  if (!strcasecmp(style, "none")) {
    return;
  } else if (!strcasecmp(style, "disc")) {
    ctui_wm_buf_add(out, "•", strlen("•"));
  } else if (!strcasecmp(style, "circle")) {
    ctui_wm_buf_add(out, "◦", strlen("◦"));
  } else if (!strcasecmp(style, "square")) {
    ctui_wm_buf_add(out, "▪", strlen("▪"));
  } else if (!strcasecmp(style, "decimal-leading-zero")) {
    snprintf(b, sizeof b, v >= 0 && v < 10 ? "0%ld" : "%ld", v);
    ctui_wm_buf_add(out, b, strlen(b));
  } else if (v > 0 && (!strcasecmp(style, "lower-alpha") ||
                       !strcasecmp(style, "lower-latin") ||
                       !strcasecmp(style, "upper-alpha") ||
                       !strcasecmp(style, "upper-latin"))) {
    size_t n = 0;
    for (long x = v; x > 0 && n < sizeof b; x = (x - 1) / 26) {
      b[n++] = (char)((upper ? 'A' : 'a') + (x - 1) % 26);
    }
    for (size_t i = 0; i < n / 2; i++) {
      char c = b[i];
      b[i] = b[n - 1 - i];
      b[n - 1 - i] = c;
    }
    ctui_wm_buf_add(out, b, n);
  } else if (v > 0 && v < 4000 &&
             (!strcasecmp(style, "lower-roman") ||
              !strcasecmp(style, "upper-roman"))) {
    static const struct {
      int v;
      const char *s;
    } r[] = {{1000, "m"}, {900, "cm"}, {500, "d"}, {400, "cd"}, {100, "c"},
             {90, "xc"},  {50, "l"},   {40, "xl"}, {10, "x"},   {9, "ix"},
             {5, "v"},    {4, "iv"},   {1, "i"}};
    for (size_t i = 0; i < sizeof r / sizeof *r; i++) {
      for (; v >= r[i].v; v -= r[i].v) {
        for (const char *c = r[i].s; *c; c++) {
          char u = upper ? (char)(*c - 'a' + 'A') : *c;
          ctui_wm_buf_add(out, &u, 1);
        }
      }
    }
  } else {
    snprintf(b, sizeof b, "%ld", v);
    ctui_wm_buf_add(out, b, strlen(b));
  }
}

void ctui_wm_css_counter_text(const CSS_COUNTERS *k, const char *name,
                              const char *sep, const char *style,
                              CTUI_WM_BUF *out) {
  style = style && *style ? style : "decimal";
  int any = 0;
  for (int i = sep ? 0 : k->n - 1; i >= 0 && i < k->n; i += sep ? 1 : -1) {
    if (strcmp(k->c[i].name, name)) {
      continue;
    }
    if (any) {
      ctui_wm_buf_add(out, sep, strlen(sep));
    }
    format(k->c[i].v, style, out);
    any = 1;
    if (!sep) {
      break; /* counter(): the innermost */
    }
  }
  if (!any) {
    format(0, style, out); /* none in scope: a new one, at 0 */
  }
}

/* --- content --- */

static int kw(const char *value, const char *word) {
  CSS_LEX lx = {.s = value, .n = strlen(value)};
  CSS_TOK t;
  ctui_wm_css_skip_ws(&lx);
  return ctui_wm_css_lex(&lx, &t) == CSS_IDENT && !strcasecmp(t.v, word);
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

/* counter(name[, style]) / counters(name, sep[, style])'s arguments (its
 * name taken) as text into out */
static void counter(CSS_LEX *lx, int nested, const CSS_COUNTERS *k,
                    CTUI_WM_BUF *out) {
  CSS_TOK t;
  char name[64] = "", sep[64] = "", style[32] = "";
  int arg = 0;
  while (ctui_wm_css_lex(lx, &t) != CSS_EOF && t.type != CSS_RPAREN) {
    if (t.type == CSS_COMMA) {
      arg++;
    } else if (t.type == CSS_IDENT && arg == 0) {
      snprintf(name, sizeof name, "%s", t.v);
    } else if (t.type == CSS_STRING && nested && arg == 1) {
      snprintf(sep, sizeof sep, "%s", t.v);
    } else if (t.type == CSS_IDENT && arg == 1 + nested) {
      snprintf(style, sizeof style, "%s", t.v);
    } else if (t.type == CSS_FUNCTION || t.type == CSS_LPAREN) {
      ctui_wm_css_skip_block(lx, CSS_RPAREN);
    }
  }
  if (name[0]) {
    ctui_wm_css_counter_text(k, name, nested ? sep : NULL, style, out);
  }
}

int ctui_wm_css_content(const char *v, const CTUI_WM_DOM *d, int node,
                        const char *quotes, int depth, int *opened,
                        const CSS_COUNTERS *k, CTUI_WM_BUF *out) {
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
    } else if (t.type == CSS_FUNCTION &&
               (!strcasecmp(t.v, "counter") || !strcasecmp(t.v, "counters"))) {
      counter(&lx, !strcasecmp(t.v, "counters"), k, out);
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
