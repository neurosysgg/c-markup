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

/* word one of cur's blank-separated words (any case) */
static int word_in(const char *cur, const char *word) {
  size_t word_len = strlen(word);
  while (*cur) {
    cur += strspn(cur, " \t\n\r\f");
    size_t len = strcspn(cur, " \t\n\r\f");

    if (len == word_len && !strncasecmp(cur, word, word_len)) {
      return 1;
    }

    cur += len;
  }

  return 0;
}

/* a <style> or <link> dom's page takes its sheet from: 1 = a <style>, 2 = a
 * linked sheet, 0 = neither (another type, media that doesn't match, an
 * alternate or disabled sheet) */
static int sheet_el(const CMARKUP_DOM *dom, int elem,
                    const CMARKUP_CSS_MEDIA *media) {
  if (dom->nodes[elem].type != CMARKUP_DOM_ELEM) {
    return 0;
  }

  const char *name = cmarkup_dom_name(dom, elem);
  int kind = !strcmp(name, "style") ? 1 : !strcmp(name, "link") ? 2 : 0;

  if (kind == 2) {
    const char *rel = cmarkup_dom_attr(dom, elem, "rel");
    const char *href = cmarkup_dom_attr(dom, elem, "href");

    if (!rel || !href || !*href || !word_in(rel, "stylesheet") ||
        word_in(rel, "alternate") || cmarkup_dom_attr(dom, elem, "disabled")) {
      return 0;
    }
  }

  const char *type = cmarkup_dom_attr(dom, elem, "type");
  const char *media_attr = cmarkup_dom_attr(dom, elem, "media");

  if (!kind || (type && *type && strcasecmp(type, "text/css")) ||
      (media_attr &&
       !cmarkup_css_media_match(media_attr, strlen(media_attr), media))) {
    return 0;
  }

  return kind;
}

/* a <style>'s text onto buf */
static void style_text(const CMARKUP_DOM *dom, int elem, CTUI_BUF *buf) {
  for (int child = dom->nodes[elem].first; child >= 0;
       child = dom->nodes[child].next) {
    if (dom->nodes[child].type == CMARKUP_DOM_TEXT) {
      size_t len;
      const char *text = cmarkup_dom_chars(dom, child, &len);

      ctui_buf_add(buf, text, len);
    }
  }

  ctui_buf_add(buf, "\n", 1);
}

CMARKUP_CSS_SHEET *cmarkup_css_page_sheet(const CMARKUP_DOM *dom,
                                          const CMARKUP_CSS_MEDIA *media) {
  CMARKUP_CSS_MEDIA viewport =
      media ? *media : (CMARKUP_CSS_MEDIA){.width = 640, .height = 400};
  CTUI_BUF all = {0};

  for (int elem = cmarkup_dom_next(dom, 0, 0, 0); elem >= 0;
       elem = cmarkup_dom_next(dom, elem, 0, 0)) {
    if (sheet_el(dom, elem, &viewport) == 1) {
      style_text(dom, elem, &all);
    }
  }

  if (!all.s) {
    return NULL;
  }

  CMARKUP_CSS_SHEET *sheet = cmarkup_css_sheet_parse(all.s, all.len, media);
  free(all.s);
  return sheet;
}

/* @import chains followed this deep, this many imported sheets a page */
#define IMPORT_DEPTH 8
#define IMPORT_MAX 64

/* the page's sheets as they're gathered */
typedef struct {
  CMARKUP_CSS_SHEET **list;
  int n, cap;
  int imported;
  const CMARKUP_CSS_MEDIA *media;
  const CMARKUP_CSS_LINKED *linked;
  const char *chain[IMPORT_DEPTH]; /* the importing sheets' URLs */
} GATHER;

/* sheet onto the list (NULL: nothing); -1 without memory (sheet freed) */
static int sheets_add(GATHER *gather, CMARKUP_CSS_SHEET *sheet) {
  if (!sheet) {
    return 0;
  }

  if (gather->n == gather->cap) {
    int cap = gather->cap ? gather->cap * 2 : 8;
    CMARKUP_CSS_SHEET **grown =
        realloc(gather->list, sizeof *grown * (size_t)cap);

    if (!grown) {
      cmarkup_css_sheet_free(sheet);
      return -1;
    }

    gather->list = grown;
    gather->cap = cap;
  }

  gather->list[gather->n++] = sheet;
  return 0;
}

static int sheet_gather(GATHER *gather, const char *text, size_t len,
                        const char *from, int depth);

/* sheet's imports (it came from from; NULL = the page), then sheet, onto the
 * list: what an @import brings comes before the rules after it */
static int imports_then(GATHER *gather, CMARKUP_CSS_SHEET *sheet,
                        const char *from, int depth) {
  if (depth < IMPORT_DEPTH) {
    gather->chain[depth] = from;
  }

  for (int i = 0; i < sheet->nimports && gather->linked &&
                  depth < IMPORT_DEPTH && gather->imported < IMPORT_MAX;
       i++) {
    size_t len = 0;
    const char *url = NULL;
    const char *text =
        gather->linked->get(gather->linked->ctx, from,
                            sheet->pool.s + sheet->imports[i], &len, &url);

    /* a sheet importing itself, or one that imports it */
    for (int k = 0; text && url && k <= depth; k++) {
      text = gather->chain[k] && !strcmp(gather->chain[k], url) ? NULL : text;
    }

    if (text) {
      gather->imported++;
      if (sheet_gather(gather, text, len, url, depth + 1) != 0) {
        cmarkup_css_sheet_free(sheet);
        return -1;
      }
    }
  }

  return sheets_add(gather, sheet);
}

/* text's sheet, imports first, onto the list */
static int sheet_gather(GATHER *gather, const char *text, size_t len,
                        const char *from, int depth) {
  CMARKUP_CSS_SHEET *sheet = cmarkup_css_sheet_parse(text, len, gather->media);
  if (sheet && from) {
    sheet->where = strdup(from);
  }

  return sheet ? imports_then(gather, sheet, from, depth) : -1;
}

/* the <style>s gathered so far as one sheet onto the list */
static int styles_flush(GATHER *gather, CTUI_BUF *buf) {
  if (!buf->s) {
    return 0;
  }

  int rc = sheet_gather(gather, buf->s, buf->len, NULL, 0);
  free(buf->s);
  *buf = (CTUI_BUF){0};

  return rc;
}

/* an @import in text[0..len), any case */
static int has_import(const char *text, size_t len) {
  for (size_t i = 0; i + 7 <= len; i++) {
    if (text[i] == '@' && !strncasecmp(text + i + 1, "import", 6)) {
      return 1;
    }
  }

  return 0;
}

int cmarkup_css_page_sheets(const CMARKUP_DOM *dom,
                            const CMARKUP_CSS_MEDIA *media,
                            const CMARKUP_CSS_LINKED *linked,
                            CMARKUP_CSS_SHEET ***out) {
  CMARKUP_CSS_MEDIA viewport =
      media ? *media : (CMARKUP_CSS_MEDIA){.width = 640, .height = 400};
  GATHER gather = {.media = &viewport, .linked = linked};
  int rc = 0;
  CTUI_BUF styles = {0};

  for (int elem = cmarkup_dom_next(dom, 0, 0, 0); elem >= 0 && rc == 0;
       elem = cmarkup_dom_next(dom, elem, 0, 0)) {
    int kind = sheet_el(dom, elem, &viewport);
    if (kind == 1) {
      /* <style>s in a row are one sheet, but one with an @import starts
       * its own (an @import only counts at a sheet's top) */
      CTUI_BUF one = {0};
      style_text(dom, elem, &one);

      if (one.s && has_import(one.s, one.len)) {
        rc = styles_flush(&gather, &styles);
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
            ? linked->get(linked->ctx, NULL,
                          cmarkup_dom_attr(dom, elem, "href"), &len, &url)
            : NULL;

    if (!text) {
      continue;
    }

    /* each sheet its own: one cut short can't swallow the next */
    rc = styles_flush(&gather, &styles);
    if (rc == 0) {
      rc = sheet_gather(&gather, text, len, url, 0);
    }
  }

  if (rc == 0) {
    rc = styles_flush(&gather, &styles);
  }

  for (int i = 0; rc == 0 && linked && linked->user && i < IMPORT_MAX; i++) {
    size_t user_len = 0;
    const char *name = NULL;
    const char *page = NULL;
    const char *text = linked->user(linked->ctx, i, &user_len, &name, &page);

    if (!text) {
      break;
    }

    CMARKUP_CSS_SHEET *sheet =
        cmarkup_css_sheet_parse_doc(text, user_len, &viewport, page);
    if (sheet) {
      char where[300];
      snprintf(where, sizeof where, "your style: %s", name ? name : "?");
      sheet->where = strdup(where);
    }

    rc = sheet ? sheets_add(&gather, sheet) : -1;
  }

  size_t hide_len = 0;
  const char *hide = rc == 0 && linked && linked->hide
                         ? linked->hide(linked->ctx, dom, &hide_len)
                         : NULL;

  if (hide) {
    CMARKUP_CSS_SHEET *sheet =
        cmarkup_css_sheet_parse(hide, hide_len, &viewport);
    if (sheet) {
      sheet->user = 1;
      sheet->where = strdup("the filter lists' element hiding");
    }

    rc = sheet ? sheets_add(&gather, sheet) : -1;
  }

  free(styles.s);
  if (rc != 0) {
    cmarkup_css_sheets_free(gather.list, gather.n);
    *out = NULL;
    return -1;
  }

  *out = gather.list;
  return gather.n;
}

void cmarkup_css_sheets_free(CMARKUP_CSS_SHEET **sheets, int nsheets) {
  for (int i = 0; i < nsheets; i++) {
    cmarkup_css_sheet_free(sheets[i]);
  }

  free(sheets);
}
