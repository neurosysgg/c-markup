/* strcasecmp is POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/html_internal.h"

#include "ctui.h"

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

void ctui_wm_markup_html_ctl(MU_HTML *h, int ctl) {
  if (ctl) {
    h->m->ctl_id = (h->m->ctl_id + 1) & 0xff;
  }
  h->m->ctl = ctl;
}

/* a field's width in cells by its attribute (an input's size, a text
 * area's cols): browsers' 20 without one, at most 60 -- a width its sheet
 * gives it first, as browsers have it (a share of its box: the 20; Codex's
 * search box is size=1 and 100% wide) */
static int field_cols(const MU_HTML *h, const CTUI_WM_DOM *d, int e,
                      const char *attr) {
  const char *v = ctui_wm_dom_attr(d, e, attr);
  long n = v ? strtol(v, NULL, 10) : 0;
  if (h->st && h->st->box[e].width.v >= 0) {
    n = h->st->box[e].width.pct ? 20 : h->st->box[e].width.v;
  }
  return n < 1 ? 20 : n > 60 ? 60 : (int)n;
}

/* b cut to cols cells (its end an ellipsis) when it's wider; its width */
static int fit(CTUI_WM_BUF *b, int cols) {
  int w = 0;
  size_t i = 0;
  while (i < b->len) {
    int cw;
    size_t k = ctui_utf8_cluster(b->s + i, b->len - i, NULL, &cw);
    if (k == 0) {
      break;
    }
    if (w + cw > cols - 1 && i + k < b->len) {
      b->len = i;
      ctui_wm_buf_add(b, "…", strlen("…"));
      return w + 1;
    }
    w += cw;
    i += k;
  }
  return w;
}

/* a control's own text (role) between its edges, which stand for what
 * the drawn one has (a field's sunken border, a select's arrow); a
 * field's (cols > 0) cut or padded to cols cells */
static void control(MU_HTML *h, const CTUI_WM_DOM *d, int e, int kind,
                    const char *open, const char *s, size_t n, int role,
                    const char *close, int cols) {
  if (ctui_wm_dom_attr(d, e, "disabled")) {
    kind |= CTUI_WM_MARKUP_CTL_OFF;
  }
  /* a link to work it by (in a label for it: the label's), unless it's
   * off or does nothing without the page's scripts */
  const char *type = ctui_wm_dom_attr(d, e, "type");
  int was_link = h->link;
  if (h->link < 0 && h->m->forms && !(kind & CTUI_WM_MARKUP_CTL_OFF) &&
      !(type && !strcasecmp(type, "button") && !h->m->scripted)) {
    h->link = ctui_wm_markup_control_link(h->m, e);
  }
  CTUI_WM_BUF b = {0};
  if (cols > 0) {
    ctui_wm_buf_add(&b, s, n);
    int w = fit(&b, cols);
    s = b.s ? b.s : "";
    n = b.len;
    cols -= w; /* the padding */
  }
  ctui_wm_markup_html_ctl(h, kind | CTUI_WM_MARKUP_CTL_EDGE);
  ctui_wm_markup_html_word(h, open, strlen(open), CTUI_WM_MARKUP_MARK);
  h->m->ctl = kind;
  ctui_wm_markup_html_word(h, s, n, role);
  if (cols > 0) {
    /* as text, white space collapsing not: the space the close edge
     * starts with is one of them */
    int keep = h->role;
    h->role = role;
    for (int i = 0; i <= cols; i++) {
      ctui_wm_markup_html_add(h, " ", 1);
    }
    h->role = keep;
  }
  free(b.s);
  h->m->ctl = kind | CTUI_WM_MARKUP_CTL_EDGE;
  ctui_wm_markup_html_word(h, close, strlen(close), CTUI_WM_MARKUP_MARK);
  h->m->ctl = 0;
  h->link = was_link;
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
static void media_link(MU_HTML *h, const char *label, const char *url,
                       size_t len) {
  int keep = h->link;
  if (!h->space && h->leaf) {
    ctui_wm_markup_html_add(h, " ", 1);
  }
  if (url && len) {
    h->link = ctui_wm_markup_link(h->m, url, len);
  }
  ctui_wm_markup_html_word(h, label, strlen(label),
                           h->link >= 0 ? -1 : CTUI_WM_MARKUP_DIM);
  h->link = keep;
}

/* the largest inline <svg> made a picture (its source as a data: URI) */
#define SVG_MAX (256u << 10)

/* inline <svg> e as a picture: its source, an XML namespace given if it
 * has none, as a base64 data: URI; its size from width / height (CSS's
 * over them): its index in the model's images, -1 none */
static int svg_picture(MU_HTML *h, const CTUI_WM_DOM *d, int e) {
  const CTUI_WM_DOM_NODE *x = &d->nodes[e];
  if (x->len < 5 || x->len > SVG_MAX || x->off + x->len > d->len) {
    return -1;
  }
  /* GitHub's alert title: its pictogram is the look's own */
  if (x->parent > 0 &&
      ctui_wm_dom_has_class(d, x->parent, "markdown-alert-title")) {
    return -1;
  }
  const char *src = d->src + x->off;
  CTUI_WM_BUF svg = {0};
  if (!ctui_wm_dom_attr(d, e, "xmlns")) {
    /* librsvg wants the namespace HTML lets pages leave out */
    ctui_wm_buf_add(&svg, "<svg xmlns=\"http://www.w3.org/2000/svg\"", 39);
    ctui_wm_buf_add(&svg, src + 4, x->len - 4);
  } else {
    ctui_wm_buf_add(&svg, src, x->len);
  }
  if (!svg.s) {
    return -1;
  }
  static const char head[] = "data:image/svg+xml;base64,";
  size_t n = sizeof head - 1 + ctui_util_base64_len(svg.len) + 1;
  char *uri = malloc(n);
  if (!uri) {
    free(svg.s);
    return -1;
  }
  memcpy(uri, head, sizeof head - 1);
  size_t k =
      ctui_util_base64_encode((const unsigned char *)svg.s, svg.len,
                              uri + sizeof head - 1, n - (sizeof head - 1));
  free(svg.s);
  int img = ctui_wm_markup_image(h->m, uri, sizeof head - 1 + k);
  free(uri);
  if (img < 0) {
    return -1;
  }
  CTUI_WM_MARKUP_IMAGE *im = &h->m->images[img];
  size_t wl = 0, hl = 0;
  const char *w = raw_attr(d, e, "width", &wl);
  const char *ht = raw_attr(d, e, "height", &hl);
  int pct = 0;
  im->w = w ? ctui_wm_markup_px_attr(w, wl, &im->pct) : 0;
  im->h = ht ? ctui_wm_markup_px_attr(ht, hl, &pct) : 0;
  im->h = pct ? 0 : im->h;
  if (h->st) {
    const CTUI_WM_CSS_BOX *bx = &h->st->box[e];
    if (bx->width.v >= 0) {
      im->pct = bx->width.pct;
      im->w = bx->width.pct ? bx->width.v : bx->width.v * 8;
    }
    if (bx->hpx >= 0) {
      im->h = bx->hpx;
    }
    im->fit = bx->fit;
  }
  return img;
}

/* select e's options as the menu of its link, the one shown (pick)
 * marked */
static void options(CTUI_WM_MARKUP *m, const CTUI_WM_DOM *d, int e, int link,
                    int pick) {
  int opts[CTUI_WM_MARKUP_MENU_ITEMS];
  int n = ctui_wm_markup_select_options(d, e, opts, CTUI_WM_MARKUP_MENU_ITEMS);
  int multi = ctui_wm_dom_attr(d, e, "multiple") != NULL;
  CTUI_WM_MARKUP_MENU *g =
      n ? realloc(m->menus, sizeof *g * (size_t)(m->nmenus + 1)) : NULL;
  if (!g) {
    return;
  }
  m->menus = g;
  CTUI_WM_MARKUP_MENU menu = {.link = link,
                              .items = calloc((size_t)n, sizeof *menu.items)};
  for (int i = 0; menu.items && i < n; i++) {
    CTUI_WM_BUF b = {0};
    int on = multi ? ctui_wm_dom_attr(d, opts[i], "selected") != NULL
                   : opts[i] == pick;
    ctui_wm_buf_add(&b, on ? "• " : "  ", strlen(on ? "• " : "  "));
    ctui_wm_dom_text(d, opts[i], &b, 158);
    char *href = strdup("");
    if (!b.s || !href) {
      free(b.s);
      free(href);
      break;
    }
    menu.items[menu.nitems++] = (CTUI_WM_MARKUP_MENU_ITEM){b.s, href};
  }
  if (menu.nitems) {
    m->menus[m->nmenus++] = menu;
  } else {
    free(menu.items);
  }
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
    int on = ctui_wm_dom_attr(d, e, "checked") ? CTUI_WM_MARKUP_CTL_ON : 0;
    if (!strcasecmp(type, "checkbox")) {
      /* the space after it is its: a drawn box is two cells, about square */
      control(h, d, e, CTUI_WM_MARKUP_CTL_CHECK | on, on ? "☑ " : "☐ ", "", 0,
              CTUI_WM_MARKUP_MARK, "", 0);
    } else if (!strcasecmp(type, "radio")) {
      control(h, d, e, CTUI_WM_MARKUP_CTL_RADIO | on, on ? "(•)" : "( )", "", 0,
              CTUI_WM_MARKUP_MARK, "", 0);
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
      control(h, d, e, CTUI_WM_MARKUP_CTL_BUTTON, "[ ", label, strlen(label),
              CTUI_WM_MARKUP_MARK, " ]", 0);
    } else {
      const char *ph = ctui_wm_dom_attr(d, e, "placeholder");
      int empty = !val || !*val;
      int secret = !strcasecmp(type, "password");
      ctui_wm_buf_printf(&b, "%s%s",
                         empty    ? (ph ? ph : "")
                         : secret ? "••••"
                                  : val,
                         empty ? "…" : "");
      control(h, d, e, CTUI_WM_MARKUP_CTL_FIELD, "[ ", b.s, b.len,
              empty ? CTUI_WM_MARKUP_DIM : CTUI_WM_MARKUP_MARK, " ]",
              field_cols(h, d, e, "size"));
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
    if (pick >= 0) {
      ctui_wm_dom_text(d, pick, &b, 60);
    }
    int links = h->m->nlinks;
    control(h, d, e, CTUI_WM_MARKUP_CTL_SELECT, "[ ", b.s ? b.s : "", b.len,
            CTUI_WM_MARKUP_MARK, " ▾ ]", 0);
    if (h->m->nlinks > links && ctui_wm_markup_control(h->m, links) == e) {
      options(h->m, d, e, links, pick);
    }
  } else if (!strcmp(nm, "textarea")) {
    const char *ph = ctui_wm_dom_attr(d, e, "placeholder");
    const char *typed = ctui_wm_dom_attr(d, e, "value"); /* form.c's */
    if (typed) {
      ctui_wm_buf_add(&b, typed, strlen(typed));
      ctui_wm_buf_add(&b, "", 0);
    } else {
      ctui_wm_dom_text(d, e, &b, 60);
    }
    int empty = b.len == 0;
    if (empty && ph) {
      ctui_wm_buf_printf(&b, "%s…", ph);
    }
    if (!h->space && h->leaf) {
      ctui_wm_markup_html_add(h, " ", 1);
    }
    control(h, d, e, CTUI_WM_MARKUP_CTL_FIELD, "[ ", b.s ? b.s : "", b.len,
            empty ? CTUI_WM_MARKUP_DIM : CTUI_WM_MARKUP_MARK, " ]",
            field_cols(h, d, e, "cols"));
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
    /* an <iframe>: a box its size where frames are drawn, the page in it
     * the app's to draw (its link line under it) */
    int img = nm[0] == 'i' ? ctui_wm_markup_image(h->m, v, n) : -1;
    int saved = h->m->img;
    if (img >= 0) {
      CTUI_WM_MARKUP_IMAGE *im = &h->m->images[img];
      size_t wl = 0, hl2 = 0;
      const char *w = raw_attr(d, e, "width", &wl);
      const char *ht = raw_attr(d, e, "height", &hl2);
      int pct = 0;
      im->w = w ? ctui_wm_markup_px_attr(w, wl, &im->pct) : 0;
      im->h = ht ? ctui_wm_markup_px_attr(ht, hl2, &pct) : 0;
      im->h = pct ? 0 : im->h;
      if (h->st) {
        const CTUI_WM_CSS_BOX *bx = &h->st->box[e];
        if (bx->width.v >= 0) {
          im->pct = bx->width.pct;
          im->w = bx->width.pct ? bx->width.v : bx->width.v * 8;
        }
        if (bx->hpx >= 0) {
          im->h = bx->hpx;
        }
      }
      im->w = im->w > 0 ? im->w : (im->pct = 0, 300);
      im->h = im->h > 0 ? im->h : 150;
      im->iframe = CTUI_WM_MARKUP_IFRAME_BOX;
      h->m->img = img;
    }
    media_link(h, b.s, v, n);
    h->m->img = saved;
  } else if (!strcmp(nm, "svg")) {
    /* an icon says what it is by its title, if it says anything; where
     * frames are drawn it's a picture (the plugin draws an <img>'s) */
    int t = child_named(d, e, "title");
    const char *hid = ctui_wm_dom_attr(d, e, "aria-hidden");
    if (t >= 0 && !(hid && !strcasecmp(hid, "true"))) {
      ctui_wm_buf_add(&b, "[", 1);
      ctui_wm_dom_text(d, t, &b, 60);
      ctui_wm_buf_add(&b, "]", 1);
    }
    int img = svg_picture(h, d, e);
    int saved = h->m->img;
    h->m->img = img;
    if (b.len > 2) {
      media_link(h, b.s, NULL, 0);
    } else if (img >= 0) {
      /* nothing to say: there where frames are drawn, and the text as
       * it was without it (the white space around it too) */
      int was = h->space;
      h->m->images[img].quiet = 1;
      ctui_wm_markup_html_word(h, "[image]", 7, CTUI_WM_MARKUP_DIM);
      h->space = was;
    }
    h->m->img = saved;
  } else {
    return 0;
  }
  free(b.s);
  return 1;
}
