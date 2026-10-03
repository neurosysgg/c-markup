/* strcasestr */
#define _GNU_SOURCE

#include "markup/markup_internal.h"

#include "ctui.h"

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
  CTUI_WM_MARKUP_PAGE *info;
  CTUI_WM_BUF head; /* the page's <style>s and <link>s, in its order */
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

/* any word of list inside v[0..n) (any case) */
static int mentions(const char *v, size_t n, const char *const *list) {
  for (; *list; list++) {
    size_t k = strlen(*list);
    for (size_t i = 0; i + k <= n; i++) {
      if (!strncasecmp(v + i, *list, k)) {
        return 1;
      }
    }
  }
  return 0;
}

/* where the start tag at s[at] ends: past its '>' (a quoted value's
 * skipped), at most n */
static size_t tag_end(const char *s, size_t n, size_t at) {
  char q = 0, prev = 0;
  for (size_t i = at + 1; i < n; i++) {
    char c = s[i];
    if (q) {
      q = c == q ? 0 : q;
      continue;
    }
    if ((c == '"' || c == '\'') && prev == '=') {
      q = c;
    } else if (c == '>') {
      return i + 1;
    }
    if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
      prev = c;
    }
  }
  return n;
}

/* where an element's content ends: its end tag's "</name" when it has
 * one, else close (the end of its last child) */
static size_t content_end(const CTUI_WM_DOM *d, int node, size_t inner,
                          size_t close) {
  const char *s = d->src, *nm = ctui_wm_dom_name(d, node);
  size_t k = strlen(nm);
  if (close < inner + k + 3 || s[close - 1] != '>') {
    return close;
  }
  for (size_t i = close - 1; i > inner; i--) {
    if (s[i] == '<') {
      return s[i + 1] == '/' && !strncasecmp(s + i + 2, nm, k) ? i : close;
    }
  }
  return close;
}

/* an attribute as written (entities and all), its length into *n; NULL
 * if node has none by that name */
static const char *attr_raw(const CTUI_WM_DOM *d, int node, const char *name,
                            size_t *n) {
  const CTUI_WM_DOM_NODE *x = &d->nodes[node];
  for (uint32_t a = x->attr; a < x->attr + x->nattr; a++) {
    if (!strcmp(d->pool.s + d->attrs[a].name, name)) {
      *n = d->attrs[a].raw_len;
      return d->src + d->attrs[a].raw;
    }
  }
  return NULL;
}

/* element node as an EL under parent (an EL, -1 none), dropped as chrome
 * when its name, role or attributes say so or the page's styles (st:
 * NULL without) hide it; its index, -1 past the limit */
static int open_el(R *r, const CTUI_WM_DOM *d, int node, const char *nm,
                   int parent, const CTUI_WM_CSS_STYLES *st) {
  if (r->nel >= MAX_ELEMENTS) {
    return -1;
  }
  if (r->nel == r->cap) {
    int cap = r->cap ? r->cap * 2 : 256;
    EL *e = realloc(r->el, (size_t)cap * sizeof *e);
    if (!e) {
      return -1;
    }
    r->el = e;
    r->cap = cap;
  }
  const CTUI_WM_DOM_NODE *x = &d->nodes[node];
  EL *e = &r->el[r->nel];
  memset(e, 0, sizeof *e);
  e->parent = parent;
  e->open = x->off;
  e->close = x->off + x->len;
  e->inner = tag_end(d->src, e->close, e->open);
  e->end = content_end(d, node, e->inner, e->close);
  snprintf(e->name, sizeof e->name, "%s", nm);
  const char *role = ctui_wm_dom_attr(d, node, "role");
  const char *aria = ctui_wm_dom_attr(d, node, "aria-hidden");
  int unseen = st && node < st->n && (st->el[node].gone || st->el[node].hidden);
  if (is_in(nm, chrome) || unseen || ctui_wm_dom_attr(d, node, "hidden") ||
      (aria && !strcasecmp(aria, "true")) ||
      (role && mentions(role, strlen(role), chrome_roles))) {
    e->flags |= EL_DROP;
  }
  if (!strcmp(nm, "main") || (role && !strcasecmp(role, "main"))) {
    e->flags |= EL_MAIN;
  }
  if (nm[0] == 'h' && (nm[1] == '1' || nm[1] == '2') && !nm[2]) {
    e->flags |= EL_HEADING | (nm[1] == '1' ? EL_H1 : 0);
  }
  for (int k = 0; k < 2; k++) {
    const char *v = ctui_wm_dom_attr(d, node, k ? "id" : "class");
    size_t vn = v ? strlen(v) : 0;
    if (vn && mentions(v, vn, positive)) {
      e->flags |= EL_POS;
    }
    if (vn && mentions(v, vn, negative)) {
      e->flags |= EL_NEG;
    }
  }
  return r->nel++;
}

/* text s[0..n) into el t's counts (in_link: inside an <a>) */
static void text_in(R *r, int t, const char *s, size_t n, int in_link) {
  if (t < 0) {
    return;
  }
  long chars = 0, commas = 0;
  int space = 1;
  for (size_t i = 0; i < n; i++) {
    char c = s[i];
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f') {
      chars += !space;
      space = 1;
    } else {
      /* a UTF-8 character counts once */
      chars += ((unsigned char)c & 0xc0) != 0x80;
      commas += c == ',';
      space = 0;
    }
  }
  r->el[t].own += chars;
  r->el[t].commas += commas;
  if (in_link) {
    r->el[t].links += chars;
  }
}

/* s[0..n) as the page's title: entities decoded, blanks collapsed */
static void title_of(R *r, const char *s, size_t n) {
  if (!r->info || r->info->title[0]) {
    return;
  }
  char *out = r->info->title;
  size_t k = 0, cap = sizeof r->info->title;
  int space = 1;
  for (size_t i = 0; i < n && k + 8 < cap;) {
    char ent[8];
    size_t e = s[i] == '&' ? ctui_wm_markup_entity(s + i, n - i, ent) : 0;
    if (e) {
      size_t l = strlen(ent);
      memcpy(out + k, ent, l);
      k += l;
      i += e;
      space = 0;
    } else if (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r') {
      if (!space) {
        out[k++] = ' ';
      }
      space = 1;
      i++;
    } else {
      out[k++] = s[i++];
      space = 0;
    }
  }
  while (k > 0 && out[k - 1] == ' ') {
    k--;
  }
  out[k] = '\0';
}

/* <meta http-equiv=refresh content="0; url=/x">: the URL, when it comes
 * within 10 s (a page that moved; a slower one is a page reloading
 * itself) */
static void refresh_of(R *r, const char *v, size_t n) {
  char c[2048];
  if (n == 0 || n >= sizeof c) {
    return;
  }
  memcpy(c, v, n);
  c[n] = '\0';
  char *end;
  long secs = strtol(c, &end, 10);
  if (end == c || secs > 10) {
    return;
  }
  char *u = strcasestr(end, "url");
  if (!u) {
    return;
  }
  u += 3;
  while (*u == ' ' || *u == '=') {
    u++;
  }
  char q = *u == '"' || *u == '\'' ? *u++ : 0;
  size_t k = 0;
  while (u[k] && u[k] != q && k + 1 < sizeof r->info->refresh) {
    k++;
  }
  while (k > 0 && (u[k - 1] == ' ' || u[k - 1] == ';')) {
    k--;
  }
  memcpy(r->info->refresh, u, k);
  r->info->refresh[k] = '\0';
}

/* what element node says about the page (its title, <base>, a meta
 * refresh) and, with heads, its <style>s and <link>s, into r */
static void info_of(R *r, const CTUI_WM_DOM *d, int node, const char *nm,
                    int heads) {
  const CTUI_WM_DOM_NODE *x = &d->nodes[node];
  size_t n = 0;
  const char *v;
  if (heads && !strcmp(nm, "link")) {
    ctui_wm_buf_add(&r->head, d->src + x->off, x->len);
  } else if (heads && !strcmp(nm, "style")) {
    size_t inner = tag_end(d->src, x->off + x->len, x->off);
    size_t end = content_end(d, node, inner, x->off + x->len);
    ctui_wm_buf_add(&r->head, d->src + x->off, end - x->off);
    ctui_wm_buf_add(&r->head, "</style>", 8);
  }
  if (!r->info) {
    return;
  }
  /* svg's <title> isn't the page's: that one is raw text */
  if (!strcmp(nm, "title") && x->raw && x->first >= 0) {
    title_of(r, d->src + d->nodes[x->first].off, d->nodes[x->first].len);
  }
  if (!strcmp(nm, "base")) {
    if (!r->info->target[0] && (v = attr_raw(d, node, "target", &n)) && n &&
        n < sizeof r->info->target) {
      memcpy(r->info->target, v, n);
      r->info->target[n] = '\0';
    }
    if (!r->info->base[0] && (v = attr_raw(d, node, "href", &n)) && n &&
        n < sizeof r->info->base) {
      memcpy(r->info->base, v, n);
      r->info->base[n] = '\0';
    }
  }
  const char *equiv = ctui_wm_dom_attr(d, node, "http-equiv");
  if (!strcmp(nm, "meta") && !r->info->refresh[0] && equiv &&
      !strcasecmp(equiv, "refresh") && (v = attr_raw(d, node, "content", &n))) {
    refresh_of(r, v, n);
  }
}

/* the page's elements as ELs, in document order (a parent before its
 * children), their text counted: the void ones left out, script, style
 * and foreign (svg, math) text not counted; st: the page's styles (NULL:
 * none). info only: what the page says, no ELs */
static void scan(R *r, const CTUI_WM_DOM *d, const CTUI_WM_CSS_STYLES *st,
                 int info_only) {
  enum { IN_LINK = 1, NO_TEXT = 2 };
  int *el_of = malloc(sizeof *el_of * (size_t)d->nnodes);
  unsigned char *in = calloc((size_t)d->nnodes, 1);
  if (!el_of || !in) {
    free(el_of);
    free(in);
    return;
  }
  for (int i = 0; i < d->nnodes; i++) {
    const CTUI_WM_DOM_NODE *x = &d->nodes[i];
    int up = x->parent >= 0 && x->parent < i ? x->parent : -1;
    el_of[i] = -1;
    in[i] = up >= 0 ? in[up] : 0;
    int pe = up >= 0 ? el_of[up] : -1;
    if (x->type == CTUI_WM_DOM_TEXT) {
      if (!info_only && !(in[i] & NO_TEXT) && !(up >= 0 && d->nodes[up].raw)) {
        text_in(r, pe, d->src + x->off, x->len, in[i] & IN_LINK);
      }
      continue;
    }
    if (x->type != CTUI_WM_DOM_ELEM) {
      continue;
    }
    const char *nm = ctui_wm_dom_name(d, i);
    info_of(r, d, i, nm, !info_only);
    if (info_only) {
      continue;
    }
    in[i] |= !strcmp(nm, "a") ? IN_LINK : 0;
    in[i] |= !strcmp(nm, "svg") || !strcmp(nm, "math") ? NO_TEXT : 0;
    /* a void one (or one past the limit): its parent's */
    int me = is_in(nm, voids) ? -1 : open_el(r, d, i, nm, pe, st);
    el_of[i] = me >= 0 ? me : pe;
  }
  free(el_of);
  free(in);
}

/* whether e, inside the content, is left out */
static int left_out(const EL *e) {
  if (e->flags & EL_DROP) {
    return 1;
  }
  if (!strcmp(e->name, "header") && !(e->flags & EL_HEADING)) {
    return 1;
  }
  /* comments, share bars, related links: unless a word says content too
   * ("content-with-sidebar") */
  return (e->flags & EL_NEG) && !(e->flags & EL_POS);
}

/* totals up the tree (a child's index is always past its parent's) and
 * the paragraphs' scores into their parents */
static void score(R *r) {
  for (int i = 0; i < r->nel; i++) {
    r->el[i].text = r->el[i].own;
  }
  for (int i = r->nel - 1; i > 0; i--) {
    EL *e = &r->el[i];
    if (e->parent >= 0) {
      EL *p = &r->el[e->parent];
      p->text += e->text;
      p->links += e->links;
      p->commas += e->commas;
      /* a heading in chrome (a site name's h1 in its nav) isn't one */
      if (!left_out(e)) {
        p->flags |= e->flags & (EL_HEADING | EL_H1);
      }
    }
  }
  for (int i = 0; i < r->nel; i++) {
    EL *e = &r->el[i];
    int para = !strcmp(e->name, "p") || !strcmp(e->name, "pre") ||
               !strcmp(e->name, "td") ||
               (!strcmp(e->name, "div") && e->own >= 25);
    if (!para || e->text < 25 || (e->flags & EL_DROP)) {
      continue;
    }
    double s = 1 + (double)e->commas + (e->text / 100 > 3 ? 3 : e->text / 100);
    int p = e->parent;
    if (p >= 0) {
      r->el[p].score += s;
      if (r->el[p].parent >= 0) {
        r->el[r->el[p].parent].score += s / 2;
      }
    }
  }
  for (int i = 0; i < r->nel; i++) {
    EL *e = &r->el[i];
    if (e->score <= 0) {
      continue;
    }
    const char *nm = e->name;
    e->score +=
        !strcmp(nm, "div") || !strcmp(nm, "article") ? 5
        : !strcmp(nm, "pre") || !strcmp(nm, "td") || !strcmp(nm, "blockquote")
            ? 3
        : !strcmp(nm, "form") || !strcmp(nm, "ol") || !strcmp(nm, "ul") ||
                !strcmp(nm, "li")
            ? -3
            : 0;
    e->score += (e->flags & EL_POS) ? 25 : 0;
    e->score -= (e->flags & EL_NEG) ? 25 : 0;
    double density = e->text > 0 ? (double)e->links / (double)e->text : 0;
    e->score *= 1 - density;
  }
}

/* inside chosen (an ancestor of i, or i itself) */
static int within(const R *r, int i, int chosen) {
  for (; i >= 0; i = r->el[i].parent) {
    if (i == chosen) {
      return 1;
    }
  }
  return 0;
}

/* el c's content into b, its chrome left out */
static void copy_out(const R *r, int c, CTUI_WM_BUF *b) {
  const EL *top_el = &r->el[c];
  size_t at = top_el->inner;
  for (int i = c + 1; i < r->nel && r->el[i].open < top_el->end; i++) {
    const EL *e = &r->el[i];
    if (e->open < at || !left_out(e) || !within(r, i, c)) {
      continue;
    }
    ctui_wm_buf_add(b, r->s + at, e->open - at);
    at = e->close > e->open ? e->close : e->open;
    if (at > top_el->end) {
      at = top_el->end;
    }
  }
  if (top_el->end > at) {
    ctui_wm_buf_add(b, r->s + at, top_el->end - at);
  }
  ctui_wm_buf_add(b, "\n", 1);
}

/* the content: its elements (in document order) into pick; how many */
static int choose(R *r, int *pick, int cap) {
  int article = -1, articles = 0, main_el = -1, best = -1, body = -1;
  for (int i = 0; i < r->nel; i++) {
    EL *e = &r->el[i];
    if (!strcmp(e->name, "body") && body < 0) {
      body = i;
    }
    if (!strcmp(e->name, "article") && e->text >= 100 &&
        !(e->flags & EL_DROP)) {
      /* an article inside another counts as the outer one's */
      int inner = 0;
      for (int p = e->parent; p >= 0; p = r->el[p].parent) {
        inner |= !strcmp(r->el[p].name, "article");
      }
      if (!inner) {
        article = i;
        articles++;
      }
    }
    if ((e->flags & EL_MAIN) && main_el < 0 && !(e->flags & EL_DROP)) {
      main_el = i;
    }
    if (e->score > 0 && !(e->flags & EL_DROP) &&
        (best < 0 || e->score > r->el[best].score)) {
      best = i;
    }
  }
  if (articles == 1) {
    pick[0] = article;
    return 1;
  }
  if (main_el >= 0 && r->el[main_el].text >= 100) {
    pick[0] = main_el;
    return 1;
  }
  if (best < 0) {
    pick[0] = body;
    return body >= 0;
  }
  /* the best one with its siblings scoring near it (a post split in
   * blocks), or long, link-poor paragraphs beside it */
  int np = 0;
  int parent = r->el[best].parent;
  double floor = r->el[best].score * 0.2 > 10 ? r->el[best].score * 0.2 : 10;
  for (int i = parent >= 0 ? parent + 1 : 0; i < r->nel && np < cap; i++) {
    EL *e = &r->el[i];
    if (e->parent != parent || (parent < 0 && i != best)) {
      continue;
    }
    double density = e->text > 0 ? (double)e->links / (double)e->text : 1;
    if (i == best || (!left_out(e) && (e->score >= floor ||
                                       (!strcmp(e->name, "p") && e->text > 80 &&
                                        density < 0.25)))) {
      pick[np++] = i;
    }
  }
  return np;
}

CTUI_WM_MARKUP *ctui_wm_markup_page(const char *text, size_t len, int reader,
                                    CTUI_WM_MARKUP_PAGE *info,
                                    const CTUI_WM_CSS_LINKED *linked) {
  return ctui_wm_markup_page_as(text, len, reader, info, linked, NULL);
}

CTUI_WM_MARKUP *ctui_wm_markup_page_as(const char *text, size_t len, int reader,
                                       CTUI_WM_MARKUP_PAGE *info,
                                       const CTUI_WM_CSS_LINKED *linked,
                                       const CTUI_WM_MARKUP_STATE *state) {
  if (info) {
    memset(info, 0, sizeof *info);
  }
  CTUI_WM_DOM *d = ctui_wm_dom_parse(text, len);
  if (!d) {
    return ctui_wm_markup_html_state(text, len, linked, state);
  }
  R r = {.s = d->src, .n = d->len, .info = info};
  /* what the page says first: its <base> before its sheets are asked for */
  scan(&r, d, NULL, 1);
  if (!reader) {
    ctui_wm_dom_free(d);
    return ctui_wm_markup_html_state(text, len, linked, state);
  }
  /* what the page's styles hide is chrome too (a hidden help text, a
   * notice its theme hides once it's loaded) */
  CTUI_WM_CSS_MEDIA media = ctui_wm_markup_media();
  CTUI_WM_CSS_SHEET **sheets = NULL;
  int ns = ctui_wm_css_page_sheets(d, &media, linked, &sheets);
  CTUI_WM_CSS_STYLES st = {0};
  int styled =
      ctui_wm_css_cascade(d, sheets, ns > 0 ? ns : 0, &media, &st) == 0;
  ctui_wm_css_sheets_free(sheets, ns > 0 ? ns : 0);
  scan(&r, d, styled ? &st : NULL, 0);
  ctui_wm_css_styles_free(&st);
  score(&r);
  int pick[64], np = choose(&r, pick, 64);
  if (np == 0) {
    free(r.el);
    free(r.head.s);
    ctui_wm_dom_free(d);
    return ctui_wm_markup_html_state(text, len, linked, state);
  }
  CTUI_WM_BUF b = {0};
  ctui_wm_buf_add(&b, "", 0);
  /* the page's style sheets come along (in a head, out of the way): what
   * they hide stays hidden */
  ctui_wm_buf_add(&b, "<head>", 6);
  if (r.head.s) {
    ctui_wm_buf_add(&b, r.head.s, r.head.len);
  }
  free(r.head.s);
  ctui_wm_buf_add(&b, "</head>\n", 8);
  int h1 = 0;
  for (int k = 0; k < np; k++) {
    h1 |= (r.el[pick[k]].flags & EL_H1) != 0;
  }
  if (!h1 && info && info->title[0]) {
    ctui_wm_buf_add(&b, "<h1>", 4);
    for (const char *c = info->title; *c; c++) {
      if (*c == '<') {
        ctui_wm_buf_add(&b, "&lt;", 4);
      } else if (*c == '&') {
        ctui_wm_buf_add(&b, "&amp;", 5);
      } else {
        ctui_wm_buf_add(&b, c, 1);
      }
    }
    ctui_wm_buf_add(&b, "</h1>\n", 6);
  }
  for (int k = 0; k < np; k++) {
    copy_out(&r, pick[k], &b);
  }
  ctui_logf(E_DBG,
            "[CTUI_WM:MARKUP] - reader: %d elements, content <%s> (%d "
            "part%s), %zu of %zu bytes @ tick %d\n",
            r.nel, r.el[pick[0]].name, np, np == 1 ? "" : "s", b.len, len,
            ctui_tick_advance());
  free(r.el);
  ctui_wm_dom_free(d);
  CTUI_WM_MARKUP *m = b.s ? ctui_wm_markup_html_state(b.s, b.len, linked, state)
                          : ctui_wm_markup_html_state(text, len, linked, state);
  free(b.s);
  return m;
}
