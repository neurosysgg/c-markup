/* strcasecmp is POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/html_internal.h"

#include "core/utf8.h"
#include "core/util.h"
#include "json/buf.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* The elements HTML draws whole rather than walking into (w0): form
 * controls as what they show -- [ text… ], ☑, (•), [ choice ▾ ], [ Go ] --
 * video, audio and frames as a link line, an svg as its <title>. */

void cmarkup_html_word(MU_HTML *html, const char *text, size_t len, int role) {
  int keep = html->role;
  html->role = role;
  cmarkup_html_text(html, text, len);
  html->role = keep;
}

void cmarkup_html_ctl(MU_HTML *html, int ctl) {
  if (ctl) {
    html->m->ctl_id = (html->m->ctl_id + 1) & 0xff;
  }

  html->m->ctl = ctl;
}

/* a field's width in cells by its attribute (an input's size, a text
 * area's cols): browsers' 20 without one, at most 60 -- a width its sheet
 * gives it first, as browsers have it (a share of its box: the 20; Codex's
 * search box is size=1 and 100% wide) */
static int field_cols(const MU_HTML *html, const CMARKUP_DOM *dom, int elem,
                      const char *attr) {
  const char *value = cmarkup_dom_attr(dom, elem, attr);
  long cols = value ? strtol(value, NULL, 10) : 0;

  if (html->st && html->st->box[elem].width.v >= 0) {
    cols = html->st->box[elem].width.pct ? 20 : html->st->box[elem].width.v;
  }

  return cols < 1 ? 20 : cols > 60 ? 60 : (int)cols;
}

/* buf cut to cols cells (its end an ellipsis) when it's wider; its width */
static int fit(CTUI_BUF *buf, int cols) {
  int width = 0;
  size_t i = 0;

  while (i < buf->len) {
    int cluster_w;
    size_t cluster_len =
        ctui_utf8_cluster(buf->s + i, buf->len - i, NULL, &cluster_w);

    if (cluster_len == 0) {
      break;
    }

    if (width + cluster_w > cols - 1 && i + cluster_len < buf->len) {
      buf->len = i;
      ctui_buf_add(buf, "…", strlen("…"));
      return width + 1;
    }

    width += cluster_w;
    i += cluster_len;
  }

  return width;
}

/* a control's own text (role) between its edges, which stand for what
 * the drawn one has (a field's sunken border, a select's arrow); a
 * field's (cols > 0) cut or padded to cols cells */
static void control(MU_HTML *html, const CMARKUP_DOM *dom, int elem, int kind,
                    const char *open, const char *text, size_t len, int role,
                    const char *close, int cols) {
  if (cmarkup_dom_attr(dom, elem, "disabled")) {
    kind |= CMARKUP_CTL_OFF;
  }

  /* a link to work it by (in a label for it: the label's), unless it's
   * off or does nothing without the page's scripts */
  const char *type = cmarkup_dom_attr(dom, elem, "type");
  int was_link = html->link;

  if (html->link < 0 && html->m->forms && !(kind & CMARKUP_CTL_OFF) &&
      !(type && !strcasecmp(type, "button") && !html->m->scripted)) {
    html->link = cmarkup_control_link(html->m, elem);
  }

  CTUI_BUF buf = {0};
  if (cols > 0) {
    ctui_buf_add(&buf, text, len);
    int width = fit(&buf, cols);

    text = buf.s ? buf.s : "";
    len = buf.len;
    cols -= width; /* the padding */
  }

  cmarkup_html_ctl(html, kind | CMARKUP_CTL_EDGE);
  cmarkup_html_word(html, open, strlen(open), CMARKUP_MARK);
  html->m->ctl = kind;
  cmarkup_html_word(html, text, len, role);

  if (cols > 0) {
    /* as text, white space collapsing not: the space the close edge
     * starts with is one of them */
    int keep = html->role;
    html->role = role;

    for (int i = 0; i <= cols; i++) {
      cmarkup_html_add(html, " ", 1);
    }

    html->role = keep;
  }

  free(buf.s);
  html->m->ctl = kind | CMARKUP_CTL_EDGE;
  cmarkup_html_word(html, close, strlen(close), CMARKUP_MARK);
  html->m->ctl = 0;
  html->link = was_link;
}

/* an attribute as written (entities and all), NULL if it has none */
static const char *raw_attr(const CMARKUP_DOM *dom, int elem, const char *name,
                            size_t *len) {
  const CMARKUP_DOM_NODE *record = &dom->nodes[elem];
  for (uint32_t i = record->attr; i < record->attr + record->nattr; i++) {
    if (!strcmp(dom->pool.s + dom->attrs[i].name, name)) {
      *len = dom->attrs[i].raw_len;
      return dom->src + dom->attrs[i].raw;
    }
  }

  return NULL;
}

/* the first child element named name, -1 if none */
static int child_named(const CMARKUP_DOM *dom, int elem, const char *name) {
  for (int kid = dom->nodes[elem].first; kid >= 0; kid = dom->nodes[kid].next) {
    if (!strcmp(cmarkup_dom_name(dom, kid), name)) {
      return kid;
    }
  }

  return -1;
}

/* a link line for what can't be shown (a frame, a video): "[label]"
 * linking to url */
static void media_link(MU_HTML *html, const char *label, const char *url,
                       size_t len) {
  int keep = html->link;
  if (!html->space && html->leaf) {
    cmarkup_html_add(html, " ", 1);
  }

  if (url && len) {
    html->link = cmarkup_link(html->m, url, len);
  }

  cmarkup_html_word(html, label, strlen(label),
                    html->link >= 0 ? -1 : CMARKUP_DIM);
  html->link = keep;
}

/* the largest inline <svg> made a picture (its source as a data: URI) */
#define SVG_MAX (256u << 10)

/* inline <svg> elem as a picture: its source, an XML namespace given if it
 * has none, as a base64 data: URI; its size from width / height (CSS's
 * over them): its index in the model's images, -1 none */
static int svg_picture(MU_HTML *html, const CMARKUP_DOM *dom, int elem) {
  const CMARKUP_DOM_NODE *record = &dom->nodes[elem];
  if (record->len < 5 || record->len > SVG_MAX ||
      record->off + record->len > dom->len) {
    return -1;
  }

  /* GitHub's alert title: its pictogram is the look's own */
  if (record->parent > 0 &&
      cmarkup_dom_has_class(dom, record->parent, "markdown-alert-title")) {
    return -1;
  }

  const char *src = dom->src + record->off;
  CTUI_BUF svg = {0};

  if (!cmarkup_dom_attr(dom, elem, "xmlns")) {
    /* librsvg wants the namespace HTML lets pages leave out */
    ctui_buf_add(&svg, "<svg xmlns=\"http://www.w3.org/2000/svg\"", 39);
    ctui_buf_add(&svg, src + 4, record->len - 4);
  }

  else {
    ctui_buf_add(&svg, src, record->len);
  }

  if (!svg.s) {
    return -1;
  }

  static const char head[] = "data:image/svg+xml;base64,";
  size_t uri_size = sizeof head - 1 + ctui_util_base64_len(svg.len) + 1;
  char *uri = malloc(uri_size);

  if (!uri) {
    free(svg.s);
    return -1;
  }

  memcpy(uri, head, sizeof head - 1);
  size_t encoded_len = ctui_util_base64_encode((const unsigned char *)svg.s,
                                               svg.len, uri + sizeof head - 1,
                                               uri_size - (sizeof head - 1));
  free(svg.s);
  int img = cmarkup_image(html->m, uri, sizeof head - 1 + encoded_len);

  free(uri);
  if (img < 0) {
    return -1;
  }

  CMARKUP_IMAGE *image = &html->m->images[img];
  size_t width_len = 0;
  size_t height_len = 0;
  const char *width = raw_attr(dom, elem, "width", &width_len);
  const char *height = raw_attr(dom, elem, "height", &height_len);
  int pct = 0;

  image->w = width ? cmarkup_px_attr(width, width_len, &image->pct) : 0;
  image->h = height ? cmarkup_px_attr(height, height_len, &pct) : 0;
  image->h = pct ? 0 : image->h;

  if (html->st) {
    const CMARKUP_CSS_BOX *box = &html->st->box[elem];
    if (box->width.v >= 0) {
      image->pct = box->width.pct;
      image->w = box->width.pct ? box->width.v : box->width.v * 8;
    }

    if (box->hpx >= 0) {
      image->h = box->hpx;
    }

    image->fit = box->fit;
  }

  return img;
}

/* select elem's options as the menu of its link, the one shown (pick)
 * marked */
static void options(CMARKUP_MARKUP *markup, const CMARKUP_DOM *dom, int elem,
                    int link, int pick) {
  int option_elems[CMARKUP_MENU_ITEMS];
  int count =
      cmarkup_select_options(dom, elem, option_elems, CMARKUP_MENU_ITEMS);
  int is_multiple = cmarkup_dom_attr(dom, elem, "multiple") != NULL;
  CMARKUP_MENU *menus =
      count
          ? realloc(markup->menus, sizeof *menus * (size_t)(markup->nmenus + 1))
          : NULL;

  if (!menus) {
    return;
  }

  markup->menus = menus;
  CMARKUP_MENU menu = {.link = link,
                       .items = calloc((size_t)count, sizeof *menu.items)};

  for (int i = 0; menu.items && i < count; i++) {
    CTUI_BUF buf = {0};
    int on = is_multiple
                 ? cmarkup_dom_attr(dom, option_elems[i], "selected") != NULL
                 : option_elems[i] == pick;

    ctui_buf_add(&buf, on ? "• " : "  ", strlen(on ? "• " : "  "));
    cmarkup_dom_text(dom, option_elems[i], &buf, 158);
    char *href = strdup("");

    if (!buf.s || !href) {
      free(buf.s);
      free(href);
      break;
    }

    menu.items[menu.nitems++] = (CMARKUP_MENU_ITEM){buf.s, href};
  }

  if (menu.nitems) {
    markup->menus[markup->nmenus++] = menu;
  }

  else {
    free(menu.items);
  }
}

int cmarkup_html_replaced(MU_HTML *html, const CMARKUP_DOM *dom, int elem) {
  const char *name = cmarkup_dom_name(dom, elem);
  size_t url_len;
  const char *url;
  CTUI_BUF buf = {0};

  if (!strcmp(name, "input")) {
    const char *type = cmarkup_dom_attr(dom, elem, "type");
    type = type ? type : "text";
    const char *value = cmarkup_dom_attr(dom, elem, "value");

    if (!strcasecmp(type, "hidden")) {
      return 1;
    }

    if (!html->space && html->leaf) {
      cmarkup_html_add(html, " ", 1);
    }

    int on = cmarkup_dom_attr(dom, elem, "checked") ? CMARKUP_CTL_ON : 0;
    if (!strcasecmp(type, "checkbox")) {
      /* the space after it is its: a drawn box is two cells, about square */
      control(html, dom, elem, CMARKUP_CTL_CHECK | on, on ? "☑ " : "☐ ", "", 0,
              CMARKUP_MARK, "", 0);
    }

    else if (!strcasecmp(type, "radio")) {
      control(html, dom, elem, CMARKUP_CTL_RADIO | on, on ? "(•)" : "( )", "",
              0, CMARKUP_MARK, "", 0);
    }

    else if (!strcasecmp(type, "submit") || !strcasecmp(type, "button") ||
             !strcasecmp(type, "reset") || !strcasecmp(type, "image") ||
             !strcasecmp(type, "file")) {
      const char *label =
          value && *value              ? value
          : !strcasecmp(type, "reset") ? "Reset"
          : !strcasecmp(type, "file")  ? "Choose a file"
          : !strcasecmp(type, "image") && cmarkup_dom_attr(dom, elem, "alt")
              ? cmarkup_dom_attr(dom, elem, "alt")
              : "Submit";
      control(html, dom, elem, CMARKUP_CTL_BUTTON, "[ ", label, strlen(label),
              CMARKUP_MARK, " ]", 0);
    }

    else {
      const char *placeholder = cmarkup_dom_attr(dom, elem, "placeholder");
      int empty = !value || !*value;
      int secret = !strcasecmp(type, "password");

      ctui_buf_printf(&buf, "%s%s",
                      empty    ? (placeholder ? placeholder : "")
                      : secret ? "••••"
                               : value,
                      empty ? "…" : "");
      control(html, dom, elem, CMARKUP_CTL_FIELD, "[ ", buf.s, buf.len,
              empty ? CMARKUP_DIM : CMARKUP_MARK, " ]",
              field_cols(html, dom, elem, "size"));
    }
  }

  else if (!strcmp(name, "select")) {
    /* the chosen option (the first without one) */
    int pick = -1;
    for (int option = elem;
         (option = cmarkup_dom_next(dom, option, elem, 0)) >= 0;) {
      if (!strcmp(cmarkup_dom_name(dom, option), "option") &&
          (pick < 0 || cmarkup_dom_attr(dom, option, "selected"))) {
        int is_selected = cmarkup_dom_attr(dom, option, "selected") != NULL;
        pick = option;

        if (is_selected) {
          break;
        }
      }
    }

    if (!html->space && html->leaf) {
      cmarkup_html_add(html, " ", 1);
    }

    if (pick >= 0) {
      cmarkup_dom_text(dom, pick, &buf, 60);
    }

    int links = html->m->nlinks;
    control(html, dom, elem, CMARKUP_CTL_SELECT, "[ ", buf.s ? buf.s : "",
            buf.len, CMARKUP_MARK, " ▾ ]", 0);

    if (html->m->nlinks > links && cmarkup_control(html->m, links) == elem) {
      options(html->m, dom, elem, links, pick);
    }
  }

  else if (!strcmp(name, "textarea")) {
    const char *placeholder = cmarkup_dom_attr(dom, elem, "placeholder");
    const char *typed = cmarkup_dom_attr(dom, elem, "value"); /* form.c's */

    if (typed) {
      ctui_buf_add(&buf, typed, strlen(typed));
      ctui_buf_add(&buf, "", 0);
    }

    else {
      cmarkup_dom_text(dom, elem, &buf, 60);
    }

    int empty = buf.len == 0;
    if (empty && placeholder) {
      ctui_buf_printf(&buf, "%s…", placeholder);
    }

    if (!html->space && html->leaf) {
      cmarkup_html_add(html, " ", 1);
    }

    control(html, dom, elem, CMARKUP_CTL_FIELD, "[ ", buf.s ? buf.s : "",
            buf.len, empty ? CMARKUP_DIM : CMARKUP_MARK, " ]",
            field_cols(html, dom, elem, "cols"));
  }

  else if (!strcmp(name, "video") || !strcmp(name, "audio")) {
    url = raw_attr(dom, elem, "src", &url_len);
    int src = child_named(dom, elem, "source");

    if (!url && src >= 0) {
      url = raw_attr(dom, src, "src", &url_len);
    }

    const char *title = cmarkup_dom_attr(dom, elem, "title");
    ctui_buf_printf(&buf, "[▶ %s%s%s]", name, title ? ": " : "",
                    title ? title : "");
    media_link(html, buf.s, url, url ? url_len : 0);
  }

  else if (!strcmp(name, "iframe") || !strcmp(name, "embed") ||
           !strcmp(name, "object")) {
    url = raw_attr(dom, elem, name[0] == 'o' ? "data" : "src", &url_len);
    if (!url || !url_len) {
      free(buf.s);
      return 1;
    }

    const char *title = cmarkup_dom_attr(dom, elem, "title");
    /* what it shows: its title, else the host it comes from */
    const char *host = url;
    size_t host_len = url_len;
    const char *slash = memchr(url, '/', url_len);

    if (slash && slash + 1 < url + url_len && slash[1] == '/') {
      host = slash + 2;
      host_len = (size_t)(url + url_len - host);
      const char *end = memchr(host, '/', host_len);

      host_len = end ? (size_t)(end - host) : host_len;
    }

    if (title && *title) {
      ctui_buf_printf(&buf, "[embedded: %s]", title);
    }

    else {
      ctui_buf_printf(&buf, "[embedded: %.*s]", (int)host_len, host);
    }

    /* an <iframe>: a box its size where frames are drawn, the page in it
     * the app's to draw (its link line under it) */
    int img = name[0] == 'i' ? cmarkup_image(html->m, url, url_len) : -1;
    int saved = html->m->img;

    if (img >= 0) {
      CMARKUP_IMAGE *image = &html->m->images[img];
      size_t width_len = 0;
      size_t height_len = 0;
      const char *width = raw_attr(dom, elem, "width", &width_len);
      const char *height = raw_attr(dom, elem, "height", &height_len);
      int pct = 0;

      image->w = width ? cmarkup_px_attr(width, width_len, &image->pct) : 0;
      image->h = height ? cmarkup_px_attr(height, height_len, &pct) : 0;
      image->h = pct ? 0 : image->h;

      if (html->st) {
        const CMARKUP_CSS_BOX *box = &html->st->box[elem];
        if (box->width.v >= 0) {
          image->pct = box->width.pct;
          image->w = box->width.pct ? box->width.v : box->width.v * 8;
        }

        if (box->hpx >= 0) {
          image->h = box->hpx;
        }
      }

      image->w = image->w > 0 ? image->w : (image->pct = 0, 300);
      image->h = image->h > 0 ? image->h : 150;
      image->iframe = CMARKUP_IFRAME_BOX;
      html->m->img = img;
    }

    media_link(html, buf.s, url, url_len);
    html->m->img = saved;
  }

  else if (!strcmp(name, "svg")) {
    /* an icon says what it is by its title, if it says anything; where
     * frames are drawn it's a picture (the plugin draws an <img>'s) */
    int title_elem = child_named(dom, elem, "title");
    const char *hidden = cmarkup_dom_attr(dom, elem, "aria-hidden");

    if (title_elem >= 0 && !(hidden && !strcasecmp(hidden, "true"))) {
      ctui_buf_add(&buf, "[", 1);
      cmarkup_dom_text(dom, title_elem, &buf, 60);
      ctui_buf_add(&buf, "]", 1);
    }

    int img = svg_picture(html, dom, elem);
    int saved = html->m->img;

    html->m->img = img;
    if (buf.len > 2) {
      media_link(html, buf.s, NULL, 0);
    }

    else if (img >= 0) {
      /* nothing to say: there where frames are drawn, and the text as
       * it was without it (the white space around it too) */
      int was = html->space;
      html->m->images[img].quiet = 1;
      cmarkup_html_word(html, "[image]", 7, CMARKUP_DIM);
      html->space = was;
    }

    html->m->img = saved;
  }

  else {
    return 0;
  }

  free(buf.s);
  return 1;
}
