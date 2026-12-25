/* strcasecmp is POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/css_internal.h"

#include "core/utf8.h"
#include "json/buf.h"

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

/* is ancestor above elem (or elem itself)? */
static int covers(const CMARKUP_DOM *dom, int ancestor, int elem) {
  for (; elem >= 0; elem = dom->nodes[elem].parent) {
    if (elem == ancestor) {
      return 1;
    }
  }

  return 0;
}

void cmarkup_css_counters_enter(CSS_COUNTERS *counters, const CMARKUP_DOM *dom,
                                int elem) {
  while (counters->n > 0 && !covers(dom, counters->c[counters->n - 1].scope,
                                    dom->nodes[elem].parent)) {
    counters->n--;
  }
}

static CSS_COUNTER *innermost(CSS_COUNTERS *counters, const char *name) {
  for (int i = counters->n - 1; i >= 0; i--) {
    if (!strcmp(counters->c[i].name, name)) {
      return &counters->c[i];
    }
  }

  return NULL;
}

/* a new instance: on top, or at the bottom for the root's scope (it covers
 * every other) */
static CSS_COUNTER *push(CSS_COUNTERS *counters, const char *name, int scope) {
  if (counters->n == counters->cap) {
    int cap = counters->cap ? counters->cap * 2 : 16;
    if (cap > 4096) {
      return NULL; /* a page making counters without end */
    }

    CSS_COUNTER *grown = realloc(counters->c, (size_t)cap * sizeof *grown);
    if (!grown) {
      return NULL;
    }

    counters->c = grown;
    counters->cap = cap;
  }

  CSS_COUNTER *counter = &counters->c[counters->n];
  if (scope == 0) {
    memmove(counters->c + 1, counters->c,
            (size_t)counters->n * sizeof *counters->c);
    counter = &counters->c[0];
  }

  counters->n++;
  snprintf(counter->name, sizeof counter->name, "%s", name);
  counter->v = 0;
  counter->scope = scope;

  return counter;
}

/* one of counter-reset (0), -increment (1), -set (2): names, each with an
 * optional integer */
static void apply(CSS_COUNTERS *counters, int what, const char *value,
                  int scope) {
  CSS_LEX lex = {.s = value, .n = strlen(value)};
  CSS_TOK token;
  CSS_TOK num;

  for (;;) {
    cmarkup_css_skip_ws(&lex);
    if (cmarkup_css_lex(&lex, &token) == CSS_EOF) {
      return;
    }

    if (token.type != CSS_IDENT || !strcasecmp(token.v, "none") ||
        !strcasecmp(token.v, "list-item") || !strcasecmp(token.v, "inherit") ||
        !strcasecmp(token.v, "initial") || !strcasecmp(token.v, "unset")) {
      continue; /* list-item: the lists number themselves */
    }

    long by = what == 1 ? 1 : 0;
    cmarkup_css_skip_ws(&lex);

    if (cmarkup_css_peek(&lex, &num) == CSS_NUMBER && num.integer) {
      cmarkup_css_lex(&lex, &num);
      by = (long)num.num;
    }

    CSS_COUNTER *counter = innermost(counters, token.v);
    if (what == 0) {
      /* a sibling's reset of the same counter takes its place */
      counter = counter && counter->scope == scope
                    ? counter
                    : push(counters, token.v, scope);
    }

    else if (!counter) {
      /* used before any reset: one made, the root's (as browsers do: a
       * h2::before's increment alone numbers every h2) */
      counter = push(counters, token.v, 0);
    }

    if (counter) {
      counter->v = what == 1 ? counter->v + by : by;
    }
  }
}

void cmarkup_css_counters_apply(CSS_COUNTERS *counters, int scope,
                                const char *reset, const char *incr,
                                const char *set) {
  if (reset) {
    apply(counters, 0, reset, scope);
  }

  if (incr) {
    apply(counters, 1, incr, scope);
  }

  if (set) {
    apply(counters, 2, set, scope);
  }
}

/* value in a counter style (a list-style-type's name) */
static void format(long value, const char *style, CTUI_BUF *out) {
  char buf[64];
  int upper = style[0] == 'u';

  if (!strcasecmp(style, "none")) {
    return;
  }

  else if (!strcasecmp(style, "disc")) {
    ctui_buf_add(out, "•", strlen("•"));
  }

  else if (!strcasecmp(style, "circle")) {
    ctui_buf_add(out, "◦", strlen("◦"));
  }

  else if (!strcasecmp(style, "square")) {
    ctui_buf_add(out, "▪", strlen("▪"));
  }

  else if (!strcasecmp(style, "decimal-leading-zero")) {
    snprintf(buf, sizeof buf, value >= 0 && value < 10 ? "0%ld" : "%ld", value);
    ctui_buf_add(out, buf, strlen(buf));
  }

  else if (value > 0 && (!strcasecmp(style, "lower-alpha") ||
                         !strcasecmp(style, "lower-latin") ||
                         !strcasecmp(style, "upper-alpha") ||
                         !strcasecmp(style, "upper-latin"))) {
    size_t len = 0;
    for (long rest = value; rest > 0 && len < sizeof buf;
         rest = (rest - 1) / 26) {
      buf[len++] = (char)((upper ? 'A' : 'a') + (rest - 1) % 26);
    }

    for (size_t i = 0; i < len / 2; i++) {
      char ch = buf[i];
      buf[i] = buf[len - 1 - i];
      buf[len - 1 - i] = ch;
    }

    ctui_buf_add(out, buf, len);
  }

  else if (value > 0 && value < 4000 &&
           (!strcasecmp(style, "lower-roman") ||
            !strcasecmp(style, "upper-roman"))) {
    static const struct {
      int v;
      const char *s;
    } numerals[] = {{1000, "m"}, {900, "cm"}, {500, "d"}, {400, "cd"},
                    {100, "c"},  {90, "xc"},  {50, "l"},  {40, "xl"},
                    {10, "x"},   {9, "ix"},   {5, "v"},   {4, "iv"},
                    {1, "i"}};
    for (size_t i = 0; i < sizeof numerals / sizeof *numerals; i++) {
      for (; value >= numerals[i].v; value -= numerals[i].v) {
        for (const char *cur = numerals[i].s; *cur; cur++) {
          char ch = upper ? (char)(*cur - 'a' + 'A') : *cur;
          ctui_buf_add(out, &ch, 1);
        }
      }
    }
  }

  else {
    snprintf(buf, sizeof buf, "%ld", value);
    ctui_buf_add(out, buf, strlen(buf));
  }
}

void cmarkup_css_counter_text(const CSS_COUNTERS *counters, const char *name,
                              const char *sep, const char *style,
                              CTUI_BUF *out) {
  style = style && *style ? style : "decimal";
  int any = 0;

  for (int i = sep ? 0 : counters->n - 1; i >= 0 && i < counters->n;
       i += sep ? 1 : -1) {
    if (strcmp(counters->c[i].name, name)) {
      continue;
    }

    if (any) {
      ctui_buf_add(out, sep, strlen(sep));
    }

    format(counters->c[i].v, style, out);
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
  CSS_LEX lex = {.s = value, .n = strlen(value)};
  CSS_TOK token;

  cmarkup_css_skip_ws(&lex);
  return cmarkup_css_lex(&lex, &token) == CSS_IDENT &&
         !strcasecmp(token.v, word);
}

/* the open (or close) quote at depth from a quotes value (NULL / "auto":
 * the typographic ones, the inner pair from the second level on) into buf */
static const char *quote_at(const char *quotes, int depth, int close, char *buf,
                            size_t cap) {
  static const char *const defaults[2][2] = {{"“", "”"}, {"‘", "’"}};
  if (!quotes || !*quotes) {
    return defaults[depth > 0][close];
  }

  CSS_LEX lex = {.s = quotes, .n = strlen(quotes)};
  CSS_TOK token;
  int count = 0;
  int want = -1;

  /* the strings in pairs; past the last pair, the last again */
  while (cmarkup_css_lex(&lex, &token) != CSS_EOF) {
    if (token.type == CSS_IDENT) {
      return kw(quotes, "none") ? "" : defaults[depth > 0][close];
    }

    if (token.type != CSS_STRING) {
      continue;
    }

    if (count / 2 <= depth && count % 2 == close) {
      snprintf(buf, cap, "%s", token.v);
      want = count;
    }

    count++;
  }

  return want >= 0 && count % 2 == 0 ? buf : "";
}

/* counter(name[, style]) / counters(name, sep[, style])'s arguments (its
 * name taken) as text into out */
static void counter(CSS_LEX *lex, int nested, const CSS_COUNTERS *counters,
                    CTUI_BUF *out) {
  CSS_TOK token;
  char name[64] = "";
  char sep[64] = "";
  char style[32] = "";
  int arg = 0;

  while (cmarkup_css_lex(lex, &token) != CSS_EOF && token.type != CSS_RPAREN) {
    if (token.type == CSS_COMMA) {
      arg++;
    }

    else if (token.type == CSS_IDENT && arg == 0) {
      snprintf(name, sizeof name, "%s", token.v);
    }

    else if (token.type == CSS_STRING && nested && arg == 1) {
      snprintf(sep, sizeof sep, "%s", token.v);
    }

    else if (token.type == CSS_IDENT && arg == 1 + nested) {
      snprintf(style, sizeof style, "%s", token.v);
    }

    else if (token.type == CSS_FUNCTION || token.type == CSS_LPAREN) {
      cmarkup_css_skip_block(lex, CSS_RPAREN);
    }
  }

  if (name[0]) {
    cmarkup_css_counter_text(counters, name, nested ? sep : NULL, style, out);
  }
}

int cmarkup_css_content(const char *value, const CMARKUP_DOM *dom, int node,
                        const char *quotes, int depth, int *opened,
                        const CSS_COUNTERS *counters, CTUI_BUF *out) {
  CSS_LEX lex = {.s = value, .n = strlen(value)};
  CSS_TOK token;
  size_t start = out->len;
  char quote_buf[sizeof token.v];

  while (cmarkup_css_lex(&lex, &token) != CSS_EOF) {
    const char *add = NULL;
    if (token.type == CSS_STRING) {
      add = token.v;
    }

    else if (token.type == CSS_IDENT) {
      if (!strcasecmp(token.v, "none") || !strcasecmp(token.v, "normal")) {
        out->len = start;
        return 0;
      }

      int open = !strcasecmp(token.v, "open-quote");
      int close = !strcasecmp(token.v, "close-quote");

      if (open || close) {
        add = quote_at(quotes, depth > 0 ? depth - close : 0, close, quote_buf,
                       sizeof quote_buf);
      }

      *opened |= open || !strcasecmp(token.v, "no-open-quote");
    }

    else if (token.type == CSS_FUNCTION && (!strcasecmp(token.v, "counter") ||
                                            !strcasecmp(token.v, "counters"))) {
      counter(&lex, !strcasecmp(token.v, "counters"), counters, out);
    }

    else if (token.type == CSS_FUNCTION) {
      if (!strcasecmp(token.v, "attr")) {
        CSS_TOK attr;
        cmarkup_css_skip_ws(&lex);

        if (cmarkup_css_lex(&lex, &attr) == CSS_IDENT) {
          for (char *cur = attr.v; *cur; cur++) {
            *cur = (char)tolower((unsigned char)*cur);
          }

          add = cmarkup_dom_attr(dom, node, attr.v);
        }
      }

      cmarkup_css_skip_block(&lex, CSS_RPAREN);
    }

    else if (token.type == CSS_DELIM && token.delim == '/') {
      break; /* the alternative text after it: not shown */
    }

    if (!add) {
      continue;
    }

    /* icon fonts' private-use glyphs mean nothing here */
    for (const char *cur = add; *cur;) {
      uint32_t codepoint;
      int len = ctui_utf8_decode(cur, &codepoint);

      if (len <= 0) {
        break;
      }

      if (!((codepoint >= 0xe000 && codepoint <= 0xf8ff) ||
            codepoint >= 0xf0000)) {
        ctui_buf_add(out, cur, (size_t)len);
      }

      cur += len;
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
