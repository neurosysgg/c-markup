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

/* p's children's nth and its nelems counted */
static void count(CTUI_WM_DOM *d, int p) {
  int nth = 0;
  for (int c = d->nodes[p].first; c >= 0; c = d->nodes[c].next) {
    if (d->nodes[c].type == CTUI_WM_DOM_ELEM) {
      d->nodes[c].nth = ++nth;
    }
  }
  d->nodes[p].nelems = nth;
}

static void counts(CTUI_WM_DOM *d) {
  for (int p = 0; p < d->nnodes; p++) {
    count(d, p);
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
  ctui_wm_dom_ears_free(d);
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
  d->free = -1;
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
  d->changed = 1;
  d->version++;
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
      size_t len;
      const char *t = ctui_wm_dom_chars(d, n, &len);
      text_add(b, t, len, &space, max);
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
  for (int i = ctui_wm_dom_next(d, 0, 0, 0); i >= 0;
       i = ctui_wm_dom_next(d, i, 0, 0)) {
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
      for (int i = ctui_wm_dom_next(d, 0, 0, 0); alone && i >= 0;
           i = ctui_wm_dom_next(d, i, 0, 0)) {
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
      /* (a detached one's top has no parent: its name alone) */
      int up = d->nodes[e].parent;
      ident(b, nm);
      if (up > 0 && d->nodes[up].nelems > 1) {
        ctui_wm_buf_printf(b, ":nth-child(%d)", d->nodes[e].nth);
      }
    }
  }
  ctui_wm_buf_add(b, "", 0);
}

const char *ctui_wm_dom_chars(const CTUI_WM_DOM *d, int node, size_t *n) {
  const CTUI_WM_DOM_NODE *x = &d->nodes[node];
  if (x->type != CTUI_WM_DOM_TEXT) {
    *n = 0;
    return "";
  }
  *n = x->len;
  return (x->own ? d->pool.s : d->src) + x->off;
}

void ctui_wm_dom_html(const CTUI_WM_DOM *d, int node, CTUI_WM_BUF *b) {
  int depth = 0;
  for (int n = node; n >= 0;) {
    const CTUI_WM_DOM_NODE *x = &d->nodes[n];
    if (x->type == CTUI_WM_DOM_TEXT) {
      size_t len;
      const char *t = ctui_wm_dom_chars(d, n, &len);
      ctui_wm_buf_add(b, t, len);
    } else if (x->type == CTUI_WM_DOM_ELEM) {
      ctui_wm_dom_tag(d, n, b);
    }
    if (x->first >= 0) {
      n = x->first;
      depth++;
      continue;
    }
    /* up past what's done, each element closed (a void one has no end
     * tag) */
    for (;;) {
      const CTUI_WM_DOM_NODE *y = &d->nodes[n];
      if (y->type == CTUI_WM_DOM_ELEM &&
          (y->first >= 0 || !in(name_of(d, n), voids))) {
        ctui_wm_buf_printf(b, "</%s>", name_of(d, n));
      }
      if (depth == 0) {
        n = -1;
        break;
      }
      if (y->next >= 0) {
        n = y->next;
        break;
      }
      n = y->parent;
      depth--;
    }
  }
  ctui_wm_buf_add(b, "", 0);
}

/* --- changing it --- */

static int alive(const CTUI_WM_DOM *d, int node) {
  return node >= 0 && node < d->nnodes &&
         d->nodes[node].type != CTUI_WM_DOM_FREE;
}

CTUI_WM_DOM_REF ctui_wm_dom_ref(const CTUI_WM_DOM *d, int node) {
  return (CTUI_WM_DOM_REF){.node = node,
                           .gen = alive(d, node) ? d->nodes[node].gen : 0};
}

int ctui_wm_dom_deref(const CTUI_WM_DOM *d, CTUI_WM_DOM_REF r) {
  return alive(d, r.node) && d->nodes[r.node].gen == r.gen ? r.node : -1;
}

int ctui_wm_dom_void(const CTUI_WM_DOM *d, int node) {
  return alive(d, node) && d->nodes[node].type == CTUI_WM_DOM_ELEM &&
         in(name_of(d, node), voids);
}

int ctui_wm_dom_attached(const CTUI_WM_DOM *d, int node) {
  if (!alive(d, node)) {
    return 0;
  }
  int n = node;
  for (int k = 0; n > 0 && k <= DOM_MAX_DEPTH; k++) {
    n = d->nodes[n].parent;
  }
  return n == 0;
}

/* a detached node of type: a free slot's, else a new one; -1 without
 * memory */
static int slot(CTUI_WM_DOM *d, int type) {
  int i = d->free;
  uint32_t gen = 0;
  if (i >= 0) {
    d->free = d->nodes[i].next;
    gen = d->nodes[i].gen;
  } else {
    if (d->nnodes == d->cap) {
      int cap = d->cap ? d->cap * 2 : 64;
      CTUI_WM_DOM_NODE *n = realloc(d->nodes, (size_t)cap * sizeof *n);
      if (n == NULL) {
        return -1;
      }
      d->nodes = n;
      d->cap = cap;
    }
    i = d->nnodes++;
  }
  d->nodes[i] = (CTUI_WM_DOM_NODE){.type = (uint8_t)type,
                                   .gen = gen,
                                   .parent = -1,
                                   .first = -1,
                                   .last = -1,
                                   .prev = -1,
                                   .next = -1};
  d->changed = 1;
  d->version++;
  return i;
}

int ctui_wm_dom_create(CTUI_WM_DOM *d, const char *name) {
  size_t k = strlen(name);
  if (k == 0 || k >= 64 || !isalpha((unsigned char)name[0])) {
    return -1;
  }
  char low[64];
  for (size_t i = 0; i <= k; i++) {
    if (name[i] && !name_char(name[i])) {
      return -1;
    }
    low[i] = (char)tolower((unsigned char)name[i]);
  }
  uint32_t nm = pool_put(d, low);
  int e = nm ? slot(d, CTUI_WM_DOM_ELEM) : -1;
  if (e >= 0) {
    d->nodes[e].name = nm;
    d->nodes[e].raw = (uint8_t)in(low, raws);
  }
  return e;
}

/* text as a raw element holds it (raw) or escaped -- & and < as entities
 * -- into d's pool: its offset, *n its length; 0 without memory */
static uint32_t text_put(CTUI_WM_DOM *d, const char *text, int raw,
                         uint32_t *n) {
  CTUI_WM_BUF t = {0};
  ctui_wm_buf_add(&t, "", 0);
  for (const char *c = text; *c; c++) {
    if (!raw && *c == '&') {
      ctui_wm_buf_add(&t, "&amp;", 5);
    } else if (!raw && *c == '<') {
      ctui_wm_buf_add(&t, "&lt;", 4);
    } else {
      ctui_wm_buf_add(&t, c, 1);
    }
  }
  uint32_t at = t.s && t.len < UINT32_MAX ? pool_put(d, t.s) : 0;
  *n = (uint32_t)t.len;
  free(t.s);
  return at;
}

/* a text node of text for a parent that is raw or not */
static int text_new(CTUI_WM_DOM *d, const char *text, int raw) {
  uint32_t n;
  uint32_t at = text_put(d, text, raw, &n);
  int t = at ? slot(d, CTUI_WM_DOM_TEXT) : -1;
  if (t >= 0) {
    d->nodes[t].own = 1;
    d->nodes[t].off = at;
    d->nodes[t].len = n;
  }
  return t;
}

int ctui_wm_dom_create_text(CTUI_WM_DOM *d, const char *text) {
  return text_new(d, text, 0);
}

/* how many levels node's subtree goes down below it */
static int height(const CTUI_WM_DOM *d, int node) {
  int most = 0, depth = 0;
  for (int n = node; n >= 0;) {
    if (d->nodes[n].first >= 0) {
      n = d->nodes[n].first;
      most = ++depth > most ? depth : most;
      continue;
    }
    while (n != node && d->nodes[n].next < 0) {
      n = d->nodes[n].parent;
      depth--;
    }
    n = n == node ? -1 : d->nodes[n].next;
  }
  return most;
}

int ctui_wm_dom_detach(CTUI_WM_DOM *d, int node) {
  if (!alive(d, node) || node == 0) {
    return -1;
  }
  CTUI_WM_DOM_NODE *x = &d->nodes[node];
  int p = x->parent;
  if (p < 0) {
    return 0;
  }
  if (x->prev >= 0) {
    d->nodes[x->prev].next = x->next;
  } else {
    d->nodes[p].first = x->next;
  }
  if (x->next >= 0) {
    d->nodes[x->next].prev = x->prev;
  } else {
    d->nodes[p].last = x->prev;
  }
  x->parent = x->prev = x->next = -1;
  if (x->type == CTUI_WM_DOM_ELEM) {
    count(d, p);
  }
  d->changed = 1;
  d->version++;
  return 0;
}

int ctui_wm_dom_insert(CTUI_WM_DOM *d, int node, int parent, int before) {
  if (!alive(d, node) || node == 0 || !alive(d, parent) ||
      d->nodes[parent].type == CTUI_WM_DOM_TEXT ||
      ctui_wm_dom_void(d, parent) ||
      (before >= 0 && (!alive(d, before) || d->nodes[before].parent != parent ||
                       before == node))) {
    return -1;
  }
  /* not into itself, nor deeper than a parse goes */
  int depth = 0;
  for (int a = parent; a >= 0; a = d->nodes[a].parent) {
    if (a == node || ++depth > DOM_MAX_DEPTH) {
      return -1;
    }
  }
  if (depth + height(d, node) >= DOM_MAX_DEPTH) {
    return -1;
  }
  ctui_wm_dom_detach(d, node);
  CTUI_WM_DOM_NODE *x = &d->nodes[node], *p = &d->nodes[parent];
  x->parent = parent;
  x->next = before;
  x->prev = before >= 0 ? d->nodes[before].prev : p->last;
  if (x->prev >= 0) {
    d->nodes[x->prev].next = node;
  } else {
    p->first = node;
  }
  if (before >= 0) {
    d->nodes[before].prev = node;
  } else {
    p->last = node;
  }
  if (x->type == CTUI_WM_DOM_ELEM) {
    count(d, parent);
  }
  d->changed = 1;
  d->version++;
  return 0;
}

int ctui_wm_dom_remove(CTUI_WM_DOM *d, int node) {
  if (ctui_wm_dom_detach(d, node) != 0) {
    return -1;
  }
  /* each node in it onto the free list, its generation on: leaves
   * first, each one its parent's first child by then */
  int n = node;
  for (;;) {
    while (d->nodes[n].first >= 0) {
      n = d->nodes[n].first;
    }
    int up = d->nodes[n].parent, next = d->nodes[n].next;
    CTUI_WM_DOM_NODE *x = &d->nodes[n];
    uint32_t gen = x->gen + 1;
    *x = (CTUI_WM_DOM_NODE){.type = CTUI_WM_DOM_FREE,
                            .gen = gen,
                            .parent = -1,
                            .first = -1,
                            .last = -1,
                            .prev = -1,
                            .next = d->free};
    d->free = n;
    if (d->target == n) {
      d->target = 0;
    }
    if (n == node) {
      break;
    }
    d->nodes[up].first = next;
    n = next >= 0 ? next : up;
  }
  return 0;
}

int ctui_wm_dom_set_text(CTUI_WM_DOM *d, int node, const char *text) {
  if (!alive(d, node) || d->nodes[node].type == CTUI_WM_DOM_DOC) {
    return -1;
  }
  CTUI_WM_DOM_NODE *x = &d->nodes[node];
  if (x->type == CTUI_WM_DOM_TEXT) {
    int p = x->parent;
    uint32_t n;
    uint32_t at = text_put(d, text, p >= 0 && d->nodes[p].raw, &n);
    if (!at && *text) {
      return -1;
    }
    x = &d->nodes[node];
    x->own = 1;
    x->off = at;
    x->len = n;
    d->changed = 1;
    d->version++;
    return 0;
  }
  if (ctui_wm_dom_void(d, node)) {
    return -1;
  }
  int t = *text ? text_new(d, text, x->raw) : -1;
  if (*text && t < 0) {
    return -1;
  }
  while (d->nodes[node].first >= 0) {
    ctui_wm_dom_remove(d, d->nodes[node].first);
  }
  d->changed = 1;
  d->version++;
  return t >= 0 ? ctui_wm_dom_insert(d, t, node, -1) : 0;
}

void ctui_wm_dom_text_content(const CTUI_WM_DOM *d, int node, CTUI_WM_BUF *b) {
  ctui_wm_buf_add(b, "", 0);
  for (int n = node; n >= 0; n = ctui_wm_dom_next(d, n, node, 0)) {
    if (d->nodes[n].type != CTUI_WM_DOM_TEXT) {
      if (n == node && d->nodes[n].first < 0) {
        break;
      }
      continue;
    }
    size_t len;
    const char *t = ctui_wm_dom_chars(d, n, &len);
    int raw = d->nodes[n].parent >= 0 && d->nodes[d->nodes[n].parent].raw;
    for (size_t i = 0; i < len;) {
      char ent[8];
      size_t k =
          !raw && t[i] == '&' ? ctui_wm_markup_entity(t + i, len - i, ent) : 0;
      if (k) {
        ctui_wm_buf_add(b, ent, strlen(ent));
        i += k;
      } else {
        ctui_wm_buf_add(b, t + i, 1);
        i++;
      }
    }
    if (n == node) {
      break;
    }
  }
}

/* node of from, its copy's children below it too (depth: how deep the
 * copy is) */
static int import_at(CTUI_WM_DOM *d, const CTUI_WM_DOM *from, int node,
                     int depth) {
  const CTUI_WM_DOM_NODE *x = &from->nodes[node];
  int c = -1;
  if (x->type == CTUI_WM_DOM_TEXT) {
    size_t len;
    const char *t = ctui_wm_dom_chars(from, node, &len);
    uint32_t at = 0;
    if (len < UINT32_MAX && d->pool.len < UINT32_MAX - len - 2) {
      at = (uint32_t)d->pool.len;
      ctui_wm_buf_add(&d->pool, t, len);
      ctui_wm_buf_add(&d->pool, "", 1);
    }
    c = d->pool.s && (at || !len) ? slot(d, CTUI_WM_DOM_TEXT) : -1;
    if (c >= 0) {
      d->nodes[c].own = 1;
      d->nodes[c].off = at;
      d->nodes[c].len = (uint32_t)len;
    }
    return c;
  }
  if (x->type != CTUI_WM_DOM_ELEM || depth >= DOM_MAX_DEPTH) {
    return -1;
  }
  c = ctui_wm_dom_create(d, name_of(from, node));
  if (c < 0) {
    return -1;
  }
  d->nodes[c].raw = x->raw;
  for (uint32_t a = x->attr; a < x->attr + x->nattr; a++) {
    if (ctui_wm_dom_set_attr(d, c, from->pool.s + from->attrs[a].name,
                             from->pool.s + from->attrs[a].value) != 0) {
      return c;
    }
  }
  for (int k = x->first; k >= 0; k = from->nodes[k].next) {
    int kc = import_at(d, from, k, depth + 1);
    if (kc >= 0 && ctui_wm_dom_insert(d, kc, c, -1) != 0) {
      ctui_wm_dom_remove(d, kc);
    }
  }
  return c;
}

int ctui_wm_dom_import(CTUI_WM_DOM *d, const CTUI_WM_DOM *from, int node) {
  if (node <= 0 || node >= from->nnodes) {
    return -1;
  }
  return import_at(d, from, node, 0);
}
