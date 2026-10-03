/* strcasestr */
#define _GNU_SOURCE

#include "markup/markup_internal.h"

#include "ctui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Reader mode: a web page's content without what's around it. One pass
 * over the tags builds a flat element list (each with its parent, where it
 * opens and closes, its text and link text); the content is then an
 * <article> if the page has exactly one, else <main> / role=main, else the
 * element Readability's way scores highest (paragraphs of 25+ characters
 * scoring their parent, half that the grandparent; class/id words and link
 * density weighing in), with its siblings that score close to it. Its
 * HTML is copied out without the chrome inside it (nav, aside, footer,
 * forms and buttons, hidden things, comment sections) and parsed as usual,
 * the page's <style>s in front: html.c never sees the rest of the page. */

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
  int stack[512];
  int depth;
  int in_link;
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
/* raw text up to their closing tag */
static const char *const raws[] = {"script", "style",    "template", "svg",
                                   "math",   "textarea", "title",    NULL};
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

static int top(const R *r) {
  return r->depth > 0 ? r->stack[r->depth - 1] : -1;
}

/* el closed at close tag start at, ending at after (and everything opened
 * inside it that's still open) */
static void close_to(R *r, int d, size_t at, size_t after) {
  while (r->depth > d) {
    EL *e = &r->el[r->stack[--r->depth]];
    e->end = at;
    e->close = r->depth == d ? after : at;
  }
}

static int named(const R *r, int i, const char *name) {
  return i >= 0 && !strcmp(r->el[i].name, name);
}

static void open_el(R *r, const MU_TAG *t, size_t at, size_t after) {
  const char *nm = t->name;
  /* what an unclosed one of these ends when the next opens */
  static const char *const self_ending[] = {"li", "p",  "dt",     "dd", "tr",
                                            "td", "th", "option", NULL};
  static const char *const para_ending[] = {
      "div",     "ul",      "ol",     "table",  "h1",  "h2",
      "h3",      "h4",      "h5",     "h6",     "pre", "blockquote",
      "section", "article", "header", "footer", "nav", "aside",
      "form",    "hr",      "figure", NULL};
  int tp = top(r);
  if (is_in(nm, self_ending) &&
      (named(r, tp, nm) || ((!strcmp(nm, "td") || !strcmp(nm, "th")) &&
                            (named(r, tp, "td") || named(r, tp, "th"))))) {
    close_to(r, r->depth - 1, at, at);
  } else if (!strcmp(nm, "tr") && (named(r, tp, "td") || named(r, tp, "th"))) {
    close_to(r, r->depth > 2 ? r->depth - 2 : 0, at, at);
  } else if (named(r, tp, "p") && is_in(nm, para_ending)) {
    close_to(r, r->depth - 1, at, at);
  }
  if (r->nel >= MAX_ELEMENTS ||
      r->depth >= (int)(sizeof r->stack / sizeof *r->stack)) {
    return;
  }
  if (r->nel == r->cap) {
    int cap = r->cap ? r->cap * 2 : 256;
    EL *e = realloc(r->el, (size_t)cap * sizeof *e);
    if (!e) {
      return;
    }
    r->el = e;
    r->cap = cap;
  }
  EL *e = &r->el[r->nel];
  memset(e, 0, sizeof *e);
  e->parent = top(r);
  e->open = at;
  e->inner = after;
  e->end = e->close = r->n;
  snprintf(e->name, sizeof e->name, "%s", nm);
  if (is_in(nm, chrome) || t->hidden ||
      (t->role_len && mentions(t->role, t->role_len, chrome_roles))) {
    e->flags |= EL_DROP;
  }
  if (!strcmp(nm, "main") ||
      (t->role_len == 4 && !strncasecmp(t->role, "main", 4))) {
    e->flags |= EL_MAIN;
  }
  if (nm[0] == 'h' && (nm[1] == '1' || nm[1] == '2') && !nm[2]) {
    e->flags |= EL_HEADING | (nm[1] == '1' ? EL_H1 : 0);
  }
  for (int k = 0; k < 2; k++) {
    const char *v = k ? t->id : t->cls;
    size_t vn = k ? t->id_len : t->cls_len;
    if (vn && mentions(v, vn, positive)) {
      e->flags |= EL_POS;
    }
    if (vn && mentions(v, vn, negative)) {
      e->flags |= EL_NEG;
    }
  }
  r->stack[r->depth++] = r->nel++;
}

static void text_in(R *r, const char *s, size_t n) {
  int t = top(r);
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
  if (r->in_link) {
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

static void scan(R *r) {
  const char *s = r->s;
  size_t n = r->n, i = 0;
  while (i < n) {
    if (s[i] != '<') {
      size_t e = i + 1;
      while (e < n && s[e] != '<') {
        e++;
      }
      text_in(r, s + i, e - i);
      i = e;
      continue;
    }
    MU_TAG t;
    size_t len = ctui_wm_markup_tag(s + i, n - i, &t);
    if (!len) {
      text_in(r, s + i, 1);
      i++;
      continue;
    }
    size_t at = i;
    i += len;
    if (!t.name[0]) {
      continue;
    }
    if (t.close) {
      if (!strcmp(t.name, "a") && r->in_link > 0) {
        r->in_link--;
      }
      /* the nearest open one of that name; none: ignored */
      for (int d = r->depth - 1; d >= 0 && d >= r->depth - 64; d--) {
        if (named(r, r->stack[d], t.name)) {
          close_to(r, d, at, i);
          break;
        }
      }
      continue;
    }
    if (!strcmp(t.name, "base") && t.target_len && r->info &&
        !r->info->target[0] && t.target_len < sizeof r->info->target) {
      memcpy(r->info->target, t.target, t.target_len);
      r->info->target[t.target_len] = '\0';
    }
    if (!strcmp(t.name, "base") && t.href_len && r->info && !r->info->base[0] &&
        t.href_len < sizeof r->info->base) {
      memcpy(r->info->base, t.href, t.href_len);
      r->info->base[t.href_len] = '\0';
    }
    if (!strcmp(t.name, "meta") && r->info && !r->info->refresh[0] &&
        t.equiv_len == 7 && !strncasecmp(t.equiv, "refresh", 7)) {
      refresh_of(r, t.content, t.content_len);
    }
    if (!strcmp(t.name, "a") && !t.self) {
      r->in_link++;
    }
    if (!strcmp(t.name, "link")) {
      ctui_wm_buf_add(&r->head, s + at, i - at);
    }
    if (is_in(t.name, voids) || t.self) {
      continue;
    }
    open_el(r, &t, at, i);
    if (is_in(t.name, raws)) {
      /* its text up to "</name" */
      size_t k = strlen(t.name), e = i;
      while (e < n && !(s[e] == '<' && e + 1 < n && s[e + 1] == '/' &&
                        e + 2 + k <= n && !strncasecmp(s + e + 2, t.name, k))) {
        e++;
      }
      if (!strcmp(t.name, "title")) {
        title_of(r, s + i, e - i);
      }
      if (!strcmp(t.name, "style")) {
        ctui_wm_buf_add(&r->head, s + at, e - at);
        ctui_wm_buf_add(&r->head, "</style>", 8);
      }
      i = e;
    }
  }
  close_to(r, 0, n, n);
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
    if (!strcmp(e->name, "article") && e->text >= 100) {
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
    if ((e->flags & EL_MAIN) && main_el < 0) {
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
  R r = {.s = text, .n = len, .info = info};
  if (info) {
    memset(info, 0, sizeof *info);
  }
  scan(&r);
  if (!reader) {
    free(r.el);
    free(r.head.s);
    return ctui_wm_markup_html_state(text, len, linked, state);
  }
  score(&r);
  int pick[64], np = choose(&r, pick, 64);
  if (np == 0) {
    free(r.el);
    free(r.head.s);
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
  CTUI_WM_MARKUP *m = b.s ? ctui_wm_markup_html_state(b.s, b.len, linked, state)
                          : ctui_wm_markup_html_state(text, len, linked, state);
  free(b.s);
  return m;
}
