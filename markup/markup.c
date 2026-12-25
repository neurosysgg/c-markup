/* strdup, strndup, strncasecmp are POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/markup_internal.h"

#include "core/cell.h"
#include "core/utf8.h"
#include "json/buf.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

CMARKUP_MARKUP *cmarkup_new(void) {
  CMARKUP_MARKUP *markup = calloc(1, sizeof *markup);
  if (markup == NULL || (markup->root = cmarkup_node(NULL, MU_DOC)) == NULL) {
    free(markup);
    return NULL;
  }

  ctui_buf_add(&markup->text, "", 0);
  markup->img = -1;
  return markup;
}

MU_NODE *cmarkup_node(MU_NODE *parent, int type) {
  MU_NODE *node = calloc(1, sizeof *node);
  if (node == NULL) {
    return NULL;
  }

  node->type = type;
  node->parent = parent;
  node->open = 1;
  node->task = -1;
  node->space[0] = node->space[1] = -1;

  if (parent) {
    if (parent->nkids == parent->cap) {
      int cap = parent->cap ? parent->cap * 2 : 4;
      MU_NODE **grown = realloc(parent->kids, (size_t)cap * sizeof *grown);

      if (grown == NULL) {
        free(node);
        return NULL;
      }

      parent->kids = grown;
      parent->cap = cap;
    }

    parent->kids[parent->nkids++] = node;
  }

  return node;
}

void cmarkup_node_free(MU_NODE *node) {
  for (int i = 0; i < node->nkids; i++) {
    cmarkup_node_free(node->kids[i]);
  }

  free(node->kids);
  free(node->text.s);
  free(node->hues.s);
  free(node->linked.s);
  free(node->mtext);
  free(node);
}

int cmarkup_depth(const MU_NODE *node) {
  int depth = 0;
  for (; node; node = node->parent) {
    depth++;
  }

  return depth;
}

void cmarkup_free(CMARKUP_MARKUP *markup) {
  if (markup == NULL) {
    return;
  }

  cmarkup_node_free(markup->root);
  free(markup->text.s);
  free(markup->spans);

  for (int i = 0; i < markup->nlinks; i++) {
    free(markup->links[i]);
    free(markup->link_titles[i]);
    free(markup->link_targets[i]);
  }

  free(markup->links);
  free(markup->link_titles);
  free(markup->link_targets);

  for (int i = 0; i < markup->nrefs; i++) {
    free(markup->refs[i].label);
    free(markup->refs[i].url);
  }

  free(markup->refs);
  for (int i = 0; i < markup->nanchors; i++) {
    free(markup->anchors[i]);
  }

  free(markup->anchors);
  free(markup->anchor_span);
  free(markup->anchor_set);
  cmarkup_dom_free(markup->dom);
  free(markup->dom_span);
  free(markup->span_el);
  free(markup->grids);
  free(markup->live);

  for (int i = 0; i < markup->nimages; i++) {
    free(markup->images[i].src);
  }

  free(markup->ctls);
  for (int i = 0; i < markup->nmenus; i++) {
    for (int k = 0; k < markup->menus[i].nitems; k++) {
      free(markup->menus[i].items[k].label);
      free(markup->menus[i].items[k].href);
    }

    free(markup->menus[i].items);
  }

  free(markup->menus);
  free(markup->images);
  free(markup);
}

static char *decoded(const char *text, size_t len);

int cmarkup_px_attr(const char *text, size_t len, int *pct) {
  *pct = 0;
  long value = 0;
  size_t i = 0;

  while (i < len && (text[i] == ' ' || text[i] == '"' || text[i] == '\'')) {
    i++;
  }

  for (; i < len && text[i] >= '0' && text[i] <= '9' && value < 100000; i++) {
    value = value * 10 + (text[i] - '0');
  }

  while (i < len && (text[i] == '.' || (text[i] >= '0' && text[i] <= '9'))) {
    i++;
  }

  *pct = i < len && text[i] == '%';
  return (int)(*pct && value > 100 ? 100 : value);
}

int cmarkup_image(CMARKUP_MARKUP *markup, const char *src, size_t len) {
  if (markup->nimages >= INT16_MAX) {
    return -1;
  }

  if (markup->nimages == markup->images_cap) {
    int cap = markup->images_cap ? markup->images_cap * 2 : 8;
    CMARKUP_IMAGE *grown = realloc(markup->images, (size_t)cap * sizeof *grown);

    if (grown == NULL) {
      return -1;
    }

    markup->images = grown;
    markup->images_cap = cap;
  }

  char *url = decoded(src, len);
  if (url == NULL) {
    return -1;
  }

  markup->images[markup->nimages] = (CMARKUP_IMAGE){.src = url};
  return markup->nimages++;
}

int cmarkup_menus(const CMARKUP_MARKUP *markup, const CMARKUP_MENU **out) {
  *out = markup->menus;
  return markup->nmenus;
}

const CMARKUP_MENU *cmarkup_menu_of(const CMARKUP_MARKUP *markup, int link) {
  for (int i = 0; link >= 0 && i < markup->nmenus; i++) {
    if (markup->menus[i].link == link) {
      return &markup->menus[i];
    }
  }

  return NULL;
}

int cmarkup_images(const CMARKUP_MARKUP *markup, const CMARKUP_IMAGE **out) {
  *out = markup->images;
  return markup->nimages;
}

void cmarkup_iframe_text(CMARKUP_MARKUP *markup, int i) {
  if (i >= 0 && i < markup->nimages && markup->images[i].iframe) {
    markup->images[i].iframe = CMARKUP_IFRAME_TEXT;
  }
}

void cmarkup_iframe_rows(CMARKUP_MARKUP *markup, int i, int rows) {
  if (i >= 0 && i < markup->nimages && markup->images[i].iframe) {
    markup->images[i].rows = rows > 0 ? rows : 0;
  }
}

void cmarkup_image_size(CMARKUP_MARKUP *markup, int i, int w, int h) {
  if (i >= 0 && i < markup->nimages) {
    markup->images[i].nw = w > 0 ? w : 0;
    markup->images[i].nh = h > 0 ? h : 0;
    markup->images[i].failed = w <= 0 || h <= 0;
  }
}

static MU_SPAN *span_new(CMARKUP_MARKUP *markup) {
  if (markup->nspans == markup->spans_cap) {
    int cap = markup->spans_cap ? markup->spans_cap * 2 : 64;
    MU_SPAN *grown = realloc(markup->spans, (size_t)cap * sizeof *grown);

    if (grown == NULL) {
      return NULL;
    }

    markup->spans = grown;
    markup->spans_cap = cap;
  }

  return &markup->spans[markup->nspans++];
}

int cmarkup_leaf(CMARKUP_MARKUP *markup) {
  markup->leaf = markup->nspans;
  return markup->nspans;
}

void cmarkup_span(CMARKUP_MARKUP *markup, const char *text, size_t len,
                  int role, int attr, int link) {
  cmarkup_span_hue(markup, text, len, role, attr, link, 0);
}

void cmarkup_span_hue(CMARKUP_MARKUP *markup, const char *text, size_t len,
                      int role, int attr, int link, int hue) {
  if (len == 0) {
    return;
  }

  MU_SPAN *last =
      markup->nspans > markup->leaf ? &markup->spans[markup->nspans - 1] : NULL;
  int join = last && !last->brk && !markup->nojoin && last->role == role &&
             last->attr == attr && last->link == link && last->hue == hue &&
             last->ctl == markup->ctl && last->ctl_id == markup->ctl_id &&
             last->bg == markup->bg && last->img == markup->img &&
             last->off + last->len == markup->text.len;

  markup->nojoin = 0;
  ctui_buf_add(&markup->text, text, len);

  if (join) {
    last->len += (uint32_t)len;
    return;
  }

  MU_SPAN *span = span_new(markup);
  if (span) {
    *span = (MU_SPAN){.off = (uint32_t)(markup->text.len - len),
                      .len = (uint32_t)len,
                      .role = (uint8_t)role,
                      .attr = (uint16_t)attr,
                      .link = (int16_t)link,
                      .hue = (uint8_t)hue,
                      .ctl = (uint8_t)markup->ctl,
                      .ctl_id = (uint8_t)markup->ctl_id,
                      .bg = (uint8_t)markup->bg,
                      .img = (int16_t)markup->img};
  }
}

void cmarkup_break(CMARKUP_MARKUP *markup) {
  MU_SPAN *span = span_new(markup);
  if (span) {
    *span = (MU_SPAN){
        .off = (uint32_t)markup->text.len, .link = -1, .brk = 1, .img = -1};
  }
}

int cmarkup_link(CMARKUP_MARKUP *markup, const char *text, size_t len) {
  if (markup->nlinks >= INT16_MAX) {
    return -1;
  }

  if (markup->nlinks == markup->links_cap) {
    int cap = markup->links_cap ? markup->links_cap * 2 : 16;
    char **links = realloc(markup->links, (size_t)cap * sizeof *links);

    if (links == NULL) {
      return -1;
    }

    markup->links = links;
    char **titles = realloc(markup->link_titles, (size_t)cap * sizeof *titles);

    if (titles == NULL) {
      return -1;
    }

    markup->link_titles = titles;
    char **targets =
        realloc(markup->link_targets, (size_t)cap * sizeof *targets);

    if (targets == NULL) {
      return -1;
    }

    markup->link_targets = targets;
    markup->links_cap = cap;
  }

  char *url = decoded(text, len);
  if (url == NULL) {
    return -1;
  }

  markup->links[markup->nlinks] = url;
  markup->link_titles[markup->nlinks] = NULL;
  markup->link_targets[markup->nlinks] = NULL;

  return markup->nlinks++;
}

void cmarkup_link_target(CMARKUP_MARKUP *markup, int link, const char *text,
                         size_t len) {
  if (link < 0 || link >= markup->nlinks || markup->link_targets[link] ||
      !len) {
    return;
  }

  markup->link_targets[link] = decoded(text, len);
}

void cmarkup_link_title(CMARKUP_MARKUP *markup, int link, const char *text,
                        size_t len) {
  if (link < 0 || link >= markup->nlinks || markup->link_titles[link]) {
    return;
  }

  char *title = decoded(text, len);
  if (title == NULL) {
    return;
  }

  /* blanks folded, a tooltip's text on one line */
  size_t title_len = 0;
  for (size_t i = 0; title[i]; i++) {
    int blank = title[i] == ' ' || title[i] == '\t' || title[i] == '\n' ||
                title[i] == '\r';
    if (!blank) {
      title[title_len++] = title[i];
    }

    else if (title_len && title[title_len - 1] != ' ') {
      title[title_len++] = ' ';
    }
  }

  while (title_len && title[title_len - 1] == ' ') {
    title_len--;
  }

  title[title_len] = '\0';
  if (!title_len) {
    free(title);
    return;
  }

  markup->link_titles[link] = title;
}

/* text[0..len) with its entities decoded, malloc'd; NULL without memory */
static char *decoded(const char *text, size_t len) {
  CTUI_BUF buf = {0};
  ctui_buf_add(&buf, "", 0);

  for (size_t i = 0; i < len;) {
    char entity[8];
    size_t entity_len =
        text[i] == '&' ? cmarkup_entity(text + i, len - i, entity) : 0;

    if (entity_len) {
      ctui_buf_add(&buf, entity, strlen(entity));
      i += entity_len;
    }

    else {
      ctui_buf_add(&buf, text + i, 1);
      i++;
    }
  }

  return buf.s;
}

static uint32_t id_hash(const char *text) {
  uint32_t hash = 2166136261u;
  for (; *text; text++) {
    hash = (hash ^ (unsigned char)*text) * 16777619u;
  }

  return hash;
}

/* id's slot in the set: where it is, or the free one it would go in */
static int anchor_slot(const CMARKUP_MARKUP *markup, const char *id) {
  uint32_t mask = (uint32_t)markup->anchor_set_cap - 1;
  for (uint32_t i = id_hash(id) & mask;; i = (i + 1) & mask) {
    int anchor = markup->anchor_set[i];
    if (anchor == 0 || !strcmp(markup->anchors[anchor - 1], id)) {
      return (int)i;
    }
  }
}

static int anchor_has(const CMARKUP_MARKUP *markup, const char *id) {
  return markup->anchor_set_cap &&
         markup->anchor_set[anchor_slot(markup, id)] != 0;
}

/* the set grown to hold one more: 0, or -1 without memory */
static int anchor_set_grow(CMARKUP_MARKUP *markup) {
  if ((markup->nanchors + 1) * 2 <= markup->anchor_set_cap) {
    return 0;
  }

  int cap = markup->anchor_set_cap ? markup->anchor_set_cap * 2 : 64;
  int *set = calloc((size_t)cap, sizeof *set);

  if (!set) {
    return -1;
  }

  free(markup->anchor_set);
  markup->anchor_set = set;
  markup->anchor_set_cap = cap;

  for (int i = 0; i < markup->nanchors; i++) {
    markup->anchor_set[anchor_slot(markup, markup->anchors[i])] = i + 1;
  }

  return 0;
}

static void anchor_add(CMARKUP_MARKUP *markup, char *id, int span) {
  if (!id || !id[0] || anchor_has(markup, id) || anchor_set_grow(markup) != 0) {
    free(id);
    return;
  }

  if (markup->nanchors == markup->anchors_cap) {
    int cap = markup->anchors_cap ? markup->anchors_cap * 2 : 16;
    char **anchors = realloc(markup->anchors, (size_t)cap * sizeof *anchors);

    if (anchors) {
      markup->anchors = anchors;
    }

    int *spans = anchors
                     ? realloc(markup->anchor_span, (size_t)cap * sizeof *spans)
                     : NULL;
    if (!spans) {
      free(id);
      return;
    }

    markup->anchor_span = spans;
    markup->anchors_cap = cap;
  }

  markup->anchors[markup->nanchors] = id;
  markup->anchor_set[anchor_slot(markup, id)] = markup->nanchors + 1;
  markup->anchor_span[markup->nanchors++] = span;
}

void cmarkup_anchor(CMARKUP_MARKUP *markup, const char *text, size_t len) {
  while (len > 0 && (*text == ' ' || *text == '\t' || *text == '\n')) {
    text++;
    len--;
  }

  while (len > 0 && (text[len - 1] == ' ' || text[len - 1] == '\t' ||
                     text[len - 1] == '\n')) {
    len--;
  }

  if (len == 0 || len > 512) {
    return;
  }

  anchor_add(markup, decoded(text, len), markup->nspans);
  markup->nojoin = 1;
}

void cmarkup_slug(CMARKUP_MARKUP *markup, int first_span) {
  CTUI_BUF buf = {0};
  ctui_buf_add(&buf, "", 0);

  for (int i = first_span; i < markup->nspans && buf.len < 400; i++) {
    const char *text = markup->text.s + markup->spans[i].off;
    for (uint32_t k = 0; k < markup->spans[i].len; k++) {
      unsigned char ch = (unsigned char)text[k];
      if (ch >= 0x80 || isalnum(ch) || ch == '-' || ch == '_') {
        char lower = (char)(ch < 0x80 ? tolower(ch) : ch);
        ctui_buf_add(&buf, &lower, 1);
      }

      else if (ch == ' ') {
        ctui_buf_add(&buf, "-", 1);
      }
    }
  }

  if (!buf.s || !buf.s[0]) {
    free(buf.s);
    return;
  }

  char *id = buf.s;
  for (int k = 1; anchor_has(markup, id) && k < 1000; k++) {
    char *next = malloc(buf.len + 8);
    if (!next) {
      free(id);
      return;
    }

    snprintf(next, buf.len + 8, "%s-%d", buf.s, k);
    if (id != buf.s) {
      free(id);
    }

    id = next;
  }

  if (id != buf.s) {
    free(buf.s);
  }

  anchor_add(markup, id, first_span);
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

size_t cmarkup_entity(const char *text, size_t len, char out[8]) {
  if (len < 3 || text[0] != '&') {
    return 0;
  }

  size_t i = 1;
  uint32_t codepoint = 0;

  if (text[1] == '#') {
    int hex = len > 2 && (text[2] == 'x' || text[2] == 'X');
    i = hex ? 3 : 2;
    size_t start = i;

    while (i < len && i - start < 7 &&
           (hex ? isxdigit((unsigned char)text[i])
                : isdigit((unsigned char)text[i]))) {
      int digit = isdigit((unsigned char)text[i])
                      ? text[i] - '0'
                      : (tolower((unsigned char)text[i]) - 'a' + 10);
      codepoint = codepoint * (hex ? 16 : 10) + (uint32_t)digit;
      i++;
    }

    if (i == start || i >= len || text[i] != ';') {
      return 0;
    }

    if (codepoint == 0 || codepoint > 0x10ffff ||
        (codepoint >= 0xd800 && codepoint <= 0xdfff)) {
      codepoint = 0xfffd;
    }
  }

  else {
    while (i < len && i < 10 && isalnum((unsigned char)text[i])) {
      i++;
    }

    if (i >= len || text[i] != ';') {
      return 0;
    }

    size_t name_len = i - 1;
    for (size_t k = 0; k < sizeof entities / sizeof *entities && !codepoint;
         k++) {
      if (strlen(entities[k].name) == name_len &&
          memcmp(entities[k].name, text + 1, name_len) == 0) {
        codepoint = entities[k].cp;
      }
    }

    if (!codepoint) {
      return 0;
    }
  }

  out[ctui_utf8_encode(codepoint, out)] = '\0';
  return i + 1;
}

static int name_char(char ch) {
  return isalnum((unsigned char)ch) || ch == '-' || ch == ':' || ch == '_';
}

size_t cmarkup_tag(const char *text, size_t len, MU_TAG *tag) {
  memset(tag, 0, sizeof *tag);
  if (len < 3 || text[0] != '<') {
    return 0;
  }

  if (len >= 4 && memcmp(text, "<!--", 4) == 0) {
    for (size_t i = 4; i + 2 < len; i++) {
      if (memcmp(text + i, "-->", 3) == 0) {
        return i + 3;
      }
    }

    return len; /* an unclosed comment hides the rest, as in a browser */
  }

  size_t i = 1;
  if (text[1] == '!' || text[1] == '?') {
    while (i < len && text[i] != '>') {
      i++;
    }

    return i < len ? i + 1 : 0;
  }

  if (text[1] == '/') {
    tag->close = 1;
    i = 2;
  }

  if (i >= len || !isalpha((unsigned char)text[i])) {
    return 0;
  }

  size_t name_len = 0;
  for (; i < len && name_char(text[i]); i++) {
    if (name_len + 1 < sizeof tag->name) {
      tag->name[name_len++] = (char)tolower((unsigned char)text[i]);
    }

    else {
      tag->name[0] = '\0'; /* longer than any tag we know */
      name_len = sizeof tag->name;
    }
  }

  if (name_len < sizeof tag->name) {
    tag->name[name_len] = '\0';
  }

  if (i < len && !(text[i] == ' ' || text[i] == '\t' || text[i] == '\n' ||
                   text[i] == '/' || text[i] == '>')) {
    return 0;
  }

  /* attributes: name, name=value, name="value", name='value' */
  while (i < len) {
    while (i < len && (text[i] == ' ' || text[i] == '\t' || text[i] == '\n')) {
      i++;
    }

    if (i < len && text[i] == '>') {
      return i + 1;
    }

    if (i + 1 < len && text[i] == '/' && text[i + 1] == '>') {
      tag->self = 1;
      return i + 2;
    }

    size_t name_at = i;
    while (i < len && text[i] != '=' && text[i] != '>' && text[i] != ' ' &&
           text[i] != '\t' && text[i] != '\n' &&
           !(text[i] == '/' && i + 1 < len && text[i + 1] == '>')) {
      i++;
    }

    if (i == name_at) {
      i++; /* a stray '/' or '=' */
      continue;
    }

    size_t name_size = i - name_at;
    const char *value = NULL;
    size_t value_len = 0;

    if (i < len && text[i] == '=') {
      i++;
      if (i < len && (text[i] == '"' || text[i] == '\'')) {
        char quote = text[i++];
        value = text + i;

        while (i < len && text[i] != quote) {
          i++;
        }

        if (i >= len) {
          return 0;
        }

        value_len = (size_t)(text + i - value);
        i++;
      }

      else {
        value = text + i;
        while (i < len && text[i] != ' ' && text[i] != '\t' &&
               text[i] != '\n' && text[i] != '>') {
          i++;
        }

        value_len = (size_t)(text + i - value);
      }
    }

    if (value == NULL) {
      continue;
    }
#define MU_ATTR(nm, field)                                                     \
  if (name_size == sizeof nm - 1 &&                                            \
      strncasecmp(text + name_at, nm, name_size) == 0) {                       \
    tag->field = value;                                                        \
    tag->field##_len = value_len;                                              \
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

int cmarkup_tag_style(const char *name, int *role) {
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
    *role = CMARKUP_CODE;
  }

  return 0;
}
