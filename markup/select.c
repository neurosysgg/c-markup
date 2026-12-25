/* strncasecmp is POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/css_internal.h"

#include "json/buf.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Selectors: parsed into compound selectors right to left, matched the
 * way engines do it -- the rightmost compound on the element, then along
 * its combinators to the left, giving up early where no other candidate
 * could do better (Servo's "restart from the closest descendant / later
 * sibling": a chain of descendant combinators stays linear). */

/* a path to any element (dom_path) has to fit: the tree is at most 256
 * deep */
#define MAX_COMPOUNDS 300
#define MAX_SIMPLES 32
#define MAX_NESTING 8

enum {
  PC_NEVER,
  PC_ROOT,
  PC_SCOPE,
  PC_EMPTY,
  PC_FIRST_CHILD,
  PC_LAST_CHILD,
  PC_ONLY_CHILD,
  PC_FIRST_OF_TYPE,
  PC_LAST_OF_TYPE,
  PC_ONLY_OF_TYPE,
  PC_NTH_CHILD,
  PC_NTH_LAST_CHILD,
  PC_NTH_OF_TYPE,
  PC_NTH_LAST_OF_TYPE,
  PC_NOT,
  PC_IS, /* :is, :matches, :-webkit-any, :-moz-any */
  PC_WHERE,
  PC_HAS,
  PC_LINK,
  PC_CHECKED,
  PC_DISABLED,
  PC_ENABLED,
  PC_REQUIRED,
  PC_OPTIONAL,
  PC_READ_ONLY,
  PC_READ_WRITE,
  PC_LANG,
  PC_DEFINED,
  PC_OPEN,
  PC_CONTAINS,
  PC_ALWAYS,
  PC_HOVER,         /* the element under the pointer and its ancestors */
  PC_FOCUS,         /* the element with the focus */
  PC_FOCUS_WITHIN,  /* it or one of its ancestors */
  PC_TARGET,        /* the URL's fragment's element (dom.h's target) */
  PC_TARGET_WITHIN, /* it or one of its ancestors */
};

/* what a match assumes: hover, :hover and :focus match everywhere (the
 * cascade looking for what a page shows under the pointer); still, they
 * match nowhere (not where the DOM's hover and focus are); :scope's
 * element while cmarkup_css_select() looks below it (a script's
 * querySelectorAll), 0: a sheet's, the root */
typedef struct {
  int hover, still, scope;
  /* the simple selectors needing :hover / :focus(-within), nested ones
   * too, left out (pass) */
  int loose;
} MATCH;

static int sel_match(const MATCH *match, const CMARKUP_CSS_SEL *sel,
                     const CMARKUP_DOM *dom, int node);

static int sel_uses(const CMARKUP_CSS_SEL *sel, int pc, int other_pc);

static int live_bit(int pc);
static int live_simple(const SEL_SIMPLE *simple);

/* complex has pseudo-class pc or other_pc somewhere (in :is(), :not(), ...
 * too) */
static int uses(const SEL_COMPLEX *complex, int pc, int other_pc) {
  for (int c = 0; c < complex->nc; c++) {
    for (int k = 0; k < complex->c[c].ns; k++) {
      const SEL_SIMPLE *simple = &complex->c[c].s[k];
      if ((simple->kind == SEL_PSEUDO &&
           (simple->pc == pc || simple->pc == other_pc)) ||
          (simple->sub && sel_uses(simple->sub, pc, other_pc))) {
        return 1;
      }
    }
  }

  return 0;
}

static int sel_uses(const CMARKUP_CSS_SEL *sel, int pc, int other_pc) {
  for (int i = 0; i < sel->n; i++) {
    if (uses(&sel->x[i], pc, other_pc)) {
      return 1;
    }
  }

  return 0;
}

int cmarkup_css_complex_hover(const SEL_COMPLEX *complex) {
  return uses(complex, PC_HOVER, PC_FOCUS) ||
         uses(complex, PC_FOCUS_WITHIN, PC_FOCUS);
}

int cmarkup_css_complex_target(const SEL_COMPLEX *complex) {
  return uses(complex, PC_TARGET, PC_TARGET_WITHIN);
}

static const struct {
  const char *name;
  int pc;
} plain[] = {
    {"root", PC_ROOT},
    {"empty", PC_EMPTY},
    {"first-child", PC_FIRST_CHILD},
    {"last-child", PC_LAST_CHILD},
    {"only-child", PC_ONLY_CHILD},
    {"first-of-type", PC_FIRST_OF_TYPE},
    {"last-of-type", PC_LAST_OF_TYPE},
    {"only-of-type", PC_ONLY_OF_TYPE},
    {"link", PC_LINK},
    {"any-link", PC_LINK},
    {"-webkit-any-link", PC_LINK},
    {"checked", PC_CHECKED},
    {"disabled", PC_DISABLED},
    {"enabled", PC_ENABLED},
    {"required", PC_REQUIRED},
    {"optional", PC_OPTIONAL},
    {"read-only", PC_READ_ONLY},
    {"read-write", PC_READ_WRITE},
    {"defined", PC_DEFINED},
    {"open", PC_OPEN},
    {"scope", PC_SCOPE},
    /* a pointer or a focus: where the DOM has them (dom.h's hover and
     * focus); what a page shows then is also found by assuming them
     * (cmarkup_css_complex_match_hover()) */
    {"hover", PC_HOVER},
    {"focus", PC_FOCUS},
    {"focus-within", PC_FOCUS_WITHIN},
    /* what needs a pointer, a focus, a history or a script */
    {"active", PC_NEVER},
    {"focus-visible", PC_NEVER},
    {"visited", PC_NEVER},
    {"target", PC_TARGET},
    {"target-within", PC_TARGET_WITHIN},
    {"current", PC_NEVER},
    {"past", PC_NEVER},
    {"future", PC_NEVER},
    {"playing", PC_NEVER},
    {"paused", PC_NEVER},
    {"fullscreen", PC_NEVER},
    {"modal", PC_NEVER},
    {"popover-open", PC_NEVER},
    {"autofill", PC_NEVER},
    {"-webkit-autofill", PC_NEVER},
    {"invalid", PC_NEVER},
    {"valid", PC_NEVER},
    {"user-invalid", PC_NEVER},
    {"user-valid", PC_NEVER},
    {"in-range", PC_NEVER},
    {"out-of-range", PC_NEVER},
    {"indeterminate", PC_NEVER},
    {"default", PC_NEVER},
    {"placeholder-shown", PC_NEVER},
    {"blank", PC_NEVER},
    {"host", PC_NEVER},
    {"state", PC_NEVER},
    {"-moz-focusring", PC_NEVER},
};

static const struct {
  const char *name;
  int pc;
} funcs[] = {
    {"not", PC_NOT},
    {"is", PC_IS},
    {"matches", PC_IS},
    {"-webkit-any", PC_IS},
    {"-moz-any", PC_IS},
    {"where", PC_WHERE},
    {"has", PC_HAS},
    {"nth-child", PC_NTH_CHILD},
    {"nth-last-child", PC_NTH_LAST_CHILD},
    {"nth-of-type", PC_NTH_OF_TYPE},
    {"nth-last-of-type", PC_NTH_LAST_OF_TYPE},
    {"lang", PC_LANG},
    {"contains", PC_CONTAINS},
    {"dir", PC_ALWAYS}, /* the text runs left to right: (ltr) matches */
    {"host", PC_NEVER},
    {"host-context", PC_NEVER},
    {"state", PC_NEVER},
};

/* --- as text (the dev console's) --- */

static void sel_text(const CMARKUP_CSS_SEL *sel, CTUI_BUF *buf);

static const char *pc_name(int pc) {
  for (size_t i = 0; i < sizeof plain / sizeof *plain; i++) {
    if (plain[i].pc == pc) {
      return plain[i].name;
    }
  }

  for (size_t i = 0; i < sizeof funcs / sizeof *funcs; i++) {
    if (funcs[i].pc == pc) {
      return funcs[i].name;
    }
  }

  return "never";
}

static void simple_text(const SEL_SIMPLE *simple, CTUI_BUF *buf) {
  static const char *const ops[] = {"", "=", "~=", "|=", "^=", "$=", "*="};
  char num[48];

  switch (simple->kind) {
  case SEL_ID:
    ctui_buf_add(buf, "#", 1);
    ctui_buf_add(buf, simple->name, strlen(simple->name));
    return;
  case SEL_CLASS:
    ctui_buf_add(buf, ".", 1);
    ctui_buf_add(buf, simple->name, strlen(simple->name));
    return;
  case SEL_ATTR:
    ctui_buf_add(buf, "[", 1);
    ctui_buf_add(buf, simple->name, strlen(simple->name));

    if (simple->op != SEL_OP_HAS && simple->op < sizeof ops / sizeof *ops) {
      ctui_buf_add(buf, ops[simple->op], strlen(ops[simple->op]));
      ctui_buf_add(buf, "\"", 1);
      ctui_buf_add(buf, simple->value ? simple->value : "",
                   simple->value ? strlen(simple->value) : 0);
      ctui_buf_add(buf, simple->icase ? "\" i" : "\"", simple->icase ? 3 : 1);
    }

    ctui_buf_add(buf, "]", 1);
    return;
  default:
    break;
  }

  const char *pseudo_name = pc_name(simple->pc);
  ctui_buf_add(buf, ":", 1);
  ctui_buf_add(buf, pseudo_name, strlen(pseudo_name));

  if (simple->pc >= PC_NTH_CHILD && simple->pc <= PC_NTH_LAST_OF_TYPE) {
    snprintf(num, sizeof num, "(%dn%+d", simple->a, simple->b);
    ctui_buf_add(buf, num, strlen(num));

    if (simple->sub) {
      ctui_buf_add(buf, " of ", 4);
      sel_text(simple->sub, buf);
    }

    ctui_buf_add(buf, ")", 1);
  }

  else if (simple->sub) {
    ctui_buf_add(buf, "(", 1);
    sel_text(simple->sub, buf);
    ctui_buf_add(buf, ")", 1);
  }

  else if (simple->value) {
    ctui_buf_add(buf, "(", 1);
    ctui_buf_add(buf, simple->value, strlen(simple->value));
    ctui_buf_add(buf, ")", 1);
  }
}

void cmarkup_css_complex_text(const SEL_COMPLEX *complex, CTUI_BUF *buf) {
  static const char *const combs[] = {"", " ", " > ", " + ", " ~ "};
  for (int k = complex->nc - 1; k >= 0; k--) {
    const SEL_COMPOUND *compound = &complex->c[k];
    if (compound->tag) {
      ctui_buf_add(buf, compound->tag, strlen(compound->tag));
    }

    else if (!compound->ns) {
      ctui_buf_add(buf, "*", 1);
    }

    for (int i = 0; i < compound->ns; i++) {
      simple_text(&compound->s[i], buf);
    }

    if (k > 0 && complex->c[k - 1].comb < sizeof combs / sizeof *combs) {
      const char *comb = combs[complex->c[k - 1].comb];
      ctui_buf_add(buf, comb, strlen(comb));
    }
  }

  if (complex->pe == PE_BEFORE || complex->pe == PE_AFTER ||
      complex->pe == PE_MARKER) {
    const char *pseudo_elem = complex->pe == PE_BEFORE  ? "::before"
                              : complex->pe == PE_AFTER ? "::after"
                                                        : "::marker";
    ctui_buf_add(buf, pseudo_elem, strlen(pseudo_elem));
  }

  ctui_buf_add(buf, "", 0);
}

static void sel_text(const CMARKUP_CSS_SEL *sel, CTUI_BUF *buf) {
  for (int i = 0; i < sel->n; i++) {
    if (i) {
      ctui_buf_add(buf, ", ", 2);
    }

    cmarkup_css_complex_text(&sel->x[i], buf);
  }
}

/* --- freeing --- */

static void compound_free(SEL_COMPOUND *compound) {
  for (int i = 0; i < compound->ns; i++) {
    free(compound->s[i].name);
    free(compound->s[i].value);
    cmarkup_css_sel_free(compound->s[i].sub);
  }

  free(compound->s);
  free(compound->tag);
}

static void complex_free(SEL_COMPLEX *complex) {
  for (int k = 0; k < complex->nc; k++) {
    compound_free(&complex->c[k]);
  }

  free(complex->c);
}

void cmarkup_css_sel_free(CMARKUP_CSS_SEL *sel) {
  if (sel == NULL) {
    return;
  }

  for (int i = 0; i < sel->n; i++) {
    complex_free(&sel->x[i]);
  }

  free(sel->x);
  free(sel);
}

/* --- parsing --- */

typedef struct {
  CSS_LEX *lx;
  char *err;
  size_t cap;
  int depth;
  int failed;
} P;

static void fail(P *parser, const char *fmt, ...) {
  if (parser->failed) {
    return;
  }

  parser->failed = 1;
  va_list ap;

  va_start(ap, fmt);
  if (parser->cap) {
    vsnprintf(parser->err, parser->cap, fmt, ap);
  }

  va_end(ap);
}

static char *lower_dup(const char *text) {
  char *lower = strdup(text);
  for (char *cur = lower; cur && *cur; cur++) {
    *cur = (char)tolower((unsigned char)*cur);
  }

  return lower;
}

static SEL_SIMPLE *simple_new(P *parser, SEL_COMPOUND *compound, int kind) {
  if (compound->ns >= MAX_SIMPLES) {
    fail(parser, "too long a compound selector");
    return NULL;
  }

  SEL_SIMPLE *simple =
      realloc(compound->s, (size_t)(compound->ns + 1) * sizeof *simple);
  if (simple == NULL) {
    fail(parser, "out of memory");
    return NULL;
  }

  compound->s = simple;
  simple = &compound->s[compound->ns++];
  memset(simple, 0, sizeof *simple);
  simple->kind = (uint8_t)kind;

  return simple;
}

static int tok(P *parser, CSS_TOK *token) {
  return cmarkup_css_lex(parser->lx, token);
}
static int peek(P *parser, CSS_TOK *token) {
  return cmarkup_css_peek(parser->lx, token);
}

static void attribute(P *parser, SEL_COMPOUND *compound) {
  CSS_TOK token;
  cmarkup_css_skip_ws(parser->lx);

  if (tok(parser, &token) != CSS_IDENT) {
    fail(parser,
         token.type == CSS_DELIM && token.delim == '|'
             ? "namespaces aren't supported"
             : "an attribute name expected at %zu",
         token.start + 1);
    return;
  }

  SEL_SIMPLE *simple = simple_new(parser, compound, SEL_ATTR);
  if (simple == NULL) {
    return;
  }

  simple->name = lower_dup(token.v);
  cmarkup_css_skip_ws(parser->lx);
  int type = tok(parser, &token);

  if (type == CSS_RBRACK) {
    simple->op = SEL_OP_HAS;
    return;
  }

  if (type != CSS_DELIM) {
    fail(parser, "']' or an operator expected at %zu", token.start + 1);
    return;
  }

  static const char ops[] = "~|^$*";
  if (token.delim == '=') {
    simple->op = SEL_OP_EQ;
  }

  else if (strchr(ops, token.delim) && token.delim) {
    simple->op = (uint8_t)(SEL_OP_WORD + (strchr(ops, token.delim) - ops));
    if (tok(parser, &token) != CSS_DELIM || token.delim != '=') {
      fail(parser, "'=' expected at %zu", token.start + 1);
      return;
    }
  }

  else {
    fail(parser, "an unknown operator at %zu", token.start + 1);
    return;
  }

  cmarkup_css_skip_ws(parser->lx);
  type = tok(parser, &token);

  if (type == CSS_IDENT || type == CSS_STRING) {
    simple->value = strdup(token.v);
  }

  else if (type == CSS_NUMBER || type == CSS_DIMENSION || type == CSS_HASH) {
    /* [x=1], [x=#a]: not CSS, but written; the text as it is */
    simple->value =
        strndup(parser->lx->s + token.start, token.end - token.start);
  }

  else {
    fail(parser, "a value expected at %zu", token.start + 1);
    return;
  }

  cmarkup_css_skip_ws(parser->lx);
  type = tok(parser, &token);

  if (type == CSS_IDENT &&
      (!strcasecmp(token.v, "i") || !strcasecmp(token.v, "s"))) {
    simple->icase = tolower((unsigned char)token.v[0]) == 'i';
    cmarkup_css_skip_ws(parser->lx);
    type = tok(parser, &token);
  }

  if (type != CSS_RBRACK) {
    fail(parser, "']' expected at %zu", token.start + 1);
  }
}

static void skip_ws_raw(const CSS_LEX *lex, size_t *i) {
  while (*i < lex->n && (lex->s[*i] == ' ' || lex->s[*i] == '\t' ||
                         lex->s[*i] == '\n' || lex->s[*i] == '\r')) {
    (*i)++;
  }
}

static int digits(const CSS_LEX *lex, size_t *i, int *out) {
  size_t start = *i;
  long value = 0;

  while (*i < lex->n && isdigit((unsigned char)lex->s[*i])) {
    if (value < 1000000) {
      value = value * 10 + (lex->s[*i] - '0');
    }

    (*i)++;
  }

  *out = (int)value;
  return *i > start;
}

/* an+b ("odd", "even", "3", "-n+2", "2n + 1") read from the text itself:
 * css-syntax's tokens split it every which way */
static void nth(P *parser, SEL_SIMPLE *simple) {
  CSS_LEX *lex = parser->lx;
  size_t i = lex->at;

  skip_ws_raw(lex, &i);
  if (i + 3 <= lex->n && !strncasecmp(lex->s + i, "odd", 3)) {
    simple->a = 2;
    simple->b = 1;
    lex->at = i + 3;

    return;
  }

  if (i + 4 <= lex->n && !strncasecmp(lex->s + i, "even", 4)) {
    simple->a = 2;
    simple->b = 0;
    lex->at = i + 4;

    return;
  }

  int sign = 1;
  int value = 0;

  if (i < lex->n && (lex->s[i] == '+' || lex->s[i] == '-')) {
    sign = lex->s[i] == '-' ? -1 : 1;
    i++;
  }

  int has_digits = digits(lex, &i, &value);
  if (i < lex->n && (lex->s[i] == 'n' || lex->s[i] == 'N')) {
    simple->a = sign * (has_digits ? value : 1);
    i++;
    size_t at = i;

    skip_ws_raw(lex, &at);
    if (at < lex->n && (lex->s[at] == '+' || lex->s[at] == '-')) {
      int offset_sign = lex->s[at] == '-' ? -1 : 1;
      at++;
      skip_ws_raw(lex, &at);

      if (!digits(lex, &at, &value)) {
        fail(parser, "a number expected at %zu", at + 1);
        return;
      }

      simple->b = offset_sign * value;
      i = at;
    }
  }

  else if (has_digits) {
    simple->a = 0;
    simple->b = sign * value;
  }

  else {
    fail(parser, "an+b expected at %zu", i + 1);
    return;
  }

  lex->at = i;
}

static CMARKUP_CSS_SEL *sub_list(P *parser, int relative) {
  if (parser->depth >= MAX_NESTING) {
    fail(parser, "selectors nested too deep");
    return NULL;
  }

  CMARKUP_CSS_SEL *sub =
      cmarkup_css_sel_read(parser->lx, CSS_RPAREN, relative, parser->depth + 1,
                           parser->err, parser->cap);
  if (sub == NULL) {
    parser->failed = 1;
  }

  return sub;
}

static void expect_close(P *parser) {
  CSS_TOK token;
  cmarkup_css_skip_ws(parser->lx);

  if (tok(parser, &token) != CSS_RPAREN) {
    fail(parser, "')' expected at %zu", token.start + 1);
  }
}

/* after ':' (one or two): a pseudo-class or pseudo-element */
static void pseudo(P *parser, SEL_COMPOUND *compound, SEL_COMPLEX *complex,
                   int element) {
  CSS_TOK token;
  int type = tok(parser, &token);

  if (type != CSS_IDENT && type != CSS_FUNCTION) {
    fail(parser, "a pseudo-class name expected at %zu", token.start + 1);
    return;
  }

  char name[64];
  snprintf(name, sizeof name, "%s", token.v);

  for (char *cur = name; *cur; cur++) {
    *cur = (char)tolower((unsigned char)*cur);
  }

  int legacy = type == CSS_IDENT &&
               (!strcmp(name, "before") || !strcmp(name, "after") ||
                !strcmp(name, "first-line") || !strcmp(name, "first-letter"));
  if (element || legacy) {
    if (type == CSS_FUNCTION) {
      cmarkup_css_skip_block(parser->lx, CSS_RPAREN);
    }

    complex->pe = !strcmp(name, "before")              ? PE_BEFORE
                  : !strcmp(name, "after")             ? PE_AFTER
                  : !strcmp(name, "marker") && element ? PE_MARKER
                                                       : PE_OTHER;
    complex->spec += 1;
    return;
  }

  if (complex->pe) {
    fail(parser, "a pseudo-class after a pseudo-element");
    return;
  }

  SEL_SIMPLE *simple = simple_new(parser, compound, SEL_PSEUDO);
  if (simple == NULL) {
    return;
  }

  if (type == CSS_IDENT) {
    for (size_t i = 0; i < sizeof plain / sizeof *plain; i++) {
      if (!strcmp(name, plain[i].name)) {
        simple->pc = plain[i].pc;
        return;
      }
    }

    fail(parser, "an unknown pseudo-class :%s", name);
    return;
  }

  simple->pc = -1;
  for (size_t i = 0; i < sizeof funcs / sizeof *funcs; i++) {
    if (!strcmp(name, funcs[i].name)) {
      simple->pc = funcs[i].pc;
    }
  }

  switch (simple->pc) {
  case PC_NOT:
  case PC_IS:
  case PC_WHERE:
  case PC_HAS:
    simple->sub = sub_list(parser, simple->pc == PC_HAS);
    expect_close(parser);
    return;
  case PC_NTH_CHILD:
  case PC_NTH_LAST_CHILD:
  case PC_NTH_OF_TYPE:
  case PC_NTH_LAST_OF_TYPE:
    nth(parser, simple);
    cmarkup_css_skip_ws(parser->lx);

    if (!parser->failed && simple->pc <= PC_NTH_LAST_CHILD &&
        peek(parser, &token) == CSS_IDENT && !strcasecmp(token.v, "of")) {
      tok(parser, &token);
      simple->sub = sub_list(parser, 0);
    }

    expect_close(parser);
    return;
  case PC_CONTAINS: {
    /* a string, or the words as written: :contains(2008), :contains(a b) */
    cmarkup_css_skip_ws(parser->lx);
    if (peek(parser, &token) == CSS_STRING) {
      tok(parser, &token);
      simple->value = strdup(token.v);
      expect_close(parser);

      return;
    }

    size_t begin = parser->lx->at;
    cmarkup_css_skip_block(parser->lx, CSS_RPAREN);
    size_t end = parser->lx->at > begin ? parser->lx->at - 1 : begin;
    int closed = end < parser->lx->n && parser->lx->s[end] == ')';

    while (end > begin &&
           (parser->lx->s[end - 1] == ' ' || parser->lx->s[end - 1] == '\t')) {
      end--;
    }

    if (end == begin || !closed) {
      fail(parser, "a word or a string expected at %zu", begin + 1);
      return;
    }

    simple->value = strndup(parser->lx->s + begin, end - begin);
    return;
  }

  case PC_LANG:
  case PC_ALWAYS:
    cmarkup_css_skip_ws(parser->lx);
    type = tok(parser, &token);

    if (type != CSS_IDENT && type != CSS_STRING) {
      fail(parser, "a word or a string expected at %zu", token.start + 1);
      return;
    }

    simple->value = strdup(token.v);
    if (simple->pc == PC_ALWAYS && strcasecmp(token.v, "ltr")) {
      simple->pc = PC_NEVER;
    }

    expect_close(parser);
    return;
  case PC_NEVER:
    cmarkup_css_skip_block(parser->lx, CSS_RPAREN);
    return;
  default:
    fail(parser, "an unknown pseudo-class :%s()", name);
  }
}

static int starts_compound(int type, const CSS_TOK *token) {
  return type == CSS_IDENT || type == CSS_HASH || type == CSS_LBRACK ||
         type == CSS_COLON ||
         (type == CSS_DELIM && (token->delim == '.' || token->delim == '*'));
}

/* one compound selector into compound; 0 if there was none */
static int compound(P *parser, SEL_COMPOUND *compound, SEL_COMPLEX *complex) {
  CSS_TOK token;
  int any = 0;
  int type = peek(parser, &token);

  if (type == CSS_IDENT || (type == CSS_DELIM && token.delim == '*')) {
    tok(parser, &token);
    if (type == CSS_IDENT) {
      compound->tag = lower_dup(token.v);
      complex->spec += 1;
    }

    any = 1;
    if (peek(parser, &token) == CSS_DELIM && token.delim == '|') {
      fail(parser, "namespaces aren't supported");
      return 0;
    }
  }

  while (!parser->failed) {
    type = peek(parser, &token);
    if (type == CSS_HASH) {
      tok(parser, &token);
      SEL_SIMPLE *simple = simple_new(parser, compound, SEL_ID);

      if (simple) {
        simple->name = strdup(token.v);
      }
    }

    else if (type == CSS_DELIM && token.delim == '.') {
      tok(parser, &token);
      if (tok(parser, &token) != CSS_IDENT) {
        fail(parser, "a class name expected at %zu", token.start + 1);
        return 0;
      }

      SEL_SIMPLE *simple = simple_new(parser, compound, SEL_CLASS);
      if (simple) {
        simple->name = strdup(token.v);
      }
    }

    else if (type == CSS_LBRACK) {
      tok(parser, &token);
      attribute(parser, compound);
    }

    else if (type == CSS_COLON) {
      tok(parser, &token);
      int element = peek(parser, &token) == CSS_COLON;

      if (element) {
        tok(parser, &token);
      }

      pseudo(parser, compound, complex, element);
    }

    else {
      break;
    }

    any = 1;
  }

  return any && !parser->failed;
}

static uint32_t sub_spec(const CMARKUP_CSS_SEL *sel) {
  uint32_t best = 0;
  for (int i = 0; sel && i < sel->n; i++) {
    best = sel->x[i].spec > best ? sel->x[i].spec : best;
  }

  return best;
}

/* specificity of the compounds' simple selectors (types and
 * pseudo-elements counted as they're read) */
static void spec(SEL_COMPLEX *complex) {
  uint32_t ids = 0;
  uint32_t classes = 0;

  for (int k = 0; k < complex->nc; k++) {
    const SEL_COMPOUND *compound = &complex->c[k];
    for (int i = 0; i < compound->ns; i++) {
      const SEL_SIMPLE *simple = &compound->s[i];
      if (simple->kind == SEL_ID) {
        ids++;
      }

      else if (simple->kind != SEL_PSEUDO || simple->pc == PC_NEVER ||
               (simple->pc != PC_NOT && simple->pc != PC_IS &&
                simple->pc != PC_WHERE && simple->pc != PC_HAS)) {
        classes++;
      }

      if (simple->kind == SEL_PSEUDO && simple->pc != PC_WHERE && simple->sub) {
        uint32_t nested = sub_spec(simple->sub);
        ids += nested >> 20;
        classes += (nested >> 10) & 1023;
        complex->spec += nested & 1023;
      }
    }
  }

  ids = ids > 1023 ? 1023 : ids;
  classes = classes > 1023 ? 1023 : classes;
  uint32_t types = complex->spec > 1023 ? 1023 : complex->spec;

  complex->spec = ids << 20 | classes << 10 | types;
}

static int complex(P *parser, SEL_COMPLEX *complex, int stop, int relative) {
  SEL_COMPOUND compounds[MAX_COMPOUNDS];
  int ncompounds = 0;
  CSS_TOK token;

  cmarkup_css_skip_ws(parser->lx);
  memset(complex, 0, sizeof *complex);
  memset(compounds, 0, sizeof compounds);

  if (relative) {
    complex->rel = COMB_DESC;
    if (peek(parser, &token) == CSS_DELIM &&
        (token.delim == '>' || token.delim == '+' || token.delim == '~')) {
      tok(parser, &token);
      complex->rel = token.delim == '>'   ? COMB_CHILD
                     : token.delim == '+' ? COMB_NEXT
                                          : COMB_LATER;
      cmarkup_css_skip_ws(parser->lx);
    }
  }

  int comb = COMB_NONE;
  for (;;) {
    if (ncompounds == MAX_COMPOUNDS) {
      fail(parser, "too long a selector");
      break;
    }

    if (complex->pe) {
      fail(parser, "a pseudo-element can only be last");
      break;
    }

    if (!compound(parser, &compounds[ncompounds], complex)) {
      ncompounds++;
      if (!parser->failed) {
        peek(parser, &token);
        fail(parser,
             token.type == CSS_EOF ? "a selector expected at the end"
                                   : "a selector expected at %zu",
             token.start + 1);
      }

      break;
    }

    compounds[ncompounds++].comb = (uint8_t)comb;
    int spaced = 0;

    while (peek(parser, &token) == CSS_WS) {
      tok(parser, &token);
      spaced = 1;
    }

    int type = peek(parser, &token);
    if (type == CSS_DELIM &&
        (token.delim == '>' || token.delim == '+' || token.delim == '~')) {
      tok(parser, &token);
      comb = token.delim == '>'   ? COMB_CHILD
             : token.delim == '+' ? COMB_NEXT
                                  : COMB_LATER;
      cmarkup_css_skip_ws(parser->lx);
    }

    else if (spaced && starts_compound(type, &token)) {
      comb = COMB_DESC;
    }

    else if (type == CSS_COMMA || type == stop || type == CSS_EOF) {
      break;
    }

    else {
      fail(parser, "unexpected '%.*s' at %zu", (int)(token.end - token.start),
           parser->lx->s + token.start, token.start + 1);
      break;
    }
  }

  /* right to left: each keeps the combinator to the one on its left */
  complex->c =
      calloc((size_t)(ncompounds ? ncompounds : 1), sizeof *complex->c);
  if (complex->c == NULL) {
    for (int k = 0; k < ncompounds; k++) {
      compound_free(&compounds[k]);
    }

    fail(parser, "out of memory");
    return 0;
  }

  complex->nc = ncompounds;
  for (int k = 0; k < ncompounds; k++) {
    complex->c[k] = compounds[ncompounds - 1 - k];
    complex->c[k].comb =
        k + 1 < ncompounds ? compounds[ncompounds - 1 - k].comb : COMB_NONE;
  }

  if (parser->failed) {
    return 0;
  }

  spec(complex);
  return 1;
}

CMARKUP_CSS_SEL *cmarkup_css_sel_read(CSS_LEX *lex, int stop, int relative,
                                      int depth, char *err, size_t cap) {
  P parser = {.lx = lex, .err = err, .cap = cap, .depth = depth};
  CMARKUP_CSS_SEL *sel = calloc(1, sizeof *sel);

  if (sel == NULL) {
    fail(&parser, "out of memory");
    return NULL;
  }

  CSS_TOK token;
  for (;;) {
    SEL_COMPLEX *grown = realloc(sel->x, (size_t)(sel->n + 1) * sizeof *grown);
    if (grown == NULL) {
      fail(&parser, "out of memory");
      break;
    }

    sel->x = grown;
    int ok = complex(&parser, &sel->x[sel->n], stop, relative);

    sel->n++;
    if (!ok) {
      break;
    }

    cmarkup_css_skip_ws(lex);
    if (peek(&parser, &token) != CSS_COMMA) {
      break;
    }

    tok(&parser, &token);
  }

  if (parser.failed) {
    cmarkup_css_sel_free(sel);
    return NULL;
  }

  return sel;
}

CMARKUP_CSS_SEL *cmarkup_css_sel_parse(const char *text, char *err,
                                       size_t cap) {
  CSS_LEX lex = {.s = text, .n = strlen(text)};
  if (cap) {
    err[0] = '\0';
  }

  CMARKUP_CSS_SEL *sel = cmarkup_css_sel_read(&lex, CSS_EOF, 0, 0, err, cap);
  if (sel == NULL) {
    return NULL;
  }

  CSS_TOK token;
  cmarkup_css_skip_ws(&lex);

  if (cmarkup_css_lex(&lex, &token) != CSS_EOF) {
    if (cap) {
      snprintf(err, cap, "unexpected '%.*s' at %zu",
               (int)(token.end - token.start), text + token.start,
               token.start + 1);
    }

    cmarkup_css_sel_free(sel);
    return NULL;
  }

  return sel;
}

/* --- matching --- */

static int eq(const char *text, const char *wanted, int icase) {
  return icase ? !strcasecmp(text, wanted) : !strcmp(text, wanted);
}

static int has_word(const char *cur, const char *word, int icase) {
  size_t word_len = strlen(word);
  if (word_len == 0 || strpbrk(word, " \t\n\r\f")) {
    return 0;
  }

  while (*cur) {
    while (*cur == ' ' || *cur == '\t' || *cur == '\n' || *cur == '\r' ||
           *cur == '\f') {
      cur++;
    }

    const char *end = cur;
    while (*end && *end != ' ' && *end != '\t' && *end != '\n' &&
           *end != '\r' && *end != '\f') {
      end++;
    }

    if ((size_t)(end - cur) == word_len &&
        (icase ? !strncasecmp(cur, word, word_len)
               : !memcmp(cur, word, word_len))) {
      return 1;
    }

    cur = end;
  }

  return 0;
}

/* a case-insensitive (ASCII) substring */
static int contains(const char *cur, const char *needle) {
  size_t needle_len = strlen(needle);
  if (needle_len == 0) {
    return 1;
  }

  for (; *cur; cur++) {
    if (!strncasecmp(cur, needle, needle_len)) {
      return 1;
    }
  }

  return 0;
}

static int attr_match(const SEL_SIMPLE *simple, const CMARKUP_DOM *dom,
                      int node) {
  const char *value = cmarkup_dom_attr(dom, node, simple->name);
  if (value == NULL) {
    return 0;
  }

  const char *wanted = simple->value;
  if (wanted == NULL) {
    return simple->op == SEL_OP_HAS;
  }

  size_t value_len = strlen(value);
  size_t wanted_len = strlen(wanted);
  int icase = simple->icase;

  switch (simple->op) {
  case SEL_OP_HAS:
    return 1;
  case SEL_OP_EQ:
    return eq(value, wanted, icase);
  case SEL_OP_WORD:
    return has_word(value, wanted, icase);
  case SEL_OP_DASH:
    return eq(value, wanted, icase) ||
           (value_len > wanted_len && value[wanted_len] == '-' &&
            (icase ? !strncasecmp(value, wanted, wanted_len)
                   : !memcmp(value, wanted, wanted_len)));
  case SEL_OP_PREFIX:
    return wanted_len && value_len >= wanted_len &&
           (icase ? !strncasecmp(value, wanted, wanted_len)
                  : !memcmp(value, wanted, wanted_len));
  case SEL_OP_SUFFIX:
    return wanted_len && value_len >= wanted_len &&
           (icase
                ? !strncasecmp(value + value_len - wanted_len, wanted,
                               wanted_len)
                : !memcmp(value + value_len - wanted_len, wanted, wanted_len));
  case SEL_OP_SUB:
    if (!wanted_len) {
      return 0;
    }

    for (size_t i = 0; i + wanted_len <= value_len; i++) {
      if (icase ? !strncasecmp(value + i, wanted, wanted_len)
                : !memcmp(value + i, wanted, wanted_len)) {
        return 1;
      }
    }

    return 0;
  default:
    return 0;
  }
}

static int nth_ok(int step, int offset, int place) {
  if (step == 0) {
    return place == offset;
  }

  long diff = (long)place - offset;
  return diff % step == 0 && diff / step >= 0;
}

/* the element's place among its siblings (1-based): all of them, those of
 * its type, or those among matches (it must itself); from the end if last */
static int position(const MATCH *match, const CMARKUP_DOM *dom, int node,
                    int type, const CMARKUP_CSS_SEL *among, int last) {
  const char *name = cmarkup_dom_name(dom, node);
  int place = 1;

  for (int sibling = last ? cmarkup_dom_next_elem(dom, node)
                          : cmarkup_dom_prev_elem(dom, node);
       sibling >= 0; sibling = last ? cmarkup_dom_next_elem(dom, sibling)
                                    : cmarkup_dom_prev_elem(dom, sibling)) {
    if ((!type || !strcmp(cmarkup_dom_name(dom, sibling), name)) &&
        (!among || sel_match(match, among, dom, sibling))) {
      place++;
    }
  }

  return place;
}

static int is_any(const char *name, const char *const *list) {
  for (; *list; list++) {
    if (!strcmp(name, *list)) {
      return 1;
    }
  }

  return 0;
}

static int has_match(const MATCH *match, const SEL_SIMPLE *simple,
                     const CMARKUP_DOM *dom, int node);

static int pseudo_match(const MATCH *match, const SEL_SIMPLE *simple,
                        const CMARKUP_DOM *dom, int node) {
  const CMARKUP_DOM_NODE *record = &dom->nodes[node];
  const char *name = cmarkup_dom_name(dom, node);
  int nelems = record->parent >= 0 ? dom->nodes[record->parent].nelems : 1;
  static const char *const disableable[] = {"button",   "input",    "select",
                                            "textarea", "optgroup", "option",
                                            "fieldset", NULL};
  static const char *const fields[] = {"input", "select", "textarea", NULL};

  switch (simple->pc) {
  case PC_NEVER:
    return 0;
  case PC_HOVER:
  case PC_FOCUS_WITHIN:
    if (match->hover || match->still) {
      return match->hover;
    }

    for (int at = simple->pc == PC_HOVER ? dom->hover : dom->focus; at > 0;
         at = dom->nodes[at].parent) {
      if (at == node) {
        return 1;
      }
    }

    return 0;
  case PC_FOCUS:
    return match->hover ||
           (!match->still && dom->focus > 0 && node == dom->focus);
  case PC_TARGET:
    return dom->target > 0 && node == dom->target;
  case PC_TARGET_WITHIN:
    for (int at = dom->target; at > 0; at = dom->nodes[at].parent) {
      if (at == node) {
        return 1;
      }
    }

    return 0;
  case PC_ALWAYS:
    return 1;
  case PC_SCOPE:
    /* a sheet's is the root */
    return match->scope > 0
               ? node == match->scope
               : record->parent >= 0 &&
                     dom->nodes[record->parent].type == CMARKUP_DOM_DOC;
  case PC_ROOT:
    return record->parent >= 0 &&
           dom->nodes[record->parent].type == CMARKUP_DOM_DOC;
  case PC_EMPTY:
    for (int child = record->first; child >= 0;
         child = dom->nodes[child].next) {
      if (dom->nodes[child].type == CMARKUP_DOM_ELEM || dom->nodes[child].len) {
        return 0;
      }
    }

    return 1;
  case PC_FIRST_CHILD:
    return record->nth == 1;
  case PC_LAST_CHILD:
    return record->nth == nelems;
  case PC_ONLY_CHILD:
    return nelems == 1;
  case PC_FIRST_OF_TYPE:
    return position(match, dom, node, 1, NULL, 0) == 1;
  case PC_LAST_OF_TYPE:
    return position(match, dom, node, 1, NULL, 1) == 1;
  case PC_ONLY_OF_TYPE:
    return position(match, dom, node, 1, NULL, 0) == 1 &&
           position(match, dom, node, 1, NULL, 1) == 1;
  case PC_NTH_CHILD:
  case PC_NTH_LAST_CHILD:
    if (simple->sub && !sel_match(match, simple->sub, dom, node)) {
      return 0;
    }

    return nth_ok(simple->a, simple->b,
                  simple->sub ? position(match, dom, node, 0, simple->sub,
                                         simple->pc == PC_NTH_LAST_CHILD)
                  : simple->pc == PC_NTH_CHILD ? record->nth
                                               : nelems - record->nth + 1);
  case PC_NTH_OF_TYPE:
  case PC_NTH_LAST_OF_TYPE:
    return nth_ok(
        simple->a, simple->b,
        position(match, dom, node, 1, NULL, simple->pc == PC_NTH_LAST_OF_TYPE));
  case PC_NOT:
    return !sel_match(match, simple->sub, dom, node);
  case PC_IS:
  case PC_WHERE:
    return sel_match(match, simple->sub, dom, node);
  case PC_HAS:
    return has_match(match, simple, dom, node);
  case PC_LINK:
    return (!strcmp(name, "a") || !strcmp(name, "area")) &&
           cmarkup_dom_attr(dom, node, "href");
  case PC_CHECKED:
    return (!strcmp(name, "input") && cmarkup_dom_attr(dom, node, "checked")) ||
           (!strcmp(name, "option") && cmarkup_dom_attr(dom, node, "selected"));
  case PC_DISABLED:
    return is_any(name, disableable) && cmarkup_dom_attr(dom, node, "disabled");
  case PC_ENABLED:
    return is_any(name, disableable) &&
           !cmarkup_dom_attr(dom, node, "disabled");
  case PC_REQUIRED:
    return is_any(name, fields) && cmarkup_dom_attr(dom, node, "required");
  case PC_OPTIONAL:
    return is_any(name, fields) && !cmarkup_dom_attr(dom, node, "required");
  case PC_READ_WRITE:
  case PC_READ_ONLY: {
    int writable = ((!strcmp(name, "input") || !strcmp(name, "textarea")) &&
                    !cmarkup_dom_attr(dom, node, "readonly") &&
                    !cmarkup_dom_attr(dom, node, "disabled")) ||
                   cmarkup_dom_attr(dom, node, "contenteditable");
    return simple->pc == PC_READ_WRITE ? writable : !writable;
  }

  case PC_LANG:
    for (int at = node; at >= 0; at = cmarkup_dom_parent_elem(dom, at)) {
      const char *lang = cmarkup_dom_attr(dom, at, "lang");
      if (lang) {
        size_t wanted_len = strlen(simple->value);
        return !strncasecmp(lang, simple->value, wanted_len) &&
               (!lang[wanted_len] || lang[wanted_len] == '-');
      }
    }

    return 0;
  case PC_DEFINED:
    return strchr(name, '-') == NULL;
  case PC_OPEN:
    return (!strcmp(name, "details") || !strcmp(name, "dialog")) &&
           cmarkup_dom_attr(dom, node, "open");
  case PC_CONTAINS: {
    CTUI_BUF buf = {0};
    cmarkup_dom_text(dom, node, &buf, 1 << 16);
    int found = buf.s && contains(buf.s, simple->value);

    free(buf.s);
    return found;
  }

  default:
    return 0;
  }
}

static int compound_match(const MATCH *match, const SEL_COMPOUND *compound,
                          const CMARKUP_DOM *dom, int node) {
  if (dom->nodes[node].type != CMARKUP_DOM_ELEM) {
    return 0;
  }

  if (compound->tag && strcmp(compound->tag, cmarkup_dom_name(dom, node))) {
    return 0;
  }

  for (int i = 0; i < compound->ns; i++) {
    const SEL_SIMPLE *simple = &compound->s[i];
    int ok;

    if (match->loose && live_simple(simple)) {
      continue;
    }

    switch (simple->kind) {
    case SEL_ID: {
      const char *id = cmarkup_dom_attr(dom, node, "id");
      ok = id && !strcmp(id, simple->name);
      break;
    }

    case SEL_CLASS:
      ok = cmarkup_dom_has_class(dom, node, simple->name);
      break;
    case SEL_ATTR:
      ok = attr_match(simple, dom, node);
      break;
    default:
      ok = pseudo_match(match, simple, dom, node);
    }

    if (!ok) {
      return 0;
    }
  }

  return 1;
}

enum {
  M_YES,
  M_SIBLING, /* not here: another later sibling could still do */
  M_DESC,    /* not here: only a closer descendant could */
  M_NEVER,   /* no other candidate can */
};

/* node relates to anchor as comb says (a :has() argument's leftmost) */
static int related(const CMARKUP_DOM *dom, int comb, int node, int anchor) {
  switch (comb) {
  case COMB_CHILD:
    return cmarkup_dom_parent_elem(dom, node) == anchor;
  case COMB_NEXT:
    return cmarkup_dom_prev_elem(dom, node) == anchor;
  case COMB_LATER:
    for (int sibling = cmarkup_dom_prev_elem(dom, node); sibling >= 0;
         sibling = cmarkup_dom_prev_elem(dom, sibling)) {
      if (sibling == anchor) {
        return 1;
      }
    }

    return 0;
  default:
    for (int parent = cmarkup_dom_parent_elem(dom, node); parent >= 0;
         parent = cmarkup_dom_parent_elem(dom, parent)) {
      if (parent == anchor) {
        return 1;
      }
    }

    return 0;
  }
}

static int match_at(const MATCH *match, const SEL_COMPLEX *complex, int index,
                    const CMARKUP_DOM *dom, int node, int anchor) {
  const SEL_COMPOUND *compound = &complex->c[index];
  if (!compound_match(match, compound, dom, node)) {
    return M_SIBLING;
  }

  if (index == complex->nc - 1) {
    return anchor < 0 || related(dom, complex->rel, node, anchor) ? M_YES
                                                                  : M_SIBLING;
  }

  int comb = compound->comb;
  int sibling = comb == COMB_NEXT || comb == COMB_LATER;
  int none = sibling ? M_DESC : M_NEVER;
  int at = node;

  for (;;) {
    at = sibling ? cmarkup_dom_prev_elem(dom, at)
                 : cmarkup_dom_parent_elem(dom, at);
    if (at < 0) {
      return none;
    }

    int result = match_at(match, complex, index + 1, dom, at, anchor);
    if (result == M_YES || result == M_NEVER || comb == COMB_NEXT) {
      return result;
    }

    if (comb == COMB_CHILD) {
      return M_DESC;
    }

    if (result == M_DESC && comb == COMB_LATER) {
      return result;
    }
  }
}

static int complex_match(const MATCH *match, const SEL_COMPLEX *complex,
                         const CMARKUP_DOM *dom, int node) {
  return complex->nc > 0 && match_at(match, complex, 0, dom, node, -1) == M_YES;
}

int cmarkup_css_complex_match(const SEL_COMPLEX *complex,
                              const CMARKUP_DOM *dom, int node) {
  return complex_match(&(MATCH){0}, complex, dom, node);
}

int cmarkup_css_complex_match_hover(const SEL_COMPLEX *complex,
                                    const CMARKUP_DOM *dom, int node) {
  return complex_match(&(MATCH){.hover = 1}, complex, dom, node);
}

int cmarkup_css_complex_match_still(const SEL_COMPLEX *complex,
                                    const CMARKUP_DOM *dom, int node) {
  return complex_match(&(MATCH){.still = 1}, complex, dom, node);
}

/* the CMARKUP_CSS_LIVE_* bit for pc, 0 for any other */
static int live_bit(int pc) {
  return pc == PC_HOVER                            ? CMARKUP_CSS_LIVE_HOVER
         : pc == PC_FOCUS || pc == PC_FOCUS_WITHIN ? CMARKUP_CSS_LIVE_FOCUS
                                                   : 0;
}

/* a simple selector needing :hover / :focus(-within), itself or inside */
static int live_simple(const SEL_SIMPLE *simple) {
  return simple->kind == SEL_PSEUDO &&
         (live_bit(simple->pc) ||
          (simple->sub && (sel_uses(simple->sub, PC_HOVER, PC_FOCUS) ||
                           sel_uses(simple->sub, PC_FOCUS_WITHIN, PC_FOCUS))));
}

/* the element whose :hover a selector asks about is one its compound
 * holding the :hover matches -- at any depth: ".menu:hover .x"'s .menu,
 * "a:not(:hover)"'s a, ":has(> li:hover)"'s li. Matched without the
 * simple selectors needing them (loose): what's told is more, never
 * less, than what can change. outer: the compound complex's subject is the
 * element of too (complex inside its :is(), :not(), ...), NULL none */
static int live_at(const SEL_COMPLEX *complex, const SEL_COMPOUND *outer,
                   const CMARKUP_DOM *dom, int node) {
  const MATCH loose = {.loose = 1};
  int bits = 0;

  for (int c = 0; c < complex->nc; c++) {
    const SEL_COMPOUND *compound = &complex->c[c];
    int want = 0;

    for (int k = 0; k < compound->ns; k++) {
      const SEL_SIMPLE *simple = &compound->s[k];
      want |= simple->kind == SEL_PSEUDO ? live_bit(simple->pc) : 0;

      /* :has()'s are other elements than this compound's */
      for (int i = 0; simple->sub && i < simple->sub->n; i++) {
        bits |= live_at(&simple->sub->x[i],
                        simple->pc == PC_HAS ? NULL : compound, dom, node);
      }
    }

    if ((want & ~bits) && compound_match(&loose, compound, dom, node) &&
        (c > 0 || !outer || compound_match(&loose, outer, dom, node))) {
      bits |= want;
    }
  }

  return bits;
}

int cmarkup_css_complex_live(const SEL_COMPLEX *complex, const CMARKUP_DOM *dom,
                             int node) {
  return live_at(complex, NULL, dom, node);
}

static int sel_match(const MATCH *match, const CMARKUP_CSS_SEL *sel,
                     const CMARKUP_DOM *dom, int node) {
  for (int i = 0; sel && i < sel->n; i++) {
    if (complex_match(match, &sel->x[i], dom, node)) {
      return 1;
    }
  }

  return 0;
}

int cmarkup_css_sel_match(const CMARKUP_CSS_SEL *sel, const CMARKUP_DOM *dom,
                          int node) {
  return sel_match(&(MATCH){0}, sel, dom, node);
}

static int has_match(const MATCH *match, const SEL_SIMPLE *simple,
                     const CMARKUP_DOM *dom, int node) {
  for (int i = 0; i < simple->sub->n; i++) {
    const SEL_COMPLEX *complex = &simple->sub->x[i];
    if (complex->nc == 0) {
      continue;
    }

    /* the candidates: node's descendants, or (+ ~) its later siblings and
     * theirs */
    int siblings = complex->rel == COMB_NEXT || complex->rel == COMB_LATER;
    int root = siblings ? dom->nodes[node].parent : node;
    int from = siblings ? node : dom->nodes[node].first;

    if (from < 0 || root < 0) {
      continue;
    }

    if (siblings) {
      from = cmarkup_dom_next(dom, node, root, 1);
    }

    for (int elem = from; elem >= 0;
         elem = cmarkup_dom_next(dom, elem, root, 0)) {
      if (dom->nodes[elem].type == CMARKUP_DOM_ELEM &&
          match_at(match, complex, 0, dom, elem, node) == M_YES) {
        return 1;
      }
    }
  }

  return 0;
}

int cmarkup_css_select(const CMARKUP_CSS_SEL *sel, const CMARKUP_DOM *dom,
                       int root, int **out) {
  *out = NULL;
  int count = 0;
  int cap = 0;
  MATCH match = {.scope = root > 0 && dom->nodes[root].type == CMARKUP_DOM_ELEM
                              ? root
                              : 0};

  for (int elem = root; elem >= 0;
       elem = cmarkup_dom_next(dom, elem, root, 0)) {
    if (dom->nodes[elem].type != CMARKUP_DOM_ELEM ||
        !sel_match(&match, sel, dom, elem)) {
      continue;
    }

    if (count == cap) {
      cap = cap ? cap * 2 : 16;
      int *grown = realloc(*out, (size_t)cap * sizeof *grown);

      if (grown == NULL) {
        free(*out);
        *out = NULL;
        return -1;
      }

      *out = grown;
    }

    (*out)[count++] = elem;
  }

  return count;
}
