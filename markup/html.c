/* strdup, strndup, strncasecmp are POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/css.h"
#include "markup/dom.h"
#include "markup/html_internal.h"
#include "markup/log.h"

#include "core/cell.h"
#include "json/buf.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* HTML through its element tree (dom.h) and the page's CSS into the
 * model: each element's computed style says how it's walked (skipped,
 * only its content, made a block or a <pre>), its start and end handled
 * as the tags were (html_build.c), its box and spacing (html_box.c);
 * form controls (form.c) and replaced elements (controls.c) on the way */

/* an attribute set since the parse (a script's, innerHTML's import) has
 * no text as written: its value, the &s escaped (the tag's readers decode
 * entities), into *esc's room (sized beforehand: no move) */
static const char *as_written(const char *value, char **esc,
                              size_t *value_len) {
  if (!strchr(value, '&')) {
    *value_len = strlen(value);
    return value;
  }

  char *out = *esc;
  for (; *value; value++) {
    if (*value == '&') {
      memcpy(*esc, "&amp;", 5);
      *esc += 5;
    }

    else {
      *(*esc)++ = *value;
    }
  }

  *value_len = (size_t)(*esc - out);
  return out;
}

/* an element as the tag reader would have read its start (or end) tag:
 * the attributes html.c looks at, pointing into the DOM's copy (or, for
 * one set since the parse, the escaped copy in html's room: until the next
 * call) */
static void as_tag(MU_HTML *html, const CMARKUP_DOM *dom, int elem, int close,
                   MU_TAG *tag) {
  memset(tag, 0, sizeof *tag);
  const char *name = cmarkup_dom_name(dom, elem);

  if (strlen(name) < sizeof tag->name) {
    memcpy(tag->name, name, strlen(name) + 1);
  }

  tag->close = close;
  if (close) {
    return;
  }

  const CMARKUP_DOM_NODE *record = &dom->nodes[elem];
  size_t need = 1;

  for (uint32_t i = record->attr; i < record->attr + record->nattr; i++) {
    if (!dom->attrs[i].raw_len) {
      for (const char *value = dom->pool.s + dom->attrs[i].value; *value;
           value++) {
        need += *value == '&' ? 5 : 1;
      }
    }
  }

  if (need > html->room_cap) {
    char *room = realloc(html->room, need);
    if (room) {
      html->room = room;
      html->room_cap = need;
    }
  }

  char *esc = need <= html->room_cap ? html->room : NULL;
  for (uint32_t i = record->attr; i < record->attr + record->nattr; i++) {
    const CMARKUP_DOM_ATTR *attr = &dom->attrs[i];
    const char *attr_name = dom->pool.s + attr->name;
    const char *value = dom->src + attr->raw;
    size_t value_len = attr->raw_len;

    if (!value_len && esc && dom->pool.s[attr->value]) {
      value = as_written(dom->pool.s + attr->value, &esc, &value_len);
    }
#define MU_ATTR(name, field)                                                   \
  if (!strcmp(attr_name, name) && !tag->field) {                               \
    tag->field = value;                                                        \
    tag->field##_len = value_len;                                              \
  }
    MU_ATTR("href", href)
    MU_ATTR("src", src)
    MU_ATTR("alt", alt)
    MU_ATTR("align", align)
    MU_ATTR("id", id)
    MU_ATTR("name", nm)
    MU_ATTR("role", role)
    MU_ATTR("class", cls)
    MU_ATTR("http-equiv", equiv)
    MU_ATTR("content", content)
    MU_ATTR("width", width)
    MU_ATTR("height", height)
    MU_ATTR("title", title)
    MU_ATTR("direction", direction)
    MU_ATTR("behavior", behavior)
    MU_ATTR("target", target)
#undef MU_ATTR
  }
}

static int is_void(const CMARKUP_DOM *dom, int elem) {
  static const char *const voids[] = {
      "area", "base", "br",    "col",    "embed", "hr",  "img",    "input",
      "link", "meta", "param", "source", "track", "wbr", "keygen", NULL};
  return dom->nodes[elem].first < 0 &&
         cmarkup_html_in_list(cmarkup_dom_name(dom, elem), voids);
}

/* the tags html.c makes blocks of itself */
static const char *const structural[] = {
    "ul",  "ol",  "li",    "blockquote", "table", "tr",      "td", "th",
    "pre", "hr",  "br",    "h1",         "h2",    "h3",      "h4", "h5",
    "h6",  "img", "thead", "tbody",      "tfoot", "caption", NULL};
/* block tags that a display: inline turns into their content alone */
static const char *const inlinable[] = {
    "p",       "div",  "section",  "article", "header",  "footer",
    "main",    "nav",  "aside",    "center",  "figure",  "figcaption",
    "address", "li",   "ul",       "ol",      "dl",      "dt",
    "dd",      "form", "fieldset", "details", "summary", NULL};

int cmarkup_html_is_block(int display) {
  return display == CMARKUP_CSS_BLOCK || display == CMARKUP_CSS_LIST_ITEM;
}

static int walk_mode(const MU_HTML *html, const CMARKUP_DOM *dom, int elem) {
  const char *name = cmarkup_dom_name(dom, elem);
  if (!html->st) {
    return cmarkup_html_in_list(name, cmarkup_html_skipped) ? W_SKIP : 0;
  }

  const CMARKUP_CSS_STYLE *st = &html->st->el[elem];
  const CMARKUP_CSS_STYLE *parent_style =
      &html->st->el[dom->nodes[elem].parent];

  if (st->gone || (cmarkup_html_in_list(name, cmarkup_html_skipped) &&
                   strcmp(name, "svg"))) {
    return W_SKIP;
  }

  /* a closed <details> shows its summary only */
  int parent = dom->nodes[elem].parent;
  if (parent > 0 && !strcmp(cmarkup_dom_name(dom, parent), "details") &&
      !cmarkup_dom_attr(dom, parent, "open") && strcmp(name, "summary")) {
    return W_SKIP;
  }

  int mode = 0;
  if (st->display == CMARKUP_CSS_CONTENTS) {
    mode |= W_NOTAG;
  }

  else if (st->display == CMARKUP_CSS_INLINE &&
           cmarkup_html_in_list(name, inlinable)) {
    mode |= W_NOTAG;
  }

  else if (cmarkup_html_is_block(st->display) &&
           !cmarkup_html_in_list(name, structural) &&
           !cmarkup_html_in_list(name, cmarkup_html_blocks)) {
    mode |= W_BLOCK;
  }

  /* a list whose items are laid out in a row: no list at all */
  if ((!strcmp(name, "ul") || !strcmp(name, "ol")) && !(mode & W_NOTAG)) {
    int item = dom->nodes[elem].first;
    while (item >= 0 && dom->nodes[item].type != CMARKUP_DOM_ELEM) {
      item = dom->nodes[item].next;
    }

    if (item >= 0 && !strcmp(cmarkup_dom_name(dom, item), "li") &&
        html->st->el[item].display == CMARKUP_CSS_INLINE) {
      mode |= W_NOTAG | W_BLOCK;
    }
  }

  if (st->ws == CMARKUP_CSS_WS_PRE && parent_style->ws != CMARKUP_CSS_WS_PRE &&
      cmarkup_html_is_block(st->display) && strcmp(name, "pre") &&
      !(mode & W_NOTAG)) {
    mode |= W_PRE;
  }

  if (st->mono && !parent_style->mono && st->display == CMARKUP_CSS_INLINE &&
      st->ws != CMARKUP_CSS_WS_PRE) {
    mode |= W_MONO;
  }

  return mode;
}

/* nothing focusable inside elem (a link, a control, a tabindex=) */
static int bare(const CMARKUP_DOM *dom, int elem) {
  static const char *const INSIDE[] = {"a",        "button",  "input", "select",
                                       "textarea", "summary", NULL};
  for (int inside = elem;
       (inside = cmarkup_dom_next(dom, inside, elem, 0)) >= 0;) {
    if (dom->nodes[inside].type != CMARKUP_DOM_ELEM) {
      continue;
    }

    const char *name = cmarkup_dom_name(dom, inside);
    for (int i = 0; INSIDE[i]; i++) {
      if (!strcmp(name, INSIDE[i]) &&
          (strcmp(name, "a") || cmarkup_dom_attr(dom, inside, "href"))) {
        return 0;
      }
    }

    if (cmarkup_dom_attr(dom, inside, "tabindex")) {
      return 0;
    }
  }

  return 1;
}

/* elem is a Tab stop of its own by tabindex= (0 or more) with nothing
 * focusable inside it -- a scrolling box of links stays its links */
static int tab_stop(const CMARKUP_DOM *dom, int elem) {
  const char *tabindex = cmarkup_dom_attr(dom, elem, "tabindex");
  char *end;
  long index = tabindex ? strtol(tabindex, &end, 10) : -1;

  return tabindex && end != tabindex && index >= 0 && bare(dom, elem);
}

static void ctl_open(MU_HTML *html, const CMARKUP_DOM *dom, int elem) {
  const char *name = cmarkup_dom_name(dom, elem);
  if (html->link >= 0 || html->ctl_el >= 0 || !html->st || !html->m->forms) {
    return;
  }

  if (!strcmp(name, "button")) {
    const char *type = cmarkup_dom_attr(dom, elem, "type");
    if ((type && strcasecmp(type, "submit") && strcasecmp(type, "reset") &&
         !(html->m->scripted && !strcasecmp(type, "button"))) ||
        cmarkup_dom_attr(dom, elem, "disabled")) {
      return;
    }
  }

  else if (!strcmp(name, "summary")) {
    int parent = dom->nodes[elem].parent;
    int first = parent > 0 ? dom->nodes[parent].first : -1;

    while (first >= 0 && strcmp(cmarkup_dom_name(dom, first), "summary")) {
      first = dom->nodes[first].next;
    }

    if (parent <= 0 || strcmp(cmarkup_dom_name(dom, parent), "details") ||
        first != elem) {
      return;
    }
  }

  else if (!strcmp(name, "label")) {
    int control = cmarkup_label_for(dom, elem);
    const char *type =
        control >= 0 ? cmarkup_dom_attr(dom, control, "type") : NULL;

    if (!type || strcmp(cmarkup_dom_name(dom, control), "input") ||
        (strcasecmp(type, "checkbox") && strcasecmp(type, "radio")) ||
        cmarkup_dom_attr(dom, control, "disabled")) {
      return;
    }
  }

  else if (!cmarkup_widget(dom, elem) &&
           !(html->m->scripted &&
             (strcmp(name, "a") || !cmarkup_dom_attr(dom, elem, "href")) &&
             (((cmarkup_dom_attr(dom, elem, "onclick") ||
                cmarkup_dom_heard_at(dom, elem, "click")) &&
               bare(dom, elem)) ||
              tab_stop(dom, elem)))) {
    /* (on a page whose scripts run, what they listen to clicks on is a
     * control too: SCP-3125's keypad cells -- unless it holds links or
     * controls, as a page's body listened to for them all (Wikipedia's)
     * does, or is a link already: following it is clicking it, and a
     * control would have no address (Codex's menu items); and what
     * tabindex= makes a stop: their keys go to it) */
    return;
  }

  int link = cmarkup_control_link(html->m, elem);
  if (link >= 0) {
    html->ctl_el = elem;
    html->ctl_keep = html->link;
    html->link = html->ctl_link = link;
  }
}

static void ctl_close(MU_HTML *html, int elem) {
  if (html->ctl_el == elem) {
    html->link = html->ctl_keep;
    html->ctl_el = html->ctl_link = -1;
  }
}

/* a cell's colspan= / rowspan= (1 when not a number over 1; HTML's
 * limits: 1000 columns, 65534 rows) */
static int span_attr(const CMARKUP_DOM *dom, int elem, const char *name) {
  const char *value = cmarkup_dom_attr(dom, elem, name);
  long span = value ? strtol(value, NULL, 10) : 1;
  return span < 1 ? 1 : span > 1000 ? 1000 : (int)span;
}

/* element elem's attribute name as written (its entities still in): 1 with
 * it in *raw, *raw_len */
static int raw_attr(const CMARKUP_DOM *dom, int elem, const char *name,
                    const char **raw, size_t *raw_len) {
  const CMARKUP_DOM_NODE *record = &dom->nodes[elem];
  for (uint32_t i = record->attr; i < record->attr + record->nattr; i++) {
    if (!strcmp(dom->pool.s + dom->attrs[i].name, name)) {
      *raw = dom->src + dom->attrs[i].raw;
      *raw_len = dom->attrs[i].raw_len;
      return 1;
    }
  }

  return 0;
}

/* an image map (img elem's usemap=, the <map> it names anywhere in dom): its
 * areas as links on a line under the picture, as Lynx listed them -- by
 * alt=, else title=, a place linked twice once, nohref ones left out */
static void map_links(MU_HTML *html, const CMARKUP_DOM *dom, int elem) {
  const char *map_name = cmarkup_dom_attr(dom, elem, "usemap");
  if (!map_name || map_name[0] != '#' || !map_name[1]) {
    return;
  }

  int map = -1;
  for (int i = cmarkup_dom_next(dom, 0, 0, 0); i >= 0 && map < 0;
       i = cmarkup_dom_next(dom, i, 0, 0)) {
    const char *name;
    const char *id;

    if (dom->nodes[i].type == CMARKUP_DOM_ELEM &&
        !strcmp(cmarkup_dom_name(dom, i), "map") &&
        (((name = cmarkup_dom_attr(dom, i, "name")) &&
          !strcmp(name, map_name + 1)) ||
         ((id = cmarkup_dom_attr(dom, i, "id")) &&
          !strcmp(id, map_name + 1)))) {
      map = i;
    }
  }

  int saved = html->link;
  int role = html->leaf_role;
  int count = 0;
  const char *seen[64];

  for (int area = map >= 0 ? cmarkup_dom_next(dom, map, map, 0) : -1; area >= 0;
       area = cmarkup_dom_next(dom, area, map, 0)) {
    const char *href;
    const char *label = NULL;
    const char *raw;
    size_t len;

    if (strcmp(cmarkup_dom_name(dom, area), "area") ||
        !(href = cmarkup_dom_attr(dom, area, "href")) || !href[0] ||
        cmarkup_dom_attr(dom, area, "nohref") ||
        !raw_attr(dom, area, "href", &raw, &len)) {
      continue;
    }

    int seen_before = 0;
    for (int k = 0; k < count && k < 64; k++) {
      seen_before |= !strcmp(seen[k], href);
    }

    label = cmarkup_dom_attr(dom, area, "alt");
    label = label && label[0] ? label : cmarkup_dom_attr(dom, area, "title");

    if (seen_before || !label || !label[0]) {
      continue;
    }

    if (count < 64) {
      seen[count] = href;
    }

    html->link = -1;
    html->leaf_role = CMARKUP_DIM;

    if (count++ == 0) {
      if (html->leaf || cmarkup_html_leaf_open(html, MU_PARA, 0)) {
        cmarkup_break(html->m);
      }

      cmarkup_html_add(html, "map: ", 5);
    }

    else {
      cmarkup_html_add(html, " · ", strlen(" · "));
    }

    html->leaf_role = role;
    html->link = cmarkup_link(html->m, raw, len);
    const char *title = cmarkup_dom_attr(dom, area, "title");

    if (html->link >= 0 && title && title[0]) {
      cmarkup_link_title(html->m, html->link, title, strlen(title));
    }

    const char *target = cmarkup_dom_attr(dom, area, "target");
    if (html->link >= 0 && target && target[0]) {
      cmarkup_link_target(html->m, html->link, target, strlen(target));
    }

    cmarkup_html_add(html, label, strlen(label));
  }

  html->link = saved;
  html->leaf_role = role;

  if (count) {
    html->space = 0;
  }
}

/* a button whose sheet gives it ::before and ::after content (its own
 * edges) */
static int self_edged(const CMARKUP_CSS_STYLE *st) {
  return st->before && st->after;
}

static void el_open(MU_HTML *html, const CMARKUP_DOM *dom, int elem, int mode) {
  MU_TAG tag;
  if (mode & W_BLOCK) {
    cmarkup_html_leaf_close(html);
  }

  if (cmarkup_html_spaced(html, dom, elem, mode)) {
    /* margins in a row collapse: the most of them */
    int top = cmarkup_html_vspace(html, dom, elem, 0);
    html->pend = top > html->pend ? top : html->pend;
    html->pend_clear |= html->st->box[elem].clear;
  }

  int alert =
      html->st && !(mode & W_NOTAG) ? cmarkup_html_alert_of(dom, elem) : 0;
  int kind = alert ? BOX_NONE : cmarkup_html_box_kind(html, dom, elem, mode);

  if (alert) {
    /* a quote of that kind (its own title in it), not a box */
    MU_NODE *quote = cmarkup_html_push(html, MU_QUOTE);
    if (quote) {
      quote->alert = alert;
      quote->titled = 1;
      html->box[elem] = quote;
    }
  }

  MU_NODE *cur_before = html->cur;
  if (kind == BOX_AROUND) {
    cmarkup_html_box_push(html, dom, elem);
  }

  if (mode & W_PRE) {
    as_tag(html, dom, elem, 0, &tag);
    cmarkup_html_tag(html, &tag); /* its id, as an anchor */
    memcpy(tag.name, "pre", 4);
    cmarkup_html_tag(html, &tag);
  }

  else if (!(mode & W_NOTAG)) {
    as_tag(html, dom, elem, 0, &tag);
    if (html->st && html->m->forms && cmarkup_widget(dom, elem)) {
      /* a site widget's "javascript:;": the control's link instead */
      tag.href = NULL;
      tag.href_len = 0;
    }

    if (tag.name[0]) {
      cmarkup_html_tag(html, &tag);
    }

    if (!strcmp(tag.name, "img")) {
      map_links(html, dom, elem);
    }
  }

  else {
    as_tag(html, dom, elem, 0, &tag);
    if (tag.id_len) {
      cmarkup_anchor(html->m, tag.id, tag.id_len);
    }
  }

  const char *elem_name = cmarkup_dom_name(dom, elem);
  if ((!strcmp(elem_name, "td") || !strcmp(elem_name, "th")) &&
      !(mode & W_NOTAG) && html->cur->type == MU_CELL) {
    html->cur->colspan = span_attr(dom, elem, "colspan");
    html->cur->rowspan = span_attr(dom, elem, "rowspan");
  }

  if (!html->st) {
    return;
  }

  if (!strcmp(elem_name, "img") && html->img >= 0) {
    /* CSS's width and height over the attributes' */
    CMARKUP_IMAGE *image = &html->m->images[html->img];
    const CMARKUP_CSS_BOX *box = &html->st->box[elem];

    if (box->width.v >= 0) {
      image->pct = box->width.pct;
      image->w = box->width.pct ? box->width.v : box->width.v * 8;
    }

    if (box->hpx >= 0) {
      image->h = box->hpx;
    }

    image->fit = box->fit;
    image->floated = box->floated;
    image->valign = box->valign;

    if (box->floated && html->leaf) {
      html->leaf->floats = 1;
    }

    html->img = -1;
  }

  MU_NODE *last =
      html->cur->nkids ? html->cur->kids[html->cur->nkids - 1] : NULL;
  if ((!strcmp(elem_name, "td") || !strcmp(elem_name, "th")) &&
      html->cur->type == MU_CELL) {
    html->cur->panel = html->st->el[elem].panel; /* its row's and table's too */
    html->cur->valign = cmarkup_html_cell_valign(html, dom, elem);
  }

  else if (!strcmp(elem_name, "legend") && dom->nodes[elem].parent >= 0 &&
           html->box[dom->nodes[elem].parent] &&
           html->box[dom->nodes[elem].parent]->fieldset) {
    html->legend = 1;
  }

  if (!strcmp(elem_name, "table") && html->cur->type == MU_TABLE) {
    html->cur->box.collapse = html->st->box[elem].collapse;
  }

  else if (!strcmp(elem_name, "hr") && last && last->type == MU_HR) {
    last->level = cmarkup_html_hr_styled(html, dom, elem);
  }

  if (kind == BOX_INSIDE) {
    cmarkup_html_box_push(html, dom, elem);
  }

  else if (kind == BOX_ON && html->cur != cur_before &&
           (html->cur->type == MU_LIST || html->cur->type == MU_QUOTE)) {
    cmarkup_html_box_on(html, dom, elem, html->cur);
  }

  const CMARKUP_CSS_STYLE *st = &html->st->el[elem];
  MU_NODE *item = NULL;

  if (!strcmp(cmarkup_dom_name(dom, elem), "li") && !(mode & W_NOTAG) &&
      html->cur->type == MU_ITEM) {
    item = html->cur;
  }

  else if (!strcmp(cmarkup_dom_name(dom, elem), "li") && kind == BOX_INSIDE &&
           html->cur->parent && html->cur->parent->type == MU_ITEM) {
    item = html->cur->parent;
  }

  if (item) {
    int listed = st->display == CMARKUP_CSS_LIST_ITEM;
    item->mark =
        listed && !st->marker_none ? st->list + 1 : CMARKUP_CSS_LIST_NONE + 1;

    if (listed && st->marker && !st->marker_none) {
      /* ::marker's content in place of the list's */
      free(item->mtext);
      item->mtext = strdup(html->st->text.s + st->marker);
    }

    item->mhue = st->marker_hue;
  }

  html->mono += (mode & W_MONO) != 0;
  const char *name = cmarkup_dom_name(dom, elem);

  html->marking += !strcmp(name, "mark");
  html->sup += !strcmp(name, "sup");
  html->sub += !strcmp(name, "sub");

  if (!st->hidden) {
    html->css_attr = st->attr;
    html->css_hue = st->hue;

    if (!strcmp(name, "button")) {
      if (!html->space && html->leaf) {
        cmarkup_html_add(html, " ", 1);
      }

      /* one whose sheet draws its own edges (::before and ::after:
       * MediaWiki's "[hide]") gets none of ours */
      int own_edges = self_edged(st);
      int button = own_edges ? 0 : cmarkup_html_button_kind(dom, elem);

      cmarkup_html_ctl(html, button ? button | CMARKUP_CTL_EDGE : 0);
      ctl_open(html, dom, elem);

      if (!own_edges) {
        cmarkup_html_word(html, "[ ", 2, CMARKUP_MARK);
      }

      html->m->ctl = button;
    }

    else {
      ctl_open(html, dom, elem);
    }

    if (kind == BOX_NONE && !(mode & (W_BLOCK | W_NOTAG)) &&
        cmarkup_html_inline_chip(html, dom, elem)) {
      cmarkup_html_ctl(html, CMARKUP_CTL_CHIP);
      html->chip = elem + 1;
      cmarkup_html_chip_edge(html, 0);
    }

    else if (kind == BOX_NONE && st->display == CMARKUP_CSS_INLINE) {
      cmarkup_html_spacer(html, &html->st->box[elem], CMARKUP_CSS_LEFT);
    }

    cmarkup_html_generated(html, st->before);
  }
}

/* 1 if elem holds a float that's shown */
static int floats_in(const MU_HTML *html, const CMARKUP_DOM *dom, int elem) {
  for (int inside = cmarkup_dom_next(dom, elem, elem, 0); inside >= 0;
       inside =
           cmarkup_dom_next(dom, inside, elem, html->st->el[inside].gone)) {
    if (dom->nodes[inside].type == CMARKUP_DOM_ELEM &&
        !html->st->el[inside].gone && html->st->box[inside].floated) {
      return 1;
    }
  }

  return 0;
}

static void el_close(MU_HTML *html, const CMARKUP_DOM *dom, int elem,
                     int mode) {
  MU_TAG tag;
  const char *name = cmarkup_dom_name(dom, elem);

  if (html->st && !html->st->el[elem].hidden) {
    html->css_attr = html->st->el[elem].attr;
    html->css_hue = html->st->el[elem].hue;
    cmarkup_html_generated(html, html->st->el[elem].after);

    if (!strcmp(name, "button")) {
      if (html->m->ctl) {
        html->m->ctl |= CMARKUP_CTL_EDGE;
      }

      if (!self_edged(&html->st->el[elem])) {
        cmarkup_html_word(html, " ]", 2, CMARKUP_MARK);
      }

      html->m->ctl = 0;
    }

    ctl_close(html, elem);
    if (html->chip == elem + 1) {
      cmarkup_html_chip_edge(html, 1);
      html->chip = 0;
    }

    else if (!html->box[elem] &&
             html->st->el[elem].display == CMARKUP_CSS_INLINE &&
             !(mode & (W_BLOCK | W_NOTAG))) {
      cmarkup_html_spacer(html, &html->st->box[elem], CMARKUP_CSS_RIGHT);
    }
  }

  /* an item's box is inside it: closed before it */
  if (html->box && html->box[elem] && !strcmp(name, "li")) {
    cmarkup_html_box_pop(html, elem);
  }

  if (html->st) {
    html->marking -= !strcmp(name, "mark");
    html->sup -= !strcmp(name, "sup");
    html->sub -= !strcmp(name, "sub");
  }

  if (mode & W_PRE) {
    memset(&tag, 0, sizeof tag);
    memcpy(tag.name, "pre", 4);
    tag.close = 1;
    cmarkup_html_tag(html, &tag);
  }

  else if (!(mode & W_NOTAG)) {
    as_tag(html, dom, elem, 1, &tag);
    if (tag.name[0]) {
      cmarkup_html_tag(html, &tag);
    }
  }

  html->mono -= (mode & W_MONO) != 0;
  cmarkup_html_box_pop(html, elem);

  if (mode & W_BLOCK) {
    cmarkup_html_leaf_close(html);
  }

  if (cmarkup_html_spaced(html, dom, elem, mode)) {
    /* below the last block it made (or the one before: an empty
     * element's margins collapse through) */
    int bottom = cmarkup_html_vspace(html, dom, elem, 1);
    MU_NODE *last =
        html->cur->nkids ? html->cur->kids[html->cur->nkids - 1] : NULL;

    if (bottom >= 0 && last && bottom > last->space[1]) {
      last->space[1] = (int8_t)bottom;
    }

    if (!strcmp(name, "legend")) {
      html->legend = 0;
    }
  }

  if (html->st && html->st->box[elem].contains &&
      !html->st->box[elem].floated && floats_in(html, dom, elem)) {
    /* what follows goes below them (PunBB's "Pages:" over its posts) */
    html->pend_clear |= CMARKUP_CSS_FLOAT_LEFT | CMARKUP_CSS_FLOAT_RIGHT;
  }
}

/* text in <sup> / <sub> as Unicode's super- and subscripts when all of
 * it has them ("x²", "H₂O"): 1 if it did */
static int script(MU_HTML *html, const char *text, size_t len) {
  static const char from[] = "0123456789+-=()ni";
  static const char *const sup[] = {"⁰", "¹", "²", "³", "⁴", "⁵", "⁶", "⁷", "⁸",
                                    "⁹", "⁺", "⁻", "⁼", "⁽", "⁾", "ⁿ", "ⁱ"};
  static const char *const sub[] = {"₀", "₁", "₂", "₃",  "₄", "₅",
                                    "₆", "₇", "₈", "₉",  "₊", "₋",
                                    "₌", "₍", "₎", NULL, NULL};

  if (len == 0 || len > 16) {
    return 0;
  }

  char out[16 * 4 + 1];
  size_t out_len = 0;

  for (size_t i = 0; i < len; i++) {
    const char *found = memchr(from, text[i], sizeof from - 1);
    const char *glyph = !found          ? NULL
                        : html->sup > 0 ? sup[found - from]
                                        : sub[found - from];

    if (!glyph) {
      return 0;
    }

    memcpy(out + out_len, glyph, strlen(glyph));
    out_len += strlen(glyph);
  }

  int keep = html->css_attr;
  html->css_attr &= ~CTUI_ATTR_DIM;
  cmarkup_html_add(html, out, out_len);
  html->css_attr = keep;

  return 1;
}

/* a text node's text: hidden, transformed, its newlines kept (pre-line) */
static void el_text(MU_HTML *html, const CMARKUP_DOM *dom, int elem) {
  const CMARKUP_DOM_NODE *record = &dom->nodes[elem];
  size_t text_len;
  const char *text = cmarkup_dom_chars(dom, elem, &text_len);

  if (!html->st) {
    cmarkup_html_text(html, text, text_len);
    return;
  }

  const CMARKUP_CSS_STYLE *st = &html->st->el[elem];
  if (st->hidden || st->size < 0.5f) {
    return; /* font-size: 0 hides text too */
  }

  int parent = record->parent;
  if (parent > 0 && !strcmp(cmarkup_dom_name(dom, parent), "details") &&
      !cmarkup_dom_attr(dom, parent, "open")) {
    return;
  }

  html->css_attr = st->attr;
  html->css_hue = st->hue;
  html->align = st->align;

  if (html->leaf && html->leaf->nsp == 0 && html->m->nspans == html->leaf->sp) {
    /* a leaf opened empty (a heading's tag) takes its text's alignment */
    html->leaf->talign = html->align == CMARKUP_CSS_ALIGN_CENTER
                             ? MU_ALIGN_CENTER
                         : html->align == CMARKUP_CSS_ALIGN_END ? MU_ALIGN_RIGHT
                                                                : MU_ALIGN_NONE;
  }

  html->preline = st->ws == CMARKUP_CSS_WS_PRE_LINE;
  /* a background an inline element gives it: a highlight, a badge */
  int block = parent;

  while (block > 0 && html->st->el[block].display == CMARKUP_CSS_INLINE) {
    block = dom->nodes[block].parent;
  }

  html->m->bg = block >= 0 && st->bg != html->st->el[block].bg
                    ? (st->panel ? st->panel : CMARKUP_CSS_PANEL_PAPER)
                    : 0;
  if ((html->sup > 0 || html->sub > 0) && script(html, text, text_len)) {
    html->preline = 0;
    html->m->bg = 0;
    return;
  }

  if (st->transform == CMARKUP_CSS_TT_NONE) {
    cmarkup_html_text(html, text, text_len);
  }

  else {
    char *copy = malloc(text_len ? text_len : 1);
    if (!copy) {
      return;
    }

    memcpy(copy, text, text_len);
    int word = html->space;

    for (size_t i = 0; i < text_len; i++) {
      unsigned char byte = (unsigned char)copy[i];
      if (byte >= 0x80 || copy[i] == '&') {
        word = 1; /* ASCII only: entities and the rest as they are */
      }

      else if (st->transform == CMARKUP_CSS_TT_UPPER ||
               (st->transform == CMARKUP_CSS_TT_CAPITALIZE && word &&
                isalpha(byte))) {
        copy[i] = (char)toupper(byte);
      }

      else if (st->transform == CMARKUP_CSS_TT_LOWER) {
        copy[i] = (char)tolower(byte);
      }

      if (byte < 0x80 && copy[i] != '&') {
        word = !isalnum(byte) && byte != '\'';
      }
    }

    cmarkup_html_text(html, copy, text_len);
    free(copy);
  }

  html->preline = 0;
  html->m->bg = 0;
}

/* dom's nodes under root, in document order, as the tags and text they
 * were (as their computed styles say, with them); span (dom's size x 2, or
 * NULL) gets each element's first span and the one after its last */
/* inner is inside elem (or is it) */
static int within(const CMARKUP_DOM *dom, int inner, int elem) {
  for (; inner > 0; inner = dom->nodes[inner].parent) {
    if (inner == elem) {
      return 1;
    }
  }

  return 0;
}

/* the hidden list elem, a drop-down (CMARKUP_CSS_STYLE.dropdown), as the
 * menu of the link before it in its parent: its links' text and href,
 * <hr>s as lines between them */
static void dropdown(MU_HTML *html, const CMARKUP_DOM *dom, int elem) {
  int owner = html->last_link;
  CMARKUP_MARKUP *markup = html->m;

  if (owner < 0 || !within(dom, html->last_a, dom->nodes[elem].parent) ||
      cmarkup_menu_of(markup, owner)) {
    return;
  }

  CMARKUP_MENU menu = {.link = owner};
  CMARKUP_MENU_ITEM items[CMARKUP_MENU_ITEMS];

  for (int inside = cmarkup_dom_next(dom, elem, elem, 0);
       inside >= 0 && menu.nitems < CMARKUP_MENU_ITEMS;
       inside = cmarkup_dom_next(dom, inside, elem, 0)) {
    if (dom->nodes[inside].type != CMARKUP_DOM_ELEM) {
      continue;
    }

    const char *name = cmarkup_dom_name(dom, inside);
    const char *href = cmarkup_dom_attr(dom, inside, "href");

    if (!strcmp(name, "hr") && menu.nitems && items[menu.nitems - 1].label) {
      items[menu.nitems++] = (CMARKUP_MENU_ITEM){0};
    }

    else if (!strcmp(name, "a") && href && *href) {
      CTUI_BUF buf = {0};
      cmarkup_dom_text(dom, inside, &buf, 158);
      char *label = buf.s && buf.len ? buf.s : strdup(href);

      if (buf.s && !buf.len) {
        free(buf.s);
      }

      char *url = strdup(href);
      if (!label || !url) {
        free(label);
        free(url);
        continue;
      }

      items[menu.nitems++] = (CMARKUP_MENU_ITEM){label, url};
    }
  }

  while (menu.nitems && !items[menu.nitems - 1].label) {
    menu.nitems--; /* no line last */
  }

  CMARKUP_MENU *menus =
      menu.nitems
          ? realloc(markup->menus, sizeof *menus * (size_t)(markup->nmenus + 1))
          : NULL;
  menu.items = menus ? malloc(sizeof *menu.items * (size_t)menu.nitems) : NULL;

  if (!menu.items) {
    markup->menus = menus ? menus : markup->menus;
    for (int i = 0; i < menu.nitems; i++) {
      free(items[i].label);
      free(items[i].href);
    }

    return;
  }

  memcpy(menu.items, items, sizeof *menu.items * (size_t)menu.nitems);
  markup->menus = menus;
  markup->menus[markup->nmenus++] = menu;
}

static void walk(MU_HTML *html, const CMARKUP_DOM *dom, int root,
                 int32_t *span) {
  int elem = dom->nodes[root].first;
  while (elem >= 0) {
    const CMARKUP_DOM_NODE *record = &dom->nodes[elem];
    int into = 0;

    if (record->type == CMARKUP_DOM_TEXT) {
      el_text(html, dom, elem);
    }

    else if (record->type == CMARKUP_DOM_ELEM) {
      int mode = walk_mode(html, dom, elem);
      if ((mode & W_SKIP) && html->st && html->st->el[elem].dropdown) {
        dropdown(html, dom, elem);
      }

      if (!(mode & W_SKIP)) {
        html->m->nojoin = 1;
        if (span) {
          span[elem * 2] = html->m->nspans;
        }

        int links = html->m->nlinks;
        el_open(html, dom, elem, mode);

        if (html->m->nlinks > links && html->link >= 0) {
          html->last_a = elem;
          html->last_link = html->link;
        }

        into = record->first >= 0;
        if (html->st && !html->st->el[elem].hidden &&
            cmarkup_html_replaced(html, dom, elem)) {
          into = 0;
        }

        if (!into && !is_void(dom, elem)) {
          el_close(html, dom, elem, mode);
        }

        else if (!into) {
          /* a void one has no end tag to close it (nor its control: an
           * <input tabindex=> on a scripted page is one) */
          ctl_close(html, elem);
          cmarkup_html_box_pop(html, elem);
        }

        if (!into && span) {
          span[elem * 2 + 1] = html->m->nspans;
        }
      }
    }

    if (into) {
      elem = record->first;
      continue;
    }

    /* up until there's a next sibling, each element left closed */
    while (elem != root && dom->nodes[elem].next < 0) {
      elem = dom->nodes[elem].parent;
      if (elem == root) {
        break;
      }

      el_close(html, dom, elem, walk_mode(html, dom, elem));
      html->m->nojoin = 1;

      if (span) {
        span[elem * 2 + 1] = html->m->nspans;
      }
    }

    if (elem == root) {
      break;
    }

    elem = dom->nodes[elem].next;
  }
}

/* the viewport (set_viewport()): the whole program's, one terminal */
static CMARKUP_CSS_MEDIA g_media = {.width = 640, .height = 400};

CMARKUP_CSS_MEDIA cmarkup_media(void) { return g_media; }

void cmarkup_set_viewport(int cols, int rows, int dark) {
  g_media = (CMARKUP_CSS_MEDIA){.width = cols > 0 ? cols * 8 : 640,
                                .height = rows > 0 ? rows * 16 : 400,
                                .dark = dark};
}

/* styles' grids appended to markup's (a document's HTML blocks each bring
 * theirs), its boxes' grid numbers made markup's: 0, or -1 without memory */
static int grids_take(CMARKUP_MARKUP *markup, CMARKUP_CSS_STYLES *styles,
                      int nelems) {
  if (styles->ngrids == 0) {
    return 0;
  }

  if (markup->ngrids + styles->ngrids > 0xfffe) {
    for (int elem = 0; elem < nelems; elem++) {
      styles->box[elem].grid = 0;
      styles->box[elem].flow = styles->box[elem].flow == CMARKUP_CSS_GRID_FLOW
                                   ? CMARKUP_CSS_FLEX_COLUMN
                                   : styles->box[elem].flow;
    }

    return 0;
  }

  CMARKUP_CSS_GRID *grids = realloc(
      markup->grids, sizeof *grids * (size_t)(markup->ngrids + styles->ngrids));
  if (!grids) {
    return -1;
  }

  memcpy(grids + markup->ngrids, styles->grids,
         sizeof *grids * (size_t)styles->ngrids);
  for (int elem = 0; elem < nelems && markup->ngrids; elem++) {
    styles->box[elem].grid +=
        styles->box[elem].grid ? (uint16_t)markup->ngrids : 0;
  }

  markup->grids = grids;
  markup->ngrids += styles->ngrids;
  return 0;
}

static void html_dom(CMARKUP_MARKUP *markup, MU_NODE *parent,
                     const CMARKUP_DOM *dom, int32_t *span,
                     const CMARKUP_CSS_LINKED *linked) {
  MU_HTML html = {.m = markup,
                  .cur = parent,
                  .link = -1,
                  .space = 1,
                  .role = -1,
                  .pend = -1,
                  .img = -1,
                  .last_a = -1,
                  .last_link = -1,
                  .ctl_el = -1,
                  .ctl_link = -1,
                  .ctl_keep = -1};
  /* its styles: the page's <style>s and linked sheets, style attributes,
   * HTML's own */
  CMARKUP_CSS_SHEET **sheets = NULL;
  int nsheets = cmarkup_css_page_sheets(dom, &g_media, linked, &sheets);
  CMARKUP_CSS_STYLES styles = {0};

  if (nsheets >= 0 &&
      cmarkup_css_cascade(dom, sheets, nsheets, &g_media, &styles) == 0) {
    html.st = &styles;
    markup->targets = styles.targets;
    html.box = calloc((size_t)dom->nnodes, sizeof *html.box);

    if (!html.box || grids_take(markup, &styles, dom->nnodes) != 0) {
      cmarkup_css_styles_free(&styles);
      html.st = NULL;
    }
  }

  cmarkup_css_sheets_free(sheets, nsheets > 0 ? nsheets : 0);
  walk(&html, dom, 0, span);

  if (html.st) {
    if (dom == markup->dom) {
      free(markup->live);
      markup->live = styles.live;
      markup->nlive = styles.live ? styles.n : 0;
      markup->live_all = styles.live_all;
      styles.live = NULL;
    }

    cmarkup_css_styles_free(&styles);
  }

  free(html.box);
  free(html.room);
  cmarkup_html_leaf_close(&html);

  if (html.code) {
    html.code->open = 0;
  }

  for (MU_NODE *at = html.cur; at && at != parent; at = at->parent) {
    at->open = 0;
  }
}

void cmarkup_html_into(CMARKUP_MARKUP *markup, MU_NODE *parent,
                       const char *text, size_t len) {
  CMARKUP_DOM *dom = cmarkup_dom_parse(text, len);
  if (dom) {
    html_dom(markup, parent, dom, NULL, NULL);
    cmarkup_dom_free(dom);
  }
}

CMARKUP_MARKUP *cmarkup_html(const char *text, size_t len) {
  return cmarkup_html_linked(text, len, NULL);
}

CMARKUP_MARKUP *cmarkup_html_linked(const char *text, size_t len,
                                    const CMARKUP_CSS_LINKED *linked) {
  return cmarkup_html_state(text, len, linked, NULL);
}

CMARKUP_MARKUP *cmarkup_html_state(const char *text, size_t len,
                                   const CMARKUP_CSS_LINKED *linked,
                                   const CMARKUP_STATE *state) {
  CMARKUP_MARKUP *markup = cmarkup_new();
  if (markup == NULL) {
    return NULL;
  }

  /* the document keeps its tree, and where each element's spans are */
  markup->dom = cmarkup_dom_parse(text, len);
  markup->forms = state != NULL;
  markup->scripted = state && state->scripted;

  if (markup->dom) {
    cmarkup_state_apply(markup->dom, state);
    markup->dom_span =
        malloc(sizeof(int32_t) * 2 * (size_t)markup->dom->nnodes);

    for (int i = 0; markup->dom_span && i < markup->dom->nnodes * 2; i++) {
      markup->dom_span[i] = -1;
    }

    html_dom(markup, markup->root, markup->dom, markup->dom_span, linked);
    cmarkup_hit_index(markup);
  }

  markup->root->open = 0;
  cmarkup_logf(CMARKUP_LOG_DEBUG, "html: %zu bytes, %d spans, %d links", len,
               markup->nspans, markup->nlinks);
  return markup;
}

CMARKUP_MARKUP *cmarkup_restyle(CMARKUP_MARKUP *markup,
                                const CMARKUP_CSS_LINKED *linked,
                                const CMARKUP_STATE *state) {
  if (!markup || !markup->dom) {
    return NULL;
  }

  CMARKUP_MARKUP *fresh = cmarkup_new();
  if (!fresh) {
    return NULL;
  }

  /* the edits since its last making (they can make nodes: the spans' map
   * is sized after them) */
  cmarkup_state_apply(markup->dom, state);
  fresh->dom_span = malloc(sizeof(int32_t) * 2 * (size_t)markup->dom->nnodes);

  if (!fresh->dom_span) {
    cmarkup_free(fresh);
    return NULL;
  }

  for (int i = 0; i < markup->dom->nnodes * 2; i++) {
    fresh->dom_span[i] = -1;
  }

  fresh->dom = markup->dom;
  markup->dom = NULL;
  fresh->forms = markup->forms;
  fresh->scripted = markup->scripted;
  html_dom(fresh, fresh->root, fresh->dom, fresh->dom_span, linked);
  cmarkup_hit_index(fresh);
  fresh->root->open = 0;
  cmarkup_logf(CMARKUP_LOG_DEBUG, "restyle: %d nodes, %d spans, %d links",
               fresh->dom->nnodes, fresh->nspans, fresh->nlinks);

  return fresh;
}
