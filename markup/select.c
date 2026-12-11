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

static int sel_match(const MATCH *mx, const CMARKUP_CSS_SEL *sel,
                     const CMARKUP_DOM *d, int node);

static int sel_uses(const CMARKUP_CSS_SEL *sel, int pc, int pc2);

static int live_bit(int pc);
static int live_simple(const SEL_SIMPLE *sp);

/* x has pseudo-class pc or pc2 somewhere (in :is(), :not(), ... too) */
static int uses(const SEL_COMPLEX *x, int pc, int pc2) {
  for (int c = 0; c < x->nc; c++) {
    for (int k = 0; k < x->c[c].ns; k++) {
      const SEL_SIMPLE *sp = &x->c[c].s[k];
      if ((sp->kind == SEL_PSEUDO && (sp->pc == pc || sp->pc == pc2)) ||
          (sp->sub && sel_uses(sp->sub, pc, pc2))) {
        return 1;
      }
    }
  }
  return 0;
}

static int sel_uses(const CMARKUP_CSS_SEL *sel, int pc, int pc2) {
  for (int i = 0; i < sel->n; i++) {
    if (uses(&sel->x[i], pc, pc2)) {
      return 1;
    }
  }
  return 0;
}

int cmarkup_css_complex_hover(const SEL_COMPLEX *x) {
  return uses(x, PC_HOVER, PC_FOCUS) || uses(x, PC_FOCUS_WITHIN, PC_FOCUS);
}

int cmarkup_css_complex_target(const SEL_COMPLEX *x) {
  return uses(x, PC_TARGET, PC_TARGET_WITHIN);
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

static void sel_text(const CMARKUP_CSS_SEL *sel, CTUI_BUF *b);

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

static void simple_text(const SEL_SIMPLE *sp, CTUI_BUF *b) {
  static const char *const ops[] = {"", "=", "~=", "|=", "^=", "$=", "*="};
  char num[48];
  switch (sp->kind) {
  case SEL_ID:
    ctui_buf_add(b, "#", 1);
    ctui_buf_add(b, sp->name, strlen(sp->name));
    return;
  case SEL_CLASS:
    ctui_buf_add(b, ".", 1);
    ctui_buf_add(b, sp->name, strlen(sp->name));
    return;
  case SEL_ATTR:
    ctui_buf_add(b, "[", 1);
    ctui_buf_add(b, sp->name, strlen(sp->name));
    if (sp->op != SEL_OP_HAS && sp->op < sizeof ops / sizeof *ops) {
      ctui_buf_add(b, ops[sp->op], strlen(ops[sp->op]));
      ctui_buf_add(b, "\"", 1);
      ctui_buf_add(b, sp->value ? sp->value : "",
                   sp->value ? strlen(sp->value) : 0);
      ctui_buf_add(b, sp->icase ? "\" i" : "\"", sp->icase ? 3 : 1);
    }
    ctui_buf_add(b, "]", 1);
    return;
  default:
    break;
  }
  const char *nm = pc_name(sp->pc);
  ctui_buf_add(b, ":", 1);
  ctui_buf_add(b, nm, strlen(nm));
  if (sp->pc >= PC_NTH_CHILD && sp->pc <= PC_NTH_LAST_OF_TYPE) {
    snprintf(num, sizeof num, "(%dn%+d", sp->a, sp->b);
    ctui_buf_add(b, num, strlen(num));
    if (sp->sub) {
      ctui_buf_add(b, " of ", 4);
      sel_text(sp->sub, b);
    }
    ctui_buf_add(b, ")", 1);
  } else if (sp->sub) {
    ctui_buf_add(b, "(", 1);
    sel_text(sp->sub, b);
    ctui_buf_add(b, ")", 1);
  } else if (sp->value) {
    ctui_buf_add(b, "(", 1);
    ctui_buf_add(b, sp->value, strlen(sp->value));
    ctui_buf_add(b, ")", 1);
  }
}

void cmarkup_css_complex_text(const SEL_COMPLEX *x, CTUI_BUF *b) {
  static const char *const combs[] = {"", " ", " > ", " + ", " ~ "};
  for (int k = x->nc - 1; k >= 0; k--) {
    const SEL_COMPOUND *c = &x->c[k];
    if (c->tag) {
      ctui_buf_add(b, c->tag, strlen(c->tag));
    } else if (!c->ns) {
      ctui_buf_add(b, "*", 1);
    }
    for (int i = 0; i < c->ns; i++) {
      simple_text(&c->s[i], b);
    }
    if (k > 0 && x->c[k - 1].comb < sizeof combs / sizeof *combs) {
      const char *cb = combs[x->c[k - 1].comb];
      ctui_buf_add(b, cb, strlen(cb));
    }
  }
  if (x->pe == PE_BEFORE || x->pe == PE_AFTER || x->pe == PE_MARKER) {
    const char *pe = x->pe == PE_BEFORE  ? "::before"
                     : x->pe == PE_AFTER ? "::after"
                                         : "::marker";
    ctui_buf_add(b, pe, strlen(pe));
  }
  ctui_buf_add(b, "", 0);
}

static void sel_text(const CMARKUP_CSS_SEL *sel, CTUI_BUF *b) {
  for (int i = 0; i < sel->n; i++) {
    if (i) {
      ctui_buf_add(b, ", ", 2);
    }
    cmarkup_css_complex_text(&sel->x[i], b);
  }
}

/* --- freeing --- */

static void compound_free(SEL_COMPOUND *c) {
  for (int i = 0; i < c->ns; i++) {
    free(c->s[i].name);
    free(c->s[i].value);
    cmarkup_css_sel_free(c->s[i].sub);
  }
  free(c->s);
  free(c->tag);
}

static void complex_free(SEL_COMPLEX *x) {
  for (int k = 0; k < x->nc; k++) {
    compound_free(&x->c[k]);
  }
  free(x->c);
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

static void fail(P *p, const char *fmt, ...) {
  if (p->failed) {
    return;
  }
  p->failed = 1;
  va_list ap;
  va_start(ap, fmt);
  if (p->cap) {
    vsnprintf(p->err, p->cap, fmt, ap);
  }
  va_end(ap);
}

static char *lower_dup(const char *s) {
  char *d = strdup(s);
  for (char *c = d; c && *c; c++) {
    *c = (char)tolower((unsigned char)*c);
  }
  return d;
}

static SEL_SIMPLE *simple_new(P *p, SEL_COMPOUND *c, int kind) {
  if (c->ns >= MAX_SIMPLES) {
    fail(p, "too long a compound selector");
    return NULL;
  }
  SEL_SIMPLE *s = realloc(c->s, (size_t)(c->ns + 1) * sizeof *s);
  if (s == NULL) {
    fail(p, "out of memory");
    return NULL;
  }
  c->s = s;
  s = &c->s[c->ns++];
  memset(s, 0, sizeof *s);
  s->kind = (uint8_t)kind;
  return s;
}

static int tok(P *p, CSS_TOK *t) { return cmarkup_css_lex(p->lx, t); }
static int peek(P *p, CSS_TOK *t) { return cmarkup_css_peek(p->lx, t); }

static void attribute(P *p, SEL_COMPOUND *c) {
  CSS_TOK t;
  cmarkup_css_skip_ws(p->lx);
  if (tok(p, &t) != CSS_IDENT) {
    fail(p,
         t.type == CSS_DELIM && t.delim == '|'
             ? "namespaces aren't supported"
             : "an attribute name expected at %zu",
         t.start + 1);
    return;
  }
  SEL_SIMPLE *s = simple_new(p, c, SEL_ATTR);
  if (s == NULL) {
    return;
  }
  s->name = lower_dup(t.v);
  cmarkup_css_skip_ws(p->lx);
  int type = tok(p, &t);
  if (type == CSS_RBRACK) {
    s->op = SEL_OP_HAS;
    return;
  }
  if (type != CSS_DELIM) {
    fail(p, "']' or an operator expected at %zu", t.start + 1);
    return;
  }
  static const char ops[] = "~|^$*";
  if (t.delim == '=') {
    s->op = SEL_OP_EQ;
  } else if (strchr(ops, t.delim) && t.delim) {
    s->op = (uint8_t)(SEL_OP_WORD + (strchr(ops, t.delim) - ops));
    if (tok(p, &t) != CSS_DELIM || t.delim != '=') {
      fail(p, "'=' expected at %zu", t.start + 1);
      return;
    }
  } else {
    fail(p, "an unknown operator at %zu", t.start + 1);
    return;
  }
  cmarkup_css_skip_ws(p->lx);
  type = tok(p, &t);
  if (type == CSS_IDENT || type == CSS_STRING) {
    s->value = strdup(t.v);
  } else if (type == CSS_NUMBER || type == CSS_DIMENSION || type == CSS_HASH) {
    /* [x=1], [x=#a]: not CSS, but written; the text as it is */
    s->value = strndup(p->lx->s + t.start, t.end - t.start);
  } else {
    fail(p, "a value expected at %zu", t.start + 1);
    return;
  }
  cmarkup_css_skip_ws(p->lx);
  type = tok(p, &t);
  if (type == CSS_IDENT && (!strcasecmp(t.v, "i") || !strcasecmp(t.v, "s"))) {
    s->icase = tolower((unsigned char)t.v[0]) == 'i';
    cmarkup_css_skip_ws(p->lx);
    type = tok(p, &t);
  }
  if (type != CSS_RBRACK) {
    fail(p, "']' expected at %zu", t.start + 1);
  }
}

static void skip_ws_raw(const CSS_LEX *lx, size_t *i) {
  while (*i < lx->n && (lx->s[*i] == ' ' || lx->s[*i] == '\t' ||
                        lx->s[*i] == '\n' || lx->s[*i] == '\r')) {
    (*i)++;
  }
}

static int digits(const CSS_LEX *lx, size_t *i, int *v) {
  size_t start = *i;
  long x = 0;
  while (*i < lx->n && isdigit((unsigned char)lx->s[*i])) {
    if (x < 1000000) {
      x = x * 10 + (lx->s[*i] - '0');
    }
    (*i)++;
  }
  *v = (int)x;
  return *i > start;
}

/* an+b ("odd", "even", "3", "-n+2", "2n + 1") read from the text itself:
 * css-syntax's tokens split it every which way */
static void nth(P *p, SEL_SIMPLE *s) {
  CSS_LEX *lx = p->lx;
  size_t i = lx->at;
  skip_ws_raw(lx, &i);
  if (i + 3 <= lx->n && !strncasecmp(lx->s + i, "odd", 3)) {
    s->a = 2;
    s->b = 1;
    lx->at = i + 3;
    return;
  }
  if (i + 4 <= lx->n && !strncasecmp(lx->s + i, "even", 4)) {
    s->a = 2;
    s->b = 0;
    lx->at = i + 4;
    return;
  }
  int sign = 1, v = 0;
  if (i < lx->n && (lx->s[i] == '+' || lx->s[i] == '-')) {
    sign = lx->s[i] == '-' ? -1 : 1;
    i++;
  }
  int has = digits(lx, &i, &v);
  if (i < lx->n && (lx->s[i] == 'n' || lx->s[i] == 'N')) {
    s->a = sign * (has ? v : 1);
    i++;
    size_t k = i;
    skip_ws_raw(lx, &k);
    if (k < lx->n && (lx->s[k] == '+' || lx->s[k] == '-')) {
      int bs = lx->s[k] == '-' ? -1 : 1;
      k++;
      skip_ws_raw(lx, &k);
      if (!digits(lx, &k, &v)) {
        fail(p, "a number expected at %zu", k + 1);
        return;
      }
      s->b = bs * v;
      i = k;
    }
  } else if (has) {
    s->a = 0;
    s->b = sign * v;
  } else {
    fail(p, "an+b expected at %zu", i + 1);
    return;
  }
  lx->at = i;
}

static CMARKUP_CSS_SEL *sub_list(P *p, int relative) {
  if (p->depth >= MAX_NESTING) {
    fail(p, "selectors nested too deep");
    return NULL;
  }
  CMARKUP_CSS_SEL *sub = cmarkup_css_sel_read(p->lx, CSS_RPAREN, relative,
                                              p->depth + 1, p->err, p->cap);
  if (sub == NULL) {
    p->failed = 1;
  }
  return sub;
}

static void expect_close(P *p) {
  CSS_TOK t;
  cmarkup_css_skip_ws(p->lx);
  if (tok(p, &t) != CSS_RPAREN) {
    fail(p, "')' expected at %zu", t.start + 1);
  }
}

/* after ':' (one or two): a pseudo-class or pseudo-element */
static void pseudo(P *p, SEL_COMPOUND *c, SEL_COMPLEX *x, int element) {
  CSS_TOK t;
  int type = tok(p, &t);
  if (type != CSS_IDENT && type != CSS_FUNCTION) {
    fail(p, "a pseudo-class name expected at %zu", t.start + 1);
    return;
  }
  char nm[64];
  snprintf(nm, sizeof nm, "%s", t.v);
  for (char *k = nm; *k; k++) {
    *k = (char)tolower((unsigned char)*k);
  }
  int legacy = type == CSS_IDENT &&
               (!strcmp(nm, "before") || !strcmp(nm, "after") ||
                !strcmp(nm, "first-line") || !strcmp(nm, "first-letter"));
  if (element || legacy) {
    if (type == CSS_FUNCTION) {
      cmarkup_css_skip_block(p->lx, CSS_RPAREN);
    }
    x->pe = !strcmp(nm, "before")              ? PE_BEFORE
            : !strcmp(nm, "after")             ? PE_AFTER
            : !strcmp(nm, "marker") && element ? PE_MARKER
                                               : PE_OTHER;
    x->spec += 1;
    return;
  }
  if (x->pe) {
    fail(p, "a pseudo-class after a pseudo-element");
    return;
  }
  SEL_SIMPLE *s = simple_new(p, c, SEL_PSEUDO);
  if (s == NULL) {
    return;
  }
  if (type == CSS_IDENT) {
    for (size_t i = 0; i < sizeof plain / sizeof *plain; i++) {
      if (!strcmp(nm, plain[i].name)) {
        s->pc = plain[i].pc;
        return;
      }
    }
    fail(p, "an unknown pseudo-class :%s", nm);
    return;
  }
  s->pc = -1;
  for (size_t i = 0; i < sizeof funcs / sizeof *funcs; i++) {
    if (!strcmp(nm, funcs[i].name)) {
      s->pc = funcs[i].pc;
    }
  }
  switch (s->pc) {
  case PC_NOT:
  case PC_IS:
  case PC_WHERE:
  case PC_HAS:
    s->sub = sub_list(p, s->pc == PC_HAS);
    expect_close(p);
    return;
  case PC_NTH_CHILD:
  case PC_NTH_LAST_CHILD:
  case PC_NTH_OF_TYPE:
  case PC_NTH_LAST_OF_TYPE:
    nth(p, s);
    cmarkup_css_skip_ws(p->lx);
    if (!p->failed && s->pc <= PC_NTH_LAST_CHILD && peek(p, &t) == CSS_IDENT &&
        !strcasecmp(t.v, "of")) {
      tok(p, &t);
      s->sub = sub_list(p, 0);
    }
    expect_close(p);
    return;
  case PC_CONTAINS: {
    /* a string, or the words as written: :contains(2008), :contains(a b) */
    cmarkup_css_skip_ws(p->lx);
    if (peek(p, &t) == CSS_STRING) {
      tok(p, &t);
      s->value = strdup(t.v);
      expect_close(p);
      return;
    }
    size_t a = p->lx->at;
    cmarkup_css_skip_block(p->lx, CSS_RPAREN);
    size_t b = p->lx->at > a ? p->lx->at - 1 : a;
    int closed = b < p->lx->n && p->lx->s[b] == ')';
    while (b > a && (p->lx->s[b - 1] == ' ' || p->lx->s[b - 1] == '\t')) {
      b--;
    }
    if (b == a || !closed) {
      fail(p, "a word or a string expected at %zu", a + 1);
      return;
    }
    s->value = strndup(p->lx->s + a, b - a);
    return;
  }
  case PC_LANG:
  case PC_ALWAYS:
    cmarkup_css_skip_ws(p->lx);
    type = tok(p, &t);
    if (type != CSS_IDENT && type != CSS_STRING) {
      fail(p, "a word or a string expected at %zu", t.start + 1);
      return;
    }
    s->value = strdup(t.v);
    if (s->pc == PC_ALWAYS && strcasecmp(t.v, "ltr")) {
      s->pc = PC_NEVER;
    }
    expect_close(p);
    return;
  case PC_NEVER:
    cmarkup_css_skip_block(p->lx, CSS_RPAREN);
    return;
  default:
    fail(p, "an unknown pseudo-class :%s()", nm);
  }
}

static int starts_compound(int type, const CSS_TOK *t) {
  return type == CSS_IDENT || type == CSS_HASH || type == CSS_LBRACK ||
         type == CSS_COLON ||
         (type == CSS_DELIM && (t->delim == '.' || t->delim == '*'));
}

/* one compound selector into c; 0 if there was none */
static int compound(P *p, SEL_COMPOUND *c, SEL_COMPLEX *x) {
  CSS_TOK t;
  int any = 0;
  int type = peek(p, &t);
  if (type == CSS_IDENT || (type == CSS_DELIM && t.delim == '*')) {
    tok(p, &t);
    if (type == CSS_IDENT) {
      c->tag = lower_dup(t.v);
      x->spec += 1;
    }
    any = 1;
    if (peek(p, &t) == CSS_DELIM && t.delim == '|') {
      fail(p, "namespaces aren't supported");
      return 0;
    }
  }
  while (!p->failed) {
    type = peek(p, &t);
    if (type == CSS_HASH) {
      tok(p, &t);
      SEL_SIMPLE *s = simple_new(p, c, SEL_ID);
      if (s) {
        s->name = strdup(t.v);
      }
    } else if (type == CSS_DELIM && t.delim == '.') {
      tok(p, &t);
      if (tok(p, &t) != CSS_IDENT) {
        fail(p, "a class name expected at %zu", t.start + 1);
        return 0;
      }
      SEL_SIMPLE *s = simple_new(p, c, SEL_CLASS);
      if (s) {
        s->name = strdup(t.v);
      }
    } else if (type == CSS_LBRACK) {
      tok(p, &t);
      attribute(p, c);
    } else if (type == CSS_COLON) {
      tok(p, &t);
      int element = peek(p, &t) == CSS_COLON;
      if (element) {
        tok(p, &t);
      }
      pseudo(p, c, x, element);
    } else {
      break;
    }
    any = 1;
  }
  return any && !p->failed;
}

static uint32_t sub_spec(const CMARKUP_CSS_SEL *s) {
  uint32_t best = 0;
  for (int i = 0; s && i < s->n; i++) {
    best = s->x[i].spec > best ? s->x[i].spec : best;
  }
  return best;
}

/* specificity of the compounds' simple selectors (types and
 * pseudo-elements counted as they're read) */
static void spec(SEL_COMPLEX *x) {
  uint32_t ids = 0, cls = 0;
  for (int k = 0; k < x->nc; k++) {
    const SEL_COMPOUND *c = &x->c[k];
    for (int i = 0; i < c->ns; i++) {
      const SEL_SIMPLE *s = &c->s[i];
      if (s->kind == SEL_ID) {
        ids++;
      } else if (s->kind != SEL_PSEUDO || s->pc == PC_NEVER ||
                 (s->pc != PC_NOT && s->pc != PC_IS && s->pc != PC_WHERE &&
                  s->pc != PC_HAS)) {
        cls++;
      }
      if (s->kind == SEL_PSEUDO && s->pc != PC_WHERE && s->sub) {
        uint32_t sp = sub_spec(s->sub);
        ids += sp >> 20;
        cls += (sp >> 10) & 1023;
        x->spec += sp & 1023;
      }
    }
  }
  ids = ids > 1023 ? 1023 : ids;
  cls = cls > 1023 ? 1023 : cls;
  uint32_t types = x->spec > 1023 ? 1023 : x->spec;
  x->spec = ids << 20 | cls << 10 | types;
}

static int complex(P *p, SEL_COMPLEX *x, int stop, int relative) {
  SEL_COMPOUND cs[MAX_COMPOUNDS];
  int n = 0;
  CSS_TOK t;
  cmarkup_css_skip_ws(p->lx);
  memset(x, 0, sizeof *x);
  memset(cs, 0, sizeof cs);
  if (relative) {
    x->rel = COMB_DESC;
    if (peek(p, &t) == CSS_DELIM &&
        (t.delim == '>' || t.delim == '+' || t.delim == '~')) {
      tok(p, &t);
      x->rel = t.delim == '>'   ? COMB_CHILD
               : t.delim == '+' ? COMB_NEXT
                                : COMB_LATER;
      cmarkup_css_skip_ws(p->lx);
    }
  }
  int comb = COMB_NONE;
  for (;;) {
    if (n == MAX_COMPOUNDS) {
      fail(p, "too long a selector");
      break;
    }
    if (x->pe) {
      fail(p, "a pseudo-element can only be last");
      break;
    }
    if (!compound(p, &cs[n], x)) {
      n++;
      if (!p->failed) {
        peek(p, &t);
        fail(p,
             t.type == CSS_EOF ? "a selector expected at the end"
                               : "a selector expected at %zu",
             t.start + 1);
      }
      break;
    }
    cs[n++].comb = (uint8_t)comb;
    int ws = 0;
    while (peek(p, &t) == CSS_WS) {
      tok(p, &t);
      ws = 1;
    }
    int type = peek(p, &t);
    if (type == CSS_DELIM &&
        (t.delim == '>' || t.delim == '+' || t.delim == '~')) {
      tok(p, &t);
      comb = t.delim == '>'   ? COMB_CHILD
             : t.delim == '+' ? COMB_NEXT
                              : COMB_LATER;
      cmarkup_css_skip_ws(p->lx);
    } else if (ws && starts_compound(type, &t)) {
      comb = COMB_DESC;
    } else if (type == CSS_COMMA || type == stop || type == CSS_EOF) {
      break;
    } else {
      fail(p, "unexpected '%.*s' at %zu", (int)(t.end - t.start),
           p->lx->s + t.start, t.start + 1);
      break;
    }
  }
  /* right to left: each keeps the combinator to the one on its left */
  x->c = calloc((size_t)(n ? n : 1), sizeof *x->c);
  if (x->c == NULL) {
    for (int k = 0; k < n; k++) {
      compound_free(&cs[k]);
    }
    fail(p, "out of memory");
    return 0;
  }
  x->nc = n;
  for (int k = 0; k < n; k++) {
    x->c[k] = cs[n - 1 - k];
    x->c[k].comb = k + 1 < n ? cs[n - 1 - k].comb : COMB_NONE;
  }
  if (p->failed) {
    return 0;
  }
  spec(x);
  return 1;
}

CMARKUP_CSS_SEL *cmarkup_css_sel_read(CSS_LEX *lx, int stop, int relative,
                                      int depth, char *err, size_t cap) {
  P p = {.lx = lx, .err = err, .cap = cap, .depth = depth};
  CMARKUP_CSS_SEL *sel = calloc(1, sizeof *sel);
  if (sel == NULL) {
    fail(&p, "out of memory");
    return NULL;
  }
  CSS_TOK t;
  for (;;) {
    SEL_COMPLEX *x = realloc(sel->x, (size_t)(sel->n + 1) * sizeof *x);
    if (x == NULL) {
      fail(&p, "out of memory");
      break;
    }
    sel->x = x;
    int ok = complex(&p, &sel->x[sel->n], stop, relative);
    sel->n++;
    if (!ok) {
      break;
    }
    cmarkup_css_skip_ws(lx);
    if (peek(&p, &t) != CSS_COMMA) {
      break;
    }
    tok(&p, &t);
  }
  if (p.failed) {
    cmarkup_css_sel_free(sel);
    return NULL;
  }
  return sel;
}

CMARKUP_CSS_SEL *cmarkup_css_sel_parse(const char *s, char *err, size_t cap) {
  CSS_LEX lx = {.s = s, .n = strlen(s)};
  if (cap) {
    err[0] = '\0';
  }
  CMARKUP_CSS_SEL *sel = cmarkup_css_sel_read(&lx, CSS_EOF, 0, 0, err, cap);
  if (sel == NULL) {
    return NULL;
  }
  CSS_TOK t;
  cmarkup_css_skip_ws(&lx);
  if (cmarkup_css_lex(&lx, &t) != CSS_EOF) {
    if (cap) {
      snprintf(err, cap, "unexpected '%.*s' at %zu", (int)(t.end - t.start),
               s + t.start, t.start + 1);
    }
    cmarkup_css_sel_free(sel);
    return NULL;
  }
  return sel;
}

/* --- matching --- */

static int eq(const char *a, const char *b, int icase) {
  return icase ? !strcasecmp(a, b) : !strcmp(a, b);
}

static int has_word(const char *v, const char *w, int icase) {
  size_t wl = strlen(w);
  if (wl == 0 || strpbrk(w, " \t\n\r\f")) {
    return 0;
  }
  while (*v) {
    while (*v == ' ' || *v == '\t' || *v == '\n' || *v == '\r' || *v == '\f') {
      v++;
    }
    const char *e = v;
    while (*e && *e != ' ' && *e != '\t' && *e != '\n' && *e != '\r' &&
           *e != '\f') {
      e++;
    }
    if ((size_t)(e - v) == wl &&
        (icase ? !strncasecmp(v, w, wl) : !memcmp(v, w, wl))) {
      return 1;
    }
    v = e;
  }
  return 0;
}

/* a case-insensitive (ASCII) substring */
static int contains(const char *h, const char *n) {
  size_t nl = strlen(n);
  if (nl == 0) {
    return 1;
  }
  for (; *h; h++) {
    if (!strncasecmp(h, n, nl)) {
      return 1;
    }
  }
  return 0;
}

static int attr_match(const SEL_SIMPLE *s, const CMARKUP_DOM *d, int node) {
  const char *v = cmarkup_dom_attr(d, node, s->name);
  if (v == NULL) {
    return 0;
  }
  const char *w = s->value;
  if (w == NULL) {
    return s->op == SEL_OP_HAS;
  }
  size_t vl = strlen(v), wl = strlen(w);
  int ic = s->icase;
  switch (s->op) {
  case SEL_OP_HAS:
    return 1;
  case SEL_OP_EQ:
    return eq(v, w, ic);
  case SEL_OP_WORD:
    return has_word(v, w, ic);
  case SEL_OP_DASH:
    return eq(v, w, ic) || (vl > wl && v[wl] == '-' &&
                            (ic ? !strncasecmp(v, w, wl) : !memcmp(v, w, wl)));
  case SEL_OP_PREFIX:
    return wl && vl >= wl && (ic ? !strncasecmp(v, w, wl) : !memcmp(v, w, wl));
  case SEL_OP_SUFFIX:
    return wl && vl >= wl &&
           (ic ? !strncasecmp(v + vl - wl, w, wl)
               : !memcmp(v + vl - wl, w, wl));
  case SEL_OP_SUB:
    if (!wl) {
      return 0;
    }
    for (size_t i = 0; i + wl <= vl; i++) {
      if (ic ? !strncasecmp(v + i, w, wl) : !memcmp(v + i, w, wl)) {
        return 1;
      }
    }
    return 0;
  default:
    return 0;
  }
}

static int nth_ok(int a, int b, int pos) {
  if (a == 0) {
    return pos == b;
  }
  long diff = (long)pos - b;
  return diff % a == 0 && diff / a >= 0;
}

/* the element's place among its siblings (1-based): all of them, those of
 * its type, or those S matches (it must itself); from the end if last */
static int position(const MATCH *mx, const CMARKUP_DOM *d, int node, int type,
                    const CMARKUP_CSS_SEL *of, int last) {
  const char *nm = cmarkup_dom_name(d, node);
  int pos = 1;
  for (int s = last ? cmarkup_dom_next_elem(d, node)
                    : cmarkup_dom_prev_elem(d, node);
       s >= 0;
       s = last ? cmarkup_dom_next_elem(d, s) : cmarkup_dom_prev_elem(d, s)) {
    if ((!type || !strcmp(cmarkup_dom_name(d, s), nm)) &&
        (!of || sel_match(mx, of, d, s))) {
      pos++;
    }
  }
  return pos;
}

static int is_any(const char *nm, const char *const *list) {
  for (; *list; list++) {
    if (!strcmp(nm, *list)) {
      return 1;
    }
  }
  return 0;
}

static int has_match(const MATCH *mx, const SEL_SIMPLE *s, const CMARKUP_DOM *d,
                     int node);

static int pseudo_match(const MATCH *mx, const SEL_SIMPLE *s,
                        const CMARKUP_DOM *d, int node) {
  const CMARKUP_DOM_NODE *n = &d->nodes[node];
  const char *nm = cmarkup_dom_name(d, node);
  int nelems = n->parent >= 0 ? d->nodes[n->parent].nelems : 1;
  static const char *const disableable[] = {"button",   "input",    "select",
                                            "textarea", "optgroup", "option",
                                            "fieldset", NULL};
  static const char *const fields[] = {"input", "select", "textarea", NULL};
  switch (s->pc) {
  case PC_NEVER:
    return 0;
  case PC_HOVER:
  case PC_FOCUS_WITHIN:
    if (mx->hover || mx->still) {
      return mx->hover;
    }
    for (int e = s->pc == PC_HOVER ? d->hover : d->focus; e > 0;
         e = d->nodes[e].parent) {
      if (e == node) {
        return 1;
      }
    }
    return 0;
  case PC_FOCUS:
    return mx->hover || (!mx->still && d->focus > 0 && node == d->focus);
  case PC_TARGET:
    return d->target > 0 && node == d->target;
  case PC_TARGET_WITHIN:
    for (int e = d->target; e > 0; e = d->nodes[e].parent) {
      if (e == node) {
        return 1;
      }
    }
    return 0;
  case PC_ALWAYS:
    return 1;
  case PC_SCOPE:
    /* a sheet's is the root */
    return mx->scope > 0
               ? node == mx->scope
               : n->parent >= 0 && d->nodes[n->parent].type == CMARKUP_DOM_DOC;
  case PC_ROOT:
    return n->parent >= 0 && d->nodes[n->parent].type == CMARKUP_DOM_DOC;
  case PC_EMPTY:
    for (int c = n->first; c >= 0; c = d->nodes[c].next) {
      if (d->nodes[c].type == CMARKUP_DOM_ELEM || d->nodes[c].len) {
        return 0;
      }
    }
    return 1;
  case PC_FIRST_CHILD:
    return n->nth == 1;
  case PC_LAST_CHILD:
    return n->nth == nelems;
  case PC_ONLY_CHILD:
    return nelems == 1;
  case PC_FIRST_OF_TYPE:
    return position(mx, d, node, 1, NULL, 0) == 1;
  case PC_LAST_OF_TYPE:
    return position(mx, d, node, 1, NULL, 1) == 1;
  case PC_ONLY_OF_TYPE:
    return position(mx, d, node, 1, NULL, 0) == 1 &&
           position(mx, d, node, 1, NULL, 1) == 1;
  case PC_NTH_CHILD:
  case PC_NTH_LAST_CHILD:
    if (s->sub && !sel_match(mx, s->sub, d, node)) {
      return 0;
    }
    return nth_ok(
        s->a, s->b,
        s->sub ? position(mx, d, node, 0, s->sub, s->pc == PC_NTH_LAST_CHILD)
        : s->pc == PC_NTH_CHILD ? n->nth
                                : nelems - n->nth + 1);
  case PC_NTH_OF_TYPE:
  case PC_NTH_LAST_OF_TYPE:
    return nth_ok(s->a, s->b,
                  position(mx, d, node, 1, NULL, s->pc == PC_NTH_LAST_OF_TYPE));
  case PC_NOT:
    return !sel_match(mx, s->sub, d, node);
  case PC_IS:
  case PC_WHERE:
    return sel_match(mx, s->sub, d, node);
  case PC_HAS:
    return has_match(mx, s, d, node);
  case PC_LINK:
    return (!strcmp(nm, "a") || !strcmp(nm, "area")) &&
           cmarkup_dom_attr(d, node, "href");
  case PC_CHECKED:
    return (!strcmp(nm, "input") && cmarkup_dom_attr(d, node, "checked")) ||
           (!strcmp(nm, "option") && cmarkup_dom_attr(d, node, "selected"));
  case PC_DISABLED:
    return is_any(nm, disableable) && cmarkup_dom_attr(d, node, "disabled");
  case PC_ENABLED:
    return is_any(nm, disableable) && !cmarkup_dom_attr(d, node, "disabled");
  case PC_REQUIRED:
    return is_any(nm, fields) && cmarkup_dom_attr(d, node, "required");
  case PC_OPTIONAL:
    return is_any(nm, fields) && !cmarkup_dom_attr(d, node, "required");
  case PC_READ_WRITE:
  case PC_READ_ONLY: {
    int rw = ((!strcmp(nm, "input") || !strcmp(nm, "textarea")) &&
              !cmarkup_dom_attr(d, node, "readonly") &&
              !cmarkup_dom_attr(d, node, "disabled")) ||
             cmarkup_dom_attr(d, node, "contenteditable");
    return s->pc == PC_READ_WRITE ? rw : !rw;
  }
  case PC_LANG:
    for (int e = node; e >= 0; e = cmarkup_dom_parent_elem(d, e)) {
      const char *l = cmarkup_dom_attr(d, e, "lang");
      if (l) {
        size_t wl = strlen(s->value);
        return !strncasecmp(l, s->value, wl) && (!l[wl] || l[wl] == '-');
      }
    }
    return 0;
  case PC_DEFINED:
    return strchr(nm, '-') == NULL;
  case PC_OPEN:
    return (!strcmp(nm, "details") || !strcmp(nm, "dialog")) &&
           cmarkup_dom_attr(d, node, "open");
  case PC_CONTAINS: {
    CTUI_BUF b = {0};
    cmarkup_dom_text(d, node, &b, 1 << 16);
    int yes = b.s && contains(b.s, s->value);
    free(b.s);
    return yes;
  }
  default:
    return 0;
  }
}

static int compound_match(const MATCH *mx, const SEL_COMPOUND *c,
                          const CMARKUP_DOM *d, int node) {
  if (d->nodes[node].type != CMARKUP_DOM_ELEM) {
    return 0;
  }
  if (c->tag && strcmp(c->tag, cmarkup_dom_name(d, node))) {
    return 0;
  }
  for (int i = 0; i < c->ns; i++) {
    const SEL_SIMPLE *s = &c->s[i];
    int ok;
    if (mx->loose && live_simple(s)) {
      continue;
    }
    switch (s->kind) {
    case SEL_ID: {
      const char *id = cmarkup_dom_attr(d, node, "id");
      ok = id && !strcmp(id, s->name);
      break;
    }
    case SEL_CLASS:
      ok = cmarkup_dom_has_class(d, node, s->name);
      break;
    case SEL_ATTR:
      ok = attr_match(s, d, node);
      break;
    default:
      ok = pseudo_match(mx, s, d, node);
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

/* node relates to anchor as rel says (a :has() argument's leftmost) */
static int related(const CMARKUP_DOM *d, int rel, int node, int anchor) {
  switch (rel) {
  case COMB_CHILD:
    return cmarkup_dom_parent_elem(d, node) == anchor;
  case COMB_NEXT:
    return cmarkup_dom_prev_elem(d, node) == anchor;
  case COMB_LATER:
    for (int s = cmarkup_dom_prev_elem(d, node); s >= 0;
         s = cmarkup_dom_prev_elem(d, s)) {
      if (s == anchor) {
        return 1;
      }
    }
    return 0;
  default:
    for (int p = cmarkup_dom_parent_elem(d, node); p >= 0;
         p = cmarkup_dom_parent_elem(d, p)) {
      if (p == anchor) {
        return 1;
      }
    }
    return 0;
  }
}

static int match_at(const MATCH *mx, const SEL_COMPLEX *x, int k,
                    const CMARKUP_DOM *d, int node, int anchor) {
  const SEL_COMPOUND *c = &x->c[k];
  if (!compound_match(mx, c, d, node)) {
    return M_SIBLING;
  }
  if (k == x->nc - 1) {
    return anchor < 0 || related(d, x->rel, node, anchor) ? M_YES : M_SIBLING;
  }
  int comb = c->comb;
  int sibling = comb == COMB_NEXT || comb == COMB_LATER;
  int none = sibling ? M_DESC : M_NEVER;
  int e = node;
  for (;;) {
    e = sibling ? cmarkup_dom_prev_elem(d, e) : cmarkup_dom_parent_elem(d, e);
    if (e < 0) {
      return none;
    }
    int r = match_at(mx, x, k + 1, d, e, anchor);
    if (r == M_YES || r == M_NEVER || comb == COMB_NEXT) {
      return r;
    }
    if (comb == COMB_CHILD) {
      return M_DESC;
    }
    if (r == M_DESC && comb == COMB_LATER) {
      return r;
    }
  }
}

static int complex_match(const MATCH *mx, const SEL_COMPLEX *x,
                         const CMARKUP_DOM *d, int node) {
  return x->nc > 0 && match_at(mx, x, 0, d, node, -1) == M_YES;
}

int cmarkup_css_complex_match(const SEL_COMPLEX *x, const CMARKUP_DOM *d,
                              int node) {
  return complex_match(&(MATCH){0}, x, d, node);
}

int cmarkup_css_complex_match_hover(const SEL_COMPLEX *x, const CMARKUP_DOM *d,
                                    int node) {
  return complex_match(&(MATCH){.hover = 1}, x, d, node);
}

int cmarkup_css_complex_match_still(const SEL_COMPLEX *x, const CMARKUP_DOM *d,
                                    int node) {
  return complex_match(&(MATCH){.still = 1}, x, d, node);
}

/* the CMARKUP_CSS_LIVE_* bit for pc, 0 for any other */
static int live_bit(int pc) {
  return pc == PC_HOVER                            ? CMARKUP_CSS_LIVE_HOVER
         : pc == PC_FOCUS || pc == PC_FOCUS_WITHIN ? CMARKUP_CSS_LIVE_FOCUS
                                                   : 0;
}

/* a simple selector needing :hover / :focus(-within), itself or inside */
static int live_simple(const SEL_SIMPLE *sp) {
  return sp->kind == SEL_PSEUDO &&
         (live_bit(sp->pc) ||
          (sp->sub && (sel_uses(sp->sub, PC_HOVER, PC_FOCUS) ||
                       sel_uses(sp->sub, PC_FOCUS_WITHIN, PC_FOCUS))));
}

/* the element whose :hover a selector asks about is one its compound
 * holding the :hover matches -- at any depth: ".menu:hover .x"'s .menu,
 * "a:not(:hover)"'s a, ":has(> li:hover)"'s li. Matched without the
 * simple selectors needing them (loose): what's told is more, never
 * less, than what can change. outer: the compound x's subject is the
 * element of too (x inside its :is(), :not(), ...), NULL none */
static int live_at(const SEL_COMPLEX *x, const SEL_COMPOUND *outer,
                   const CMARKUP_DOM *d, int node) {
  const MATCH loose = {.loose = 1};
  int bits = 0;
  for (int c = 0; c < x->nc; c++) {
    const SEL_COMPOUND *cc = &x->c[c];
    int want = 0;
    for (int k = 0; k < cc->ns; k++) {
      const SEL_SIMPLE *sp = &cc->s[k];
      want |= sp->kind == SEL_PSEUDO ? live_bit(sp->pc) : 0;
      /* :has()'s are other elements than this compound's */
      for (int i = 0; sp->sub && i < sp->sub->n; i++) {
        bits |= live_at(&sp->sub->x[i], sp->pc == PC_HAS ? NULL : cc, d, node);
      }
    }
    if ((want & ~bits) && compound_match(&loose, cc, d, node) &&
        (c > 0 || !outer || compound_match(&loose, outer, d, node))) {
      bits |= want;
    }
  }
  return bits;
}

int cmarkup_css_complex_live(const SEL_COMPLEX *x, const CMARKUP_DOM *d,
                             int node) {
  return live_at(x, NULL, d, node);
}

static int sel_match(const MATCH *mx, const CMARKUP_CSS_SEL *sel,
                     const CMARKUP_DOM *d, int node) {
  for (int i = 0; sel && i < sel->n; i++) {
    if (complex_match(mx, &sel->x[i], d, node)) {
      return 1;
    }
  }
  return 0;
}

int cmarkup_css_sel_match(const CMARKUP_CSS_SEL *sel, const CMARKUP_DOM *d,
                          int node) {
  return sel_match(&(MATCH){0}, sel, d, node);
}

static int has_match(const MATCH *mx, const SEL_SIMPLE *s, const CMARKUP_DOM *d,
                     int node) {
  for (int i = 0; i < s->sub->n; i++) {
    const SEL_COMPLEX *x = &s->sub->x[i];
    if (x->nc == 0) {
      continue;
    }
    /* the candidates: node's descendants, or (+ ~) its later siblings and
     * theirs */
    int sib = x->rel == COMB_NEXT || x->rel == COMB_LATER;
    int root = sib ? d->nodes[node].parent : node;
    int from = sib ? node : d->nodes[node].first;
    if (from < 0 || root < 0) {
      continue;
    }
    if (sib) {
      from = cmarkup_dom_next(d, node, root, 1);
    }
    for (int e = from; e >= 0; e = cmarkup_dom_next(d, e, root, 0)) {
      if (d->nodes[e].type == CMARKUP_DOM_ELEM &&
          match_at(mx, x, 0, d, e, node) == M_YES) {
        return 1;
      }
    }
  }
  return 0;
}

int cmarkup_css_select(const CMARKUP_CSS_SEL *sel, const CMARKUP_DOM *d,
                       int root, int **out) {
  *out = NULL;
  int n = 0, cap = 0;
  MATCH mx = {
      .scope = root > 0 && d->nodes[root].type == CMARKUP_DOM_ELEM ? root : 0};
  for (int e = root; e >= 0; e = cmarkup_dom_next(d, e, root, 0)) {
    if (d->nodes[e].type != CMARKUP_DOM_ELEM || !sel_match(&mx, sel, d, e)) {
      continue;
    }
    if (n == cap) {
      cap = cap ? cap * 2 : 16;
      int *o = realloc(*out, (size_t)cap * sizeof *o);
      if (o == NULL) {
        free(*out);
        *out = NULL;
        return -1;
      }
      *out = o;
    }
    (*out)[n++] = e;
  }
  return n;
}
