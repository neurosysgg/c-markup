/* the markup library (src/markup/): markdown's blocks (headings, lists,
 * tasks, quotes and alerts, code, rules, tables) and inlines (emphasis,
 * code spans, links: inline, reference, auto, bare; images, entities,
 * inline HTML), HTML (blocks, lists, tables, pre, skipped tags, white
 * space), markdown's HTML blocks, the layout at a width (wrapping,
 * markers, table columns), plain text (a mail's: quotes by level, bare
 * links, a signature), and the view drawn into a compositor. */
/* memmem */
#define _GNU_SOURCE

#include "markup/markup_internal.h"
#include "markup/view.h"

#include "ctui.h"
#include "ctui_test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static CTUI_WM_MARKUP_LINES g_l;

/* s laid out at width: the line count; line(i) reads them back */
static int md(const char *s, int width) {
  CTUI_WM_MARKUP *m = ctui_wm_markup_md(s, strlen(s));
  static CTUI_WM_MARKUP *last;
  ctui_wm_markup_free(last); /* g_l's links point into it */
  last = m;
  ctui_wm_markup_layout(m, width, &g_l);
  return g_l.nlines;
}

static int html(const char *s, int width) {
  CTUI_WM_MARKUP *m = ctui_wm_markup_html(s, strlen(s));
  static CTUI_WM_MARKUP *last;
  ctui_wm_markup_free(last);
  last = m;
  ctui_wm_markup_layout(m, width, &g_l);
  return g_l.nlines;
}

/* as html(), laid out with flags (CTUI_WM_MARKUP_LAYOUT_*) */
static int html_as(const char *s, int width, int flags) {
  CTUI_WM_MARKUP *m = ctui_wm_markup_html(s, strlen(s));
  static CTUI_WM_MARKUP *last;
  ctui_wm_markup_free(last);
  last = m;
  ctui_wm_markup_layout_as(m, width, flags, &g_l);
  return g_l.nlines;
}

static int md_as(const char *s, int width, int flags) {
  CTUI_WM_MARKUP *m = ctui_wm_markup_md(s, strlen(s));
  static CTUI_WM_MARKUP *last;
  ctui_wm_markup_free(last);
  last = m;
  ctui_wm_markup_layout_as(m, width, flags, &g_l);
  return g_l.nlines;
}

static int text(const char *s, int width) {
  CTUI_WM_MARKUP *m = ctui_wm_markup_text(s, strlen(s));
  static CTUI_WM_MARKUP *last;
  ctui_wm_markup_free(last);
  last = m;
  ctui_wm_markup_layout(m, width, &g_l);
  return g_l.nlines;
}

static const char *line(int i) {
  static char buf[4096];
  size_t k = 0;
  buf[0] = '\0';
  if (i < 0 || i >= g_l.nlines) {
    /* in buf too: tests compare at offsets past what "(none)" holds */
    snprintf(buf, sizeof buf, "(none)");
    return buf;
  }
  const CTUI_WM_MARKUP_LINE *l = &g_l.lines[i];
  for (uint32_t r = l->run; r < l->run + l->nrun; r++) {
    const CTUI_WM_MARKUP_RUN *x = &g_l.runs[r];
    if (k + x->len + 1 < sizeof buf) {
      memcpy(buf + k, g_l.text + x->off, x->len);
      k += x->len;
    }
  }
  buf[k] = '\0';
  return buf;
}

/* the run holding needle on line i */
static const CTUI_WM_MARKUP_RUN *run_of(int i, const char *needle) {
  const CTUI_WM_MARKUP_LINE *l = &g_l.lines[i];
  for (uint32_t r = l->run; r < l->run + l->nrun; r++) {
    const CTUI_WM_MARKUP_RUN *x = &g_l.runs[r];
    if (x->len >= strlen(needle) &&
        memmem(g_l.text + x->off, x->len, needle, strlen(needle))) {
      return x;
    }
  }
  static const CTUI_WM_MARKUP_RUN none = {.role = 0xff, .link = -2};
  return &none;
}

static void test_blocks(void) {
  int n = md("# Title\n\nSome *text* here\nthat wraps.\n\n---\n\n## Two ##\n"
             "### Three\n",
             20);
  CTUI_TEST_ASSERT(n == 12, "lines: %d", n);
  CTUI_TEST_ASSERT(strcmp(line(0), "Title") == 0 &&
                       run_of(0, "Title")->attr == CTUI_ATTR_BOLD &&
                       run_of(0, "Title")->role == CTUI_WM_MARKUP_HEADING,
                   "an ATX heading, bold: %s", line(0));
  CTUI_TEST_ASSERT(strncmp(line(1), "━━━", 9) == 0, "h1's rule: %s", line(1));
  CTUI_TEST_ASSERT(strcmp(line(3), "Some text here that") == 0 &&
                       strcmp(line(4), "wraps.") == 0,
                   "a paragraph reflowed at 20: '%s'", line(3));
  CTUI_TEST_ASSERT(run_of(3, "text")->attr == CTUI_ATTR_ITALIC,
                   "*text* in italics");
  CTUI_TEST_ASSERT(strncmp(line(6), "────", 12) == 0, "a rule");
  CTUI_TEST_ASSERT(
      strcmp(line(8), "Two") == 0 && strcmp(line(11), "Three") == 0 &&
          run_of(11, "Three")->role == CTUI_WM_MARKUP_HEADING3,
      "closing #s dropped; h3 without a rule: %s / %s", line(8), line(10));

  n = md("Setext\n======\n\nsub\n---\n", 20);
  CTUI_TEST_ASSERT(strcmp(line(0), "Setext") == 0 &&
                       run_of(0, "Setext")->role == CTUI_WM_MARKUP_HEADING &&
                       strcmp(line(3), "sub") == 0,
                   "setext headings (%d lines)", n);

  n = md("```c\nint x;\n  y();\n```\n\n    indented\n    code\n", 20);
  CTUI_TEST_ASSERT(strcmp(line(0), " c") == 0 &&
                       strcmp(line(1), " int x;") == 0 &&
                       strcmp(line(2), "   y();") == 0 &&
                       g_l.lines[1].fill == CTUI_WM_MARKUP_CODE &&
                       run_of(1, "int")->role == CTUI_WM_MARKUP_CODE,
                   "a fenced block: its language, lines as they are, "
                   "the row filled: '%s' '%s'",
                   line(0), line(1));
  CTUI_TEST_ASSERT(strcmp(line(4), " indented") == 0 && n == 6,
                   "an indented block (%d lines): '%s'", n, line(4));

  md("```\n0123456789abcdef\n```\n", 10);
  CTUI_TEST_ASSERT(
      strcmp(line(0), " 012345678") == 0 && strcmp(line(1), " 9abcdef") == 0,
      "a code line longer than the width goes on: '%s' '%s'", line(0), line(1));
}

static void test_lists(void) {
  int n = md("- one\n- two\n  - nested\n    more\n- [ ] todo\n- [x] done\n\n"
             "9. nine\n10. ten\n",
             30);
  CTUI_TEST_ASSERT(strcmp(line(0), "• one") == 0 &&
                       strcmp(line(1), "• two") == 0 &&
                       strcmp(line(2), "  ◦ nested more") == 0,
                   "a tight list, a nested one (a lazy line joins it): "
                   "'%s' '%s' '%s'",
                   line(0), line(1), line(2));
  CTUI_TEST_ASSERT(strcmp(line(3), "☐ todo") == 0 &&
                       strcmp(line(4), "☑ done") == 0,
                   "task items: '%s' '%s'", line(3), line(4));
  CTUI_TEST_ASSERT(strcmp(line(6), " 9. nine") == 0 &&
                       strcmp(line(7), "10. ten") == 0 && n == 8,
                   "an ordered list from 9, numbers aligned: '%s' '%s'",
                   line(6), line(7));

  n = md("- a\n\n- b\n\n  second para\n", 30);
  CTUI_TEST_ASSERT(n == 5 && strcmp(line(1), "") == 0 &&
                       strcmp(line(4), "  second para") == 0,
                   "a loose list: blank lines between items and blocks "
                   "(%d): '%s'",
                   n, line(4));

  md("- a long item that wraps\n", 12);
  CTUI_TEST_ASSERT(strcmp(line(0), "• a long") == 0 &&
                       strcmp(line(1), "  item that") == 0,
                   "an item wraps under its text: '%s' '%s'", line(0), line(1));

  md("1. a\n2) b\n", 20);
  CTUI_TEST_ASSERT(strcmp(line(1), "") == 0 && strcmp(line(2), "2. b") == 0,
                   "another delimiter starts another list: '%s'", line(2));
}

static void test_quotes(void) {
  int n = md("> quoted\nlazy\n> > deeper\n", 30);
  CTUI_TEST_ASSERT(strcmp(line(0), "▎ quoted lazy") == 0 &&
                       strcmp(line(2), "▎ ▎ deeper") == 0 && n == 3,
                   "a quote, a lazy line, one nested (%d): '%s' '%s'", n,
                   line(0), line(2));
  n = md("> [!WARNING]\n> Mind the gap.\n", 30);
  CTUI_TEST_ASSERT(strcmp(line(0), "▎ Warning") == 0 &&
                       run_of(0, "Warning")->role == CTUI_WM_MARKUP_WARNING &&
                       run_of(0, "▎")->role == CTUI_WM_MARKUP_WARNING &&
                       strcmp(line(2), "▎ Mind the gap.") == 0,
                   "a GitHub alert: its label and colour (%d): '%s'", n,
                   line(0));
}

static void test_inline(void) {
  md("**b** _i_ ***bi*** ~~s~~ `a  b` a*b*c snake_case_name 2*3*4", 200);
  CTUI_TEST_ASSERT(strcmp(line(0), "b i bi s a  b abc snake_case_name "
                                   "234") == 0 &&
                       1 &&
                       strcmp(line(0), "b i bi s a  b abc snake_case_name "
                                       "234") == 0,
                   "delimiters used up: '%s'", line(0));
  CTUI_TEST_ASSERT(run_of(0, "b")->attr == CTUI_ATTR_BOLD &&
                       run_of(0, "bi")->attr ==
                           (CTUI_ATTR_BOLD | CTUI_ATTR_ITALIC) &&
                       run_of(0, "s")->attr & CTUI_ATTR_STRIKE &&
                       run_of(0, "a  b")->role == CTUI_WM_MARKUP_CODE,
                   "bold, bold italic, strike, a code span keeps spaces");
  CTUI_TEST_ASSERT(run_of(0, "snake_case_name")->attr == 0,
                   "underscores inside a word aren't emphasis");

  md("*not closed and \\*escaped\\* &amp; &copy; &#x41;&#66; &bogus;", 200);
  CTUI_TEST_ASSERT(strcmp(line(0), "*not closed and *escaped* & © AB "
                                   "&bogus;") == 0,
                   "unpaired, escaped, entities: '%s'", line(0));

  md("line one  \nline two\\\nthree", 200);
  CTUI_TEST_ASSERT(strcmp(line(0), "line one") == 0 &&
                       strcmp(line(1), "line two") == 0 &&
                       strcmp(line(2), "three") == 0,
                   "hard breaks: two spaces, a backslash");

  md("See [the docs](https://x.org/d \"t\"), [ref][r], [Ref], "
     "<https://a.b/c> and https://www.e.com/x. and www.f.org\n\n"
     "[r]: https://r.example\n[ref]: <https://ref.example> 'title'\n",
     200);
  CTUI_TEST_ASSERT(strcmp(line(0),
                          "See the docs, ref, Ref, https://a.b/c "
                          "and https://www.e.com/x. and www.f.org") == 0,
                   "link texts; definitions don't show: '%s'", line(0));
  CTUI_TEST_ASSERT(g_l.nlinks == 6 &&
                       strcmp(g_l.links[0], "https://x.org/d") == 0 &&
                       strcmp(g_l.links[1], "https://r.example") == 0 &&
                       strcmp(g_l.links[2], "https://ref.example") == 0 &&
                       strcmp(g_l.links[3], "https://a.b/c") == 0 &&
                       strcmp(g_l.links[4], "https://www.e.com/x") == 0 &&
                       strcmp(g_l.links[5], "http://www.f.org") == 0,
                   "targets: inline, full and shortcut reference (defined "
                   "later), autolink, bare URLs (www. gets http) (%d)",
                   g_l.nlinks);
  CTUI_TEST_ASSERT(run_of(0, "the docs")->role == CTUI_WM_MARKUP_LINK &&
                       run_of(0, "the docs")->link == 0 &&
                       g_l.link_line[0] == 0,
                   "a link's run and line");

  md("[![CI](https://ci/badge.svg)](https://ci) ![logo](l.png) "
     "<img src=\"x.png\" alt=\"pic\"> a<br>b <b>bold</b> <a "
     "href=\"https://h\">html <em>link</em></a> <!-- hidden -->end",
     200);
  CTUI_TEST_ASSERT(strcmp(line(0), "[CI] [logo] [pic] a") == 0 &&
                       strcmp(line(1), "b bold html link end") == 0,
                   "images as their alt text, inline HTML: '%s' / '%s'",
                   line(0), line(1));
  CTUI_TEST_ASSERT(
      run_of(0, "CI")->link == 0 &&
          run_of(0, "logo")->role == CTUI_WM_MARKUP_DIM &&
          run_of(1, "bold")->attr == CTUI_ATTR_BOLD &&
          run_of(1, "link")->attr == CTUI_ATTR_ITALIC &&
          run_of(1, "link")->link >= 0 &&
          strcmp(g_l.links[run_of(1, "html")->link], "https://h") == 0,
      "a badge links, an image dims, <b>, <a> with <em>");
}

static void test_tables(void) {
  int n = md("| Name | Size |  Mid  |\n|:-----|-----:|:-----:|\n"
             "| a | 1 | x |\n| `bb` | 22 | \\| |\n",
             40);
  CTUI_TEST_ASSERT(n == 6 && strcmp(line(0), "┌──────┬──────┬─────┐") == 0,
                   "a table's top border (%d): %s", n, line(0));
  CTUI_TEST_ASSERT(strcmp(line(1), "│ Name │ Size │ Mid │") == 0 &&
                       run_of(1, "Name")->attr == CTUI_ATTR_BOLD,
                   "its header, bold: %s", line(1));
  CTUI_TEST_ASSERT(strcmp(line(2), "├──────┼──────┼─────┤") == 0 &&
                       strcmp(line(3), "│ a    │    1 │  x  │") == 0 &&
                       strcmp(line(4), "│ bb   │   22 │  |  │") == 0 &&
                       strcmp(line(5), "└──────┴──────┴─────┘") == 0,
                   "aligned left, right, centred; an escaped pipe: "
                   "'%s' '%s'",
                   line(3), line(4));

  md("| a | b |\n|---|---|\n| short | a much longer cell that wraps |\n", 24);
  CTUI_TEST_ASSERT(strcmp(line(3), "│ short │ a much       │") == 0 &&
                       strcmp(line(4), "│       │ longer cell  │") == 0,
                   "a too-wide table: the narrow column keeps its width, "
                   "the other wraps: '%s' '%s'",
                   line(3), line(4));

  n = md("a | b\n--|--\n", 20);
  CTUI_TEST_ASSERT(n == 3 && strcmp(line(1), "│ a │ b │") == 0,
                   "outer pipes are optional (%d): %s", n, line(1));
  md("not | a table\n\nx\n", 20);
  CTUI_TEST_ASSERT(strcmp(line(0), "not | a table") == 0,
                   "a pipe alone doesn't make a table");
}

static void test_md_html(void) {
  int n = md("<p align=\"center\">\n  <img src=\"logo.png\" alt=\"Logo\">\n"
             "</p>\n<h1 align=\"center\">Project</h1>\n\ntext\n",
             30);
  CTUI_TEST_ASSERT(strcmp(line(0), "            [Logo]") == 0 &&
                       strcmp(line(2), "           Project") == 0 &&
                       run_of(2, "Project")->role == CTUI_WM_MARKUP_HEADING &&
                       strcmp(line(5), "text") == 0,
                   "an HTML block through the HTML side, centred (%d): '%s' "
                   "'%s'",
                   n, line(0), line(2));
}

static void test_html(void) {
  int n = html("<html><head><title>T</title><style>p{}</style></head><body>"
               "<h2>Head</h2><p>Some   <b>bold</b>\n text &amp; "
               "<a href='/x'>a link</a>.</p>"
               "<script>var x = '<p>no</p>';</script>"
               "<ul><li>one<li>two<ul><li>inner</li></ul></li></ul>"
               "<ol><li>first</li></ol>"
               "<blockquote>q</blockquote><pre>  keep\n    this</pre>"
               "<hr><table><tr><th>A</th><th>B</th></tr>"
               "<tr><td>1</td><td>2</td></tr></table></body></html>",
               40);
  CTUI_TEST_ASSERT(strcmp(line(0), "Head") == 0 &&
                       strcmp(line(3), "Some bold text & a link.") == 0,
                   "head, style, script dropped; white space collapsed: "
                   "'%s' '%s'",
                   line(0), line(3));
  CTUI_TEST_ASSERT(run_of(3, "bold")->attr == CTUI_ATTR_BOLD &&
                       run_of(3, "a link")->role == CTUI_WM_MARKUP_LINK &&
                       strcmp(g_l.links[run_of(3, "a link")->link], "/x") == 0,
                   "<b>, <a href>");
  CTUI_TEST_ASSERT(
      strcmp(line(5), "• one") == 0 && strcmp(line(6), "• two") == 0 &&
          strcmp(line(7), "  ◦ inner") == 0 && strcmp(line(9), "1. first") == 0,
      "an unclosed <li> ends at the next, a nested list: "
      "'%s' '%s' '%s' '%s'",
      line(5), line(6), line(7), line(9));
  CTUI_TEST_ASSERT(
      strcmp(line(11), "▎ q") == 0 && strcmp(line(13), "   keep") == 0 &&
          strcmp(line(14), "     this") == 0,
      "a quote; <pre> keeps its spaces: '%s' '%s'", line(11), line(13));
  CTUI_TEST_ASSERT(strcmp(line(19), "│ A │ B │") == 0 &&
                       run_of(19, "A")->attr == CTUI_ATTR_BOLD &&
                       strcmp(line(21), "│ 1 │ 2 │") == 0 && n == 23,
                   "a table with a <th> row (%d lines): '%s'", n, line(19));

  n = html("<table><tr><td><table><tr><td>inner</td><td>x</td></tr>"
           "</table></td></tr><tr><td>next</td></tr></table>",
           40);
  CTUI_TEST_ASSERT(n == 5 && strcmp(line(1), "│ inner │ x │") == 0 &&
                       strcmp(line(4), "next") == 0,
                   "a layout table (a table in a cell) stacks its cells, "
                   "the inner one drawn: '%s' (%d)",
                   line(1), n);

  n = html("text <unknown>still</unknown> </i></b></p></div> &lt;tag&gt;"
           "<p>para</p>",
           40);
  CTUI_TEST_ASSERT(
      strcmp(line(0), "text still") == 0 && strcmp(line(2), "<tag>") == 0 &&
          strcmp(line(4), "para") == 0 && n == 5,
      "unknown tags are ignored, a stray </p> ends a paragraph: '%s'", line(0));
}

/* anchors: HTML ids and <a name>, markdown headings' slugs, a %-encoded
 * fragment, GitHub's user-content- prefix, the line each lands on */
static void test_anchors(void) {
  md("# Build it\n\ntext\n\n## Build it\n\n## Wörter & Zeichen!\n\nend", 40);
  CTUI_TEST_ASSERT(g_l.nanchors == 3 && !strcmp(g_l.anchors[0], "build-it") &&
                       !strcmp(g_l.anchors[1], "build-it-1") &&
                       !strcmp(g_l.anchors[2], "wörter--zeichen"),
                   "md: GitHub slugs, a repeat numbered: '%s' '%s' '%s'",
                   g_l.nanchors > 2 ? g_l.anchors[0] : "",
                   g_l.nanchors > 2 ? g_l.anchors[1] : "",
                   g_l.nanchors > 2 ? g_l.anchors[2] : "");
  int l1 = ctui_wm_markup_anchor_line(&g_l, "build-it-1");
  int l2 = ctui_wm_markup_anchor_line(&g_l, "w%C3%B6rter--zeichen");
  CTUI_TEST_ASSERT(l1 >= 0 && !strcmp(line(l1), "Build it") && l1 > 0 &&
                       l2 >= 0 && !strcmp(line(l2), "Wörter & Zeichen!") &&
                       ctui_wm_markup_anchor_line(&g_l, "nope") == -1,
                   "their lines, a %%-encoded one decoded: %d '%s' %d", l1,
                   line(l1), l2);

  html("<p>one</p><h2 id=\"user-content-install\">Install</h2><p>two "
       "<span id=mid>three</span></p>"
       "<ul><li>x</li><li><a name=\"deep\"></a>deep item</li></ul>"
       "<p id=\"end\"></p>",
       40);
  int li = ctui_wm_markup_anchor_line(&g_l, "install");
  int lm = ctui_wm_markup_anchor_line(&g_l, "mid");
  int ld = ctui_wm_markup_anchor_line(&g_l, "deep");
  int le = ctui_wm_markup_anchor_line(&g_l, "end");
  CTUI_TEST_ASSERT(li >= 0 && !strcmp(line(li), "Install") && lm >= 0 &&
                       !strcmp(line(lm), "two three") && ld >= 0 &&
                       !strcmp(line(ld), "• deep item") && le == g_l.nlines - 1,
                   "html: id= (GitHub's prefix found without it), <a name> "
                   "in a list, an empty last one at the end: %d '%s' %d '%s'",
                   li, line(li), ld, line(ld));
  html("<table><tr><td>a</td><td id=c2>b</td></tr><tr><td id=r2>c</td></tr>"
       "</table>",
       40);
  CTUI_TEST_ASSERT(ctui_wm_markup_anchor_line(&g_l, "c2") == 1 &&
                       ctui_wm_markup_anchor_line(&g_l, "r2") == 2,
                   "in a table: a cell's row");
}

static CTUI_WM_MARKUP_PAGE g_page;

/* s as a page in reader mode (on = 1) at width */
static int page(const char *s, size_t n, int on, int width) {
  CTUI_WM_MARKUP *m = ctui_wm_markup_page(s, n, on, &g_page, NULL);
  static CTUI_WM_MARKUP *last;
  ctui_wm_markup_free(last);
  last = m;
  ctui_wm_markup_layout(m, width, &g_l);
  return g_l.nlines;
}

/* the lines joined by '\n' */
static const char *all_lines(void) {
  static char buf[65536];
  size_t k = 0;
  buf[0] = '\0';
  for (int i = 0; i < g_l.nlines; i++) {
    const char *t = line(i);
    size_t n = strlen(t);
    if (k + n + 2 < sizeof buf) {
      memcpy(buf + k, t, n);
      k += n;
      buf[k++] = '\n';
      buf[k] = '\0';
    }
  }
  return buf;
}

static char *slurp(const char *path, size_t *n) {
  FILE *f = fopen(path, "rb");
  if (!f) {
    return NULL;
  }
  fseek(f, 0, SEEK_END);
  long len = ftell(f);
  fseek(f, 0, SEEK_SET);
  char *b = len >= 0 ? malloc((size_t)len + 1) : NULL;
  *n = b ? fread(b, 1, (size_t)len, f) : 0;
  if (b) {
    b[*n] = '\0';
  }
  fclose(f);
  return b;
}

/* reader mode: the content picked (an article, main, the best-scored
 * block with its siblings), the chrome inside it dropped, the title as a
 * heading, <base>, a meta refresh; and on real pages */
static void test_reader(void) {
  const char *doc =
      "<html><head><title>My &amp; post</title><base href=\"/root/\">"
      "<meta http-equiv=\"Refresh\" content=\"0; URL='/moved'\">"
      "<style>p{}</style></head><body>"
      "<nav><h1>Site</h1><a href=/>home</a></nav>"
      "<div class=sidebar><p>Popular: one, two, three, four</p></div>"
      "<article><header><h2>The post</h2><p>by me</p></header>"
      "<p>First paragraph, with commas, and some words to score it.</p>"
      "<aside>an aside</aside><div hidden>hidden</div>"
      "<span aria-hidden=\"true\">icon</span>"
      "<div style=\"color: red; Display : None\">styled away</div>"
      "<div style='visibility:hidden'>invisible</div>"
      "<div style=\"x-display:none\">kept-in</div>"
      "<p>Second <a href=\"x\">paragraph</a>.</p><form><button>Like</button>"
      "</form><div class=\"share-bar\"><a href=/s>share</a></div>"
      "<div role=navigation>prev next</div>"
      "<footer>tags: a b</footer></article>"
      "<div class=comments><p>A comment, long enough to be a paragraph.</p>"
      "</div><footer>(c) site</footer></body></html>";
  page(doc, strlen(doc), 1, 60);
  const char *t = all_lines();
  CTUI_TEST_ASSERT(!strcmp(g_page.title, "My & post") &&
                       !strcmp(g_page.base, "/root/") &&
                       !strcmp(g_page.refresh, "/moved"),
                   "title, base, refresh: '%s' '%s' '%s'", g_page.title,
                   g_page.base, g_page.refresh);
  CTUI_TEST_ASSERT(!strcmp(line(0), "My & post") && strstr(t, "The post") &&
                       strstr(t, "by me") && strstr(t, "First paragraph") &&
                       strstr(t, "Second paragraph.") && strstr(t, "kept-in"),
                   "the article, its header (it has a heading) and the title "
                   "as the first heading (the nav's h1 doesn't count):\n%s",
                   t);
  CTUI_TEST_ASSERT(
      !strstr(t, "Site") && !strstr(t, "Popular") && !strstr(t, "aside") &&
          !strstr(t, "hidden") && !strstr(t, "icon") && !strstr(t, "Like") &&
          !strstr(t, "share") && !strstr(t, "prev") && !strstr(t, "tags") &&
          !strstr(t, "comment") && !strstr(t, "(c)") &&
          !strstr(t, "styled away") && !strstr(t, "invisible"),
      "nav, sidebar, aside, hidden, aria-hidden, display: none / "
      "visibility: hidden in a style, form, share, "
      "role=navigation, footers, comments: gone");
  page(doc, strlen(doc), 0, 60);
  CTUI_TEST_ASSERT(strstr(all_lines(), "Popular") &&
                       strstr(all_lines(), "(c) site") &&
                       !strcmp(g_page.title, "My & post"),
                   "reader off: all of it, the info still read");

  const char *two =
      "<body><article><p>one article with enough text to "
      "count as one, surely more than a hundred characters "
      "here, yes, quite a few</p></article><article><p>and "
      "another one with enough text to count as one, again "
      "more than a hundred characters, yes, yes, many many more</p></article>"
      "<main><h1>Main</h1><p>the main part</p><p>more of the "
      "main part, long enough to be over a hundred characters "
      "in all, surely, and then some more words</p></main><div>outside</div></body>";
  page(two, strlen(two), 1, 60);
  t = all_lines();
  CTUI_TEST_ASSERT(!strncmp(t, "Main\n", 5) && strstr(t, "the main part") &&
                       !strstr(t, "outside") && !strstr(t, "article"),
                   "two articles: <main> instead:\n%s", t);

  /* a long block the page's sheet hides (a theme's "failed to load"
   * notice, the SCP wiki's) loses to the shorter one shown */
  const char *themed =
      "<html><head><style>.notice{display:none}</style></head><body>"
      "<div class=notice><p>If the page you are on looks fine, its theme "
      "is overriding the default one, which it would, surely, yes.</p>"
      "<p>Alternatively, if you know for sure that the theme is loading, "
      "the error is appearing by mistake, and so on, and so on.</p>"
      "<p>If you are not the author, please, contact the author, or the "
      "team, so that they may fix it, with your browser.</p></div>"
      "<div id=entry><p>Item #: SCP-173, the entry itself, with a "
      "comma.</p></div></body></html>";
  page(themed, strlen(themed), 1, 200);
  t = all_lines();
  CTUI_TEST_ASSERT(strstr(t, "Item #: SCP-173") && !strstr(t, "theme"),
                   "a block the page's sheet hides isn't the content:\n%s", t);

  const char *blocks =
      "<body><div id=menu><a href=/a>a</a> <a href=/b>b</a></div>"
      "<div id=wrap><div class=entry-intro><p>An introduction, long enough, with "
      "a comma or two, to score its block.</p></div>"
      "<div class=post-body><p>The body, with commas, one, two, three, and "
      "a good deal of text in it, more than a hundred characters by far, "
      "so it wins.</p><p>Another paragraph of the body, long enough to "
      "count, with commas, too.</p></div>"
      "<div class=links><a href=/1>one link</a> <a href=/2>another "
      "link</a></div></div></body>";
  page(blocks, strlen(blocks), 1, 200);
  t = all_lines();
  CTUI_TEST_ASSERT(strstr(t, "The body") && strstr(t, "Another paragraph") &&
                       strstr(t, "An introduction") && !strstr(t, "one link") &&
                       !strstr(t, "a b"),
                   "no article/main: the best block with a sibling scoring "
                   "near it, links left out:\n%s",
                   t);

  static const struct {
    const char *file, *first, *has, *not;
  } real[] = {
      {"archnews.html",
       "Arch Linux - News: Valkey to replace Redis in the [extra] Repository",
       "Users are recommended to begin transitioning", "Wiki"},
      {"lwn.html", "Seems GPL2 or GPL3 already requires this [LWN.net]",
       "According to Bradley Kuhn", "Log in"},
      {"jvns.html", "Terminal colours are tricky", "problem 1: blue on black",
       "Subscribe"},
  };
  for (size_t i = 0; i < sizeof real / sizeof *real; i++) {
    char path[256];
    snprintf(path, sizeof path, "tests/data/pages/%s", real[i].file);
    size_t n = 0;
    char *b = slurp(path, &n);
    int lines = b ? page(b, n, 1, 100) : 0;
    t = all_lines();
    CTUI_TEST_ASSERT(b && lines > 5 && !strcmp(line(0), real[i].first) &&
                         strstr(t, real[i].has) && !strstr(t, real[i].not),
                     "%s: its content, the site around it gone ('%s', %d "
                     "lines)",
                     real[i].file, line(0), lines);
    free(b);
  }
  CTUI_TEST_ASSERT(ctui_wm_markup_anchor_line(&g_l, "problem-1-blue-on-black") >
                       0,
                   "jvns: a heading's id found");
}

/* fuzzing found: a '&' that isn't an entity stopped HTML's text loop */
static void test_text(void) {
  int n = text("Hi Ann,\r\nsee https://x.de/a_(b). and www.y.de!\n\n"
               "> you wrote:\n>> deeper\n> > still two\n>back one\n\n"
               "-- \nBob\n\tTabbed",
               60);
  CTUI_TEST_ASSERT(n == 13, "text: lines %d", n);
  CTUI_TEST_ASSERT(
      !strcmp(line(0), "Hi Ann,") &&
          !strcmp(line(1), "see https://x.de/a_(b). and www.y.de!"),
      "text: its lines kept, CRLF read: \"%s\"", line(1));
  CTUI_TEST_ASSERT(run_of(1, "https://x.de/a_(b)")->role ==
                           CTUI_WM_MARKUP_LINK &&
                       run_of(1, "https://x.de/a_(b)")->len == 18,
                   "text: a bare URL linked, the ')' it opened kept, the "
                   "full stop not");
  int www = run_of(1, "www.y.de")->link;
  CTUI_TEST_ASSERT(www >= 0 && !strcmp(g_l.links[www], "https://www.y.de"),
                   "text: www. linked as https, the '!' left out");
  CTUI_TEST_ASSERT(!strcmp(line(3), "▎ you wrote:") &&
                       run_of(3, "you wrote")->role == CTUI_WM_MARKUP_QUOTE1 &&
                       run_of(3, "▎")->role == CTUI_WM_MARKUP_QUOTE1,
                   "text: a quote, its bar and text in level 1's colour: "
                   "\"%s\"",
                   line(3));
  /* a blank quote line between levels, as between any two blocks */
  CTUI_TEST_ASSERT(!strcmp(line(4), "▎") && !strcmp(line(5), "▎ ▎ deeper") &&
                       run_of(5, "deeper")->role == CTUI_WM_MARKUP_QUOTE2 &&
                       run_of(5, "▎ ")->role == CTUI_WM_MARKUP_QUOTE1 &&
                       !strcmp(line(6), "▎ ▎ still two"),
                   "text: \">>\" and \"> >\" both two levels: \"%s\"", line(6));
  CTUI_TEST_ASSERT(!strcmp(line(8), "▎ back one"),
                   "text: \">back\" (no space) one level: \"%s\"", line(8));
  CTUI_TEST_ASSERT(!strcmp(line(10), "--") &&
                       run_of(11, "Bob")->role == CTUI_WM_MARKUP_DIM &&
                       !strcmp(line(12), "Tabbed"),
                   "text: the signature dimmed, a tab as a space: \"%s\"",
                   line(12));
  n = text("a line long enough to wrap here", 12);
  CTUI_TEST_ASSERT(n == 3 && !strcmp(line(0), "a line long"),
                   "text: long lines wrap at the width (%d)", n);
  n = text(">>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>>> deep", 200);
  CTUI_TEST_ASSERT(n == 1, "text: nesting bounded (%d)", n);
  CTUI_TEST_ASSERT(text("", 20) == 0, "text: empty");
}

static void test_fuzzed(void) {
  int n = html("a & b &c d&", 40);
  CTUI_TEST_ASSERT(n == 1 && strcmp(line(0), "a & b &c d&") == 0,
                   "a bare '&' is text: '%s'", line(0));
}

/* a style's control hook: '#' down the bar, what was asked kept */
static CTUI_CONTROL bar_asked;

static int bar_hook(CTUI_WIDGET *self, CTUI_COMPOSITOR *comp, int row, int col,
                    int cols, const CTUI_CONTROL *c, unsigned char bg,
                    void *arg) {
  (void)cols;
  (void)arg;
  bar_asked = *c;
  for (int r = 0; r < c->rows; r++) {
    ctui_widget_putc(self, comp, row + r, col, '#', 0, bg);
  }
  return 1;
}

/* CSS's decoration styles and colours onto the cells */
static void test_view_decoration(void) {
  CTUI_COMPOSITOR *comp = ctui_compositor_create(2, 20);
  CTUI_WM_MARKUP_VIEW v = {0};
  CTUI_WIDGET w =
      ctui_widget_make(0, 0, 20, 2, &v, ctui_wm_markup_view_render, NULL);
  ctui_widget_init(&w, comp);
  const char *s = "<p><span style='text-decoration: underline wavy red'>w"
                  "</span> <span style='text-decoration: underline "
                  "double'>d</span></p>";
  ctui_wm_markup_view_set(&v, ctui_wm_markup_html(s, strlen(s)));
  ctui_compositor_clear(comp);
  ctui_wm_markup_view_render(&w, comp);
  const CTUI_CELL *a = &comp->cells[0], *b = &comp->cells[2];
  CTUI_TEST_ASSERT(a->ch == 'w' && a->attr == CTUI_ATTR_UL(CTUI_UL_CURLY) &&
                       a->ul_mode != 0,
                   "wavy red: a curly underline in a colour of its own "
                   "(attr %x, mode %d)",
                   a->attr, a->ul_mode);
  CTUI_TEST_ASSERT(b->ch == 'd' && b->attr == CTUI_ATTR_UL(CTUI_UL_DOUBLE) &&
                       b->ul_mode == 0,
                   "double in the text's colour");
  ctui_wm_markup_view_set(&v, NULL);
  ctui_compositor_free(comp);
}

static void test_view(void) {
  CTUI_COMPOSITOR *comp = ctui_compositor_create(4, 20);
  CTUI_WM_MARKUP_VIEW v = {0};
  CTUI_WIDGET w =
      ctui_widget_make(0, 0, 20, 4, &v, ctui_wm_markup_view_render, NULL);
  ctui_widget_init(&w, comp);
  const char *s = "# Hi\n\n**b** [one](u1)\n\nx\n\ny\n\n[two](u2)\n\nz\n";
  ctui_wm_markup_view_set(&v, ctui_wm_markup_md(s, strlen(s)));
  ctui_compositor_clear(comp);
  ctui_wm_markup_view_render(&w, comp);
  CTUI_TEST_ASSERT(
      comp->cells[0].ch == 'H' && comp->cells[0].attr == CTUI_ATTR_BOLD &&
          comp->cells[60].ch == 'b' && comp->cells[60].attr == CTUI_ATTR_BOLD &&
          comp->cells[62].ch == 'o' &&
          comp->cells[62].attr == CTUI_ATTR_UNDERLINE,
      "drawn with its attributes: bold, a link underlined");
  CTUI_TEST_ASSERT(ctui_wm_markup_view_link(&v) == NULL,
                   "no link selected yet");
  CTUI_KEYPRESS_EVENT_DATA tab = {.type = CTUI_KEY_TAB};
  CTUI_TEST_ASSERT(ctui_wm_markup_view_key(&v, &tab) == 1 &&
                       strcmp(ctui_wm_markup_view_link(&v), "u1") == 0 &&
                       v.top == 0,
                   "Tab selects the first link shown");
  ctui_wm_markup_view_key(&v, &tab);
  CTUI_TEST_ASSERT(strcmp(ctui_wm_markup_view_link(&v), "u2") == 0 && v.top > 0,
                   "the next one, scrolled to (top %d)", v.top);
  CTUI_KEYPRESS_EVENT_DATA back = {.type = CTUI_KEY_BACKTAB};
  ctui_wm_markup_view_key(&v, &back);
  CTUI_TEST_ASSERT(strcmp(ctui_wm_markup_view_link(&v), "u1") == 0,
                   "Shift+Tab goes back");
  CTUI_KEYPRESS_EVENT_DATA home = {.type = CTUI_KEY_HOME};
  ctui_wm_markup_view_key(&v, &home);
  v.sel = -1;
  CTUI_MOUSE_EVENT_DATA click = {
      .action = CTUI_MOUSE_PRESS, .row = 3, .col = 3};
  CTUI_TEST_ASSERT(ctui_wm_markup_view_mouse(&v, &w, &click) == 2 &&
                       strcmp(ctui_wm_markup_view_link(&v), "u1") == 0,
                   "a click on a link selects it and says so");
  ctui_compositor_clear(comp);
  ctui_wm_markup_view_render(&w, comp);
  CTUI_TEST_ASSERT(comp->cells[62].bg == ctui_style_default.sel_bg,
                   "the selected link is highlighted");

  /* a style with a control hook: longer than the pane, laid out a column
   * narrower with a scrollbar in the last */
  CTUI_STYLE hooked = ctui_style_default;
  hooked.control = bar_hook;
  v.style = &hooked;
  ctui_wm_markup_view_key(&v, &home);
  ctui_compositor_clear(comp);
  ctui_wm_markup_view_render(&w, comp);
  int lines = v.lines.nlines;
  CTUI_TEST_ASSERT(v.bar_shown && v.width == 19 && bar_asked.max == lines &&
                       bar_asked.span == 4 && bar_asked.rows == 4 &&
                       comp->cells[19].ch == '#',
                   "a scrollbar: %d lines, 4 shown, at the text's side", lines);
  CTUI_MOUSE_EVENT_DATA drag = {
      .action = CTUI_MOUSE_PRESS, .row = 0, .col = 19};
  ctui_wm_markup_view_mouse(&v, &w, &drag); /* the thumb, at the top */
  drag =
      (CTUI_MOUSE_EVENT_DATA){.action = CTUI_MOUSE_MOTION, .row = 9, .col = 2};
  CTUI_TEST_ASSERT(ctui_wm_markup_view_mouse(&v, &w, &drag) == 1 &&
                       v.top == lines - 4,
                   "dragged down past the pane: the end (%d)", v.top);
  drag.action = CTUI_MOUSE_RELEASE;
  ctui_wm_markup_view_mouse(&v, &w, &drag);
  w.h = 40;
  ctui_compositor_free(comp);
  comp = ctui_compositor_create(40, 20);
  ctui_widget_init(&w, comp);
  ctui_wm_markup_view_render(&w, comp);
  CTUI_TEST_ASSERT(!v.bar_shown && v.width == 20 && v.top == 0,
                   "all of it shown: the whole width again, no bar");
  ctui_wm_markup_view_free(&v);
  ctui_compositor_free(comp);
}

/* html.c with the page's CSS: what's hidden, generated text, lists,
 * white space, case, code, blocks */
static void test_css(void) {
  int n = html("<style>.sr{position:absolute;left:-10000px} "
               ".nav{list-style:none} .row li{display:inline} "
               "h2::before{content:'# '} .up{text-transform:uppercase} "
               ".pl{white-space:pre-line} .m{font-family:monospace} "
               ".blk{display:block} .pre{white-space:pre}</style>"
               "<div style='display:none'>preheader</div>"
               "<div style='max-height:0;overflow:hidden'>also hidden</div>"
               "<p>Read <span class=sr>(opens a new tab)</span>this.</p>"
               "<ul class=nav><li>Home<li>About</ul>"
               "<ul class=row><li>a </li><li>b</li></ul>"
               "<h2>Title</h2><p class=up>shout it</p>"
               "<p class=pl>one\ntwo</p>"
               "<p>call <span class=m>f()</span> now</p>"
               "<p>x <span class=blk>own line</span> y</p>"
               "<div class=pre>  kept   as is</div>"
               "<p>zero <span style='font-size:0'>gone</span>size</p>",
               40);
  const char *want[] = {"Read this.",
                        "",
                        "Home",
                        "About",
                        "",
                        "a b",
                        "",
                        "# Title",
                        "────────────────────────────────────────",
                        "",
                        "SHOUT IT",
                        "",
                        "one",
                        "two",
                        "",
                        "call f() now",
                        "",
                        "x",
                        "",
                        "own line",
                        "",
                        "y",
                        "",
                        "   kept   as is",
                        "",
                        "zero size"};
  int ok = n == (int)(sizeof want / sizeof *want);
  for (int i = 0; i < n && i < (int)(sizeof want / sizeof *want); i++) {
    if (strcmp(line(i), want[i])) {
      ok = 0;
      printf("  line %d: '%s', want '%s'\n", i, line(i), want[i]);
    }
  }
  CTUI_TEST_ASSERT(ok, "the page's CSS followed (%d lines)", n);
  int code = 0;
  for (size_t r = 0; r < g_l.nruns; r++) {
    if (g_l.runs[r].role == CTUI_WM_MARKUP_CODE &&
        !strncmp(g_l.text + g_l.runs[r].off, "f()", 3)) {
      code = 1;
    }
  }
  CTUI_TEST_ASSERT(code, "a monospace span is code");
  html("<p style='font-weight:bold'>a <b style='font-weight:normal'>b</b></p>",
       40);
  int bold_a = 0, bold_b = 1;
  for (size_t r = 0; r < g_l.nruns; r++) {
    const char *t = g_l.text + g_l.runs[r].off;
    if (t[0] == 'a') {
      bold_a = (g_l.runs[r].attr & CTUI_ATTR_BOLD) != 0;
    } else if (t[0] == 'b') {
      bold_b = (g_l.runs[r].attr & CTUI_ATTR_BOLD) != 0;
    }
  }
  CTUI_TEST_ASSERT(bold_a && !bold_b,
                   "bold by a style attribute, and a <b> made normal");
}

/* form controls' runs say what they are, for a view that draws them:
 * their kind, checked / disabled, the edges their text stands for, which
 * control (two in a row differ); never broken across lines */
static void test_control_runs(void) {
  html(
      "<p><input placeholder=Find size=5><button>Go</button><button>Two</button>"
      "<input type=checkbox checked disabled><select><option>a</select>"
      "<button><b>bold</b> label</button></p>",
      80);
  const CTUI_WM_MARKUP_RUN *find = run_of(0, "Find"), *go = run_of(0, "Go"),
                           *two = run_of(0, "Two"), *chk = run_of(0, "☑"),
                           *arrow = run_of(0, "▾"), *bold = run_of(0, "bold"),
                           *label = run_of(0, " label");
  CTUI_TEST_ASSERT(!strcmp(line(0), "[ Find… ] [ Go ] [ Two ] ☑ [ a ▾ ] "
                                    "[ bold label ]"),
                   "the text as before: %s", line(0));
  CTUI_TEST_ASSERT(find->ctl == CTUI_WM_MARKUP_CTL_FIELD &&
                       find->role == CTUI_WM_MARKUP_DIM &&
                       run_of(0, "[ ")->ctl ==
                           (CTUI_WM_MARKUP_CTL_FIELD | CTUI_WM_MARKUP_CTL_EDGE),
                   "a field: its placeholder in it, \"[ \" its edge");
  CTUI_TEST_ASSERT(go->ctl == CTUI_WM_MARKUP_CTL_BUTTON &&
                       two->ctl == CTUI_WM_MARKUP_CTL_BUTTON &&
                       go->ctl_id != two->ctl_id && go->ctl_id != find->ctl_id,
                   "two buttons in a row: two controls");
  CTUI_TEST_ASSERT(chk->ctl ==
                           (CTUI_WM_MARKUP_CTL_CHECK | CTUI_WM_MARKUP_CTL_ON |
                            CTUI_WM_MARKUP_CTL_OFF | CTUI_WM_MARKUP_CTL_EDGE) &&
                       chk->len == strlen("☑ "),
                   "a checked, disabled box: all edge, its space with it");
  CTUI_TEST_ASSERT(
      arrow->ctl == (CTUI_WM_MARKUP_CTL_SELECT | CTUI_WM_MARKUP_CTL_EDGE) &&
          run_of(0, "a")->ctl,
      "a drop-down: \" ▾ ]\" its edge");
  CTUI_TEST_ASSERT(bold->ctl == CTUI_WM_MARKUP_CTL_BUTTON &&
                       bold->attr == CTUI_ATTR_BOLD &&
                       label->ctl == CTUI_WM_MARKUP_CTL_BUTTON &&
                       bold->ctl_id == label->ctl_id,
                   "a button's styled label: one control in two runs");
  html("<p>Some words <button>A long label</button></p>", 20);
  CTUI_TEST_ASSERT(!strcmp(line(0), "Some words") &&
                       !strcmp(line(1), "[ A long label ]") &&
                       run_of(0, "Some")->ctl == 0,
                   "a control wraps whole: %s / %s", line(0), line(1));
  html("<p>x <button>a heading inside, then a whole paragraph of text far "
       "longer than a label</button></p>",
       200);
  CTUI_TEST_ASSERT(run_of(0, "heading")->ctl == 0 && run_of(0, "[ ")->ctl == 0,
                   "a card made a button: text in brackets, no control");
  html("<style>button.t::before { content: '[' } button.t::after { content: "
       "']' }</style><p>x <button class=t>hide</button> <button>Go</button>"
       "</p>",
       80);
  CTUI_TEST_ASSERT(!strcmp(line(0), "x [hide] [ Go ]"),
                   "a button its sheet gives edges of its own gets none of "
                   "ours (MediaWiki's [hide]): %s",
                   line(0));
  html("<p><input value=x> <input value='rust async' size=4> "
       "<textarea cols=3>abc</textarea><textarea cols=3>abcd</textarea></p>",
       80);
  CTUI_TEST_ASSERT(!strcmp(line(0), "[ x                    ] [ rus… ] [ abc ] "
                                    "[ ab… ]"),
                   "fields as wide as size= / cols= says (20 without), "
                   "longer text cut: %s",
                   line(0));
  CTUI_TEST_ASSERT(run_of(0, "x  ")->ctl == CTUI_WM_MARKUP_CTL_FIELD,
                   "the padding is the field's");
  html("<style>.all{width:100%} .px{width:40px}</style><p><input class=all "
       "size=1 value=a> <input class=px size=30 value=b></p>",
       80);
  CTUI_TEST_ASSERT(!strcmp(line(0), "[ a                    ] [ b     ]"),
                   "a width from the sheet before size= (a share: 20; "
                   "Codex's size=1 search box): %s",
                   line(0));
  html("<p>a <input type=checkbox>b</p>", 20);
  CTUI_TEST_ASSERT(!strcmp(line(0), "a ☐ b"), "a box's space is its own: %s",
                   line(0));
}

/* w0: what HTML has beyond text -- form controls, details, sup/sub,
 * mark, media as link lines, an svg's title */
static void test_w0(void) {
  int n =
      html("<form><input type=search placeholder=Search size=7><input "
           "type=hidden "
           "value=x><input type=checkbox checked><input type=radio>"
           "<select><option>One<option selected>Two</select><button>Go</button>"
           "<input type=submit value=Send><input type=password value=pw size=4>"
           "</form>"
           "<details><summary>More</summary><p>hidden</p>loose</details>"
           "<details open><summary>Open</summary><p>shown</p></details>"
           "<p>mc<sup>2</sup> H<sub>2</sub>O ref<sup>[1]</sup></p>"
           "<video src=/v.mp4></video><iframe src='https://yt.test/e/1'>x"
           "</iframe><p><svg><title>Logo</title></svg><svg aria-hidden=true>"
           "<title>no</title></svg></p>",
           80);
  const char *want[] = {"[ Search… ] ☑ ( ) [ Two ▾ ] [ Go ] [ Send ] [ •••• ]",
                        "",
                        "▸ More",
                        "",
                        "▾ Open",
                        "",
                        "shown",
                        "",
                        "mc² H₂O ref[1]",
                        "",
                        "[▶ video] [embedded: yt.test]",
                        "",
                        "[Logo]"};
  int ok = n == (int)(sizeof want / sizeof *want);
  for (int i = 0; i < n && i < (int)(sizeof want / sizeof *want); i++) {
    if (strcmp(line(i), want[i])) {
      ok = 0;
      printf("  line %d: '%s', want '%s'\n", i, line(i), want[i]);
    }
  }
  CTUI_TEST_ASSERT(ok, "controls, details, scripts, media (%d lines)", n);
  int links = 0;
  for (int i = 0; i < g_l.nlinks; i++) {
    links += !strcmp(g_l.links[i], "/v.mp4") ||
             !strcmp(g_l.links[i], "https://yt.test/e/1");
  }
  CTUI_TEST_ASSERT(links == 2, "the video and the frame are links (%d)", links);
  n = html("<p style='text-align:center'>mid</p><p align=right>end</p>"
           "<table><tr><td align=center>c</td><td>wide cell</td></tr></table>",
           20);
  CTUI_TEST_ASSERT(n == 7 && !strcmp(line(0), "        mid") &&
                       !strcmp(line(2), "                 end") &&
                       !strcmp(line(5), "│ c │ wide cell │"),
                   "text-align: centred, right; a cell measured without it "
                   "(%d): '%s' '%s' '%s'",
                   n, line(0), line(2), line(5));
}

static void test_colours(void) {
  html("<style>body{color:#222} .e{color:#c00} .m{color:#888}</style>"
       "<p>ok <span class=e>bad</span> <span class=m>aside</span> "
       "<a class=e href=x>link</a> and the rest of the text</p>"
       "<pre><span style=\"color:#008000\">green</span> code</pre>",
       60);
  CTUI_TEST_ASSERT(run_of(0, "ok")->hue == 0 &&
                       run_of(0, "bad")->hue == CTUI_WM_CSS_HUE_RED &&
                       run_of(0, "aside")->hue == CTUI_WM_CSS_HUE_DIM &&
                       run_of(0, "link")->role == CTUI_WM_MARKUP_LINK,
                   "runs carry their hue: %d %d %d", run_of(0, "ok")->hue,
                   run_of(0, "bad")->hue, run_of(0, "aside")->hue);
  CTUI_TEST_ASSERT(run_of(2, "green")->hue == CTUI_WM_CSS_HUE_GREEN &&
                       run_of(2, "green")->role == CTUI_WM_MARKUP_CODE &&
                       run_of(2, "code")->hue == 0,
                   "code keeps its role, coloured (%d %d %d, %d lines: [%s])",
                   run_of(2, "green")->hue, run_of(2, "green")->role,
                   run_of(2, "code")->hue, g_l.nlines, line(2));
  CTUI_TEST_ASSERT(
      ctui_wm_markup_hue_role(CTUI_WM_CSS_HUE_DIM) == CTUI_WM_MARKUP_DIM &&
          ctui_wm_markup_hue_role(CTUI_WM_CSS_HUE_RED) == CTUI_WM_MARKUP_RED &&
          ctui_wm_markup_hue_role(CTUI_WM_CSS_HUE_MAGENTA) ==
              CTUI_WM_MARKUP_MAGENTA &&
          ctui_wm_markup_hue_role(0) == CTUI_WM_MARKUP_TEXT,
      "hues to roles");
  md("# Hi\n\nplain *text*\n", 40);
  CTUI_TEST_ASSERT(run_of(2, "plain")->hue == 0, "markdown has none");

  /* drawn: the theme's colour for text, a link keeps its own */
  CTUI_COMPOSITOR *comp = ctui_compositor_create(2, 30);
  CTUI_WM_MARKUP_VIEW v = {0};
  CTUI_WIDGET w =
      ctui_widget_make(0, 0, 30, 2, &v, ctui_wm_markup_view_render, NULL);
  ctui_widget_init(&w, comp);
  const char *s = "<style>.e{color:red}</style><p>a <b class=e>b</b> "
                  "<a class=e href=u>c</a> <code class=e>d</code> plain</p>";
  ctui_wm_markup_view_set(&v, ctui_wm_markup_html(s, strlen(s)));
  ctui_compositor_clear(comp);
  ctui_wm_markup_view_render(&w, comp);
  CTUI_TEST_ASSERT(comp->cells[0].fg != CTUI_COLOR_RED &&
                       comp->cells[2].fg == CTUI_COLOR_RED &&
                       comp->cells[2].attr & CTUI_ATTR_BOLD &&
                       comp->cells[4].fg == CTUI_COLOR_BLUE &&
                       comp->cells[6].color_mode == CTUI_COLOR_MODE_256 &&
                       comp->cells[6].fg == 1 && comp->cells[6].bg == 236,
                   "drawn: text red, the link blue, code red on its panel "
                   "(%d %d %d/%d)",
                   comp->cells[2].fg, comp->cells[4].fg, comp->cells[6].fg,
                   comp->cells[6].bg);
  CTUI_CELL roles[CTUI_WM_MARKUP_ROLES];
  for (int r = 0; r < CTUI_WM_MARKUP_ROLES; r++) {
    roles[r] =
        (CTUI_CELL){.color_mode = CTUI_COLOR_MODE_RGB, .fg_r = 200, .bg_r = 10};
  }
  roles[CTUI_WM_MARKUP_RED].fg_r = 230;
  roles[CTUI_WM_MARKUP_RED].fg_g = 120;
  roles[CTUI_WM_MARKUP_RED].bg_r = 99; /* only its foreground counts */
  v.roles = roles;
  ctui_compositor_clear(comp);
  ctui_wm_markup_view_render(&w, comp);
  CTUI_TEST_ASSERT(comp->cells[2].fg_r == 230 && comp->cells[2].fg_g == 120 &&
                       comp->cells[2].bg_r == 10 && comp->cells[0].fg_r == 200,
                   "a look's roles: the hue's ink on the page's paper");
  ctui_wm_markup_view_free(&v);
  ctui_compositor_free(comp);
}

/* the laid-out lines are want[] (NULL-terminated); the ones that differ
 * printed */
static int lines_are(const char *const *want) {
  int n = 0, ok = 1;
  for (; want[n]; n++) {
    if (strcmp(line(n), want[n])) {
      ok = 0;
      printf("  line %d: '%s', want '%s'\n", n, line(n), want[n]);
    }
  }
  if (g_l.nlines != n) {
    printf("  %d lines, want %d\n", g_l.nlines, n);
    for (int i = n; i < g_l.nlines; i++) {
      printf("  line %d: '%s'\n", i, line(i));
    }
  }
  return ok && g_l.nlines == n;
}

/* w2: boxes in cells -- padding, borders, widths, flex rows, list
 * indents, inline padding as spaces */
static void test_w2(void) {
  html("<style>nav ul{display:flex;list-style:none;padding:0;gap:16px}"
       ".row{display:flex;justify-content:space-between}"
       ".mid{display:flex;justify-content:center}</style>"
       "<nav><ul><li><a href=/>Home</a><li><a href=/a>About</a></ul></nav>"
       "<div class=row><span>Left</span><span>Right</span></div>"
       "<div class=mid><b>Middle</b></div>",
       30);
  CTUI_TEST_ASSERT(lines_are((const char *[]){"Home  About", "",
                                              "Left                     Right",
                                              "", "            Middle", NULL}),
                   "flex rows: a nav's items side by side (its gap), "
                   "space-between, centred");
  html("<style>.card{border:1px solid;border-radius:4px;padding:0 16px;"
       "max-width:208px;margin:0 auto}</style>"
       "<div class=card><p>Some text in a card.</p></div>",
       40);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"       ╭────────────────────────╮",
                                 "       │  Some text in a card.  │",
                                 "       ╰────────────────────────╯", NULL}),
      "a bordered box: rounded, padded, its max-width centred");
  html("<style>.n{border-left:4px solid;padding-left:8px}"
       "h2{border-bottom:1px solid}</style>"
       "<p class=n>A note.</p><h2>Head</h2>",
       20);
  CTUI_TEST_ASSERT(lines_are((const char *[]){"│ A note.", "", "Head",
                                              "────────────────────", NULL}),
                   "a left border a bar; a heading's rule its bottom border");
  html("<style>.toc ul{list-style:none;padding:0;margin:0}"
       ".toc ul ul{margin-left:2em} .n{padding-right:.5em}"
       "h3::before{content:counter(x);padding-right:4px;"
       "counter-increment:x}</style>"
       "<div class=toc><ul><li><span class=n>1</span>One<ul><li>"
       "<span class=n>1.1</span>Sub</ul><li><span class=n>2</span>Two"
       "</ul></div><ul><li>a<ul style='list-style:none'><li>b</ul></ul>"
       "<p>see <a class=n href=x>this</a>. <span class=n>x</span>y</p>",
       40);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"1 One", "    1.1 Sub", "2 Two", "", "• a",
                                 "    b", "", "see this. x y", NULL}),
      "list indents by margin, a nested list without markers "
      "indented, inline padding a space (not before a stop)");
  html("<style>.w{display:flex;flex-wrap:wrap;gap:8px}"
       ".t{border:1px solid;padding:0 6px}</style>"
       "<div class=w><span class=t>c</span><span class=t>terminal</span>"
       "<span class=t>web</span><span class=t>one more</span></div>",
       30);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"┌───┐ ┌──────────┐ ┌─────┐",
                                 "│ c │ │ terminal │ │ web │",
                                 "└───┘ └──────────┘ └─────┘", "┌──────────┐",
                                 "│ one more │", "└──────────┘", NULL}),
      "flex-wrap: bordered tags as wide as they are, a row "
      "full, the next");
  html("<style>.c{display:flex;gap:24px} .s{flex:0 0 96px} .m{flex:1}"
       "</style><div class=c><div class=s>Side links here</div>"
       "<div class=m>The main column wraps in what is left.</div></div>",
       40);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"Side links     The main column wraps in",
                                 "here           what is left.", NULL}),
      "a sidebar's basis, the main column growing into the "
      "rest");
  html("<style>.c{display:flex;flex-wrap:wrap} .c>div{flex:0 0 100%}"
       ".h{display:flex} .h>div{width:50%}</style>"
       "<div class=c><div>first</div><div>second</div></div>"
       "<div class=h><div>left half</div><div>right half</div></div>",
       40);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"first", "second", "",
                                 "left half            right half", NULL}),
      "a basis of 100%% a row each; halves side by side");
  html("<style>.c{display:flex}</style><div class=c><p>"
       "unbreakablewordnumberone</p><p>unbreakablewordnumbertwo</p></div>",
       30);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"unbreakablewordnumberone", "",
                                 "unbreakablewordnumbertwo", NULL}),
      "items whose words can't fit side by side: one under "
      "another");
  html("<style>.f{float:left;width:50%} .p{width:40%}"
       "button{border:1px solid;padding:8px}</style>"
       "<div class=f>a floated half</div><div class=p>a 40% block</div>"
       "<p><button>Go</button></p>",
       40);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"a floated half", "", "a 40% block", "",
                                 "[ Go ]", NULL}),
      "a float's width and a percentage outside a flex row "
      "aren't kept; a button's border is its brackets");
  html("<style>.b{padding:0 16px}</style><ul><li><div class=b>one</div>"
       "<li><div class=b>two</div></ul>",
       30);
  CTUI_TEST_ASSERT(lines_are((const char *[]){"•   one", "•   two", NULL}),
                   "an item's box inside it, the list kept tight");
  html("<style>.c{display:flex} .c>*{border:1px solid}</style>"
       "<table><tr><td><div class=c><span>a</span><span>b</span></div>"
       "</td><td>x</td></tr></table>",
       40);
  CTUI_TEST_ASSERT(g_l.nlines == 5 && strstr(line(2), "│ a │ │ b │"),
                   "a flex row measured in a table's cell: as wide as its "
                   "items ('%s')",
                   line(2));
}

/* one-line bordered things as chips where controls are drawn
 * (CTUI_WM_MARKUP_LAYOUT_CHIPS): a frame's edges round one line instead
 * of three lines of box drawing; the text tier as it was */
static void test_chips(void) {
  const int CHIPS = CTUI_WM_MARKUP_LAYOUT_CHIPS;
  const char *tags = "<style>.t{display:flex;gap:8px}"
                     ".t span{border:1px solid;padding:0 8px}</style>"
                     "<div class=t><span>c</span><span>kitty</span></div>";
  html(tags, 40);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"┌───┐ ┌───────┐", "│ c │ │ kitty │",
                                 "└───┘ └───────┘", NULL}),
      "without chips: boxes of box drawing");
  html_as(tags, 40, CHIPS);
  const CTUI_WM_MARKUP_RUN *c = run_of(0, "c"), *k = run_of(0, "kitty");
  CTUI_TEST_ASSERT(lines_are((const char *[]){"│ c │ │ kitty │", NULL}),
                   "with chips: one line, the same width ('%s')", line(0));
  CTUI_TEST_ASSERT(
      (c->ctl & CTUI_WM_MARKUP_CTL_KIND) == CTUI_WM_MARKUP_CTL_CHIP &&
          k->ctl == CTUI_WM_MARKUP_CTL_CHIP && c->ctl_id != k->ctl_id &&
          run_of(0, "│")->ctl ==
              (CTUI_WM_MARKUP_CTL_CHIP | CTUI_WM_MARKUP_CTL_EDGE) &&
          run_of(0, "│")->ctl_id == c->ctl_id,
      "each a chip of its own, its bars the edges");
  html_as("<style>.n{border:1px solid}</style><div class=n><p>one</p>"
          "<p>two</p></div><div class=n>a <a href=x>link</a></div>",
          20, CHIPS);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"┌──────────────────┐", "│ one              │",
                                 "│                  │", "│ two              │",
                                 "└──────────────────┘", "",
                                 "│ a link           │", NULL}),
      "more than a line stays a box; a block's chip as wide as "
      "the block");
  CTUI_TEST_ASSERT(run_of(6, "link")->link == 0 &&
                       run_of(6, "link")->ctl == run_of(6, "a ")->ctl,
                   "a link in a chip: still the link, the chip's");
  html_as("<style>.n{border:1px solid}</style><div class=n><button>Go"
          "</button></div><div class=n style='border-top:0'>x</div>",
          20, CHIPS);
  CTUI_TEST_ASSERT(g_l.nlines == 6 && strstr(line(1), "[ Go ]") &&
                       !strcmp(line(4), "│ x                │"),
                   "a control inside, a side missing: no chip (%d lines)",
                   g_l.nlines);

  const char *badges = "<style>.b{border:1px solid;padding:0 6px}</style>"
                       "<div>Badges: <span class=b>v1.2</span> <span class=b>"
                       "MIT </span>, x<span class=b>new</span>y "
                       "<span class=b>a<div>b</div></span></div>";
  html(badges, 60);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"Badges: v1.2 MIT , xnewy a", "", "b", NULL}),
      "inline: the text as without chips ('%s')", line(0));
  html_as(badges, 60, CHIPS);
  CTUI_TEST_ASSERT(!strcmp(line(0), "Badges: │v1.2│ │MIT│ , x │new│ y a") &&
                       g_l.nlines == 3,
                   "inline chips: edges round them, apart from words glued "
                   "to them, a space they end in after them ('%s')",
                   line(0));
  CTUI_TEST_ASSERT(run_of(0, "v1.2")->ctl == CTUI_WM_MARKUP_CTL_CHIP &&
                       run_of(0, "v1.2")->ctl_id != run_of(0, "MIT")->ctl_id &&
                       run_of(0, "Badges")->ctl == 0 &&
                       run_of(0, " a")->ctl == 0,
                   "each a chip; one holding a block isn't");
  html_as("<style>.b{border:1px solid}</style><p>word <span class=b>two "
          "words</span></p>",
          12, CHIPS);
  CTUI_TEST_ASSERT(lines_are((const char *[]){"word", "│two words│", NULL}),
                   "a chip wraps whole");
}

/* the laid-out lines' frame of style (the n-th of it), NULL if none */
static const CTUI_WM_MARKUP_FRAME *frame_of(int style, int nth) {
  for (int i = 0; i < g_l.nframes; i++) {
    if (g_l.frames[i].style == style && nth-- == 0) {
      return &g_l.frames[i];
    }
  }
  return NULL;
}

/* 1 if no line has box drawing on it (frames mode leaves it blank) */
static int no_box_drawing(void) {
  static const char *const glyphs[] = {"│", "─", "┌", "┐", "└",
                                       "┘", "═", "║", "▎", NULL};
  for (int i = 0; i < g_l.nlines; i++) {
    for (int k = 0; glyphs[k]; k++) {
      if (strstr(line(i), glyphs[k])) {
        printf("  line %d: '%s'\n", i, line(i));
        return 0;
      }
    }
  }
  return 1;
}

/* n2: what spans lines drawn under the text as frames
 * (CTUI_WM_MARKUP_LAYOUT_FRAMES): rules, code blocks, tables, boxes in
 * their border styles, alerts as message boxes -- and the text tier's
 * box drawing by style */
static void test_frames(void) {
  const int F = CTUI_WM_MARKUP_LAYOUT_FRAMES;
  const CTUI_WM_MARKUP_FRAME *f, *g;
  html_as("<p>a</p><hr><p>b</p>", 20, F);
  f = frame_of(CTUI_WM_CSS_BORDER_GROOVE, 0);
  CTUI_TEST_ASSERT(g_l.nlines == 5 && f && f->first == 2 && f->last == 2 &&
                       f->col == 0 && f->cols == 20 &&
                       f->sides == 1 << CTUI_WM_CSS_TOP && f->px == 2 &&
                       !f->flush && no_box_drawing(),
                   "a rule: etched through its line, the line blank");
  html_as("<style>hr{border:0;height:4px;background:#ddd}</style><hr>", 20, F);
  f = frame_of(CTUI_WM_CSS_BORDER_SOLID, 0);
  CTUI_TEST_ASSERT(f && f->px == 1 && g_l.nframes == 1,
                   "a styled rule: a flat line");
  html_as("<pre>a\nb</pre>", 20, F);
  f = frame_of(CTUI_WM_MARKUP_FRAME_FIELD, 0);
  CTUI_TEST_ASSERT(
      f && f->first == 0 && f->last == 1 && f->cols == 20 &&
          f->flush == (CTUI_WM_MARKUP_FLUSH_ROWS | CTUI_WM_MARKUP_FLUSH_COLS) &&
          !strcmp(line(0), " a"),
      "a code block: its lines on a sunken field");

  const char *tbl = "<table><tr><th>A</th><th>B</th></tr>"
                    "<tr><td>one</td><td>two</td></tr></table>";
  html_as(tbl, 30, F);
  f = frame_of(CTUI_WM_CSS_BORDER_OUTSET, 0);
  g = frame_of(CTUI_WM_CSS_BORDER_INSET, 1);
  int insets = 0;
  for (int i = 0; i < g_l.nframes; i++) {
    insets += g_l.frames[i].style == CTUI_WM_CSS_BORDER_INSET &&
              g_l.frames[i].depth == 1 &&
              g_l.frames[i].first == g_l.frames[i].last;
  }
  CTUI_TEST_ASSERT(g_l.nlines == 4 && no_box_drawing() && f && f->first == 0 &&
                       f->last == 3 && f->cols == 13 && f->depth == 0 &&
                       f->px == 2 && g && g->first == 1 && g->col == 7 &&
                       g->cols == 5 && insets == 4,
                   "a table: raised round its four sunken cells, no rule "
                   "under its header (%d lines)",
                   g_l.nlines);
  html_as("<table style='border-collapse:collapse'><tr><th>A</th><th>B</th>"
          "</tr><tr><td>one</td><td>two</td></tr></table>",
          30, F);
  f = frame_of(CTUI_WM_CSS_BORDER_SOLID, 0);
  g = frame_of(CTUI_WM_CSS_BORDER_SOLID, 2);
  CTUI_TEST_ASSERT(f && g && g_l.nframes == 4 && f->col == 0 && f->cols == 7 &&
                       f->sides == 0xf &&
                       f->flush == CTUI_WM_MARKUP_FLUSH_ROWS && f->first == 0 &&
                       g->first == 1 && g_l.nlines == 2 &&
                       g->sides == (0xf & ~(1 << CTUI_WM_CSS_TOP)),
                   "collapsed: a flat line round each cell, shared through "
                   "the bars' columns, the next row's top its row above's; "
                   "no blank rows above and below (%d lines)",
                   g_l.nlines);

  html_as("<div style='border:2px inset;padding:0 8px'>one<br>two</div>", 20,
          F);
  f = frame_of(CTUI_WM_CSS_BORDER_INSET, 0);
  CTUI_TEST_ASSERT(g_l.nlines == 4 && no_box_drawing() && f && f->first == 0 &&
                       f->last == 3 && f->cols == 20 && f->sides == 0xf &&
                       f->px == 2 && !strncmp(line(1), "  one ", 6),
                   "a box: its border style and width, its edges blank "
                   "('%s')",
                   line(1));
  html_as("<div style='border-bottom:1px dotted'>one</div>", 20, F);
  f = frame_of(CTUI_WM_CSS_BORDER_DOTTED, 0);
  CTUI_TEST_ASSERT(f && f->sides == 1 << CTUI_WM_CSS_BOTTOM && f->first == 0 &&
                       f->last == 1,
                   "a side alone");
  html_as("<style>.t{display:flex}.t span{border:1px dashed}</style><div "
          "class=t><span>tag</span></div>",
          20, F | CTUI_WM_MARKUP_LAYOUT_CHIPS);
  f = frame_of(CTUI_WM_CSS_BORDER_DASHED, 0);
  CTUI_TEST_ASSERT(
      g_l.nlines == 1 && f && f->first == 0 && f->last == 0 && f->cols == 7 &&
          !strcmp(line(0), "  tag  ") && run_of(0, "tag")->ctl == 0,
      "a chip: one line, a frame in its own style ('%s')", line(0));

  /* frames go where their block lands: under a list's marker, in a box */
  html_as("<ul><li><div style='border:1px solid'>in a list</div></li></ul>"
          "<div style='border:1px solid'><pre>x</pre></div>",
          30, F);
  f = frame_of(CTUI_WM_CSS_BORDER_SOLID, 0);
  g = frame_of(CTUI_WM_MARKUP_FRAME_FIELD, 0);
  const CTUI_WM_MARKUP_FRAME *h = frame_of(CTUI_WM_CSS_BORDER_SOLID, 1);
  CTUI_TEST_ASSERT(f && g && h && f->col == 2 && f->first == 0 && g->col == 2 &&
                       g->first == h->first + 1 && g->depth == 1 &&
                       h->depth == 0,
                   "nested: under a marker (col %d), inside a box (depth %d)",
                   f ? f->col : -1, g ? g->depth : -1);

  /* GitHub's alert: a message box with its icon, its title its own */
  const char *alert =
      "<div class='markdown-alert markdown-alert-warning'><p "
      "class=markdown-alert-title><svg></svg>Warning</p><p>Mind it.</p></div>";
  html(alert, 30);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"▎ Warning", "▎", "▎ Mind it.", NULL}),
      "GitHub's alert: a quote of its kind, its title once");
  CTUI_TEST_ASSERT(run_of(0, "Warning")->role == CTUI_WM_MARKUP_TEXT &&
                       run_of(0, "▎")->role == CTUI_WM_MARKUP_WARNING,
                   "... its bar in the warning's colour");
  html_as(alert, 30, F);
  f = frame_of(CTUI_WM_CSS_BORDER_OUTSET, 0);
  g = frame_of(CTUI_WM_MARKUP_FRAME_WARNING, 0);
  CTUI_TEST_ASSERT(no_box_drawing() && f && f->first == 0 && f->last == 2 &&
                       f->cols == 30 && g && g->first == 0 && g->last == 1 &&
                       g->col == 1 && g->depth > f->depth &&
                       !strcmp(line(0), "      Warning"),
                   "drawn: a raised box, the warning's icon two rows high at "
                   "its top left ('%s')",
                   line(0));
  md_as("> [!NOTE]\n> Read it.\n", 30, F);
  CTUI_TEST_ASSERT(frame_of(CTUI_WM_MARKUP_FRAME_INFO, 0) &&
                       !strcmp(line(0), "      Note"),
                   "markdown's alert too");

  /* the text tier: double, dashed and dotted in box drawing */
  html("<div style='border:3px double'>d</div><div style='border:1px "
       "dashed'>e</div>",
       9);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"╔═══════╗", "║ d     ║", "╚═══════╝", "",
                                 "┌┄┄┄┄┄┄┄┐", "┆ e     ┆", "└┄┄┄┄┄┄┄┘", NULL}),
      "text: double and dashed borders as such");
}

/* the laid-out lines, right-trimmed (frames leave blanks), are want */
static int trimmed_are(const char *const *want) {
  int n = 0, ok = 1;
  for (; want[n]; n++) {
    char buf[4096];
    snprintf(buf, sizeof buf, "%s", line(n));
    size_t k = strlen(buf);
    while (k && buf[k - 1] == ' ') {
      buf[--k] = '\0';
    }
    if (strcmp(buf, want[n])) {
      ok = 0;
      printf("  line %d: '%s', want '%s'\n", n, buf, want[n]);
    }
  }
  if (g_l.nlines != n) {
    printf("  %d lines, want %d\n", g_l.nlines, n);
  }
  return ok && g_l.nlines == n;
}

/* the text tier's lines of s at width, joined (to compare two pages) */
static char *text_tier(const char *s, int width) {
  html(s, width);
  CTUI_BUF b = {0};
  for (int i = 0; i < g_l.nlines; i++) {
    ctui_buf_add(&b, line(i), strlen(line(i)));
    ctui_buf_add(&b, "\n", 1);
  }
  ctui_buf_add(&b, "", 0);
  return b.s;
}

/* most of these pages' text on the white paper, so a background differs */
#define PAPER                                                                  \
  "<p>most of the text of the page is on its paper, which is white</p>"

/* n4: where frames are drawn, the page's vertical margins and padding,
 * backgrounds as panels, shadows raised, fieldsets as group boxes,
 * border colours -- and the text tier as it was */
static void test_n4(void) {
  const int F = CTUI_WM_MARKUP_LAYOUT_CHIPS | CTUI_WM_MARKUP_LAYOUT_FRAMES;
  const CTUI_WM_MARKUP_FRAME *f;
  /* margins */
  const char *tight = "<style>p{margin:0}</style><p>a</p><p>b</p>";
  html_as(tight, 20, F);
  CTUI_TEST_ASSERT(trimmed_are((const char *[]){"a", "b", NULL}),
                   "margin 0 between paragraphs: no blank line");
  html(tight, 20);
  CTUI_TEST_ASSERT(lines_are((const char *[]){"a", "", "b", NULL}),
                   "... the text tier keeps it");
  html_as("<p>a</p><p style='margin-top:48px'>b</p><p>c</p>", 20, F);
  CTUI_TEST_ASSERT(
      trimmed_are((const char *[]){"a", "", "", "b", "", "c", NULL}),
      "a wide margin two lines, none said one");
  html_as("<p>a</p><div style='margin-top:48px'></div><p>b</p>", 20, F);
  CTUI_TEST_ASSERT(trimmed_are((const char *[]){"a", "", "", "b", NULL}),
                   "an empty element's margin collapses through it");
  html_as("<p style='margin:0'>a</p><section style='padding-top:40px'><p "
          "style='margin:0'>b</p></section>",
          20, F);
  CTUI_TEST_ASSERT(trimmed_are((const char *[]){"a", "", "", "b", NULL}),
                   "padding with nothing drawn round it: space too");
  html_as("<style>p{margin:8px 0}</style><p>a</p><p>b</p>", 20, F);
  CTUI_TEST_ASSERT(trimmed_are((const char *[]){"a", "", "b", NULL}),
                   "a few px: a line");

  /* backgrounds */
  html_as(PAPER "<div style='background:#c0c0c0'><p>grey</p></div>", 80, F);
  f = g_l.nframes ? &g_l.frames[g_l.nframes - 1] : NULL;
  CTUI_TEST_ASSERT(f && f->fill == CTUI_WM_CSS_PANEL_FACE && f->sides == 0 &&
                       f->first == 2 && f->last == 2 &&
                       (f->flush & CTUI_WM_MARKUP_FLUSH_COLS) &&
                       (f->flush & CTUI_WM_MARKUP_FLUSH_TOP) &&
                       (f->flush & CTUI_WM_MARKUP_FLUSH_BOTTOM) &&
                       !strcmp(line(2), " grey"),
                   "a grey background: a panel in the face, flush, its text "
                   "a column in ('%s')",
                   line(2));
  html_as(PAPER "<div style='background:#ddf4ff;padding:8px 16px'><p>tip</p>"
                "</div>",
          80, F);
  f = g_l.nframes ? &g_l.frames[g_l.nframes - 1] : NULL;
  CTUI_TEST_ASSERT(f && f->fill == CTUI_WM_CSS_PANEL_CYAN && f->first == 2 &&
                       f->last == 4 && strstr(line(3), "tip"),
                   "a pale blue one: its tint, its padding a line each in it");
  html_as(PAPER "<div style='background:#ccc'><div style='background:#fff'>"
                "<p>w</p></div></div>",
          80, F);
  CTUI_TEST_ASSERT(g_l.nframes == 2 &&
                       g_l.frames[1].fill == CTUI_WM_CSS_PANEL_PAPER &&
                       g_l.frames[1].depth > g_l.frames[0].depth,
                   "the paper again inside a panel: drawn over it");
  html_as("<body style='background:#eee'><div style='background:#fff'>" PAPER
          "</div></body>",
          80, F);
  CTUI_TEST_ASSERT(g_l.nframes == 0,
                   "but not inside the body's own (the page's margins)");
  html_as(PAPER "<div style='border:1px solid;padding:0 8px'><div "
                "style='background:#c0c0c0'>x</div></div>",
          80, F);
  CTUI_TEST_ASSERT(frame_of(CTUI_WM_CSS_BORDER_SOLID, 1) &&
                       frame_of(CTUI_WM_CSS_BORDER_SOLID, 1)->fill ==
                           CTUI_WM_CSS_PANEL_FACE,
                   "a panel in a box keeps its background when copied out");
  html_as(PAPER "<p>a <span style='background:#fff3a0'>hi</span> b</p>", 80, F);
  CTUI_TEST_ASSERT(run_of(2, "hi")->bg == CTUI_WM_CSS_PANEL_YELLOW &&
                       run_of(2, "a")->bg == 0,
                   "an inline background on its run (%d)", run_of(2, "hi")->bg);
  html_as(PAPER "<table><tr><td bgcolor=#ffcccc>r</td><td>p</td></tr><tr><td>"
                "p</td><td>q</td></tr></table>",
          80, F);
  CTUI_TEST_ASSERT(frame_of(CTUI_WM_CSS_BORDER_INSET, 0) &&
                       frame_of(CTUI_WM_CSS_BORDER_INSET, 0)->fill ==
                           CTUI_WM_CSS_PANEL_RED &&
                       frame_of(CTUI_WM_CSS_BORDER_INSET, 1)->fill == 0,
                   "a cell's bgcolor: its sunken cell's fill");

  /* shadows, padding in the edge rows, border colours */
  html_as(PAPER "<div style='box-shadow:0 1px 3px #0004;padding:12px 16px'><p>"
                "card</p></div>",
          80, F);
  f = frame_of(CTUI_WM_CSS_BORDER_OUTSET, 0);
  CTUI_TEST_ASSERT(f && f->px == 2 && f->sides == 0xf && f->first == 2 &&
                       f->last == 4 && strstr(line(3), "card") &&
                       (f->flush & CTUI_WM_MARKUP_FLUSH_TOP) &&
                       (f->flush & CTUI_WM_MARKUP_FLUSH_BOTTOM),
                   "a shadow: raised all round, 12 px of padding the edge "
                   "rows' own");
  html_as(PAPER "<div style='border:1px solid;padding:48px 8px'><p>x</p></div>",
          80, F);
  f = frame_of(CTUI_WM_CSS_BORDER_SOLID, 0);
  CTUI_TEST_ASSERT(f && f->last - f->first == 4 && strstr(line(4), "x"),
                   "a wide padding: a line more each side");
  html_as(PAPER "<div style='border:2px solid #d00;padding:0 8px'><p>no</p>"
                "</div>",
          80, F);
  f = frame_of(CTUI_WM_CSS_BORDER_SOLID, 0);
  CTUI_TEST_ASSERT(f && f->ink == CTUI_WM_CSS_HUE_RED, "a red border: its ink");
  html("<div style='border:2px solid #d00;padding:0 8px'><p>no</p></div>", 20);
  CTUI_TEST_ASSERT(run_of(0, "┌")->role == CTUI_WM_MARKUP_RED &&
                       run_of(1, "│")->role == CTUI_WM_MARKUP_RED,
                   "the text tier's box drawing in red too");

  /* a fieldset: 95's group box, its legend in the top edge */
  const char *fs = PAPER "<fieldset><legend>Group</legend><p>x</p></fieldset>";
  html_as(fs, 40, F);
  f = frame_of(CTUI_WM_CSS_BORDER_GROOVE, 0);
  CTUI_TEST_ASSERT(f && f->px == 2 && f->sides == 0xf && f->gap == 2 &&
                       f->gap_cols == 7 && strstr(line(f->first), "Group") &&
                       !strstr(line(f->first + 1), "Group"),
                   "a fieldset: a groove, its legend over the top edge "
                   "('%s')",
                   f ? line(f->first) : "");
  html(fs, 40);
  CTUI_TEST_ASSERT(g_l.nframes == 0 && !strcmp(line(3), "Group") &&
                       !strcmp(line(5), "x"),
                   "... the text tier: the legend a line as before");

  /* none of it reaches the text tier */
  char *plain = text_tier(PAPER "<div><p>a</p><p>b</p></div><p>c</p>", 30);
  char *styled = text_tier(
      PAPER "<div style='background:#c0c0c0;box-shadow:0 2px 4px #000;"
            "margin:40px 0;padding:20px 0'><p style='margin:0'>a</p><p>b</p>"
            "</div><p>c</p>",
      30);
  CTUI_TEST_ASSERT(!strcmp(plain, styled),
                   "backgrounds, shadows, vertical sides: the text tier "
                   "unchanged");
  free(plain);
  free(styled);
}

/* pieces of GitHub that read wrong: a hidden ::before's text (a label's
 * bold width kept) */
static void test_github_bits(void) {
  html("<style>[data-c]::before{content:attr(data-c);display:block;"
       "height:0;visibility:hidden}</style><p><span data-c=Issues>Issues"
       "</span></p>",
       30);
  CTUI_TEST_ASSERT(!strcmp(line(0), "Issues"),
                   "a hidden ::before shows nothing ('%s')", line(0));
  html("<p><button>Go</button></p>", 30);
  CTUI_TEST_ASSERT(!strcmp(line(0), "[ Go ]"), "a button still: '%s'", line(0));
}

/* <iframe>s: where frames are drawn a box their size (300 x 150 px
 * unsaid), the framed page's address the box's picture; as their link
 * lines in the text tier and once told so (an empty one); <embed>s and
 * <object>s link lines only */
static void test_iframes(void) {
  const int F = CTUI_WM_MARKUP_LAYOUT_CHIPS | CTUI_WM_MARKUP_LAYOUT_FRAMES;
  const char *page =
      "<p>above</p><iframe src=\"gb.html\" title=Guestbook width=160 "
      "height=48></iframe><p>between</p><iframe src=\"https://x.test/e\">"
      "</iframe><embed src=\"a.swf\"><p>below</p>";
  CTUI_WM_MARKUP *m = ctui_wm_markup_html(page, strlen(page));
  const CTUI_WM_MARKUP_IMAGE *im;
  int n = ctui_wm_markup_images(m, &im);
  CTUI_TEST_ASSERT(n == 2 && !strcmp(im[0].src, "gb.html") && im[0].w == 160 &&
                       im[0].h == 48 &&
                       im[0].iframe == CTUI_WM_MARKUP_IFRAME_BOX &&
                       im[1].w == 300 && im[1].h == 150,
                   "two iframes as boxes, the second 300 x 150 (%d)", n);
  ctui_wm_markup_layout_as(m, 30, 0, &g_l);
  CTUI_TEST_ASSERT(g_l.nframes == 0 &&
                       !strcmp(line(2), "[embedded: Guestbook]"),
                   "the text tier: link lines ('%s')", line(2));
  ctui_wm_markup_layout_as(m, 30, F, &g_l);
  const CTUI_WM_MARKUP_FRAME *f = frame_of(CTUI_WM_MARKUP_FRAME_IMAGE, 0);
  const CTUI_WM_MARKUP_FRAME *g = frame_of(CTUI_WM_MARKUP_FRAME_IMAGE, 1);
  CTUI_TEST_ASSERT(f && f->img == 0 && f->cols == 20 &&
                       f->last - f->first + 1 == 3 && g && g->img == 1 &&
                       g->cols == 30 && g->last - g->first + 1 == 9,
                   "boxes: 20 x 3 cells, a wide one cut to the column keeps "
                   "its 9 rows");
  ctui_wm_markup_iframe_text(m, 1);
  ctui_wm_markup_iframe_text(m, 5); /* none such: nothing */
  ctui_wm_markup_layout_as(m, 30, F, &g_l);
  int lines = 0;
  for (int i = 0; i < g_l.nlines; i++) {
    lines += !strncmp(line(i), "[embedded: x.test]", 18);
  }
  CTUI_TEST_ASSERT(frame_of(CTUI_WM_MARKUP_FRAME_IMAGE, 0) &&
                       !frame_of(CTUI_WM_MARKUP_FRAME_IMAGE, 1) && lines == 1,
                   "one told to: its link line, the other still a box");
  ctui_wm_markup_free(m);
}

/* a list's items as a flex row's (GitHub's pinned cards: <ol
 * class=d-flex><li class=col-6><div class=Box>): an item's width counts
 * once, as the row's -- not again inside it for the box it holds */
static void test_list_items_in_a_row(void) {
  html("<ol style=\"display:flex;flex-wrap:wrap;list-style:none\">"
       "<li style=\"width:50%\"><div style=\"border:1px solid\">"
       "<p>The official source code repository for the calibre ebook "
       "manager</p></div></li><li style=\"width:50%\"><p>second</p></li>"
       "</ol>",
       80);
  int half = 0, second = 0;
  for (int i = 0; i < g_l.nlines; i++) {
    /* 36 columns: more than a quarter of 80 holds */
    half |= strstr(line(i), "The official source code repository") != NULL;
    second |= strstr(line(i), "second") != NULL;
  }
  CTUI_TEST_ASSERT(half && second,
                   "the card's text takes its half, not a quarter: '%s'",
                   line(0));
}

/* pictures at their own size in the screen's cells (set_cell()): a 320
 * x 160 px one is 40 x 10 cells of 8 x 16, 32 x 8 of 10 x 21; a
 * percentage stays the column's share; the CSS's own cells unchanged */
static void test_cell_size(void) {
  const int F = CTUI_WM_MARKUP_LAYOUT_CHIPS | CTUI_WM_MARKUP_LAYOUT_FRAMES;
  const char *page = "<p><img src=a.png width=320 height=160 alt=a></p>"
                     "<p><img src=b.png width=50% height=32 alt=b></p>"
                     "<div style=\"width:160px;border:1px solid\">box</div>";
  int at8[3][2] = {{0}}, at10[3][2] = {{0}};
  for (int k = 0; k < 2; k++) {
    ctui_wm_markup_set_cell(k ? 10 : 8, k ? 21 : 16);
    html_as(page, 60, F);
    int (*at)[2] = k ? at10 : at8;
    for (int i = 0; i < 3; i++) {
      const CTUI_WM_MARKUP_FRAME *f =
          i < 2 ? frame_of(CTUI_WM_MARKUP_FRAME_IMAGE, i)
                : frame_of(CTUI_WM_CSS_BORDER_SOLID, 0);
      at[i][0] = f ? f->cols : -1;
      at[i][1] = f ? f->last - f->first + 1 : -1;
    }
  }
  ctui_wm_markup_set_cell(0, 0);
  CTUI_TEST_ASSERT(at8[0][0] == 40 && at8[0][1] == 10 && at10[0][0] == 32 &&
                       at10[0][1] == 8,
                   "320 x 160 px: %d x %d cells of 8 x 16, %d x %d of 10 x 21",
                   at8[0][0], at8[0][1], at10[0][0], at10[0][1]);
  CTUI_TEST_ASSERT(at8[1][0] == 30 && at10[1][0] == 30 && at8[1][1] == 2,
                   "50%%: half the column either way (%d, %d)", at8[1][0],
                   at10[1][0]);
  CTUI_TEST_ASSERT(at8[2][0] > 0 && at8[2][0] == at10[2][0],
                   "a CSS box keeps its cells (%d, %d)", at8[2][0], at10[2][0]);
}

/* a box bordered on one side (a note's bar): that side's edge through
 * its column, the other flush (its background to the outer side) */
static void test_one_side(void) {
  const int F = CTUI_WM_MARKUP_LAYOUT_CHIPS | CTUI_WM_MARKUP_LAYOUT_FRAMES;
  html_as("<div style=\"border-left:4px solid #888\">a<br>b</div>", 30, F);
  const CTUI_WM_MARKUP_FRAME *f = frame_of(CTUI_WM_CSS_BORDER_SOLID, 0);
  CTUI_TEST_ASSERT(
      f && (f->flush & CTUI_WM_MARKUP_FLUSH_RIGHT) &&
          !(f->flush & (CTUI_WM_MARKUP_FLUSH_LEFT | CTUI_WM_MARKUP_FLUSH_COLS)),
      "bordered left: flush right alone (%d)", f ? f->flush : -1);
  html_as("<div style=\"border-right:4px solid #888\">a<br>b</div>", 30, F);
  f = frame_of(CTUI_WM_CSS_BORDER_SOLID, 0);
  CTUI_TEST_ASSERT(f && (f->flush & CTUI_WM_MARKUP_FLUSH_LEFT) &&
                       !(f->flush & CTUI_WM_MARKUP_FLUSH_RIGHT),
                   "bordered right: flush left alone");
}

/* n5: a page's pictures where frames are drawn -- boxes of cells their
 * size (8 x 16 px a cell), inline a line high, on lines of their own
 * taller; their alt text in a box while the size isn't known; spacers
 * gone; the sizes the page says (attributes, CSS) and their own, told
 * later -- and the text tier's "[alt]" as it was */
static void test_n5(void) {
  const int F = CTUI_WM_MARKUP_LAYOUT_CHIPS | CTUI_WM_MARKUP_LAYOUT_FRAMES;
  const char *page =
      "<p>an <img src=dot.png width=16 height=16 alt=dot> icon</p>"
      "<p>a photo <img src=\"a.jpg?x=1&amp;y=2\" alt=\"a cat\"> here</p>"
      "<p>sized <img src=b.png width=80 height=48 alt=box> and a spacer"
      "<img src=s.gif width=1 height=1> end</p>"
      "<p><img src=c.png style=\"width:160px;height:32px\" alt=css>"
      "<img src=d.png width=50% alt=half></p>";
  CTUI_WM_MARKUP *m = ctui_wm_markup_html(page, strlen(page));
  const CTUI_WM_MARKUP_IMAGE *im;
  int n = ctui_wm_markup_images(m, &im);
  CTUI_TEST_ASSERT(n == 6 && !strcmp(im[0].src, "dot.png") && im[0].w == 16 &&
                       im[0].h == 16 && !strcmp(im[1].src, "a.jpg?x=1&y=2") &&
                       !im[1].w && !im[1].h && im[2].w == 80 && im[2].h == 48 &&
                       im[4].w == 160 && im[4].h == 32 && im[5].pct &&
                       im[5].w == 50,
                   "the pictures: src (entities decoded), the sizes the page "
                   "says (%d)",
                   n);
  ctui_wm_markup_layout_as(m, 40, 0, &g_l);
  CTUI_TEST_ASSERT(
      g_l.nframes == 0 && !strcmp(line(0), "an [dot] icon") &&
          !strcmp(line(1), "") && !strcmp(line(2), "a photo [a cat] here"),
      "the text tier: alt text, no frames ('%s' '%s')", line(0), line(2));
  ctui_wm_markup_layout_as(m, 40, F, &g_l);
  const CTUI_WM_MARKUP_FRAME *f = frame_of(CTUI_WM_MARKUP_FRAME_IMAGE, 0);
  CTUI_TEST_ASSERT(f && f->img == 0 && f->first == 0 && f->last == 0 &&
                       f->col == 3 && f->cols == 2 &&
                       !strcmp(line(0), "an    icon"),
                   "a 16 px icon: 2 cells in its line ('%s')", line(0));
  f = frame_of(CTUI_WM_MARKUP_FRAME_IMAGE, 1);
  CTUI_TEST_ASSERT(f && f->img == 1 && f->first == f->last && f->col == 8 &&
                       f->cols == 3 + 5 + 1 &&
                       strstr(line(f->first), "a photo    a cat  here"),
                   "unknown size: its alt text in a line's box after the "
                   "icon's room ('%s')",
                   f ? line(f->first) : "");
  f = frame_of(CTUI_WM_MARKUP_FRAME_IMAGE, 2);
  int li = f ? f->first : 0;
  CTUI_TEST_ASSERT(
      f && f->img == 2 && f->cols == 10 && f->last == f->first + 2 &&
          f->col == 6 && !strncmp(line(li), "         box    ", 16) &&
          !strcmp(line(li + 2), "sized            and a spacer end"),
      "80 x 48 px: 10 x 3 cells in the line, risen over it, the "
      "alt text in its first row, the spacer gone ('%s' / '%s')",
      line(li), line(li + 2));
  f = frame_of(CTUI_WM_MARKUP_FRAME_IMAGE, 3);
  const CTUI_WM_MARKUP_FRAME *g = frame_of(CTUI_WM_MARKUP_FRAME_IMAGE, 4);
  CTUI_TEST_ASSERT(f && f->cols == 20 && f->last == f->first + 1 && g &&
                       g->img == 5 && g->cols == 3 + 4 + 1,
                   "CSS's width and height: 20 x 2; a width in %% without a "
                   "size: its alt text (%d %d)",
                   f ? f->cols : -1, g ? g->cols : -1);
  /* their own sizes come: the photo 320 x 160, the half one 100 x 100 */
  ctui_wm_markup_image_size(m, 1, 320, 160);
  ctui_wm_markup_image_size(m, 5, 100, 100);
  ctui_wm_markup_image_size(m, 3, 0, 0);
  ctui_wm_markup_layout_as(m, 30, F, &g_l);
  f = frame_of(CTUI_WM_MARKUP_FRAME_IMAGE, 1);
  g = frame_of(CTUI_WM_MARKUP_FRAME_IMAGE, 4);
  CTUI_TEST_ASSERT(f && f->img == 1 && f->cols == 30 &&
                       f->last - f->first + 1 == 7 && g && g->img == 5 &&
                       g->cols == 15 && g->last - g->first + 1 == 8 &&
                       im[3].failed,
                   "told their sizes: 320 x 160 px fitted into 30 columns "
                   "(%d x %d), 50%% of 30 at its aspect (%d x %d)",
                   f ? f->cols : -1, f ? f->last - f->first + 1 : -1,
                   g ? g->cols : -1, g ? g->last - g->first + 1 : -1);
  /* in a table's cell and a list: frames carried along with their img */
  ctui_wm_markup_free(m);
  const char *nested = "<ul><li>x <img src=i.png width=24 height=24></li></ul>"
                       "<table><tr><td>a</td><td><img src=t.png width=40 "
                       "height=32></td></tr></table>";
  m = ctui_wm_markup_html(nested, strlen(nested));
  ctui_wm_markup_layout_as(m, 40, F, &g_l);
  f = frame_of(CTUI_WM_MARKUP_FRAME_IMAGE, 0);
  g = frame_of(CTUI_WM_MARKUP_FRAME_IMAGE, 1);
  CTUI_TEST_ASSERT(f && f->img == 0 && f->cols == 2 && f->first == f->last &&
                       g && g->img == 1 && g->cols == 5 &&
                       g->last == g->first + 1 && g->col > f->col,
                   "a 24 px icon a line high in an item; a picture in a "
                   "cell, moved with it (col %d, %d)",
                   f ? f->col : -1, g ? g->col : -1);
  ctui_wm_markup_free(m);
}

static int source(const char *s, int lang, int width, int flags) {
  CTUI_WM_MARKUP *m = ctui_wm_markup_source(s, strlen(s), lang);
  static CTUI_WM_MARKUP *last;
  ctui_wm_markup_free(last);
  last = m;
  ctui_wm_markup_layout_as(m, width, flags, &g_l);
  return g_l.nlines;
}

/* View > Document Source: the parsers' reading in Firefox's colours */
static void test_source(void) {
  int n = source("<!DOCTYPE html>\r\n<!-- hi -->\n"
                 "<p class=\"a\" id=xy>a &amp; b</p>\n<style>\n"
                 ".a, #b { color: #f00 !important; margin: 0 2px }\n"
                 "@media screen { p { left: auto } } /* n */\n"
                 "</style>\n\n\tend <b>\n",
                 CTUI_WM_MARKUP_SOURCE_HTML, 80, CTUI_WM_MARKUP_LAYOUT_FRAMES);
  const char *want[] = {"<!DOCTYPE html>",
                        "<!-- hi -->",
                        "<p class=\"a\" id=xy>a &amp; b</p>",
                        "<style>",
                        ".a, #b { color: #f00 !important; margin: 0 2px }",
                        "@media screen { p { left: auto } } /* n */",
                        "</style>",
                        "",
                        "        end <b>"};
  int ok = n == 9;
  for (int i = 0; i < n && i < 9; i++) {
    if (strcmp(line(i), want[i])) {
      ok = 0;
      printf("  line %d: '%s', want '%s'\n", i, line(i), want[i]);
    }
  }
  CTUI_TEST_ASSERT(ok && g_l.nframes == 0 &&
                       run_of(2, "a ")->role == CTUI_WM_MARKUP_TEXT,
                   "a source's lines as they are, as text, no field (%d "
                   "lines, %d frames)",
                   n, g_l.nframes);
  struct {
    int line;
    const char *s;
    int hue;
  } h[] = {
      {0, "<!DOCTYPE html>", CTUI_WM_CSS_HUE_DIM},
      {1, "<!-- hi -->", CTUI_WM_CSS_HUE_GREEN},
      {2, "<p", CTUI_WM_CSS_HUE_MAGENTA},
      {2, "class", CTUI_WM_CSS_HUE_YELLOW},
      {2, "\"a\"", CTUI_WM_CSS_HUE_BLUE},
      {2, "xy", CTUI_WM_CSS_HUE_BLUE},
      {2, "a ", 0},
      {2, "&amp;", CTUI_WM_CSS_HUE_RED},
      {2, "</p>", CTUI_WM_CSS_HUE_MAGENTA},
      {3, "<style>", CTUI_WM_CSS_HUE_MAGENTA},
      {4, ".a", CTUI_WM_CSS_HUE_MAGENTA},
      {4, "#b", CTUI_WM_CSS_HUE_MAGENTA},
      {4, "color", CTUI_WM_CSS_HUE_YELLOW},
      {4, "#f00", CTUI_WM_CSS_HUE_CYAN},
      {4, "!important", CTUI_WM_CSS_HUE_RED},
      {4, "margin", CTUI_WM_CSS_HUE_YELLOW},
      {4, "2px", CTUI_WM_CSS_HUE_CYAN},
      {5, "@media", CTUI_WM_CSS_HUE_RED},
      {5, "screen", 0},
      {5, "p", CTUI_WM_CSS_HUE_MAGENTA},
      {5, "left", CTUI_WM_CSS_HUE_YELLOW},
      {5, "auto", CTUI_WM_CSS_HUE_BLUE},
      {5, "/* n */", CTUI_WM_CSS_HUE_GREEN},
      {6, "</style>", CTUI_WM_CSS_HUE_MAGENTA},
      {8, "end", 0},
      {8, "<b>", CTUI_WM_CSS_HUE_MAGENTA},
  };
  ok = 1;
  for (size_t i = 0; i < sizeof h / sizeof *h; i++) {
    const CTUI_WM_MARKUP_RUN *r = run_of(h[i].line, h[i].s);
    if (r->hue != h[i].hue) {
      ok = 0;
      printf("  line %d '%s': hue %d (%u bytes), want %d\n", h[i].line, h[i].s,
             r->hue, r->len, h[i].hue);
    }
  }
  CTUI_TEST_ASSERT(ok, "tags, attributes, entities, comments, CSS coloured");

  /* "a < b" and a tag never closed are text, as the page reads them */
  source("<p>a < b</p><a href='x", CTUI_WM_MARKUP_SOURCE_HTML, 80, 0);
  CTUI_TEST_ASSERT(run_of(0, "a < b")->hue == 0 &&
                       run_of(0, "<a href='x")->hue == 0,
                   "text the DOM reads as text stays plain");
  source("a{b:c}", CTUI_WM_MARKUP_SOURCE_CSS, 80, 0);
  CTUI_TEST_ASSERT(run_of(0, "a")->hue == CTUI_WM_CSS_HUE_MAGENTA &&
                       run_of(0, "b")->hue == CTUI_WM_CSS_HUE_YELLOW &&
                       run_of(0, "c")->hue == CTUI_WM_CSS_HUE_BLUE,
                   "a stylesheet on its own");
  n = source("<a href=one title=two>", CTUI_WM_MARKUP_SOURCE_HTML, 10, 0);
  ok = n == 3 && !strcmp(line(0), "<a ") && !strcmp(line(1), "href=one ") &&
       !strcmp(line(2), "title=two>");
  CTUI_TEST_ASSERT(ok, "wrapped at blanks (%d lines, the last '%s')", n,
                   line(n - 1));
  n = source("<a href=one title=two>", CTUI_WM_MARKUP_SOURCE_HTML, 11, 0);
  ok = n == 2 && !strcmp(line(0), "<a href=one") &&
       !strcmp(line(1), "title=two>");
  CTUI_TEST_ASSERT(ok,
                   "a blank past the line's end dropped (%d lines, the "
                   "last '%s')",
                   n, line(n - 1));
  n = source("> not a quote\n-- \nx", CTUI_WM_MARKUP_SOURCE_PLAIN, 80, 0);
  CTUI_TEST_ASSERT(n == 3 && !strcmp(line(0), "> not a quote") &&
                       run_of(2, "x")->role == CTUI_WM_MARKUP_TEXT,
                   "plain: the lines as they are (%d)", n);
}

/* links' title= (n1's leftover: the status panel says it) */
static void test_link_titles(void) {
  html("<p><a href=/a title=\"Go  to\n &amp;a\">A</a> "
       "<a href=/b>B</a> <a href=/c title=\"  \">C</a></p>",
       40);
  CTUI_TEST_ASSERT(g_l.nlinks == 3 && g_l.link_titles, "three links");
  if (g_l.nlinks != 3 || !g_l.link_titles) {
    return;
  }
  CTUI_TEST_ASSERT(g_l.link_titles[0] &&
                       !strcmp(g_l.link_titles[0], "Go to &a") &&
                       !g_l.link_titles[1] && !g_l.link_titles[2],
                   "HTML: entities decoded, blanks folded, none / blank "
                   "none");
  md("[x](/x \"The X\") [y](/y) <a href=/z title=zed>z</a>", 40);
  CTUI_TEST_ASSERT(g_l.nlinks == 3 && g_l.link_titles && g_l.link_titles[0] &&
                       !strcmp(g_l.link_titles[0], "The X") &&
                       !g_l.link_titles[1] && g_l.link_titles[2] &&
                       !strcmp(g_l.link_titles[2], "zed"),
                   "markdown: an inline link's title, an <a>'s");
  CTUI_WM_MARKUP_VIEW v = {0};
  const char *s = "[x](/x 'T')";
  ctui_wm_markup_view_set(&v, ctui_wm_markup_md(s, strlen(s)));
  ctui_wm_markup_layout(v.doc, 20, &v.lines);
  CTUI_TEST_ASSERT(ctui_wm_markup_view_link_title(&v, 0) &&
                       !strcmp(ctui_wm_markup_view_link_title(&v, 0), "T") &&
                       !ctui_wm_markup_view_link_title(&v, 1) &&
                       !ctui_wm_markup_view_link_title(&v, -1),
                   "the view's: a link's title, none out of range");
  ctui_wm_markup_view_free(&v);
}

/* the source's links (href= / src=, url(), @import) and the colours of
 * a style= value and a <script> */
static void test_source_links(void) {
  int n = source("<link href=\"a.css?x=1&amp;y=2\"><img src='p.png'>\n"
                 "<style>@import \"b.css\"; p { background: url( bg.png ) }"
                 "</style>\n"
                 "<body style=\"color: red; margin:0\"><a href=/x>x</a>\n"
                 "<script>var re = /a\\/b[/]c/g, n = 4 / 2; // c\n"
                 "return \"s\\\"q\" + `t` + 0x1F</script>\n"
                 "<script type=text/template>var no</script>\n"
                 "<a href=\"\">empty</a>",
                 CTUI_WM_MARKUP_SOURCE_HTML, 120, 0);
  const char *want[] = {"a.css?x=1&y=2", "p.png", "b.css", "bg.png", "/x"};
  int ok = g_l.nlinks == 5 && n == 7;
  for (int i = 0; ok && i < 5; i++) {
    ok = !strcmp(g_l.links[i], want[i]);
    if (!ok) {
      printf("  link %d: '%s', want '%s'\n", i, g_l.links[i], want[i]);
    }
  }
  CTUI_TEST_ASSERT(ok,
                   "links: href= (entities decoded), src=, @import, url() "
                   "(blanks dropped), an empty href none (%d links)",
                   g_l.nlinks);
  const CTUI_WM_MARKUP_RUN *a = run_of(0, "a.css"), *q = run_of(0, "href");
  CTUI_TEST_ASSERT(a->link == 0 && a->attr == CTUI_ATTR_UNDERLINE &&
                       a->hue == CTUI_WM_CSS_HUE_BLUE && q->link == -1 &&
                       run_of(1, "bg.png")->link == 3 &&
                       run_of(1, "url(")->link == -1 && g_l.link_line[0] == 0 &&
                       g_l.link_line[4] == 2,
                   "the value inside its quotes underlined in its colour, "
                   "on its line");
  CTUI_TEST_ASSERT(run_of(2, "color")->hue == CTUI_WM_CSS_HUE_YELLOW &&
                       run_of(2, "0")->hue == CTUI_WM_CSS_HUE_CYAN,
                   "a style= value as declarations");
  CTUI_TEST_ASSERT(run_of(3, "var")->hue == CTUI_WM_CSS_HUE_MAGENTA &&
                       run_of(3, "/a\\/b[/]c/g")->hue == CTUI_WM_CSS_HUE_BLUE &&
                       run_of(3, "4")->hue == CTUI_WM_CSS_HUE_CYAN &&
                       run_of(3, " / ")->hue == 0 &&
                       run_of(3, "// c")->hue == CTUI_WM_CSS_HUE_GREEN &&
                       run_of(4, "return")->hue == CTUI_WM_CSS_HUE_MAGENTA &&
                       run_of(4, "\"s\\\"q\"")->hue == CTUI_WM_CSS_HUE_BLUE &&
                       run_of(4, "`t`")->hue == CTUI_WM_CSS_HUE_BLUE &&
                       run_of(4, "0x1F")->hue == CTUI_WM_CSS_HUE_CYAN,
                   "a script: keywords, a regular expression (a '/' in a "
                   "class, escaped), division, a comment, strings, numbers");
  CTUI_TEST_ASSERT(run_of(5, "var no")->hue == 0,
                   "a template script's text left plain");
  source("p { background: url(\"i.png\") }", CTUI_WM_MARKUP_SOURCE_CSS, 80, 0);
  CTUI_TEST_ASSERT(g_l.nlinks == 1 && !strcmp(g_l.links[0], "i.png") &&
                       run_of(0, "i.png")->link == 0,
                   "a stylesheet's url(\"...\") a link");
  source("<a href=x>", CTUI_WM_MARKUP_SOURCE_PLAIN, 80, 0);
  CTUI_TEST_ASSERT(g_l.nlinks == 0, "plain text: no links");
}

/* markdown's pictures: ![alt](src), a badge in a link, inline <img> */
static void test_md_pictures(void) {
  const int F = CTUI_WM_MARKUP_LAYOUT_CHIPS | CTUI_WM_MARKUP_LAYOUT_FRAMES;
  const char *s = "a ![dot *x*](d.png \"t\") b\n\n"
                  "[![CI](ci.svg)](https://ci) and ![](e.png)\n\n"
                  "<img src=\"w.png\" width=\"16\" height=16 alt=w> end\n";
  CTUI_WM_MARKUP *m = ctui_wm_markup_md(s, strlen(s));
  const CTUI_WM_MARKUP_IMAGE *im;
  int n = ctui_wm_markup_images(m, &im);
  CTUI_TEST_ASSERT(
      n == 4 && !strcmp(im[0].src, "d.png") && !strcmp(im[1].src, "ci.svg") &&
          !strcmp(im[2].src, "e.png") && !strcmp(im[3].src, "w.png") &&
          im[3].w == 16 && im[3].h == 16 && !im[0].w,
      "the pictures: inline, in a link, without alt, <img>'s "
      "with its size (%d)",
      n);
  ctui_wm_markup_layout_as(m, 40, 0, &g_l);
  CTUI_TEST_ASSERT(
      g_l.nframes == 0 && !strcmp(line(0), "a [dot x] b") &&
          !strcmp(line(2), "[CI] and [image]") && !strcmp(line(4), "[w] end"),
      "the text tier: alt text as before ('%s' '%s')", line(0), line(2));
  ctui_wm_markup_layout_as(m, 40, F, &g_l);
  const CTUI_WM_MARKUP_FRAME *f = frame_of(CTUI_WM_MARKUP_FRAME_IMAGE, 0);
  const CTUI_WM_MARKUP_FRAME *ci = frame_of(CTUI_WM_MARKUP_FRAME_IMAGE, 1);
  const CTUI_WM_MARKUP_FRAME *w = frame_of(CTUI_WM_MARKUP_FRAME_IMAGE, 3);
  CTUI_TEST_ASSERT(f && f->img == 0 && ci && ci->img == 1 && w && w->img == 3 &&
                       w->cols == 2 && g_l.nframes >= 4,
                   "where frames are drawn: a box each (%d frames)",
                   g_l.nframes);
  CTUI_TEST_ASSERT(ci && run_of(ci->first, "CI")->link == 0,
                   "a badge in a link keeps its link");
  ctui_wm_markup_free(m);
}

/* pictures 2-3 lines high in the line (88x31 buttons): the bottom row on
 * the text's line, the rows above risen over it */
static void test_tall_inline(void) {
  const int F = CTUI_WM_MARKUP_LAYOUT_CHIPS | CTUI_WM_MARKUP_LAYOUT_FRAMES;
  html_as("<p>before</p><p>made with <img src=a.gif width=88 height=31 "
          "alt=vi> and <a href=/n><img src=b.gif width=40 height=40></a> "
          "<span style=\"border:1px solid\">tag</span> end</p>"
          "<p>after</p>",
          60, F);
  /* by first line: the taller one first */
  const CTUI_WM_MARKUP_FRAME *b = frame_of(CTUI_WM_MARKUP_FRAME_IMAGE, 0);
  const CTUI_WM_MARKUP_FRAME *a = frame_of(CTUI_WM_MARKUP_FRAME_IMAGE, 1);
  int base = a ? a->last : 0;
  CTUI_TEST_ASSERT(a && b && a->img == 0 && b->img == 1 && a->cols == 11 &&
                       a->last - a->first == 1 && b->cols == 5 &&
                       b->last - b->first == 2 && a->last == b->last &&
                       a->col == 10 && b->col > a->col,
                   "88x31: 11 x 2 cells, 40x40: 5 x 3, bottoms on one line "
                   "(a %d-%d col %d, b %d-%d)",
                   a ? a->first : -1, a ? a->last : -1, a ? a->col : -1,
                   b ? b->first : -1, b ? b->last : -1);
  CTUI_TEST_ASSERT(
      !strcmp(line(0), "before") && !strcmp(line(1), "") &&
          !strncmp(line(base), "made with ", 10) &&
          strstr(line(base), " and ") && strstr(line(base), "end") &&
          !strcmp(line(base + 1), "") && !strcmp(line(base + 2), "after"),
      "the text on the bottom line ('%s'), the paragraphs "
      "round it as they were",
      line(base));
  CTUI_TEST_ASSERT(
      b && !strncmp(line(b->first), "                          ", 26) &&
          strstr(line(b->first), "im"),
      "the rows above: blank up to the picture ('%s')",
      b ? line(b->first) : "");
  CTUI_TEST_ASSERT(a && !strncmp(line(a->first), "             vi", 15),
                   "and the alt text in a picture's first row ('%s')",
                   a ? line(a->first) : "");
  CTUI_TEST_ASSERT((run_of(base, "tag")->ctl & CTUI_WM_MARKUP_CTL_KIND) ==
                       CTUI_WM_MARKUP_CTL_CHIP,
                   "a chip on the line stays a chip");
  CTUI_TEST_ASSERT(b && run_of(b->first, "im")->link == 0 &&
                       g_l.link_line[0] == b->first,
                   "a linked picture's rows are the link's, from its top");
  for (int i = 0; i + 1 < g_l.nlines; i++) {
    if (g_l.lines[i].run + g_l.lines[i].nrun != g_l.lines[i + 1].run) {
      CTUI_TEST_ASSERT(0, "line %d's runs don't follow on", i);
    }
  }
  /* the rows above, padded with a run of blanks, when the runs array is
   * full right then (64, 128, ...): it used to grow only for a line
   * without runs, and wrote one run past the end (under SAN=1) */
  int follow = 1;
  for (int k = 0; k < 150 && follow; k++) {
    CTUI_BUF page = {0};
    ctui_buf_printf(&page, "<p>");
    for (int i = 0; i < k; i++) {
      ctui_buf_printf(&page, i % 2 ? "<b>w</b> " : "<i>w</i> ");
    }
    ctui_buf_printf(&page, "made with <img src=a.gif width=88 height=31> "
                           "end</p>");
    html_as(page.s, 60, F);
    free(page.s);
    for (int i = 0; i + 1 < g_l.nlines; i++) {
      follow &= g_l.lines[i].run + g_l.lines[i].nrun == g_l.lines[i + 1].run;
    }
  }
  CTUI_TEST_ASSERT(follow, "an 88x31 after 0-149 runs: the runs follow on");
  html_as("<p>x <img src=a.gif width=88 height=31> y</p>", 60, 0);
  CTUI_TEST_ASSERT(g_l.nlines == 1 && !strcmp(line(0), "x [image] y"),
                   "the text tier: alt text as before");
  html_as("<p>x <img src=a.gif width=88 height=80> y</p>", 60, F);
  a = frame_of(CTUI_WM_MARKUP_FRAME_IMAGE, 0);
  CTUI_TEST_ASSERT(a && a->first == 1 && a->last == 5 && !strcmp(line(0), "x"),
                   "5 lines high: on lines of its own as before");
  html_as("<p>a long line of words <img src=a.gif width=88 height=31> y</p>",
          24, F);
  a = frame_of(CTUI_WM_MARKUP_FRAME_IMAGE, 0);
  CTUI_TEST_ASSERT(a && a->col == 0 && a->last - a->first == 1 &&
                       !strncmp(line(a->last), "            y", 13),
                   "one that doesn't fit after the text: on the next line, "
                   "the text after it beside it ('%s')",
                   a ? line(a->last) : "");
}

/* the row of a 20 x 3 view's draw, as text */
static const char *drawn_row(CTUI_COMPOSITOR *comp, int r) {
  static char buf[64];
  for (int c = 0; c < 20; c++) {
    unsigned ch = comp->cells[r * 20 + c].ch;
    buf[c] = ch >= 32 && ch < 127 ? (char)ch : '?';
  }
  buf[20] = '\0';
  return buf;
}

/* <blink> and <marquee>: what moves by the view's clock */
static void test_blink_marquee(void) {
  html("<p>a <blink>b</blink> <span style='text-decoration:blink'>c</span>"
       "</p><marquee>scrolling by</marquee>"
       "<marquee direction=right>r</marquee>"
       "<marquee behavior=alternate>alt</marquee>",
       10);
  CTUI_TEST_ASSERT((run_of(0, "b")->attr & CTUI_WM_MARKUP_ATTR_BLINK) &&
                       (run_of(0, "c")->attr & CTUI_WM_MARKUP_ATTR_BLINK) &&
                       !(run_of(0, "a")->attr & CTUI_WM_MARKUP_ATTR_BLINK),
                   "<blink> and text-decoration: blink set the bit");
  CTUI_TEST_ASSERT(!strcmp(line(2), "scrolling by") &&
                       g_l.lines[2].marquee == CTUI_WM_MARKUP_MARQUEE_LEFT &&
                       g_l.lines[2].mq_col == 0 && g_l.lines[2].mq_w == 10 &&
                       g_l.lines[2].mq_len == 12 &&
                       g_l.lines[4].marquee == CTUI_WM_MARKUP_MARQUEE_RIGHT &&
                       g_l.lines[6].marquee ==
                           CTUI_WM_MARKUP_MARQUEE_ALTERNATE &&
                       !g_l.lines[0].marquee,
                   "a marquee's text on one line, wider than the width, "
                   "its window the width ('%s')",
                   line(2));
  html("<div style='border: 1px solid'><marquee>in a box</marquee></div>", 20);
  CTUI_TEST_ASSERT(g_l.nlines == 3 && g_l.lines[1].marquee &&
                       g_l.lines[1].mq_col == 2 && g_l.lines[1].mq_len == 8 &&
                       g_l.lines[1].mq_w == 16,
                   "in a box: its window inside the edges (col %d, w %d)",
                   g_l.lines[1].mq_col, g_l.lines[1].mq_w);
  /* drawn: 20 x 3 */
  CTUI_COMPOSITOR *comp = ctui_compositor_create(3, 20);
  CTUI_WM_MARKUP_VIEW v = {0};
  CTUI_WIDGET w =
      ctui_widget_make(0, 0, 20, 3, &v, ctui_wm_markup_view_render, NULL);
  ctui_widget_init(&w, comp);
  const char *page = "<p>x <blink>on</blink></p><marquee>go</marquee>";
  ctui_wm_markup_view_set(&v, ctui_wm_markup_html(page, strlen(page)));
  ctui_compositor_clear(comp);
  ctui_wm_markup_view_render(&w, comp);
  CTUI_TEST_ASSERT(!strncmp(drawn_row(comp, 0), "x on", 4) &&
                       !strncmp(drawn_row(comp, 2), "go", 2) && !v.moving,
                   "no clock: blink shown, the marquee still ('%s')",
                   drawn_row(comp, 2));
  v.clock_ms = 1000; /* blink on; the marquee 8 steps in: at column 12 */
  ctui_compositor_clear(comp);
  ctui_wm_markup_view_render(&w, comp);
  CTUI_TEST_ASSERT(!strncmp(drawn_row(comp, 0), "x on", 4) &&
                       !strcmp(drawn_row(comp, 2), "            go      ") &&
                       v.moving,
                   "1 s: blink on, the marquee 8 columns in from the right "
                   "('%s')",
                   drawn_row(comp, 2));
  v.clock_ms = 1625; /* blink off (1.5-2 s); 13 steps: column 7 */
  ctui_compositor_clear(comp);
  ctui_wm_markup_view_render(&w, comp);
  CTUI_TEST_ASSERT(!strncmp(drawn_row(comp, 0), "x   ", 4),
                   "the second half second: blink off ('%s')",
                   drawn_row(comp, 0));
  CTUI_TEST_ASSERT(!strcmp(drawn_row(comp, 2), "       go           "),
                   "the marquee 13 columns in ('%s')", drawn_row(comp, 2));
  v.clock_ms = 125 * 21; /* 21 steps: half out on the left */
  ctui_compositor_clear(comp);
  ctui_wm_markup_view_render(&w, comp);
  CTUI_TEST_ASSERT(!strcmp(drawn_row(comp, 2), "o                   "),
                   "going out on the left ('%s')", drawn_row(comp, 2));
  CTUI_TEST_ASSERT(comp->cells[2].attr == 0 || !(comp->cells[2].attr & 0x80),
                   "the blink bit never reaches a cell");
  ctui_wm_markup_view_free(&v);
  ctui_compositor_free(comp);
}

/* a page's CSS-only menu: the list under the link it drops from */
static void test_page_menus(void) {
  const char *page =
      "<style>.nav ul {display:none} .nav li:hover > ul {display:block}"
      "</style><ul class=nav><li><a href=#t><b>Content</b></a><ul>"
      "<li><a href=/a>Weekly &amp; more</a><li><hr><li><a href=/b> B </a>"
      "<li><a>no href</a><li><a href=/c><img alt=pic></a><li><hr></ul>"
      "<li><a href=/x>X</a><ul><li>no links</ul></ul><p><a href=/y>y</a>";
  CTUI_WM_MARKUP *m = ctui_wm_markup_html(page, strlen(page));
  const CTUI_WM_MARKUP_MENU *mn;
  int n = ctui_wm_markup_menus(m, &mn);
  CTUI_TEST_ASSERT(n == 1 && mn[0].link == 0 &&
                       ctui_wm_markup_menu_of(m, 0) == &mn[0] &&
                       !ctui_wm_markup_menu_of(m, 1),
                   "one menu, from link 0 (\"Content\"; X's has no links) "
                   "(%d)",
                   n);
  if (n == 1) {
    const CTUI_WM_MARKUP_MENU_ITEM *it = mn[0].items;
    CTUI_TEST_ASSERT(
        mn[0].nitems == 4 && !strcmp(it[0].label, "Weekly & more") &&
            !strcmp(it[0].href, "/a") && !it[1].label &&
            !strcmp(it[2].label, "B") && !strcmp(it[3].label, "/c") &&
            !strcmp(it[3].href, "/c"),
        "its items: text and href, an <hr> a line, no line "
        "last, a link without text its href (%d)",
        mn[0].nitems);
  }
  ctui_wm_markup_layout(m, 40, &g_l);
  CTUI_TEST_ASSERT(g_l.nlinks == 3 && !strcmp(g_l.links[2], "/y"),
                   "the menu's links aren't the page's (%d)", g_l.nlinks);
  ctui_wm_markup_lines_free(&g_l);
  ctui_wm_markup_free(m);
}

/* a button whose label sits in a block (GitHub's): no rows of nothing
 * but its edges, no edges without its text where controls are drawn; a
 * check box's and an empty field's kept */
static void test_button_edges(void) {
  const int F = CTUI_WM_MARKUP_LAYOUT_CHIPS | CTUI_WM_MARKUP_LAYOUT_FRAMES;
  const char *page = "<p>a <button><div>Go now</div></button> b</p>"
                     "<p><button><svg></svg></button> icon</p>"
                     "<p><input type=checkbox> c <input type=text> d</p>";
  int n = html_as(page, 40, 0);
  CTUI_TEST_ASSERT(n == 9 && !strcmp(line(0), "a [") && !strcmp(line(4), "] b"),
                   "the text tier as it was ('%s' / '%s')", line(0), line(4));
  n = html_as(page, 40, F);
  int edges = 0, button = 0;
  for (int i = 0; i < g_l.nlines; i++) {
    const CTUI_WM_MARKUP_LINE *l = &g_l.lines[i];
    for (uint32_t r = l->run; r < l->run + l->nrun; r++) {
      const CTUI_WM_MARKUP_RUN *x = &g_l.runs[r];
      int kind = x->ctl & CTUI_WM_MARKUP_CTL_KIND;
      edges += (x->ctl & CTUI_WM_MARKUP_CTL_EDGE) &&
               kind == CTUI_WM_MARKUP_CTL_BUTTON;
      button += kind == CTUI_WM_MARKUP_CTL_BUTTON &&
                !(x->ctl & CTUI_WM_MARKUP_CTL_EDGE);
    }
  }
  const CTUI_WM_MARKUP_FRAME *pic = frame_of(CTUI_WM_MARKUP_FRAME_IMAGE, 0);
  CTUI_TEST_ASSERT(
      n == 9 && !strcmp(line(0), "a  ") && !strcmp(line(4), "  b") &&
          !strcmp(line(6), "[    ] icon") && pic && pic->first == 6 &&
          pic->col == 2 && edges == 2 &&
          (run_of(6, "   ")->ctl & CTUI_WM_MARKUP_CTL_KIND) ==
              CTUI_WM_MARKUP_CTL_BUTTON &&
          button >= 1 &&
          (run_of(2, "Go")->ctl & CTUI_WM_MARKUP_CTL_KIND) ==
              CTUI_WM_MARKUP_CTL_BUTTON,
      "where controls are drawn: no button edges left without their "
      "text; an icon's button keeps them round its picture, whose cells "
      "are the button's (%d lines, %d edges)",
      n, edges);
  const CTUI_WM_MARKUP_RUN *box = run_of(8, "\xe2\x98\x90");
  CTUI_TEST_ASSERT(
      (box->ctl & CTUI_WM_MARKUP_CTL_EDGE) &&
          (box->ctl & CTUI_WM_MARKUP_CTL_KIND) == CTUI_WM_MARKUP_CTL_CHECK &&
          strstr(line(8), "[ "),
      "a check box and an empty field keep theirs ('%s')", line(8));
  n = html_as("<p>x</p><div><button><div>Go</div></button></div><p>y</p>", 40,
              0);
  int text_tier = n;
  n = html_as("<p>x</p><div><button><div>Go</div></button></div><p>y</p>", 40,
              F);
  CTUI_TEST_ASSERT(n == text_tier - 4 && !strcmp(line(1), "") &&
                       !strcmp(line(2), "Go") && !strcmp(line(4), "y"),
                   "rows of nothing but its edges dropped, a blank line "
                   "each with them (%d of %d lines)",
                   n, text_tier);
}

/* a quiet picture (an icon's <svg>) where frames are drawn: the blank
 * before it given back after it; the text tier as without it */
static void test_quiet_blank(void) {
  const int F = CTUI_WM_MARKUP_LAYOUT_CHIPS | CTUI_WM_MARKUP_LAYOUT_FRAMES;
  const char *page = "<p>an <svg width=16 height=16></svg> icon, "
                     "x<svg width=16 height=16></svg>y</p>";
  html_as(page, 40, 0);
  CTUI_TEST_ASSERT(!strcmp(line(0), "an icon, xy"),
                   "the text tier: as without them ('%s')", line(0));
  html_as(page, 40, F);
  CTUI_TEST_ASSERT(!strcmp(line(0), "an    icon, x  y"),
                   "drawn: a blank round the first, none round the second "
                   "('%s')",
                   line(0));
}

/* a button laid out as a flex row (its label, its icon, a gap, its edge):
 * the gap bridged, the button one control */
static void test_bridged_button(void) {
  const int F = CTUI_WM_MARKUP_LAYOUT_CHIPS | CTUI_WM_MARKUP_LAYOUT_FRAMES;
  html_as("<button style='display:flex;justify-content:space-between;"
          "width:240px'><span>Platform</span><svg width=16 height=16></svg>"
          "</button>",
          60, F);
  int first = -1, gap = 0, split = 0;
  for (int i = 0; i < g_l.nlines && first < 0; i++) {
    const CTUI_WM_MARKUP_LINE *l = &g_l.lines[i];
    for (uint32_t r = l->run; r < l->run + l->nrun; r++) {
      if (g_l.runs[r].ctl) {
        first = i;
      }
    }
  }
  if (first >= 0) {
    const CTUI_WM_MARKUP_LINE *l = &g_l.lines[first];
    int in = 0, last_ctl = -1;
    for (uint32_t r = l->run; r < l->run + l->nrun; r++) {
      int c = g_l.runs[r].ctl != 0;
      in |= c;
      split += in && !c && last_ctl == 1 && r + 1 < l->run + l->nrun &&
               g_l.runs[r + 1].ctl;
      gap += in && c && !(g_l.runs[r].ctl & CTUI_WM_MARKUP_CTL_EDGE) &&
             g_l.text[g_l.runs[r].off] == ' ';
      last_ctl = c;
    }
  }
  CTUI_TEST_ASSERT(first >= 0 && !split && gap,
                   "no run outside the button between its parts (line %d)",
                   first);
}

/* a box whose sides differ (CSS's per side): a frame for each kind of
 * side over the same cells */
static void test_side_frames(void) {
  const int F = CTUI_WM_MARKUP_LAYOUT_CHIPS | CTUI_WM_MARKUP_LAYOUT_FRAMES;
  html_as("<div style='border:2px solid; border-left: 6px solid blue; "
          "border-bottom: 2px dotted'>one<br>two</div>",
          30, F);
  int sides = 0, frames = 0, blue = 0, dotted = 0;
  for (int i = 0; i < g_l.nframes; i++) {
    const CTUI_WM_MARKUP_FRAME *f = &g_l.frames[i];
    frames++;
    CTUI_TEST_ASSERT(!(sides & f->sides), "a side in two frames");
    sides |= f->sides;
    blue +=
        f->sides == (1 << CTUI_WM_CSS_LEFT) && f->ink == CTUI_WM_CSS_HUE_BLUE;
    dotted += f->sides == (1 << CTUI_WM_CSS_BOTTOM) &&
              f->style == CTUI_WM_CSS_BORDER_DOTTED;
  }
  CTUI_TEST_ASSERT(frames == 3 && sides == 0xf && blue && dotted &&
                       g_l.frames[0].first == g_l.frames[2].first,
                   "three frames: the solid top and right, the dotted "
                   "bottom, the blue left (%d)",
                   frames);
  html_as("<div style='border:1px solid red'>a<br>b</div>", 30, F);
  CTUI_TEST_ASSERT(g_l.nframes == 1 && g_l.frames[0].sides == 0xf &&
                       g_l.frames[0].ink == CTUI_WM_CSS_HUE_RED,
                   "all alike: one frame");
}

/* an outline: a box only where frames are drawn */
static void test_outline_box(void) {
  const int F = CTUI_WM_MARKUP_LAYOUT_CHIPS | CTUI_WM_MARKUP_LAYOUT_FRAMES;
  const char *page = "<p>a</p><div style='outline: 1px solid'>in</div>";
  html_as(page, 30, 0);
  CTUI_TEST_ASSERT(g_l.nlines == 3 && !strcmp(line(2), "in") &&
                       no_box_drawing(),
                   "the text tier: no box ('%s')", line(2));
  html_as(page, 30, F);
  const CTUI_WM_MARKUP_FRAME *f = frame_of(CTUI_WM_CSS_BORDER_SOLID, 0);
  CTUI_TEST_ASSERT(f && f->cols == 30 && strstr(line(f->first), "in"),
                   "where frames are drawn: a frame round it");
}

/* --- forms: controls as links, the state they're left in, a GET form
 * sent --- */

static CTUI_WM_MARKUP *g_fm;
static CTUI_WM_MARKUP_STATE g_fs;

/* the page parsed again with g_fs, laid out at 80 into g_l */
static void form_parse(const char *page) {
  ctui_wm_markup_free(g_fm);
  g_fm = ctui_wm_markup_page_as(page, strlen(page), 0, NULL, NULL, &g_fs);
  ctui_wm_markup_layout(g_fm, 80, &g_l);
}

/* a line of g_l holds s */
static int has_text(const char *s) {
  for (int i = 0; i < g_l.nlines; i++) {
    if (strstr(line(i), s)) {
      return 1;
    }
  }
  return 0;
}

/* the link standing for the element with id=id, -1 none */
static int ctl_link(const char *id) {
  const CTUI_WM_DOM *d = ctui_wm_markup_dom(g_fm);
  for (int l = 0; l < g_l.nlinks; l++) {
    int e = ctui_wm_markup_control(g_fm, l);
    const char *v = e >= 0 ? ctui_wm_dom_attr(d, e, "id") : NULL;
    if (e >= 0 && !v && !strcmp(ctui_wm_dom_name(d, e), "label")) {
      /* a label round its control: the control's */
      int c = ctui_wm_markup_label_for(d, e);
      v = c >= 0 ? ctui_wm_dom_attr(d, c, "id") : NULL;
    }
    if (v && !strcmp(v, id)) {
      return l;
    }
  }
  return -1;
}

/* a POST's body and type, the last ctl_do() */
static char g_body[512], g_type[96];

/* control id followed: what it did, the URL (GET / POST) into url */
static int ctl_do(const char *id, char *url, size_t cap) {
  CTUI_WM_MARKUP_DID did = {0};
  int r = ctui_wm_markup_control_do(g_fm, ctl_link(id), &g_fs, &did);
  snprintf(url, cap, "%s", did.url.s ? did.url.s : "");
  snprintf(g_body, sizeof g_body, "%s", did.body.s ? did.body.s : "");
  snprintf(g_type, sizeof g_type, "%s", did.type);
  free(did.url.s);
  free(did.body.s);
  return r;
}

static int ctl_text(const char *id, const char *text, char *url, size_t cap) {
  CTUI_WM_MARKUP_DID did = {0};
  int r = ctui_wm_markup_control_do(g_fm, ctl_link(id), &g_fs, &did);
  if (r != CTUI_WM_MARKUP_DO_TEXT) {
    return -1;
  }
  r = ctui_wm_markup_control_text(g_fm, did.node, text, &g_fs, &did);
  snprintf(url, cap, "%s", did.url.s ? did.url.s : "");
  free(did.url.s);
  return r;
}

static void test_forms(void) {
  const char *page =
      "<form action='/find?old=1#top'>"
      "<input id=q name=q placeholder=Words>"
      "<input type=hidden name=lang value=en>"
      "<label><input id=cb type=checkbox name=all>All of them</label>"
      "<input id=r1 type=radio name=k value=a checked>"
      "<input id=r2 type=radio name=k value=b>"
      "<select id=s name=s><option>One<option value=2>Two<option disabled>No"
      "</select>"
      "<textarea id=ta name=ta>As it came</textarea>"
      "<input id=off name=off disabled value=x>"
      "<input id=nothing type=button value=JS>"
      "<button id=go name=b value=go>Go</button>"
      "<input id=again type=reset>"
      "</form>"
      "<details id=d><summary id=sm>More</summary><p>inside</p></details>";
  g_fs = (CTUI_WM_MARKUP_STATE){0};
  CTUI_WM_MARKUP *plain = ctui_wm_markup_html(page, strlen(page));
  CTUI_TEST_ASSERT(plain && plain->nctls == 0 && plain->nlinks == 0,
                   "parsed without a state (a mail, a README): no controls "
                   "as links (%d)",
                   plain ? plain->nlinks : -1);
  ctui_wm_markup_free(plain);
  form_parse(page);
  CTUI_TEST_ASSERT(ctl_link("q") >= 0 && ctl_link("cb") >= 0 &&
                       ctl_link("r2") >= 0 && ctl_link("s") >= 0 &&
                       ctl_link("ta") >= 0 && ctl_link("go") >= 0 &&
                       ctl_link("again") >= 0 && ctl_link("sm") >= 0 &&
                       ctl_link("off") < 0 && ctl_link("nothing") < 0,
                   "the controls are links, a disabled one and a script's "
                   "button not");
  CTUI_TEST_ASSERT(run_of(0, "them")->link == ctl_link("cb") &&
                       run_of(0, "☐")->link == ctl_link("cb") &&
                       run_of(0, "them")->role == CTUI_WM_MARKUP_TEXT,
                   "a label round its check box: one link, its text in its "
                   "own colour");
  char url[512];
  CTUI_TEST_ASSERT(ctl_do("cb", url, sizeof url) == CTUI_WM_MARKUP_DO_CHANGED,
                   "a check box followed: changed");
  form_parse(page);
  CTUI_TEST_ASSERT(strstr(line(0), "☑ All of them") != NULL,
                   "parsed again it's ticked: '%s'", line(0));
  ctl_do("r2", url, sizeof url);
  form_parse(page);
  CTUI_TEST_ASSERT(strstr(line(0), "( ) (•)") != NULL,
                   "a radio button chosen, the other of its group not: '%s'",
                   line(0));
  const CTUI_WM_MARKUP_MENU *mn = ctui_wm_markup_menu_of(g_fm, ctl_link("s"));
  CTUI_TEST_ASSERT(mn && mn->nitems == 2 &&
                       !strcmp(mn->items[0].label, "• One") &&
                       !strcmp(mn->items[1].label, "  Two") &&
                       ctl_do("s", url, sizeof url) == CTUI_WM_MARKUP_DO_CHOOSE,
                   "a select: its options its menu (the shown one marked, a "
                   "disabled one not there), followed: CHOOSE");
  CTUI_TEST_ASSERT(ctui_wm_markup_control_pick(g_fm, ctl_link("s"), 1, &g_fs) ==
                       CTUI_WM_MARKUP_DO_CHANGED,
                   "an option picked: changed");
  form_parse(page);
  CTUI_TEST_ASSERT(strstr(line(0), "[ Two ▾ ]") != NULL, "it shows: '%s'",
                   line(0));
  CTUI_TEST_ASSERT(ctl_text("ta", "new\ntext", url, sizeof url) ==
                       CTUI_WM_MARKUP_DO_CHANGED,
                   "a text area given text: changed, not sent");
  form_parse(page);
  CTUI_BUF v = {0}, label = {0};
  ctui_wm_markup_control_value(
      g_fm, ctui_wm_markup_control(g_fm, ctl_link("q")), &v, &label);
  CTUI_TEST_ASSERT(v.s && !strcmp(v.s, "") && label.s &&
                       !strcmp(label.s, "Words"),
                   "a field's value and what it is (its placeholder): '%s' "
                   "'%s'",
                   v.s ? v.s : "", label.s ? label.s : "");
  free(v.s);
  free(label.s);
  CTUI_TEST_ASSERT(ctl_text("q", "tea & cake", url, sizeof url) ==
                           CTUI_WM_MARKUP_DO_GET &&
                       !strcmp(url, "/find?q=tea+%26+cake&lang=en&all=on&k=b&"
                                    "s=2&ta=new%0Atext&b=go"),
                   "Enter in a field sends the form by its submit button: "
                   "the action's query given way, the entries in order: %s",
                   url);
  CTUI_TEST_ASSERT(ctl_do("again", url, sizeof url) ==
                           CTUI_WM_MARKUP_DO_CHANGED &&
                       g_fs.n == 0,
                   "reset: the form's edits gone (%d)", g_fs.n);
  form_parse(page);
  CTUI_TEST_ASSERT(ctl_do("go", url, sizeof url) == CTUI_WM_MARKUP_DO_GET &&
                       !strcmp(url, "/find?q=&lang=en&k=a&s=One&ta=As+it+came&"
                                    "b=go"),
                   "the button sends it as it came (a select's first option "
                   "when none is chosen): %s",
                   url);
  CTUI_TEST_ASSERT(ctl_do("sm", url, sizeof url) == CTUI_WM_MARKUP_DO_CHANGED,
                   "a summary followed: changed");
  form_parse(page);
  int shown = 0, open = 0;
  for (int i = 0; i < g_l.nlines; i++) {
    shown |= strstr(line(i), "inside") != NULL;
    open |= strstr(line(i), "▾ More") != NULL;
  }
  CTUI_TEST_ASSERT(shown && open, "its details open");
  ctui_wm_markup_state_clear(&g_fs);

  /* one field and no button: Enter sends it; two: it doesn't; POST isn't
   * sent; an image button says where; formaction */
  form_parse("<form action=s><input id=a name=a></form>"
             "<form><input id=b name=b><input id=c name=c></form>"
             "<form method=post action=/login><input id=p name=p>"
             "<input type=submit id=ps></form>"
             "<form action=/x><input type=image name=pic id=im>"
             "<button formaction=/y id=y>Y</button></form>");
  int r1 = ctl_text("a", "x y", url, sizeof url);
  CTUI_TEST_ASSERT(r1 == CTUI_WM_MARKUP_DO_GET && !strcmp(url, "s?a=x+y"),
                   "a field alone in its form: sent (%s)", url);
  CTUI_TEST_ASSERT(ctl_text("b", "1", url, sizeof url) ==
                       CTUI_WM_MARKUP_DO_CHANGED,
                   "one of two, no button: not sent");
  CTUI_TEST_ASSERT(ctl_do("ps", url, sizeof url) == CTUI_WM_MARKUP_DO_POST &&
                       !strcmp(url, "/login") &&
                       !strcmp(g_type, "application/x-www-form-urlencoded"),
                   "POST: its action, its body urlencoded (%s %s %s)", url,
                   g_body, g_type);
  CTUI_TEST_ASSERT(ctl_do("im", url, sizeof url) == CTUI_WM_MARKUP_DO_GET &&
                       !strcmp(url, "/x?pic.x=0&pic.y=0"),
                   "an image button: where it was clicked (%s)", url);
  CTUI_TEST_ASSERT(ctl_do("y", url, sizeof url) == CTUI_WM_MARKUP_DO_GET &&
                       !strcmp(url, "/y?"),
                   "a button's formaction (%s)", url);
  ctui_wm_markup_state_clear(&g_fs);

  /* a CSS-only menu toggled by a hidden check box's label */
  const char *burger =
      "<style>#t {display:none} .menu {display:none}"
      "#t:checked ~ .menu {display:block}</style>"
      "<input type=checkbox id=t><label for=t id=lb>Menu</label>"
      "<ul class=menu><li><a href=/a>A</a></ul><p>end";
  form_parse(burger);
  int a = 0;
  for (int i = 0; i < g_l.nlinks; i++) {
    a += !strcmp(g_l.links[i], "/a");
  }
  CTUI_TEST_ASSERT(a == 0 && ctl_link("lb") >= 0 &&
                       ctl_do("lb", url, sizeof url) ==
                           CTUI_WM_MARKUP_DO_CHANGED,
                   "the label is a link, the menu hidden");
  form_parse(burger);
  for (int i = 0; i < g_l.nlinks; i++) {
    a += !strcmp(g_l.links[i], "/a");
  }
  CTUI_TEST_ASSERT(a == 1, "followed: its box ticked, :checked shows the menu");
  ctui_wm_markup_state_clear(&g_fs);

  /* t1: the fragment's element matches :target -- by id, %XX decoded,
   * else an <a name> */
  const char *tabs = "<style>.p {display:none} .p:target {display:block}"
                     "</style><div class=p id='caf\xc3\xa9'>by id</div>"
                     "<a class=p name=n>by name</a>";
  CTUI_TEST_ASSERT(ctui_wm_markup_state_target(&g_fs, "caf%C3%a9") &&
                       !ctui_wm_markup_state_target(&g_fs, "caf%c3%A9") &&
                       !strcmp(g_fs.target, "caf\xc3\xa9"),
                   "the fragment decoded; the same again: no change");
  form_parse(tabs);
  CTUI_TEST_ASSERT(ctui_wm_markup_uses_target(g_fm) && has_text("by id") &&
                       !has_text("by name"),
                   "its rules seen; the id's element shown");
  ctui_wm_markup_state_target(&g_fs, "n");
  form_parse(tabs);
  CTUI_TEST_ASSERT(has_text("by name") && !has_text("by id"), "an <a name>");
  CTUI_TEST_ASSERT(ctui_wm_markup_state_target(&g_fs, NULL) && !g_fs.target,
                   "none");
  form_parse(tabs);
  CTUI_TEST_ASSERT(!has_text("by name") && !has_text("by id"),
                   "none: both hidden");
  ctui_wm_markup_state_clear(&g_fs);

  /* k1, k2: Wikidot's collapsible and tab view (their markup as the wiki
   * sends it) worked as its scripts would */
  const char *wd =
      "<div class=collapsible-block>"
      "<div class=collapsible-block-folded><a id=open "
      "class=collapsible-block-link href='javascript:;'>+ Log</a></div>"
      "<div class=collapsible-block-unfolded style='display:none'>"
      "<div class=collapsible-block-unfolded-link><a id=close "
      "class=collapsible-block-link href='javascript:;'>- hide</a></div>"
      "<div class=collapsible-block-content><p>the log</p></div></div></div>"
      "<div class=yui-navset><ul class=yui-nav>"
      "<li class=selected><a id=t1 href='javascript:;'><em>One</em></a></li>"
      "<li><a id=t2 href='javascript:;'><em>Two</em></a></li></ul>"
      "<div class=yui-content><div id=p1><p>panel one</p></div>"
      "<div id=p2 style='display:none'><p>panel two</p></div></div></div>"
      "<p><a id=js href='javascript:;'>a script's link</a></p>";
  form_parse(wd);
  int js = 0;
  for (int i = 0; i < g_l.nlinks; i++) {
    js += !strcmp(g_l.links[i], "javascript:;");
  }
  CTUI_TEST_ASSERT(ctl_link("open") >= 0 && ctl_link("t2") >= 0 && js == 1 &&
                       !has_text("the log") && has_text("panel one") &&
                       !has_text("panel two"),
                   "the activators are controls (a script's other link "
                   "isn't), the log folded, the first tab shown");
  CTUI_TEST_ASSERT(ctl_do("open", url, sizeof url) == CTUI_WM_MARKUP_DO_CHANGED,
                   "+ Log followed: changed");
  form_parse(wd);
  CTUI_TEST_ASSERT(has_text("the log") && has_text("- hide") &&
                       !has_text("+ Log"),
                   "unfolded: the content and its hide link");
  CTUI_TEST_ASSERT(ctl_do("close", url, sizeof url) ==
                       CTUI_WM_MARKUP_DO_CHANGED,
                   "- hide followed");
  form_parse(wd);
  CTUI_TEST_ASSERT(!has_text("the log") && has_text("+ Log"), "folded again");
  CTUI_TEST_ASSERT(ctl_do("t2", url, sizeof url) == CTUI_WM_MARKUP_DO_CHANGED,
                   "the second tab followed");
  form_parse(wd);
  CTUI_TEST_ASSERT(has_text("panel two") && !has_text("panel one"),
                   "its panel shown, the first hidden");
  ctui_wm_markup_free(g_fm);
  g_fm = ctui_wm_markup_page_as(wd, strlen(wd), 0, NULL, NULL, NULL);
  ctui_wm_markup_layout(g_fm, 80, &g_l);
  js = 0;
  for (int i = 0; i < g_l.nlinks; i++) {
    js += !strcmp(g_l.links[i], "javascript:;");
  }
  CTUI_TEST_ASSERT(js == 4 && !has_text("the log"),
                   "without a state (a mail): as it was");
  ctui_wm_markup_state_clear(&g_fs);
  ctui_wm_markup_lines_free(&g_l);
  ctui_wm_markup_free(g_fm);
  g_fm = NULL;
}

/* j0: a page that builds itself with scripts shown as what its metadata
 * says it is; a sign-in page or a frameset isn't one */
static void test_app(void) {
  const char *bsky =
      "<html><head><title>@bsky.app on Bluesky</title>"
      "<meta property=og:title content='Bluesky (@bsky.app)'>"
      "<style>body { display: flex }</style>"
      "<script type='application/ld+json'>{\"@context\":\"https://schema.org\","
      "\"@type\":\"ProfilePage\",\"mainEntity\":{\"@type\":\"Person\","
      "\"name\":\"Bluesky\",\"description\":\"official   account\"},"
      "\"author\":[{\"name\":\"The Team\"}]}</script>"
      "<script src=/main.js></script></head>"
      "<body><div id=root></div><noscript>enable JavaScript to use this "
      "app, please</noscript></body></html>";
  CTUI_WM_MARKUP_PAGE info;
  CTUI_WM_MARKUP *m = ctui_wm_markup_page(bsky, strlen(bsky), 1, &info, NULL);
  ctui_wm_markup_layout(m, 80, &g_l);
  CTUI_TEST_ASSERT(info.app && !strcmp(info.about, "Bluesky (@bsky.app)") &&
                       !strcmp(info.by, "The Team") &&
                       !strcmp(info.blurb, "official account") &&
                       !strcmp(info.title, "@bsky.app on Bluesky"),
                   "an app: og:title, then its island's author and "
                   "description, blanks folded (%s / %s / %s)",
                   info.about, info.by, info.blurb);
  CTUI_TEST_ASSERT(has_text("Bluesky (@bsky.app)") && has_text("by The Team") &&
                       has_text("builds itself with JavaScript") &&
                       !has_text("enable JavaScript"),
                   "shown as a header of its own, its <noscript> not");
  ctui_wm_markup_free(m);
  const char *metas = "<title>Player</title><meta property=og:title "
                      "content='The Player'><meta name=author content=Me>"
                      "<script>var x = 1;</script><script src=a.js></script>"
                      "<div id=app></div>";
  m = ctui_wm_markup_page(metas, strlen(metas), 0, &info, NULL);
  CTUI_TEST_ASSERT(info.app && !strcmp(info.about, "The Player") &&
                       !strcmp(info.by, "Me") && !info.blurb[0],
                   "no island: the metas (%s / %s)", info.about, info.by);
  ctui_wm_markup_free(m);
  const char *signin = "<title>Sign in</title><script src=a.js></script>"
                       "<form><label>Phone, email or username "
                       "<input name=u></label><button>Next</button></form>";
  m = ctui_wm_markup_page(signin, strlen(signin), 1, &info, NULL);
  CTUI_TEST_ASSERT(!info.app, "a sign-in page has text: not an app");
  ctui_wm_markup_free(m);
  const char *frames = "<script src=a.js></script><frameset cols='20%,*'>"
                       "<frame src=nav.html><frame src=main.html></frameset>";
  m = ctui_wm_markup_page(frames, strlen(frames), 1, &info, NULL);
  CTUI_TEST_ASSERT(!info.app, "a frameset: its frames are its text");
  ctui_wm_markup_free(m);
  const char *small = "<p>ok</p><script>var a = 1;</script>";
  m = ctui_wm_markup_page(small, strlen(small), 1, &info, NULL);
  CTUI_TEST_ASSERT(!info.app, "a little inline script alone: not an app");
  ctui_wm_markup_free(m);
  const char *pics = "<script src=a.js></script><img src=cat.jpg alt=''>";
  m = ctui_wm_markup_page(pics, strlen(pics), 1, &info, NULL);
  CTUI_TEST_ASSERT(!info.app, "a picture: something to see");
  ctui_wm_markup_free(m);
  const char *loading = "<script src=a.js></script><div id=root>Loading..."
                        "</div>";
  m = ctui_wm_markup_page(loading, strlen(loading), 1, &info, NULL);
  CTUI_TEST_ASSERT(info.app, "a \"Loading...\" only: an app");
  ctui_wm_markup_free(m);
}

/* ::marker: its content in place of the list's marker, none at all, its
 * colour's hue; an item that isn't a list-item's has none */
static void test_marker(void) {
  int n = html("<style>.arrow li::marker {content: '→ '}"
               ".red li::marker {color: #d00}"
               ".none li::marker {content: none}"
               ".flat li {display: block} .flat li::marker {content: 'x '}"
               "</style>"
               "<ul class=arrow><li>one<li>two</ul>"
               "<ul class=red><li>red</ul>"
               "<ul class=none><li>bare</ul>"
               "<ul class=flat><li>flat</ul>"
               "<ul><li>plain</ul>",
               40);
  int arrow = -1, red = -1, bare = -1, flat = -1, plain = -1;
  for (int i = 0; i < n; i++) {
    const char *l = line(i);
    arrow = strstr(l, "one") ? i : arrow;
    red = strstr(l, "red") ? i : red;
    bare = strstr(l, "bare") ? i : bare;
    flat = strstr(l, "flat") ? i : flat;
    plain = strstr(l, "plain") ? i : plain;
  }
  CTUI_TEST_ASSERT(arrow >= 0 &&
                       !strncmp(line(arrow), "→ one", strlen("→ one")) &&
                       !strncmp(line(arrow + 1), "→ two", strlen("→ two")),
                   "content: the item's marker ('%s')", line(arrow));
  CTUI_TEST_ASSERT(red >= 0 && !strcmp(line(red), "• red") &&
                       run_of(red, "•")->role == CTUI_WM_MARKUP_RED &&
                       run_of(red, "red")->role == CTUI_WM_MARKUP_TEXT,
                   "color: the marker in its hue, the text not");
  CTUI_TEST_ASSERT(bare >= 0 && !strcmp(line(bare), "bare") && flat >= 0 &&
                       !strcmp(line(flat), "flat") && plain >= 0 &&
                       !strcmp(line(plain), "• plain"),
                   "content none: no marker ('%s'); not a list-item: none "
                   "('%s'); without ::marker the list's ('%s')",
                   line(bare), line(flat), line(plain));
}

/* floats (w2b): a box beside the blocks after it, a paragraph back to
 * the whole width below it; clear, the room it needs, pictures */
static void test_floats(void) {
  const char *para =
      "<p>one two three four five six seven eight nine ten eleven twelve "
      "thirteen fourteen fifteen sixteen seventeen eighteen nineteen twenty "
      "one two three four five six seven eight nine ten eleven twelve "
      "thirteen fourteen fifteen sixteen seventeen eighteen nineteen</p>";
  char buf[1024];
  snprintf(buf, sizeof buf,
           "<div style=\"float:right;width:80px;border:1px solid\">a<br>b"
           "</div>%s<p>after</p>",
           para);
  int n = html(buf, 60);
  CTUI_TEST_ASSERT(
      n > 4 && !strncmp(line(0), "one two", 7) &&
          strstr(line(0), "┌────────┐") && strstr(line(1), "│ a      │") &&
          !strncmp(line(1) + strlen(line(1)) - strlen("│ a      │"),
                   "│ a      │", strlen("│ a      │")),
      "a right float: 10 columns at the right, the text beside "
      "it ('%s')",
      line(1));
  int last = -1;
  for (int i = 0; i < n; i++) {
    last = strstr(line(i), "after") ? i : last;
  }
  CTUI_TEST_ASSERT(strstr(line(3), "└") && !strstr(line(4), "│") &&
                       ctui_utf8_width(line(4)) > 49 && last > 4 &&
                       !strcmp(line(last), "after"),
                   "below it the paragraph takes the whole width again "
                   "('%s'), what follows as before",
                   line(4));
  snprintf(buf, sizeof buf, "<div style=\"float:left;width:80px\">left</div>%s",
           para);
  html(buf, 60);
  CTUI_TEST_ASSERT(!strncmp(line(0), "left", 4) &&
                       !strncmp(line(0) + 10, " one two", 8),
                   "a left float: the text after its columns and one apart "
                   "('%s')",
                   line(0));
  html("<div style=\"float:right;width:80px\">a<br>b<br>c<br>d</div>"
       "<p>x</p><p style=\"clear:both\">cleared</p>",
       60);
  int cl = -1;
  for (int i = 0; i < g_l.nlines; i++) {
    cl = strstr(line(i), "cleared") ? i : cl;
  }
  CTUI_TEST_ASSERT(cl > 3 && !strcmp(line(cl), "cleared"),
                   "clear: below the float (line %d)", cl);
  html("<div style=\"float:right;width:80px\">a<br>b<br>c</div>"
       "<p>x</p><h2>head</h2><p>y</p>",
       60);
  CTUI_TEST_ASSERT(
      strstr(line(0), "x") && strstr(line(0), "a") && strstr(line(2), "c"),
      "blocks beside it while it lasts ('%s' / '%s')", line(0), line(2));
  n = html("<div style=\"float:right;width:240px\">wide</div><p>text</p>", 60);
  CTUI_TEST_ASSERT(!strcmp(line(0), "wide") && strstr(line(n - 1), "text") &&
                       !strstr(line(n - 1), "wide"),
                   "wider than 40%% of the width: among the blocks, as before");
  html("<div style=\"float:right;width:80px\">a</div>"
       "<div style=\"float:right;width:80px\">b</div><p>x</p>",
       60);
  int a = -1, b = -1;
  for (int i = 0; i < g_l.nlines; i++) {
    a = strstr(line(i), "a") && a < 0 ? i : a;
    b = strstr(line(i), " b") ? i : b;
  }
  CTUI_TEST_ASSERT(a == 0 && b == 2 && strstr(line(0), "x"),
                   "two on one side: one under the other, a line apart "
                   "(%d, %d)",
                   a, b);
  n = html("<div style=\"float:left;width:80px\">a<br>b</div>"
           "<div style=\"margin-left:120px\"><p>x</p><p>y</p><p>z</p></div>",
           60);
  CTUI_TEST_ASSERT(n == 5 && !strncmp(line(4), "           ", 11) &&
                       strstr(line(4), "z"),
                   "a box beside a float stays in its column below it "
                   "(SCP's #main-content: '%s')",
                   n > 4 ? line(4) : "");
  /* XenForo's pager: links floated left, five of them in a 132px window
   * on a 20000em row, a clearfix ". ." after it */
  n = html("<style>.n a,.n .s{float:left;width:24px;margin-right:3px} "
           ".n .s{width:132px;overflow:hidden} .s .i{display:block;"
           "width:20000em} .g:after{content:\". .\";display:block;height:0;"
           "overflow:hidden;clear:both}</style><div class=g><div class=n>"
           "<a>1</a> <span class=s><span class=i><a>2</a> <a>3</a> <a>4</a> "
           "<a>5</a> <a>6</a></span></span> <a>Next</a></div></div>"
           "<p>post</p>",
           60);
  CTUI_TEST_ASSERT(n == 3 && strstr(line(0), "1") && strstr(line(0), "6") &&
                       strstr(line(0), "Next") && !strcmp(line(2), "post"),
                   "floats to the left alone in a block: a row, the window's "
                   "all of it, no clearfix dots ('%s', %d lines)",
                   line(0), n);
  /* PunBB: "Pages:" floats in a box that holds its floats, the post
   * after it goes below */
  n = html("<style>.p{float:left} .b{overflow:hidden} .post{border:1px "
           "solid}</style><div class=b><p class=p>Pages: 1</p></div>"
           "<div class=post>a post</div>",
           60);
  CTUI_TEST_ASSERT(n > 2 && !strcmp(line(0), "Pages: 1") &&
                       !strncmp(line(n - 2), "│ a post", 10),
                   "overflow: hidden holds its floats: what follows goes "
                   "below them ('%s')",
                   line(n - 2));
  html("<table align=right style=\"width:80px\"><tr><td>a</td><td>b</td>"
       "</tr></table><p>beside</p>",
       60);
  CTUI_TEST_ASSERT(strstr(line(0), "beside") && strstr(line(0), "┌"),
                   "align=right on a table floats it ('%s')", line(0));
  html("<table align=right style=\"width:80px\"><tr><td>a</td><td>b</td>"
       "</tr></table><p>beside</p>",
       30);
  CTUI_TEST_ASSERT(!strcmp(line(0), "┌───┬───┐"),
                   "too narrow for text beside it: among the blocks, no "
                   "margin of its own ('%s')",
                   line(0));
  /* pictures */
  const int F = CTUI_WM_MARKUP_LAYOUT_CHIPS | CTUI_WM_MARKUP_LAYOUT_FRAMES;
  snprintf(buf, sizeof buf,
           "<p><img src=a.png width=96 height=64 align=right>%s</p>"
           "<p>after</p>",
           para + 3);
  html_as(buf, 60, F);
  const CTUI_WM_MARKUP_FRAME *im = frame_of(CTUI_WM_MARKUP_FRAME_IMAGE, 0);
  CTUI_TEST_ASSERT(im && im->first == 0 && im->last == 3 && im->col == 48 &&
                       im->cols == 12,
                   "a floated picture: 12 x 4 cells at the right, from its "
                   "line (%d-%d col %d)",
                   im ? im->first : -1, im ? im->last : -1, im ? im->col : -1);
  CTUI_TEST_ASSERT(ctui_utf8_width(line(0)) == 60 &&
                       !strncmp(line(0), "one two", 7) &&
                       ctui_utf8_width(line(4)) > 47,
                   "the text beside it, then the whole width ('%s')", line(4));
  html_as("<p>x <img src=a.png width=96 height=64 align=right> y</p>", 60, 0);
  CTUI_TEST_ASSERT(g_l.nlines == 1 && !strcmp(line(0), "x [image] y"),
                   "the text tier: its alt text in the line, as before");
}

/* vertical-align: a picture 2-3 lines high by its line, a cell's content
 * in its row (HTML's middle unless said) */
static void test_inline_blocks(void) {
  html("<style>.r{text-align:center}.c{display:inline-block;width:80px;"
       "border:1px solid;vertical-align:top}</style><div class=r>"
       "<div class=c><b>One</b><p>a b</p></div> <div class=c><p>Two</p>"
       "</div></div>",
       40);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){
          "         ┌────────┐ ┌────────┐", "         │  One   │ │  Two   │",
          "         │        │ └────────┘", "         │  a b   │",
          "         └────────┘", NULL}),
      "inline boxes holding blocks: a row, centred by the text-align, "
      "their tops together (vertical-align: top), a column apart");
  html("<div><span style=\"display:inline-block\"><p>tall</p><p>one</p>"
       "</span> <span style=\"display:inline-block\"><p>low</p></span>"
       "</div>",
       40);
  CTUI_TEST_ASSERT(lines_are((const char *[]){"tall", "", "one  low", NULL}),
                   "on their baselines: the bottoms together");
  html("<ul><li style=\"display:inline-block;width:64px\"><div>[x]</div>"
       "<div>cap one</div><li style=\"display:inline-block;width:64px\">"
       "<div>[y]</div><div>cap</div></ul>",
       40);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"[x]      [y]", "cap one  cap", NULL}),
      "a gallery's items: at their widths, no markers");
  html("<p><span style=\"display:inline-block;padding:0 8px\">nav</span> "
       "<span style=\"display:inline-block;padding:0 8px\">bar</span></p>"
       "<div>text <span style=\"display:inline-block;width:80px\">box</span> "
       "<span style=\"display:inline-block;width:80px\">box</span></div>",
       40);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"nav bar", "", "text box box", NULL}),
      "text alone in them, or text beside them: in the line as before");
}

static void test_table_spans(void) {
  html("<table><tr><th colspan=2>A wide title over both</th></tr><tr><th>Key"
       "</th><td>value</td></tr><tr><td rowspan=2>tall<br>cell<br>here<br>x"
       "</td><td>one</td></tr><tr><td>two</td></tr><tr><td>a</td><td>b</td>"
       "<td>c</td></tr></table>",
       60);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){
          "┌────────────────────────┬───┐", "│ A wide title over both │   │",
          "├───────────┬────────────┼───┤", "│ Key       │ value      │   │",
          "├───────────┼────────────┼───┤", "│ tall      │ one        │   │",
          "│ cell      │            │   │", "│ here      │ two        │   │",
          "│ x         │            │   │", "│ a         │ b          │ c │",
          "└───────────┴────────────┴───┘", NULL}),
      "colspan: a cell over both columns widening them, the rules' joins "
      "by it; rowspan: its last row taller for it, the cells beside it "
      "middle in theirs");
  html("<table><tr><td rowspan=2>r</td><td>a</td><td>b</td></tr>"
       "<tr><td colspan=5>past</td></tr></table>",
       60);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"┌───┬───┬───┐", "│ r │ a │ b │",
                                 "│   │ past  │", "└───┴───────┘", NULL}),
      "a cell beside a rowspan: in the next free column; columns only a "
      "span makes: none");
  html("<table><tr><td colspan=100>x</td><td>y</td></tr></table>", 60);
  CTUI_TEST_ASSERT(lines_are((const char *[]){"x", "", "y", NULL}),
                   "more columns than a table can have: its cells one "
                   "after another");
  html_as("<table><tr><th colspan=2>title</th></tr><tr><td>a</td>"
          "<td>b</td></tr></table>",
          40, CTUI_WM_MARKUP_LAYOUT_FRAMES);
  const CTUI_WM_MARKUP_FRAME *f = g_l.frames;
  CTUI_TEST_ASSERT(g_l.nframes == 4 && f[1].first == 1 && f[1].col == 1 &&
                       f[1].cols == 7 && f[2].first == 2 && f[3].col == 5,
                   "drawn: a spanning cell's sunken frame over its columns "
                   "(%d frames, %d+%d)",
                   g_l.nframes, f[1].col, f[1].cols);
}

static void test_valign(void) {
  const int F = CTUI_WM_MARKUP_LAYOUT_CHIPS | CTUI_WM_MARKUP_LAYOUT_FRAMES;
  html_as("<p>a <img src=a.gif width=40 height=40> b <img src=a.gif "
          "width=40 height=40 align=top> c <img src=a.gif width=40 height=40 "
          "style=\"vertical-align:middle\"> d</p><p>after</p>",
          60, F);
  const CTUI_WM_MARKUP_FRAME *f[3] = {0};
  for (int i = 0; i < g_l.nframes; i++) {
    if (g_l.frames[i].style == CTUI_WM_MARKUP_FRAME_IMAGE &&
        g_l.frames[i].img >= 0 && g_l.frames[i].img < 3) {
      f[g_l.frames[i].img] = &g_l.frames[i];
    }
  }
  int base = 2;
  CTUI_TEST_ASSERT(
      f[0] && f[1] && f[2] && f[0]->first == 0 && f[0]->last == base &&
          f[1]->first == base && f[1]->last == base + 2 &&
          f[2]->first == base - 1 && f[2]->last == base + 1,
      "baseline: its bottom on the line; top: its top; middle: "
      "its middle (%d-%d, %d-%d, %d-%d)",
      f[0] ? f[0]->first : -1, f[0] ? f[0]->last : -1, f[1] ? f[1]->first : -1,
      f[1] ? f[1]->last : -1, f[2] ? f[2]->first : -1, f[2] ? f[2]->last : -1);
  CTUI_TEST_ASSERT(!strncmp(line(base), "a ", 2) && strstr(line(base), " d") &&
                       !strcmp(line(base + 3), "") &&
                       !strcmp(line(base + 4), "after"),
                   "the text on one line ('%s'), the next paragraph below "
                   "the hanging rows",
                   line(base));
  for (int i = 0; i + 1 < g_l.nlines; i++) {
    if (g_l.lines[i].run + g_l.lines[i].nrun != g_l.lines[i + 1].run) {
      CTUI_TEST_ASSERT(0, "line %d's runs don't follow on", i);
    }
  }
  html("<table border=1><tr><td>1<br>2<br>3<br>4<br>5</td><td>mid</td>"
       "<td valign=top>top</td><td valign=bottom>bot</td>"
       "<td style=\"vertical-align:baseline\">base</td></tr></table>"
       "<table border=1><tr style=\"vertical-align:top\"><td>a<br>b<br>c</td>"
       "<td>row</td></tr></table>",
       60);
  CTUI_TEST_ASSERT(strstr(line(1), "top") && strstr(line(1), "base") &&
                       strstr(line(3), "mid") && strstr(line(5), "bot") &&
                       !strstr(line(1), "mid"),
                   "cells: middle unless said, valign=, vertical-align ('%s' "
                   "/ '%s')",
                   line(1), line(3));
  int row = -1;
  for (int i = 0; i < g_l.nlines; i++) {
    row = strstr(line(i), "row") ? i : row;
  }
  CTUI_TEST_ASSERT(row > 0 && strstr(line(row), "a"),
                   "a row's vertical-align is its cells' ('%s')",
                   row > 0 ? line(row) : "");
}

/* w3: grids -- tracks, repeat, minmax, fr, auto-fill / -fit, named lines
 * and areas, spans, the stacking when the columns don't fit */
static void test_grid(void) {
  html(
      "<style>.c{display:grid;grid-template-columns:repeat(auto-fill,minmax(96px,1fr));gap:8px}</style><div class=c><div>one</div><div>two</div><div>three</div><div>four</div></div>",
      40);
  CTUI_TEST_ASSERT(
      lines_are(
          (const char *[]){"one          two          three", "four", NULL}),
      "auto-fill: as many 96px columns as fit (3 in 40), the rest on the next row");
  html(
      "<style>.c{display:grid;grid-template-columns:100px 1fr;grid-gap:8px}</style><div class=c><div>Name</div><div>A value long enough to wrap in its column.</div><div>Next</div><div>Short</div></div>",
      30);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){
          "Name         A value long", "             enough to wrap in",
          "             its column.", "Next         Short", NULL}),
      "100px 1fr: labels in a column, values wrapping beside them (grid-gap)");
  html(
      "<style>.c{display:grid;grid-template-columns:[full-start] minmax(16px,1fr) [content-start] minmax(0,160px) [content-end] minmax(16px,1fr) [full-end]}.c>*{grid-column:content}.c>.w{grid-column:full}</style><div class=c><p>In the middle column.</p><p class=w>Across all of it.</p></div>",
      40);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"          In the middle", "          column.",
                                 "Across all of it.", NULL}),
      "named lines: content in the middle column, full across");
  html(
      "<style>.c{display:grid;grid-template-areas:'head head' 'side main';grid-template-columns:64px 1fr}header{grid-area:head}nav{grid-area:side}main{grid-area:main}</style><div class=c><header>Head</header><nav>Side</nav><main>Main text</main></div>",
      30);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"Head", "Side     Main text", NULL}),
      "areas: the head across both, side and main beside");
  html(
      "<style>.c{display:grid;grid-template-columns:repeat(12,minmax(0,1fr))}.a{grid-column:span 8/span 8}.b{grid-column:span 4/span 4}.f{grid-column:1/-1}</style><div class=c><div class=a>eight</div><div class=b>four</div><div class=f>all</div></div>",
      48);
  CTUI_TEST_ASSERT(lines_are((const char *[]){
                       "eight                           four", "all", NULL}),
                   "spans of twelve shares; 1 / -1 across");
  html(
      "<style>.c{display:grid;grid-template-columns:200px 200px}</style><div class=c><div>first</div><div>second</div></div>",
      30);
  CTUI_TEST_ASSERT(lines_are((const char *[]){"first", "", "second", NULL}),
                   "columns whose least don't fit: one under another");
  html(
      "<style>.c{display:grid;grid-template-columns:repeat(auto-fit,minmax(64px,1fr))}</style><div class=c><div>a</div><div>b</div></div>",
      40);
  CTUI_TEST_ASSERT(lines_are((const char *[]){"a                   b", NULL}),
                   "auto-fit: two items share the whole width");
  html(
      "<style>.c{display:grid;grid-template-columns:1fr 1fr 1fr}.x{grid-column:1}.o{order:-1}</style><div class=c><div>a</div><div class=x>b</div><div>c</div><div class=o>first</div></div>",
      30);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"first     a", "b         c", NULL}),
      "a place behind the cursor starts a row; order first");
  html(
      "<style>.c{display:grid;grid-template:auto / 1fr 2fr}</style><div class=c><div>one</div><div>two</div></div>",
      30);
  CTUI_TEST_ASSERT(lines_are((const char *[]){"one       two", NULL}),
                   "grid-template's columns: 1fr 2fr");
  html(
      "<style>.c{display:grid;grid-template-columns:1fr 1fr}</style><div class=c><div>unbreakablewordnumberone</div><div>b</div></div>",
      30);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"unbreakablewordnumberone b", NULL}),
      "a share never under its widest word");
  html(
      "<style>.c{display:grid;gap:16px}</style><div class=c><div>one</div><div>two</div></div>",
      30);
  CTUI_TEST_ASSERT(lines_are((const char *[]){"one", "", "two", NULL}),
                   "a grid without columns: stacked as before");
  html(
      "<style>.g{display:grid;grid-template-columns:8em 1fr}.c{display:contents}</style><div class=g><main class=c><div>side</div><div><p>one</p><p>two</p></div></main></div>",
      30);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"side             one", "",
                                 "                 two", NULL}),
      "display: contents: its children are the grid's items (a div's paragraphs stay in it)");
  html(
      "<style>.g{display:grid;grid-template-columns:min-content 0 1fr}</style><div class=g><b>logo</b><nav></nav><div>search box</div></div>",
      30);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"logo  search box", NULL}),
      "an empty item keeps its cell: the next one in its own column");
  html(
      "<style>.r{display:flex}.b{display:grid;grid-template-columns:min-content minmax(0,auto) min-content;grid-template-areas:'l t r'}.t{grid-area:t}</style><div class=r><div class=b><span class=t>Go to file</span></div><span>|after</span></div>",
      30);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"Go to file |after", NULL}),
      "a grid measured, then laid out at that: no gaps round empty columns (no wrap)");
  html(
      "<style>.g{display:grid;grid-template-columns:40px 1fr}</style><div class=g><img alt='[avatar]'><span>Name here</span></div>",
      30);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"[[avatar]] Name here", NULL}),
      "a column never under its widest word; a picture's alt text unbroken");
  html(
      "<style>.g{display:grid;grid-template-columns:auto auto;justify-content:center}</style><div class=g><span>a</span><span>b</span></div>",
      20);
  CTUI_TEST_ASSERT(lines_are((const char *[]){"        a b", NULL}),
                   "justify-content: narrower columns centred");
  html(
      "<style>.L{display:grid;--w:80px;grid-template-columns:auto 0 minmax(0,calc(100% - var(--w) - 16px));gap:16px}.s{width:var(--w)}.m{grid-column:2/span 2}</style><div class=L><div class=s>A sidebar of a few words</div><div class=m>Main text beside it</div></div>",
      40);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"A sidebar   Main text beside it", "of a few",
                                 "words", NULL}),
      "GitHub's Layout: an auto column as wide as its item's width, the "
      "main one calc(100%% - the sidebar - the gap)");
  html(
      "<style>.g{display:grid;grid-template-columns:64px 1fr}.w{width:200px}</style><div class=g><div class=w>left side</div><div>right</div></div>",
      40);
  CTUI_TEST_ASSERT(lines_are((const char *[]){"left     right", "side", NULL}),
                   "a fixed column keeps its width, its item's own aside");
}

/* w3: grid rows -- an item spanning rows beside theirs (areas, grid-row,
 * span), placed first when its row is said, aligned in its area; a
 * button's edges round its grid, not items of it */
static void test_grid_rows(void) {
  html(
      "<style>.g{display:grid;grid-template-areas:'side . head' 'side . body';grid-template-columns:12ch 1ch 1fr}.s{grid-area:side}.h{grid-area:head}.b{grid-area:body}</style><div class=g><nav class=s>Side one two three four five six</nav><div class=h>Title</div><div class=b>Body text that goes on for a while to wrap a bit.</div></div>",
      40);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"Side one two  Title",
                                 "three four    Body text that goes on for",
                                 "five six      a while to wrap a bit.", NULL}),
      "MDN's areas: the sidebar beside the title and the body under it");
  html(
      "<style>.g{display:grid;grid-template-columns:1fr 1fr 1fr}.t{grid-row:span 2}</style><div class=g><div class=t>tall one two three four five</div><div>b</div><div>c</div><div>d</div><div>e</div><div>f</div></div>",
      30);
  CTUI_TEST_ASSERT(lines_are((const char *[]){"tall one  b         c",
                                              "two three d         e",
                                              "four five", "f", NULL}),
                   "grid-row: span 2: the next items flow round it");
  html(
      "<style>.g{display:grid;grid-template-columns:1fr 1fr;align-items:center}.t{grid-row:1/3;grid-column:2}</style><div class=g><div>a</div><div class=t>T</div><div>b<br>b2<br>b3</div><div>c</div></div>",
      20);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"a", "b         T", "b2", "b3", "c", NULL}),
      "grid-row: 1 / 3, centred in the two rows' four lines");
  html(
      "<style>.g{display:grid;grid-template-columns:1fr 1fr;row-gap:16px}.x{grid-row:2}</style><div class=g><div class=x>second row</div><div>first</div></div>",
      30);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"first", "", "second row", NULL}),
      "a row said: placed first, the others round it (the gap between)");
  html(
      "<style>.f{display:grid;grid-template-areas:'intro links links' 'socials links links';grid-template-columns:2fr 1fr 1fr}.i{grid-area:intro}.s{grid-area:socials}.l{grid-area:links}</style><div class=f><div class=i>Intro</div><div class=s>Socials</div><div class=l>L1<br>L2<br>L3</div></div>",
      40);
  CTUI_TEST_ASSERT(lines_are((const char *[]){"Intro               L1",
                                              "Socials             L2",
                                              "                    L3", NULL}),
                   "MDN's footer: the links beside intro and socials");
  html(
      "<style>.c{display:grid;grid-template:'s a b' / min-content min-content min-content}.s{grid-area:s;display:none}.x{grid-area:a}.y{grid-area:b}</style><button class=c><span class=s></span><span class=x>X</span><span class=y>Y</span></button>",
      40);
  CTUI_TEST_ASSERT(lines_are((const char *[]){"[ X Y ]", NULL}),
                   "a grid button (GitHub's menu items): its edges round "
                   "its areas, as a flex button's");
}

/* image maps: an <img usemap>'s areas as links under it (Lynx's way) --
 * by alt, else title; a place linked twice once; nohref and unlabelled
 * ones left out; the map found by name or id, before or after the img */
static void test_image_map(void) {
  html("<p><img src=t.png alt=Timeline usemap=#tl></p>"
       "<map name=tl><area href=/w1 coords=1,2,3,4 alt='Windows 1.0'>"
       "<area href=/w95 title='Windows 95'><area href=/w1 alt=again>"
       "<area nohref alt=nothing><area href=/x><area href=/nt target=main "
       "alt=NT></map>",
       60);
  CTUI_TEST_ASSERT(
      lines_are((const char *[]){"[Timeline]",
                                 "map: Windows 1.0 · Windows 95 · NT", NULL}),
      "the areas under the picture, each place once");
  CTUI_TEST_ASSERT(
      g_l.nlinks == 3 && !strcmp(g_l.links[0], "/w1") &&
          !strcmp(g_l.links[1], "/w95") && !strcmp(g_l.links[2], "/nt") &&
          g_l.link_targets && g_l.link_targets[2] &&
          !strcmp(g_l.link_targets[2], "main") && g_l.link_titles[1] &&
          !strcmp(g_l.link_titles[1], "Windows 95"),
      "links to their hrefs, title= and target= kept (%d)", g_l.nlinks);
  html("<map id=m><area href=/a alt=A></map><p>see <img src=x.png alt=X "
       "usemap=#m> here</p>",
       60);
  CTUI_TEST_ASSERT(lines_are((const char *[]){"see [X]", "map: A here", NULL}),
                   "a map before the picture, found by id");
  html("<p><img src=x.png alt=X usemap=#none> <img src=y.png alt=Y "
       "usemap=m></p><map name=m><area href=/a alt=A></map>",
       60);
  CTUI_TEST_ASSERT(lines_are((const char *[]){"[X] [Y]", NULL}) &&
                       g_l.nlinks == 0,
                   "no such map, or usemap without '#': the picture alone");
}

/* calc() in a box's sizes: a percentage less px */
static void test_calc(void) {
  html(
      "<style>.r{display:flex}.a{flex:none;width:calc(100% - 80px)}</style><div class=r><div class=a>one two three four five six</div><div>side</div></div>",
      30);
  CTUI_TEST_ASSERT(lines_are((const char *[]){"one two three four   side",
                                              "five six", NULL}),
                   "width: calc(100%% - 80px) in a row of 30: 20 columns");
}

int main(void) {
  ctui_log_init(E_ALL);
  test_floats();
  test_valign();
  test_inline_blocks();
  test_grid();
  test_grid_rows();
  test_image_map();
  test_calc();
  test_table_spans();
  test_forms();
  test_marker();
  test_app();
  test_outline_box();
  test_quiet_blank();
  test_bridged_button();
  test_side_frames();
  test_button_edges();
  test_page_menus();
  test_blink_marquee();
  test_tall_inline();
  test_md_pictures();
  test_source_links();
  test_link_titles();
  test_n5();
  test_iframes();
  test_list_items_in_a_row();
  test_cell_size();
  test_one_side();
  test_blocks();
  test_lists();
  test_quotes();
  test_inline();
  test_tables();
  test_md_html();
  test_text();
  test_html();
  test_anchors();
  test_reader();
  test_css();
  test_w0();
  test_control_runs();
  test_w2();
  test_chips();
  test_frames();
  test_n4();
  test_github_bits();
  test_fuzzed();
  test_view_decoration();
  test_view();
  test_colours();
  test_source();
  md("", 10);
  CTUI_TEST_ASSERT(g_l.nlines == 0, "an empty text, no lines");
  ctui_wm_markup_lines_free(&g_l);
  return ctui_test_summary();
}
