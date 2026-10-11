/* strdup, strndup, strncasecmp are POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/css.h"
#include "markup/dom.h"
#include "markup/html_internal.h"

#include "ctui.h"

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
static const char *as_written(const char *v, char **esc, size_t *vl) {
  if (!strchr(v, '&')) {
    *vl = strlen(v);
    return v;
  }
  char *out = *esc;
  for (; *v; v++) {
    if (*v == '&') {
      memcpy(*esc, "&amp;", 5);
      *esc += 5;
    } else {
      *(*esc)++ = *v;
    }
  }
  *vl = (size_t)(*esc - out);
  return out;
}

/* an element as the tag reader would have read its start (or end) tag:
 * the attributes html.c looks at, pointing into the DOM's copy (or, for
 * one set since the parse, the escaped copy in h's room: until the next
 * call) */
static void as_tag(MU_HTML *h, const CTUI_WM_DOM *d, int e, int close,
                   MU_TAG *t) {
  memset(t, 0, sizeof *t);
  const char *nm = ctui_wm_dom_name(d, e);
  if (strlen(nm) < sizeof t->name) {
    memcpy(t->name, nm, strlen(nm) + 1);
  }
  t->close = close;
  if (close) {
    return;
  }
  const CTUI_WM_DOM_NODE *n = &d->nodes[e];
  size_t need = 1;
  for (uint32_t a = n->attr; a < n->attr + n->nattr; a++) {
    if (!d->attrs[a].raw_len) {
      for (const char *v = d->pool.s + d->attrs[a].value; *v; v++) {
        need += *v == '&' ? 5 : 1;
      }
    }
  }
  if (need > h->room_cap) {
    char *r = realloc(h->room, need);
    if (r) {
      h->room = r;
      h->room_cap = need;
    }
  }
  char *esc = need <= h->room_cap ? h->room : NULL;
  for (uint32_t a = n->attr; a < n->attr + n->nattr; a++) {
    const CTUI_WM_DOM_ATTR *x = &d->attrs[a];
    const char *an = d->pool.s + x->name;
    const char *v = d->src + x->raw;
    size_t vl = x->raw_len;
    if (!vl && esc && d->pool.s[x->value]) {
      v = as_written(d->pool.s + x->value, &esc, &vl);
    }
#define MU_ATTR(name, field)                                                   \
  if (!strcmp(an, name) && !t->field) {                                        \
    t->field = v;                                                              \
    t->field##_len = vl;                                                       \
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

static int is_void(const CTUI_WM_DOM *d, int e) {
  static const char *const voids[] = {
      "area", "base", "br",    "col",    "embed", "hr",  "img",    "input",
      "link", "meta", "param", "source", "track", "wbr", "keygen", NULL};
  return d->nodes[e].first < 0 &&
         ctui_wm_markup_html_in_list(ctui_wm_dom_name(d, e), voids);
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

int ctui_wm_markup_html_is_block(int display) {
  return display == CTUI_WM_CSS_BLOCK || display == CTUI_WM_CSS_LIST_ITEM;
}

static int walk_mode(const MU_HTML *h, const CTUI_WM_DOM *d, int e) {
  const char *nm = ctui_wm_dom_name(d, e);
  if (!h->st) {
    return ctui_wm_markup_html_in_list(nm, ctui_wm_markup_html_skipped) ? W_SKIP
                                                                        : 0;
  }
  const CTUI_WM_CSS_STYLE *st = &h->st->el[e];
  const CTUI_WM_CSS_STYLE *ps = &h->st->el[d->nodes[e].parent];
  if (st->gone ||
      (ctui_wm_markup_html_in_list(nm, ctui_wm_markup_html_skipped) &&
       strcmp(nm, "svg"))) {
    return W_SKIP;
  }
  /* a closed <details> shows its summary only */
  int p = d->nodes[e].parent;
  if (p > 0 && !strcmp(ctui_wm_dom_name(d, p), "details") &&
      !ctui_wm_dom_attr(d, p, "open") && strcmp(nm, "summary")) {
    return W_SKIP;
  }
  int mode = 0;
  if (st->display == CTUI_WM_CSS_CONTENTS) {
    mode |= W_NOTAG;
  } else if (st->display == CTUI_WM_CSS_INLINE &&
             ctui_wm_markup_html_in_list(nm, inlinable)) {
    mode |= W_NOTAG;
  } else if (ctui_wm_markup_html_is_block(st->display) &&
             !ctui_wm_markup_html_in_list(nm, structural) &&
             !ctui_wm_markup_html_in_list(nm, ctui_wm_markup_html_blocks)) {
    mode |= W_BLOCK;
  }
  /* a list whose items are laid out in a row: no list at all */
  if ((!strcmp(nm, "ul") || !strcmp(nm, "ol")) && !(mode & W_NOTAG)) {
    int li = d->nodes[e].first;
    while (li >= 0 && d->nodes[li].type != CTUI_WM_DOM_ELEM) {
      li = d->nodes[li].next;
    }
    if (li >= 0 && !strcmp(ctui_wm_dom_name(d, li), "li") &&
        h->st->el[li].display == CTUI_WM_CSS_INLINE) {
      mode |= W_NOTAG | W_BLOCK;
    }
  }
  if (st->ws == CTUI_WM_CSS_WS_PRE && ps->ws != CTUI_WM_CSS_WS_PRE &&
      ctui_wm_markup_html_is_block(st->display) && strcmp(nm, "pre") &&
      !(mode & W_NOTAG)) {
    mode |= W_PRE;
  }
  if (st->mono && !ps->mono && st->display == CTUI_WM_CSS_INLINE &&
      st->ws != CTUI_WM_CSS_WS_PRE) {
    mode |= W_MONO;
  }
  return mode;
}

/* nothing focusable inside e (a link, a control, a tabindex=) */
static int bare(const CTUI_WM_DOM *d, int e) {
  static const char *const INSIDE[] = {"a",        "button",  "input", "select",
                                       "textarea", "summary", NULL};
  for (int c = e; (c = ctui_wm_dom_next(d, c, e, 0)) >= 0;) {
    if (d->nodes[c].type != CTUI_WM_DOM_ELEM) {
      continue;
    }
    const char *nm = ctui_wm_dom_name(d, c);
    for (int i = 0; INSIDE[i]; i++) {
      if (!strcmp(nm, INSIDE[i]) &&
          (strcmp(nm, "a") || ctui_wm_dom_attr(d, c, "href"))) {
        return 0;
      }
    }
    if (ctui_wm_dom_attr(d, c, "tabindex")) {
      return 0;
    }
  }
  return 1;
}

/* e is a Tab stop of its own by tabindex= (0 or more) with nothing
 * focusable inside it -- a scrolling box of links stays its links */
static int tab_stop(const CTUI_WM_DOM *d, int e) {
  const char *t = ctui_wm_dom_attr(d, e, "tabindex");
  char *end;
  long n = t ? strtol(t, &end, 10) : -1;
  return t && end != t && n >= 0 && bare(d, e);
}

static void ctl_open(MU_HTML *h, const CTUI_WM_DOM *d, int e) {
  const char *nm = ctui_wm_dom_name(d, e);
  if (h->link >= 0 || h->ctl_el >= 0 || !h->st || !h->m->forms) {
    return;
  }
  if (!strcmp(nm, "button")) {
    const char *t = ctui_wm_dom_attr(d, e, "type");
    if ((t && strcasecmp(t, "submit") && strcasecmp(t, "reset") &&
         !(h->m->scripted && !strcasecmp(t, "button"))) ||
        ctui_wm_dom_attr(d, e, "disabled")) {
      return;
    }
  } else if (!strcmp(nm, "summary")) {
    int p = d->nodes[e].parent;
    int first = p > 0 ? d->nodes[p].first : -1;
    while (first >= 0 && strcmp(ctui_wm_dom_name(d, first), "summary")) {
      first = d->nodes[first].next;
    }
    if (p <= 0 || strcmp(ctui_wm_dom_name(d, p), "details") || first != e) {
      return;
    }
  } else if (!strcmp(nm, "label")) {
    int c = ctui_wm_markup_label_for(d, e);
    const char *t = c >= 0 ? ctui_wm_dom_attr(d, c, "type") : NULL;
    if (!t || strcmp(ctui_wm_dom_name(d, c), "input") ||
        (strcasecmp(t, "checkbox") && strcasecmp(t, "radio")) ||
        ctui_wm_dom_attr(d, c, "disabled")) {
      return;
    }
  } else if (!ctui_wm_markup_widget(d, e) &&
             !(h->m->scripted &&
               (strcmp(nm, "a") || !ctui_wm_dom_attr(d, e, "href")) &&
               (((ctui_wm_dom_attr(d, e, "onclick") ||
                  ctui_wm_dom_heard_at(d, e, "click")) &&
                 bare(d, e)) ||
                tab_stop(d, e)))) {
    /* (on a page whose scripts run, what they listen to clicks on is a
     * control too: SCP-3125's keypad cells -- unless it holds links or
     * controls, as a page's body listened to for them all (Wikipedia's)
     * does, or is a link already: following it is clicking it, and a
     * control would have no address (Codex's menu items); and what
     * tabindex= makes a stop: their keys go to it) */
    return;
  }
  int link = ctui_wm_markup_control_link(h->m, e);
  if (link >= 0) {
    h->ctl_el = e;
    h->ctl_keep = h->link;
    h->link = h->ctl_link = link;
  }
}

static void ctl_close(MU_HTML *h, int e) {
  if (h->ctl_el == e) {
    h->link = h->ctl_keep;
    h->ctl_el = h->ctl_link = -1;
  }
}

/* a cell's colspan= / rowspan= (1 when not a number over 1; HTML's
 * limits: 1000 columns, 65534 rows) */
static int span_attr(const CTUI_WM_DOM *d, int e, const char *name) {
  const char *v = ctui_wm_dom_attr(d, e, name);
  long n = v ? strtol(v, NULL, 10) : 1;
  return n < 1 ? 1 : n > 1000 ? 1000 : (int)n;
}

/* element e's attribute name as written (its entities still in): 1 with
 * it in *s, *n */
static int raw_attr(const CTUI_WM_DOM *d, int e, const char *name,
                    const char **s, size_t *n) {
  const CTUI_WM_DOM_NODE *x = &d->nodes[e];
  for (uint32_t a = x->attr; a < x->attr + x->nattr; a++) {
    if (!strcmp(d->pool.s + d->attrs[a].name, name)) {
      *s = d->src + d->attrs[a].raw;
      *n = d->attrs[a].raw_len;
      return 1;
    }
  }
  return 0;
}

/* an image map (img e's usemap=, the <map> it names anywhere in d): its
 * areas as links on a line under the picture, as Lynx listed them -- by
 * alt=, else title=, a place linked twice once, nohref ones left out */
static void map_links(MU_HTML *h, const CTUI_WM_DOM *d, int e) {
  const char *use = ctui_wm_dom_attr(d, e, "usemap");
  if (!use || use[0] != '#' || !use[1]) {
    return;
  }
  int map = -1;
  for (int i = ctui_wm_dom_next(d, 0, 0, 0); i >= 0 && map < 0;
       i = ctui_wm_dom_next(d, i, 0, 0)) {
    const char *nm, *id;
    if (d->nodes[i].type == CTUI_WM_DOM_ELEM &&
        !strcmp(ctui_wm_dom_name(d, i), "map") &&
        (((nm = ctui_wm_dom_attr(d, i, "name")) && !strcmp(nm, use + 1)) ||
         ((id = ctui_wm_dom_attr(d, i, "id")) && !strcmp(id, use + 1)))) {
      map = i;
    }
  }
  int saved = h->link, role = h->leaf_role, n = 0;
  const char *seen[64];
  for (int a = map >= 0 ? ctui_wm_dom_next(d, map, map, 0) : -1; a >= 0;
       a = ctui_wm_dom_next(d, a, map, 0)) {
    const char *href, *label = NULL, *raw;
    size_t len;
    if (strcmp(ctui_wm_dom_name(d, a), "area") ||
        !(href = ctui_wm_dom_attr(d, a, "href")) || !href[0] ||
        ctui_wm_dom_attr(d, a, "nohref") ||
        !raw_attr(d, a, "href", &raw, &len)) {
      continue;
    }
    int dup = 0;
    for (int k = 0; k < n && k < 64; k++) {
      dup |= !strcmp(seen[k], href);
    }
    label = ctui_wm_dom_attr(d, a, "alt");
    label = label && label[0] ? label : ctui_wm_dom_attr(d, a, "title");
    if (dup || !label || !label[0]) {
      continue;
    }
    if (n < 64) {
      seen[n] = href;
    }
    h->link = -1;
    h->leaf_role = CTUI_WM_MARKUP_DIM;
    if (n++ == 0) {
      if (h->leaf || ctui_wm_markup_html_leaf_open(h, MU_PARA, 0)) {
        ctui_wm_markup_break(h->m);
      }
      ctui_wm_markup_html_add(h, "map: ", 5);
    } else {
      ctui_wm_markup_html_add(h, " · ", strlen(" · "));
    }
    h->leaf_role = role;
    h->link = ctui_wm_markup_link(h->m, raw, len);
    const char *title = ctui_wm_dom_attr(d, a, "title");
    if (h->link >= 0 && title && title[0]) {
      ctui_wm_markup_link_title(h->m, h->link, title, strlen(title));
    }
    const char *target = ctui_wm_dom_attr(d, a, "target");
    if (h->link >= 0 && target && target[0]) {
      ctui_wm_markup_link_target(h->m, h->link, target, strlen(target));
    }
    ctui_wm_markup_html_add(h, label, strlen(label));
  }
  h->link = saved;
  h->leaf_role = role;
  if (n) {
    h->space = 0;
  }
}

/* a button whose sheet gives it ::before and ::after content (its own
 * edges) */
static int self_edged(const CTUI_WM_CSS_STYLE *st) {
  return st->before && st->after;
}

static void el_open(MU_HTML *h, const CTUI_WM_DOM *d, int e, int mode) {
  MU_TAG t;
  if (mode & W_BLOCK) {
    ctui_wm_markup_html_leaf_close(h);
  }
  if (ctui_wm_markup_html_spaced(h, d, e, mode)) {
    /* margins in a row collapse: the most of them */
    int top = ctui_wm_markup_html_vspace(h, d, e, 0);
    h->pend = top > h->pend ? top : h->pend;
    h->pend_clear |= h->st->box[e].clear;
  }
  int alert =
      h->st && !(mode & W_NOTAG) ? ctui_wm_markup_html_alert_of(d, e) : 0;
  int kind = alert ? BOX_NONE : ctui_wm_markup_html_box_kind(h, d, e, mode);
  if (alert) {
    /* a quote of that kind (its own title in it), not a box */
    MU_NODE *q = ctui_wm_markup_html_push(h, MU_QUOTE);
    if (q) {
      q->alert = alert;
      q->titled = 1;
      h->box[e] = q;
    }
  }
  MU_NODE *was = h->cur;
  if (kind == BOX_AROUND) {
    ctui_wm_markup_html_box_push(h, d, e);
  }
  if (mode & W_PRE) {
    as_tag(h, d, e, 0, &t);
    ctui_wm_markup_html_tag(h, &t); /* its id, as an anchor */
    memcpy(t.name, "pre", 4);
    ctui_wm_markup_html_tag(h, &t);
  } else if (!(mode & W_NOTAG)) {
    as_tag(h, d, e, 0, &t);
    if (h->st && h->m->forms && ctui_wm_markup_widget(d, e)) {
      /* a site widget's "javascript:;": the control's link instead */
      t.href = NULL;
      t.href_len = 0;
    }
    if (t.name[0]) {
      ctui_wm_markup_html_tag(h, &t);
    }
    if (!strcmp(t.name, "img")) {
      map_links(h, d, e);
    }
  } else {
    as_tag(h, d, e, 0, &t);
    if (t.id_len) {
      ctui_wm_markup_anchor(h->m, t.id, t.id_len);
    }
  }
  const char *el = ctui_wm_dom_name(d, e);
  if ((!strcmp(el, "td") || !strcmp(el, "th")) && !(mode & W_NOTAG) &&
      h->cur->type == MU_CELL) {
    h->cur->colspan = span_attr(d, e, "colspan");
    h->cur->rowspan = span_attr(d, e, "rowspan");
  }
  if (!h->st) {
    return;
  }
  if (!strcmp(el, "img") && h->img >= 0) {
    /* CSS's width and height over the attributes' */
    CTUI_WM_MARKUP_IMAGE *im = &h->m->images[h->img];
    const CTUI_WM_CSS_BOX *b = &h->st->box[e];
    if (b->width.v >= 0) {
      im->pct = b->width.pct;
      im->w = b->width.pct ? b->width.v : b->width.v * 8;
    }
    if (b->hpx >= 0) {
      im->h = b->hpx;
    }
    im->fit = b->fit;
    im->floated = b->floated;
    im->valign = b->valign;
    if (b->floated && h->leaf) {
      h->leaf->floats = 1;
    }
    h->img = -1;
  }
  MU_NODE *last = h->cur->nkids ? h->cur->kids[h->cur->nkids - 1] : NULL;
  if ((!strcmp(el, "td") || !strcmp(el, "th")) && h->cur->type == MU_CELL) {
    h->cur->panel = h->st->el[e].panel; /* its row's and table's too */
    h->cur->valign = ctui_wm_markup_html_cell_valign(h, d, e);
  } else if (!strcmp(el, "legend") && d->nodes[e].parent >= 0 &&
             h->box[d->nodes[e].parent] &&
             h->box[d->nodes[e].parent]->fieldset) {
    h->legend = 1;
  }
  if (!strcmp(el, "table") && h->cur->type == MU_TABLE) {
    h->cur->box.collapse = h->st->box[e].collapse;
  } else if (!strcmp(el, "hr") && last && last->type == MU_HR) {
    last->level = ctui_wm_markup_html_hr_styled(h, d, e);
  }
  if (kind == BOX_INSIDE) {
    ctui_wm_markup_html_box_push(h, d, e);
  } else if (kind == BOX_ON && h->cur != was &&
             (h->cur->type == MU_LIST || h->cur->type == MU_QUOTE)) {
    ctui_wm_markup_html_box_on(h, d, e, h->cur);
  }
  const CTUI_WM_CSS_STYLE *st = &h->st->el[e];
  MU_NODE *item = NULL;
  if (!strcmp(ctui_wm_dom_name(d, e), "li") && !(mode & W_NOTAG) &&
      h->cur->type == MU_ITEM) {
    item = h->cur;
  } else if (!strcmp(ctui_wm_dom_name(d, e), "li") && kind == BOX_INSIDE &&
             h->cur->parent && h->cur->parent->type == MU_ITEM) {
    item = h->cur->parent;
  }
  if (item) {
    int listed = st->display == CTUI_WM_CSS_LIST_ITEM;
    item->mark =
        listed && !st->marker_none ? st->list + 1 : CTUI_WM_CSS_LIST_NONE + 1;
    if (listed && st->marker && !st->marker_none) {
      /* ::marker's content in place of the list's */
      free(item->mtext);
      item->mtext = strdup(h->st->text.s + st->marker);
    }
    item->mhue = st->marker_hue;
  }
  h->mono += (mode & W_MONO) != 0;
  const char *nm = ctui_wm_dom_name(d, e);
  h->marking += !strcmp(nm, "mark");
  h->sup += !strcmp(nm, "sup");
  h->sub += !strcmp(nm, "sub");
  if (!st->hidden) {
    h->css_attr = st->attr;
    h->css_hue = st->hue;
    if (!strcmp(nm, "button")) {
      if (!h->space && h->leaf) {
        ctui_wm_markup_html_add(h, " ", 1);
      }
      /* one whose sheet draws its own edges (::before and ::after:
       * MediaWiki's "[hide]") gets none of ours */
      int own = self_edged(st);
      int btn = own ? 0 : ctui_wm_markup_html_button_kind(d, e);
      ctui_wm_markup_html_ctl(h, btn ? btn | CTUI_WM_MARKUP_CTL_EDGE : 0);
      ctl_open(h, d, e);
      if (!own) {
        ctui_wm_markup_html_word(h, "[ ", 2, CTUI_WM_MARKUP_MARK);
      }
      h->m->ctl = btn;
    } else {
      ctl_open(h, d, e);
    }
    if (kind == BOX_NONE && !(mode & (W_BLOCK | W_NOTAG)) &&
        ctui_wm_markup_html_inline_chip(h, d, e)) {
      ctui_wm_markup_html_ctl(h, CTUI_WM_MARKUP_CTL_CHIP);
      h->chip = e + 1;
      ctui_wm_markup_html_chip_edge(h, 0);
    } else if (kind == BOX_NONE && st->display == CTUI_WM_CSS_INLINE) {
      ctui_wm_markup_html_spacer(h, &h->st->box[e], CTUI_WM_CSS_LEFT);
    }
    ctui_wm_markup_html_generated(h, st->before);
  }
}

/* 1 if e holds a float that's shown */
static int floats_in(const MU_HTML *h, const CTUI_WM_DOM *d, int e) {
  for (int k = ctui_wm_dom_next(d, e, e, 0); k >= 0;
       k = ctui_wm_dom_next(d, k, e, h->st->el[k].gone)) {
    if (d->nodes[k].type == CTUI_WM_DOM_ELEM && !h->st->el[k].gone &&
        h->st->box[k].floated) {
      return 1;
    }
  }
  return 0;
}

static void el_close(MU_HTML *h, const CTUI_WM_DOM *d, int e, int mode) {
  MU_TAG t;
  const char *nm = ctui_wm_dom_name(d, e);
  if (h->st && !h->st->el[e].hidden) {
    h->css_attr = h->st->el[e].attr;
    h->css_hue = h->st->el[e].hue;
    ctui_wm_markup_html_generated(h, h->st->el[e].after);
    if (!strcmp(nm, "button")) {
      if (h->m->ctl) {
        h->m->ctl |= CTUI_WM_MARKUP_CTL_EDGE;
      }
      if (!self_edged(&h->st->el[e])) {
        ctui_wm_markup_html_word(h, " ]", 2, CTUI_WM_MARKUP_MARK);
      }
      h->m->ctl = 0;
    }
    ctl_close(h, e);
    if (h->chip == e + 1) {
      ctui_wm_markup_html_chip_edge(h, 1);
      h->chip = 0;
    } else if (!h->box[e] && h->st->el[e].display == CTUI_WM_CSS_INLINE &&
               !(mode & (W_BLOCK | W_NOTAG))) {
      ctui_wm_markup_html_spacer(h, &h->st->box[e], CTUI_WM_CSS_RIGHT);
    }
  }
  /* an item's box is inside it: closed before it */
  if (h->box && h->box[e] && !strcmp(nm, "li")) {
    ctui_wm_markup_html_box_pop(h, e);
  }
  if (h->st) {
    h->marking -= !strcmp(nm, "mark");
    h->sup -= !strcmp(nm, "sup");
    h->sub -= !strcmp(nm, "sub");
  }
  if (mode & W_PRE) {
    memset(&t, 0, sizeof t);
    memcpy(t.name, "pre", 4);
    t.close = 1;
    ctui_wm_markup_html_tag(h, &t);
  } else if (!(mode & W_NOTAG)) {
    as_tag(h, d, e, 1, &t);
    if (t.name[0]) {
      ctui_wm_markup_html_tag(h, &t);
    }
  }
  h->mono -= (mode & W_MONO) != 0;
  ctui_wm_markup_html_box_pop(h, e);
  if (mode & W_BLOCK) {
    ctui_wm_markup_html_leaf_close(h);
  }
  if (ctui_wm_markup_html_spaced(h, d, e, mode)) {
    /* below the last block it made (or the one before: an empty
     * element's margins collapse through) */
    int bottom = ctui_wm_markup_html_vspace(h, d, e, 1);
    MU_NODE *k = h->cur->nkids ? h->cur->kids[h->cur->nkids - 1] : NULL;
    if (bottom >= 0 && k && bottom > k->space[1]) {
      k->space[1] = (int8_t)bottom;
    }
    if (!strcmp(nm, "legend")) {
      h->legend = 0;
    }
  }
  if (h->st && h->st->box[e].contains && !h->st->box[e].floated &&
      floats_in(h, d, e)) {
    /* what follows goes below them (PunBB's "Pages:" over its posts) */
    h->pend_clear |= CTUI_WM_CSS_FLOAT_LEFT | CTUI_WM_CSS_FLOAT_RIGHT;
  }
}

/* text in <sup> / <sub> as Unicode's super- and subscripts when all of
 * it has them ("x²", "H₂O"): 1 if it did */
static int script(MU_HTML *h, const char *s, size_t n) {
  static const char from[] = "0123456789+-=()ni";
  static const char *const sup[] = {"⁰", "¹", "²", "³", "⁴", "⁵", "⁶", "⁷", "⁸",
                                    "⁹", "⁺", "⁻", "⁼", "⁽", "⁾", "ⁿ", "ⁱ"};
  static const char *const sub[] = {"₀", "₁", "₂", "₃",  "₄", "₅",
                                    "₆", "₇", "₈", "₉",  "₊", "₋",
                                    "₌", "₍", "₎", NULL, NULL};
  if (n == 0 || n > 16) {
    return 0;
  }
  char out[16 * 4 + 1];
  size_t o = 0;
  for (size_t i = 0; i < n; i++) {
    const char *k = memchr(from, s[i], sizeof from - 1);
    const char *g = !k ? NULL : h->sup > 0 ? sup[k - from] : sub[k - from];
    if (!g) {
      return 0;
    }
    memcpy(out + o, g, strlen(g));
    o += strlen(g);
  }
  int keep = h->css_attr;
  h->css_attr &= ~CTUI_ATTR_DIM;
  ctui_wm_markup_html_add(h, out, o);
  h->css_attr = keep;
  return 1;
}

/* a text node's text: hidden, transformed, its newlines kept (pre-line) */
static void el_text(MU_HTML *h, const CTUI_WM_DOM *d, int e) {
  const CTUI_WM_DOM_NODE *n = &d->nodes[e];
  size_t tn;
  const char *tx = ctui_wm_dom_chars(d, e, &tn);
  if (!h->st) {
    ctui_wm_markup_html_text(h, tx, tn);
    return;
  }
  const CTUI_WM_CSS_STYLE *st = &h->st->el[e];
  if (st->hidden || st->size < 0.5f) {
    return; /* font-size: 0 hides text too */
  }
  int p = n->parent;
  if (p > 0 && !strcmp(ctui_wm_dom_name(d, p), "details") &&
      !ctui_wm_dom_attr(d, p, "open")) {
    return;
  }
  h->css_attr = st->attr;
  h->css_hue = st->hue;
  h->align = st->align;
  if (h->leaf && h->leaf->nsp == 0 && h->m->nspans == h->leaf->sp) {
    /* a leaf opened empty (a heading's tag) takes its text's alignment */
    h->leaf->talign = h->align == CTUI_WM_CSS_ALIGN_CENTER ? MU_ALIGN_CENTER
                      : h->align == CTUI_WM_CSS_ALIGN_END  ? MU_ALIGN_RIGHT
                                                           : MU_ALIGN_NONE;
  }
  h->preline = st->ws == CTUI_WM_CSS_WS_PRE_LINE;
  /* a background an inline element gives it: a highlight, a badge */
  int b = p;
  while (b > 0 && h->st->el[b].display == CTUI_WM_CSS_INLINE) {
    b = d->nodes[b].parent;
  }
  h->m->bg = b >= 0 && st->bg != h->st->el[b].bg
                 ? (st->panel ? st->panel : CTUI_WM_CSS_PANEL_PAPER)
                 : 0;
  if ((h->sup > 0 || h->sub > 0) && script(h, tx, tn)) {
    h->preline = 0;
    h->m->bg = 0;
    return;
  }
  if (st->transform == CTUI_WM_CSS_TT_NONE) {
    ctui_wm_markup_html_text(h, tx, tn);
  } else {
    char *c = malloc(tn ? tn : 1);
    if (!c) {
      return;
    }
    memcpy(c, tx, tn);
    int word = h->space;
    for (size_t i = 0; i < tn; i++) {
      unsigned char u = (unsigned char)c[i];
      if (u >= 0x80 || c[i] == '&') {
        word = 1; /* ASCII only: entities and the rest as they are */
      } else if (st->transform == CTUI_WM_CSS_TT_UPPER ||
                 (st->transform == CTUI_WM_CSS_TT_CAPITALIZE && word &&
                  isalpha(u))) {
        c[i] = (char)toupper(u);
      } else if (st->transform == CTUI_WM_CSS_TT_LOWER) {
        c[i] = (char)tolower(u);
      }
      if (u < 0x80 && c[i] != '&') {
        word = !isalnum(u) && u != '\'';
      }
    }
    ctui_wm_markup_html_text(h, c, tn);
    free(c);
  }
  h->preline = 0;
  h->m->bg = 0;
}

/* d's nodes under root, in document order, as the tags and text they
 * were (as their computed styles say, with them); span (d's size x 2, or
 * NULL) gets each element's first span and the one after its last */
/* a is inside e (or is it) */
static int within(const CTUI_WM_DOM *d, int a, int e) {
  for (; a > 0; a = d->nodes[a].parent) {
    if (a == e) {
      return 1;
    }
  }
  return 0;
}

/* the hidden list e, a drop-down (CTUI_WM_CSS_STYLE.dropdown), as the
 * menu of the link before it in its parent: its links' text and href,
 * <hr>s as lines between them */
static void dropdown(MU_HTML *h, const CTUI_WM_DOM *d, int e) {
  int owner = h->last_link;
  CTUI_WM_MARKUP *m = h->m;
  if (owner < 0 || !within(d, h->last_a, d->nodes[e].parent) ||
      ctui_wm_markup_menu_of(m, owner)) {
    return;
  }
  CTUI_WM_MARKUP_MENU menu = {.link = owner};
  CTUI_WM_MARKUP_MENU_ITEM items[CTUI_WM_MARKUP_MENU_ITEMS];
  for (int k = ctui_wm_dom_next(d, e, e, 0);
       k >= 0 && menu.nitems < CTUI_WM_MARKUP_MENU_ITEMS;
       k = ctui_wm_dom_next(d, k, e, 0)) {
    if (d->nodes[k].type != CTUI_WM_DOM_ELEM) {
      continue;
    }
    const char *nm = ctui_wm_dom_name(d, k);
    const char *href = ctui_wm_dom_attr(d, k, "href");
    if (!strcmp(nm, "hr") && menu.nitems && items[menu.nitems - 1].label) {
      items[menu.nitems++] = (CTUI_WM_MARKUP_MENU_ITEM){0};
    } else if (!strcmp(nm, "a") && href && *href) {
      CTUI_BUF b = {0};
      ctui_wm_dom_text(d, k, &b, 158);
      char *label = b.s && b.len ? b.s : strdup(href);
      if (b.s && !b.len) {
        free(b.s);
      }
      char *u = strdup(href);
      if (!label || !u) {
        free(label);
        free(u);
        continue;
      }
      items[menu.nitems++] = (CTUI_WM_MARKUP_MENU_ITEM){label, u};
    }
  }
  while (menu.nitems && !items[menu.nitems - 1].label) {
    menu.nitems--; /* no line last */
  }
  CTUI_WM_MARKUP_MENU *g =
      menu.nitems ? realloc(m->menus, sizeof *g * (size_t)(m->nmenus + 1))
                  : NULL;
  menu.items = g ? malloc(sizeof *menu.items * (size_t)menu.nitems) : NULL;
  if (!menu.items) {
    m->menus = g ? g : m->menus;
    for (int i = 0; i < menu.nitems; i++) {
      free(items[i].label);
      free(items[i].href);
    }
    return;
  }
  memcpy(menu.items, items, sizeof *menu.items * (size_t)menu.nitems);
  m->menus = g;
  m->menus[m->nmenus++] = menu;
}

static void walk(MU_HTML *h, const CTUI_WM_DOM *d, int root, int32_t *span) {
  int e = d->nodes[root].first;
  while (e >= 0) {
    const CTUI_WM_DOM_NODE *n = &d->nodes[e];
    int into = 0;
    if (n->type == CTUI_WM_DOM_TEXT) {
      el_text(h, d, e);
    } else if (n->type == CTUI_WM_DOM_ELEM) {
      int mode = walk_mode(h, d, e);
      if ((mode & W_SKIP) && h->st && h->st->el[e].dropdown) {
        dropdown(h, d, e);
      }
      if (!(mode & W_SKIP)) {
        h->m->nojoin = 1;
        if (span) {
          span[e * 2] = h->m->nspans;
        }
        int links = h->m->nlinks;
        el_open(h, d, e, mode);
        if (h->m->nlinks > links && h->link >= 0) {
          h->last_a = e;
          h->last_link = h->link;
        }
        into = n->first >= 0;
        if (h->st && !h->st->el[e].hidden &&
            ctui_wm_markup_html_replaced(h, d, e)) {
          into = 0;
        }
        if (!into && !is_void(d, e)) {
          el_close(h, d, e, mode);
        } else if (!into) {
          /* a void one has no end tag to close it (nor its control: an
           * <input tabindex=> on a scripted page is one) */
          ctl_close(h, e);
          ctui_wm_markup_html_box_pop(h, e);
        }
        if (!into && span) {
          span[e * 2 + 1] = h->m->nspans;
        }
      }
    }
    if (into) {
      e = n->first;
      continue;
    }
    /* up until there's a next sibling, each element left closed */
    while (e != root && d->nodes[e].next < 0) {
      e = d->nodes[e].parent;
      if (e == root) {
        break;
      }
      el_close(h, d, e, walk_mode(h, d, e));
      h->m->nojoin = 1;
      if (span) {
        span[e * 2 + 1] = h->m->nspans;
      }
    }
    if (e == root) {
      break;
    }
    e = d->nodes[e].next;
  }
}

/* the viewport (set_viewport()): the whole program's, one terminal */
static CTUI_WM_CSS_MEDIA g_media = {.width = 640, .height = 400};

CTUI_WM_CSS_MEDIA ctui_wm_markup_media(void) { return g_media; }

void ctui_wm_markup_set_viewport(int cols, int rows, int dark) {
  g_media = (CTUI_WM_CSS_MEDIA){.width = cols > 0 ? cols * 8 : 640,
                                .height = rows > 0 ? rows * 16 : 400,
                                .dark = dark};
}

/* st's grids appended to m's (a document's HTML blocks each bring
 * theirs), its boxes' grid numbers made m's: 0, or -1 without memory */
static int grids_take(CTUI_WM_MARKUP *m, CTUI_WM_CSS_STYLES *st, int n) {
  if (st->ngrids == 0) {
    return 0;
  }
  if (m->ngrids + st->ngrids > 0xfffe) {
    for (int e = 0; e < n; e++) {
      st->box[e].grid = 0;
      st->box[e].flow = st->box[e].flow == CTUI_WM_CSS_GRID_FLOW
                            ? CTUI_WM_CSS_FLEX_COLUMN
                            : st->box[e].flow;
    }
    return 0;
  }
  CTUI_WM_CSS_GRID *g =
      realloc(m->grids, sizeof *g * (size_t)(m->ngrids + st->ngrids));
  if (!g) {
    return -1;
  }
  memcpy(g + m->ngrids, st->grids, sizeof *g * (size_t)st->ngrids);
  for (int e = 0; e < n && m->ngrids; e++) {
    st->box[e].grid += st->box[e].grid ? (uint16_t)m->ngrids : 0;
  }
  m->grids = g;
  m->ngrids += st->ngrids;
  return 0;
}

static void html_dom(CTUI_WM_MARKUP *m, MU_NODE *parent, const CTUI_WM_DOM *d,
                     int32_t *span, const CTUI_WM_CSS_LINKED *linked) {
  MU_HTML h = {.m = m,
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
  CTUI_WM_CSS_SHEET **sheets = NULL;
  int ns = ctui_wm_css_page_sheets(d, &g_media, linked, &sheets);
  CTUI_WM_CSS_STYLES st = {0};
  if (ns >= 0 && ctui_wm_css_cascade(d, sheets, ns, &g_media, &st) == 0) {
    h.st = &st;
    m->targets = st.targets;
    h.box = calloc((size_t)d->nnodes, sizeof *h.box);
    if (!h.box || grids_take(m, &st, d->nnodes) != 0) {
      ctui_wm_css_styles_free(&st);
      h.st = NULL;
    }
  }
  ctui_wm_css_sheets_free(sheets, ns > 0 ? ns : 0);
  walk(&h, d, 0, span);
  if (h.st) {
    if (d == m->dom) {
      free(m->live);
      m->live = st.live;
      m->nlive = st.live ? st.n : 0;
      m->live_all = st.live_all;
      st.live = NULL;
    }
    ctui_wm_css_styles_free(&st);
  }
  free(h.box);
  free(h.room);
  ctui_wm_markup_html_leaf_close(&h);
  if (h.code) {
    h.code->open = 0;
  }
  for (MU_NODE *k = h.cur; k && k != parent; k = k->parent) {
    k->open = 0;
  }
}

void ctui_wm_markup_html_into(CTUI_WM_MARKUP *m, MU_NODE *parent, const char *s,
                              size_t n) {
  CTUI_WM_DOM *d = ctui_wm_dom_parse(s, n);
  if (d) {
    html_dom(m, parent, d, NULL, NULL);
    ctui_wm_dom_free(d);
  }
}

CTUI_WM_MARKUP *ctui_wm_markup_html(const char *text, size_t len) {
  return ctui_wm_markup_html_linked(text, len, NULL);
}

CTUI_WM_MARKUP *ctui_wm_markup_html_linked(const char *text, size_t len,
                                           const CTUI_WM_CSS_LINKED *linked) {
  return ctui_wm_markup_html_state(text, len, linked, NULL);
}

CTUI_WM_MARKUP *ctui_wm_markup_html_state(const char *text, size_t len,
                                          const CTUI_WM_CSS_LINKED *linked,
                                          const CTUI_WM_MARKUP_STATE *state) {
  CTUI_WM_MARKUP *m = ctui_wm_markup_new();
  if (m == NULL) {
    return NULL;
  }
  /* the document keeps its tree, and where each element's spans are */
  m->dom = ctui_wm_dom_parse(text, len);
  m->forms = state != NULL;
  m->scripted = state && state->scripted;
  if (m->dom) {
    ctui_wm_markup_state_apply(m->dom, state);
    m->dom_span = malloc(sizeof(int32_t) * 2 * (size_t)m->dom->nnodes);
    for (int i = 0; m->dom_span && i < m->dom->nnodes * 2; i++) {
      m->dom_span[i] = -1;
    }
    html_dom(m, m->root, m->dom, m->dom_span, linked);
    ctui_wm_markup_hit_index(m);
  }
  m->root->open = 0;
  ctui_logf(E_DBG,
            "[CTUI_WM:MARKUP] - html: %zu bytes, %d spans, %d links @ tick "
            "%d\n",
            len, m->nspans, m->nlinks, ctui_tick_advance());
  return m;
}

CTUI_WM_MARKUP *ctui_wm_markup_restyle(CTUI_WM_MARKUP *m,
                                       const CTUI_WM_CSS_LINKED *linked,
                                       const CTUI_WM_MARKUP_STATE *state) {
  if (!m || !m->dom) {
    return NULL;
  }
  CTUI_WM_MARKUP *n = ctui_wm_markup_new();
  if (!n) {
    return NULL;
  }
  /* the edits since its last making (they can make nodes: the spans' map
   * is sized after them) */
  ctui_wm_markup_state_apply(m->dom, state);
  n->dom_span = malloc(sizeof(int32_t) * 2 * (size_t)m->dom->nnodes);
  if (!n->dom_span) {
    ctui_wm_markup_free(n);
    return NULL;
  }
  for (int i = 0; i < m->dom->nnodes * 2; i++) {
    n->dom_span[i] = -1;
  }
  n->dom = m->dom;
  m->dom = NULL;
  n->forms = m->forms;
  n->scripted = m->scripted;
  html_dom(n, n->root, n->dom, n->dom_span, linked);
  ctui_wm_markup_hit_index(n);
  n->root->open = 0;
  ctui_logf(E_DBG,
            "[CTUI_WM:MARKUP] - restyle: %d nodes, %d spans, %d links @ tick "
            "%d\n",
            n->dom->nnodes, n->nspans, n->nlinks, ctui_tick_advance());
  return n;
}
