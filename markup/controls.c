/* strcasecmp is POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/html_internal.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* The elements HTML draws whole rather than walking into (w0): form
 * controls as what they show -- [ text… ], ☑, (•), [ choice ▾ ], [ Go ] --
 * video, audio and frames as a link line, an svg as its <title>. */

void ctui_wm_markup_html_word(MU_HTML *h, const char *s, size_t n, int role) {
  int keep = h->role;
  h->role = role;
  ctui_wm_markup_html_text(h, s, n);
  h->role = keep;
}

/* an attribute as written (entities and all), NULL if it has none */
static const char *raw_attr(const CTUI_WM_DOM *d, int e, const char *name,
                            size_t *len) {
  const CTUI_WM_DOM_NODE *n = &d->nodes[e];
  for (uint32_t a = n->attr; a < n->attr + n->nattr; a++) {
    if (!strcmp(d->pool.s + d->attrs[a].name, name)) {
      *len = d->attrs[a].raw_len;
      return d->src + d->attrs[a].raw;
    }
  }
  return NULL;
}

/* the first child element named name, -1 if none */
static int child_named(const CTUI_WM_DOM *d, int e, const char *name) {
  for (int c = d->nodes[e].first; c >= 0; c = d->nodes[c].next) {
    if (!strcmp(ctui_wm_dom_name(d, c), name)) {
      return c;
    }
  }
  return -1;
}

/* a link line for what can't be shown (a frame, a video): "[label]"
 * linking to url */
static void media_link(MU_HTML *h, const char *label, const char *url, size_t len) {
  int keep = h->link;
  if (!h->space && h->leaf) {
    ctui_wm_markup_html_add(h, " ", 1);
  }
  if (url && len) {
    h->link = ctui_wm_markup_link(h->m, url, len);
  }
  ctui_wm_markup_html_word(h, label, strlen(label), h->link >= 0 ? -1 : CTUI_WM_MARKUP_DIM);
  h->link = keep;
}

int ctui_wm_markup_html_replaced(MU_HTML *h, const CTUI_WM_DOM *d, int e) {
  const char *nm = ctui_wm_dom_name(d, e);
  size_t n;
  const char *v;
  CTUI_WM_BUF b = {0};
  if (!strcmp(nm, "input")) {
    const char *type = ctui_wm_dom_attr(d, e, "type");
    type = type ? type : "text";
    const char *val = ctui_wm_dom_attr(d, e, "value");
    if (!strcasecmp(type, "hidden")) {
      return 1;
    }
    if (!h->space && h->leaf) {
      ctui_wm_markup_html_add(h, " ", 1);
    }
    if (!strcasecmp(type, "checkbox")) {
      v = ctui_wm_dom_attr(d, e, "checked") ? "☑" : "☐";
      ctui_wm_markup_html_word(h, v, strlen(v), CTUI_WM_MARKUP_MARK);
    } else if (!strcasecmp(type, "radio")) {
      v = ctui_wm_dom_attr(d, e, "checked") ? "(•)" : "( )";
      ctui_wm_markup_html_word(h, v, strlen(v), CTUI_WM_MARKUP_MARK);
    } else if (!strcasecmp(type, "submit") || !strcasecmp(type, "button") ||
               !strcasecmp(type, "reset") || !strcasecmp(type, "image") ||
               !strcasecmp(type, "file")) {
      const char *label =
          val && *val                  ? val
          : !strcasecmp(type, "reset") ? "Reset"
          : !strcasecmp(type, "file")  ? "Choose a file"
          : !strcasecmp(type, "image") && ctui_wm_dom_attr(d, e, "alt")
              ? ctui_wm_dom_attr(d, e, "alt")
              : "Submit";
      ctui_wm_buf_printf(&b, "[ %s ]", label);
      ctui_wm_markup_html_word(h, b.s, b.len, CTUI_WM_MARKUP_MARK);
    } else {
      const char *ph = ctui_wm_dom_attr(d, e, "placeholder");
      int empty = !val || !*val;
      int secret = !strcasecmp(type, "password");
      ctui_wm_buf_printf(&b, "[ %s%s ]",
                         empty    ? (ph ? ph : "")
                         : secret ? "••••"
                                  : val,
                         empty ? "…" : "");
      ctui_wm_markup_html_word(h, b.s, b.len, empty ? CTUI_WM_MARKUP_DIM : CTUI_WM_MARKUP_MARK);
    }
  } else if (!strcmp(nm, "select")) {
    /* the chosen option (the first without one) */
    int pick = -1;
    for (int c = e; (c = ctui_wm_dom_next(d, c, e, 0)) >= 0;) {
      if (!strcmp(ctui_wm_dom_name(d, c), "option") &&
          (pick < 0 || ctui_wm_dom_attr(d, c, "selected"))) {
        int sel = ctui_wm_dom_attr(d, c, "selected") != NULL;
        pick = c;
        if (sel) {
          break;
        }
      }
    }
    if (!h->space && h->leaf) {
      ctui_wm_markup_html_add(h, " ", 1);
    }
    ctui_wm_buf_add(&b, "[ ", 2);
    if (pick >= 0) {
      ctui_wm_dom_text(d, pick, &b, 60);
    }
    ctui_wm_buf_add(&b, " ▾ ]", strlen(" ▾ ]"));
    ctui_wm_markup_html_word(h, b.s, b.len, CTUI_WM_MARKUP_MARK);
  } else if (!strcmp(nm, "textarea")) {
    const char *ph = ctui_wm_dom_attr(d, e, "placeholder");
    ctui_wm_buf_add(&b, "[ ", 2);
    ctui_wm_dom_text(d, e, &b, 60);
    int empty = b.len == 2;
    if (empty && ph) {
      ctui_wm_buf_printf(&b, "%s…", ph);
    }
    ctui_wm_buf_add(&b, " ]", 2);
    if (!h->space && h->leaf) {
      ctui_wm_markup_html_add(h, " ", 1);
    }
    ctui_wm_markup_html_word(h, b.s, b.len, empty ? CTUI_WM_MARKUP_DIM : CTUI_WM_MARKUP_MARK);
  } else if (!strcmp(nm, "video") || !strcmp(nm, "audio")) {
    v = raw_attr(d, e, "src", &n);
    int src = child_named(d, e, "source");
    if (!v && src >= 0) {
      v = raw_attr(d, src, "src", &n);
    }
    const char *title = ctui_wm_dom_attr(d, e, "title");
    ctui_wm_buf_printf(&b, "[▶ %s%s%s]", nm, title ? ": " : "",
                       title ? title : "");
    media_link(h, b.s, v, v ? n : 0);
  } else if (!strcmp(nm, "iframe") || !strcmp(nm, "embed") ||
             !strcmp(nm, "object")) {
    v = raw_attr(d, e, nm[0] == 'o' ? "data" : "src", &n);
    if (!v || !n) {
      free(b.s);
      return 1;
    }
    const char *title = ctui_wm_dom_attr(d, e, "title");
    /* what it shows: its title, else the host it comes from */
    const char *host = v;
    size_t hl = n;
    const char *sl = memchr(v, '/', n);
    if (sl && sl + 1 < v + n && sl[1] == '/') {
      host = sl + 2;
      hl = (size_t)(v + n - host);
      const char *end = memchr(host, '/', hl);
      hl = end ? (size_t)(end - host) : hl;
    }
    if (title && *title) {
      ctui_wm_buf_printf(&b, "[embedded: %s]", title);
    } else {
      ctui_wm_buf_printf(&b, "[embedded: %.*s]", (int)hl, host);
    }
    media_link(h, b.s, v, n);
  } else if (!strcmp(nm, "svg")) {
    /* an icon says what it is by its title, if it says anything */
    int t = child_named(d, e, "title");
    const char *hid = ctui_wm_dom_attr(d, e, "aria-hidden");
    if (t >= 0 && !(hid && !strcasecmp(hid, "true"))) {
      ctui_wm_buf_add(&b, "[", 1);
      ctui_wm_dom_text(d, t, &b, 60);
      ctui_wm_buf_add(&b, "]", 1);
      if (b.len > 2) {
        media_link(h, b.s, NULL, 0);
      }
    }
  } else {
    return 0;
  }
  free(b.s);
  return 1;
}

