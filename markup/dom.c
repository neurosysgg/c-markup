/* strncasecmp is POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/dom.h"
#include "markup/markup_internal.h"

#include "ctui.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* deeper than this, an element's content goes to the open one at the
 * limit: fuzzed input can't nest without bound (walks recurse on it) */
#define DOM_MAX_DEPTH 256

typedef struct {
  CTUI_WM_DOM *d;
  int stack[DOM_MAX_DEPTH];
  int depth;   /* stack[0] = the document */
  int foreign; /* open svg/math */
  int failed;
} B;

static int in(const char *name, const char *const *list) {
  for (; *list; list++) {
    if (!strcmp(name, *list)) {
      return 1;
    }
  }
  return 0;
}

static const char *const voids[] = {
    "area",   "base",  "br",       "col",     "embed",  "hr",    "img",
    "input",  "link",  "meta",     "param",   "source", "track", "wbr",
    "keygen", "frame", "basefont", "bgsound", NULL};
/* their content is text up to their end tag */
static const char *const raws[] = {
    "script",  "style",    "textarea", "title",     "xmp", "iframe",
    "noembed", "noframes", "template", "plaintext", NULL};
/* a start tag of these ends an open <p> */
static const char *const p_closers[] = {
    "address", "article", "aside",   "blockquote", "center",   "details",
    "dialog",  "dir",     "div",     "dl",         "fieldset", "figcaption",
    "figure",  "footer",  "form",    "h1",         "h2",       "h3",
    "h4",      "h5",      "h6",      "header",     "hgroup",   "hr",
    "listing", "main",    "menu",    "nav",        "ol",       "p",
    "pre",     "section", "summary", "table",      "ul",       "li",
    "dd",      "dt",      "xmp",     "plaintext",  NULL};
/* an end tag (or an implied one) looks no further out than these */
static const char *const scopes[] = {"table",  "td",       "th",      "caption",
                                     "html",   "template", "marquee", "object",
                                     "applet", "button",   NULL};
static const char *const table_parts[] = {
    "table", "tbody", "thead", "tfoot", "tr", "td", "th", "caption", NULL};

static const char *name_of(const CTUI_WM_DOM *d, int node) {
  return d->pool.s + d->nodes[node].name;
}

static uint32_t pool_add(B *b, const char *s, size_t n) {
  CTUI_WM_BUF *p = &b->d->pool;
  size_t at = p->len;
  ctui_wm_buf_add(p, s, n);
  ctui_wm_buf_add(p, "", 1);
  if (p->s == NULL || at > UINT32_MAX - n - 2) {
    b->failed = 1;
    return 0;
  }
  return (uint32_t)at;
}

static int node_new(B *b, int type, size_t off) {
  CTUI_WM_DOM *d = b->d;
  if (d->nnodes == d->cap) {
    int cap = d->cap ? d->cap * 2 : 64;
    CTUI_WM_DOM_NODE *n = realloc(d->nodes, (size_t)cap * sizeof *n);
    if (n == NULL) {
      b->failed = 1;
      return -1;
    }
    d->nodes = n;
    d->cap = cap;
  }
  int i = d->nnodes++;
  int parent = b->stack[b->depth - 1];
  CTUI_WM_DOM_NODE *p = &d->nodes[parent];
  d->nodes[i] = (CTUI_WM_DOM_NODE){.type = (uint8_t)type,
                                   .parent = parent,
                                   .first = -1,
                                   .last = -1,
                                   .prev = p->last,
                                   .next = -1,
                                   .off = (uint32_t)off};
  if (p->last >= 0) {
    d->nodes[p->last].next = i;
  } else {
    p->first = i;
  }
  p->last = i;
  return i;
}

/* the open elements down to stack depth k closed: k's own ending at end
 * (after its end tag), the ones inside it at at (where that tag starts) */
static void pop_to(B *b, int k, size_t at, size_t end) {
  while (b->depth > k) {
    int e = b->stack[--b->depth];
    CTUI_WM_DOM_NODE *n = &b->d->nodes[e];
    n->len = (uint32_t)((b->depth == k ? end : at) - n->off);
    const char *nm = name_of(b->d, e);
    if (b->foreign > 0 && (!strcmp(nm, "svg") || !strcmp(nm, "math"))) {
      b->foreign--;
    }
  }
}

/* the depth of the nearest open element named name, looking no further
 * than an element in stop (nor a scope element, when scope); 0 = none */
static int find_open(B *b, const char *name, const char *const *stop,
                     int scope) {
  for (int k = b->depth - 1; k > 0; k--) {
    const char *nm = name_of(b->d, b->stack[k]);
    if (!strcmp(nm, name)) {
      return k;
    }
    if ((stop && in(nm, stop)) || (scope && in(nm, scopes))) {
      return 0;
    }
  }
  return 0;
}

static void close_named(B *b, const char *name, const char *const *stop,
                        int scope, size_t at) {
  int k = find_open(b, name, stop, scope);
  if (k) {
    pop_to(b, k, at, at);
  }
}

/* what a start tag closes first: the end tags people leave out */
static void implied(B *b, const char *nm, size_t at) {
  static const char *const in_list[] = {"ul", "ol", "menu", "table", NULL};
  static const char *const in_dl[] = {"dl", "table", NULL};
  static const char *const in_row[] = {"tr", "table", NULL};
  static const char *const in_table[] = {"table", NULL};
  static const char *const in_select[] = {"select", "table", NULL};
  if (in(nm, p_closers)) {
    close_named(b, "p", NULL, 1, at);
  }
  if (!strcmp(nm, "li")) {
    close_named(b, "li", in_list, 1, at);
  } else if (!strcmp(nm, "dt") || !strcmp(nm, "dd")) {
    close_named(b, "dt", in_dl, 1, at);
    close_named(b, "dd", in_dl, 1, at);
  } else if (!strcmp(nm, "td") || !strcmp(nm, "th")) {
    close_named(b, "td", in_row, 0, at);
    close_named(b, "th", in_row, 0, at);
  } else if (!strcmp(nm, "tr")) {
    close_named(b, "tr", in_table, 0, at);
  } else if (!strcmp(nm, "tbody") || !strcmp(nm, "thead") ||
             !strcmp(nm, "tfoot")) {
    close_named(b, "tbody", in_table, 0, at);
    close_named(b, "thead", in_table, 0, at);
    close_named(b, "tfoot", in_table, 0, at);
  } else if (!strcmp(nm, "option") || !strcmp(nm, "optgroup")) {
    close_named(b, "option", in_select, 0, at);
    if (!strcmp(nm, "optgroup")) {
      close_named(b, "optgroup", in_select, 0, at);
    }
  } else if (nm[0] == 'h' && nm[1] >= '1' && nm[1] <= '6' && !nm[2]) {
    const char *cur = name_of(b->d, b->stack[b->depth - 1]);
    if (cur[0] == 'h' && cur[1] >= '1' && cur[1] <= '6' && !cur[2]) {
      pop_to(b, b->depth - 1, at, at);
    }
  } else if (!strcmp(nm, "a")) {
    close_named(b, "a", NULL, 1, at);
  }
}

static int is_ws(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static void add_attr(B *b, int e, const char *s, size_t an, size_t alen,
                     size_t v, size_t vlen) {
  CTUI_WM_DOM *d = b->d;
  if (d->nattrs == d->acap) {
    int cap = d->acap ? d->acap * 2 : 64;
    CTUI_WM_DOM_ATTR *a = realloc(d->attrs, (size_t)cap * sizeof *a);
    if (a == NULL) {
      b->failed = 1;
      return;
    }
    d->attrs = a;
    d->acap = cap;
  }
  char name[64];
  if (alen >= sizeof name) {
    alen = sizeof name - 1;
  }
  for (size_t i = 0; i < alen; i++) {
    name[i] = (char)tolower((unsigned char)s[an + i]);
  }
  CTUI_WM_DOM_ATTR *a = &d->attrs[d->nattrs];
  a->name = pool_add(b, name, alen);
  a->raw = (uint32_t)v;
  a->raw_len = (uint32_t)vlen;
  CTUI_WM_BUF dec = {0};
  ctui_wm_buf_add(&dec, "", 0);
  for (size_t i = v; i < v + vlen;) {
    char ent[8];
    size_t k =
        s[i] == '&' ? ctui_wm_markup_entity(s + i, v + vlen - i, ent) : 0;
    if (k) {
      ctui_wm_buf_add(&dec, ent, strlen(ent));
      i += k;
    } else {
      ctui_wm_buf_add(&dec, s + i, 1);
      i++;
    }
  }
  a->value = pool_add(b, dec.s ? dec.s : "", dec.len);
  free(dec.s);
  if (d->nodes[e].nattr == 0) {
    d->nodes[e].attr = (uint32_t)d->nattrs;
  }
  d->nodes[e].nattr++;
  d->nattrs++;
}

/* a start tag's attributes from i (after its name) into element e, up to
 * its '>': the offset after it, 0 if the tag never ends (then it's text) */
static size_t attrs(B *b, int e, const char *s, size_t n, size_t i, int *self) {
  *self = 0;
  while (i < n) {
    while (i < n && is_ws(s[i])) {
      i++;
    }
    if (i < n && s[i] == '>') {
      return i + 1;
    }
    if (i + 1 < n && s[i] == '/' && s[i + 1] == '>') {
      *self = 1;
      return i + 2;
    }
    size_t an = i;
    while (i < n && s[i] != '=' && s[i] != '>' && !is_ws(s[i]) &&
           !(s[i] == '/' && (i == an || (i + 1 < n && s[i + 1] == '>')))) {
      i++;
    }
    if (i == an) {
      i++; /* a stray '/' or '=' */
      continue;
    }
    size_t alen = i - an;
    while (i < n && is_ws(s[i])) {
      i++;
    }
    size_t v = i, vlen = 0;
    if (i < n && s[i] == '=') {
      i++;
      while (i < n && is_ws(s[i])) {
        i++;
      }
      if (i < n && (s[i] == '"' || s[i] == '\'')) {
        char q = s[i++];
        v = i;
        while (i < n && s[i] != q) {
          i++;
        }
        if (i >= n) {
          return 0;
        }
        vlen = i - v;
        i++;
      } else {
        v = i;
        while (i < n && !is_ws(s[i]) && s[i] != '>') {
          i++;
        }
        vlen = i - v;
      }
    }
    if (e >= 0 && b->d->nodes[e].nattr < 256) {
      add_attr(b, e, s, an, alen, v, vlen);
    }
  }
  return 0;
}

static int name_char(char c) {
  return isalnum((unsigned char)c) || c == '-' || c == ':' || c == '_' ||
         c == '.' || (unsigned char)c >= 0x80;
}

/* where raw text for name ends from i: the start of its "</name" */
static size_t raw_end(const char *s, size_t n, size_t i, const char *name) {
  size_t k = strlen(name);
  if (!strcmp(name, "plaintext")) {
    return n;
  }
  for (; i < n; i++) {
    if (s[i] == '<' && i + 2 + k <= n && s[i + 1] == '/' &&
        strncasecmp(s + i + 2, name, k) == 0 &&
        (i + 2 + k == n || is_ws(s[i + 2 + k]) || s[i + 2 + k] == '>' ||
         s[i + 2 + k] == '/')) {
      return i;
    }
  }
  return n;
}

/* a tag at s[i] ('<'): the offset after it, 0 if it's no tag (text) */
static size_t tag(B *b, const char *s, size_t n, size_t i) {
  if (i + 3 < n && !memcmp(s + i, "<!--", 4)) {
    const char *e = NULL;
    for (size_t k = i + 4; k + 2 < n && !e; k++) {
      if (!memcmp(s + k, "-->", 3)) {
        e = s + k;
      }
    }
    return e ? (size_t)(e - s) + 3 : n;
  }
  if (i + 1 < n && (s[i + 1] == '!' || s[i + 1] == '?')) {
    const char *e = memchr(s + i, '>', n - i);
    return e ? (size_t)(e - s) + 1 : n;
  }
  int close = i + 1 < n && s[i + 1] == '/';
  size_t at = i + 1 + (size_t)close;
  if (at >= n || !isalpha((unsigned char)s[at])) {
    return 0;
  }
  char name[64];
  size_t k = 0;
  for (; at < n && name_char(s[at]); at++) {
    if (k + 1 < sizeof name) {
      name[k++] = (char)tolower((unsigned char)s[at]);
    }
  }
  name[k] = '\0';
  if (at < n && !is_ws(s[at]) && s[at] != '/' && s[at] != '>') {
    return 0;
  }
  if (close) {
    const char *e = memchr(s + at, '>', n - at);
    if (e == NULL) {
      return 0;
    }
    size_t end = (size_t)(e - s) + 1;
    if (!strcmp(name, "body") || !strcmp(name, "html")) {
      return end;
    }
    /* as browsers do: a stray </p> is an empty paragraph, </br> a break */
    if ((!strcmp(name, "p") && !find_open(b, "p", NULL, 1)) ||
        !strcmp(name, "br")) {
      int e = node_new(b, CTUI_WM_DOM_ELEM, i);
      if (e >= 0) {
        b->d->nodes[e].name = pool_add(b, name, k);
        b->d->nodes[e].len = (uint32_t)(end - i);
      }
      return end;
    }
    /* a table's parts only close inside their table ("</td>" not an
     * outer one's), anything else not past a table cell or the like */
    static const char *const tab[] = {"table", NULL};
    int tp = in(name, table_parts);
    int k2 = find_open(b, name, tp && strcmp(name, "table") ? tab : NULL, !tp);
    if (k2) {
      pop_to(b, k2, i, end);
    }
    return end;
  }
  implied(b, name, i);
  int e = node_new(b, CTUI_WM_DOM_ELEM, i);
  if (e < 0) {
    return n;
  }
  b->d->nodes[e].name = pool_add(b, name, k);
  int self;
  size_t end = attrs(b, e, s, n, at, &self);
  if (end == 0) {
    /* a tag that never ends: text after all, the element undone */
    CTUI_WM_DOM *d = b->d;
    CTUI_WM_DOM_NODE *p = &d->nodes[d->nodes[e].parent];
    d->nattrs -= (int)d->nodes[e].nattr;
    p->last = d->nodes[e].prev;
    if (p->last >= 0) {
      d->nodes[p->last].next = -1;
    } else {
      p->first = -1;
    }
    d->nnodes--;
    return 0;
  }
  CTUI_WM_DOM_NODE *node = &b->d->nodes[e];
  int foreign_root = !strcmp(name, "svg") || !strcmp(name, "math");
  if (in(name, voids) || (self && (b->foreign || foreign_root))) {
    node->len = (uint32_t)(end - i);
    return end;
  }
  /* svg's <title> is an element like any other */
  if (in(name, raws) &&
      (!b->foreign || !strcmp(name, "script") || !strcmp(name, "style"))) {
    size_t stop = raw_end(s, n, end, name);
    node->raw = 1;
    if (stop > end && b->depth < DOM_MAX_DEPTH) {
      b->stack[b->depth++] = e;
      node_new(b, CTUI_WM_DOM_TEXT, end);
      int t = b->d->nodes[e].last;
      if (t >= 0) {
        b->d->nodes[t].len = (uint32_t)(stop - end);
      }
      b->depth--;
    }
    const char *gt = stop < n ? memchr(s + stop, '>', n - stop) : NULL;
    size_t after = gt ? (size_t)(gt - s) + 1 : n;
    b->d->nodes[e].len = (uint32_t)(after - i);
    return after;
  }
  if (b->depth < DOM_MAX_DEPTH) {
    b->stack[b->depth++] = e;
    b->foreign += foreign_root;
  } else {
    node->len = (uint32_t)(end - i);
  }
  return end;
}

static void counts(CTUI_WM_DOM *d) {
  for (int p = 0; p < d->nnodes; p++) {
    int nth = 0;
    for (int c = d->nodes[p].first; c >= 0; c = d->nodes[c].next) {
      if (d->nodes[c].type == CTUI_WM_DOM_ELEM) {
        d->nodes[c].nth = ++nth;
      }
    }
    d->nodes[p].nelems = nth;
  }
}

void ctui_wm_dom_free(CTUI_WM_DOM *d) {
  if (d == NULL) {
    return;
  }
  free(d->src);
  free(d->nodes);
  free(d->attrs);
  free(d->pool.s);
  free(d);
}

CTUI_WM_DOM *ctui_wm_dom_parse(const char *s, size_t n) {
  CTUI_WM_DOM *d = calloc(1, sizeof *d);
  if (d == NULL || n > UINT32_MAX - 1 || (d->src = malloc(n + 1)) == NULL) {
    free(d);
    return NULL;
  }
  memcpy(d->src, s, n);
  d->src[n] = '\0';
  d->len = n;
  s = d->src;
  B b = {.d = d};
  pool_add(&b, "", 0);
  b.depth = 1;
  b.stack[0] = 0;
  d->nodes = calloc(64, sizeof *d->nodes);
  if (d->nodes == NULL) {
    ctui_wm_dom_free(d);
    return NULL;
  }
  d->cap = 64;
  d->nnodes = 1;
  d->nodes[0] = (CTUI_WM_DOM_NODE){.type = CTUI_WM_DOM_DOC,
                                   .parent = -1,
                                   .first = -1,
                                   .last = -1,
                                   .prev = -1,
                                   .next = -1,
                                   .len = (uint32_t)n};
  size_t i = 0;
  while (i < n && !b.failed) {
    if (s[i] == '<') {
      size_t end = tag(&b, s, n, i);
      if (end) {
        i = end;
        continue;
      }
    }
    size_t e = i + 1;
    while (e < n && s[e] != '<') {
      e++;
    }
    /* text that goes on from a text node just before joins it */
    int cur = b.stack[b.depth - 1];
    int last = d->nodes[cur].last;
    if (last >= 0 && d->nodes[last].type == CTUI_WM_DOM_TEXT &&
        d->nodes[last].off + d->nodes[last].len == i) {
      d->nodes[last].len += (uint32_t)(e - i);
    } else {
      int t = node_new(&b, CTUI_WM_DOM_TEXT, i);
      if (t >= 0) {
        d->nodes[t].len = (uint32_t)(e - i);
      }
    }
    i = e;
  }
  pop_to(&b, 1, n, n);
  if (b.failed) {
    ctui_wm_dom_free(d);
    return NULL;
  }
  counts(d);
  ctui_logf(E_DBG,
            "[CTUI_WM:MARKUP] - dom: %zu bytes, %d nodes, %d attributes @ "
            "tick %d\n",
            n, d->nnodes, d->nattrs, ctui_tick_advance());
  return d;
}

/* --- reading it --- */

const char *ctui_wm_dom_name(const CTUI_WM_DOM *d, int node) {
  return d->nodes[node].type == CTUI_WM_DOM_ELEM ? name_of(d, node) : "";
}

const char *ctui_wm_dom_attr(const CTUI_WM_DOM *d, int node, const char *name) {
  const CTUI_WM_DOM_NODE *n = &d->nodes[node];
  for (uint32_t a = n->attr; a < n->attr + n->nattr; a++) {
    if (!strcmp(d->pool.s + d->attrs[a].name, name)) {
      return d->pool.s + d->attrs[a].value;
    }
  }
  return NULL;
}

/* s in d's pool: its offset, 0 (the empty string's) without memory */
static uint32_t pool_put(CTUI_WM_DOM *d, const char *s) {
  size_t at = d->pool.len, n = strlen(s);
  if (at > UINT32_MAX - n - 2) {
    return 0;
  }
  ctui_wm_buf_add(&d->pool, s, n);
  ctui_wm_buf_add(&d->pool, "", 1);
  return d->pool.s ? (uint32_t)at : 0;
}

int ctui_wm_dom_set_attr(CTUI_WM_DOM *d, int node, const char *name,
                         const char *value) {
  CTUI_WM_DOM_NODE *n = &d->nodes[node];
  if (n->type != CTUI_WM_DOM_ELEM) {
    return -1;
  }
  for (uint32_t a = n->attr; a < n->attr + n->nattr; a++) {
    if (strcmp(d->pool.s + d->attrs[a].name, name)) {
      continue;
    }
    if (!value) {
      /* the ones after it in the element's moved up */
      memmove(&d->attrs[a], &d->attrs[a + 1],
              (n->attr + n->nattr - a - 1) * sizeof *d->attrs);
      n->nattr--;
      return 0;
    }
    uint32_t v = pool_put(d, value);
    if (!v && *value) {
      return -1;
    }
    d->attrs[a].value = v;
    d->attrs[a].raw = d->attrs[a].raw_len = 0;
    return 0;
  }
  if (!value) {
    return 0;
  }
  /* a new one: the element's attributes moved to the end, it after them */
  int need = d->nattrs + (int)n->nattr + 1;
  if (need > d->acap) {
    int cap = d->acap ? d->acap : 64;
    while (cap < need) {
      cap *= 2;
    }
    CTUI_WM_DOM_ATTR *x = realloc(d->attrs, (size_t)cap * sizeof *x);
    if (!x) {
      return -1;
    }
    d->attrs = x;
    d->acap = cap;
  }
  uint32_t nm = pool_put(d, name), v = pool_put(d, value);
  if (!nm || (!v && *value)) {
    return -1;
  }
  if (n->nattr && n->attr + n->nattr != (uint32_t)d->nattrs) {
    memcpy(&d->attrs[d->nattrs], &d->attrs[n->attr],
           n->nattr * sizeof *d->attrs);
    n->attr = (uint32_t)d->nattrs;
    d->nattrs += (int)n->nattr;
  } else if (!n->nattr) {
    n->attr = (uint32_t)d->nattrs;
  }
  d->attrs[d->nattrs++] = (CTUI_WM_DOM_ATTR){.name = nm, .value = v};
  n->nattr++;
  return 0;
}

int ctui_wm_dom_has_class(const CTUI_WM_DOM *d, int node, const char *word) {
  const char *c = ctui_wm_dom_attr(d, node, "class");
  size_t wl = strlen(word);
  if (c == NULL || wl == 0) {
    return 0;
  }
  while (*c) {
    while (is_ws(*c)) {
      c++;
    }
    const char *e = c;
    while (*e && !is_ws(*e)) {
      e++;
    }
    if ((size_t)(e - c) == wl && !memcmp(c, word, wl)) {
      return 1;
    }
    c = e;
  }
  return 0;
}

int ctui_wm_dom_next(const CTUI_WM_DOM *d, int node, int root, int skip) {
  if (!skip && d->nodes[node].first >= 0) {
    return d->nodes[node].first;
  }
  for (int n = node; n >= 0 && n != root; n = d->nodes[n].parent) {
    if (d->nodes[n].next >= 0) {
      return d->nodes[n].next;
    }
  }
  return -1;
}

int ctui_wm_dom_parent_elem(const CTUI_WM_DOM *d, int node) {
  int p = d->nodes[node].parent;
  return p >= 0 && d->nodes[p].type == CTUI_WM_DOM_ELEM ? p : -1;
}

int ctui_wm_dom_prev_elem(const CTUI_WM_DOM *d, int node) {
  for (int n = d->nodes[node].prev; n >= 0; n = d->nodes[n].prev) {
    if (d->nodes[n].type == CTUI_WM_DOM_ELEM) {
      return n;
    }
  }
  return -1;
}

int ctui_wm_dom_next_elem(const CTUI_WM_DOM *d, int node) {
  for (int n = d->nodes[node].next; n >= 0; n = d->nodes[n].next) {
    if (d->nodes[n].type == CTUI_WM_DOM_ELEM) {
      return n;
    }
  }
  return -1;
}

/* s[0..n) decoded, blanks collapsed, onto b (*space: b ends in one) */
static void text_add(CTUI_WM_BUF *b, const char *s, size_t n, int *space,
                     size_t max) {
  for (size_t i = 0; i < n && (!max || b->len < max);) {
    if (is_ws(s[i])) {
      if (!*space) {
        ctui_wm_buf_add(b, " ", 1);
        *space = 1;
      }
      i++;
      continue;
    }
    char ent[8];
    size_t k = s[i] == '&' ? ctui_wm_markup_entity(s + i, n - i, ent) : 0;
    if (k) {
      ctui_wm_buf_add(b, ent, strlen(ent));
      i += k;
    } else {
      ctui_wm_buf_add(b, s + i, 1);
      i++;
    }
    *space = 0;
  }
}

void ctui_wm_dom_text(const CTUI_WM_DOM *d, int node, CTUI_WM_BUF *b,
                      size_t max) {
  size_t start = b->len;
  int space = 1;
  if (max) {
    max += start;
  }
  for (int n = node; n >= 0 && (!max || b->len < max);) {
    const CTUI_WM_DOM_NODE *x = &d->nodes[n];
    /* a script's or a style's inside isn't text, unless asked for */
    const char *nm = ctui_wm_dom_name(d, n);
    int skip = n != node && x->raw &&
               (!strcmp(nm, "script") || !strcmp(nm, "style") ||
                !strcmp(nm, "template"));
    if (x->type == CTUI_WM_DOM_TEXT) {
      text_add(b, d->src + x->off, x->len, &space, max);
    }
    if (n == node && x->first < 0) {
      break;
    }
    n = ctui_wm_dom_next(d, n, node, skip);
  }
  if (b->len > start && b->s[b->len - 1] == ' ') {
    b->s[--b->len] = '\0';
  }
  if (max && b->len > max) {
    b->len = max;
    b->s[max] = '\0';
  }
  ctui_wm_buf_add(b, "", 0);
}

void ctui_wm_dom_tag(const CTUI_WM_DOM *d, int node, CTUI_WM_BUF *b) {
  const CTUI_WM_DOM_NODE *n = &d->nodes[node];
  ctui_wm_buf_printf(b, "<%s", ctui_wm_dom_name(d, node));
  for (uint32_t a = n->attr; a < n->attr + n->nattr; a++) {
    const char *v = d->pool.s + d->attrs[a].value;
    ctui_wm_buf_printf(b, " %s", d->pool.s + d->attrs[a].name);
    if (d->attrs[a].raw_len || *v) {
      ctui_wm_buf_add(b, "=\"", 2);
      for (; *v; v++) {
        if (*v == '"') {
          ctui_wm_buf_add(b, "&quot;", 6);
        } else {
          ctui_wm_buf_add(b, is_ws(*v) ? " " : v, 1);
        }
      }
      ctui_wm_buf_add(b, "\"", 1);
    }
  }
  ctui_wm_buf_add(b, ">", 1);
}

/* 1 if no other element has id */
static int id_unique(const CTUI_WM_DOM *d, int node, const char *id) {
  for (int i = 1; i < d->nnodes; i++) {
    if (i != node && d->nodes[i].type == CTUI_WM_DOM_ELEM) {
      const char *x = ctui_wm_dom_attr(d, i, "id");
      if (x && !strcmp(x, id)) {
        return 0;
      }
    }
  }
  return 1;
}

/* an id a selector can name as #id: an identifier, no escapes needed */
static int plain_id(const char *id) {
  if (!id[0] || isdigit((unsigned char)id[0]) ||
      (id[0] == '-' && (isdigit((unsigned char)id[1]) || !id[1]))) {
    return 0;
  }
  for (const char *c = id; *c; c++) {
    if (!isalnum((unsigned char)*c) && *c != '-' && *c != '_' &&
        (unsigned char)*c < 0x80) {
      return 0;
    }
  }
  return 1;
}

/* a name as a CSS identifier: what isn't a name character escaped
 * ("p:x" -> "p\\:x"), a leading digit as its code point */
static void ident(CTUI_WM_BUF *b, const char *s) {
  for (const char *c = s; *c; c++) {
    unsigned char u = (unsigned char)*c;
    if (c == s && isdigit(u)) {
      ctui_wm_buf_printf(b, "\\%x ", u);
    } else if (isalnum(u) || u == '-' || u == '_' || u >= 0x80) {
      ctui_wm_buf_add(b, c, 1);
    } else {
      ctui_wm_buf_printf(b, "\\%c", *c);
    }
  }
}

void ctui_wm_dom_path(const CTUI_WM_DOM *d, int node, CTUI_WM_BUF *b) {
  int steps[DOM_MAX_DEPTH + 1];
  int n = 0;
  int top = -1;
  for (int e = node; e > 0 && n <= DOM_MAX_DEPTH; e = d->nodes[e].parent) {
    if (d->nodes[e].type != CTUI_WM_DOM_ELEM) {
      continue;
    }
    const char *id = ctui_wm_dom_attr(d, e, "id");
    if (id && plain_id(id) && id_unique(d, e, id)) {
      top = e;
      break;
    }
    steps[n++] = e;
  }
  if (top >= 0) {
    ctui_wm_buf_printf(b, "#%s", ctui_wm_dom_attr(d, top, "id"));
  }
  for (int k = n - 1; k >= 0; k--) {
    int e = steps[k];
    if (b->len) {
      ctui_wm_buf_add(b, " > ", 3);
    }
    const char *nm = ctui_wm_dom_name(d, e);
    if (d->nodes[e].parent == 0) {
      /* the top: only one of its name, or said to be at the top */
      int alone = d->nodes[0].nelems == 1;
      for (int i = 1; alone && i < d->nnodes; i++) {
        alone = i == e || d->nodes[i].type != CTUI_WM_DOM_ELEM ||
                strcmp(ctui_wm_dom_name(d, i), nm);
      }
      ident(b, nm);
      if (!alone) {
        ctui_wm_buf_add(b, ":root", 5);
      }
      if (!alone && d->nodes[0].nelems > 1) {
        ctui_wm_buf_printf(b, ":nth-child(%d)", d->nodes[e].nth);
      }
    } else {
      ident(b, nm);
      if (d->nodes[d->nodes[e].parent].nelems > 1) {
        ctui_wm_buf_printf(b, ":nth-child(%d)", d->nodes[e].nth);
      }
    }
  }
  ctui_wm_buf_add(b, "", 0);
}
