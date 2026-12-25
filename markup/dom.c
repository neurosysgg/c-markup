/* strncasecmp is POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/dom.h"
#include "markup/log.h"
#include "markup/markup_internal.h"

#include "json/buf.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* deeper than this, an element's content goes to the open one at the
 * limit: fuzzed input can't nest without bound (walks recurse on it) */
#define DOM_MAX_DEPTH 256

typedef struct {
  CMARKUP_DOM *d;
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

static const char *name_of(const CMARKUP_DOM *dom, int node) {
  return dom->pool.s + dom->nodes[node].name;
}

static uint32_t pool_add(B *builder, const char *text, size_t len) {
  CTUI_BUF *pool = &builder->d->pool;
  size_t at = pool->len;

  ctui_buf_add(pool, text, len);
  ctui_buf_add(pool, "", 1);

  if (pool->s == NULL || at > UINT32_MAX - len - 2) {
    builder->failed = 1;
    return 0;
  }

  return (uint32_t)at;
}

static int node_new(B *builder, int type, size_t offset) {
  CMARKUP_DOM *dom = builder->d;
  if (dom->nnodes == dom->cap) {
    int cap = dom->cap ? dom->cap * 2 : 64;
    CMARKUP_DOM_NODE *grown = realloc(dom->nodes, (size_t)cap * sizeof *grown);

    if (grown == NULL) {
      builder->failed = 1;
      return -1;
    }

    dom->nodes = grown;
    dom->cap = cap;
  }

  int i = dom->nnodes++;
  int parent = builder->stack[builder->depth - 1];
  CMARKUP_DOM_NODE *parent_record = &dom->nodes[parent];

  dom->nodes[i] = (CMARKUP_DOM_NODE){.type = (uint8_t)type,
                                     .parent = parent,
                                     .first = -1,
                                     .last = -1,
                                     .prev = parent_record->last,
                                     .next = -1,
                                     .off = (uint32_t)offset};
  if (parent_record->last >= 0) {
    dom->nodes[parent_record->last].next = i;
  }

  else {
    parent_record->first = i;
  }

  parent_record->last = i;
  return i;
}

/* the open elements down to depth closed: that one's own ending at end
 * (after its end tag), the ones inside it at at (where that tag starts) */
static void pop_to(B *builder, int depth, size_t at, size_t end) {
  while (builder->depth > depth) {
    int elem = builder->stack[--builder->depth];
    CMARKUP_DOM_NODE *record = &builder->d->nodes[elem];
    record->len =
        (uint32_t)((builder->depth == depth ? end : at) - record->off);
    const char *name = name_of(builder->d, elem);

    if (builder->foreign > 0 &&
        (!strcmp(name, "svg") || !strcmp(name, "math"))) {
      builder->foreign--;
    }
  }
}

/* the depth of the nearest open element named name, looking no further
 * than an element in stop (nor a scope element, when scope); 0 = none */
static int find_open(B *builder, const char *name, const char *const *stop,
                     int scope) {
  for (int k = builder->depth - 1; k > 0; k--) {
    const char *open_name = name_of(builder->d, builder->stack[k]);
    if (!strcmp(open_name, name)) {
      return k;
    }

    if ((stop && in(open_name, stop)) || (scope && in(open_name, scopes))) {
      return 0;
    }
  }

  return 0;
}

static void close_named(B *builder, const char *name, const char *const *stop,
                        int scope, size_t at) {
  int depth = find_open(builder, name, stop, scope);
  if (depth) {
    pop_to(builder, depth, at, at);
  }
}

/* what a start tag closes first: the end tags people leave out */
static void implied(B *builder, const char *name, size_t at) {
  static const char *const in_list[] = {"ul", "ol", "menu", "table", NULL};
  static const char *const in_dl[] = {"dl", "table", NULL};
  static const char *const in_row[] = {"tr", "table", NULL};
  static const char *const in_table[] = {"table", NULL};
  static const char *const in_select[] = {"select", "table", NULL};

  if (in(name, p_closers)) {
    close_named(builder, "p", NULL, 1, at);
  }

  if (!strcmp(name, "li")) {
    close_named(builder, "li", in_list, 1, at);
  }

  else if (!strcmp(name, "dt") || !strcmp(name, "dd")) {
    close_named(builder, "dt", in_dl, 1, at);
    close_named(builder, "dd", in_dl, 1, at);
  }

  else if (!strcmp(name, "td") || !strcmp(name, "th")) {
    close_named(builder, "td", in_row, 0, at);
    close_named(builder, "th", in_row, 0, at);
  }

  else if (!strcmp(name, "tr")) {
    close_named(builder, "tr", in_table, 0, at);
  }

  else if (!strcmp(name, "tbody") || !strcmp(name, "thead") ||
           !strcmp(name, "tfoot")) {
    close_named(builder, "tbody", in_table, 0, at);
    close_named(builder, "thead", in_table, 0, at);
    close_named(builder, "tfoot", in_table, 0, at);
  }

  else if (!strcmp(name, "option") || !strcmp(name, "optgroup")) {
    close_named(builder, "option", in_select, 0, at);
    if (!strcmp(name, "optgroup")) {
      close_named(builder, "optgroup", in_select, 0, at);
    }
  }

  else if (name[0] == 'h' && name[1] >= '1' && name[1] <= '6' && !name[2]) {
    const char *cur = name_of(builder->d, builder->stack[builder->depth - 1]);
    if (cur[0] == 'h' && cur[1] >= '1' && cur[1] <= '6' && !cur[2]) {
      pop_to(builder, builder->depth - 1, at, at);
    }
  }

  else if (!strcmp(name, "a")) {
    close_named(builder, "a", NULL, 1, at);
  }
}

static int is_ws(char ch) {
  return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f';
}

static void add_attr(B *builder, int elem, const char *text, size_t name_at,
                     size_t name_len, size_t value_at, size_t value_len) {
  CMARKUP_DOM *dom = builder->d;
  if (dom->nattrs == dom->acap) {
    int cap = dom->acap ? dom->acap * 2 : 64;
    CMARKUP_DOM_ATTR *attr = realloc(dom->attrs, (size_t)cap * sizeof *attr);

    if (attr == NULL) {
      builder->failed = 1;
      return;
    }

    dom->attrs = attr;
    dom->acap = cap;
  }

  char name[64];
  if (name_len >= sizeof name) {
    name_len = sizeof name - 1;
  }

  for (size_t i = 0; i < name_len; i++) {
    name[i] = (char)tolower((unsigned char)text[name_at + i]);
  }

  CMARKUP_DOM_ATTR *attr = &dom->attrs[dom->nattrs];
  attr->name = pool_add(builder, name, name_len);
  attr->raw = (uint32_t)value_at;
  attr->raw_len = (uint32_t)value_len;
  CTUI_BUF decoded = {0};

  ctui_buf_add(&decoded, "", 0);
  for (size_t i = value_at; i < value_at + value_len;) {
    char entity[8];
    size_t entity_len =
        text[i] == '&'
            ? cmarkup_entity(text + i, value_at + value_len - i, entity)
            : 0;

    if (entity_len) {
      ctui_buf_add(&decoded, entity, strlen(entity));
      i += entity_len;
    }

    else {
      ctui_buf_add(&decoded, text + i, 1);
      i++;
    }
  }

  attr->value = pool_add(builder, decoded.s ? decoded.s : "", decoded.len);
  free(decoded.s);

  if (dom->nodes[elem].nattr == 0) {
    dom->nodes[elem].attr = (uint32_t)dom->nattrs;
  }

  dom->nodes[elem].nattr++;
  dom->nattrs++;
}

/* a start tag's attributes from i (after its name) into elem, up to
 * its '>': the offset after it, 0 if the tag never ends (then it's text) */
static size_t attrs(B *builder, int elem, const char *text, size_t len,
                    size_t i, int *self_closing) {
  *self_closing = 0;
  while (i < len) {
    while (i < len && is_ws(text[i])) {
      i++;
    }

    if (i < len && text[i] == '>') {
      return i + 1;
    }

    if (i + 1 < len && text[i] == '/' && text[i + 1] == '>') {
      *self_closing = 1;
      return i + 2;
    }

    size_t name_at = i;
    while (i < len && text[i] != '=' && text[i] != '>' && !is_ws(text[i]) &&
           !(text[i] == '/' &&
             (i == name_at || (i + 1 < len && text[i + 1] == '>')))) {
      i++;
    }

    if (i == name_at) {
      i++; /* a stray '/' or '=' */
      continue;
    }

    size_t name_len = i - name_at;
    while (i < len && is_ws(text[i])) {
      i++;
    }

    size_t value_at = i;
    size_t value_len = 0;

    if (i < len && text[i] == '=') {
      i++;
      while (i < len && is_ws(text[i])) {
        i++;
      }

      if (i < len && (text[i] == '"' || text[i] == '\'')) {
        char quote = text[i++];
        value_at = i;

        while (i < len && text[i] != quote) {
          i++;
        }

        if (i >= len) {
          return 0;
        }

        value_len = i - value_at;
        i++;
      }

      else {
        value_at = i;
        while (i < len && !is_ws(text[i]) && text[i] != '>') {
          i++;
        }

        value_len = i - value_at;
      }
    }

    if (elem >= 0 && builder->d->nodes[elem].nattr < 256) {
      add_attr(builder, elem, text, name_at, name_len, value_at, value_len);
    }
  }

  return 0;
}

static int name_char(char ch) {
  return isalnum((unsigned char)ch) || ch == '-' || ch == ':' || ch == '_' ||
         ch == '.' || (unsigned char)ch >= 0x80;
}

/* where raw text for name ends from i: the start of its "</name" */
static size_t raw_end(const char *text, size_t len, size_t i,
                      const char *name) {
  size_t name_len = strlen(name);
  if (!strcmp(name, "plaintext")) {
    return len;
  }

  for (; i < len; i++) {
    if (text[i] == '<' && i + 2 + name_len <= len && text[i + 1] == '/' &&
        strncasecmp(text + i + 2, name, name_len) == 0 &&
        (i + 2 + name_len == len || is_ws(text[i + 2 + name_len]) ||
         text[i + 2 + name_len] == '>' || text[i + 2 + name_len] == '/')) {
      return i;
    }
  }

  return len;
}

/* a tag at text[i] ('<'): the offset after it, 0 if it's no tag (text) */
static size_t tag(B *builder, const char *text, size_t len, size_t i) {
  if (i + 3 < len && !memcmp(text + i, "<!--", 4)) {
    const char *comment_end = NULL;
    for (size_t k = i + 4; k + 2 < len && !comment_end; k++) {
      if (!memcmp(text + k, "-->", 3)) {
        comment_end = text + k;
      }
    }

    return comment_end ? (size_t)(comment_end - text) + 3 : len;
  }

  if (i + 1 < len && (text[i + 1] == '!' || text[i + 1] == '?')) {
    const char *decl_end = memchr(text + i, '>', len - i);
    return decl_end ? (size_t)(decl_end - text) + 1 : len;
  }

  int close = i + 1 < len && text[i + 1] == '/';
  size_t at = i + 1 + (size_t)close;

  if (at >= len || !isalpha((unsigned char)text[at])) {
    return 0;
  }

  char name[64];
  size_t name_len = 0;

  for (; at < len && name_char(text[at]); at++) {
    if (name_len + 1 < sizeof name) {
      name[name_len++] = (char)tolower((unsigned char)text[at]);
    }
  }

  name[name_len] = '\0';
  if (at < len && !is_ws(text[at]) && text[at] != '/' && text[at] != '>') {
    return 0;
  }

  if (close) {
    const char *tag_end = memchr(text + at, '>', len - at);
    if (tag_end == NULL) {
      return 0;
    }

    size_t end = (size_t)(tag_end - text) + 1;
    if (!strcmp(name, "body") || !strcmp(name, "html")) {
      return end;
    }

    /* as browsers do: a stray </p> is an empty paragraph, </br> a break */
    if ((!strcmp(name, "p") && !find_open(builder, "p", NULL, 1)) ||
        !strcmp(name, "br")) {
      int empty = node_new(builder, CMARKUP_DOM_ELEM, i);
      if (empty >= 0) {
        builder->d->nodes[empty].name = pool_add(builder, name, name_len);
        builder->d->nodes[empty].len = (uint32_t)(end - i);
      }

      return end;
    }

    /* a table's parts only close inside their table ("</td>" not an
     * outer one's), anything else not past a table cell or the like */
    static const char *const table_only[] = {"table", NULL};
    int is_part = in(name, table_parts);
    int depth = find_open(builder, name,
                          is_part && strcmp(name, "table") ? table_only : NULL,
                          !is_part);

    if (depth) {
      pop_to(builder, depth, i, end);
    }

    return end;
  }

  implied(builder, name, i);
  int elem = node_new(builder, CMARKUP_DOM_ELEM, i);

  if (elem < 0) {
    return len;
  }

  builder->d->nodes[elem].name = pool_add(builder, name, name_len);
  int self_closing;
  size_t end = attrs(builder, elem, text, len, at, &self_closing);

  if (end == 0) {
    /* a tag that never ends: text after all, the element undone */
    CMARKUP_DOM *dom = builder->d;
    CMARKUP_DOM_NODE *parent = &dom->nodes[dom->nodes[elem].parent];

    dom->nattrs -= (int)dom->nodes[elem].nattr;
    parent->last = dom->nodes[elem].prev;

    if (parent->last >= 0) {
      dom->nodes[parent->last].next = -1;
    }

    else {
      parent->first = -1;
    }

    dom->nnodes--;
    return 0;
  }

  CMARKUP_DOM_NODE *record = &builder->d->nodes[elem];
  int foreign_root = !strcmp(name, "svg") || !strcmp(name, "math");

  if (in(name, voids) || (self_closing && (builder->foreign || foreign_root))) {
    record->len = (uint32_t)(end - i);
    return end;
  }

  /* svg's <title> is an element like any other */
  if (in(name, raws) && (!builder->foreign || !strcmp(name, "script") ||
                         !strcmp(name, "style"))) {
    size_t stop = raw_end(text, len, end, name);
    record->raw = 1;

    if (stop > end && builder->depth < DOM_MAX_DEPTH) {
      builder->stack[builder->depth++] = elem;
      node_new(builder, CMARKUP_DOM_TEXT, end);
      int text_node = builder->d->nodes[elem].last;

      if (text_node >= 0) {
        builder->d->nodes[text_node].len = (uint32_t)(stop - end);
      }

      builder->depth--;
    }

    const char *tag_end =
        stop < len ? memchr(text + stop, '>', len - stop) : NULL;
    size_t after = tag_end ? (size_t)(tag_end - text) + 1 : len;

    builder->d->nodes[elem].len = (uint32_t)(after - i);
    return after;
  }

  if (builder->depth < DOM_MAX_DEPTH) {
    builder->stack[builder->depth++] = elem;
    builder->foreign += foreign_root;
  }

  else {
    record->len = (uint32_t)(end - i);
  }

  return end;
}

/* parent's children's nth and its nelems counted */
static void count(CMARKUP_DOM *dom, int parent) {
  int nth = 0;
  for (int child = dom->nodes[parent].first; child >= 0;
       child = dom->nodes[child].next) {
    if (dom->nodes[child].type == CMARKUP_DOM_ELEM) {
      dom->nodes[child].nth = ++nth;
    }
  }

  dom->nodes[parent].nelems = nth;
}

static void counts(CMARKUP_DOM *dom) {
  for (int parent = 0; parent < dom->nnodes; parent++) {
    count(dom, parent);
  }
}

void cmarkup_dom_free(CMARKUP_DOM *dom) {
  if (dom == NULL) {
    return;
  }

  free(dom->src);
  free(dom->nodes);
  free(dom->attrs);
  free(dom->pool.s);
  cmarkup_dom_ears_free(dom);
  free(dom);
}

CMARKUP_DOM *cmarkup_dom_parse(const char *text, size_t len) {
  CMARKUP_DOM *dom = calloc(1, sizeof *dom);
  if (dom == NULL || len > UINT32_MAX - 1 ||
      (dom->src = malloc(len + 1)) == NULL) {
    free(dom);
    return NULL;
  }

  memcpy(dom->src, text, len);
  dom->src[len] = '\0';
  dom->len = len;
  text = dom->src;
  B builder = {.d = dom};

  pool_add(&builder, "", 0);
  builder.depth = 1;
  builder.stack[0] = 0;
  dom->nodes = calloc(64, sizeof *dom->nodes);

  if (dom->nodes == NULL) {
    cmarkup_dom_free(dom);
    return NULL;
  }

  dom->cap = 64;
  dom->nnodes = 1;
  dom->free = -1;
  dom->nodes[0] = (CMARKUP_DOM_NODE){.type = CMARKUP_DOM_DOC,
                                     .parent = -1,
                                     .first = -1,
                                     .last = -1,
                                     .prev = -1,
                                     .next = -1,
                                     .len = (uint32_t)len};
  size_t i = 0;

  while (i < len && !builder.failed) {
    if (text[i] == '<') {
      size_t end = tag(&builder, text, len, i);
      if (end) {
        i = end;
        continue;
      }
    }

    size_t text_end = i + 1;
    while (text_end < len && text[text_end] != '<') {
      text_end++;
    }

    /* text that goes on from a text node just before joins it */
    int cur = builder.stack[builder.depth - 1];
    int last = dom->nodes[cur].last;

    if (last >= 0 && dom->nodes[last].type == CMARKUP_DOM_TEXT &&
        dom->nodes[last].off + dom->nodes[last].len == i) {
      dom->nodes[last].len += (uint32_t)(text_end - i);
    }

    else {
      int text_node = node_new(&builder, CMARKUP_DOM_TEXT, i);
      if (text_node >= 0) {
        dom->nodes[text_node].len = (uint32_t)(text_end - i);
      }
    }

    i = text_end;
  }

  pop_to(&builder, 1, len, len);
  if (builder.failed) {
    cmarkup_dom_free(dom);
    return NULL;
  }

  counts(dom);
  cmarkup_logf(CMARKUP_LOG_DEBUG, "dom: %zu bytes, %d nodes, %d attributes",
               len, dom->nnodes, dom->nattrs);
  return dom;
}

/* --- reading it --- */

const char *cmarkup_dom_name(const CMARKUP_DOM *dom, int node) {
  return dom->nodes[node].type == CMARKUP_DOM_ELEM ? name_of(dom, node) : "";
}

const char *cmarkup_dom_attr(const CMARKUP_DOM *dom, int node,
                             const char *name) {
  const CMARKUP_DOM_NODE *record = &dom->nodes[node];
  for (uint32_t i = record->attr; i < record->attr + record->nattr; i++) {
    if (!strcmp(dom->pool.s + dom->attrs[i].name, name)) {
      return dom->pool.s + dom->attrs[i].value;
    }
  }

  return NULL;
}

/* text in dom's pool: its offset, 0 (the empty string's) without memory */
static uint32_t pool_put(CMARKUP_DOM *dom, const char *text) {
  size_t at = dom->pool.len;
  size_t len = strlen(text);

  if (at > UINT32_MAX - len - 2) {
    return 0;
  }

  ctui_buf_add(&dom->pool, text, len);
  ctui_buf_add(&dom->pool, "", 1);
  return dom->pool.s ? (uint32_t)at : 0;
}

int cmarkup_dom_set_attr(CMARKUP_DOM *dom, int node, const char *name,
                         const char *value) {
  CMARKUP_DOM_NODE *record = &dom->nodes[node];
  if (record->type != CMARKUP_DOM_ELEM) {
    return -1;
  }

  dom->changed = 1;
  dom->version++;

  for (uint32_t i = record->attr; i < record->attr + record->nattr; i++) {
    if (strcmp(dom->pool.s + dom->attrs[i].name, name)) {
      continue;
    }

    if (!value) {
      /* the ones after it in the element's moved up */
      memmove(&dom->attrs[i], &dom->attrs[i + 1],
              (record->attr + record->nattr - i - 1) * sizeof *dom->attrs);
      record->nattr--;
      return 0;
    }

    uint32_t value_at = pool_put(dom, value);
    if (!value_at && *value) {
      return -1;
    }

    dom->attrs[i].value = value_at;
    dom->attrs[i].raw = dom->attrs[i].raw_len = 0;
    return 0;
  }

  if (!value) {
    return 0;
  }

  /* a new one: the element's attributes moved to the end, it after them */
  int need = dom->nattrs + (int)record->nattr + 1;
  if (need > dom->acap) {
    int cap = dom->acap ? dom->acap : 64;
    while (cap < need) {
      cap *= 2;
    }

    CMARKUP_DOM_ATTR *grown = realloc(dom->attrs, (size_t)cap * sizeof *grown);
    if (!grown) {
      return -1;
    }

    dom->attrs = grown;
    dom->acap = cap;
  }

  uint32_t name_at = pool_put(dom, name);
  uint32_t value_at = pool_put(dom, value);

  if (!name_at || (!value_at && *value)) {
    return -1;
  }

  if (record->nattr && record->attr + record->nattr != (uint32_t)dom->nattrs) {
    memcpy(&dom->attrs[dom->nattrs], &dom->attrs[record->attr],
           record->nattr * sizeof *dom->attrs);
    record->attr = (uint32_t)dom->nattrs;
    dom->nattrs += (int)record->nattr;
  }

  else if (!record->nattr) {
    record->attr = (uint32_t)dom->nattrs;
  }

  dom->attrs[dom->nattrs++] =
      (CMARKUP_DOM_ATTR){.name = name_at, .value = value_at};
  record->nattr++;
  return 0;
}

int cmarkup_dom_has_class(const CMARKUP_DOM *dom, int node, const char *word) {
  const char *cur = cmarkup_dom_attr(dom, node, "class");
  size_t word_len = strlen(word);

  if (cur == NULL || word_len == 0) {
    return 0;
  }

  while (*cur) {
    while (is_ws(*cur)) {
      cur++;
    }

    const char *word_end = cur;
    while (*word_end && !is_ws(*word_end)) {
      word_end++;
    }

    if ((size_t)(word_end - cur) == word_len && !memcmp(cur, word, word_len)) {
      return 1;
    }

    cur = word_end;
  }

  return 0;
}

int cmarkup_dom_next(const CMARKUP_DOM *dom, int node, int root, int skip) {
  if (!skip && dom->nodes[node].first >= 0) {
    return dom->nodes[node].first;
  }

  for (int up = node; up >= 0 && up != root; up = dom->nodes[up].parent) {
    if (dom->nodes[up].next >= 0) {
      return dom->nodes[up].next;
    }
  }

  return -1;
}

int cmarkup_dom_parent_elem(const CMARKUP_DOM *dom, int node) {
  int parent = dom->nodes[node].parent;
  return parent >= 0 && dom->nodes[parent].type == CMARKUP_DOM_ELEM ? parent
                                                                    : -1;
}

int cmarkup_dom_prev_elem(const CMARKUP_DOM *dom, int node) {
  for (int sibling = dom->nodes[node].prev; sibling >= 0;
       sibling = dom->nodes[sibling].prev) {
    if (dom->nodes[sibling].type == CMARKUP_DOM_ELEM) {
      return sibling;
    }
  }

  return -1;
}

int cmarkup_dom_next_elem(const CMARKUP_DOM *dom, int node) {
  for (int sibling = dom->nodes[node].next; sibling >= 0;
       sibling = dom->nodes[sibling].next) {
    if (dom->nodes[sibling].type == CMARKUP_DOM_ELEM) {
      return sibling;
    }
  }

  return -1;
}

/* text[0..len) decoded, blanks collapsed, onto buf (*space: buf ends in one) */
static void text_add(CTUI_BUF *buf, const char *text, size_t len, int *space,
                     size_t max) {
  for (size_t i = 0; i < len && (!max || buf->len < max);) {
    if (is_ws(text[i])) {
      if (!*space) {
        ctui_buf_add(buf, " ", 1);
        *space = 1;
      }

      i++;
      continue;
    }

    char entity[8];
    size_t entity_len =
        text[i] == '&' ? cmarkup_entity(text + i, len - i, entity) : 0;

    if (entity_len) {
      ctui_buf_add(buf, entity, strlen(entity));
      i += entity_len;
    }

    else {
      ctui_buf_add(buf, text + i, 1);
      i++;
    }

    *space = 0;
  }
}

void cmarkup_dom_text(const CMARKUP_DOM *dom, int node, CTUI_BUF *buf,
                      size_t max) {
  size_t start = buf->len;
  int space = 1;

  if (max) {
    max += start;
  }

  for (int at = node; at >= 0 && (!max || buf->len < max);) {
    const CMARKUP_DOM_NODE *record = &dom->nodes[at];
    /* a script's or a style's inside isn't text, unless asked for */
    const char *name = cmarkup_dom_name(dom, at);
    int skip = at != node && record->raw &&
               (!strcmp(name, "script") || !strcmp(name, "style") ||
                !strcmp(name, "template"));

    if (record->type == CMARKUP_DOM_TEXT) {
      size_t len;
      const char *text = cmarkup_dom_chars(dom, at, &len);

      text_add(buf, text, len, &space, max);
    }

    if (at == node && record->first < 0) {
      break;
    }

    at = cmarkup_dom_next(dom, at, node, skip);
  }

  if (buf->len > start && buf->s[buf->len - 1] == ' ') {
    buf->s[--buf->len] = '\0';
  }

  if (max && buf->len > max) {
    buf->len = max;
    buf->s[max] = '\0';
  }

  ctui_buf_add(buf, "", 0);
}

void cmarkup_dom_tag(const CMARKUP_DOM *dom, int node, CTUI_BUF *buf) {
  const CMARKUP_DOM_NODE *record = &dom->nodes[node];
  ctui_buf_printf(buf, "<%s", cmarkup_dom_name(dom, node));

  for (uint32_t i = record->attr; i < record->attr + record->nattr; i++) {
    const char *value = dom->pool.s + dom->attrs[i].value;
    ctui_buf_printf(buf, " %s", dom->pool.s + dom->attrs[i].name);

    if (dom->attrs[i].raw_len || *value) {
      ctui_buf_add(buf, "=\"", 2);
      for (; *value; value++) {
        if (*value == '"') {
          ctui_buf_add(buf, "&quot;", 6);
        }

        else {
          ctui_buf_add(buf, is_ws(*value) ? " " : value, 1);
        }
      }

      ctui_buf_add(buf, "\"", 1);
    }
  }

  ctui_buf_add(buf, ">", 1);
}

/* 1 if no other element has id */
static int id_unique(const CMARKUP_DOM *dom, int node, const char *id) {
  for (int i = cmarkup_dom_next(dom, 0, 0, 0); i >= 0;
       i = cmarkup_dom_next(dom, i, 0, 0)) {
    if (i != node && dom->nodes[i].type == CMARKUP_DOM_ELEM) {
      const char *other_id = cmarkup_dom_attr(dom, i, "id");
      if (other_id && !strcmp(other_id, id)) {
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

  for (const char *cur = id; *cur; cur++) {
    if (!isalnum((unsigned char)*cur) && *cur != '-' && *cur != '_' &&
        (unsigned char)*cur < 0x80) {
      return 0;
    }
  }

  return 1;
}

/* a name as a CSS identifier: what isn't a name character escaped
 * ("p:x" -> "p\\:x"), a leading digit as its code point */
static void ident(CTUI_BUF *buf, const char *name) {
  for (const char *cur = name; *cur; cur++) {
    unsigned char ch = (unsigned char)*cur;
    if (cur == name && isdigit(ch)) {
      ctui_buf_printf(buf, "\\%x ", ch);
    }

    else if (isalnum(ch) || ch == '-' || ch == '_' || ch >= 0x80) {
      ctui_buf_add(buf, cur, 1);
    }

    else {
      ctui_buf_printf(buf, "\\%c", *cur);
    }
  }
}

void cmarkup_dom_path(const CMARKUP_DOM *dom, int node, CTUI_BUF *buf) {
  int steps[DOM_MAX_DEPTH + 1];
  int nsteps = 0;
  int top = -1;

  for (int elem = node; elem > 0 && nsteps <= DOM_MAX_DEPTH;
       elem = dom->nodes[elem].parent) {
    if (dom->nodes[elem].type != CMARKUP_DOM_ELEM) {
      continue;
    }

    const char *id = cmarkup_dom_attr(dom, elem, "id");
    if (id && plain_id(id) && id_unique(dom, elem, id)) {
      top = elem;
      break;
    }

    steps[nsteps++] = elem;
  }

  if (top >= 0) {
    ctui_buf_printf(buf, "#%s", cmarkup_dom_attr(dom, top, "id"));
  }

  for (int k = nsteps - 1; k >= 0; k--) {
    int elem = steps[k];
    if (buf->len) {
      ctui_buf_add(buf, " > ", 3);
    }

    const char *name = cmarkup_dom_name(dom, elem);
    if (dom->nodes[elem].parent == 0) {
      /* the top: only one of its name, or said to be at the top */
      int alone = dom->nodes[0].nelems == 1;
      for (int i = cmarkup_dom_next(dom, 0, 0, 0); alone && i >= 0;
           i = cmarkup_dom_next(dom, i, 0, 0)) {
        alone = i == elem || dom->nodes[i].type != CMARKUP_DOM_ELEM ||
                strcmp(cmarkup_dom_name(dom, i), name);
      }

      ident(buf, name);
      if (!alone) {
        ctui_buf_add(buf, ":root", 5);
      }

      if (!alone && dom->nodes[0].nelems > 1) {
        ctui_buf_printf(buf, ":nth-child(%d)", dom->nodes[elem].nth);
      }
    }

    else {
      /* (a detached one's top has no parent: its name alone) */
      int parent = dom->nodes[elem].parent;
      ident(buf, name);

      if (parent > 0 && dom->nodes[parent].nelems > 1) {
        ctui_buf_printf(buf, ":nth-child(%d)", dom->nodes[elem].nth);
      }
    }
  }

  ctui_buf_add(buf, "", 0);
}

const char *cmarkup_dom_chars(const CMARKUP_DOM *dom, int node, size_t *len) {
  const CMARKUP_DOM_NODE *record = &dom->nodes[node];
  if (record->type != CMARKUP_DOM_TEXT) {
    *len = 0;
    return "";
  }

  *len = record->len;
  return (record->own ? dom->pool.s : dom->src) + record->off;
}

void cmarkup_dom_html(const CMARKUP_DOM *dom, int node, CTUI_BUF *buf) {
  int depth = 0;
  for (int at = node; at >= 0;) {
    const CMARKUP_DOM_NODE *record = &dom->nodes[at];
    if (record->type == CMARKUP_DOM_TEXT) {
      size_t len;
      const char *text = cmarkup_dom_chars(dom, at, &len);

      ctui_buf_add(buf, text, len);
    }

    else if (record->type == CMARKUP_DOM_ELEM) {
      cmarkup_dom_tag(dom, at, buf);
    }

    if (record->first >= 0) {
      at = record->first;
      depth++;
      continue;
    }

    /* up past what's done, each element closed (a void one has no end
     * tag) */
    for (;;) {
      const CMARKUP_DOM_NODE *closing = &dom->nodes[at];
      if (closing->type == CMARKUP_DOM_ELEM &&
          (closing->first >= 0 || !in(name_of(dom, at), voids))) {
        ctui_buf_printf(buf, "</%s>", name_of(dom, at));
      }

      if (depth == 0) {
        at = -1;
        break;
      }

      if (closing->next >= 0) {
        at = closing->next;
        break;
      }

      at = closing->parent;
      depth--;
    }
  }

  ctui_buf_add(buf, "", 0);
}

/* --- changing it --- */

static int alive(const CMARKUP_DOM *dom, int node) {
  return node >= 0 && node < dom->nnodes &&
         dom->nodes[node].type != CMARKUP_DOM_FREE;
}

CMARKUP_DOM_REF cmarkup_dom_ref(const CMARKUP_DOM *dom, int node) {
  return (CMARKUP_DOM_REF){.node = node,
                           .gen = alive(dom, node) ? dom->nodes[node].gen : 0};
}

int cmarkup_dom_deref(const CMARKUP_DOM *dom, CMARKUP_DOM_REF ref) {
  return alive(dom, ref.node) && dom->nodes[ref.node].gen == ref.gen ? ref.node
                                                                     : -1;
}

int cmarkup_dom_void(const CMARKUP_DOM *dom, int node) {
  return alive(dom, node) && dom->nodes[node].type == CMARKUP_DOM_ELEM &&
         in(name_of(dom, node), voids);
}

int cmarkup_dom_attached(const CMARKUP_DOM *dom, int node) {
  if (!alive(dom, node)) {
    return 0;
  }

  int at = node;
  for (int k = 0; at > 0 && k <= DOM_MAX_DEPTH; k++) {
    at = dom->nodes[at].parent;
  }

  return at == 0;
}

/* a detached node of type: a free slot's, else a new one; -1 without
 * memory */
static int slot(CMARKUP_DOM *dom, int type) {
  int i = dom->free;
  uint32_t gen = 0;

  if (i >= 0) {
    dom->free = dom->nodes[i].next;
    gen = dom->nodes[i].gen;
  }

  else {
    if (dom->nnodes == dom->cap) {
      int cap = dom->cap ? dom->cap * 2 : 64;
      CMARKUP_DOM_NODE *grown =
          realloc(dom->nodes, (size_t)cap * sizeof *grown);

      if (grown == NULL) {
        return -1;
      }

      dom->nodes = grown;
      dom->cap = cap;
    }

    i = dom->nnodes++;
  }

  dom->nodes[i] = (CMARKUP_DOM_NODE){.type = (uint8_t)type,
                                     .gen = gen,
                                     .parent = -1,
                                     .first = -1,
                                     .last = -1,
                                     .prev = -1,
                                     .next = -1};
  dom->changed = 1;
  dom->version++;

  return i;
}

int cmarkup_dom_create(CMARKUP_DOM *dom, const char *name) {
  size_t name_len = strlen(name);
  if (name_len == 0 || name_len >= 64 || !isalpha((unsigned char)name[0])) {
    return -1;
  }

  char lower_name[64];
  for (size_t i = 0; i <= name_len; i++) {
    if (name[i] && !name_char(name[i])) {
      return -1;
    }

    lower_name[i] = (char)tolower((unsigned char)name[i]);
  }

  uint32_t name_at = pool_put(dom, lower_name);
  int elem = name_at ? slot(dom, CMARKUP_DOM_ELEM) : -1;

  if (elem >= 0) {
    dom->nodes[elem].name = name_at;
    dom->nodes[elem].raw = (uint8_t)in(lower_name, raws);
  }

  return elem;
}

/* text as a raw element holds it (raw) or escaped -- & and < as entities
 * -- into dom's pool: its offset, *len its length; 0 without memory */
static uint32_t text_put(CMARKUP_DOM *dom, const char *text, int raw,
                         uint32_t *len) {
  CTUI_BUF escaped = {0};
  ctui_buf_add(&escaped, "", 0);

  for (const char *cur = text; *cur; cur++) {
    if (!raw && *cur == '&') {
      ctui_buf_add(&escaped, "&amp;", 5);
    }

    else if (!raw && *cur == '<') {
      ctui_buf_add(&escaped, "&lt;", 4);
    }

    else {
      ctui_buf_add(&escaped, cur, 1);
    }
  }

  uint32_t at =
      escaped.s && escaped.len < UINT32_MAX ? pool_put(dom, escaped.s) : 0;
  *len = (uint32_t)escaped.len;
  free(escaped.s);

  return at;
}

/* a text node of text for a parent that is raw or not */
static int text_new(CMARKUP_DOM *dom, const char *text, int raw) {
  uint32_t len;
  uint32_t at = text_put(dom, text, raw, &len);
  int node = at ? slot(dom, CMARKUP_DOM_TEXT) : -1;

  if (node >= 0) {
    dom->nodes[node].own = 1;
    dom->nodes[node].off = at;
    dom->nodes[node].len = len;
  }

  return node;
}

int cmarkup_dom_create_text(CMARKUP_DOM *dom, const char *text) {
  return text_new(dom, text, 0);
}

/* how many levels node's subtree goes down below it */
static int height(const CMARKUP_DOM *dom, int node) {
  int most = 0;
  int depth = 0;

  for (int at = node; at >= 0;) {
    if (dom->nodes[at].first >= 0) {
      at = dom->nodes[at].first;
      most = ++depth > most ? depth : most;
      continue;
    }

    while (at != node && dom->nodes[at].next < 0) {
      at = dom->nodes[at].parent;
      depth--;
    }

    at = at == node ? -1 : dom->nodes[at].next;
  }

  return most;
}

int cmarkup_dom_detach(CMARKUP_DOM *dom, int node) {
  if (!alive(dom, node) || node == 0) {
    return -1;
  }

  CMARKUP_DOM_NODE *record = &dom->nodes[node];
  int parent = record->parent;

  if (parent < 0) {
    return 0;
  }

  if (record->prev >= 0) {
    dom->nodes[record->prev].next = record->next;
  }

  else {
    dom->nodes[parent].first = record->next;
  }

  if (record->next >= 0) {
    dom->nodes[record->next].prev = record->prev;
  }

  else {
    dom->nodes[parent].last = record->prev;
  }

  record->parent = record->prev = record->next = -1;
  if (record->type == CMARKUP_DOM_ELEM) {
    count(dom, parent);
  }

  dom->changed = 1;
  dom->version++;
  return 0;
}

int cmarkup_dom_insert(CMARKUP_DOM *dom, int node, int parent, int before) {
  if (!alive(dom, node) || node == 0 || !alive(dom, parent) ||
      dom->nodes[parent].type == CMARKUP_DOM_TEXT ||
      cmarkup_dom_void(dom, parent) ||
      (before >= 0 &&
       (!alive(dom, before) || dom->nodes[before].parent != parent ||
        before == node))) {
    return -1;
  }

  /* not into itself, nor deeper than a parse goes */
  int depth = 0;
  for (int above = parent; above >= 0; above = dom->nodes[above].parent) {
    if (above == node || ++depth > DOM_MAX_DEPTH) {
      return -1;
    }
  }

  if (depth + height(dom, node) >= DOM_MAX_DEPTH) {
    return -1;
  }

  cmarkup_dom_detach(dom, node);
  CMARKUP_DOM_NODE *record = &dom->nodes[node];
  CMARKUP_DOM_NODE *parent_record = &dom->nodes[parent];

  record->parent = parent;
  record->next = before;
  record->prev = before >= 0 ? dom->nodes[before].prev : parent_record->last;

  if (record->prev >= 0) {
    dom->nodes[record->prev].next = node;
  }

  else {
    parent_record->first = node;
  }

  if (before >= 0) {
    dom->nodes[before].prev = node;
  }

  else {
    parent_record->last = node;
  }

  if (record->type == CMARKUP_DOM_ELEM) {
    count(dom, parent);
  }

  dom->changed = 1;
  dom->version++;
  return 0;
}

int cmarkup_dom_remove(CMARKUP_DOM *dom, int node) {
  if (cmarkup_dom_detach(dom, node) != 0) {
    return -1;
  }

  /* each node in it onto the free list, its generation on: leaves
   * first, each one its parent's first child by then */
  int at = node;
  for (;;) {
    while (dom->nodes[at].first >= 0) {
      at = dom->nodes[at].first;
    }

    int parent = dom->nodes[at].parent;
    int next = dom->nodes[at].next;
    CMARKUP_DOM_NODE *record = &dom->nodes[at];
    uint32_t gen = record->gen + 1;

    *record = (CMARKUP_DOM_NODE){.type = CMARKUP_DOM_FREE,
                                 .gen = gen,
                                 .parent = -1,
                                 .first = -1,
                                 .last = -1,
                                 .prev = -1,
                                 .next = dom->free};
    dom->free = at;

    if (dom->target == at) {
      dom->target = 0;
    }

    if (dom->hover == at) {
      dom->hover = 0;
    }

    if (dom->focus == at) {
      dom->focus = 0;
    }

    if (at == node) {
      break;
    }

    dom->nodes[parent].first = next;
    at = next >= 0 ? next : parent;
  }

  return 0;
}

int cmarkup_dom_set_text(CMARKUP_DOM *dom, int node, const char *text) {
  if (!alive(dom, node) || dom->nodes[node].type == CMARKUP_DOM_DOC) {
    return -1;
  }

  CMARKUP_DOM_NODE *record = &dom->nodes[node];
  if (record->type == CMARKUP_DOM_TEXT) {
    int parent = record->parent;
    uint32_t len;
    uint32_t at =
        text_put(dom, text, parent >= 0 && dom->nodes[parent].raw, &len);

    if (!at && *text) {
      return -1;
    }

    record = &dom->nodes[node];
    record->own = 1;
    record->off = at;
    record->len = len;
    dom->changed = 1;
    dom->version++;

    return 0;
  }

  if (cmarkup_dom_void(dom, node)) {
    return -1;
  }

  int text_node = *text ? text_new(dom, text, record->raw) : -1;
  if (*text && text_node < 0) {
    return -1;
  }

  while (dom->nodes[node].first >= 0) {
    cmarkup_dom_remove(dom, dom->nodes[node].first);
  }

  dom->changed = 1;
  dom->version++;
  return text_node >= 0 ? cmarkup_dom_insert(dom, text_node, node, -1) : 0;
}

void cmarkup_dom_text_content(const CMARKUP_DOM *dom, int node, CTUI_BUF *buf) {
  ctui_buf_add(buf, "", 0);
  for (int at = node; at >= 0; at = cmarkup_dom_next(dom, at, node, 0)) {
    if (dom->nodes[at].type != CMARKUP_DOM_TEXT) {
      if (at == node && dom->nodes[at].first < 0) {
        break;
      }

      continue;
    }

    size_t len;
    const char *text = cmarkup_dom_chars(dom, at, &len);
    int raw =
        dom->nodes[at].parent >= 0 && dom->nodes[dom->nodes[at].parent].raw;

    for (size_t i = 0; i < len;) {
      char entity[8];
      size_t entity_len = !raw && text[i] == '&'
                              ? cmarkup_entity(text + i, len - i, entity)
                              : 0;

      if (entity_len) {
        ctui_buf_add(buf, entity, strlen(entity));
        i += entity_len;
      }

      else {
        ctui_buf_add(buf, text + i, 1);
        i++;
      }
    }

    if (at == node) {
      break;
    }
  }
}

/* node of from, its copy's children below it too (depth: how deep the
 * copy is) */
static int import_at(CMARKUP_DOM *dom, const CMARKUP_DOM *from, int node,
                     int depth) {
  const CMARKUP_DOM_NODE *record = &from->nodes[node];
  int copy = -1;

  if (record->type == CMARKUP_DOM_TEXT) {
    size_t len;
    const char *text = cmarkup_dom_chars(from, node, &len);
    uint32_t at = 0;

    if (len < UINT32_MAX && dom->pool.len < UINT32_MAX - len - 2) {
      at = (uint32_t)dom->pool.len;
      ctui_buf_add(&dom->pool, text, len);
      ctui_buf_add(&dom->pool, "", 1);
    }

    copy = dom->pool.s && (at || !len) ? slot(dom, CMARKUP_DOM_TEXT) : -1;
    if (copy >= 0) {
      dom->nodes[copy].own = 1;
      dom->nodes[copy].off = at;
      dom->nodes[copy].len = (uint32_t)len;
    }

    return copy;
  }

  if (record->type != CMARKUP_DOM_ELEM || depth >= DOM_MAX_DEPTH) {
    return -1;
  }

  copy = cmarkup_dom_create(dom, name_of(from, node));
  if (copy < 0) {
    return -1;
  }

  dom->nodes[copy].raw = record->raw;
  for (uint32_t i = record->attr; i < record->attr + record->nattr; i++) {
    if (cmarkup_dom_set_attr(dom, copy, from->pool.s + from->attrs[i].name,
                             from->pool.s + from->attrs[i].value) != 0) {
      return copy;
    }
  }

  for (int kid = record->first; kid >= 0; kid = from->nodes[kid].next) {
    int kid_copy = import_at(dom, from, kid, depth + 1);
    if (kid_copy >= 0 && cmarkup_dom_insert(dom, kid_copy, copy, -1) != 0) {
      cmarkup_dom_remove(dom, kid_copy);
    }
  }

  return copy;
}

int cmarkup_dom_import(CMARKUP_DOM *dom, const CMARKUP_DOM *from, int node) {
  if (node <= 0 || node >= from->nnodes) {
    return -1;
  }

  return import_at(dom, from, node, 0);
}
