/* the element tree and CSS (markup/dom.c, css.c, select.c, cascade.c):
 * input = a selector NUL an HTML document
 * NUL a style sheet. The tree's links and offsets checked, the selector
 * matched on every element, and each match's path (dom_path) picking out
 * that element alone; the sheet (and
 * the page's own <style>s, the sheet again for each it links to) cascaded
 * over the tree, the first elements' rules explained (selectors written
 * out); the sheet also as a user's for a page at the selector's text
 * taken as its URL (@-moz-document's blocks judged on it). */
#include "fuzz.h"

#include "markup/css.h"
#include "markup/dom.h"

#include "json/buf.h"

static void check_tree(const CMARKUP_DOM *d) {
  FUZZ_CHECK(d->nnodes >= 1 && d->nodes[0].parent == -1, "the document");
  for (int i = 0; i < d->nnodes; i++) {
    const CMARKUP_DOM_NODE *n = &d->nodes[i];
    FUZZ_CHECK((size_t)n->off + n->len <= d->len, "node %d past the end", i);
    FUZZ_CHECK(i == 0 || (n->parent >= 0 && n->parent < i),
               "node %d's parent %d", i, n->parent);
    FUZZ_CHECK(n->next < 0 || d->nodes[n->next].prev == i, "node %d's next", i);
    FUZZ_CHECK(n->first < 0 || d->nodes[n->first].parent == i,
               "node %d's first child", i);
    FUZZ_CHECK(n->attr + n->nattr <= (uint32_t)d->nattrs, "node %d's attrs", i);
    FUZZ_CHECK(n->name < d->pool.len, "node %d's name", i);
  }
  for (int a = 0; a < d->nattrs; a++) {
    FUZZ_CHECK((size_t)d->attrs[a].raw + d->attrs[a].raw_len <= d->len,
               "attribute %d's value", a);
  }
}

/* every linked or imported sheet is the input's (not NUL-terminated) */
typedef struct {
  const char *s;
  size_t n;
} LINKED;

static const char *linked_get(void *ctx, const char *from, const char *href,
                              size_t *len, const char **url) {
  const LINKED *l = ctx;
  (void)from;
  FUZZ_CHECK(href && *href, "a linked sheet without an href");
  *len = l->n;
  *url = href;
  return l->s;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  const uint8_t *nul = memchr(data, 0, size);
  size_t sl = nul ? (size_t)(nul - data) : size;
  if (sl > 512) {
    return 0;
  }
  char *sel = malloc(sl + 1);
  memcpy(sel, data, sl);
  sel[sl] = '\0';
  const uint8_t *rest = nul ? nul + 1 : data + size;
  size_t rl = (size_t)(data + size - rest);
  const uint8_t *nul2 = memchr(rest, 0, rl);
  size_t hl = nul2 ? (size_t)(nul2 - rest) : rl;
  char *html = malloc(hl ? hl : 1);
  memcpy(html, rest, hl);
  size_t cl = nul2 ? rl - hl - 1 : 0;
  char *css = malloc(cl ? cl : 1);
  memcpy(css, nul2 ? nul2 + 1 : rest, cl);
  CMARKUP_DOM *d = cmarkup_dom_parse(html, hl);
  free(html);
  if (d) {
    check_tree(d);
    CMARKUP_CSS_MEDIA m = {.width = 640, .height = 400};
    CMARKUP_CSS_SHEET *sh[2] = {cmarkup_css_page_sheet(d, &m),
                                cmarkup_css_sheet_parse_doc(css, cl, &m, sel)};
    LINKED l = {css, cl};
    CMARKUP_CSS_SHEET **all = NULL;
    int na = cmarkup_css_page_sheets(
        d, &m, &(CMARKUP_CSS_LINKED){.get = linked_get, .ctx = &l}, &all);
    CMARKUP_CSS_STYLES st;
    if (na >= 0 && cmarkup_css_cascade(d, all, na, &m, &st) == 0) {
      FUZZ_CHECK(st.n == d->nnodes, "styles (linked) for %d of %d nodes", st.n,
                 d->nnodes);
      cmarkup_css_styles_free(&st);
    }
    /* the dev console's Styles for the first few elements */
    for (int e = 1, k = 0; na >= 0 && e < d->nnodes && k < 3; e++) {
      if (d->nodes[e].type == CMARKUP_DOM_ELEM) {
        CTUI_BUF why = {0};
        FUZZ_CHECK(cmarkup_css_explain(d, all, na, &m, e, &why) == 0,
                   "no explanation for element %d", e);
        free(why.s);
        k++;
      }
    }
    cmarkup_css_sheets_free(all, na > 0 ? na : 0);
    if (cmarkup_css_cascade(d, sh, 2, &m, &st) == 0) {
      FUZZ_CHECK(st.n == d->nnodes, "styles for %d of %d nodes", st.n,
                 d->nnodes);
      for (int i = 0; i < st.n; i++) {
        FUZZ_CHECK(st.el[i].before < st.text.len &&
                       st.el[i].after < st.text.len &&
                       st.el[i].display <= CMARKUP_CSS_NONE,
                   "node %d's style", i);
      }
      cmarkup_css_styles_free(&st);
    }
    cmarkup_css_sheet_free(sh[0]);
    cmarkup_css_sheet_free(sh[1]);
  }
  free(css);
  char err[256];
  CMARKUP_CSS_SEL *s = cmarkup_css_sel_parse(sel, err, sizeof err);
  if (s == NULL) {
    FUZZ_CHECK(err[0], "a refused selector without a reason");
  }
  if (s && d) {
    int *m;
    int n = cmarkup_css_select(s, d, 0, &m);
    for (int i = 0; i < n && i < 16; i++) {
      FUZZ_CHECK(cmarkup_css_sel_match(s, d, m[i]), "a match that isn't");
      CTUI_BUF b = {0};
      cmarkup_dom_path(d, m[i], &b);
      CMARKUP_CSS_SEL *p =
          cmarkup_css_sel_parse(b.s ? b.s : "", err, sizeof err);
      FUZZ_CHECK(p, "path %s doesn't parse: %s", b.s, err);
      int *pm;
      int k = cmarkup_css_select(p, d, 0, &pm);
      FUZZ_CHECK(k == 1 && pm[0] == m[i], "path %s: %d matches", b.s, k);
      free(pm);
      cmarkup_css_sel_free(p);
      free(b.s);
    }
    free(m);
  }
  cmarkup_css_sel_free(s);
  cmarkup_dom_free(d);
  free(sel);
  return 0;
}
