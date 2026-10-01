/* the element tree (src/markup/dom.c: the end tags people leave out, raw
 * text, void and foreign elements, attributes, text, paths) and CSS
 * selectors on it (select.c: every kind, specificity-free matching,
 * combinators with backtracking, :has, errors) */
/* strdup */
#define _POSIX_C_SOURCE 200809L

#include "markup/css_internal.h"
#include "markup/dom.h"

#include "ctui.h"
#include "ctui_test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static CTUI_WM_DOM *g_d;

static void doc(const char *html) {
  ctui_wm_dom_free(g_d);
  g_d = ctui_wm_dom_parse(html, strlen(html));
}

/* the tree as "name(child child)" with text as '...' */
static void shape(int node, CTUI_WM_BUF *b) {
  const CTUI_WM_DOM_NODE *n = &g_d->nodes[node];
  if (n->type == CTUI_WM_DOM_TEXT) {
    ctui_wm_buf_printf(b, "'%.*s'", (int)n->len, g_d->src + n->off);
    return;
  }
  if (n->type == CTUI_WM_DOM_ELEM) {
    ctui_wm_buf_add(b, ctui_wm_dom_name(g_d, node),
                    strlen(ctui_wm_dom_name(g_d, node)));
  }
  if (n->first < 0) {
    return;
  }
  ctui_wm_buf_add(b, "(", 1);
  for (int c = n->first; c >= 0; c = g_d->nodes[c].next) {
    shape(c, b);
    if (g_d->nodes[c].next >= 0) {
      ctui_wm_buf_add(b, " ", 1);
    }
  }
  ctui_wm_buf_add(b, ")", 1);
}

static char g_shape[4096];

static const char *tree(const char *html) {
  doc(html);
  CTUI_WM_BUF b = {0};
  ctui_wm_buf_add(&b, "", 0);
  shape(0, &b);
  snprintf(g_shape, sizeof g_shape, "%s", b.s);
  free(b.s);
  return g_shape;
}

static void test_tree(void) {
  const char *t = tree("<p>a<p>b<div>c</div>d");
  CTUI_TEST_ASSERT(!strcmp(t, "(p('a') p('b') div('c') 'd')"),
                   "a <p> ends at the next <p> and a <div>: %s", t);
  t = tree("<ul><li>a<li>b<ul><li>c</ul><li>d</ul>");
  CTUI_TEST_ASSERT(!strcmp(t, "(ul(li('a') li('b' ul(li('c'))) li('d')))"),
                   "items end at the next one, a nested list's not: %s", t);
  t = tree("<table><tr><td>a<td>b<tr><th>c</table>x");
  CTUI_TEST_ASSERT(!strcmp(t, "(table(tr(td('a') td('b')) tr(th('c'))) 'x')"),
                   "cells and rows end without end tags: %s", t);
  t = tree("<dl><dt>t<dd>d<dt>u</dl>");
  CTUI_TEST_ASSERT(!strcmp(t, "(dl(dt('t') dd('d') dt('u')))"), "dl: %s", t);
  t = tree("<b>x<i>y</b>z</i>");
  CTUI_TEST_ASSERT(!strcmp(t, "(b('x' i('y')) 'z')"),
                   "an end tag pops what's open inside; a stray one is "
                   "ignored: %s",
                   t);
  t = tree("<p>a<br>b<img src=x>c<hr>d");
  CTUI_TEST_ASSERT(!strcmp(t, "(p('a' br 'b' img 'c') hr 'd')"),
                   "void elements, and <hr> ends the paragraph: %s", t);
  t = tree("<script>if (a<b) x = '</p>'</script><style>p{}</style>");
  CTUI_TEST_ASSERT(!strcmp(t, "(script('if (a<b) x = '</p>'') style('p{}'))"),
                   "raw text up to its own end tag: %s", t);
  t = tree("<div/>x<svg><path d='1'/><title>t</title></svg>");
  CTUI_TEST_ASSERT(!strcmp(t, "(div('x' svg(path title('t'))))"),
                   "<div/> opens a div; svg's own close themselves: %s", t);
  t = tree("a<!-- <p> -->b<!doctype html>c<?x?>");
  CTUI_TEST_ASSERT(!strcmp(t, "('a' 'b' 'c')"), "comments dropped: %s", t);
  t = tree("<td>x</td><div><td>y</div>");
  CTUI_TEST_ASSERT(g_d != NULL, "stray cells: %s", t);
  t = tree("a < b <p x=\"never closed>");
  CTUI_TEST_ASSERT(!strcmp(t, "('a < b <p x=\"never closed>')"),
                   "a tag that never ends is text: %s", t);
  t = tree("<table><tr><td><table><tr><td>in</td></tr></table>out</td>"
           "</tr></table>");
  CTUI_TEST_ASSERT(!strcmp(t, "(table(tr(td(table(tr(td('in'))) 'out'))))"),
                   "a nested table's end tags stay in it: %s", t);
  t = tree("<td><div>x</td>y</div>");
  CTUI_TEST_ASSERT(!strcmp(t, "(td(div('x')) 'y')"), "</td> pops the div: %s",
                   t);

  doc("<A HREF='x&amp;y' Class=\" a  b \" data-x=1 hidden>t</A>");
  int a = g_d->nodes[0].first;
  CTUI_TEST_ASSERT(!strcmp(ctui_wm_dom_name(g_d, a), "a"), "lower case names");
  CTUI_TEST_ASSERT(!strcmp(ctui_wm_dom_attr(g_d, a, "href"), "x&y") &&
                       !strcmp(ctui_wm_dom_attr(g_d, a, "data-x"), "1") &&
                       ctui_wm_dom_attr(g_d, a, "hidden") &&
                       !ctui_wm_dom_attr(g_d, a, "nope"),
                   "attributes decoded, any quoting, bare");
  CTUI_TEST_ASSERT(ctui_wm_dom_has_class(g_d, a, "a") &&
                       ctui_wm_dom_has_class(g_d, a, "b") &&
                       !ctui_wm_dom_has_class(g_d, a, "a  b"),
                   "class words");
  CTUI_WM_BUF b = {0};
  ctui_wm_dom_tag(g_d, a, &b);
  CTUI_TEST_ASSERT(b.s && !strcmp(b.s, "<a href=\"x&y\" class=\" a  b \" "
                                       "data-x=\"1\" hidden>"),
                   "the tag tidied: %s", b.s);
  free(b.s);

  doc("<p>One &amp;\n  <b>two</b>\t three </p><script>no</script>");
  b = (CTUI_WM_BUF){0};
  ctui_wm_dom_text(g_d, g_d->nodes[0].first, &b, 0);
  CTUI_TEST_ASSERT(b.s && !strcmp(b.s, "One & two three"),
                   "text: decoded, blanks collapsed, trimmed: '%s'", b.s);
  free(b.s);
  b = (CTUI_WM_BUF){0};
  ctui_wm_dom_text(g_d, g_d->nodes[0].first, &b, 5);
  CTUI_TEST_ASSERT(b.s && !strcmp(b.s, "One &"), "text cut: '%s'", b.s);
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
  CTUI_TEST_ASSERT(g_d && depth <= 260, "5000 levels kept to %d", depth);
  free(deep);
}

/* the selector's matches in doc as "name#id" joined by ' ' ("!" + why if
 * it doesn't parse) */
static char g_got[1024];

static const char *sel(const char *s) {
  char err[200];
  CTUI_WM_CSS_SEL *x = ctui_wm_css_sel_parse(s, err, sizeof err);
  if (x == NULL) {
    snprintf(g_got, sizeof g_got, "!%s", err);
    return g_got;
  }
  int *m;
  int n = ctui_wm_css_select(x, g_d, 0, &m);
  g_got[0] = '\0';
  for (int i = 0; i < n; i++) {
    const char *id = ctui_wm_dom_attr(g_d, m[i], "id");
    size_t l = strlen(g_got);
    snprintf(g_got + l, sizeof g_got - l, "%s%s", i ? " " : "",
             id ? id : ctui_wm_dom_name(g_d, m[i]));
  }
  free(m);
  ctui_wm_css_sel_free(x);
  return g_got;
}

#define SEL(s, want)                                                           \
  CTUI_TEST_ASSERT(!strcmp(sel(s), want), "%s -> '%s' (want '%s')", s, g_got,  \
                   want)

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
  CTUI_WM_CSS_SEL *x = ctui_wm_css_sel_parse(
      "#a .b p:hover, :where(#x) p, :is(#x, p) a::after", err, sizeof err);
  CTUI_TEST_ASSERT(x && x->n == 3 && x->x[0].spec == (1u << 20 | 2 << 10 | 1) &&
                       x->x[1].spec == 1 && x->x[2].spec == (1u << 20 | 2),
                   "specificity: %x %x %x", x ? x->x[0].spec : 0,
                   x ? x->x[1].spec : 0, x ? x->x[2].spec : 0);
  ctui_wm_css_sel_free(x);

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
  CTUI_WM_CSS_SEL *all = ctui_wm_css_sel_parse("*", err, sizeof err);
  int n = ctui_wm_css_select(all, g_d, 0, &m);
  ctui_wm_css_sel_free(all);
  int ok = n > 0;
  for (int i = 0; i < n; i++) {
    CTUI_WM_BUF b = {0};
    ctui_wm_dom_path(g_d, m[i], &b);
    CTUI_WM_CSS_SEL *p = ctui_wm_css_sel_parse(b.s, err, sizeof err);
    int *mm;
    int k = p ? ctui_wm_css_select(p, g_d, 0, &mm) : -1;
    if (k != 1 || mm[0] != m[i]) {
      ok = 0;
      printf("  path %s: %d matches (%s)\n", b.s, k, p ? "" : err);
    }
    if (k > 0) {
      free(mm);
    }
    ctui_wm_css_sel_free(p);
    free(b.s);
  }
  free(m);
  CTUI_TEST_ASSERT(ok, "every element's path picks it alone (%d)", n);
  CTUI_WM_BUF b = {0};
  ctui_wm_dom_path(g_d, 9, &b);
  CTUI_TEST_ASSERT(b.s != NULL, "a path: %s", b.s ? b.s : "");
  free(b.s);
}

static CTUI_WM_CSS_STYLES g_st;

/* d with sheet css cascaded at a width in px; the style of sel's first
 * match */
static const CTUI_WM_CSS_STYLE *styled(const char *html, const char *css,
                                       int width, const char *sel) {
  doc(html);
  CTUI_WM_CSS_MEDIA m = {.width = width, .height = 400};
  CTUI_WM_CSS_SHEET *sh = css ? ctui_wm_css_sheet_parse(css, strlen(css), &m)
                              : ctui_wm_css_page_sheet(g_d, &m);
  ctui_wm_css_styles_free(&g_st);
  ctui_wm_css_cascade(g_d, &sh, sh ? 1 : 0, &m, &g_st);
  ctui_wm_css_sheet_free(sh);
  char err[100];
  CTUI_WM_CSS_SEL *x = ctui_wm_css_sel_parse(sel, err, sizeof err);
  int *mm;
  int n = x ? ctui_wm_css_select(x, g_d, 0, &mm) : 0;
  int e = n > 0 ? mm[0] : 0;
  if (n > 0) {
    free(mm);
  }
  ctui_wm_css_sel_free(x);
  return &g_st.el[e];
}

static const char *before(const CTUI_WM_CSS_STYLE *s) {
  return g_st.text.s + s->before;
}

static const char *after(const CTUI_WM_CSS_STYLE *s) {
  return g_st.text.s + s->after;
}

static void test_sheet(void) {
  const char *css = "p { color: red } .a, #b > i { display: none }"
                    "@media print { p { display: none } }"
                    "@font-face { font-family: x; src: url(x) }"
                    "garbage { ; } }} q { font-weight: bold !important; }";
  CTUI_WM_CSS_SHEET *sh = ctui_wm_css_sheet_parse(css, strlen(css), NULL);
  CTUI_TEST_ASSERT(sh && ctui_wm_css_sheet_rules(sh) == 3,
                   "rules: color is not ours (no declarations left), a list "
                   "counts twice, print and @font-face skipped, garbage's "
                   "empty (%d)",
                   ctui_wm_css_sheet_rules(sh));
  ctui_wm_css_sheet_free(sh);

  /* fuzzed: sheets that end inside a block (read past their end once) */
  const char *cut[] = {".a { @media (x) { b", ".a { ; ",   ".a { b { c",
                       "@media x { .a { ",    ".a { /* x", ".a { 'x"};
  for (size_t i = 0; i < sizeof cut / sizeof *cut; i++) {
    char *copy = strdup(cut[i]); /* its own allocation: SAN sees past it */
    sh = ctui_wm_css_sheet_parse(copy, strlen(copy), NULL);
    CTUI_TEST_ASSERT(sh != NULL, "a sheet cut short: %s", cut[i]);
    ctui_wm_css_sheet_free(sh);
    free(copy);
  }

  CTUI_WM_CSS_MEDIA m = {.width = 640, .height = 400};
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
      {"(frobnicate)", 0},
      {"screen and (", 0}};
  for (size_t i = 0; i < sizeof mq / sizeof *mq; i++) {
    CTUI_TEST_ASSERT(ctui_wm_css_media_match(mq[i].q, strlen(mq[i].q), &m) ==
                         mq[i].want,
                     "@media %s: %d", mq[i].q, mq[i].want);
  }
}

/* @import read at a sheet's top only, its conditions honoured */
static void test_import(void) {
  CTUI_WM_CSS_MEDIA m = {.width = 640, .height = 400};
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
    CTUI_WM_CSS_SHEET *sh =
        ctui_wm_css_sheet_parse(im[i].css, strlen(im[i].css), &m);
    char got[256] = "";
    for (int k = 0; sh && k < sh->nimports; k++) {
      size_t l = strlen(got);
      snprintf(got + l, sizeof got - l, "%s%s", k ? "|" : "",
               sh->pool.s + sh->imports[k]);
    }
    CTUI_TEST_ASSERT(sh && !strcmp(got, im[i].want), "%s -> [%s]", im[i].css,
                     got);
    ctui_wm_css_sheet_free(sh);
  }
}

static void test_cascade(void) {
  const CTUI_WM_CSS_STYLE *s;
  s = styled("<p>x<b>y</b></p><script>z</script>", "", 640, "b");
  CTUI_TEST_ASSERT(s->attr == CTUI_ATTR_BOLD && s->display == 0,
                   "the UA's: b bold and inline");
  s = styled("<p>x<b>y</b></p><script>z</script>", "", 640, "script");
  CTUI_TEST_ASSERT(s->gone && s->display == CTUI_WM_CSS_NONE,
                   "the UA's: script gone");
  s = styled("<ul><li>a</ul>", "", 640, "li");
  CTUI_TEST_ASSERT(s->display == CTUI_WM_CSS_LIST_ITEM &&
                       s->list == CTUI_WM_CSS_LIST_DISC,
                   "li a list item, a disc");
  s = styled("<ul><li><ol><li>a</ol></ul>", "", 640, "ol li");
  CTUI_TEST_ASSERT(s->list == CTUI_WM_CSS_LIST_DECIMAL, "ol's items numbered");

  const char *page = "<div id=x class='a b'><p class=c>t <i>u</i></p>"
                     "<span class=sr-only>skip</span></div>";
  s = styled(page, ".a p { font-weight: 700 } p.c { font-weight: normal }", 640,
             "p");
  CTUI_TEST_ASSERT(!(s->attr & CTUI_ATTR_BOLD),
                   "more specific wins: normal (%d)", s->attr);
  s = styled(page,
             "p.c { font-weight: normal } .a p { font-weight: 700 !important }",
             640, "p");
  CTUI_TEST_ASSERT(s->attr & CTUI_ATTR_BOLD, "!important wins");
  s = styled(page, "p { font-weight: bold } p { font-weight: normal }", 640,
             "p");
  CTUI_TEST_ASSERT(!(s->attr & CTUI_ATTR_BOLD), "same specificity: the later");
  s = styled("<p style='font-weight:bold' class=c>x</p>",
             ".c { font-weight: normal }", 640, "p");
  CTUI_TEST_ASSERT(s->attr & CTUI_ATTR_BOLD, "a style attribute over a rule");
  s = styled("<p style='font-weight:bold' class=c>x</p>",
             ".c { font-weight: normal !important }", 640, "p");
  CTUI_TEST_ASSERT(!(s->attr & CTUI_ATTR_BOLD),
                   "an !important rule over a style attribute");
  s = styled(page, ".a { font-style: italic; text-transform: uppercase }", 640,
             "i");
  CTUI_TEST_ASSERT((s->attr & CTUI_ATTR_ITALIC) &&
                       s->transform == CTUI_WM_CSS_TT_UPPER,
                   "inherited: italic, uppercase");
  s = styled(page, "i { font-style: normal }", 640, "i");
  CTUI_TEST_ASSERT(!(s->attr & CTUI_ATTR_ITALIC), "<i> made upright");
  s = styled(page,
             ".sr-only { position: absolute; width: 1px; height: 1px; "
             "overflow: hidden; clip: rect(0, 0, 0, 0) }",
             640, ".sr-only");
  CTUI_TEST_ASSERT(s->gone, "screen-reader-only text gone");
  s = styled(page, ".sr-only { position: absolute; left: -9999px }", 640,
             ".sr-only");
  CTUI_TEST_ASSERT(s->gone, "off-screen text gone");
  s = styled(page, ".sr-only { clip-path: inset(50%) }", 640, ".sr-only");
  CTUI_TEST_ASSERT(s->gone, "clipped to nothing: gone");
  s = styled(page, ".sr-only { max-height: 0; overflow: hidden }", 640,
             ".sr-only");
  CTUI_TEST_ASSERT(s->gone, "no height, overflow hidden: gone (preheaders)");
  s = styled(page, ".sr-only { max-height: 0 }", 640, ".sr-only");
  CTUI_TEST_ASSERT(!s->gone, "no height alone: shown (it overflows)");
  s = styled(page, ".sr-only { opacity: 0 }", 640, ".sr-only");
  CTUI_TEST_ASSERT(s->gone, "opacity 0: gone");
  s = styled(page, "#x { display: none }", 640, "i");
  CTUI_TEST_ASSERT(s->gone, "display none takes the children along");
  s = styled(page, "#x { visibility: hidden } i { visibility: visible }", 640,
             "p");
  CTUI_TEST_ASSERT(s->hidden && !s->gone, "visibility inherited");
  s = styled(page, "#x { visibility: hidden } i { visibility: visible }", 640,
             "i");
  CTUI_TEST_ASSERT(!s->hidden, "and a child visible again");
  s = styled(page, "@media (max-width: 767px) { .c { display: none } }", 640,
             "p");
  CTUI_TEST_ASSERT(s->gone, "@media: the narrow side at 640 px");
  s = styled(page, "@media (max-width: 767px) { .c { display: none } }", 1024,
             "p");
  CTUI_TEST_ASSERT(!s->gone, "and not at 1024");
  s = styled(page, ":root { --w: bold } p { font-weight: var(--w) }", 640, "p");
  CTUI_TEST_ASSERT(s->attr & CTUI_ATTR_BOLD, "var() from :root");
  s = styled(page, "p { font-weight: var(--nope, bold) }", 640, "p");
  CTUI_TEST_ASSERT(s->attr & CTUI_ATTR_BOLD, "var() fallback");
  s = styled(page, ".a { --d: none } .c { display: var(--d) }", 640, "p");
  CTUI_TEST_ASSERT(s->gone, "var() inherited from an ancestor");
  s = styled(page,
             "p::before { content: '» ' attr(class) ':' } "
             "p::after { content: '\\e901' } i:after { content: '' }",
             640, "p");
  CTUI_TEST_ASSERT(!strcmp(before(s), "» c:") && !s->after,
                   "::before's text with attr(); an icon font's glyph and "
                   "an empty one are none: '%s'",
                   before(s));
  s = styled("<q>x</q>",
             "q::before { content: open-quote } q::after { "
             "content: close-quote }",
             640, "q");
  CTUI_TEST_ASSERT(!strcmp(before(s), "“") && !strcmp(after(s), "”"),
                   "open-quote, close-quote");
  s = styled("<q>x</q>", "", 640, "q");
  CTUI_TEST_ASSERT(!strcmp(before(s), "“") && !strcmp(after(s), "”"),
                   "the UA's quotes around <q>");
  s = styled("<q>a <q>b <q>c</q></q></q>", "", 640, "q q");
  CTUI_TEST_ASSERT(!strcmp(before(s), "‘") && !strcmp(after(s), "’"),
                   "a quote in a quote: the inner pair");
  s = styled("<p><q>a <q>b <q>c</q></q></q> <q>d</q></p>", "", 640,
             "p > q:last-child");
  CTUI_TEST_ASSERT(!strcmp(before(s), "“") && !strcmp(after(s), "”"),
                   "after the nested ones closed: the outer pair again");
  s = styled("<q>a <q>b</q></q>", "q::before, q::after { content: none }", 640,
             "q");
  CTUI_TEST_ASSERT(!s->before && !s->after, "a page turning them off");
  s = styled("<p><q>a <q>b <q>c</q></q></q></p>",
             "p { quotes: '«' '»' '‹' '›' }", 640, "q q q");
  CTUI_TEST_ASSERT(!strcmp(before(s), "‹") && !strcmp(after(s), "›"),
                   "quotes: pairs, inherited, the last one past them: %s",
                   before(s));
  s = styled("<p><q>a</q></p>", "p { quotes: none }", 640, "q");
  CTUI_TEST_ASSERT(!s->before && !s->after, "quotes: none");
  s = styled("<p><q>a</q></p>", "p { quotes: none } q { quotes: auto }", 640,
             "q");
  CTUI_TEST_ASSERT(!strcmp(before(s), "“"), "quotes: auto");
  s = styled(page,
             ".a { & p { font-weight: bold } &.b i { font-style: normal }"
             " @media (max-width: 700px) { display: none } }",
             640, "p");
  CTUI_TEST_ASSERT((s->attr & CTUI_ATTR_BOLD) && s->gone,
                   "nesting: descendant, &, and a nested @media");
  s = styled(page,
             ".a { & p { font-weight: bold } &.b i { font-style: normal }"
             "}",
             640, "i");
  CTUI_TEST_ASSERT(!(s->attr & CTUI_ATTR_ITALIC), "nesting: &.b i");
  s = styled(page,
             "@supports (display: grid) { p { font-weight: bold } }"
             "@supports not (display: grid) { i { display: none } }"
             "@layer x { p { font-style: italic } }",
             640, "p");
  CTUI_TEST_ASSERT((s->attr & CTUI_ATTR_BOLD) && (s->attr & CTUI_ATTR_ITALIC),
                   "@supports holds, @layer's rules count");
  s = styled(page,
             "@supports (display: grid) { p { font-weight: bold } }"
             "@supports not (display: grid) { i { display: none } }",
             640, "i");
  CTUI_TEST_ASSERT(!s->gone, "@supports not: skipped");
  s = styled(page,
             "body { font-size: 20px } p { font-size: 1.5em } "
             "i { font-size: small }",
             640, "p");
  CTUI_TEST_ASSERT(
      s->size == 24 && (s->attr & CTUI_ATTR_BOLD),
      "em against the parent (no <body>: 16 px), big = bold: %g %d", s->size,
      s->attr);
  s = styled("<body><p>a <small>b</small> <span class=big>c</span></p></body>",
             ".big { font-size: 2em }", 640, "small");
  CTUI_TEST_ASSERT(s->attr & CTUI_ATTR_DIM, "small text dim (%g)", s->size);
  s = styled("<body><p>a <small>b</small> <span class=big>c</span></p></body>",
             ".big { font-size: 2em }", 640, ".big");
  CTUI_TEST_ASSERT(s->attr & CTUI_ATTR_BOLD, "big text bold (%g)", s->size);
  s = styled("<p>a <span>b</span></p>",
             "p { font: italic bold 12px/30px Georgia, serif }", 640, "span");
  CTUI_TEST_ASSERT((s->attr & (CTUI_ATTR_BOLD | CTUI_ATTR_ITALIC)) ==
                           (CTUI_ATTR_BOLD | CTUI_ATTR_ITALIC) &&
                       s->size == 12,
                   "the font shorthand, inherited (%d %g)", s->attr, s->size);
  s = styled("<p>a <code>b</code> <span class=m>c</span></p>",
             ".m { font-family: Menlo, Consolas, monospace }", 640, ".m");
  CTUI_TEST_ASSERT(s->mono, "monospace from a family list");
  s = styled("<ul class=nav><li>a</ul>", ".nav { list-style: none; }", 640,
             "li");
  CTUI_TEST_ASSERT(s->list == CTUI_WM_CSS_LIST_NONE, "list-style: none");
  s = styled("<div class=x>a</div>", ".x { white-space: pre-wrap }", 640, ".x");
  CTUI_TEST_ASSERT(s->ws == CTUI_WM_CSS_WS_PRE, "pre-wrap is kept as written");
  s = styled("<a class=x>a</a>", ".x { display: block }", 640, ".x");
  CTUI_TEST_ASSERT(s->display == CTUI_WM_CSS_BLOCK, "a made a block");
  s = styled("<div class=x>a</div>", ".x { display: inline flex }", 640, ".x");
  CTUI_TEST_ASSERT(s->display == CTUI_WM_CSS_INLINE, "inline flex: inline");
  s = styled("<html><head><style>p{display:none}</style>"
             "<style media=print>i{display:none}</style></head>"
             "<body><p>x</p><i>y</i></body></html>",
             NULL, 640, "p");
  CTUI_TEST_ASSERT(s->gone, "the page's <style>");
  s = styled("<html><head><style>p{display:none}</style>"
             "<style media=print>i{display:none}</style></head>"
             "<body><p>x</p><i>y</i></body></html>",
             NULL, 640, "i");
  CTUI_TEST_ASSERT(!s->gone, "a print <style> left out");
  s = styled(page,
             "p { text-decoration: underline } i { text-decoration: none }",
             640, "i");
  CTUI_TEST_ASSERT(!(s->attr & CTUI_ATTR_UNDERLINE), "decoration off again");
  s = styled(page, "p { font-weight: bold } i { font-weight: inherit }", 640,
             "i");
  CTUI_TEST_ASSERT(s->attr & CTUI_ATTR_BOLD, "inherit");
  s = styled("<center><p>x</p></center>", "", 640, "p");
  CTUI_TEST_ASSERT(s->align == CTUI_WM_CSS_ALIGN_CENTER, "<center> centres");
  s = styled("<p align=right>x</p>", "", 640, "p");
  CTUI_TEST_ASSERT(s->align == CTUI_WM_CSS_ALIGN_END, "align=right");
  s = styled("<p align=right class=l>x</p>", ".l { text-align: left }", 640,
             "p");
  CTUI_TEST_ASSERT(s->align == CTUI_WM_CSS_ALIGN_START, "a rule over align=");
  s = styled("<table align=center><tr><td>x</td></tr></table>", "", 640, "td");
  CTUI_TEST_ASSERT(s->align == CTUI_WM_CSS_ALIGN_START,
                   "a table's align= places the table, not its text");
  ctui_wm_css_styles_free(&g_st);
}

int main(void) {
  ctui_log_init(E_ALL);
  test_tree();
  test_select();
  test_path();
  test_sheet();
  test_import();
  test_cascade();
  ctui_wm_dom_free(g_d);
  return ctui_test_summary();
}
