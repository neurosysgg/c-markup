/* strdup, strndup, strncasecmp are POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/markup_internal.h"

#include "ctui.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

CTUI_WM_MARKUP *ctui_wm_markup_new(void) {
  CTUI_WM_MARKUP *m = calloc(1, sizeof *m);
  if (m == NULL || (m->root = ctui_wm_markup_node(NULL, MU_DOC)) == NULL) {
    free(m);
    return NULL;
  }
  ctui_wm_buf_add(&m->text, "", 0);
  m->img = -1;
  return m;
}

MU_NODE *ctui_wm_markup_node(MU_NODE *parent, int type) {
  MU_NODE *n = calloc(1, sizeof *n);
  if (n == NULL) {
    return NULL;
  }
  n->type = type;
  n->parent = parent;
  n->open = 1;
  n->task = -1;
  n->space[0] = n->space[1] = -1;
  if (parent) {
    if (parent->nkids == parent->cap) {
      int cap = parent->cap ? parent->cap * 2 : 4;
      MU_NODE **k = realloc(parent->kids, (size_t)cap * sizeof *k);
      if (k == NULL) {
        free(n);
        return NULL;
      }
      parent->kids = k;
      parent->cap = cap;
    }
    parent->kids[parent->nkids++] = n;
  }
  return n;
}

void ctui_wm_markup_node_free(MU_NODE *n) {
  for (int i = 0; i < n->nkids; i++) {
    ctui_wm_markup_node_free(n->kids[i]);
  }
  free(n->kids);
  free(n->text.s);
  free(n->hues.s);
  free(n->linked.s);
  free(n->mtext);
  free(n);
}

int ctui_wm_markup_depth(const MU_NODE *n) {
  int d = 0;
  for (; n; n = n->parent) {
    d++;
  }
  return d;
}

void ctui_wm_markup_free(CTUI_WM_MARKUP *m) {
  if (m == NULL) {
    return;
  }
  ctui_wm_markup_node_free(m->root);
  free(m->text.s);
  free(m->spans);
  for (int i = 0; i < m->nlinks; i++) {
    free(m->links[i]);
    free(m->link_titles[i]);
    free(m->link_targets[i]);
  }
  free(m->links);
  free(m->link_titles);
  free(m->link_targets);
  for (int i = 0; i < m->nrefs; i++) {
    free(m->refs[i].label);
    free(m->refs[i].url);
  }
  free(m->refs);
  for (int i = 0; i < m->nanchors; i++) {
    free(m->anchors[i]);
  }
  free(m->anchors);
  free(m->anchor_span);
  free(m->anchor_set);
  ctui_wm_dom_free(m->dom);
  free(m->dom_span);
  free(m->grids);
  for (int i = 0; i < m->nimages; i++) {
    free(m->images[i].src);
  }
  free(m->ctls);
  for (int i = 0; i < m->nmenus; i++) {
    for (int k = 0; k < m->menus[i].nitems; k++) {
      free(m->menus[i].items[k].label);
      free(m->menus[i].items[k].href);
    }
    free(m->menus[i].items);
  }
  free(m->menus);
  free(m->images);
  free(m);
}

static char *decoded(const char *s, size_t n);

int ctui_wm_markup_px_attr(const char *s, size_t n, int *pct) {
  *pct = 0;
  long v = 0;
  size_t i = 0;
  while (i < n && (s[i] == ' ' || s[i] == '"' || s[i] == '\'')) {
    i++;
  }
  for (; i < n && s[i] >= '0' && s[i] <= '9' && v < 100000; i++) {
    v = v * 10 + (s[i] - '0');
  }
  while (i < n && (s[i] == '.' || (s[i] >= '0' && s[i] <= '9'))) {
    i++;
  }
  *pct = i < n && s[i] == '%';
  return (int)(*pct && v > 100 ? 100 : v);
}

int ctui_wm_markup_image(CTUI_WM_MARKUP *m, const char *src, size_t n) {
  if (m->nimages >= INT16_MAX) {
    return -1;
  }
  if (m->nimages == m->images_cap) {
    int cap = m->images_cap ? m->images_cap * 2 : 8;
    CTUI_WM_MARKUP_IMAGE *im = realloc(m->images, (size_t)cap * sizeof *im);
    if (im == NULL) {
      return -1;
    }
    m->images = im;
    m->images_cap = cap;
  }
  char *s = decoded(src, n);
  if (s == NULL) {
    return -1;
  }
  m->images[m->nimages] = (CTUI_WM_MARKUP_IMAGE){.src = s};
  return m->nimages++;
}

int ctui_wm_markup_menus(const CTUI_WM_MARKUP *m,
                         const CTUI_WM_MARKUP_MENU **out) {
  *out = m->menus;
  return m->nmenus;
}

const CTUI_WM_MARKUP_MENU *ctui_wm_markup_menu_of(const CTUI_WM_MARKUP *m,
                                                  int link) {
  for (int i = 0; link >= 0 && i < m->nmenus; i++) {
    if (m->menus[i].link == link) {
      return &m->menus[i];
    }
  }
  return NULL;
}

int ctui_wm_markup_images(const CTUI_WM_MARKUP *m,
                          const CTUI_WM_MARKUP_IMAGE **out) {
  *out = m->images;
  return m->nimages;
}

void ctui_wm_markup_iframe_text(CTUI_WM_MARKUP *m, int i) {
  if (i >= 0 && i < m->nimages && m->images[i].iframe) {
    m->images[i].iframe = CTUI_WM_MARKUP_IFRAME_TEXT;
  }
}

void ctui_wm_markup_image_size(CTUI_WM_MARKUP *m, int i, int w, int h) {
  if (i >= 0 && i < m->nimages) {
    m->images[i].nw = w > 0 ? w : 0;
    m->images[i].nh = h > 0 ? h : 0;
    m->images[i].failed = w <= 0 || h <= 0;
  }
}

static MU_SPAN *span_new(CTUI_WM_MARKUP *m) {
  if (m->nspans == m->spans_cap) {
    int cap = m->spans_cap ? m->spans_cap * 2 : 64;
    MU_SPAN *s = realloc(m->spans, (size_t)cap * sizeof *s);
    if (s == NULL) {
      return NULL;
    }
    m->spans = s;
    m->spans_cap = cap;
  }
  return &m->spans[m->nspans++];
}

int ctui_wm_markup_leaf(CTUI_WM_MARKUP *m) {
  m->leaf = m->nspans;
  return m->nspans;
}

void ctui_wm_markup_span(CTUI_WM_MARKUP *m, const char *s, size_t n, int role,
                         int attr, int link) {
  ctui_wm_markup_span_hue(m, s, n, role, attr, link, 0);
}

void ctui_wm_markup_span_hue(CTUI_WM_MARKUP *m, const char *s, size_t n,
                             int role, int attr, int link, int hue) {
  if (n == 0) {
    return;
  }
  MU_SPAN *last = m->nspans > m->leaf ? &m->spans[m->nspans - 1] : NULL;
  int join = last && !last->brk && !m->nojoin && last->role == role &&
             last->attr == attr && last->link == link && last->hue == hue &&
             last->ctl == m->ctl && last->ctl_id == m->ctl_id &&
             last->bg == m->bg && last->img == m->img &&
             last->off + last->len == m->text.len;
  m->nojoin = 0;
  ctui_wm_buf_add(&m->text, s, n);
  if (join) {
    last->len += (uint32_t)n;
    return;
  }
  MU_SPAN *sp = span_new(m);
  if (sp) {
    *sp = (MU_SPAN){.off = (uint32_t)(m->text.len - n),
                    .len = (uint32_t)n,
                    .role = (uint8_t)role,
                    .attr = (uint8_t)attr,
                    .link = (int16_t)link,
                    .hue = (uint8_t)hue,
                    .ctl = (uint8_t)m->ctl,
                    .ctl_id = (uint8_t)m->ctl_id,
                    .bg = (uint8_t)m->bg,
                    .img = (int16_t)m->img};
  }
}

void ctui_wm_markup_break(CTUI_WM_MARKUP *m) {
  MU_SPAN *sp = span_new(m);
  if (sp) {
    *sp = (MU_SPAN){
        .off = (uint32_t)m->text.len, .link = -1, .brk = 1, .img = -1};
  }
}

int ctui_wm_markup_link(CTUI_WM_MARKUP *m, const char *s, size_t n) {
  if (m->nlinks >= INT16_MAX) {
    return -1;
  }
  if (m->nlinks == m->links_cap) {
    int cap = m->links_cap ? m->links_cap * 2 : 16;
    char **l = realloc(m->links, (size_t)cap * sizeof *l);
    if (l == NULL) {
      return -1;
    }
    m->links = l;
    char **t = realloc(m->link_titles, (size_t)cap * sizeof *t);
    if (t == NULL) {
      return -1;
    }
    m->link_titles = t;
    char **g = realloc(m->link_targets, (size_t)cap * sizeof *g);
    if (g == NULL) {
      return -1;
    }
    m->link_targets = g;
    m->links_cap = cap;
  }
  char *u = decoded(s, n);
  if (u == NULL) {
    return -1;
  }
  m->links[m->nlinks] = u;
  m->link_titles[m->nlinks] = NULL;
  m->link_targets[m->nlinks] = NULL;
  return m->nlinks++;
}

void ctui_wm_markup_link_target(CTUI_WM_MARKUP *m, int link, const char *s,
                                size_t n) {
  if (link < 0 || link >= m->nlinks || m->link_targets[link] || !n) {
    return;
  }
  m->link_targets[link] = decoded(s, n);
}

void ctui_wm_markup_link_title(CTUI_WM_MARKUP *m, int link, const char *s,
                               size_t n) {
  if (link < 0 || link >= m->nlinks || m->link_titles[link]) {
    return;
  }
  char *t = decoded(s, n);
  if (t == NULL) {
    return;
  }
  /* blanks folded, a tooltip's text on one line */
  size_t o = 0;
  for (size_t i = 0; t[i]; i++) {
    int blank = t[i] == ' ' || t[i] == '\t' || t[i] == '\n' || t[i] == '\r';
    if (!blank) {
      t[o++] = t[i];
    } else if (o && t[o - 1] != ' ') {
      t[o++] = ' ';
    }
  }
  while (o && t[o - 1] == ' ') {
    o--;
  }
  t[o] = '\0';
  if (!o) {
    free(t);
    return;
  }
  m->link_titles[link] = t;
}

/* s[0..n) with its entities decoded, malloc'd; NULL without memory */
static char *decoded(const char *s, size_t n) {
  CTUI_WM_BUF b = {0};
  ctui_wm_buf_add(&b, "", 0);
  for (size_t i = 0; i < n;) {
    char ent[8];
    size_t k = s[i] == '&' ? ctui_wm_markup_entity(s + i, n - i, ent) : 0;
    if (k) {
      ctui_wm_buf_add(&b, ent, strlen(ent));
      i += k;
    } else {
      ctui_wm_buf_add(&b, s + i, 1);
      i++;
    }
  }
  return b.s;
}

static uint32_t id_hash(const char *s) {
  uint32_t h = 2166136261u;
  for (; *s; s++) {
    h = (h ^ (unsigned char)*s) * 16777619u;
  }
  return h;
}

/* id's slot in the set: where it is, or the free one it would go in */
static int anchor_slot(const CTUI_WM_MARKUP *m, const char *id) {
  uint32_t mask = (uint32_t)m->anchor_set_cap - 1;
  for (uint32_t i = id_hash(id) & mask;; i = (i + 1) & mask) {
    int a = m->anchor_set[i];
    if (a == 0 || !strcmp(m->anchors[a - 1], id)) {
      return (int)i;
    }
  }
}

static int anchor_has(const CTUI_WM_MARKUP *m, const char *id) {
  return m->anchor_set_cap && m->anchor_set[anchor_slot(m, id)] != 0;
}

/* the set grown to hold one more: 0, or -1 without memory */
static int anchor_set_grow(CTUI_WM_MARKUP *m) {
  if ((m->nanchors + 1) * 2 <= m->anchor_set_cap) {
    return 0;
  }
  int cap = m->anchor_set_cap ? m->anchor_set_cap * 2 : 64;
  int *set = calloc((size_t)cap, sizeof *set);
  if (!set) {
    return -1;
  }
  free(m->anchor_set);
  m->anchor_set = set;
  m->anchor_set_cap = cap;
  for (int a = 0; a < m->nanchors; a++) {
    m->anchor_set[anchor_slot(m, m->anchors[a])] = a + 1;
  }
  return 0;
}

static void anchor_add(CTUI_WM_MARKUP *m, char *id, int span) {
  if (!id || !id[0] || anchor_has(m, id) || anchor_set_grow(m) != 0) {
    free(id);
    return;
  }
  if (m->nanchors == m->anchors_cap) {
    int cap = m->anchors_cap ? m->anchors_cap * 2 : 16;
    char **a = realloc(m->anchors, (size_t)cap * sizeof *a);
    if (a) {
      m->anchors = a;
    }
    int *sp = a ? realloc(m->anchor_span, (size_t)cap * sizeof *sp) : NULL;
    if (!sp) {
      free(id);
      return;
    }
    m->anchor_span = sp;
    m->anchors_cap = cap;
  }
  m->anchors[m->nanchors] = id;
  m->anchor_set[anchor_slot(m, id)] = m->nanchors + 1;
  m->anchor_span[m->nanchors++] = span;
}

void ctui_wm_markup_anchor(CTUI_WM_MARKUP *m, const char *s, size_t n) {
  while (n > 0 && (*s == ' ' || *s == '\t' || *s == '\n')) {
    s++;
    n--;
  }
  while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\n')) {
    n--;
  }
  if (n == 0 || n > 512) {
    return;
  }
  anchor_add(m, decoded(s, n), m->nspans);
  m->nojoin = 1;
}

void ctui_wm_markup_slug(CTUI_WM_MARKUP *m, int sp) {
  CTUI_WM_BUF b = {0};
  ctui_wm_buf_add(&b, "", 0);
  for (int i = sp; i < m->nspans && b.len < 400; i++) {
    const char *t = m->text.s + m->spans[i].off;
    for (uint32_t k = 0; k < m->spans[i].len; k++) {
      unsigned char c = (unsigned char)t[k];
      if (c >= 0x80 || isalnum(c) || c == '-' || c == '_') {
        char l = (char)(c < 0x80 ? tolower(c) : c);
        ctui_wm_buf_add(&b, &l, 1);
      } else if (c == ' ') {
        ctui_wm_buf_add(&b, "-", 1);
      }
    }
  }
  if (!b.s || !b.s[0]) {
    free(b.s);
    return;
  }
  char *id = b.s;
  for (int k = 1; anchor_has(m, id) && k < 1000; k++) {
    char *next = malloc(b.len + 8);
    if (!next) {
      free(id);
      return;
    }
    snprintf(next, b.len + 8, "%s-%d", b.s, k);
    if (id != b.s) {
      free(id);
    }
    id = next;
  }
  if (id != b.s) {
    free(b.s);
  }
  anchor_add(m, id, sp);
}

/* the named entities text actually uses; the rest are numeric or left as
 * written */
static const struct {
  const char *name;
  uint32_t cp;
} entities[] = {
    {"amp", '&'},       {"lt", '<'},        {"gt", '>'},
    {"quot", '"'},      {"apos", '\''},     {"nbsp", 0xa0},
    {"copy", 0xa9},     {"reg", 0xae},      {"trade", 0x2122},
    {"hellip", 0x2026}, {"mdash", 0x2014},  {"ndash", 0x2013},
    {"laquo", 0xab},    {"raquo", 0xbb},    {"lsquo", 0x2018},
    {"rsquo", 0x2019},  {"ldquo", 0x201c},  {"rdquo", 0x201d},
    {"bull", 0x2022},   {"middot", 0xb7},   {"times", 0xd7},
    {"divide", 0xf7},   {"deg", 0xb0},      {"plusmn", 0xb1},
    {"para", 0xb6},     {"sect", 0xa7},     {"euro", 0x20ac},
    {"pound", 0xa3},    {"yen", 0xa5},      {"cent", 0xa2},
    {"larr", 0x2190},   {"rarr", 0x2192},   {"uarr", 0x2191},
    {"darr", 0x2193},   {"harr", 0x2194},   {"shy", 0xad},
    {"zwj", 0x200d},    {"zwnj", 0x200c},   {"ensp", 0x2002},
    {"emsp", 0x2003},   {"thinsp", 0x2009}, {"auml", 0xe4},
    {"ouml", 0xf6},     {"uuml", 0xfc},     {"Auml", 0xc4},
    {"Ouml", 0xd6},     {"Uuml", 0xdc},     {"szlig", 0xdf},
    {"eacute", 0xe9},   {"egrave", 0xe8},   {"aacute", 0xe1},
    {"iexcl", 0xa1},    {"iquest", 0xbf},   {"check", 0x2713},
};

size_t ctui_wm_markup_entity(const char *s, size_t n, char out[8]) {
  if (n < 3 || s[0] != '&') {
    return 0;
  }
  size_t i = 1;
  uint32_t cp = 0;
  if (s[1] == '#') {
    int hex = n > 2 && (s[2] == 'x' || s[2] == 'X');
    i = hex ? 3 : 2;
    size_t start = i;
    while (
        i < n && i - start < 7 &&
        (hex ? isxdigit((unsigned char)s[i]) : isdigit((unsigned char)s[i]))) {
      int d = isdigit((unsigned char)s[i])
                  ? s[i] - '0'
                  : (tolower((unsigned char)s[i]) - 'a' + 10);
      cp = cp * (hex ? 16 : 10) + (uint32_t)d;
      i++;
    }
    if (i == start || i >= n || s[i] != ';') {
      return 0;
    }
    if (cp == 0 || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) {
      cp = 0xfffd;
    }
  } else {
    while (i < n && i < 10 && isalnum((unsigned char)s[i])) {
      i++;
    }
    if (i >= n || s[i] != ';') {
      return 0;
    }
    size_t len = i - 1;
    for (size_t k = 0; k < sizeof entities / sizeof *entities && !cp; k++) {
      if (strlen(entities[k].name) == len &&
          memcmp(entities[k].name, s + 1, len) == 0) {
        cp = entities[k].cp;
      }
    }
    if (!cp) {
      return 0;
    }
  }
  out[ctui_utf8_encode(cp, out)] = '\0';
  return i + 1;
}

static int name_char(char c) {
  return isalnum((unsigned char)c) || c == '-' || c == ':' || c == '_';
}

/* a style attribute's value hides its element: `display: none` or
 * `visibility: hidden` among its declarations (Wikidot's hidden help
 * strings, a page's script-shown boxes) */
static int style_hides(const char *v, size_t n) {
  static const char *const hides[][2] = {{"display", "none"},
                                         {"visibility", "hidden"}};
  for (size_t i = 0; i < n; i++) {
    if (i && v[i - 1] != ';' && v[i - 1] != ' ' && v[i - 1] != '\t' &&
        v[i - 1] != '\n') {
      continue;
    }
    for (size_t h = 0; h < sizeof hides / sizeof *hides; h++) {
      size_t pn = strlen(hides[h][0]), vn = strlen(hides[h][1]);
      if (n - i < pn || strncasecmp(v + i, hides[h][0], pn)) {
        continue;
      }
      size_t k = i + pn;
      while (k < n && (v[k] == ' ' || v[k] == '\t' || v[k] == '\n')) {
        k++;
      }
      if (k >= n || v[k++] != ':') {
        continue;
      }
      while (k < n && (v[k] == ' ' || v[k] == '\t' || v[k] == '\n')) {
        k++;
      }
      if (n - k >= vn && !strncasecmp(v + k, hides[h][1], vn) &&
          (n - k == vn || !name_char(v[k + vn]))) {
        return 1;
      }
    }
  }
  return 0;
}

size_t ctui_wm_markup_tag(const char *s, size_t n, MU_TAG *t) {
  memset(t, 0, sizeof *t);
  if (n < 3 || s[0] != '<') {
    return 0;
  }
  if (n >= 4 && memcmp(s, "<!--", 4) == 0) {
    for (size_t i = 4; i + 2 < n; i++) {
      if (memcmp(s + i, "-->", 3) == 0) {
        return i + 3;
      }
    }
    return n; /* an unclosed comment hides the rest, as in a browser */
  }
  size_t i = 1;
  if (s[1] == '!' || s[1] == '?') {
    while (i < n && s[i] != '>') {
      i++;
    }
    return i < n ? i + 1 : 0;
  }
  if (s[1] == '/') {
    t->close = 1;
    i = 2;
  }
  if (i >= n || !isalpha((unsigned char)s[i])) {
    return 0;
  }
  size_t k = 0;
  for (; i < n && name_char(s[i]); i++) {
    if (k + 1 < sizeof t->name) {
      t->name[k++] = (char)tolower((unsigned char)s[i]);
    } else {
      t->name[0] = '\0'; /* longer than any tag we know */
      k = sizeof t->name;
    }
  }
  if (k < sizeof t->name) {
    t->name[k] = '\0';
  }
  if (i < n && !(s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '/' ||
                 s[i] == '>')) {
    return 0;
  }
  /* attributes: name, name=value, name="value", name='value' */
  while (i < n) {
    while (i < n && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n')) {
      i++;
    }
    if (i < n && s[i] == '>') {
      return i + 1;
    }
    if (i + 1 < n && s[i] == '/' && s[i + 1] == '>') {
      t->self = 1;
      return i + 2;
    }
    size_t an = i;
    while (i < n && s[i] != '=' && s[i] != '>' && s[i] != ' ' && s[i] != '\t' &&
           s[i] != '\n' && !(s[i] == '/' && i + 1 < n && s[i + 1] == '>')) {
      i++;
    }
    if (i == an) {
      i++; /* a stray '/' or '=' */
      continue;
    }
    size_t alen = i - an;
    const char *v = NULL;
    size_t vlen = 0;
    if (i < n && s[i] == '=') {
      i++;
      if (i < n && (s[i] == '"' || s[i] == '\'')) {
        char q = s[i++];
        v = s + i;
        while (i < n && s[i] != q) {
          i++;
        }
        if (i >= n) {
          return 0;
        }
        vlen = (size_t)(s + i - v);
        i++;
      } else {
        v = s + i;
        while (i < n && s[i] != ' ' && s[i] != '\t' && s[i] != '\n' &&
               s[i] != '>') {
          i++;
        }
        vlen = (size_t)(s + i - v);
      }
    }
    if (alen == 6 && strncasecmp(s + an, "hidden", 6) == 0) {
      t->hidden = 1;
    }
    if (v == NULL) {
      continue;
    }
    if (alen == 11 && strncasecmp(s + an, "aria-hidden", 11) == 0 &&
        vlen == 4 && strncasecmp(v, "true", 4) == 0) {
      t->hidden = 1;
    }
    if (alen == 5 && strncasecmp(s + an, "style", 5) == 0 &&
        style_hides(v, vlen)) {
      t->hidden = 1;
    }
#define MU_ATTR(nm, field)                                                     \
  if (alen == sizeof nm - 1 && strncasecmp(s + an, nm, alen) == 0) {           \
    t->field = v;                                                              \
    t->field##_len = vlen;                                                     \
  }
    MU_ATTR("href", href)
    MU_ATTR("src", src)
    MU_ATTR("alt", alt)
    MU_ATTR("align", align)
    MU_ATTR("id", id)
    MU_ATTR("name", nm)
    MU_ATTR("role", role)
    MU_ATTR("class", cls)
    MU_ATTR("http-equiv", equiv)
    MU_ATTR("content", content)
    MU_ATTR("width", width)
    MU_ATTR("height", height)
    MU_ATTR("title", title)
    MU_ATTR("target", target)
    MU_ATTR("direction", direction)
    MU_ATTR("behavior", behavior)
#undef MU_ATTR
  }
  return 0;
}

int ctui_wm_markup_tag_style(const char *name, int *role) {
  static const struct {
    const char *name;
    int attr;
  } tags[] = {
      {"b", CTUI_ATTR_BOLD},        {"strong", CTUI_ATTR_BOLD},
      {"i", CTUI_ATTR_ITALIC},      {"em", CTUI_ATTR_ITALIC},
      {"cite", CTUI_ATTR_ITALIC},   {"var", CTUI_ATTR_ITALIC},
      {"u", CTUI_ATTR_UNDERLINE},   {"ins", CTUI_ATTR_UNDERLINE},
      {"s", CTUI_ATTR_STRIKE},      {"del", CTUI_ATTR_STRIKE},
      {"strike", CTUI_ATTR_STRIKE}, {"small", CTUI_ATTR_DIM},
      {"sub", CTUI_ATTR_DIM},       {"sup", CTUI_ATTR_DIM},
  };
  for (size_t i = 0; i < sizeof tags / sizeof *tags; i++) {
    if (strcmp(name, tags[i].name) == 0) {
      return tags[i].attr;
    }
  }
  if (strcmp(name, "code") == 0 || strcmp(name, "kbd") == 0 ||
      strcmp(name, "tt") == 0 || strcmp(name, "samp") == 0) {
    *role = CTUI_WM_MARKUP_CODE;
  }
  return 0;
}
