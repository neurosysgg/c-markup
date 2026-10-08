/* strncasecmp, strndup are POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/css_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* A page's style sheets (css.h): its <style>s and the sheets it links to,
 * each after those it @imports, in the page's order -- what the cascade
 * (cascade.c) takes. */

/* word one of v's blank-separated words (any case) */
static int word_in(const char *v, const char *word) {
  size_t k = strlen(word);
  while (*v) {
    v += strspn(v, " \t\n\r\f");
    size_t n = strcspn(v, " \t\n\r\f");
    if (n == k && !strncasecmp(v, word, k)) {
      return 1;
    }
    v += n;
  }
  return 0;
}

/* a <style> or <link> d's page takes its sheet from: 1 = a <style>, 2 = a
 * linked sheet, 0 = neither (another type, media that doesn't match, an
 * alternate or disabled sheet) */
static int sheet_el(const CTUI_WM_DOM *d, int e, const CTUI_WM_CSS_MEDIA *m) {
  if (d->nodes[e].type != CTUI_WM_DOM_ELEM) {
    return 0;
  }
  const char *nm = ctui_wm_dom_name(d, e);
  int kind = !strcmp(nm, "style") ? 1 : !strcmp(nm, "link") ? 2 : 0;
  if (kind == 2) {
    const char *rel = ctui_wm_dom_attr(d, e, "rel");
    const char *href = ctui_wm_dom_attr(d, e, "href");
    if (!rel || !href || !*href || !word_in(rel, "stylesheet") ||
        word_in(rel, "alternate") || ctui_wm_dom_attr(d, e, "disabled")) {
      return 0;
    }
  }
  const char *type = ctui_wm_dom_attr(d, e, "type");
  const char *med = ctui_wm_dom_attr(d, e, "media");
  if (!kind || (type && *type && strcasecmp(type, "text/css")) ||
      (med && !ctui_wm_css_media_match(med, strlen(med), m))) {
    return 0;
  }
  return kind;
}

/* a <style>'s text onto b */
static void style_text(const CTUI_WM_DOM *d, int e, CTUI_BUF *b) {
  for (int t = d->nodes[e].first; t >= 0; t = d->nodes[t].next) {
    if (d->nodes[t].type == CTUI_WM_DOM_TEXT) {
      size_t n;
      const char *s = ctui_wm_dom_chars(d, t, &n);
      ctui_buf_add(b, s, n);
    }
  }
  ctui_buf_add(b, "\n", 1);
}

CTUI_WM_CSS_SHEET *ctui_wm_css_page_sheet(const CTUI_WM_DOM *d,
                                          const CTUI_WM_CSS_MEDIA *media) {
  CTUI_WM_CSS_MEDIA m =
      media ? *media : (CTUI_WM_CSS_MEDIA){.width = 640, .height = 400};
  CTUI_BUF all = {0};
  for (int e = ctui_wm_dom_next(d, 0, 0, 0); e >= 0;
       e = ctui_wm_dom_next(d, e, 0, 0)) {
    if (sheet_el(d, e, &m) == 1) {
      style_text(d, e, &all);
    }
  }
  if (!all.s) {
    return NULL;
  }
  CTUI_WM_CSS_SHEET *sh = ctui_wm_css_sheet_parse(all.s, all.len, media);
  free(all.s);
  return sh;
}

/* @import chains followed this deep, this many imported sheets a page */
#define IMPORT_DEPTH 8
#define IMPORT_MAX 64

/* the page's sheets as they're gathered */
typedef struct {
  CTUI_WM_CSS_SHEET **list;
  int n, cap;
  int imported;
  const CTUI_WM_CSS_MEDIA *media;
  const CTUI_WM_CSS_LINKED *linked;
  const char *chain[IMPORT_DEPTH]; /* the importing sheets' URLs */
} GATHER;

/* sh onto the list (NULL: nothing); -1 without memory (sh freed) */
static int sheets_add(GATHER *g, CTUI_WM_CSS_SHEET *sh) {
  if (!sh) {
    return 0;
  }
  if (g->n == g->cap) {
    int c = g->cap ? g->cap * 2 : 8;
    CTUI_WM_CSS_SHEET **l = realloc(g->list, sizeof *l * (size_t)c);
    if (!l) {
      ctui_wm_css_sheet_free(sh);
      return -1;
    }
    g->list = l;
    g->cap = c;
  }
  g->list[g->n++] = sh;
  return 0;
}

static int sheet_gather(GATHER *g, const char *text, size_t len,
                        const char *from, int depth);

/* sh's imports (sh got from from; NULL = the page), then sh, onto the
 * list: what an @import brings comes before the rules after it */
static int imports_then(GATHER *g, CTUI_WM_CSS_SHEET *sh, const char *from,
                        int depth) {
  if (depth < IMPORT_DEPTH) {
    g->chain[depth] = from;
  }
  for (int i = 0; i < sh->nimports && g->linked && depth < IMPORT_DEPTH &&
                  g->imported < IMPORT_MAX;
       i++) {
    size_t len = 0;
    const char *url = NULL;
    const char *text = g->linked->get(g->linked->ctx, from,
                                      sh->pool.s + sh->imports[i], &len, &url);
    /* a sheet importing itself, or one that imports it */
    for (int k = 0; text && url && k <= depth; k++) {
      text = g->chain[k] && !strcmp(g->chain[k], url) ? NULL : text;
    }
    if (text) {
      g->imported++;
      if (sheet_gather(g, text, len, url, depth + 1) != 0) {
        ctui_wm_css_sheet_free(sh);
        return -1;
      }
    }
  }
  return sheets_add(g, sh);
}

/* text's sheet, imports first, onto the list */
static int sheet_gather(GATHER *g, const char *text, size_t len,
                        const char *from, int depth) {
  CTUI_WM_CSS_SHEET *sh = ctui_wm_css_sheet_parse(text, len, g->media);
  if (sh && from) {
    sh->where = strdup(from);
  }
  return sh ? imports_then(g, sh, from, depth) : -1;
}

/* the <style>s gathered so far as one sheet onto the list */
static int styles_flush(GATHER *g, CTUI_BUF *b) {
  if (!b->s) {
    return 0;
  }
  int rc = sheet_gather(g, b->s, b->len, NULL, 0);
  free(b->s);
  *b = (CTUI_BUF){0};
  return rc;
}

/* an @import in s[0..n), any case */
static int has_import(const char *s, size_t n) {
  for (size_t i = 0; i + 7 <= n; i++) {
    if (s[i] == '@' && !strncasecmp(s + i + 1, "import", 6)) {
      return 1;
    }
  }
  return 0;
}

int ctui_wm_css_page_sheets(const CTUI_WM_DOM *d,
                            const CTUI_WM_CSS_MEDIA *media,
                            const CTUI_WM_CSS_LINKED *linked,
                            CTUI_WM_CSS_SHEET ***out) {
  CTUI_WM_CSS_MEDIA m =
      media ? *media : (CTUI_WM_CSS_MEDIA){.width = 640, .height = 400};
  GATHER g = {.media = &m, .linked = linked};
  int rc = 0;
  CTUI_BUF styles = {0};
  for (int e = ctui_wm_dom_next(d, 0, 0, 0); e >= 0 && rc == 0;
       e = ctui_wm_dom_next(d, e, 0, 0)) {
    int kind = sheet_el(d, e, &m);
    if (kind == 1) {
      /* <style>s in a row are one sheet, but one with an @import starts
       * its own (an @import only counts at a sheet's top) */
      CTUI_BUF one = {0};
      style_text(d, e, &one);
      if (one.s && has_import(one.s, one.len)) {
        rc = styles_flush(&g, &styles);
      }
      if (one.s) {
        ctui_buf_add(&styles, one.s, one.len);
      }
      free(one.s);
      continue;
    }
    size_t len = 0;
    const char *url = NULL;
    const char *text =
        kind == 2 && linked
            ? linked->get(linked->ctx, NULL, ctui_wm_dom_attr(d, e, "href"),
                          &len, &url)
            : NULL;
    if (!text) {
      continue;
    }
    /* each sheet its own: one cut short can't swallow the next */
    rc = styles_flush(&g, &styles);
    if (rc == 0) {
      rc = sheet_gather(&g, text, len, url, 0);
    }
  }
  if (rc == 0) {
    rc = styles_flush(&g, &styles);
  }
  for (int i = 0; rc == 0 && linked && linked->user && i < IMPORT_MAX; i++) {
    size_t un = 0;
    const char *name = NULL, *page = NULL;
    const char *text = linked->user(linked->ctx, i, &un, &name, &page);
    if (!text) {
      break;
    }
    CTUI_WM_CSS_SHEET *sh = ctui_wm_css_sheet_parse_doc(text, un, &m, page);
    if (sh) {
      char where[300];
      snprintf(where, sizeof where, "your style: %s", name ? name : "?");
      sh->where = strdup(where);
    }
    rc = sh ? sheets_add(&g, sh) : -1;
  }
  size_t hn = 0;
  const char *hide = rc == 0 && linked && linked->hide
                         ? linked->hide(linked->ctx, d, &hn)
                         : NULL;
  if (hide) {
    CTUI_WM_CSS_SHEET *sh = ctui_wm_css_sheet_parse(hide, hn, &m);
    if (sh) {
      sh->user = 1;
      sh->where = strdup("the filter lists' element hiding");
    }
    rc = sh ? sheets_add(&g, sh) : -1;
  }
  free(styles.s);
  if (rc != 0) {
    ctui_wm_css_sheets_free(g.list, g.n);
    *out = NULL;
    return -1;
  }
  *out = g.list;
  return g.n;
}

void ctui_wm_css_sheets_free(CTUI_WM_CSS_SHEET **sheets, int n) {
  for (int i = 0; i < n; i++) {
    ctui_wm_css_sheet_free(sheets[i]);
  }
  free(sheets);
}
