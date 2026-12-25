/* strcasestr */
#define _GNU_SOURCE

#include "markup/log.h"
#include "markup/markup_internal.h"

#include "json/buf.h"
#include "json/json.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Reader mode: a web page's content without what's around it. The page's
 * element tree (dom.h), styled by its sheets (the cascade: what they hide
 * is chrome too), becomes a flat element list (each with its parent,
 * where it opens and closes, its text and link text); the content is then
 * an <article> if the page has exactly one, else <main> / role=main, else
 * the element Readability's way scores highest (paragraphs of 25+
 * characters scoring their parent, half that the grandparent; class/id
 * words and link density weighing in), with its siblings that score close
 * to it. Its HTML is copied out without the chrome inside it (nav, aside,
 * footer, forms and buttons, hidden things, comment sections) and parsed
 * as usual, the page's <style>s in front: html.c never sees the rest of
 * the page. */

enum {
  EL_DROP = 1,    /* chrome: left out of the content */
  EL_HEADING = 2, /* holds an h1/h2 */
  EL_H1 = 4,      /* holds an h1 */
  EL_POS = 8,     /* class/id says content */
  EL_NEG = 16,    /* class/id says chrome */
  EL_MAIN = 32,   /* <main>, role=main */
};

typedef struct {
  int parent;
  int node;                       /* the tree's */
  size_t open, inner, end, close; /* <x ...>, its content, </x>, after */
  char name[12];
  unsigned flags;
  long own, text, links, commas; /* text: own + the children's */
  double score;
} EL;

typedef struct {
  const char *s;
  size_t n;
  EL *el;
  int nel, cap;
  CMARKUP_PAGE *info;
  CTUI_BUF head; /* the page's <style>s and <link>s, in its order */
  /* j0: the text a reader sees (letters and digits outside the head,
   * <noscript>, <template>), inline script bytes, scripts linked */
  long seen, js, js_src;
  int frames; /* frameset, frame, iframe: their pages are its text */
  int media;  /* img, picture, video: pictures are something to see */
  /* what its ld+json islands say: what the metas leave open, after */
  char about[256], by[128], blurb[512];
} R;

#define MAX_ELEMENTS (1 << 18)

static int is_in(const char *name, const char *const *list) {
  for (; *list; list++) {
    if (!strcmp(name, *list)) {
      return 1;
    }
  }

  return 0;
}

static const char *const voids[] = {
    "area", "base", "br",    "col",    "embed", "hr",  "img",    "input",
    "link", "meta", "param", "source", "track", "wbr", "keygen", NULL};
static const char *const chrome[] = {"nav",      "aside",  "footer", "form",
                                     "button",   "svg",    "math",   "input",
                                     "select",   "iframe", "dialog", "menu",
                                     "noscript", "object", "embed",  NULL};
/* roles that are chrome (banner only without a heading: an article's
 * header can hold its title) */
static const char *const chrome_roles[] = {
    "navigation", "complementary", "contentinfo", "search",  "menu",
    "menubar",    "dialog",        "alertdialog", "toolbar", NULL};
static const char *const positive[] = {"article", "body",  "content", "entry",
                                       "main",    "page",  "post",    "text",
                                       "blog",    "story", "prose",   NULL};
static const char *const negative[] = {
    "comment", "footer", "footnote", "sidebar", "widget", "share", "social",
    "related", "nav", "menu", "promo", "sponsor", "advert", "banner", "cookie",
    "newsletter", "subscribe", "breadcrumb", "pagination", "popup", "modal",
    "masthead", "skip",
    /* MediaWiki's: the language menu, [edit], categories, navboxes */
    "dropdown", "portlet", "editsection", "catlinks", "noprint", "printfooter",
    /* Sphinx's ¶ after each heading */
    "headerlink", NULL};

/* any word of list inside value[0..len) (any case) */
static int mentions(const char *value, size_t len, const char *const *list) {
  for (; *list; list++) {
    size_t word_len = strlen(*list);
    for (size_t i = 0; i + word_len <= len; i++) {
      if (!strncasecmp(value + i, *list, word_len)) {
        return 1;
      }
    }
  }

  return 0;
}

/* where the start tag at text[at] ends: past its '>' (a quoted value's
 * skipped), at most len */
static size_t tag_end(const char *text, size_t len, size_t at) {
  char quote = 0;
  char prev = 0;

  for (size_t i = at + 1; i < len; i++) {
    char ch = text[i];
    if (quote) {
      quote = ch == quote ? 0 : quote;
      continue;
    }

    if ((ch == '"' || ch == '\'') && prev == '=') {
      quote = ch;
    }

    else if (ch == '>') {
      return i + 1;
    }

    if (ch != ' ' && ch != '\t' && ch != '\n' && ch != '\r') {
      prev = ch;
    }
  }

  return len;
}

/* where an element's content ends: its end tag's "</name" when it has
 * one, else close (the end of its last child) */
static size_t content_end(const CMARKUP_DOM *dom, int node, size_t inner,
                          size_t close) {
  const char *src = dom->src;
  const char *name = cmarkup_dom_name(dom, node);
  size_t name_len = strlen(name);

  if (close < inner + name_len + 3 || src[close - 1] != '>') {
    return close;
  }

  for (size_t i = close - 1; i > inner; i--) {
    if (src[i] == '<') {
      return src[i + 1] == '/' && !strncasecmp(src + i + 2, name, name_len)
                 ? i
                 : close;
    }
  }

  return close;
}

/* an attribute as written (entities and all), its length into *raw_len; NULL
 * if node has none by that name */
static const char *attr_raw(const CMARKUP_DOM *dom, int node, const char *name,
                            size_t *raw_len) {
  const CMARKUP_DOM_NODE *record = &dom->nodes[node];
  for (uint32_t i = record->attr; i < record->attr + record->nattr; i++) {
    if (!strcmp(dom->pool.s + dom->attrs[i].name, name)) {
      *raw_len = dom->attrs[i].raw_len;
      return dom->src + dom->attrs[i].raw;
    }
  }

  return NULL;
}

/* element node as an EL under parent (an EL, -1 none), dropped as chrome
 * when its name, role or attributes say so or the page's styles (styles:
 * NULL without) hide it; its index, -1 past the limit */
static int open_el(R *page, const CMARKUP_DOM *dom, int node, const char *name,
                   int parent, const CMARKUP_CSS_STYLES *styles, int widget) {
  if (page->nel >= MAX_ELEMENTS) {
    return -1;
  }

  if (page->nel == page->cap) {
    int cap = page->cap ? page->cap * 2 : 256;
    EL *grown = realloc(page->el, (size_t)cap * sizeof *grown);

    if (!grown) {
      return -1;
    }

    page->el = grown;
    page->cap = cap;
  }

  const CMARKUP_DOM_NODE *record = &dom->nodes[node];
  EL *el = &page->el[page->nel];

  memset(el, 0, sizeof *el);
  el->parent = parent;
  el->node = node;
  el->open = record->off;
  el->close = record->off + record->len;
  el->inner = tag_end(dom->src, el->close, el->open);
  el->end = content_end(dom, node, el->inner, el->close);
  snprintf(el->name, sizeof el->name, "%s", name);
  const char *role = cmarkup_dom_attr(dom, node, "role");
  const char *aria = cmarkup_dom_attr(dom, node, "aria-hidden");
  /* a site widget's part (its tab bar, a folded log, another tab's
   * panel) is the widget's to show, not chrome; inside a hidden one, only
   * an element's own display hides it */
  int part = cmarkup_widget_part(dom, node) > 0;
  int unseen =
      styles && node < styles->n &&
      (styles->el[node].gone || styles->el[node].hidden) &&
      (!widget || (!part && styles->el[node].display == CMARKUP_CSS_NONE));

  if ((is_in(name, chrome) && !part) || unseen ||
      cmarkup_dom_attr(dom, node, "hidden") ||
      (aria && !strcasecmp(aria, "true")) ||
      (role && mentions(role, strlen(role), chrome_roles))) {
    el->flags |= EL_DROP;
  }

  if (!strcmp(name, "main") || (role && !strcasecmp(role, "main"))) {
    el->flags |= EL_MAIN;
  }

  if (name[0] == 'h' && (name[1] == '1' || name[1] == '2') && !name[2]) {
    el->flags |= EL_HEADING | (name[1] == '1' ? EL_H1 : 0);
  }

  for (int k = 0; k < 2; k++) {
    const char *value = cmarkup_dom_attr(dom, node, k ? "id" : "class");
    size_t value_len = value ? strlen(value) : 0;

    if (value_len && mentions(value, value_len, positive)) {
      el->flags |= EL_POS;
    }

    if (value_len && mentions(value, value_len, negative) && !part) {
      el->flags |= EL_NEG;
    }
  }

  return page->nel++;
}

/* text[0..len) into el's counts (in_link: inside an <a>) */
static void text_in(R *page, int el, const char *text, size_t len,
                    int in_link) {
  if (el < 0) {
    return;
  }

  long chars = 0;
  long commas = 0;
  int space = 1;

  for (size_t i = 0; i < len; i++) {
    char ch = text[i];
    if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f') {
      chars += !space;
      space = 1;
    }

    else {
      /* a UTF-8 character counts once */
      chars += ((unsigned char)ch & 0xc0) != 0x80;
      commas += ch == ',';
      space = 0;
    }
  }

  page->el[el].own += chars;
  page->el[el].commas += commas;

  if (in_link) {
    page->el[el].links += chars;
  }
}

/* text[0..len) as the page's title: entities decoded, blanks collapsed */
static void title_of(R *page, const char *text, size_t len) {
  if (!page->info || page->info->title[0]) {
    return;
  }

  char *out = page->info->title;
  size_t out_len = 0;
  size_t cap = sizeof page->info->title;
  int space = 1;

  for (size_t i = 0; i < len && out_len + 8 < cap;) {
    char entity[8];
    size_t entity_len =
        text[i] == '&' ? cmarkup_entity(text + i, len - i, entity) : 0;

    if (entity_len) {
      size_t decoded_len = strlen(entity);
      memcpy(out + out_len, entity, decoded_len);
      out_len += decoded_len;
      i += entity_len;
      space = 0;
    }

    else if (text[i] == ' ' || text[i] == '\t' || text[i] == '\n' ||
             text[i] == '\r') {
      if (!space) {
        out[out_len++] = ' ';
      }

      space = 1;
      i++;
    }

    else {
      out[out_len++] = text[i++];
      space = 0;
    }
  }

  while (out_len > 0 && out[out_len - 1] == ' ') {
    out_len--;
  }

  out[out_len] = '\0';
}

/* <meta http-equiv=refresh content="0; url=/x">: the URL, when it comes
 * within 10 s (a page that moved; a slower one is a page reloading
 * itself) */
static void refresh_of(R *page, const char *value, size_t len) {
  char copy[2048];
  if (len == 0 || len >= sizeof copy) {
    return;
  }

  memcpy(copy, value, len);
  copy[len] = '\0';
  char *end;
  long secs = strtol(copy, &end, 10);

  if (end == copy || secs > 10) {
    return;
  }

  char *url = strcasestr(end, "url");
  if (!url) {
    return;
  }

  url += 3;
  while (*url == ' ' || *url == '=') {
    url++;
  }

  char quote = *url == '"' || *url == '\'' ? *url++ : 0;
  size_t url_len = 0;

  while (url[url_len] && url[url_len] != quote &&
         url_len + 1 < sizeof page->info->refresh) {
    url_len++;
  }

  while (url_len > 0 && (url[url_len - 1] == ' ' || url[url_len - 1] == ';')) {
    url_len--;
  }

  memcpy(page->info->refresh, url, url_len);
  page->info->refresh[url_len] = '\0';
}

/* --- j0: what an app's metadata says about it --- */

/* text into out (cap bytes) unless it has something: blanks folded, cut at a
 * character's start */
static void about_set(char *out, size_t cap, const char *text) {
  if (!text || out[0]) {
    return;
  }

  size_t out_len = 0;
  int space = 1;

  for (; *text && out_len + 1 < cap; text++) {
    int blank = *text == ' ' || *text == '\t' || *text == '\n' || *text == '\r';
    if (!(blank && space)) {
      out[out_len++] = blank ? ' ' : *text;
    }

    space = blank;
  }

  if (*text && ((unsigned char)*text & 0xc0) == 0x80) {
    /* cut inside a character: back to its start */
    while (out_len > 0 && ((unsigned char)out[out_len - 1] & 0xc0) == 0x80) {
      out_len--;
    }

    out_len -= out_len > 0 && ((unsigned char)out[out_len - 1] & 0x80);
  }

  while (out_len > 0 && out[out_len - 1] == ' ') {
    out_len--;
  }

  out[out_len] = '\0';
}

/* a name: a string, or an object's "name" (an array: its first) */
static const char *name_of(const CTUI_JSON *value) {
  if (value && value->type == CTUI_JSON_ARRAY) {
    value = value->count ? &value->items[0] : NULL;
  }

  if (value && value->type == CTUI_JSON_OBJECT) {
    value = ctui_json_get(value, "name");
  }

  return value && value->type == CTUI_JSON_STRING ? value->string : NULL;
}

/* schema.org's objects in an ld+json value: an Article's headline, a
 * ProfilePage's person, a Product's name; by whom; its description */
static void island(R *page, const CTUI_JSON *value, int depth) {
  if (!value || depth > 4) {
    return;
  }

  if (value->type == CTUI_JSON_ARRAY) {
    for (int i = 0; i < value->count; i++) {
      island(page, &value->items[i], depth + 1);
    }

    return;
  }

  if (value->type != CTUI_JSON_OBJECT) {
    return;
  }

  const CTUI_JSON *graph = ctui_json_get(value, "@graph");
  if (graph) {
    island(page, graph, depth + 1);
    return;
  }

  const CTUI_JSON *who = ctui_json_get(value, "mainEntity");
  const char *head = ctui_json_str(ctui_json_get(value, "headline"), NULL);

  about_set(page->about, sizeof page->about,
            head ? head
                 : ctui_json_str(ctui_json_get(value, "name"), name_of(who)));
  about_set(page->by, sizeof page->by, name_of(ctui_json_get(value, "author")));
  about_set(
      page->blurb, sizeof page->blurb,
      ctui_json_str(ctui_json_get(value, "description"),
                    who ? ctui_json_str(ctui_json_get(who, "description"), NULL)
                        : NULL));
}

/* og:title, og:description, description, author */
static void metas(R *page, const CMARKUP_DOM *dom, int node) {
  const char *key = cmarkup_dom_attr(dom, node, "property");
  key = key ? key : cmarkup_dom_attr(dom, node, "name");
  const char *value = cmarkup_dom_attr(dom, node, "content");

  if (!key || !value || !page->info) {
    return;
  }

  CMARKUP_PAGE *info = page->info;
  if (!strcasecmp(key, "og:title")) {
    about_set(info->about, sizeof info->about, value);
  }

  else if (!strcasecmp(key, "og:description") ||
           !strcasecmp(key, "description")) {
    about_set(info->blurb, sizeof info->blurb, value);
  }

  else if (!strcasecmp(key, "author")) {
    about_set(info->by, sizeof info->by, value);
  }
}

/* a <script>: linked, counted, or a data island read */
static void script_of(R *page, const CMARKUP_DOM *dom, int node) {
  const CMARKUP_DOM_NODE *record = &dom->nodes[node];
  const char *type = cmarkup_dom_attr(dom, node, "type");

  if (cmarkup_dom_attr(dom, node, "src")) {
    page->js_src++;
    return;
  }

  size_t len = record->first >= 0 ? dom->nodes[record->first].len : 0;
  if (type && !strcasecmp(type, "application/ld+json") && len && page->info &&
      len < (1 << 20)) {
    char *json = malloc(len + 1);
    if (json) {
      memcpy(json, dom->src + dom->nodes[record->first].off, len);
      json[len] = '\0';
      char err[64];
      CTUI_JSON *value = ctui_json_parse(json, err, sizeof err);

      island(page, value, 0);
      ctui_json_free(value);
      free(json);
    }
  }

  else if (!type || !*type || strcasestr(type, "javascript") ||
           !strcasecmp(type, "module")) {
    page->js += (long)len;
  }
}

/* what element node says about the page (its title, <base>, a meta
 * refresh) and, with heads, its <style>s and <link>s, into page */
static void info_of(R *page, const CMARKUP_DOM *dom, int node, const char *name,
                    int heads) {
  if (!dom->src) {
    return;
  }

  const CMARKUP_DOM_NODE *record = &dom->nodes[node];
  size_t len = 0;
  const char *value;

  if (heads && !strcmp(name, "link")) {
    ctui_buf_add(&page->head, dom->src + record->off, record->len);
  }

  else if (heads && !strcmp(name, "style")) {
    size_t inner = tag_end(dom->src, record->off + record->len, record->off);
    size_t end = content_end(dom, node, inner, record->off + record->len);

    ctui_buf_add(&page->head, dom->src + record->off, end - record->off);
    ctui_buf_add(&page->head, "</style>", 8);
  }

  if (!page->info) {
    return;
  }

  /* svg's <title> isn't the page's: that one is raw text */
  if (!strcmp(name, "title") && record->raw && record->first >= 0) {
    title_of(page, dom->src + dom->nodes[record->first].off,
             dom->nodes[record->first].len);
  }

  if (!strcmp(name, "base")) {
    if (!page->info->target[0] &&
        (value = attr_raw(dom, node, "target", &len)) && len &&
        len < sizeof page->info->target) {
      memcpy(page->info->target, value, len);
      page->info->target[len] = '\0';
    }

    if (!page->info->base[0] && (value = attr_raw(dom, node, "href", &len)) &&
        len && len < sizeof page->info->base) {
      memcpy(page->info->base, value, len);
      page->info->base[len] = '\0';
    }
  }

  if (!heads && !strcmp(name, "meta")) {
    metas(page, dom, node);
  }

  else if (!heads && !strcmp(name, "script")) {
    script_of(page, dom, node);
  }

  const char *equiv = cmarkup_dom_attr(dom, node, "http-equiv");
  if (!strcmp(name, "meta") && !page->info->refresh[0] && equiv &&
      !strcasecmp(equiv, "refresh") &&
      (value = attr_raw(dom, node, "content", &len))) {
    refresh_of(page, value, len);
  }
}

/* the page's elements as ELs, in document order (a parent before its
 * children), their text counted: the void ones left out, script, style
 * and foreign (svg, math) text not counted; styles: the page's styles (NULL:
 * none). info only: what the page says, no ELs */
static void scan(R *page, const CMARKUP_DOM *dom,
                 const CMARKUP_CSS_STYLES *styles, int info_only) {
  enum { IN_LINK = 1, NO_TEXT = 2, IN_WIDGET = 4, QUIET = 8 };
  int *el_of = malloc(sizeof *el_of * (size_t)dom->nnodes);
  unsigned char *flags = calloc((size_t)dom->nnodes, 1);

  if (!el_of || !flags) {
    free(el_of);
    free(flags);
    return;
  }

  for (int i = 0; i < dom->nnodes; i++) {
    const CMARKUP_DOM_NODE *record = &dom->nodes[i];
    int parent =
        record->parent >= 0 && record->parent < i ? record->parent : -1;

    el_of[i] = -1;
    flags[i] = parent >= 0 ? flags[parent] : 0;
    int parent_el = parent >= 0 ? el_of[parent] : -1;

    if (record->type == CMARKUP_DOM_TEXT) {
      if (!info_only && !(flags[i] & NO_TEXT) &&
          !(parent >= 0 && dom->nodes[parent].raw)) {
        text_in(page, parent_el, dom->src + record->off, record->len,
                flags[i] & IN_LINK);
      }

      for (uint32_t k = 0;
           info_only && !(flags[i] & (NO_TEXT | QUIET)) &&
           !(parent >= 0 && dom->nodes[parent].raw) && k < record->len;
           k++) {
        page->seen += isalnum((unsigned char)dom->src[record->off + k]) != 0 ||
                      ((unsigned char)dom->src[record->off + k] & 0xc0) == 0xc0;
      }

      continue;
    }

    if (record->type != CMARKUP_DOM_ELEM) {
      continue;
    }

    const char *name = cmarkup_dom_name(dom, i);
    info_of(page, dom, i, name, !info_only);
    flags[i] |= !strcmp(name, "head") || !strcmp(name, "noscript") ||
                        !strcmp(name, "template")
                    ? QUIET
                    : 0;

    if (info_only) {
      if (!(flags[i] & QUIET)) {
        page->frames += !strcmp(name, "frameset") || !strcmp(name, "frame") ||
                        !strcmp(name, "iframe");
        page->media += !strcmp(name, "img") || !strcmp(name, "picture") ||
                       !strcmp(name, "video");
      }

      continue;
    }

    flags[i] |= !strcmp(name, "a") ? IN_LINK : 0;
    flags[i] |= !strcmp(name, "svg") || !strcmp(name, "math") ? NO_TEXT : 0;
    flags[i] |= styles && cmarkup_widget_part(dom, i) > 0 &&
                        !styles->el[cmarkup_widget_part(dom, i)].gone
                    ? IN_WIDGET
                    : 0;
    /* a void one (or one past the limit): its parent's */
    int el = is_in(name, voids) ? -1
                                : open_el(page, dom, i, name, parent_el, styles,
                                          (flags[i] & IN_WIDGET) != 0);

    el_of[i] = el >= 0 ? el : parent_el;
  }

  free(el_of);
  free(flags);
}

/* whether el, inside the content, is left out */
static int left_out(const EL *el) {
  if (el->flags & EL_DROP) {
    return 1;
  }

  if (!strcmp(el->name, "header") && !(el->flags & EL_HEADING)) {
    return 1;
  }

  /* comments, share bars, related links: unless a word says content too
   * ("content-with-sidebar") */
  return (el->flags & EL_NEG) && !(el->flags & EL_POS);
}

/* totals up the tree (a child's index is always past its parent's) and
 * the paragraphs' scores into their parents */
static void score(R *page) {
  for (int i = 0; i < page->nel; i++) {
    page->el[i].text = page->el[i].own;
  }

  for (int i = page->nel - 1; i > 0; i--) {
    EL *el = &page->el[i];
    if (el->parent >= 0) {
      EL *parent = &page->el[el->parent];
      parent->text += el->text;
      parent->links += el->links;
      parent->commas += el->commas;

      /* a heading in chrome (a site name's h1 in its nav) isn't one */
      if (!left_out(el)) {
        parent->flags |= el->flags & (EL_HEADING | EL_H1);
      }
    }
  }

  for (int i = 0; i < page->nel; i++) {
    EL *el = &page->el[i];
    int para = !strcmp(el->name, "p") || !strcmp(el->name, "pre") ||
               !strcmp(el->name, "td") ||
               (!strcmp(el->name, "div") && el->own >= 25);

    if (!para || el->text < 25 || (el->flags & EL_DROP)) {
      continue;
    }

    double points =
        1 + (double)el->commas + (el->text / 100 > 3 ? 3 : el->text / 100);
    int parent_i = el->parent;

    if (parent_i >= 0) {
      page->el[parent_i].score += points;
      if (page->el[parent_i].parent >= 0) {
        page->el[page->el[parent_i].parent].score += points / 2;
      }
    }
  }

  for (int i = 0; i < page->nel; i++) {
    EL *el = &page->el[i];
    if (el->score <= 0) {
      continue;
    }

    const char *name = el->name;
    el->score += !strcmp(name, "div") || !strcmp(name, "article") ? 5
                 : !strcmp(name, "pre") || !strcmp(name, "td") ||
                         !strcmp(name, "blockquote")
                     ? 3
                 : !strcmp(name, "form") || !strcmp(name, "ol") ||
                         !strcmp(name, "ul") || !strcmp(name, "li")
                     ? -3
                     : 0;
    el->score += (el->flags & EL_POS) ? 25 : 0;
    el->score -= (el->flags & EL_NEG) ? 25 : 0;
    double density = el->text > 0 ? (double)el->links / (double)el->text : 0;

    el->score *= 1 - density;
  }
}

/* inside chosen (an ancestor of i, or i itself) */
static int within(const R *page, int i, int chosen) {
  for (; i >= 0; i = page->el[i].parent) {
    if (i == chosen) {
      return 1;
    }
  }

  return 0;
}

/* element top's content into buf, its chrome left out */
static void copy_out(const R *page, int top, int whole, CTUI_BUF *buf) {
  const EL *top_el = &page->el[top];
  size_t at = top_el->inner;

  if (whole) {
    ctui_buf_add(buf, page->s + top_el->open, top_el->inner - top_el->open);
  }

  for (int i = top + 1; i < page->nel && page->el[i].open < top_el->end; i++) {
    const EL *el = &page->el[i];
    if (el->open < at || !left_out(el) || !within(page, i, top)) {
      continue;
    }

    ctui_buf_add(buf, page->s + at, el->open - at);
    at = el->close > el->open ? el->close : el->open;

    if (at > top_el->end) {
      at = top_el->end;
    }
  }

  if (top_el->end > at) {
    ctui_buf_add(buf, page->s + at, top_el->end - at);
  }

  if (whole) {
    ctui_buf_add(buf, page->s + top_el->end, top_el->close - top_el->end);
  }

  ctui_buf_add(buf, "\n", 1);
}

/* the content: its elements (in document order) into pick; how many */
static int choose(R *page, int *pick, int cap) {
  int article = -1;
  int articles = 0;
  int main_el = -1;
  int best = -1;
  int body = -1;

  for (int i = 0; i < page->nel; i++) {
    EL *el = &page->el[i];
    if (!strcmp(el->name, "body") && body < 0) {
      body = i;
    }

    if (!strcmp(el->name, "article") && el->text >= 100 &&
        !(el->flags & EL_DROP)) {
      /* an article inside another counts as the outer one's */
      int inner = 0;
      for (int above = el->parent; above >= 0; above = page->el[above].parent) {
        inner |= !strcmp(page->el[above].name, "article");
      }

      if (!inner) {
        article = i;
        articles++;
      }
    }

    if ((el->flags & EL_MAIN) && main_el < 0 && !(el->flags & EL_DROP)) {
      main_el = i;
    }

    if (el->score > 0 && !(el->flags & EL_DROP) &&
        (best < 0 || el->score > page->el[best].score)) {
      best = i;
    }
  }

  if (articles == 1) {
    pick[0] = article;
    return 1;
  }

  if (main_el >= 0 && page->el[main_el].text >= 100) {
    pick[0] = main_el;
    return 1;
  }

  if (best < 0) {
    pick[0] = body;
    return body >= 0;
  }

  /* the best one with its siblings scoring near it (a post split in
   * blocks), or long, link-poor paragraphs beside it */
  int npicks = 0;
  int parent = page->el[best].parent;
  double floor =
      page->el[best].score * 0.2 > 10 ? page->el[best].score * 0.2 : 10;

  for (int i = parent >= 0 ? parent + 1 : 0; i < page->nel && npicks < cap;
       i++) {
    EL *el = &page->el[i];
    if (el->parent != parent || (parent < 0 && i != best)) {
      continue;
    }

    double density = el->text > 0 ? (double)el->links / (double)el->text : 1;
    if (i == best || (!left_out(el) && (el->score >= floor ||
                                        (!strcmp(el->name, "p") &&
                                         el->text > 80 && density < 0.25)))) {
      pick[npicks++] = i;
    }
  }

  return npicks;
}

/* j0: a page with fewer letters than this of its own (outside the head,
 * <noscript>, <template>: a "Loading..." at most) and a linked script, or
 * this many bytes of inline script, builds itself: an app (Spotify,
 * Discord, Bluesky, Instagram: none at all; a sign-in page has hundreds).
 * Not a frameset or a page of iframes (those are its text), nor one with
 * pictures (something to see). */
#define APP_TEXT 20
#define APP_JS 1024

/* text HTML-escaped into buf */
static void escaped(CTUI_BUF *buf, const char *text) {
  for (; *text; text++) {
    if (*text == '<') {
      ctui_buf_add(buf, "&lt;", 4);
    }

    else if (*text == '&') {
      ctui_buf_add(buf, "&amp;", 5);
    }

    else {
      ctui_buf_add(buf, text, 1);
    }
  }
}

/* an app's page as what it says it is: its own markup is a mount point,
 * a <noscript> asking for JavaScript and its styles, nothing to read */
static void app_page(const CMARKUP_PAGE *info, CTUI_BUF *buf) {
  ctui_buf_add(buf, "<h1>", 4);
  escaped(buf, info->about[0]   ? info->about
               : info->title[0] ? info->title
                                : "An app");
  ctui_buf_add(buf, "</h1>", 5);

  if (info->by[0]) {
    ctui_buf_add(buf, "<p>by ", 6);
    escaped(buf, info->by);
    ctui_buf_add(buf, "</p>", 4);
  }

  if (info->blurb[0]) {
    ctui_buf_add(buf, "<p>", 3);
    escaped(buf, info->blurb);
    ctui_buf_add(buf, "</p>", 4);
  }

  static const char note[] =
      "<p><em>This page builds itself with JavaScript, which isn't run "
      "here.</em></p>";
  ctui_buf_add(buf, note, sizeof note - 1);
}

CMARKUP_MARKUP *cmarkup_page(const char *text, size_t len, int reader,
                             CMARKUP_PAGE *info,
                             const CMARKUP_CSS_LINKED *linked) {
  return cmarkup_page_as(text, len, reader, info, linked, NULL);
}

CMARKUP_MARKUP *cmarkup_page_as(const char *text, size_t len, int reader,
                                CMARKUP_PAGE *info,
                                const CMARKUP_CSS_LINKED *linked,
                                const CMARKUP_STATE *state) {
  CMARKUP_PAGE own;
  info = info ? info : &own;
  memset(info, 0, sizeof *info);
  CMARKUP_DOM *dom = cmarkup_dom_parse(text, len);

  if (!dom) {
    return cmarkup_html_state(text, len, linked, state);
  }

  R page = {.s = dom->src, .n = dom->len, .info = info};
  /* what the page says first: its <base> before its sheets are asked for */
  scan(&page, dom, NULL, 1);

  if (page.seen < APP_TEXT && !page.frames && !page.media &&
      (page.js_src > 0 || page.js >= APP_JS) && !(state && state->scripted)) {
    /* an app: what it says it is, over what little it has (the metas
     * first: they're written to be shown) */
    info->app = 1;
    about_set(info->about, sizeof info->about, page.about);
    about_set(info->by, sizeof info->by, page.by);
    about_set(info->blurb, sizeof info->blurb, page.blurb);
    CTUI_BUF buf = {0};

    app_page(info, &buf);
    cmarkup_dom_free(dom);
    CMARKUP_MARKUP *markup =
        buf.s ? cmarkup_html_state(buf.s, buf.len, linked, state)
              : cmarkup_html_state(text, len, linked, state);

    free(buf.s);
    return markup;
  }

  if (!reader) {
    cmarkup_dom_free(dom);
    return cmarkup_html_state(text, len, linked, state);
  }

  /* what the page's styles hide is chrome too (a hidden help text, a
   * notice its theme hides once it's loaded) */
  CMARKUP_CSS_MEDIA media = cmarkup_media();
  CMARKUP_CSS_SHEET **sheets = NULL;
  int nsheets = cmarkup_css_page_sheets(dom, &media, linked, &sheets);
  CMARKUP_CSS_STYLES styles = {0};
  int styled = cmarkup_css_cascade(dom, sheets, nsheets > 0 ? nsheets : 0,
                                   &media, &styles) == 0;

  cmarkup_css_sheets_free(sheets, nsheets > 0 ? nsheets : 0);
  scan(&page, dom, styled ? &styles : NULL, 0);
  cmarkup_css_styles_free(&styles);
  score(&page);
  int pick[64];
  int npicks = choose(&page, pick, 64);

  if (npicks == 0) {
    free(page.el);
    free(page.head.s);
    cmarkup_dom_free(dom);

    return cmarkup_html_state(text, len, linked, state);
  }

  CTUI_BUF buf = {0};
  ctui_buf_add(&buf, "", 0);
  /* the page's style sheets come along (in a head, out of the way): what
   * they hide stays hidden */
  ctui_buf_add(&buf, "<head>", 6);

  if (page.head.s) {
    ctui_buf_add(&buf, page.head.s, page.head.len);
  }

  free(page.head.s);
  ctui_buf_add(&buf, "</head>\n", 8);
  int has_h1 = 0;

  for (int k = 0; k < npicks; k++) {
    has_h1 |= (page.el[pick[k]].flags & EL_H1) != 0;
  }

  if (!has_h1 && info && info->title[0]) {
    ctui_buf_add(&buf, "<h1>", 4);
    for (const char *cur = info->title; *cur; cur++) {
      if (*cur == '<') {
        ctui_buf_add(&buf, "&lt;", 4);
      }

      else if (*cur == '&') {
        ctui_buf_add(&buf, "&amp;", 5);
      }

      else {
        ctui_buf_add(&buf, cur, 1);
      }
    }

    ctui_buf_add(&buf, "</h1>\n", 6);
  }

  for (int k = 0; k < npicks; k++) {
    /* a site widget or a part of one (a tab's panel): all of it, its own
     * tags too (what it's known by) */
    int widget = cmarkup_widget_around(dom, page.el[pick[k]].node);
    for (int i = pick[k]; widget > 0 && i >= 0; i = page.el[i].parent) {
      if (page.el[i].node == widget) {
        pick[k] = i;
      }
    }

    if (k > 0 && pick[k] == pick[k - 1]) {
      continue;
    }

    copy_out(&page, pick[k], widget > 0, &buf);
  }

  cmarkup_logf(CMARKUP_LOG_DEBUG,
               "reader: %d elements, content <%s> (%d "
               "part%s), %zu of %zu bytes",
               page.nel, page.el[pick[0]].name, npicks, npicks == 1 ? "" : "s",
               buf.len, len);
  free(page.el);
  cmarkup_dom_free(dom);
  CMARKUP_MARKUP *markup =
      buf.s ? cmarkup_html_state(buf.s, buf.len, linked, state)
            : cmarkup_html_state(text, len, linked, state);

  free(buf.s);
  return markup;
}
