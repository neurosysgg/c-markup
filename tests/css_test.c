/* the element tree (markup/dom.c: the end tags people leave out, raw
 * text, void and foreign elements, attributes, text, paths) and CSS
 * selectors on it (select.c: every kind, specificity-free matching,
 * combinators with backtracking, :has, errors) */
/* strdup */
#define _POSIX_C_SOURCE 200809L

#include "markup/css_internal.h"
#include "markup/dom.h"

#include "core/cell.h"
#include "markup/log.h"
#include "test.h"
#include "json/buf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static CMARKUP_DOM *g_d;

static void doc(const char *html) {
  cmarkup_dom_free(g_d);
  g_d = cmarkup_dom_parse(html, strlen(html));
}

/* the tree as "name(child child)" with text as '...' */
static void shape(int node, CTUI_BUF *b) {
  const CMARKUP_DOM_NODE *n = &g_d->nodes[node];
  if (n->type == CMARKUP_DOM_TEXT) {
    size_t len;
    const char *t = cmarkup_dom_chars(g_d, node, &len);
    ctui_buf_printf(b, "'%.*s'", (int)len, t);
    return;
  }
  if (n->type == CMARKUP_DOM_ELEM) {
    ctui_buf_add(b, cmarkup_dom_name(g_d, node),
                 strlen(cmarkup_dom_name(g_d, node)));
  }
  if (n->first < 0) {
    return;
  }
  ctui_buf_add(b, "(", 1);
  for (int c = n->first; c >= 0; c = g_d->nodes[c].next) {
    shape(c, b);
    if (g_d->nodes[c].next >= 0) {
      ctui_buf_add(b, " ", 1);
    }
  }
  ctui_buf_add(b, ")", 1);
}

static char g_shape[4096];

static const char *tree(const char *html) {
  doc(html);
  CTUI_BUF b = {0};
  ctui_buf_add(&b, "", 0);
  shape(0, &b);
  snprintf(g_shape, sizeof g_shape, "%s", b.s);
  free(b.s);
  return g_shape;
}

/* g_d's tree as shape() writes it, now */
static const char *now(void) {
  CTUI_BUF b = {0};
  ctui_buf_add(&b, "", 0);
  shape(0, &b);
  snprintf(g_shape, sizeof g_shape, "%s", b.s);
  free(b.s);
  return g_shape;
}

static int first_named(const char *name) {
  for (int e = 0; e >= 0; e = cmarkup_dom_next(g_d, e, 0, 0)) {
    if (!strcmp(cmarkup_dom_name(g_d, e), name)) {
      return e;
    }
  }
  return -1;
}

/* the tree changed (ts-engine.md s0): made, put in, moved, taken out,
 * texts set; refs and generations; what's refused */
static void test_edits(void) {
  doc("<ul id=l><li>a<li>b</ul><p>x &amp; y</p>");
  int ul = first_named("ul"), p = first_named("p");
  int li = cmarkup_dom_create(g_d, "LI");
  CMARKUP_TEST_ASSERT(li > 0 && !strcmp(cmarkup_dom_name(g_d, li), "li") &&
                          g_d->nodes[li].parent == -1 &&
                          !cmarkup_dom_attached(g_d, li),
                      "a made element: lower case, detached");
  CMARKUP_TEST_ASSERT(!strcmp(now(), "(ul(li('a') li('b')) p('x &amp; y'))"),
                      "a detached one isn't in the tree: %s", g_shape);
  int t = cmarkup_dom_create_text(g_d, "c < d & e");
  CMARKUP_TEST_ASSERT(cmarkup_dom_insert(g_d, t, li, -1) == 0 &&
                          cmarkup_dom_insert(g_d, li, ul, -1) == 0,
                      "put in");
  CMARKUP_TEST_ASSERT(
      !strcmp(now(),
              "(ul(li('a') li('b') li('c &lt; d &amp; e')) p('x &amp; y'))"),
      "at the end, its text escaped: %s", g_shape);
  CMARKUP_TEST_ASSERT(g_d->nodes[li].nth == 3 && g_d->nodes[ul].nelems == 3 &&
                          cmarkup_dom_attached(g_d, t),
                      "counted among its parent's (:nth-child)");
  CTUI_BUF b = {0};
  cmarkup_dom_text(g_d, li, &b, 0);
  CMARKUP_TEST_ASSERT(b.s && !strcmp(b.s, "c < d & e"),
                      "its text reads back: %s", b.s);
  free(b.s);
  int a = g_d->nodes[ul].first;
  CMARKUP_TEST_ASSERT(cmarkup_dom_insert(g_d, li, ul, a) == 0 &&
                          !strcmp(now(), "(ul(li('c &lt; d &amp; e') li('a') "
                                         "li('b')) p('x &amp; y'))") &&
                          g_d->nodes[li].nth == 1 && g_d->nodes[a].nth == 2,
                      "moved before the first: %s", g_shape);
  /* refused */
  CMARKUP_TEST_ASSERT(cmarkup_dom_insert(g_d, ul, li, -1) == -1,
                      "not into what's in it");
  CMARKUP_TEST_ASSERT(cmarkup_dom_insert(g_d, ul, ul, -1) == -1,
                      "not into itself");
  CMARKUP_TEST_ASSERT(cmarkup_dom_insert(g_d, li, t, -1) == -1,
                      "not into a text");
  CMARKUP_TEST_ASSERT(cmarkup_dom_insert(g_d, li, p, a) == -1,
                      "not before another parent's child");
  int br = cmarkup_dom_create(g_d, "br");
  CMARKUP_TEST_ASSERT(cmarkup_dom_insert(g_d, li, br, -1) == -1 &&
                          cmarkup_dom_set_text(g_d, br, "x") == -1,
                      "nothing into a void element");
  CMARKUP_TEST_ASSERT(cmarkup_dom_create(g_d, "") == -1 &&
                          cmarkup_dom_create(g_d, "a b") == -1 &&
                          cmarkup_dom_create(g_d, "1x") == -1,
                      "no element of a bad name");
  CMARKUP_TEST_ASSERT(cmarkup_dom_remove(g_d, 0) == -1 &&
                          cmarkup_dom_detach(g_d, 0) == -1,
                      "the document stays");
  /* refs: a removed node's ref is dead, its slot taken by the next */
  CMARKUP_DOM_REF r = cmarkup_dom_ref(g_d, li), rt = cmarkup_dom_ref(g_d, t);
  CMARKUP_TEST_ASSERT(cmarkup_dom_deref(g_d, r) == li, "a ref names its node");
  CMARKUP_TEST_ASSERT(
      cmarkup_dom_remove(g_d, li) == 0 &&
          !strcmp(now(), "(ul(li('a') li('b')) p('x &amp; y'))") &&
          g_d->nodes[a].nth == 1 && g_d->nodes[ul].nelems == 2,
      "taken out, recounted: %s", g_shape);
  CMARKUP_TEST_ASSERT(cmarkup_dom_deref(g_d, r) == -1 &&
                          cmarkup_dom_deref(g_d, rt) == -1,
                      "its ref and its text's dead");
  int nn = g_d->nnodes;
  int again = cmarkup_dom_create(g_d, "em");
  CMARKUP_TEST_ASSERT(g_d->nnodes == nn && (again == li || again == t),
                      "a free slot taken");
  CMARKUP_TEST_ASSERT(cmarkup_dom_deref(g_d, again == li ? r : rt) == -1 &&
                          cmarkup_dom_deref(g_d, cmarkup_dom_ref(g_d, again)) ==
                              again,
                      "the old ref doesn't name the newcomer");
  /* texts */
  CMARKUP_TEST_ASSERT(
      cmarkup_dom_set_text(g_d, p, "new <b>") == 0 &&
          !strcmp(now(), "(ul(li('a') li('b')) p('new &lt;b>'))"),
      "an element's text replaced: %s", g_shape);
  CMARKUP_TEST_ASSERT(cmarkup_dom_set_text(g_d, g_d->nodes[a].first, "A&") ==
                              0 &&
                          !strcmp(now(), "(ul(li('A&amp;') li('b')) p('new "
                                         "&lt;b>'))"),
                      "a text node's: %s", g_shape);
  CMARKUP_TEST_ASSERT(cmarkup_dom_set_text(g_d, ul, "") == 0 &&
                          !strcmp(now(), "(ul p('new &lt;b>'))") &&
                          g_d->nodes[ul].nelems == 0,
                      "\"\" empties it: %s", g_shape);
  /* serialised */
  b = (CTUI_BUF){0};
  cmarkup_dom_html(g_d, 0, &b);
  CMARKUP_TEST_ASSERT(b.s &&
                          !strcmp(b.s, "<ul id=\"l\"></ul><p>new &lt;b></p>"),
                      "the tree as HTML: %s", b.s);
  free(b.s);

  /* raw text stays as it is; a made <style> is a sheet, in its place */
  doc("<p class=a>x</p>");
  int st = cmarkup_dom_create(g_d, "style");
  CMARKUP_TEST_ASSERT(st > 0 && g_d->nodes[st].raw &&
                          cmarkup_dom_set_text(g_d, st, "p > i { x: 1 }") ==
                              0 &&
                          cmarkup_dom_insert(g_d, st, 0, -1) == 0,
                      "a made style");
  b = (CTUI_BUF){0};
  cmarkup_dom_html(g_d, st, &b);
  CMARKUP_TEST_ASSERT(b.s && !strcmp(b.s, "<style>p > i { x: 1 }</style>"),
                      "its text as written: %s", b.s);
  free(b.s);
  CMARKUP_CSS_MEDIA m = {.width = 640, .height = 400};
  cmarkup_dom_set_text(g_d, st, ".a { font-weight: bold }");
  CMARKUP_CSS_SHEET *sh = cmarkup_css_page_sheet(g_d, &m);
  CMARKUP_CSS_STYLES out = {0};
  int pe = first_named("p");
  CMARKUP_TEST_ASSERT(sh && cmarkup_css_cascade(g_d, &sh, 1, &m, &out) == 0 &&
                          (out.el[pe].attr & CTUI_ATTR_BOLD) &&
                          !out.el[pe].gone,
                      "a made sheet styles the page");
  cmarkup_css_styles_free(&out);
  cmarkup_css_sheet_free(sh);
  /* made before its parent, put in after: slots out of order */
  int div = cmarkup_dom_create(g_d, "div");
  cmarkup_dom_set_attr(g_d, div, "class", "a");
  int em = cmarkup_dom_create(g_d, "em");
  cmarkup_dom_insert(g_d, em, div, -1);
  cmarkup_dom_set_text(g_d, em, "z");
  int lone = cmarkup_dom_create(g_d, "i");
  b = (CTUI_BUF){0};
  cmarkup_dom_path(g_d, em, &b);
  CMARKUP_TEST_ASSERT(b.s && !strcmp(b.s, "div > em"),
                      "a detached node's path: from its top (%s)", b.s);
  free(b.s);
  cmarkup_dom_detach(g_d, em);
  cmarkup_dom_insert(g_d, div, 0, pe);
  cmarkup_dom_insert(g_d, em, div, -1);
  sh = cmarkup_css_page_sheet(g_d, &m);
  CMARKUP_TEST_ASSERT(
      sh && cmarkup_css_cascade(g_d, &sh, 1, &m, &out) == 0 &&
          (out.el[em].attr & CTUI_ATTR_BOLD) && !out.el[em].gone &&
          out.el[lone].gone,
      "inherited from a parent made later; a detached one gone");
  cmarkup_css_styles_free(&out);
  cmarkup_css_sheet_free(sh);

  /* no deeper than a parse goes */
  doc("<div></div>");
  int top = first_named("div"), at = top, ok = 0;
  for (int k = 0; k < 300; k++) {
    int e = cmarkup_dom_create(g_d, "div");
    if (cmarkup_dom_insert(g_d, e, at, -1) != 0) {
      ok = k > 200;
      break;
    }
    at = e;
  }
  CMARKUP_TEST_ASSERT(ok, "a tree too deep refused");
}

/* what the listeners heard, in order: "type@name " each */
static char g_heard[512];
static int g_stop_at, g_cancel_at, g_remove_at, g_add_at;

static void hear(void *ctx, CMARKUP_DOM *d, CMARKUP_DOM_EVENT *ev);

static void hear_too(void *ctx, CMARKUP_DOM *d, CMARKUP_DOM_EVENT *ev) {
  (void)ctx;
  size_t n = strlen(g_heard);
  snprintf(g_heard + n, sizeof g_heard - n, "too@%s ",
           ev->node ? cmarkup_dom_name(d, ev->node) : "#doc");
}

static void hear(void *ctx, CMARKUP_DOM *d, CMARKUP_DOM_EVENT *ev) {
  size_t n = strlen(g_heard);
  snprintf(g_heard + n, sizeof g_heard - n, "%s%s@%s ", (const char *)ctx,
           ev->type, ev->node ? cmarkup_dom_name(d, ev->node) : "#doc");
  if (ev->node == g_stop_at) {
    ev->stop = 1;
  }
  if (ev->node == g_cancel_at) {
    ev->cancel = 1;
  }
  if (ev->node == g_remove_at) {
    /* the target's parent gone while it goes up */
    cmarkup_dom_remove(d, d->nodes[ev->target].parent);
  }
  if (ev->node == g_add_at) {
    cmarkup_dom_listen(d, 0, ev->type, hear_too, NULL);
  }
}

static int fire(const char *type, int target) {
  g_heard[0] = '\0';
  CMARKUP_DOM_EVENT ev = {.target = target};
  snprintf(ev.type, sizeof ev.type, "%s", type);
  return cmarkup_dom_dispatch(g_d, &ev);
}

/* events up the tree (events.c): bubbling, stop, cancel, listeners that
 * change the tree or listen as it goes */
static void test_events(void) {
  doc("<div id=o><p><b>x</b></p></div>");
  int div = first_named("div"), p = first_named("p"), b = first_named("b");
  g_stop_at = g_cancel_at = g_remove_at = g_add_at = -1;
  CMARKUP_TEST_ASSERT(fire("click", b) == 1 && !g_heard[0] &&
                          !cmarkup_dom_heard(g_d, "click"),
                      "no listeners: nothing heard, the default goes ahead");
  CMARKUP_TEST_ASSERT(
      cmarkup_dom_listen(g_d, b, "click", hear, "") == 0 &&
          cmarkup_dom_listen(g_d, div, "click", hear, "") == 0 &&
          cmarkup_dom_listen(g_d, 0, "click", hear, "") == 0 &&
          cmarkup_dom_listen(g_d, div, "click", hear, "") == 0 &&
          cmarkup_dom_listen(g_d, div, "focus", hear, "") == 0,
      "listening (one twice: once)");
  CMARKUP_TEST_ASSERT(cmarkup_dom_listen(g_d, 999, "click", hear, "") == -1 &&
                          cmarkup_dom_listen(g_d, b, "", hear, "") == -1,
                      "no listening on what isn't");
  CMARKUP_TEST_ASSERT(cmarkup_dom_heard(g_d, "click") &&
                          !cmarkup_dom_heard(g_d, "keydown"),
                      "heard: by type");
  CMARKUP_TEST_ASSERT(fire("click", b) == 1 &&
                          !strcmp(g_heard, "click@b click@div click@#doc "),
                      "up from the target, past one with none: %s", g_heard);
  g_stop_at = div;
  CMARKUP_TEST_ASSERT(fire("click", b) == 1 &&
                          !strcmp(g_heard, "click@b click@div "),
                      "stopped: no further up: %s", g_heard);
  g_stop_at = -1;
  g_cancel_at = b;
  CMARKUP_TEST_ASSERT(fire("click", p) == 1 &&
                          !strcmp(g_heard, "click@div click@#doc "),
                      "from p: b's listener isn't on the way: %s", g_heard);
  CMARKUP_TEST_ASSERT(fire("click", b) == 0 && strstr(g_heard, "click@#doc"),
                      "cancelled: no default, still going up: %s", g_heard);
  g_cancel_at = -1;
  cmarkup_dom_unlisten(g_d, div, "click", hear, "");
  CMARKUP_TEST_ASSERT(fire("click", b) == 1 &&
                          !strcmp(g_heard, "click@b click@#doc "),
                      "unlistened: %s", g_heard);
  /* as the DOM's: a node's listeners are taken as it gets there */
  g_add_at = b;
  CMARKUP_TEST_ASSERT(
      fire("click", b) == 1 && !strcmp(g_heard, "click@b click@#doc too@#doc "),
      "one added further up as it goes hears it there: %s", g_heard);
  g_add_at = 0;
  fire("click", b);
  CMARKUP_TEST_ASSERT(!strcmp(g_heard, "click@b click@#doc too@#doc "),
                      "one added on the node it's at: not this time (and the "
                      "same one twice is one): %s",
                      g_heard);
  g_add_at = -1;
  cmarkup_dom_unlisten(g_d, 0, "click", hear_too, NULL);
  /* the tree changed while it goes up */
  cmarkup_dom_listen(g_d, p, "click", hear, "");
  g_remove_at = b;
  CMARKUP_TEST_ASSERT(fire("click", b) == 1 &&
                          !strcmp(g_heard, "click@b click@#doc "),
                      "its parent removed: passed over: %s", g_heard);
  CMARKUP_TEST_ASSERT(!cmarkup_dom_heard(g_d, "focus") ||
                          cmarkup_dom_deref(g_d, cmarkup_dom_ref(g_d, div)) ==
                              div,
                      "a listener on a node still there stays");
  g_remove_at = -1;
  cmarkup_dom_remove(g_d, div);
  CMARKUP_TEST_ASSERT(!cmarkup_dom_heard(g_d, "focus"),
                      "a removed node's listeners are gone");
  int div2 = cmarkup_dom_create(g_d, "div");
  cmarkup_dom_insert(g_d, div2, 0, -1);
  CMARKUP_TEST_ASSERT(fire("focus", div2) == 1 && !g_heard[0],
                      "nor heard by what takes its slot");
}

static void test_tree(void) {
  const char *t = tree("<p>a<p>b<div>c</div>d");
  CMARKUP_TEST_ASSERT(!strcmp(t, "(p('a') p('b') div('c') 'd')"),
                      "a <p> ends at the next <p> and a <div>: %s", t);
  t = tree("<ul><li>a<li>b<ul><li>c</ul><li>d</ul>");
  CMARKUP_TEST_ASSERT(!strcmp(t, "(ul(li('a') li('b' ul(li('c'))) li('d')))"),
                      "items end at the next one, a nested list's not: %s", t);
  t = tree("<table><tr><td>a<td>b<tr><th>c</table>x");
  CMARKUP_TEST_ASSERT(
      !strcmp(t, "(table(tr(td('a') td('b')) tr(th('c'))) 'x')"),
      "cells and rows end without end tags: %s", t);
  t = tree("<dl><dt>t<dd>d<dt>u</dl>");
  CMARKUP_TEST_ASSERT(!strcmp(t, "(dl(dt('t') dd('d') dt('u')))"), "dl: %s", t);
  t = tree("<b>x<i>y</b>z</i>");
  CMARKUP_TEST_ASSERT(!strcmp(t, "(b('x' i('y')) 'z')"),
                      "an end tag pops what's open inside; a stray one is "
                      "ignored: %s",
                      t);
  t = tree("<p>a<br>b<img src=x>c<hr>d");
  CMARKUP_TEST_ASSERT(!strcmp(t, "(p('a' br 'b' img 'c') hr 'd')"),
                      "void elements, and <hr> ends the paragraph: %s", t);
  t = tree("<script>if (a<b) x = '</p>'</script><style>p{}</style>");
  CMARKUP_TEST_ASSERT(
      !strcmp(t, "(script('if (a<b) x = '</p>'') style('p{}'))"),
      "raw text up to its own end tag: %s", t);
  t = tree("<div/>x<svg><path d='1'/><title>t</title></svg>");
  CMARKUP_TEST_ASSERT(!strcmp(t, "(div('x' svg(path title('t'))))"),
                      "<div/> opens a div; svg's own close themselves: %s", t);
  t = tree("a<!-- <p> -->b<!doctype html>c<?x?>");
  CMARKUP_TEST_ASSERT(!strcmp(t, "('a' 'b' 'c')"), "comments dropped: %s", t);
  t = tree("<td>x</td><div><td>y</div>");
  CMARKUP_TEST_ASSERT(g_d != NULL, "stray cells: %s", t);
  t = tree("a < b <p x=\"never closed>");
  CMARKUP_TEST_ASSERT(!strcmp(t, "('a < b <p x=\"never closed>')"),
                      "a tag that never ends is text: %s", t);
  t = tree("<table><tr><td><table><tr><td>in</td></tr></table>out</td>"
           "</tr></table>");
  CMARKUP_TEST_ASSERT(!strcmp(t, "(table(tr(td(table(tr(td('in'))) 'out'))))"),
                      "a nested table's end tags stay in it: %s", t);
  t = tree("<td><div>x</td>y</div>");
  CMARKUP_TEST_ASSERT(!strcmp(t, "(td(div('x')) 'y')"),
                      "</td> pops the div: %s", t);

  doc("<A HREF='x&amp;y' Class=\" a  b \" data-x=1 hidden>t</A>");
  int a = g_d->nodes[0].first;
  CMARKUP_TEST_ASSERT(!strcmp(cmarkup_dom_name(g_d, a), "a"),
                      "lower case names");
  CMARKUP_TEST_ASSERT(!strcmp(cmarkup_dom_attr(g_d, a, "href"), "x&y") &&
                          !strcmp(cmarkup_dom_attr(g_d, a, "data-x"), "1") &&
                          cmarkup_dom_attr(g_d, a, "hidden") &&
                          !cmarkup_dom_attr(g_d, a, "nope"),
                      "attributes decoded, any quoting, bare");
  CMARKUP_TEST_ASSERT(cmarkup_dom_has_class(g_d, a, "a") &&
                          cmarkup_dom_has_class(g_d, a, "b") &&
                          !cmarkup_dom_has_class(g_d, a, "a  b"),
                      "class words");
  CTUI_BUF b = {0};
  cmarkup_dom_tag(g_d, a, &b);
  CMARKUP_TEST_ASSERT(b.s && !strcmp(b.s, "<a href=\"x&y\" class=\" a  b \" "
                                          "data-x=\"1\" hidden>"),
                      "the tag tidied: %s", b.s);
  free(b.s);

  doc("<p>One &amp;\n  <b>two</b>\t three </p><script>no</script>");
  b = (CTUI_BUF){0};
  cmarkup_dom_text(g_d, g_d->nodes[0].first, &b, 0);
  CMARKUP_TEST_ASSERT(b.s && !strcmp(b.s, "One & two three"),
                      "text: decoded, blanks collapsed, trimmed: '%s'", b.s);
  free(b.s);
  b = (CTUI_BUF){0};
  cmarkup_dom_text(g_d, g_d->nodes[0].first, &b, 5);
  CMARKUP_TEST_ASSERT(b.s && !strcmp(b.s, "One &"), "text cut: '%s'", b.s);
  free(b.s);

  /* deep nesting stays bounded */
  char *deep = malloc(20001);
  for (int i = 0; i < 5000; i++) {
    memcpy(deep + i * 4, "<i>x", 4);
  }
  deep[20000] = '\0';
  doc(deep);
  int depth = 0;
  for (int e = g_d->nnodes - 1; e > 0; e = g_d->nodes[e].parent) {
    depth++;
  }
  CMARKUP_TEST_ASSERT(g_d && depth <= 260, "5000 levels kept to %d", depth);
  free(deep);
}

/* the selector's matches in doc as "name#id" joined by ' ' ("!" + why if
 * it doesn't parse) */
static char g_got[1024];

static const char *sel(const char *s) {
  char err[200];
  CMARKUP_CSS_SEL *x = cmarkup_css_sel_parse(s, err, sizeof err);
  if (x == NULL) {
    snprintf(g_got, sizeof g_got, "!%s", err);
    return g_got;
  }
  int *m;
  int n = cmarkup_css_select(x, g_d, 0, &m);
  g_got[0] = '\0';
  for (int i = 0; i < n; i++) {
    const char *id = cmarkup_dom_attr(g_d, m[i], "id");
    size_t l = strlen(g_got);
    snprintf(g_got + l, sizeof g_got - l, "%s%s", i ? " " : "",
             id ? id : cmarkup_dom_name(g_d, m[i]));
  }
  free(m);
  cmarkup_css_sel_free(x);
  return g_got;
}

#define SEL(s, want)                                                           \
  CMARKUP_TEST_ASSERT(!strcmp(sel(s), want), "%s -> '%s' (want '%s')", s,      \
                      g_got, want)

static void test_select(void) {
  doc("<html lang=en-GB><body>"
      "<div id=d1 class='card big'><h2 id=h1>A</h2><p id=p1>x</p>"
      "<p id=p2 class=note>y</p><a id=a1 href=/x>l</a></div>"
      "<div id=d2 class=card><p id=p3>z</p><span id=s1></span>"
      "<input id=i1 type=checkbox checked disabled><p id=p4 lang=de>w</p>"
      "</div>"
      "<ul id=u><li id=l1>1<li id=l2>2<li id=l3>3<li id=l4>4<li id=l5>5</ul>"
      "<a id=a2 name=x data-kind='Foo-bar'>no href</a>"
      "</body></html>");
  SEL("p", "p1 p2 p3 p4");
  SEL("#p2", "p2");
  SEL(".card", "d1 d2");
  SEL(".card.big", "d1");
  SEL("div.card > p.note", "p2");
  SEL("*.note", "p2");
  SEL("div p", "p1 p2 p3 p4");
  SEL("body > p", "");
  SEL("h2 + p", "p1");
  SEL("h2 ~ p", "p1 p2");
  SEL("h2 ~ a", "a1");
  SEL("p + a", "a1");
  SEL("[href]", "a1");
  SEL("a[href='/x']", "a1");
  SEL("[data-kind|=foo i]", "a2");
  SEL("[data-kind|=Foo]", "a2");
  SEL("[data-kind^=Foo]", "a2");
  SEL("[data-kind$=bar]", "a2");
  SEL("[data-kind*=o-b]", "a2");
  SEL("[data-kind*=O-B]", "");
  SEL("[class~=big]", "d1");
  SEL("li:first-child", "l1");
  SEL("li:last-child", "l5");
  SEL("li:nth-child(2n+1)", "l1 l3 l5");
  SEL("li:nth-child(odd)", "l1 l3 l5");
  SEL("li:nth-child(even)", "l2 l4");
  SEL("li:nth-child(-n+2)", "l1 l2");
  SEL("li:nth-child(3)", "l3");
  SEL("li:nth-child( 2n - 1 )", "l1 l3 l5");
  SEL("li:nth-last-child(1)", "l5");
  SEL(":nth-child(2 of .card)", "d2");
  SEL("p:first-of-type", "p1 p3");
  SEL("p:last-of-type", "p2 p4");
  SEL("h2:only-of-type", "h1");
  SEL("span:empty", "s1");
  SEL(":root", "html");
  SEL("p:not(.note)", "p1 p3 p4");
  SEL("p:not(.note, #p1)", "p3 p4");
  SEL(":is(h2, span)", "h1 s1");
  SEL(":where(#p1, #p3)", "p1 p3");
  SEL("div:has(> .note)", "d1");
  SEL("div:has(input:checked)", "d2");
  SEL("h2:has(+ p)", "h1");
  SEL("h2:has(~ a)", "h1");
  SEL("div:has(p ~ span)", "d2");
  SEL(":has(> h2)", "d1");
  SEL("a:link", "a1");
  SEL(":checked", "i1");
  SEL(":target", "");
  for (int e = 1; e < g_d->nnodes; e++) {
    const char *id = cmarkup_dom_attr(g_d, e, "id");
    if (id && !strcmp(id, "p2")) {
      g_d->target = e; /* the state's fragment (dom.h's target) */
    }
  }
  SEL(":target", "p2");
  SEL(":target-within", "html body d1 p2");
  SEL("div:has(:target)", "d1");
  g_d->target = 0;
  SEL(":disabled", "i1");
  SEL("p:lang(en)", "p1 p2 p3");
  SEL("p:lang(de)", "p4");
  SEL("p:contains(Y)", "p2");
  SEL("div:contains('z')", "d2");
  SEL("li:contains(3)", "l3");
  SEL("p:contains(y )", "p2");
  SEL("p:contains()", "!a word or a string expected at 12");
  SEL("a:hover", "");
  SEL("a:hover, #p1", "p1");
  /* where the tree has them (dom.h's hover and focus: the state's) */
  for (int e = 1; e < g_d->nnodes; e++) {
    const char *id = cmarkup_dom_attr(g_d, e, "id");
    g_d->hover = id && !strcmp(id, "p2") ? e : g_d->hover;
    g_d->focus = id && !strcmp(id, "i1") ? e : g_d->focus;
  }
  SEL("p:hover", "p2");
  SEL(":hover", "html body d1 p2");
  SEL("div:has(p:hover) > h2", "h1");
  SEL(":not(:hover)", "h1 p1 a1 d2 p3 s1 i1 p4 u l1 l2 l3 l4 l5 a2");
  SEL(":focus", "i1");
  SEL(":focus-within", "html body d2 i1");
  SEL("div:focus-within", "d2");
  g_d->hover = g_d->focus = 0;
  SEL(":hover, :focus, :focus-within", "");
  SEL("p::before", "p1 p2 p3 p4");
  SEL("p:after", "p1 p2 p3 p4");
  SEL("html body div p", "p1 p2 p3 p4");
  SEL("html > body > div > p", "p1 p2 p3 p4");
  SEL("ul li:nth-child(2) ~ li", "l3 l4 l5");
  SEL("P", "p1 p2 p3 p4");
  SEL(".sm\\:flex", "");
  SEL("#\\70 1", "p1");

  SEL("p:frob", "!an unknown pseudo-class :frob");
  SEL("p >", "!a selector expected at the end");
  SEL("p,", "!a selector expected at the end");
  SEL("[x", "!']' or an operator expected at 3");
  SEL("svg|a", "!namespaces aren't supported");
  SEL("p::before p", "!a pseudo-element can only be last");
  SEL("li:nth-child(x)", "!an+b expected at 14");
  SEL("p)", "!unexpected ')' at 2");
  SEL("", "!a selector expected at the end");

  doc("<div class='sm:flex'><p>x</p></div>");
  SEL(".sm\\:flex > p", "p");

  /* specificity */
  char err[100];
  CMARKUP_CSS_SEL *x = cmarkup_css_sel_parse(
      "#a .b p:hover, :where(#x) p, :is(#x, p) a::after", err, sizeof err);
  CMARKUP_TEST_ASSERT(x && x->n == 3 &&
                          x->x[0].spec == (1u << 20 | 2 << 10 | 1) &&
                          x->x[1].spec == 1 && x->x[2].spec == (1u << 20 | 2),
                      "specificity: %x %x %x", x ? x->x[0].spec : 0,
                      x ? x->x[1].spec : 0, x ? x->x[2].spec : 0);
  cmarkup_css_sel_free(x);

  /* a long descendant chain on a deep tree stays quick (no backtracking
   * blow-up): 256 levels, 30 compounds that can't all match */
  char *deep = malloc(256 * 5 + 1);
  for (int i = 0; i < 256; i++) {
    memcpy(deep + i * 5, "<div>", 5);
  }
  deep[256 * 5] = '\0';
  doc(deep);
  free(deep);
  char chain[400] = "span";
  for (int i = 0; i < 29; i++) {
    strcat(chain, " div");
  }
  SEL(chain, "");
}

static void test_path(void) {
  doc("<div id=main><p>a</p><section><p>b</p><p id=x>c</p><p>d</p>"
      "</section></div><div id=main></div><p>e</p>");
  int *m;
  char err[100];
  CMARKUP_CSS_SEL *all = cmarkup_css_sel_parse("*", err, sizeof err);
  int n = cmarkup_css_select(all, g_d, 0, &m);
  cmarkup_css_sel_free(all);
  int ok = n > 0;
  for (int i = 0; i < n; i++) {
    CTUI_BUF b = {0};
    cmarkup_dom_path(g_d, m[i], &b);
    CMARKUP_CSS_SEL *p = cmarkup_css_sel_parse(b.s, err, sizeof err);
    int *mm;
    int k = p ? cmarkup_css_select(p, g_d, 0, &mm) : -1;
    if (k != 1 || mm[0] != m[i]) {
      ok = 0;
      printf("  path %s: %d matches (%s)\n", b.s, k, p ? "" : err);
    }
    if (k > 0) {
      free(mm);
    }
    cmarkup_css_sel_free(p);
    free(b.s);
  }
  free(m);
  CMARKUP_TEST_ASSERT(ok, "every element's path picks it alone (%d)", n);
  CTUI_BUF b = {0};
  cmarkup_dom_path(g_d, 9, &b);
  CMARKUP_TEST_ASSERT(b.s != NULL, "a path: %s", b.s ? b.s : "");
  free(b.s);
}

static CMARKUP_CSS_STYLES g_st;

/* d with sheet css cascaded at a width in px; the style of sel's first
 * match */
static const CMARKUP_CSS_STYLE *styled(const char *html, const char *css,
                                       int width, const char *sel) {
  doc(html);
  CMARKUP_CSS_MEDIA m = {.width = width, .height = 400};
  CMARKUP_CSS_SHEET *sh = css ? cmarkup_css_sheet_parse(css, strlen(css), &m)
                              : cmarkup_css_page_sheet(g_d, &m);
  cmarkup_css_styles_free(&g_st);
  cmarkup_css_cascade(g_d, &sh, sh ? 1 : 0, &m, &g_st);
  cmarkup_css_sheet_free(sh);
  char err[100];
  CMARKUP_CSS_SEL *x = cmarkup_css_sel_parse(sel, err, sizeof err);
  int *mm;
  int n = x ? cmarkup_css_select(x, g_d, 0, &mm) : 0;
  int e = n > 0 ? mm[0] : 0;
  if (n > 0) {
    free(mm);
  }
  cmarkup_css_sel_free(x);
  return &g_st.el[e];
}

static const char *before(const CMARKUP_CSS_STYLE *s) {
  return g_st.text.s + s->before;
}

static const char *after(const CMARKUP_CSS_STYLE *s) {
  return g_st.text.s + s->after;
}

static void test_sheet(void) {
  const char *css = "p { color: red } .a, #b > i { display: none }"
                    "@media print { p { display: none } }"
                    "@font-face { font-family: x; src: url(x) }"
                    "garbage { ; } }} q { font-weight: bold !important; }";
  CMARKUP_CSS_SHEET *sh = cmarkup_css_sheet_parse(css, strlen(css), NULL);
  CMARKUP_TEST_ASSERT(sh && cmarkup_css_sheet_rules(sh) == 4,
                      "rules: color, a list "
                      "counts twice, print and @font-face skipped, garbage's "
                      "empty (%d)",
                      cmarkup_css_sheet_rules(sh));
  cmarkup_css_sheet_free(sh);

  /* fuzzed: sheets that end inside a block (read past their end once) */
  const char *cut[] = {".a { @media (x) { b", ".a { ; ",   ".a { b { c",
                       "@media x { .a { ",    ".a { /* x", ".a { 'x"};
  for (size_t i = 0; i < sizeof cut / sizeof *cut; i++) {
    char *copy = strdup(cut[i]); /* its own allocation: SAN sees past it */
    sh = cmarkup_css_sheet_parse(copy, strlen(copy), NULL);
    CMARKUP_TEST_ASSERT(sh != NULL, "a sheet cut short: %s", cut[i]);
    cmarkup_css_sheet_free(sh);
    free(copy);
  }

  CMARKUP_CSS_MEDIA m = {.width = 640, .height = 400};
  struct {
    const char *q;
    int want;
  } mq[] = {
      {"", 1},
      {"screen", 1},
      {"print", 0},
      {"all and (max-width: 767px)", 1},
      {"(min-width: 768px)", 0},
      {"screen and (min-width: 40em)", 1},
      {"(width < 700px)", 1},
      {"(700px <= width)", 0},
      {"(400px < width < 700px)", 1},
      {"not print", 1},
      {"not screen and (max-width: 100px)", 1},
      {"print, (max-width: 1000px)", 1},
      {"(prefers-color-scheme: dark)", 0},
      {"(prefers-reduced-motion: reduce)", 1},
      {"(hover: hover)", 0},
      {"(orientation: landscape)", 1},
      {"((min-width: 100px) and (max-width: 200px)) or (width > 600px)", 1},
      {"not ((min-width: 100px) and (max-width: 200px))", 1},
      {"(min-resolution: 2dppx)", 0},
      /* calc() and its kin as lengths (MDN's layout breakpoints) */
      {"(width < calc(1rem * 2 + (15rem + 2rem) * 2 + 31rem))", 1},
      {"(width >= calc(1rem * 2 + (15rem + 2rem) * 2 + 31rem))", 0},
      {"(max-width: calc(600px + 100px))", 1},
      {"(min-width: calc(100px - 2 * 10px))", 1},
      {"(width < min(500px, 50em))", 0},
      {"(width < max(500px, 50em))", 1},
      {"(width < clamp(100px, 700px, 900px))", 1},
      {"(width < calc(100px / 0))", 0},
      {"(width < calc(1px +))", 0},
      {"(frobnicate)", 0},
      {"screen and (", 0}};
  for (size_t i = 0; i < sizeof mq / sizeof *mq; i++) {
    CMARKUP_TEST_ASSERT(cmarkup_css_media_match(mq[i].q, strlen(mq[i].q), &m) ==
                            mq[i].want,
                        "@media %s: %d", mq[i].q, mq[i].want);
  }
}

/* @import read at a sheet's top only, its conditions honoured */
static void test_import(void) {
  CMARKUP_CSS_MEDIA m = {.width = 640, .height = 400};
  struct {
    const char *css, *want; /* the hrefs kept, by '|' */
  } im[] = {
      {"@import 'a.css'; @import url(b.css); @import url( \"c.css\" );",
       "a.css|b.css|c.css"},
      {"@charset 'x'; @layer a, b; @import 'a.css'", "a.css"},
      {"@import 'a.css' screen and (max-width: 700px); @import 'b.css' print",
       "a.css"},
      {"@import 'a.css' layer; @import 'b.css' layer(x.y) screen",
       "a.css|b.css"},
      {"@import 'a.css' supports(display: grid);"
       "@import 'b.css' supports(not (display: grid));"
       "@import 'c.css' supports(selector(a > b)) all",
       "a.css|c.css"},
      {"p { color: red } @import 'a.css';", ""},
      {"@media screen { @import 'a.css'; }", ""},
      {"@font-face { font-family: x } @import 'a.css';", ""},
      {"@import ''; @import 12px; @import url(\"a.css\" x;", ""},
      {"@import 'a\\2e css'", "a.css"},
  };
  for (size_t i = 0; i < sizeof im / sizeof *im; i++) {
    CMARKUP_CSS_SHEET *sh =
        cmarkup_css_sheet_parse(im[i].css, strlen(im[i].css), &m);
    char got[256] = "";
    for (int k = 0; sh && k < sh->nimports; k++) {
      size_t l = strlen(got);
      snprintf(got + l, sizeof got - l, "%s%s", k ? "|" : "",
               sh->pool.s + sh->imports[k]);
    }
    CMARKUP_TEST_ASSERT(sh && !strcmp(got, im[i].want), "%s -> [%s]", im[i].css,
                        got);
    cmarkup_css_sheet_free(sh);
  }
}

/* rules found by their attributes' values (cascade.c's value_keys():
 * the filter lists' hundreds of a[href^=...]) match as the plain way */
static void test_value_keys(void) {
  static const struct {
    const char *href, *css;
    int gone;
  } C[] = {
      {"https://ad.example/x?1",
       "a[href^='https://ad.example/'] {display:none}", 1},
      {"https://ad.example.org/x",
       "a[href^='https://ad.example/'] {display:none}", 0},
      {"https://ad.example/xyz",
       "a[href^='https://ad.example/x'] {display:none}", 1},
      {"https://seduced.community/",
       "a[href^='https://seduced.com'] {display:none}", 1},
      {"https://seduced.co/", "a[href^='https://seduced.com'] {display:none}",
       0},
      {"https://h.example/p", "a[href='https://h.example/p'] {display:none}",
       1},
      {"https://h.example/p/q", "a[href='https://h.example/p'] {display:none}",
       0},
      {"HTTPS://AD.EXAMPLE/x",
       "a[href^='https://ad.example/' i] {display:none}", 1},
      {"https://ad.example/x", "[href^='https://ad.example/'] {display:none}",
       1},
      {"/go.php?a_aid=1", "a[href*='/go.php?a_aid='] {display:none}", 1},
      {"/x", "[data-x] {display:none}", 0},
      {"https://ad.example/x",
       "a[href^='https://ad.example/'][rel] {display:none}", 0},
  };
  for (size_t i = 0; i < sizeof C / sizeof *C; i++) {
    char html[256];
    snprintf(html, sizeof html, "<p><a href=\"%s\">x</a></p>", C[i].href);
    const CMARKUP_CSS_STYLE *s = styled(html, C[i].css, 640, "a");
    CMARKUP_TEST_ASSERT(s && (s->display == CMARKUP_CSS_NONE) == C[i].gone,
                        "an attribute's value as the index's key: %s on %s",
                        C[i].css, C[i].href);
  }
  const CMARKUP_CSS_STYLE *s = styled("<p><span data-x=1>a</span></p>",
                                      "[data-x] {display:none}", 640, "span");
  CMARKUP_TEST_ASSERT(s && s->display == CMARKUP_CSS_NONE,
                      "an attribute's name as the key: [data-x]");
}

static void test_cascade(void) {
  const CMARKUP_CSS_STYLE *s;
  s = styled("<p>x<b>y</b></p><script>z</script>", "", 640, "b");
  CMARKUP_TEST_ASSERT(s->attr == CTUI_ATTR_BOLD && s->display == 0,
                      "the UA's: b bold and inline");
  s = styled("<p>x<b>y</b></p><script>z</script>", "", 640, "script");
  CMARKUP_TEST_ASSERT(s->gone && s->display == CMARKUP_CSS_NONE,
                      "the UA's: script gone");
  s = styled("<ul><li>a</ul>", "", 640, "li");
  CMARKUP_TEST_ASSERT(s->display == CMARKUP_CSS_LIST_ITEM &&
                          s->list == CMARKUP_CSS_LIST_DISC,
                      "li a list item, a disc");
  s = styled("<ul><li><ol><li>a</ol></ul>", "", 640, "ol li");
  CMARKUP_TEST_ASSERT(s->list == CMARKUP_CSS_LIST_DECIMAL,
                      "ol's items numbered");

  const char *page = "<div id=x class='a b'><p class=c>t <i>u</i></p>"
                     "<span class=sr-only>skip</span></div>";
  s = styled(page, ".a p { font-weight: 700 } p.c { font-weight: normal }", 640,
             "p");
  CMARKUP_TEST_ASSERT(!(s->attr & CTUI_ATTR_BOLD),
                      "more specific wins: normal (%d)", s->attr);
  s = styled(page,
             "p.c { font-weight: normal } .a p { font-weight: 700 !important }",
             640, "p");
  CMARKUP_TEST_ASSERT(s->attr & CTUI_ATTR_BOLD, "!important wins");
  s = styled(page, "p { font-weight: bold } p { font-weight: normal }", 640,
             "p");
  CMARKUP_TEST_ASSERT(!(s->attr & CTUI_ATTR_BOLD),
                      "same specificity: the later");
  s = styled("<p style='font-weight:bold' class=c>x</p>",
             ".c { font-weight: normal }", 640, "p");
  CMARKUP_TEST_ASSERT(s->attr & CTUI_ATTR_BOLD,
                      "a style attribute over a rule");
  s = styled("<p style='font-weight:bold' class=c>x</p>",
             ".c { font-weight: normal !important }", 640, "p");
  CMARKUP_TEST_ASSERT(!(s->attr & CTUI_ATTR_BOLD),
                      "an !important rule over a style attribute");
  s = styled(page, ".a { font-style: italic; text-transform: uppercase }", 640,
             "i");
  CMARKUP_TEST_ASSERT((s->attr & CTUI_ATTR_ITALIC) &&
                          s->transform == CMARKUP_CSS_TT_UPPER,
                      "inherited: italic, uppercase");
  s = styled(page, "i { font-style: normal }", 640, "i");
  CMARKUP_TEST_ASSERT(!(s->attr & CTUI_ATTR_ITALIC), "<i> made upright");
  s = styled(page,
             ".sr-only { position: absolute; width: 1px; height: 1px; "
             "overflow: hidden; clip: rect(0, 0, 0, 0) }",
             640, ".sr-only");
  CMARKUP_TEST_ASSERT(s->gone, "screen-reader-only text gone");
  s = styled(page, ".sr-only { position: absolute; left: -9999px }", 640,
             ".sr-only");
  CMARKUP_TEST_ASSERT(s->gone, "off-screen text gone");
  s = styled(page,
             ".sr-only { --o: 20em; position: absolute;"
             " top: calc(var(--o) * -1) }",
             640, ".sr-only");
  CMARKUP_TEST_ASSERT(s->gone, "moved up by a calc(): gone (MDN's skip links)");
  s = styled(page, ".sr-only { position: absolute; top: calc(-1em + 2px) }",
             640, ".sr-only");
  CMARKUP_TEST_ASSERT(!s->gone, "a little way up: shown");
  s = styled(page,
             "i { display: inline-block; display: -moz-inline-stack;"
             " *display: inline }",
             640, "i");
  CMARKUP_TEST_ASSERT(s->display == CMARKUP_CSS_INLINE && s->atomic,
                      "an engine's display word we don't know dropped, as a "
                      "browser does (Wikidot's tab bars)");
  s = styled(page, "i { display: block; display: var(--d, flex) }", 640, "i");
  CMARKUP_TEST_ASSERT(s->display == CMARKUP_CSS_BLOCK, "var() kept");
  s = styled(page, ".sr-only { position: fixed; left: -25rem; width: 15rem }",
             640, ".sr-only");
  CMARKUP_TEST_ASSERT(s->gone, "a drawer past the left edge: gone (SCP)");
  s = styled(page,
             ".sr-only { position: absolute; right: -300px; width: 300px }",
             640, ".sr-only");
  CMARKUP_TEST_ASSERT(s->gone, "past the right edge: gone");
  s = styled(page,
             ".sr-only { position: absolute; top: -40px; height: 2.5rem }", 640,
             ".sr-only");
  CMARKUP_TEST_ASSERT(s->gone, "above the top: gone");
  s = styled(page,
             ".sr-only { position: absolute; left: -10rem; width: 15rem }", 640,
             ".sr-only");
  CMARKUP_TEST_ASSERT(!s->gone, "partly in sight: shown");
  s = styled(page, ".sr-only { left: -25rem; width: 15rem }", 640, ".sr-only");
  CMARKUP_TEST_ASSERT(!s->gone, "not placed: shown");
  s = styled(page, ".sr-only { clip-path: inset(50%) }", 640, ".sr-only");
  CMARKUP_TEST_ASSERT(s->gone, "clipped to nothing: gone");
  s = styled(page, ".sr-only { max-height: 0; overflow: hidden }", 640,
             ".sr-only");
  CMARKUP_TEST_ASSERT(s->gone, "no height, overflow hidden: gone (preheaders)");
  s = styled(page, ".sr-only { max-height: 0 }", 640, ".sr-only");
  CMARKUP_TEST_ASSERT(!s->gone, "no height alone: shown (it overflows)");
  s = styled(page, ".sr-only { opacity: 0 }", 640, ".sr-only");
  CMARKUP_TEST_ASSERT(s->gone, "opacity 0: gone");
  s = styled(page, "#x { display: none }", 640, "i");
  CMARKUP_TEST_ASSERT(s->gone, "display none takes the children along");
  s = styled(page, "#x { visibility: hidden } i { visibility: visible }", 640,
             "p");
  CMARKUP_TEST_ASSERT(s->hidden && !s->gone, "visibility inherited");
  s = styled(page, "#x { visibility: hidden } i { visibility: visible }", 640,
             "i");
  CMARKUP_TEST_ASSERT(!s->hidden, "and a child visible again");
  s = styled(page, "@media (max-width: 767px) { .c { display: none } }", 640,
             "p");
  CMARKUP_TEST_ASSERT(s->gone, "@media: the narrow side at 640 px");
  s = styled(page, "@media (max-width: 767px) { .c { display: none } }", 1024,
             "p");
  CMARKUP_TEST_ASSERT(!s->gone, "and not at 1024");
  s = styled(page, ":root { --w: bold } p { font-weight: var(--w) }", 640, "p");
  CMARKUP_TEST_ASSERT(s->attr & CTUI_ATTR_BOLD, "var() from :root");
  s = styled(page, "p { font-weight: var(--nope, bold) }", 640, "p");
  CMARKUP_TEST_ASSERT(s->attr & CTUI_ATTR_BOLD, "var() fallback");
  s = styled(page, ".a { --d: none } .c { display: var(--d) }", 640, "p");
  CMARKUP_TEST_ASSERT(s->gone, "var() inherited from an ancestor");
  s = styled(page,
             "p::before { content: '» ' attr(class) ':' } "
             "p::after { content: '\\e901' } i:after { content: '' }",
             640, "p");
  CMARKUP_TEST_ASSERT(!strcmp(before(s), "» c:") && !s->after,
                      "::before's text with attr(); an icon font's glyph and "
                      "an empty one are none: '%s'",
                      before(s));
  s = styled("<q>x</q>",
             "q::before { content: open-quote } q::after { "
             "content: close-quote }",
             640, "q");
  CMARKUP_TEST_ASSERT(!strcmp(before(s), "“") && !strcmp(after(s), "”"),
                      "open-quote, close-quote");
  s = styled("<q>x</q>", "", 640, "q");
  CMARKUP_TEST_ASSERT(!strcmp(before(s), "“") && !strcmp(after(s), "”"),
                      "the UA's quotes around <q>");
  s = styled("<q>a <q>b <q>c</q></q></q>", "", 640, "q q");
  CMARKUP_TEST_ASSERT(!strcmp(before(s), "‘") && !strcmp(after(s), "’"),
                      "a quote in a quote: the inner pair");
  s = styled("<p><q>a <q>b <q>c</q></q></q> <q>d</q></p>", "", 640,
             "p > q:last-child");
  CMARKUP_TEST_ASSERT(!strcmp(before(s), "“") && !strcmp(after(s), "”"),
                      "after the nested ones closed: the outer pair again");
  s = styled("<q>a <q>b</q></q>", "q::before, q::after { content: none }", 640,
             "q");
  CMARKUP_TEST_ASSERT(!s->before && !s->after, "a page turning them off");
  s = styled("<p><q>a <q>b <q>c</q></q></q></p>",
             "p { quotes: '«' '»' '‹' '›' }", 640, "q q q");
  CMARKUP_TEST_ASSERT(!strcmp(before(s), "‹") && !strcmp(after(s), "›"),
                      "quotes: pairs, inherited, the last one past them: %s",
                      before(s));
  s = styled("<p><q>a</q></p>", "p { quotes: none }", 640, "q");
  CMARKUP_TEST_ASSERT(!s->before && !s->after, "quotes: none");
  s = styled("<p><q>a</q></p>", "p { quotes: none } q { quotes: auto }", 640,
             "q");
  CMARKUP_TEST_ASSERT(!strcmp(before(s), "“"), "quotes: auto");
  s = styled(page,
             ".a { & p { font-weight: bold } &.b i { font-style: normal }"
             " @media (max-width: 700px) { display: none } }",
             640, "p");
  CMARKUP_TEST_ASSERT((s->attr & CTUI_ATTR_BOLD) && s->gone,
                      "nesting: descendant, &, and a nested @media");
  s = styled(page,
             ".a { & p { font-weight: bold } &.b i { font-style: normal }"
             "}",
             640, "i");
  CMARKUP_TEST_ASSERT(!(s->attr & CTUI_ATTR_ITALIC), "nesting: &.b i");
  s = styled(page,
             "@supports (display: grid) { p { font-weight: bold } }"
             "@supports not (display: grid) { i { display: none } }"
             "@layer x { p { font-style: italic } }",
             640, "p");
  CMARKUP_TEST_ASSERT((s->attr & CTUI_ATTR_BOLD) &&
                          (s->attr & CTUI_ATTR_ITALIC),
                      "@supports holds, @layer's rules count");
  s = styled(page,
             "@supports (display: grid) { p { font-weight: bold } }"
             "@supports not (display: grid) { i { display: none } }",
             640, "i");
  CMARKUP_TEST_ASSERT(!s->gone, "@supports not: skipped");
  s = styled(page,
             "body { font-size: 20px } p { font-size: 1.5em } "
             "i { font-size: small }",
             640, "p");
  CMARKUP_TEST_ASSERT(
      s->size == 24 && (s->attr & CTUI_ATTR_BOLD),
      "em against the parent (no <body>: 16 px), big = bold: %g %d", s->size,
      s->attr);
  s = styled("<body><p>a <small>b</small> <span class=big>c</span></p></body>",
             ".big { font-size: 2em }", 640, "small");
  CMARKUP_TEST_ASSERT(s->attr & CTUI_ATTR_DIM, "small text dim (%g)", s->size);
  s = styled("<body><p>a <small>b</small> <span class=big>c</span></p></body>",
             ".big { font-size: 2em }", 640, ".big");
  CMARKUP_TEST_ASSERT(s->attr & CTUI_ATTR_BOLD, "big text bold (%g)", s->size);
  s = styled("<p>a <span>b</span></p>",
             "p { font: italic bold 12px/30px Georgia, serif }", 640, "span");
  CMARKUP_TEST_ASSERT((s->attr & (CTUI_ATTR_BOLD | CTUI_ATTR_ITALIC)) ==
                              (CTUI_ATTR_BOLD | CTUI_ATTR_ITALIC) &&
                          s->size == 12,
                      "the font shorthand, inherited (%d %g)", s->attr,
                      s->size);
  s = styled("<p>a <code>b</code> <span class=m>c</span></p>",
             ".m { font-family: Menlo, Consolas, monospace }", 640, ".m");
  CMARKUP_TEST_ASSERT(s->mono, "monospace from a family list");
  s = styled("<ul class=nav><li>a</ul>", ".nav { list-style: none; }", 640,
             "li");
  CMARKUP_TEST_ASSERT(s->list == CMARKUP_CSS_LIST_NONE, "list-style: none");
  s = styled("<div class=x>a</div>", ".x { white-space: pre-wrap }", 640, ".x");
  CMARKUP_TEST_ASSERT(s->ws == CMARKUP_CSS_WS_PRE,
                      "pre-wrap is kept as written");
  s = styled("<a class=x>a</a>", ".x { display: block }", 640, ".x");
  CMARKUP_TEST_ASSERT(s->display == CMARKUP_CSS_BLOCK, "a made a block");
  s = styled("<div class=x>a</div>", ".x { display: inline flex }", 640, ".x");
  CMARKUP_TEST_ASSERT(s->display == CMARKUP_CSS_INLINE, "inline flex: inline");
  s = styled("<html><head><style>p{display:none}</style>"
             "<style media=print>i{display:none}</style></head>"
             "<body><p>x</p><i>y</i></body></html>",
             NULL, 640, "p");
  CMARKUP_TEST_ASSERT(s->gone, "the page's <style>");
  s = styled("<html><head><style>p{display:none}</style>"
             "<style media=print>i{display:none}</style></head>"
             "<body><p>x</p><i>y</i></body></html>",
             NULL, 640, "i");
  CMARKUP_TEST_ASSERT(!s->gone, "a print <style> left out");
  s = styled(page,
             "p { text-decoration: underline } i { text-decoration: none }",
             640, "i");
  CMARKUP_TEST_ASSERT(!(s->attr & CTUI_ATTR_UNDERLINE), "decoration off again");
  s = styled(page, "p { text-decoration: underline wavy red }", 640, "i");
  CMARKUP_TEST_ASSERT((s->attr & CTUI_ATTR_UNDERLINE) &&
                          CMARKUP_CSS_UL_STYLE(s->attr) == CTUI_UL_CURLY &&
                          CMARKUP_CSS_UL_HUE(s->attr) == CMARKUP_CSS_HUE_RED,
                      "the shorthand's style and colour, inherited (style %u, "
                      "hue %u)",
                      CMARKUP_CSS_UL_STYLE(s->attr),
                      CMARKUP_CSS_UL_HUE(s->attr));
  s = styled(page,
             "p { text-decoration-line: underline; text-decoration-style: "
             "dashed; text-decoration-color: #0000ff }",
             640, "p");
  CMARKUP_TEST_ASSERT((s->attr & CTUI_ATTR_UNDERLINE) &&
                          CMARKUP_CSS_UL_STYLE(s->attr) == CTUI_UL_DASHED &&
                          CMARKUP_CSS_UL_HUE(s->attr) == CMARKUP_CSS_HUE_BLUE,
                      "the longhands: dashed, blue");
  s = styled(page,
             "p { text-decoration: underline dotted green } i { "
             "text-decoration: none; text-decoration: underline }",
             640, "i");
  CMARKUP_TEST_ASSERT((s->attr & CTUI_ATTR_UNDERLINE) &&
                          CMARKUP_CSS_UL_STYLE(s->attr) == CTUI_UL_SINGLE &&
                          CMARKUP_CSS_UL_HUE(s->attr) == 0,
                      "none drops the style and colour it inherited");
  s = styled("<p><abbr title=x>HTML</abbr></p>", "", 640, "abbr");
  CMARKUP_TEST_ASSERT((s->attr & CTUI_ATTR_UNDERLINE) &&
                          CMARKUP_CSS_UL_STYLE(s->attr) == CTUI_UL_DOTTED,
                      "abbr with a title: dotted, as browsers draw it");
  s = styled(page, "p { font-weight: bold } i { font-weight: inherit }", 640,
             "i");
  CMARKUP_TEST_ASSERT(s->attr & CTUI_ATTR_BOLD, "inherit");
  s = styled("<center><p>x</p></center>", "", 640, "p");
  CMARKUP_TEST_ASSERT(s->align == CMARKUP_CSS_ALIGN_CENTER, "<center> centres");
  s = styled("<p align=right>x</p>", "", 640, "p");
  CMARKUP_TEST_ASSERT(s->align == CMARKUP_CSS_ALIGN_END, "align=right");
  s = styled("<p align=right class=l>x</p>", ".l { text-align: left }", 640,
             "p");
  CMARKUP_TEST_ASSERT(s->align == CMARKUP_CSS_ALIGN_START,
                      "a rule over align=");
  s = styled("<table align=center><tr><td>x</td></tr></table>", "", 640, "td");
  CMARKUP_TEST_ASSERT(s->align == CMARKUP_CSS_ALIGN_START,
                      "a table's align= places the table, not its text");
  s = styled("<ol class=x><li>a</ol>", ".x { list-style: none }", 640, "li");
  CMARKUP_TEST_ASSERT(s->list == CMARKUP_CSS_LIST_NONE,
                      "a shorthand over the UA's longhand (list-style)");
  s = styled("<b class=x>a</b>", ".x { font: 12px serif }", 640, "b");
  CMARKUP_TEST_ASSERT(!(s->attr & CTUI_ATTR_BOLD),
                      "the font shorthand resets the UA's bold");
  s = styled("<b class=x>a</b>", ".x { font: 12px serif; font-weight: 700 }",
             640, "b");
  CMARKUP_TEST_ASSERT(s->attr & CTUI_ATTR_BOLD, "a longhand after it counts");
  s = styled("<p class=x>a</p>",
             "p { background-color: #000 } .x { background: none }", 640, "p");
  CMARKUP_TEST_ASSERT(s->bg == 0xffffff, "background: none clears the colour");
  cmarkup_css_styles_free(&g_st);
}

/* v read as a colour: 0xRRGGBB, or -1; *a its alpha */
static long col(const char *v, int any, int dark, int *a) {
  uint32_t rgb;
  int alpha = -1;
  long out =
      cmarkup_css_color(v, any, 0x123456, dark, &rgb, &alpha) ? (long)rgb : -1;
  if (a) {
    *a = alpha;
  }
  return out;
}

static void test_color(void) {
  int a;
  CMARKUP_TEST_ASSERT(col("red", 0, 0, &a) == 0xff0000 && a == 255, "a name");
  CMARKUP_TEST_ASSERT(col("RebeccaPurple", 0, 0, NULL) == 0x663399 &&
                          col("grey", 0, 0, NULL) == 0x808080 &&
                          col("green", 0, 0, NULL) == 0x008000 &&
                          col("yellowgreen", 0, 0, NULL) == 0x9acd32 &&
                          col("aliceblue", 0, 0, NULL) == 0xf0f8ff,
                      "CSS's names, any case, CSS's own values (not X11's)");
  CMARKUP_TEST_ASSERT(col("#abc", 0, 0, &a) == 0xaabbcc && a == 255 &&
                          col("#11223380", 0, 0, &a) == 0x112233 && a == 0x80 &&
                          col("#a1b2c3", 0, 0, NULL) == 0xa1b2c3 &&
                          col("#abcd", 0, 0, &a) == 0xaabbcc && a == 0xdd &&
                          col("#abcde", 0, 0, NULL) == -1,
                      "hex: 3, 4, 6, 8 digits");
  CMARKUP_TEST_ASSERT(col("rgb(255, 0, 128)", 0, 0, NULL) == 0xff0080 &&
                          col("rgba(0,0,0,.5)", 0, 0, &a) == 0 && a == 128 &&
                          col("rgb(100% 50% 0% / 25%)", 0, 0, &a) == 0xff8000 &&
                          a == 64 &&
                          col("rgb(none 255 0)", 0, 0, NULL) == 0x00ff00,
                      "rgb(): commas, spaces, percentages, / alpha, none");
  CMARKUP_TEST_ASSERT(
      col("hsl(120, 100%, 50%)", 0, 0, NULL) == 0x00ff00 &&
          col("hsl(0.5turn 100% 25%)", 0, 0, NULL) == 0x008080 &&
          col("hsla(240deg 100% 50% / 1)", 0, 0, NULL) == 0x0000ff &&
          col("hwb(0 0% 0%)", 0, 0, NULL) == 0xff0000 &&
          col("hwb(0 50% 50%)", 0, 0, NULL) == 0x808080,
      "hsl(), hwb()");
  long ok = col("oklch(62.8% 0.2577 29.23)", 0, 0, NULL);
  long ol = col("oklab(0.452 -0.032 -0.185)", 0, 0, NULL);
  CMARKUP_TEST_ASSERT((ok >> 16) >= 0xfc && (ok >> 8 & 0xff) <= 4 &&
                          (ok & 0xff) <= 4 && (ol & 0xff) > 0xa0 &&
                          (ol >> 16) < 0x30,
                      "oklch() red, oklab() blue: %06lx %06lx", ok, ol);
  CMARKUP_TEST_ASSERT(col("light-dark(#fff, #000)", 0, 0, NULL) == 0xffffff &&
                          col("light-dark(#fff, #000)", 0, 1, NULL) == 0,
                      "light-dark() by the paper");
  CMARKUP_TEST_ASSERT(col("currentColor", 0, 0, NULL) == 0x123456 &&
                          col("transparent", 0, 0, &a) == 0 && a == 0 &&
                          col("Canvas", 0, 0, NULL) == 0xffffff,
                      "currentcolor, transparent, system colours");
  CMARKUP_TEST_ASSERT(col("FFcc00", 0, 0, NULL) == 0xffcc00 &&
                          col("336699", 0, 0, NULL) == 0x336699,
                      "HTML's hex without '#'");
  CMARKUP_TEST_ASSERT(
      col("nonsense", 0, 0, NULL) == -1 &&
          col("color-mix(in srgb, red, blue)", 0, 0, NULL) == -1 &&
          col("rgb(calc(1 + 2) 0 0)", 0, 0, NULL) == -1 &&
          col("rgb(1 2", 0, 0, NULL) == -1 && col("", 0, 0, NULL) == -1,
      "what isn't read");
  CMARKUP_TEST_ASSERT(
      col("url(x.png) no-repeat #eee", 1, 0, NULL) == 0xeeeeee &&
          col("linear-gradient(to right, #f00 0%, blue)", 1, 0, NULL) ==
              0xff0000 &&
          col("none", 1, 0, NULL) == -1 &&
          col("url(x.png) #eee", 0, 0, NULL) == -1,
      "the background shorthand's colour");
  CMARKUP_TEST_ASSERT(cmarkup_css_blend(0x000000, 128, 0xffffff) == 0x7f7f7f,
                      "blended");

  /* what a colour says, on white with black text */
  CMARKUP_TEST_ASSERT(
      cmarkup_css_hue(0x000000, 0xffffff, 0) == CMARKUP_CSS_HUE_NONE &&
          cmarkup_css_hue(0x333333, 0xffffff, 0) == CMARKUP_CSS_HUE_NONE &&
          cmarkup_css_hue(0x777777, 0xffffff, 0) == CMARKUP_CSS_HUE_DIM &&
          cmarkup_css_hue(0x59636e, 0xffffff, 0x1f2328) == CMARKUP_CSS_HUE_DIM,
      "greys: as dark as text = nothing, fainter = dim");
  CMARKUP_TEST_ASSERT(
      cmarkup_css_hue(0xcc0000, 0xffffff, 0) == CMARKUP_CSS_HUE_RED &&
          cmarkup_css_hue(0xe36209, 0xffffff, 0) == CMARKUP_CSS_HUE_YELLOW &&
          cmarkup_css_hue(0x22863a, 0xffffff, 0) == CMARKUP_CSS_HUE_GREEN &&
          cmarkup_css_hue(0x008b8b, 0xffffff, 0) == CMARKUP_CSS_HUE_CYAN &&
          cmarkup_css_hue(0x0645ad, 0xffffff, 0) == CMARKUP_CSS_HUE_BLUE &&
          cmarkup_css_hue(0x6f42c1, 0xffffff, 0) == CMARKUP_CSS_HUE_MAGENTA,
      "colours by hue");
  CMARKUP_TEST_ASSERT(
      cmarkup_css_hue(0x2a7ae2, 0xffffff, 0x2a7ae2) == CMARKUP_CSS_HUE_NONE &&
          cmarkup_css_hue(0x8b949e, 0x0d1117, 0xe6edf3) ==
              CMARKUP_CSS_HUE_DIM &&
          cmarkup_css_hue(0xc9d1d9, 0x0d1117, 0xe6edf3) == CMARKUP_CSS_HUE_NONE,
      "the page's own ink says nothing; a dark page's greys");

  /* through the cascade */
  const CMARKUP_CSS_STYLE *s =
      styled("<body><p>a <span class=e>b</span> <i>c</i></p></body>",
             "body { color: #24292f } .e { color: #cf222e } "
             "i { color: #6e7781 }",
             640, ".e");
  CMARKUP_TEST_ASSERT(s->color == 0xcf222e && s->hue == CMARKUP_CSS_HUE_RED,
                      "a red span: %06x %d", s->color, s->hue);
  s = styled("<body><p>a <span class=e>b</span> <i>c</i></p></body>",
             "body { color: #24292f } .e { color: #cf222e } "
             "i { color: #6e7781 }",
             640, "i");
  CMARKUP_TEST_ASSERT(s->hue == CMARKUP_CSS_HUE_DIM, "a muted one: dim");
  s = styled("<body><p>a <b>b</b></p></body>", "body { color: #2a7ae2 } ", 640,
             "b");
  CMARKUP_TEST_ASSERT(s->color == 0x2a7ae2 && s->hue == CMARKUP_CSS_HUE_NONE,
                      "body's colour inherited: nothing");
  s = styled("<div class=d><p>x</p><div>plain text</div></div>",
             ".d { background: #0d1117 url(a.png) } p { color: #8b949e }", 640,
             "p");
  CMARKUP_TEST_ASSERT(s->bg == 0x0d1117 && s->hue == CMARKUP_CSS_HUE_DIM,
                      "on a dark paper: %06x %d", s->bg, s->hue);
  s = styled("<div class=d><p>x</p></div>",
             ".d { background-color: rgb(0 0 0 / 50%) }", 640, "p");
  CMARKUP_TEST_ASSERT(s->bg == 0x7f7f7f, "a translucent paper, blended: %06x",
                      s->bg);
  s = styled("<p>a <span class=c>b</span></p>",
             "p { color: green } .c { color: currentcolor }", 640, ".c");
  CMARKUP_TEST_ASSERT(s->color == 0x008000, "currentcolor");
  s = styled("<p>a <font color=red>b</font></p>", "", 640, "font");
  CMARKUP_TEST_ASSERT(s->hue == CMARKUP_CSS_HUE_RED, "<font color>");
  s = styled("<p>a <font color=red class=k>b</font></p>", ".k { color: black }",
             640, "font");
  CMARKUP_TEST_ASSERT(s->hue == CMARKUP_CSS_HUE_NONE,
                      "a rule over <font color>");
  s = styled("<body text=\"#0000cc\"><table bgcolor=000000><tr><td>"
             "<p>x</p></td></tr></table></body>",
             "", 640, "p");
  CMARKUP_TEST_ASSERT(s->bg == 0 && s->color == 0x0000cc &&
                          s->hue == CMARKUP_CSS_HUE_NONE,
                      "<body text>, bgcolor= without '#': %06x %06x %d", s->bg,
                      s->color, s->hue);
  s = styled("<p class=x>a</p><p>more text</p>",
             ":root { --warn: #b35900 } .x { color: var(--warn) }", 640, "p");
  CMARKUP_TEST_ASSERT(s->hue == CMARKUP_CSS_HUE_YELLOW, "through var()");
  s = styled("<body><main><p>most of the text</p><p class=r>red</p>"
             "</main></body>",
             "main { color: #003366 } .r { color: #c00 }", 640, "p");
  CMARKUP_TEST_ASSERT(s->hue == CMARKUP_CSS_HUE_NONE,
                      "the page's ink set on a wrapper: still nothing");
  s = styled("<body><main><p>most of the text</p><p class=r>red</p>"
             "</main></body>",
             "main { color: #003366 } .r { color: #c00 }", 640, ".r");
  CMARKUP_TEST_ASSERT(s->hue == CMARKUP_CSS_HUE_RED, "and a red beside it");
  s = styled("<p>a</p><pre>long long long long code</pre>",
             "pre { color: #c00 }", 640, "pre");
  CMARKUP_TEST_ASSERT(s->hue == CMARKUP_CSS_HUE_RED,
                      "code doesn't count toward the page's ink");
  cmarkup_css_styles_free(&g_st);
}

/* every ::before of what sel picks, joined by '|' */
static const char *befores(const char *html, const char *css, const char *sel) {
  static char out[512];
  styled(html, css, 640, sel);
  char err[100];
  CMARKUP_CSS_SEL *x = cmarkup_css_sel_parse(sel, err, sizeof err);
  int *mm;
  int n = x ? cmarkup_css_select(x, g_d, 0, &mm) : 0;
  out[0] = '\0';
  for (int i = 0; i < n; i++) {
    size_t k = strlen(out);
    snprintf(out + k, sizeof out - k, "%s%s", i ? "|" : "",
             g_st.text.s + g_st.el[mm[i]].before);
  }
  if (n > 0) {
    free(mm);
  }
  cmarkup_css_sel_free(x);
  return out;
}

static void test_counters(void) {
  const char *got =
      befores("<h2>a</h2><p>x</p><h2>b</h2><h2>c</h2>",
              "h2::before { counter-increment: sec; content: counter(sec) "
              "'. ' }",
              "h2");
  CMARKUP_TEST_ASSERT(!strcmp(got, "1. |2. |3. "),
                      "an increment alone numbers on: %s", got);
  got = befores("<body><h1>A</h1><h2>a</h2><h2>b</h2><h1>B</h1><h2>c</h2>"
                "</body>",
                "body { counter-reset: h1 } h1 { counter-reset: h2 }"
                "h1::before { counter-increment: h1; content: counter(h1) "
                "' ' } h2::before { counter-increment: h2; content: "
                "counter(h1) '.' counter(h2) ' ' }",
                "h1, h2");
  CMARKUP_TEST_ASSERT(!strcmp(got, "1 |1.1 |1.2 |2 |2.1 "),
                      "sections: a sibling's reset takes the place: %s", got);
  got = befores("<ol><li>a<ol><li>b</li><li>c<ol><li>d</li></ol></li></ol>"
                "</li><li>e</li></ol>",
                "ol { counter-reset: item; list-style: none }"
                "li::before { counter-increment: item; content: "
                "counters(item, '.') ' ' }",
                "li");
  CMARKUP_TEST_ASSERT(!strcmp(got, "1 |1.1 |1.2 |1.2.1 |2 "),
                      "nested counters(): %s", got);
  got = befores("<div class=r><p>a</p><p>b</p><p class=s>c</p><p>d</p></div>",
                ".r { counter-reset: n 9 } p { counter-increment: n -1 }"
                ".s { counter-set: n 100 } p::before { content: counter(n, "
                "upper-roman) ':' counter(n, lower-alpha) ' ' }",
                "p");
  CMARKUP_TEST_ASSERT(!strcmp(got, "VIII:h |VII:g |C:cv |XCIX:cu "),
                      "reset to, by, set, styles: %s", got);
  got = befores("<p class=a>x</p><p class=b hidden>y</p><p class=c>z</p>",
                "p { counter-increment: q } p::before { content: counter(q, "
                "decimal-leading-zero) }",
                "p");
  CMARKUP_TEST_ASSERT(!strcmp(got, "01||02"), "a hidden one doesn't count: %s",
                      got);
  got = befores("<p>x</p>",
                ":root { --c: k 5 } p { counter-reset: var(--c) } "
                "p::before { content: counter(k) counter(none-such) }",
                "p");
  CMARKUP_TEST_ASSERT(!strcmp(got, "50"),
                      "through var(); none in scope: 0 (%s)", got);
  cmarkup_css_styles_free(&g_st);
}

/* w2: the box's values in cells -- padding and margin shorthands, sides,
 * auto, borders by side, widths, flex and its items */
static const CMARKUP_CSS_BOX *boxed(const char *html, const char *css,
                                    const char *sel) {
  const CMARKUP_CSS_STYLE *s = styled(html, css, 640, sel);
  return &g_st.box[s - g_st.el];
}

static void test_box(void) {
  const char *page = "<div id=a><p id=b>x <span id=c>y</span></p></div>";
  const CMARKUP_CSS_BOX *b =
      boxed(page, "#a { padding: 16px 4px 32px 1em; margin: 0 auto }", "#a");
  CMARKUP_TEST_ASSERT(
      b->pad[0] == 1 && b->pad[1] == 0 && b->pad[2] == 2 && b->pad[3] == 2,
      "padding: lines top and bottom, columns at the sides, 4 px "
      "nothing (%d %d %d %d)",
      b->pad[0], b->pad[1], b->pad[2], b->pad[3]);
  CMARKUP_TEST_ASSERT(b->auto_margin ==
                          ((1 << CMARKUP_CSS_RIGHT) | (1 << CMARKUP_CSS_LEFT)),
                      "margin: 0 auto centres (%d)", b->auto_margin);
  CMARKUP_TEST_ASSERT(b->left_set, "a left side set");
  b = boxed(page, "#a { padding-left: 24px; padding: 8px }", "#a");
  CMARKUP_TEST_ASSERT(b->pad[3] == 1, "a shorthand after a longhand wins");
  b = boxed(page, "#a { padding: 8px; padding-left: 24px }", "#a");
  CMARKUP_TEST_ASSERT(b->pad[3] == 3 && b->pad[1] == 1,
                      "a longhand after it wins its side");
  b = boxed(page, "#a { margin-inline-start: 16px; padding-inline: 2em 0 }",
            "#a");
  CMARKUP_TEST_ASSERT(b->margin[3] == 2 && b->pad[3] == 4 && b->pad[1] == 0,
                      "logical sides: inline start is the left");
  b = boxed(page, "#a { border: 1px solid #ccc; border-radius: 6px }", "#a");
  CMARKUP_TEST_ASSERT(b->border[0] && b->border[1] && b->border[2] &&
                          b->border[3] && b->round,
                      "a border all round, rounded");
  b = boxed(page, "#a { border: 0; border-bottom: 1px solid }", "#a");
  CMARKUP_TEST_ASSERT(!b->border[0] && b->border[2] && !b->border[3],
                      "a bottom border only");
  b = boxed(page, "#a { border-width: 1px }", "#a");
  CMARKUP_TEST_ASSERT(!b->border[0], "a width without a style draws nothing");
  b = boxed(page, "#a { border: 2px none; border-style: solid none }", "#a");
  CMARKUP_TEST_ASSERT(b->border[0] && !b->border[1] && b->border[2],
                      "border-style by sides");
  b = boxed(page, "#a { width: 50%; max-width: 300px; min-width: 2em }", "#a");
  CMARKUP_TEST_ASSERT(
      b->width.v == 50 && b->width.pct && b->max_width.v == 37 &&
          !b->max_width.pct && b->min_width.v == 4,
      "widths: a percentage, px as columns (%d)", b->max_width.v);
  b = boxed(page, "#a { width: auto }", "#a");
  CMARKUP_TEST_ASSERT(b->width.v < 0, "width: auto is none");
  b = boxed(page,
            "#a { display: flex; flex-flow: row wrap; gap: 16px 8px;"
            " justify-content: space-between; align-items: center }",
            "#a");
  CMARKUP_TEST_ASSERT(b->flow == CMARKUP_CSS_FLEX_ROW && b->wrap &&
                          b->gap[0] == 1 && b->gap[1] == 1 &&
                          b->justify == CMARKUP_CSS_JUSTIFY_BETWEEN &&
                          b->align == CMARKUP_CSS_ITEMS_CENTER,
                      "a flex row: wrap, gaps, justify, align");
  b = boxed(page, "#a { display: flex; flex-direction: column }", "#a");
  CMARKUP_TEST_ASSERT(b->flow == CMARKUP_CSS_FLEX_COLUMN, "a flex column");
  b = boxed(page, "#a { display: grid }", "#a");
  CMARKUP_TEST_ASSERT(b->flow == CMARKUP_CSS_FLEX_COLUMN, "a grid stacks (w3)");
  b = boxed(page, "#a { display: inline-flex }", "#a");
  CMARKUP_TEST_ASSERT(b->flow == CMARKUP_CSS_FLOW,
                      "inline-flex stays in the line (its children inline)");
  b = boxed(page, "#b { flex: 1 }", "#b");
  CMARKUP_TEST_ASSERT(b->grow == 1 && b->shrink == 1 && b->basis.v == 0 &&
                          b->basis.pct,
                      "flex: 1 is 1 1 0%%");
  b = boxed(page, "#b { flex: 0 0 160px; order: -1 }", "#b");
  CMARKUP_TEST_ASSERT(b->grow == 0 && b->shrink == 0 && b->basis.v == 20 &&
                          b->order == -1,
                      "flex: 0 0 160px, order -1");
  b = boxed(page, "#b { flex: none }", "#b");
  CMARKUP_TEST_ASSERT(b->grow == 0 && b->shrink == 0, "flex: none");
  b = boxed(page, "#c { float: left; background: url(i.png) no-repeat }", "#c");
  CMARKUP_TEST_ASSERT(b->floated && b->icon, "a float; a background image");
  /* l2: a placed box in the gap the next block's margin leaves */
  const char *sides = "<div id=w><div id=side>s</div><script></script>"
                      "<div id=main>m</div></div>";
  const char *scp = "#w { position: relative }"
                    "#side { position: absolute; top: .5rem; left: 1.5rem;"
                    " width: 13.75rem }"
                    "#main { margin: 0 1.5rem 0 17rem }";
  b = boxed(sides, scp, "#side");
  CMARKUP_TEST_ASSERT(b->floated == CMARKUP_CSS_FLOAT_LEFT &&
                          b->margin[CMARKUP_CSS_LEFT] == 3,
                      "SCP's sidebar: a float moved over by its left (%d, %d)",
                      b->floated, b->margin[CMARKUP_CSS_LEFT]);
  b = boxed(sides,
            "#side { position: absolute; right: 0; width: 200px }"
            "#main { margin-right: 220px }",
            "#side");
  CMARKUP_TEST_ASSERT(b->floated == CMARKUP_CSS_FLOAT_RIGHT,
                      "the same on the right");
  b = boxed(sides,
            "#side { position: absolute; left: 1.5rem; width: 13.75rem }"
            "#main { margin-left: 10rem }",
            "#side");
  CMARKUP_TEST_ASSERT(!b->floated, "a gap too narrow: as it was");
  b = boxed(sides, "#side { position: absolute; left: 0; width: 100px }",
            "#side");
  CMARKUP_TEST_ASSERT(!b->floated, "no gap (a dropdown, a badge): as it was");
  b = boxed(sides,
            "#side { position: absolute; left: 0 }"
            "#main { margin-left: 17rem }",
            "#side");
  CMARKUP_TEST_ASSERT(!b->floated, "no width: as it was");
  b = boxed(sides,
            "#side { left: 0; width: 100px } #main { margin-left: 17rem }",
            "#side");
  CMARKUP_TEST_ASSERT(!b->floated, "not placed: as it was");
  const CMARKUP_CSS_STYLE *s = styled(page, "#b { display: flex }", 640, "#c");
  CMARKUP_TEST_ASSERT(s->display == CMARKUP_CSS_BLOCK,
                      "a flex container's inline child is a block");
  s = styled(page,
             "#c::before { content: '1'; padding-right: .5em }"
             "#c::after { content: '2'; margin-left: 8px }",
             640, "#c");
  CMARKUP_TEST_ASSERT(!strcmp(before(s), "1 ") && !strcmp(after(s), " 2"),
                      "a pseudo-element's padding by the text: a space ('%s' "
                      "'%s')",
                      before(s), after(s));
  b = boxed(page, "", "#a");
  CMARKUP_TEST_ASSERT(!b->pad[3] && !b->border[0] && b->width.v < 0 &&
                          b->flow == CMARKUP_CSS_FLOW && !b->left_set,
                      "the UA's sheet sets no box");
}

/* n4: what the look draws -- shadows, the vertical sides in px, a
 * border's colour, a background as a panel */
static void test_n4(void) {
  const char *page = "<div id=a><p id=b>x <span id=c>y</span></p></div>";
  const CMARKUP_CSS_BOX *b =
      boxed(page, "#a { box-shadow: 0 1px 3px rgba(0,0,0,.3) }", "#a");
  CMARKUP_TEST_ASSERT(b->shadow == 1, "a card's shadow: raised");
  b = boxed(page, "#a { box-shadow: inset 0 2px 4px #000 }", "#a");
  CMARKUP_TEST_ASSERT(b->shadow == 2, "an inset one: sunken");
  b = boxed(page, "#a { box-shadow: 0 0 0 1px #d0d7de }", "#a");
  CMARKUP_TEST_ASSERT(b->shadow == 0,
                      "a 1 px ring (a border's stand-in): none");
  b = boxed(page, "#a { box-shadow: 0 0 0 1px #ddd, 0 8px 24px #0003 }", "#a");
  CMARKUP_TEST_ASSERT(b->shadow == 1, "a list: one that shows will do");
  b = boxed(page, "#a { box-shadow: none }", "#a");
  CMARKUP_TEST_ASSERT(b->shadow == 0, "none");
  b = boxed(page, "#a { margin: 24px 0 8px; padding: 4px 1em 40px }", "#a");
  CMARKUP_TEST_ASSERT(b->vpx[0] == 24 && b->vpx[1] == 8 && b->vpx[2] == 4 &&
                          b->vpx[3] == 40 && b->vset == 3,
                      "the vertical sides in px (%d %d %d %d, set %d)",
                      b->vpx[0], b->vpx[1], b->vpx[2], b->vpx[3], b->vset);
  b = boxed(page, "#a { margin: 1em; margin-bottom: -20px }", "#a");
  CMARKUP_TEST_ASSERT(b->vpx[0] == 16 && b->vpx[1] == 0 && b->vset == 3,
                      "em as px, a negative margin none");
  b = boxed(page, "#a { padding-top: 12px }", "#a");
  CMARKUP_TEST_ASSERT(b->vpx[2] == 12 && b->vset == 0,
                      "padding alone: no margin said");
  b = boxed(page, "#a { border: 2px solid #d00 }", "#a");
  CMARKUP_TEST_ASSERT(b->border_hue == CMARKUP_CSS_HUE_RED &&
                          (b->border_rgb & 0xffffffu) == 0xdd0000u,
                      "a red border says red (%d)", b->border_hue);
  b = boxed(page, "#a { border: 1px solid #d0d7de }", "#a");
  CMARKUP_TEST_ASSERT(b->border_hue == 0, "a grey one nothing");
  b = boxed(page, "#a { border: 1px solid; border-color: #0969da }", "#a");
  CMARKUP_TEST_ASSERT(b->border_hue == CMARKUP_CSS_HUE_BLUE,
                      "border-color over the shorthand's");
  b = boxed(page, "#a { border-bottom: 3px dotted green }", "#a");
  CMARKUP_TEST_ASSERT(b->border_hue == CMARKUP_CSS_HUE_GREEN,
                      "a side's colour");

  /* backgrounds against the page's paper (the one most text is on) */
  CMARKUP_TEST_ASSERT(
      cmarkup_css_panel(0xffffff, 0xffffff) == CMARKUP_CSS_PANEL_NONE &&
          cmarkup_css_panel(0xfcfcfc, 0xffffff) == CMARKUP_CSS_PANEL_NONE &&
          cmarkup_css_panel(0xf6f8fa, 0xffffff) == CMARKUP_CSS_PANEL_LIGHT &&
          cmarkup_css_panel(0xdddddd, 0xffffff) == CMARKUP_CSS_PANEL_LIGHT &&
          cmarkup_css_panel(0xc0c0c0, 0xffffff) == CMARKUP_CSS_PANEL_FACE &&
          cmarkup_css_panel(0x24292f, 0xffffff) == CMARKUP_CSS_PANEL_FACE &&
          cmarkup_css_panel(0xddf4ff, 0xffffff) == CMARKUP_CSS_PANEL_CYAN &&
          cmarkup_css_panel(0xfff8c5, 0xffffff) == CMARKUP_CSS_PANEL_YELLOW &&
          cmarkup_css_panel(0xff6600, 0xf6f6ef) == CMARKUP_CSS_PANEL_YELLOW &&
          cmarkup_css_panel(0xffcccc, 0xffffff) == CMARKUP_CSS_PANEL_RED &&
          cmarkup_css_panel(0x0d1117, 0x0d1117) == CMARKUP_CSS_PANEL_NONE &&
          cmarkup_css_panel(0x161b22, 0x0d1117) == CMARKUP_CSS_PANEL_LIGHT,
      "panels: the paper, light and darker greys, pale and strong colours, "
      "dark pages alike");
  const char *two = "<div id=a><p id=b>most of the text is here, on white "
                    "paper</p><p id=d>x <span id=c>y</span></p></div>";
  const CMARKUP_CSS_STYLE *st = styled(
      two, "#d { background: #c0c0c0 } #c { background: #ddf4ff }", 640, "#d");
  CMARKUP_TEST_ASSERT(st->panel == CMARKUP_CSS_PANEL_FACE, "an element's: %d",
                      st->panel);
  st = styled(two, "#d { background: #c0c0c0 } #c { background: #ddf4ff }", 640,
              "#c");
  CMARKUP_TEST_ASSERT(st->panel == CMARKUP_CSS_PANEL_CYAN, "a span's: %d",
                      st->panel);
  st = styled(two, "#d { background: #c0c0c0 }", 640, "#b");
  CMARKUP_TEST_ASSERT(st->panel == CMARKUP_CSS_PANEL_NONE, "the paper's: none");
}

/* a page's CSS-only menus: what a :hover rule shows, found with it
 * assumed; :hover itself still matches nothing */
static void test_dropdowns(void) {
  const char *html = "<ul class=nav><li><a href=#>Menu</a><ul id=m><li>"
                     "<a href=/a>A</a></ul></li></ul><div id=gone></div>"
                     "<p id=v><span id=s>s</span></p>";
  const char *css = ".nav ul {display: none} .nav li:hover > ul {display: "
                    "block} #gone {display: none} #s {visibility: hidden} "
                    "p:focus-within #s {visibility: visible} "
                    "a:hover {color: red}";
  const CMARKUP_CSS_STYLE *m = styled(html, css, 640, "#m");
  CMARKUP_TEST_ASSERT(m->gone && m->dropdown,
                      "a list shown by li:hover: gone, a drop-down");
  CMARKUP_TEST_ASSERT(!styled(html, css, 640, "#gone")->dropdown,
                      "one nothing shows: not one");
  CMARKUP_TEST_ASSERT(styled(html, css, 640, "#s")->dropdown,
                      ":focus-within and visibility: visible count too");
  CMARKUP_TEST_ASSERT(styled(html, css, 640, "a")->color != 0xff0000,
                      "a:hover's colour isn't the link's");
  CMARKUP_TEST_ASSERT(!sel("li:hover") || !strcmp(sel("li:hover"), ""),
                      "a selector query: :hover matches nothing ('%s')",
                      sel("li:hover"));
  /* the pointer on the menu's item: its list shows no more than without
   * (a drop-down still, not text pushed aside); a:hover's colour does */
  for (int e = 1; e < g_d->nnodes; e++) {
    if (!strcmp(cmarkup_dom_name(g_d, e), "a")) {
      g_d->hover = e;
      break;
    }
  }
  const char *sheet = css;
  CMARKUP_CSS_MEDIA md = {.width = 640, .height = 400};
  CMARKUP_CSS_SHEET *sh = cmarkup_css_sheet_parse(sheet, strlen(sheet), &md);
  cmarkup_css_styles_free(&g_st);
  cmarkup_css_cascade(g_d, &sh, 1, &md, &g_st);
  cmarkup_css_sheet_free(sh);
  int a = g_d->hover, ml = -1;
  for (int e = 1; e < g_d->nnodes; e++) {
    const char *id = cmarkup_dom_attr(g_d, e, "id");
    ml = id && !strcmp(id, "m") ? e : ml;
  }
  CMARKUP_TEST_ASSERT(a > 0 && ml > 0 && g_st.el[a].color == 0xff0000,
                      "hovered: a:hover's colour is the link's (%06x)",
                      a > 0 ? g_st.el[a].color : 0);
  CMARKUP_TEST_ASSERT(ml > 0 && g_st.el[ml].gone && g_st.el[ml].dropdown,
                      "hovered: li:hover > ul still a drop-down");
  /* what the pointer coming or going can change: the links (a:hover),
   * the items (li:hover; the rule that shows stays still, so not those),
   * p (p:focus-within) */
  CMARKUP_TEST_ASSERT(g_st.live && (g_st.live[a] & CMARKUP_CSS_LIVE_HOVER) &&
                          !(g_st.live[ml] & CMARKUP_CSS_LIVE_HOVER) &&
                          !g_st.live_all,
                      "live: the links, not the list");
  int v = -1;
  for (int e = 1; e < g_d->nnodes; e++) {
    const char *id = cmarkup_dom_attr(g_d, e, "id");
    v = id && !strcmp(id, "v") ? e : v;
  }
  CMARKUP_TEST_ASSERT(v > 0 && !(g_st.live[v] & CMARKUP_CSS_LIVE_FOCUS),
                      "p:focus-within shows: still, not live");
  g_d->hover = 0;
  /* nested: the element the :hover is of -- :not()'s its compound's,
   * :has()'s the one inside; a rule of nothing honoured: none */
  styled("<ul id=u><li id=i><a id=a href=#>x</a></ul><p id=p>t</p>",
         "a:not(:hover) {color: red} ul:has(> li:hover) {color: blue} "
         "p:focus {zoom: 2}",
         640, "#u");
  int ids[4] = {0};
  static const char *const names[] = {"u", "i", "a", "p"};
  for (int e = 1; e < g_d->nnodes; e++) {
    const char *id = cmarkup_dom_attr(g_d, e, "id");
    for (int k = 0; id && k < 4; k++) {
      ids[k] = !strcmp(id, names[k]) ? e : ids[k];
    }
  }
  CMARKUP_TEST_ASSERT(
      g_st.live && g_st.live[ids[2]] == CMARKUP_CSS_LIVE_HOVER &&
          g_st.live[ids[1]] == CMARKUP_CSS_LIVE_HOVER && !g_st.live[ids[0]] &&
          !g_st.live[ids[3]],
      "live: a (:not), li (:has), not ul, not p (zoom isn't "
      "honoured): %d %d %d %d",
      g_st.live ? g_st.live[ids[0]] : -1, g_st.live ? g_st.live[ids[1]] : -1,
      g_st.live ? g_st.live[ids[2]] : -1, g_st.live ? g_st.live[ids[3]] : -1);
  const char *nested = "<ul class=nav><li><a href=#>M</a><ul><li><a>x</a>"
                       "<ul id=deep><li>y</ul></ul></ul>";
  CMARKUP_TEST_ASSERT(!styled(nested, css, 640, "#deep")->dropdown,
                      "inside a drop-down (its parent gone): not another");
}

/* the dev console's Styles: an element's rules, strongest first, and
 * what was computed */
static void test_explain(void) {
  doc("<div id=a class='x y' style='color: red'><p>t</p></div>");
  const char *css = "div {margin: 0} .x.y {color: blue !important} "
                    "#a > p {color: green} div:not(.z) {padding: 8px} "
                    "[class~=y] {display: block} div:hover {color: pink}";
  CMARKUP_CSS_MEDIA m = {.width = 640, .height = 400};
  CMARKUP_CSS_SHEET *sh = cmarkup_css_sheet_parse(css, strlen(css), &m);
  CTUI_BUF out = {0};
  char err[100];
  CMARKUP_CSS_SEL *x = cmarkup_css_sel_parse("#a", err, sizeof err);
  int *mm;
  int e = cmarkup_css_select(x, g_d, 0, &mm) == 1 ? mm[0] : -1;
  if (e >= 0) {
    free(mm);
  }
  cmarkup_css_sel_free(x);
  int rc = cmarkup_css_explain(g_d, &sh, 1, &m, e, &out);
  const char *t = out.s ? out.s : "";
  const char *st = strstr(t, "element style=\n  color: red;");
  const char *xy = strstr(t, ".x.y  (<style>)\n  color: blue !important;");
  const char *nz = strstr(t, "div:not(.z)  (<style>)");
  const char *at = strstr(t, "[class~=\"y\"]");
  const char *dv = strstr(t, "div  (<style>)\n  margin: 0;");
  CMARKUP_TEST_ASSERT(rc == 0 && st && xy && nz && at && dv && st < xy &&
                          xy < nz && nz < at && at < dv && !strstr(t, "#a > p"),
                      "the style attribute, then the rules strongest first, "
                      "selectors written out; not one matching its child:\n%s",
                      t);
  CMARKUP_TEST_ASSERT(
      strstr(t, "div:hover  (<style>)  on hover\n  color: pink;"),
      "a rule that needs the pointer: marked");
  CMARKUP_TEST_ASSERT(strstr(t, "computed\n  display: block") &&
                          strstr(t, "color: #0000ff") &&
                          strstr(t, "padding: 8 8 8 8 px"),
                      "what was computed: display, the !important colour over "
                      "the attribute's, padding");
  free(out.s);
  out = (CTUI_BUF){0};
  CMARKUP_TEST_ASSERT(cmarkup_css_explain(g_d, &sh, 1, &m, 0, &out) == -1,
                      "the document node: not an element");
  free(out.s);
  cmarkup_css_sheet_free(sh);
}

static void test_outline(void) {
  const CMARKUP_CSS_BOX *b =
      boxed("<div>", "div {outline: 2px dotted red}", "div");
  CMARKUP_TEST_ASSERT(
      b->outline && b->border[0] && b->border[3] &&
          b->border_style[1] == CMARKUP_CSS_BORDER_DOTTED &&
          b->border_px[2] == 2 && b->border_hue == CMARKUP_CSS_HUE_RED,
      "an outline: the border of a box without one, its colour");
  b = boxed("<div>", "div {border: 1px solid; outline: 3px dashed}", "div");
  CMARKUP_TEST_ASSERT(!b->outline && b->border_px[0] == 1 &&
                          b->border_style[0] == CMARKUP_CSS_BORDER_SOLID,
                      "a border and an outline: the border");
  b = boxed("<div>", "div {outline-style: solid; outline-width: thin}", "div");
  CMARKUP_TEST_ASSERT(b->outline && b->border_px[0] == 1,
                      "outline-style and -width");
  CMARKUP_TEST_ASSERT(!boxed("<div>", "div {outline: none}", "div")->outline &&
                          !boxed("<div>", "div {outline: 0}", "div")->outline,
                      "none, 0: no outline");
}

static void test_side_colours(void) {
  const CMARKUP_CSS_BOX *b =
      boxed("<div>",
            "div {border: 1px solid; border-color: red rgb(0, 0, 255)}", "div");
  CMARKUP_TEST_ASSERT(
      b->side_hue[CMARKUP_CSS_TOP] == CMARKUP_CSS_HUE_RED &&
          b->side_hue[CMARKUP_CSS_BOTTOM] == CMARKUP_CSS_HUE_RED &&
          b->side_hue[CMARKUP_CSS_LEFT] == CMARKUP_CSS_HUE_BLUE &&
          b->side_hue[CMARKUP_CSS_RIGHT] == CMARKUP_CSS_HUE_BLUE,
      "border-color's two values: top and bottom, the sides");
  b = boxed("<div>",
            "div {border: 1px solid green; border-left: 4px solid red}", "div");
  CMARKUP_TEST_ASSERT(b->side_hue[CMARKUP_CSS_LEFT] == CMARKUP_CSS_HUE_RED &&
                          b->side_hue[CMARKUP_CSS_TOP] == CMARKUP_CSS_HUE_GREEN,
                      "a side's shorthand over border's");
  b = boxed("<div>", "div {border: 1px solid; border-left: 4px solid red}",
            "div");
  CMARKUP_TEST_ASSERT(b->side_hue[CMARKUP_CSS_LEFT] == CMARKUP_CSS_HUE_RED &&
                          !b->side_hue[CMARKUP_CSS_TOP],
                      "the others without a colour say nothing");
}

static void test_fit(void) {
  CMARKUP_TEST_ASSERT(
      boxed("<img>", "img {object-fit: cover}", "img")->fit ==
              CMARKUP_CSS_FIT_COVER &&
          boxed("<img>", "img {object-fit: scale-down}", "img")->fit ==
              CMARKUP_CSS_FIT_SCALE_DOWN &&
          boxed("<img>", "img {object-fit: contain}", "img")->fit ==
              CMARKUP_CSS_FIT_CONTAIN &&
          boxed("<img>", "img {object-fit: none}", "img")->fit ==
              CMARKUP_CSS_FIT_NONE &&
          boxed("<img>", "img {object-fit: inherit}", "img")->fit ==
              CMARKUP_CSS_FIT_FILL &&
          boxed("<img>", "p {}", "img")->fit == CMARKUP_CSS_FIT_FILL,
      "object-fit: its words; none said, fill");
}

/* w3: a grid's columns (grid-template-columns and its shorthands, repeat,
 * minmax, names, areas) and its items' places */
static const CMARKUP_CSS_GRID *grid_of(const CMARKUP_CSS_BOX *b) {
  return b->flow == CMARKUP_CSS_GRID_FLOW && b->grid > 0 &&
                 b->grid <= g_st.ngrids
             ? &g_st.grids[b->grid - 1]
             : NULL;
}

/* calc(), min(), max(), clamp() in lengths: px, a percentage and px
 * more, numbers only as factors */
static void test_calc(void) {
  const char *page = "<div id=a><p id=b>x</p></div>";
  const CMARKUP_CSS_BOX *b = boxed(
      page, "#a { width: calc(100% - 2rem); max-width: calc(600px + 2 * 1em) }",
      "#a");
  CMARKUP_TEST_ASSERT(b->width.v == 100 && b->width.pct && b->width.off == -4 &&
                          b->max_width.v == 79 && !b->max_width.pct,
                      "widths: 100%% less 4 columns, 632 px (%d %d %d)",
                      b->width.v, b->width.off, b->max_width.v);
  b = boxed(page,
            "#a { padding: calc(8px * 2) 0; margin-left: calc((20px - 4px) / "
            "2) }",
            "#a");
  CMARKUP_TEST_ASSERT(b->pad[0] == 1 && b->pad[3] == 0 && b->margin[3] == 1,
                      "sides: products, quotients, brackets (%d %d %d)",
                      b->pad[0], b->pad[3], b->margin[3]);
  b = boxed(page, "#a { width: min(100%, 400px) }", "#a");
  CMARKUP_TEST_ASSERT(b->width.v == 50 && !b->width.pct,
                      "min(100%%, 400px) at 640 px: 400 px");
  b = boxed(page, "#a { width: max(50%, 200px) }", "#a");
  CMARKUP_TEST_ASSERT(b->width.v == 50 && b->width.pct && !b->width.off,
                      "max(50%%, 200px) at 640 px: 50%%");
  b = boxed(page, "#a { width: clamp(10px, 50%, 200px) }", "#a");
  CMARKUP_TEST_ASSERT(b->width.v == 25 && !b->width.pct,
                      "clamp(10px, 50%%, 200px) at 640 px: 200 px");
  const char *bad[] = {"calc(10px * 2px)", "calc(2)",          "calc(1px + 2)",
                       "calc(10px / 0)",   "calc(10px / 2px)", "calc(1px +2px)",
                       "calc(10px",        "calc()",           "foo(10px)",
                       "min(1px, 2)"};
  for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
    char css[64];
    snprintf(css, sizeof css, "#a { width: %s }", bad[i]);
    b = boxed(page, css, "#a");
    CMARKUP_TEST_ASSERT(b->width.v < 0, "%s: unread", bad[i]);
  }
  const CMARKUP_CSS_GRID *g =
      grid_of(boxed(page,
                    "#a { display: grid; grid-template-columns: auto 0 "
                    "minmax(0, calc(100% - 296px - 24px)) }",
                    "#a"));
  CMARKUP_TEST_ASSERT(
      g && g->n == 3 && g->t[2].hi_kind == CMARKUP_CSS_TRACK_PCT &&
          g->t[2].hi == 100 && g->t[2].hi_off == -40,
      "a track's calc(): 100%% less 40 columns (GitHub's Layout)");
  g = grid_of(
      boxed(page, "#a { display: grid; grid-template-columns: calc(10em) 1fr }",
            "#a"));
  CMARKUP_TEST_ASSERT(g && g->n == 2 && g->t[0].lo == 20 &&
                          g->t[0].lo_kind == CMARKUP_CSS_TRACK_CELLS,
                      "calc(10em) a track of 20 columns");
}

static void test_grid(void) {
  const char *page = "<div id=a><p id=b>x</p><p id=c>y</p></div>";
  const CMARKUP_CSS_BOX *b = boxed(
      page, "#a { display: grid; grid-template-columns: 200px 1fr 25% auto }",
      "#a");
  const CMARKUP_CSS_GRID *g = grid_of(b);
  CMARKUP_TEST_ASSERT(
      g && g->n == 4 && !g->fill && g->t[0].lo == 25 && g->t[0].hi == 25 &&
          g->t[0].lo_kind == CMARKUP_CSS_TRACK_CELLS &&
          g->t[1].hi_kind == CMARKUP_CSS_TRACK_FR && g->t[1].hi == 100 &&
          g->t[1].lo_kind == CMARKUP_CSS_TRACK_AUTO &&
          g->t[2].lo_kind == CMARKUP_CSS_TRACK_PCT && g->t[2].lo == 25 &&
          g->t[3].hi_kind == CMARKUP_CSS_TRACK_AUTO,
      "tracks: 200px in columns, 1fr a share from its content up, 25%%, "
      "auto");
  g = grid_of(boxed(page,
                    "#a { display: grid; grid-template-columns: "
                    "repeat(3, minmax(0, 1fr)) 2.5fr }",
                    "#a"));
  CMARKUP_TEST_ASSERT(g && g->n == 4 && g->t[2].lo == 0 &&
                          g->t[2].lo_kind == CMARKUP_CSS_TRACK_CELLS &&
                          g->t[3].hi == 250,
                      "repeat(3, minmax(0, 1fr)) spelled out, 2.5fr");
  g = grid_of(boxed(page,
                    "#a { display: grid; grid-template-columns: [a] 1fr "
                    "repeat(auto-fill, minmax(12rem, 1fr)) }",
                    "#a"));
  CMARKUP_TEST_ASSERT(g && g->fill == 1 && g->n == 1 && g->t[0].lo == 24,
                      "auto-fill: its pattern is the grid (12rem: 24 columns)");
  g = grid_of(boxed(page,
                    "#a { display: grid; grid-template-columns: "
                    "[full-start] 1fr [content-start] 40em [content-end] 1fr "
                    "[full-end] }",
                    "#a"));
  int starts = 0, ends = 0;
  for (int i = 0; g && i < g->nlines; i++) {
    starts += g->lines[i].name == cmarkup_css_name_hash("content") &&
              g->lines[i].kind == 1 && g->lines[i].line == 2;
    ends += g->lines[i].name == cmarkup_css_name_hash("content") &&
            g->lines[i].kind == 2 && g->lines[i].line == 3;
  }
  CMARKUP_TEST_ASSERT(g && g->n == 3 && starts == 1 && ends == 1,
                      "named lines: content-start at 2, content-end at 3");
  g = grid_of(boxed(page,
                    "#a { display: grid; grid-template: 'h h h' auto "
                    "'s m m' 1fr / 10em 1fr 1fr }",
                    "#a"));
  int h_end = 0, m_start = 0;
  for (int i = 0; g && i < g->nlines; i++) {
    h_end |= g->lines[i].name == cmarkup_css_name_hash("h") &&
             g->lines[i].kind == 2 && g->lines[i].line == 4;
    m_start |= g->lines[i].name == cmarkup_css_name_hash("m") &&
               g->lines[i].kind == 1 && g->lines[i].line == 2;
  }
  CMARKUP_TEST_ASSERT(g && g->n == 3 && g->t[0].lo == 20 && h_end && m_start,
                      "grid-template: areas and the columns after the /");
  g = grid_of(boxed(
      page, "#a { display: grid; grid-template-areas: 'a b' 'c c' }", "#a"));
  CMARKUP_TEST_ASSERT(g && g->n == 2 && g->t[1].hi_kind == CMARKUP_CSS_TRACK_FR,
                      "areas alone: their columns as shares");
  b = boxed(page, "#a { display: grid; grid: auto-flow / 1fr 1fr }", "#a");
  CMARKUP_TEST_ASSERT(grid_of(b) && grid_of(b)->n == 2, "grid: rows / columns");
  b = boxed(page, "#a { display: grid; grid-template-columns: subgrid }", "#a");
  CMARKUP_TEST_ASSERT(!grid_of(b) && b->flow == CMARKUP_CSS_FLEX_COLUMN,
                      "subgrid (and one column, none): stacked as before");
  b = boxed(page, "#a { display: grid; grid-template-columns: 1fr }", "#a");
  CMARKUP_TEST_ASSERT(!grid_of(b), "a single column is no grid of columns");
  b = boxed(page, "#a { grid-template-columns: 1fr 1fr }", "#a");
  CMARKUP_TEST_ASSERT(!grid_of(b), "columns without display: grid: nothing");
  b = boxed(page, "#a { display: grid; grid-gap: 16px 24px }", "#a");
  CMARKUP_TEST_ASSERT(b->gap[0] == 1 && b->gap[1] == 3,
                      "grid-gap: gap's old name");

  b = boxed(page, "#b { grid-column: 2 / -1 }", "#b");
  CMARKUP_TEST_ASSERT(b->col_start == 2 && b->col_end == -1 && !b->col_span,
                      "grid-column: lines, the last counted from the end");
  b = boxed(page, "#b { grid-column: span 3 / span 3 }", "#b");
  CMARKUP_TEST_ASSERT(!b->col_start && b->col_span == 3, "a span");
  b = boxed(page, "#b { grid-column-start: 2; grid-column-end: span 2 }", "#b");
  CMARKUP_TEST_ASSERT(b->col_start == 2 && b->col_span == 2,
                      "-start and -end apart");
  b = boxed(page, "#b { grid-area: main }", "#b");
  CMARKUP_TEST_ASSERT(b->col_name[0] == cmarkup_css_name_hash("main") &&
                          b->col_name[1] == b->col_name[0],
                      "grid-area: a name, its start and end");
  b = boxed(page, "#b { grid-area: 1 / 2 / 3 / 4 }", "#b");
  CMARKUP_TEST_ASSERT(b->col_start == 2 && b->col_end == 4,
                      "grid-area's four lines: the columns' are the 2nd, 4th");
  b = boxed(page, "#b { grid-area: 1 / 2 / 3 / 4; grid-column: auto }", "#b");
  CMARKUP_TEST_ASSERT(!b->col_start && !b->col_end,
                      "grid-column after grid-area wins");

  /* rows */
  b = boxed(page, "#b { grid-area: 1 / 2 / 3 / 4 }", "#b");
  CMARKUP_TEST_ASSERT(b->row_start == 1 && b->row_end == 3,
                      "grid-area's four lines: the rows' are the 1st, 3rd");
  b = boxed(page, "#b { grid-area: main }", "#b");
  CMARKUP_TEST_ASSERT(b->row_name[0] == cmarkup_css_name_hash("main") &&
                          b->row_name[1] == b->row_name[0],
                      "grid-area: a name, its rows' start and end too");
  b = boxed(page, "#b { grid-area: 2 }", "#b");
  CMARKUP_TEST_ASSERT(b->row_start == 2 && !b->col_start && !b->col_name[0],
                      "grid-area: one number is the row's start alone");
  b = boxed(page, "#b { grid-row: 1 / -1 }", "#b");
  CMARKUP_TEST_ASSERT(b->row_start == 1 && b->row_end == -1, "grid-row: lines");
  b = boxed(page, "#b { grid-row-end: span 2 }", "#b");
  CMARKUP_TEST_ASSERT(!b->row_start && b->row_span == 2,
                      "grid-row-end: span 2 (MDN's footer links)");
  b = boxed(page, "#b { grid-row: 2; grid-area: auto }", "#b");
  CMARKUP_TEST_ASSERT(!b->row_start, "grid-area after grid-row wins");
  g = grid_of(boxed(page,
                    "#a { display: grid; grid-template-areas: "
                    "'side . head' 'side . body' 'foot foot foot' }",
                    "#a"));
  int side = 0, body = 0;
  for (int i = 0; g && i < g->nlines; i++) {
    const CMARKUP_CSS_GRID_LINE *l = &g->lines[i];
    side += l->name == cmarkup_css_name_hash("side") && l->row &&
            ((l->kind == 1 && l->line == 1) || (l->kind == 2 && l->line == 3));
    body += l->name == cmarkup_css_name_hash("body") && l->row &&
            ((l->kind == 1 && l->line == 2) || (l->kind == 2 && l->line == 3));
  }
  CMARKUP_TEST_ASSERT(g && g->nrows == 3 && side == 2 && body == 2,
                      "areas: their rows' lines (side 1-3, body 2-3), 3 rows");
  g = grid_of(boxed(page,
                    "#a { display: grid; grid-template-columns: 1fr 1fr; "
                    "grid-template-rows: [top] auto 1fr auto [bottom] }",
                    "#a"));
  int top = 0, bottom = 0;
  for (int i = 0; g && i < g->nlines; i++) {
    top |= g->lines[i].name == cmarkup_css_name_hash("top") &&
           g->lines[i].row && g->lines[i].line == 1;
    bottom |= g->lines[i].name == cmarkup_css_name_hash("bottom") &&
              g->lines[i].row && g->lines[i].line == 4;
  }
  CMARKUP_TEST_ASSERT(g && g->n == 2 && g->nrows == 3 && top && bottom,
                      "grid-template-rows: 3 rows, their named lines");
  g = grid_of(boxed(
      page, "#a { display: grid; grid-template: auto 1fr / 1fr 1fr }", "#a"));
  CMARKUP_TEST_ASSERT(g && g->n == 2 && g->nrows == 2,
                      "grid-template: the rows before the /");
}

/* @-moz-document: a user's sheet's blocks for the page shown, none in a
 * page's own sheet */
static int doc_rules(const char *css, const char *url) {
  CMARKUP_CSS_SHEET *sh =
      url ? cmarkup_css_sheet_parse_doc(css, strlen(css), NULL, url)
          : cmarkup_css_sheet_parse(css, strlen(css), NULL);
  int n = cmarkup_css_sheet_rules(sh);
  cmarkup_css_sheet_free(sh);
  return n;
}

static int docm(const char *cond, const char *url) {
  return cmarkup_css_document_match(cond, strlen(cond), url);
}

static void test_document(void) {
  const char *u = "https://www.github.com/user/repo?tab=1#top";
  CMARKUP_TEST_ASSERT(
      docm("domain(\"github.com\")", u) && docm("domain(www.GitHub.com)", u) &&
          !docm("domain(hub.com)", u) && !docm("domain(\"\")", u) &&
          docm("domain(example.org)", "http://me@example.org:80/"),
      "domain(): the host or under it, no case; userinfo and "
      "port dropped");
  CMARKUP_TEST_ASSERT(docm("url-prefix('https://www.github.com/user/')", u) &&
                          docm("url-prefix(\"\")", u) &&
                          !docm("url-prefix(http://www)", u) &&
                          docm("url(\"https://a.test/\"), url(https://b.test/)",
                               "https://b.test/") &&
                          !docm("url(https://b.test)", "https://b.test/"),
                      "url-prefix() a start (\"\" everything), url() the whole "
                      "address; a list holds when one does");
  CMARKUP_TEST_ASSERT(
      docm("regexp(\"https?://(www\\\\.)?github\\\\.com/.*\")", u) &&
          docm(
              "regexp('https://www\\\\.github\\\\.com/\\\\w+/[\\\\w-]+\\\\?tab=\\\\d#top')",
              u) &&
          docm("regexp(\"(?:https|http)://.+?/user.*\")", u) &&
          !docm("regexp(\"github\")", u) && !docm("regexp(\"(?!x).*\")", u) &&
          !docm("regexp(\"\\\\bx.*\")", u),
      "regexp(): JavaScript's, the whole address (\\d \\w, (?:), lazy); "
      "lookaheads and \\b never match");
  CMARKUP_TEST_ASSERT(
      !docm("domain(github.com", u) && !docm("github.com", u) &&
          !docm("domain(github.com)", NULL) &&
          docm("domain(\"git\\68 ub.com\")", u),
      "unclosed, not a function, no page: no; CSS escapes undone");
  const char *css = "a{color:red}"
                    "@-moz-document domain(github.com){b{color:red}"
                    "c{color:red}}"
                    "@document url-prefix(https://x.test/){d{color:red}}"
                    "@media screen{@-moz-document domain(github.com){"
                    "e{color:red}}}";
  CMARKUP_TEST_ASSERT(doc_rules(css, u) == 4 &&
                          doc_rules(css, "https://x.test/a") == 2 &&
                          doc_rules(css, "https://other.test/") == 1 &&
                          doc_rules(css, NULL) == 1,
                      "a user's sheet: the blocks for its page (inside @media "
                      "too), the rest everywhere; a page's own sheet: none");
}

/* the user's own sheets through CMARKUP_CSS_LINKED's user: after the
 * page's (its origin: equal specificity, theirs wins), before hide's; each
 * judged on the page's address; named in F12's Styles */
static const char *const USER_CSS[] = {
    "p { color: #00ff00 } @-moz-document domain(a.test) { i { color: #0000ff "
    "} }",
    "@-moz-document url-prefix('https://b.test/') { p { color: #ffff00 } }"};
static const char *g_user_page;

static const char *user_get(void *ctx, int i, size_t *len, const char **name,
                            const char **page) {
  (void)ctx;
  static const char *const NAMES[] = {"all.css", "b.test.css"};
  if (i < 0 || i >= 2) {
    return NULL;
  }
  *len = strlen(USER_CSS[i]);
  *name = NAMES[i];
  *page = g_user_page;
  return USER_CSS[i];
}

static const char *user_hide(void *ctx, const CMARKUP_DOM *d, size_t *len) {
  (void)ctx;
  (void)d;
  static const char h[] = "p { color: #ff00ff !important }";
  *len = sizeof h - 1;
  return h;
}

static uint32_t user_colour(const char *page, int hide, const char *sel,
                            CTUI_BUF *why) {
  g_user_page = page;
  doc("<style>p { color: #ff0000 } i { color: #ff0000 }</style><p>x<i>y</i>");
  CMARKUP_CSS_LINKED l = {.user = user_get, .hide = hide ? user_hide : NULL};
  CMARKUP_CSS_SHEET **all = NULL;
  int n = cmarkup_css_page_sheets(g_d, NULL, &l, &all);
  cmarkup_css_styles_free(&g_st);
  uint32_t c = 0;
  char err[100];
  CMARKUP_CSS_SEL *x = cmarkup_css_sel_parse(sel, err, sizeof err);
  int *mm = NULL;
  int k = x ? cmarkup_css_select(x, g_d, 0, &mm) : 0;
  if (n >= 0 && k > 0 && cmarkup_css_cascade(g_d, all, n, NULL, &g_st) == 0) {
    c = g_st.el[mm[0]].color & 0xffffff;
    if (why) {
      cmarkup_css_explain(g_d, all, n, NULL, mm[0], why);
    }
  }
  free(mm);
  cmarkup_css_sel_free(x);
  cmarkup_css_sheets_free(all, n > 0 ? n : 0);
  return c;
}

static void test_user_sheets(void) {
  CMARKUP_TEST_ASSERT(
      user_colour("https://a.test/", 0, "p", NULL) == 0x00ff00 &&
          user_colour("https://a.test/", 0, "i", NULL) == 0x0000ff,
      "the user's sheet after the page's: its plain rules win at "
      "equal specificity; a domain() block on its site");
  CMARKUP_TEST_ASSERT(
      user_colour("https://c.test/", 0, "i", NULL) == 0xff0000 &&
          user_colour("https://b.test/x", 0, "p", NULL) == 0xffff00,
      "the block not for this page left out; a later file's "
      "rule over an earlier one's");
  CTUI_BUF why = {0};
  CMARKUP_TEST_ASSERT(user_colour("https://a.test/", 1, "p", &why) ==
                              0xff00ff &&
                          why.s && strstr(why.s, "your style: all.css"),
                      "element hiding's sheet still last; F12 names the user's "
                      "(%s)",
                      why.s ? why.s : "");
  free(why.s);
}

/* every line the library says, formatted and counted */
static int g_said;
static void heard(CMARKUP_LOG_LEVEL level, const char *line, void *ud) {
  (void)level;
  (void)ud;
  g_said += line[0] != '\0';
}

int main(void) {
  cmarkup_log_set(heard, NULL);
  test_document();
  test_user_sheets();
  test_fit();
  test_outline();
  test_side_colours();
  test_explain();
  test_dropdowns();
  test_tree();
  test_edits();
  test_events();
  test_select();
  test_path();
  test_sheet();
  test_import();
  test_cascade();
  test_value_keys();
  test_color();
  test_counters();
  test_box();
  test_n4();
  test_calc();
  test_grid();
  cmarkup_dom_free(g_d);
  CMARKUP_TEST_ASSERT(g_said > 0,
                      "the library's lines reach the host's hook (%d)", g_said);
  return cmarkup_test_summary();
}
