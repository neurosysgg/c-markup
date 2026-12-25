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

static void check_tree(const CMARKUP_DOM *dom) {
  FUZZ_CHECK(dom->nnodes >= 1 && dom->nodes[0].parent == -1, "the document");
  for (int i = 0; i < dom->nnodes; i++) {
    const CMARKUP_DOM_NODE *record = &dom->nodes[i];
    FUZZ_CHECK((size_t)record->off + record->len <= dom->len,
               "node %d past the end", i);
    FUZZ_CHECK(i == 0 || (record->parent >= 0 && record->parent < i),
               "node %d's parent %d", i, record->parent);
    FUZZ_CHECK(record->next < 0 || dom->nodes[record->next].prev == i,
               "node %d's next", i);
    FUZZ_CHECK(record->first < 0 || dom->nodes[record->first].parent == i,
               "node %d's first child", i);
    FUZZ_CHECK(record->attr + record->nattr <= (uint32_t)dom->nattrs,
               "node %d's attrs", i);
    FUZZ_CHECK(record->name < dom->pool.len, "node %d's name", i);
  }

  for (int i = 0; i < dom->nattrs; i++) {
    FUZZ_CHECK((size_t)dom->attrs[i].raw + dom->attrs[i].raw_len <= dom->len,
               "attribute %d's value", i);
  }
}

/* every linked or imported sheet is the input's (not NUL-terminated) */
typedef struct {
  const char *s;
  size_t n;
} LINKED;

static const char *linked_get(void *ctx, const char *from, const char *href,
                              size_t *len, const char **url) {
  const LINKED *linked = ctx;
  (void)from;
  FUZZ_CHECK(href && *href, "a linked sheet without an href");
  *len = linked->n;
  *url = href;

  return linked->s;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  const uint8_t *nul = memchr(data, 0, size);
  size_t sel_len = nul ? (size_t)(nul - data) : size;

  if (sel_len > 512) {
    return 0;
  }

  char *sel = malloc(sel_len + 1);
  memcpy(sel, data, sel_len);
  sel[sel_len] = '\0';
  const uint8_t *rest = nul ? nul + 1 : data + size;
  size_t rest_len = (size_t)(data + size - rest);
  const uint8_t *second_nul = memchr(rest, 0, rest_len);
  size_t html_len = second_nul ? (size_t)(second_nul - rest) : rest_len;
  char *html = malloc(html_len ? html_len : 1);
  memcpy(html, rest, html_len);
  size_t css_len = second_nul ? rest_len - html_len - 1 : 0;
  char *css = malloc(css_len ? css_len : 1);
  memcpy(css, second_nul ? second_nul + 1 : rest, css_len);
  CMARKUP_DOM *dom = cmarkup_dom_parse(html, html_len);

  free(html);
  if (dom) {
    check_tree(dom);
    CMARKUP_CSS_MEDIA media = {.width = 640, .height = 400};
    CMARKUP_CSS_SHEET *sheets[2] = {
        cmarkup_css_page_sheet(dom, &media),
        cmarkup_css_sheet_parse_doc(css, css_len, &media, sel)};
    LINKED linked = {css, css_len};
    CMARKUP_CSS_SHEET **all = NULL;
    int nsheets = cmarkup_css_page_sheets(
        dom, &media, &(CMARKUP_CSS_LINKED){.get = linked_get, .ctx = &linked},
        &all);
    CMARKUP_CSS_STYLES styles;

    if (nsheets >= 0 &&
        cmarkup_css_cascade(dom, all, nsheets, &media, &styles) == 0) {
      FUZZ_CHECK(styles.n == dom->nnodes, "styles (linked) for %d of %d nodes",
                 styles.n, dom->nnodes);
      cmarkup_css_styles_free(&styles);
    }

    /* the dev console's Styles for the first few elements */
    for (int elem = 1, shown = 0;
         nsheets >= 0 && elem < dom->nnodes && shown < 3; elem++) {
      if (dom->nodes[elem].type == CMARKUP_DOM_ELEM) {
        CTUI_BUF why = {0};
        FUZZ_CHECK(cmarkup_css_explain(dom, all, nsheets, &media, elem, &why) ==
                       0,
                   "no explanation for element %d", elem);
        free(why.s);
        shown++;
      }
    }

    cmarkup_css_sheets_free(all, nsheets > 0 ? nsheets : 0);
    if (cmarkup_css_cascade(dom, sheets, 2, &media, &styles) == 0) {
      FUZZ_CHECK(styles.n == dom->nnodes, "styles for %d of %d nodes", styles.n,
                 dom->nnodes);
      for (int i = 0; i < styles.n; i++) {
        FUZZ_CHECK(styles.el[i].before < styles.text.len &&
                       styles.el[i].after < styles.text.len &&
                       styles.el[i].display <= CMARKUP_CSS_NONE,
                   "node %d's style", i);
      }

      cmarkup_css_styles_free(&styles);
    }

    cmarkup_css_sheet_free(sheets[0]);
    cmarkup_css_sheet_free(sheets[1]);
  }

  free(css);
  char err[256];
  CMARKUP_CSS_SEL *parsed = cmarkup_css_sel_parse(sel, err, sizeof err);

  if (parsed == NULL) {
    FUZZ_CHECK(err[0], "a refused selector without a reason");
  }

  if (parsed && dom) {
    int *matches;
    int nmatches = cmarkup_css_select(parsed, dom, 0, &matches);

    for (int i = 0; i < nmatches && i < 16; i++) {
      FUZZ_CHECK(cmarkup_css_sel_match(parsed, dom, matches[i]),
                 "a match that isn't");
      CTUI_BUF buf = {0};
      cmarkup_dom_path(dom, matches[i], &buf);
      CMARKUP_CSS_SEL *path_sel =
          cmarkup_css_sel_parse(buf.s ? buf.s : "", err, sizeof err);
      FUZZ_CHECK(path_sel, "path %s doesn't parse: %s", buf.s, err);
      int *path_matches;
      int npath = cmarkup_css_select(path_sel, dom, 0, &path_matches);

      FUZZ_CHECK(npath == 1 && path_matches[0] == matches[i],
                 "path %s: %d matches", buf.s, npath);
      free(path_matches);
      cmarkup_css_sel_free(path_sel);
      free(buf.s);
    }

    free(matches);
  }

  cmarkup_css_sel_free(parsed);
  cmarkup_dom_free(dom);
  free(sel);

  return 0;
}
