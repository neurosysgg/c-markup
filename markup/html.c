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

/* HTML into the model, leniently: a tag opens or closes what it names
 * (lists, items, quotes, tables, rows, cells: containers; headings and
 * paragraphs: leaves taking text), text goes into the open leaf (one made
 * where there is none) with its white space collapsed, and a closing tag
 * nothing matches is ignored. div-like tags only end a paragraph: no node
 * of their own, so deeply nested mail layouts stay flat. */

static const int style_bits[] = {CTUI_ATTR_BOLD, CTUI_ATTR_ITALIC,
                                 CTUI_ATTR_UNDERLINE, CTUI_ATTR_STRIKE,
                                 CTUI_ATTR_DIM};

static int is_ws(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static int is(const char *name, const char *const *list) {
  for (; *list; list++) {
    if (strcmp(name, *list) == 0) {
      return 1;
    }
  }
  return 0;
}

static void leaf_close(MU_HTML *h) {
  if (h->leaf == NULL) {
    return;
  }
  /* its last white space goes (that before a quiet picture at its end
   * too: the text tier leaves the picture out) */
  CTUI_WM_MARKUP *m = h->m;
  int last = m->nspans - 1;
  while (last > h->leaf->sp && m->spans[last].img >= 0 &&
         m->spans[last].img < m->nimages &&
         m->images[m->spans[last].img].quiet) {
    last--;
  }
  if (m->nspans > h->leaf->sp) {
    MU_SPAN *l = &m->spans[last];
    while (!l->brk && l->len > 0 && m->text.s[l->off + l->len - 1] == ' ') {
      l->len--;
    }
  }
  h->leaf->nsp = m->nspans - h->leaf->sp;
  h->leaf->open = 0;
  h->leaf = NULL;
  h->space = 1;
  h->gap = 0;
}

/* a block just made: the lines its elements' margins leave above it,
 * and whether it's a fieldset's legend */
static void made(MU_HTML *h, MU_NODE *n) {
  if (n && h->pend >= 0) {
    n->space[0] = (int8_t)(n->space[0] > h->pend ? n->space[0] : h->pend);
  }
  h->pend = -1;
  if (n) {
    n->clear |= (uint8_t)h->pend_clear;
    h->pend_clear = 0;
  }
  if (n && h->legend && (n->type == MU_PARA || n->type == MU_HEADING)) {
    n->legend = 1;
    h->legend = 0;
  }
}

static MU_NODE *leaf_open(MU_HTML *h, int type, int level) {
  leaf_close(h);
  MU_NODE *at = h->cur;
  if (at->type == MU_TABLE || at->type == MU_ROW) {
    return NULL; /* text between cells: browsers move it out; dropped */
  }
  if (at->type == MU_LIST) {
    at = ctui_wm_markup_node(at, MU_ITEM);
    if (at == NULL) {
      return NULL;
    }
    made(h, at);
    h->cur = at;
  }
  MU_NODE *n = ctui_wm_markup_node(at, type);
  if (n == NULL) {
    return NULL;
  }
  made(h, n);
  n->level = level;
  n->talign = h->align == CTUI_WM_CSS_ALIGN_CENTER ? MU_ALIGN_CENTER
              : h->align == CTUI_WM_CSS_ALIGN_END  ? MU_ALIGN_RIGHT
                                                   : MU_ALIGN_NONE;
  n->sp = ctui_wm_markup_leaf(h->m);
  n->marquee = h->marquee;
  h->leaf = n;
  h->leaf_role = type == MU_HEADING ? (level <= 2 ? CTUI_WM_MARKUP_HEADING
                                                  : CTUI_WM_MARKUP_HEADING3)
                                    : CTUI_WM_MARKUP_TEXT;
  h->leaf_attr = type == MU_HEADING || (at->type == MU_CELL && at->header)
                     ? CTUI_ATTR_BOLD
                     : 0;
  h->space = 1;
  return n;
}

void ctui_wm_markup_html_add(MU_HTML *h, const char *s, size_t n) {
  if (n == 0) {
    return;
  }
  if (h->gap) {
    h->gap = 0;
    if (h->leaf && !h->space && !strchr(".,;:!?)]}", s[0])) {
      int keep = h->link;
      h->link = -1;
      ctui_wm_markup_html_add(h, " ", 1);
      h->link = keep;
    }
  }
  if (h->leaf == NULL && !leaf_open(h, MU_PARA, 0)) {
    return;
  }
  int attr = h->leaf_attr | h->css_attr;
  for (int i = 0; i < 5 && !h->st; i++) {
    if (h->count[i] > 0) {
      attr |= style_bits[i];
    }
  }
  int code = h->st ? h->mono > 0 : h->count[5] > 0;
  int role = h->role >= 0                             ? h->role
             : code                                   ? CTUI_WM_MARKUP_CODE
             : h->link >= 0 && h->link != h->ctl_link ? CTUI_WM_MARKUP_LINK
             : h->marking > 0                         ? CTUI_WM_MARKUP_MARK
                                                      : h->leaf_role;
  ctui_wm_markup_span_hue(h->m, s, n, role, attr, h->link, h->css_hue);
  h->space = s[n - 1] == ' ';
}

/* s[0..n) into the open <pre>, in the text's colour */
static void code_add(MU_HTML *h, const char *s, size_t n) {
  MU_NODE *c = h->code;
  if (h->css_hue && !c->hues.s) {
    ctui_wm_buf_add(&c->hues, "", 0);
    for (size_t k = 0; k < c->text.len; k++) {
      ctui_wm_buf_add(&c->hues, "", 1);
    }
  }
  ctui_wm_buf_add(&c->text, s, n);
  for (size_t k = 0; c->hues.s && k < n; k++) {
    char hue = (char)h->css_hue;
    ctui_wm_buf_add(&c->hues, &hue, 1);
  }
}

/* text between tags: entities decoded; white space collapsed, or kept
 * as it is inside <pre> */
void ctui_wm_markup_html_text(MU_HTML *h, const char *s, size_t n) {
  size_t i = 0;
  while (i < n) {
    char ent[8];
    size_t k = s[i] == '&' ? ctui_wm_markup_entity(s + i, n - i, ent) : 0;
    if (h->code) {
      if (k) {
        code_add(h, ent, strlen(ent));
        i += k;
      } else if (s[i] != '\r') {
        code_add(h, s + i, 1);
        i++;
      } else {
        i++;
      }
      continue;
    }
    if (k) {
      ctui_wm_markup_html_add(h, ent, strlen(ent));
      i += k;
    } else if (is_ws(s[i])) {
      int lines = 0;
      while (i < n && is_ws(s[i])) {
        lines += s[i] == '\n';
        i++;
      }
      if (h->preline && lines && (h->leaf || leaf_open(h, MU_PARA, 0))) {
        for (int k = 0; k < lines; k++) {
          ctui_wm_markup_break(h->m);
        }
        h->space = 1;
        continue;
      }
      if (!h->space && h->leaf) {
        ctui_wm_markup_html_add(h, " ", 1);
      }
    } else {
      size_t e = i + 1; /* at least the '&' that wasn't an entity */
      while (e < n && !is_ws(s[e]) && s[e] != '&') {
        e++;
      }
      ctui_wm_markup_html_add(h, s + i, e - i);
      i = e;
    }
  }
}

/* the nearest open node of type from cur up (not past a table when
 * looking for a list, and so on: the first container of another kind
 * that holds blocks stops it), or NULL */
static MU_NODE *up_to(MU_HTML *h, int type) {
  for (MU_NODE *n = h->cur; n; n = n->parent) {
    if (n->type == type) {
      return n;
    }
    if ((n->type == MU_CELL && type != MU_CELL && type != MU_ROW &&
         type != MU_TABLE) ||
        (n->type == MU_TABLE && type != MU_TABLE) || n->type == MU_DIV) {
      return NULL;
    }
  }
  return NULL;
}

static void pop_to(MU_HTML *h, MU_NODE *n) {
  if (n && n->parent) {
    leaf_close(h);
    for (MU_NODE *k = h->cur; k != n->parent; k = k->parent) {
      k->open = 0;
    }
    h->cur = n->parent;
  }
}

static MU_NODE *push(MU_HTML *h, int type) {
  leaf_close(h);
  if (ctui_wm_markup_depth(h->cur) > MU_MAX_DEPTH) {
    return NULL;
  }
  MU_NODE *n = ctui_wm_markup_node(h->cur, type);
  if (n) {
    made(h, n);
    h->cur = n;
  }
  return n;
}

static const char *const skipped[] = {"script",   "style", "head", "title",
                                      "template", "svg",   "math", NULL};
static const char *const blocks[] = {
    "p",       "div",        "section",  "article", "header",  "footer",
    "main",    "nav",        "aside",    "center",  "details", "summary",
    "figure",  "figcaption", "body",     "html",    "dl",      "dt",
    "dd",      "form",       "fieldset", "address", "caption", "picture",
    "marquee", NULL};

static void tag(MU_HTML *h, const MU_TAG *t) {
  const char *nm = t->name;
  if (h->code) {
    if (t->close && strcmp(nm, "pre") == 0) {
      h->code->open = 0;
      h->code = NULL;
    }
    return;
  }
  if (!t->close && !t->self && is(nm, skipped)) {
    return;
  }
  if (!t->close && t->id_len) {
    ctui_wm_markup_anchor(h->m, t->id, t->id_len);
  }
  if (!t->close && t->nm_len && strcmp(nm, "a") == 0) {
    ctui_wm_markup_anchor(h->m, t->nm, t->nm_len);
  }
  if (nm[0] == 'h' && nm[1] >= '1' && nm[1] <= '6' && !nm[2]) {
    if (t->close) {
      leaf_close(h);
    } else {
      leaf_open(h, MU_HEADING, nm[1] - '0');
    }
  } else if (is(nm, blocks)) {
    leaf_close(h);
    if (strcmp(nm, "marquee") == 0) {
      /* its text scrolls by: right, or back and forth */
      h->marquee =
          t->close ? 0
          : t->behavior_len == 9 && !strncasecmp(t->behavior, "alternate", 9)
              ? CTUI_WM_MARKUP_MARQUEE_ALTERNATE
          : t->direction_len == 5 && !strncasecmp(t->direction, "right", 5)
              ? CTUI_WM_MARKUP_MARQUEE_RIGHT
              : CTUI_WM_MARKUP_MARQUEE_LEFT;
    }
    if (!t->close && strcmp(nm, "summary") == 0 && leaf_open(h, MU_PARA, 0)) {
      h->leaf_attr = CTUI_ATTR_BOLD;
    }
  } else if (strcmp(nm, "ul") == 0 || strcmp(nm, "ol") == 0) {
    if (t->close) {
      pop_to(h, up_to(h, MU_LIST));
    } else {
      MU_NODE *l = push(h, MU_LIST);
      if (l) {
        l->ordered = nm[0] == 'o';
        l->start = 1;
      }
    }
  } else if (strcmp(nm, "li") == 0) {
    if (t->close) {
      pop_to(h, up_to(h, MU_ITEM));
      return;
    }
    /* an item still open in the same list ends here */
    MU_NODE *list = up_to(h, MU_LIST);
    if (list) {
      leaf_close(h);
      for (MU_NODE *k = h->cur; k != list; k = k->parent) {
        k->open = 0;
      }
      h->cur = list;
    } else if (!push(h, MU_LIST)) {
      return;
    }
    push(h, MU_ITEM);
  } else if (strcmp(nm, "blockquote") == 0) {
    if (t->close) {
      pop_to(h, up_to(h, MU_QUOTE));
    } else {
      push(h, MU_QUOTE);
    }
  } else if (strcmp(nm, "table") == 0) {
    if (t->close) {
      pop_to(h, up_to(h, MU_TABLE));
    } else {
      push(h, MU_TABLE);
    }
  } else if (strcmp(nm, "tr") == 0) {
    MU_NODE *table = up_to(h, MU_TABLE);
    if (t->close) {
      pop_to(h, up_to(h, MU_ROW));
    } else if (table) {
      leaf_close(h);
      h->cur = table;
      push(h, MU_ROW);
    }
  } else if (strcmp(nm, "td") == 0 || strcmp(nm, "th") == 0) {
    if (t->close) {
      pop_to(h, up_to(h, MU_CELL));
      return;
    }
    MU_NODE *row = up_to(h, MU_ROW);
    MU_NODE *table = up_to(h, MU_TABLE);
    if (row == NULL && table) {
      leaf_close(h);
      h->cur = table;
      row = push(h, MU_ROW);
    }
    if (row) {
      leaf_close(h);
      h->cur = row;
      MU_NODE *cell = push(h, MU_CELL);
      if (cell && nm[1] == 'h') {
        cell->header = row->header = 1;
      }
    }
  } else if (strcmp(nm, "pre") == 0 && !t->close) {
    leaf_close(h);
    if (h->cur->type != MU_TABLE && h->cur->type != MU_ROW &&
        (h->code = ctui_wm_markup_node(h->cur, MU_CODE)) != NULL) {
      made(h, h->code);
      ctui_wm_buf_add(&h->code->text, "", 0);
    }
  } else if (strcmp(nm, "hr") == 0) {
    leaf_close(h);
    if (h->cur->type != MU_TABLE && h->cur->type != MU_ROW) {
      MU_NODE *hr = ctui_wm_markup_node(h->cur, MU_HR);
      made(h, hr);
      if (hr) {
        hr->open = 0;
      }
    }
  } else if (strcmp(nm, "br") == 0) {
    if (h->leaf || leaf_open(h, MU_PARA, 0)) {
      ctui_wm_markup_break(h->m);
      h->space = 1;
    }
  } else if (strcmp(nm, "img") == 0) {
    if (!h->space && h->leaf) {
      ctui_wm_markup_html_add(h, " ", 1);
    }
    int saved = h->leaf_role;
    if (h->link < 0) {
      h->leaf_role = CTUI_WM_MARKUP_DIM;
    }
    /* its alt text stands for it (the picture where frames are drawn) */
    int img = t->src_len ? ctui_wm_markup_image(h->m, t->src, t->src_len) : -1;
    if (img >= 0) {
      CTUI_WM_MARKUP_IMAGE *im = &h->m->images[img];
      im->w = ctui_wm_markup_px_attr(t->width, t->width_len, &im->pct);
      int pct = 0;
      im->h = ctui_wm_markup_px_attr(t->height, t->height_len, &pct);
      im->h = pct ? 0 : im->h;
    }
    h->img = img;
    h->m->img = img;
    ctui_wm_markup_html_add(h, "[", 1);
    if (t->alt_len) {
      ctui_wm_markup_html_text(h, t->alt, t->alt_len);
    } else {
      ctui_wm_markup_html_add(h, "image", 5);
    }
    ctui_wm_markup_html_add(h, "]", 1);
    h->m->img = -1;
    h->leaf_role = saved;
  } else if (strcmp(nm, "a") == 0) {
    h->link = !t->close && t->href
                  ? ctui_wm_markup_link(h->m, t->href, t->href_len)
                  : h->ctl_link; /* a label's link again after one in it */
    if (h->link >= 0 && t->title_len) {
      ctui_wm_markup_link_title(h->m, h->link, t->title, t->title_len);
    }
    if (h->link >= 0 && !t->close && t->href && t->target_len) {
      ctui_wm_markup_link_target(h->m, h->link, t->target, t->target_len);
    }
  } else {
    int role = -1;
    int a = ctui_wm_markup_tag_style(nm, &role);
    int kind = role >= 0 ? 5 : -1;
    for (int i = 0; i < 5 && kind < 0; i++) {
      if (a == style_bits[i]) {
        kind = i;
      }
    }
    if (kind >= 0 && !t->self) {
      h->count[kind] += t->close ? (h->count[kind] > 0 ? -1 : 0) : 1;
    }
  }
}

/* an element as the tag reader would have read its start (or end) tag:
 * the attributes html.c looks at, pointing into the DOM's copy */
static void as_tag(const CTUI_WM_DOM *d, int e, int close, MU_TAG *t) {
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
  for (uint32_t a = n->attr; a < n->attr + n->nattr; a++) {
    const CTUI_WM_DOM_ATTR *x = &d->attrs[a];
    const char *an = d->pool.s + x->name;
    const char *v = d->src + x->raw;
    size_t vl = x->raw_len;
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
  return d->nodes[e].first < 0 && is(ctui_wm_dom_name(d, e), voids);
}

/* what an element's computed style does to the walk */
enum {
  W_SKIP = 1,  /* not shown: nothing of it */
  W_NOTAG = 2, /* no tag of its own (display: contents; a block tag made
                * inline: a nav's items in a row), only its content */
  W_BLOCK = 4, /* an inline tag made a block: a paragraph of its own */
  W_PRE = 8,   /* white-space kept (pre, pre-wrap): a <pre> of its own */
  W_MONO = 16, /* monospace starting inline: code */
};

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

static int is_block(int display) {
  return display == CTUI_WM_CSS_BLOCK || display == CTUI_WM_CSS_LIST_ITEM;
}

static int walk_mode(const MU_HTML *h, const CTUI_WM_DOM *d, int e) {
  const char *nm = ctui_wm_dom_name(d, e);
  if (!h->st) {
    return is(nm, skipped) ? W_SKIP : 0;
  }
  const CTUI_WM_CSS_STYLE *st = &h->st->el[e];
  const CTUI_WM_CSS_STYLE *ps = &h->st->el[d->nodes[e].parent];
  if (st->gone || (is(nm, skipped) && strcmp(nm, "svg"))) {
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
  } else if (st->display == CTUI_WM_CSS_INLINE && is(nm, inlinable)) {
    mode |= W_NOTAG;
  } else if (is_block(st->display) && !is(nm, structural) && !is(nm, blocks)) {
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
      is_block(st->display) && strcmp(nm, "pre") && !(mode & W_NOTAG)) {
    mode |= W_PRE;
  }
  if (st->mono && !ps->mono && st->display == CTUI_WM_CSS_INLINE &&
      st->ws != CTUI_WM_CSS_WS_PRE) {
    mode |= W_MONO;
  }
  return mode;
}

/* --- boxes (w2) --- */

/* how an element's box goes into the model */
enum {
  BOX_NONE,
  BOX_AROUND, /* a box node pushed before its own (a div, a paragraph) */
  BOX_INSIDE, /* pushed inside its own (an item: the marker outside) */
  BOX_ON,     /* on its own node (a list, a quote) */
};

static const char *const table_parts[] = {
    "table", "thead", "tbody", "tfoot", "tr", "td", "th", "caption", NULL};

static int limits(const CTUI_WM_CSS_SIZE *z) {
  return z->v >= 0 && !(z->pct && z->v >= 100 && z->off >= 0);
}

/* a box that shows something of its own in the terminal: columns of
 * padding or margin, a border, a width, a row of flex items */
static int box_shows(const CTUI_WM_CSS_BOX *b) {
  int border = !b->outline &&
               (b->border[0] || b->border[1] || b->border[2] || b->border[3]);
  return b->pad[CTUI_WM_CSS_LEFT] > 0 || b->pad[CTUI_WM_CSS_RIGHT] > 0 ||
         b->margin[CTUI_WM_CSS_LEFT] > 0 || b->margin[CTUI_WM_CSS_RIGHT] > 0 ||
         border || limits(&b->width) || limits(&b->max_width) ||
         b->flow == CTUI_WM_CSS_FLEX_ROW || b->flow == CTUI_WM_CSS_GRID_FLOW ||
         b->floated;
}

/* e's own background as a panel (CTUI_WM_CSS_PANEL_*): one its parent
 * hasn't -- the page's paper again only inside another (PAPER); not the
 * page's own (html, body), nor a rule's (its line's colour) */
static int own_panel(const MU_HTML *h, const CTUI_WM_DOM *d, int e) {
  int p = d->nodes[e].parent;
  const char *nm = ctui_wm_dom_name(d, e);
  if (p < 0 || h->st->el[e].bg == h->st->el[p].bg || !strcmp(nm, "body") ||
      !strcmp(nm, "html") || !strcmp(nm, "hr")) {
    return CTUI_WM_CSS_PANEL_NONE;
  }
  int c = h->st->el[e].panel;
  if (c != CTUI_WM_CSS_PANEL_NONE ||
      h->st->el[p].panel == CTUI_WM_CSS_PANEL_NONE) {
    return c;
  }
  /* back on the paper: only inside a panel that's drawn, not the body's
   * own background around the page's (Wikipedia's grey margins) */
  int a = p;
  while (d->nodes[a].parent >= 0 &&
         h->st->el[d->nodes[a].parent].bg == h->st->el[a].bg) {
    a = d->nodes[a].parent;
  }
  nm = ctui_wm_dom_name(d, a);
  return d->nodes[a].parent < 0 || !strcmp(nm, "body") || !strcmp(nm, "html")
             ? CTUI_WM_CSS_PANEL_NONE
             : CTUI_WM_CSS_PANEL_PAPER;
}

/* a box that shows something only where frames are drawn: a background
 * of its own, a shadow, a fieldset's group box, an outline */
static int box_looks(const MU_HTML *h, const CTUI_WM_DOM *d, int e) {
  return own_panel(h, d, e) || h->st->box[e].shadow || h->st->box[e].outline ||
         !strcmp(ctui_wm_dom_name(d, e), "fieldset");
}

/* the box node n made for element e: as its CSS says (boxed 1), or only
 * where frames are drawn (2: a background, a shadow, a fieldset -- 95's
 * group box, a 2 px groove unless the page draws a border) */
static void box_mark(const MU_HTML *h, const CTUI_WM_DOM *d, int e, MU_NODE *n,
                     int shows) {
  n->boxed = shows ? 1 : 2;
  n->panel = (uint8_t)own_panel(h, d, e);
  n->fieldset = !strcmp(ctui_wm_dom_name(d, e), "fieldset");
}

static int flex_item(const MU_HTML *h, const CTUI_WM_DOM *d, int e) {
  int p = d->nodes[e].parent;
  /* through display: contents, whose children are its parent's */
  while (p >= 0 && h->st->el[p].display == CTUI_WM_CSS_CONTENTS) {
    p = d->nodes[p].parent;
  }
  return p >= 0 && (h->st->box[p].flow == CTUI_WM_CSS_FLEX_ROW ||
                    h->st->box[p].flow == CTUI_WM_CSS_GRID_FLOW);
}

/* a percentage width outside a flex row or a float would only make a
 * narrow column here (inline blocks are laid out one under another, so
 * far); a flex item's and a float's are of what they're beside */
static void unsized(CTUI_WM_CSS_BOX *b, int item) {
  CTUI_WM_CSS_SIZE *z[] = {&b->width, &b->max_width};
  for (int i = 0; i < 2; i++) {
    if (!item && !b->floated && z[i]->pct) {
      *z[i] = (CTUI_WM_CSS_SIZE){.v = -1};
    }
  }
}

/* a button's label longer than this (bytes) is something else in one */
#define BUTTON_LABEL 48

/* what the walk draws as a control: brackets stand for its border */
static const char *const controls[] = {"button", "input", "select", "textarea",
                                       NULL};

static int box_kind(const MU_HTML *h, const CTUI_WM_DOM *d, int e, int mode) {
  if (!h->st || (mode & W_NOTAG)) {
    return BOX_NONE;
  }
  const char *nm = ctui_wm_dom_name(d, e);
  const CTUI_WM_CSS_BOX *b = &h->st->box[e];
  int item = flex_item(h, d, e);
  int list = !strcmp(nm, "ul") || !strcmp(nm, "ol");
  CTUI_WM_CSS_BOX sized = *b;
  unsized(&sized, item);
  if (b->floated && !strcmp(nm, "table") && is_block(h->st->el[e].display)) {
    return BOX_AROUND; /* a float round its table (an infobox) */
  }
  if (is(nm, table_parts) || !is_block(h->st->el[e].display) ||
      (!item && !box_shows(&sized) && !(list && b->left_set) &&
       !box_looks(h, d, e))) {
    return BOX_NONE;
  }
  return list || !strcmp(nm, "blockquote") ? BOX_ON
         : !strcmp(nm, "li")               ? BOX_INSIDE
                                           : BOX_AROUND;
}

static void box_push(MU_HTML *h, const CTUI_WM_DOM *d, int e) {
  MU_NODE *n = push(h, MU_DIV);
  if (n) {
    n->box = h->st->box[e];
    unsized(&n->box, flex_item(h, d, e));
    int shows = box_shows(&n->box) || flex_item(h, d, e);
    box_mark(h, d, e, n, shows);
    if (!strcmp(ctui_wm_dom_name(d, e), "table")) {
      /* a float round a table: the table draws its own, and among the
       * blocks it looks as it did without a box */
      memset(n->box.border, 0, sizeof n->box.border);
      memset(n->box.pad, 0, sizeof n->box.pad);
      n->box.margin[CTUI_WM_CSS_LEFT] = n->box.margin[CTUI_WM_CSS_RIGHT] = 0;
      n->box.shadow = 0;
      n->panel = 0;
    } else if (is(ctui_wm_dom_name(d, e), controls)) {
      /* its brackets are its border, the drawn control its looks */
      memset(n->box.border, 0, sizeof n->box.border);
      memset(n->box.pad, 0, sizeof n->box.pad);
      n->box.width = n->box.max_width = n->box.basis =
          (CTUI_WM_CSS_SIZE){.v = -1};
      n->box.shadow = 0;
      n->panel = 0;
    }
    h->box[e] = n;
  }
}

/* the box on the node e's tag just made (a list's left side as its
 * indent: the markers stand in it) */
static void box_on(MU_HTML *h, const CTUI_WM_DOM *d, int e, MU_NODE *n) {
  CTUI_WM_CSS_BOX b = h->st->box[e];
  if (n->type == MU_LIST) {
    int l = b.pad[CTUI_WM_CSS_LEFT] > 0 ? b.pad[CTUI_WM_CSS_LEFT] : 0;
    l += b.margin[CTUI_WM_CSS_LEFT] > 0 ? b.margin[CTUI_WM_CSS_LEFT] : 0;
    n->css_indent = b.left_set ? l + 1 : 0;
    b.pad[CTUI_WM_CSS_LEFT] = b.margin[CTUI_WM_CSS_LEFT] = 0;
  }
  unsized(&b, flex_item(h, d, e));
  n->box = b;
  int shows = box_shows(&b) || flex_item(h, d, e);
  if (shows || box_looks(h, d, e)) {
    box_mark(h, d, e, n, shows);
  }
}

/* e's box node popped, if it's still on the way up */
static void box_pop(MU_HTML *h, int e) {
  MU_NODE *b = h->box ? h->box[e] : NULL;
  for (MU_NODE *k = h->cur; b && k; k = k->parent) {
    if (k == b) {
      pop_to(h, b);
      break;
    }
  }
}

/* a column of an inline element's padding or margin, as a space (its
 * right side's before what comes next, unless that's punctuation); not
 * for a background image's room */
static void spacer(MU_HTML *h, const CTUI_WM_CSS_BOX *b, int side) {
  if (b->pad[side] + (b->margin[side] > 0 ? b->margin[side] : 0) <= 0 ||
      b->icon || !h->leaf || h->space) {
    return;
  }
  if (side == CTUI_WM_CSS_RIGHT) {
    h->gap = 1;
    return;
  }
  int keep = h->link;
  h->link = -1;
  ctui_wm_markup_html_add(h, " ", 1);
  h->link = keep;
}

/* 1 if inline element e is a chip: bordered all round, a short text
 * (a badge, a tag, a bordered link) and not in a control or code */
static int inline_chip(const MU_HTML *h, const CTUI_WM_DOM *d, int e) {
  const CTUI_WM_CSS_BOX *b = &h->st->box[e];
  if (h->chip || h->m->ctl || h->code ||
      h->st->el[e].display != CTUI_WM_CSS_INLINE) {
    return 0;
  }
  for (int s = 0; s < 4; s++) {
    if (!b->border[s]) {
      return 0;
    }
  }
  /* one line of text: nothing in it a block, a break or a control */
  static const char *const whole[] = {"br",  "button", "input",   "select",
                                      "img", "svg",    "textarea"};
  for (int k = ctui_wm_dom_next(d, e, e, 0); k >= 0;
       k = ctui_wm_dom_next(d, k, e, 0)) {
    if (d->nodes[k].type != CTUI_WM_DOM_ELEM || h->st->el[k].hidden) {
      continue;
    }
    if (h->st->el[k].display != CTUI_WM_CSS_INLINE) {
      return 0;
    }
    for (size_t w = 0; w < sizeof whole / sizeof *whole; w++) {
      if (!strcmp(ctui_wm_dom_name(d, k), whole[w])) {
        return 0;
      }
    }
  }
  CTUI_WM_BUF t = {0};
  ctui_wm_dom_text(d, e, &t, BUTTON_LABEL + 2);
  int ok = t.len > 0 && t.len <= BUTTON_LABEL;
  free(t.s);
  return ok;
}

/* a chip's edge: a column the layout only puts there when it lays chips
 * out (CTUI_WM_MARKUP_LAYOUT_CHIPS), blank where the frame is drawn; not
 * a space, which the leaf's end would trim */
static void chip_edge(MU_HTML *h, int right) {
  int keep = h->link, ctl = h->m->ctl, was = h->space;
  CTUI_WM_MARKUP *m = h->m;
  /* the white space around it as without it: a space it ends in comes
   * after the right edge (where a leaf's end trims it) */
  MU_SPAN *l = m->nspans && h->leaf && m->nspans > h->leaf->sp
                   ? &m->spans[m->nspans - 1]
                   : NULL;
  int moved = right && was && l && !l->brk && l->len &&
              m->text.s[l->off + l->len - 1] == ' ';
  if (moved) {
    l->len--;
  }
  h->link = -1;
  m->ctl = ctl | CTUI_WM_MARKUP_CTL_EDGE;
  ctui_wm_markup_html_word(h, "│", strlen("│"), CTUI_WM_MARKUP_DIM);
  m->ctl = right ? 0 : ctl;
  if (moved) {
    ctui_wm_markup_html_add(h, " ", 1);
  }
  h->link = keep;
  h->space = was;
}

static void generated(MU_HTML *h, uint32_t off) {
  if (off && !h->code) {
    ctui_wm_markup_html_text(h, h->st->text.s + off,
                             strlen(h->st->text.s + off));
  }
}

/* a button's drawn kind (CTUI_WM_MARKUP_CTL_BUTTON, | OFF), 0 when its
 * label is too long (a card someone made a button of: plain brackets) */
static int button_kind(const CTUI_WM_DOM *d, int e) {
  CTUI_WM_BUF b = {0};
  ctui_wm_dom_text(d, e, &b, BUTTON_LABEL + 2); /* past a trimmed space */
  int kind = b.len <= BUTTON_LABEL ? CTUI_WM_MARKUP_CTL_BUTTON : 0;
  free(b.s);
  if (kind && ctui_wm_dom_attr(d, e, "disabled")) {
    kind |= CTUI_WM_MARKUP_CTL_OFF;
  }
  return kind;
}

/* GitHub's alert (div.markdown-alert-note, ...): its role, 0 if e isn't
 * one */
static int alert_of(const CTUI_WM_DOM *d, int e) {
  static const char *const kinds[] = {
      "markdown-alert-note", "markdown-alert-tip", "markdown-alert-important",
      "markdown-alert-warning", "markdown-alert-caution"};
  if (strcmp(ctui_wm_dom_name(d, e), "div") != 0) {
    return 0;
  }
  for (int k = 0; k < 5; k++) {
    if (ctui_wm_dom_has_class(d, e, kinds[k])) {
      return CTUI_WM_MARKUP_NOTE + k;
    }
  }
  return 0;
}

/* 1 if the page styles hr element e (a border, a background of its own):
 * a flat line, not 95's etched one */
static int hr_styled(const MU_HTML *h, const CTUI_WM_DOM *d, int e) {
  const CTUI_WM_CSS_BOX *b = &h->st->box[e];
  int p = d->nodes[e].parent;
  return b->border[CTUI_WM_CSS_TOP] || b->border[CTUI_WM_CSS_BOTTOM] ||
         (p >= 0 && h->st->el[e].bg != h->st->el[p].bg);
}

/* cell e's vertical-align: its own, else its row's, its row group's
 * (CSS's inherit there), else HTML's middle */
static int cell_valign(const MU_HTML *h, const CTUI_WM_DOM *d, int e) {
  for (int k = e; k >= 0; k = d->nodes[k].parent) {
    if (h->st->box[k].valign) {
      return h->st->box[k].valign;
    }
    if (k != e && strcmp(ctui_wm_dom_name(d, k), "tr") &&
        strcmp(ctui_wm_dom_name(d, k), "tbody") &&
        strcmp(ctui_wm_dom_name(d, k), "thead") &&
        strcmp(ctui_wm_dom_name(d, k), "tfoot")) {
      break;
    }
  }
  return CTUI_WM_CSS_VALIGN_MIDDLE;
}

/* the lines a vertical gap of px leaves: none under a few px, then a
 * line, two for a wide one */
static int vlines(int px) { return px < 6 ? 0 : px < 40 ? 1 : 2; }

/* 1 if e's margins go into the lines between blocks: a block, not a
 * table's part (its rows are its own) */
static int spaced(const MU_HTML *h, const CTUI_WM_DOM *d, int e, int mode) {
  return h->st && !(mode & W_NOTAG) && is_block(h->st->el[e].display) &&
         !is(ctui_wm_dom_name(d, e), table_parts);
}

/* the lines e leaves above it (side 0) or below (1) where frames are
 * drawn: its margin, and its padding when nothing is drawn round it
 * (else the padding is inside); -1 when the page says nothing */
static int vspace(const MU_HTML *h, const CTUI_WM_DOM *d, int e, int side) {
  const CTUI_WM_CSS_BOX *b = &h->st->box[e];
  int drawn = b->border[side ? CTUI_WM_CSS_BOTTOM : CTUI_WM_CSS_TOP] ||
              b->shadow || own_panel(h, d, e) ||
              !strcmp(ctui_wm_dom_name(d, e), "fieldset");
  int pad = drawn ? 0 : b->vpx[2 + side];
  if (!(b->vset & (1u << side)) && pad == 0) {
    return -1;
  }
  return vlines(b->vpx[side] + pad);
}

/* a button that does something (sends or resets its form), a details'
 * <summary>, a label for a check box or radio button: a control's link
 * over its content (form.c), unless it's in a link already */
static void ctl_open(MU_HTML *h, const CTUI_WM_DOM *d, int e) {
  const char *nm = ctui_wm_dom_name(d, e);
  if (h->link >= 0 || h->ctl_el >= 0 || !h->st || !h->m->forms) {
    return;
  }
  if (!strcmp(nm, "button")) {
    const char *t = ctui_wm_dom_attr(d, e, "type");
    if ((t && strcasecmp(t, "submit") && strcasecmp(t, "reset")) ||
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
  } else {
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
  for (int i = 1; i < d->nnodes && map < 0; i++) {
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
      if (h->leaf || leaf_open(h, MU_PARA, 0)) {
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

static void el_open(MU_HTML *h, const CTUI_WM_DOM *d, int e, int mode) {
  MU_TAG t;
  if (mode & W_BLOCK) {
    leaf_close(h);
  }
  if (spaced(h, d, e, mode)) {
    /* margins in a row collapse: the most of them */
    int top = vspace(h, d, e, 0);
    h->pend = top > h->pend ? top : h->pend;
    h->pend_clear |= h->st->box[e].clear;
  }
  int alert = h->st && !(mode & W_NOTAG) ? alert_of(d, e) : 0;
  int kind = alert ? BOX_NONE : box_kind(h, d, e, mode);
  if (alert) {
    /* a quote of that kind (its own title in it), not a box */
    MU_NODE *q = push(h, MU_QUOTE);
    if (q) {
      q->alert = alert;
      q->titled = 1;
      h->box[e] = q;
    }
  }
  MU_NODE *was = h->cur;
  if (kind == BOX_AROUND) {
    box_push(h, d, e);
  }
  if (mode & W_PRE) {
    as_tag(d, e, 0, &t);
    tag(h, &t); /* its id, as an anchor */
    memcpy(t.name, "pre", 4);
    tag(h, &t);
  } else if (!(mode & W_NOTAG)) {
    as_tag(d, e, 0, &t);
    if (t.name[0]) {
      tag(h, &t);
    }
    if (!strcmp(t.name, "img")) {
      map_links(h, d, e);
    }
  } else {
    as_tag(d, e, 0, &t);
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
    h->cur->valign = cell_valign(h, d, e);
  } else if (!strcmp(el, "legend") && d->nodes[e].parent >= 0 &&
             h->box[d->nodes[e].parent] &&
             h->box[d->nodes[e].parent]->fieldset) {
    h->legend = 1;
  }
  if (!strcmp(el, "table") && h->cur->type == MU_TABLE) {
    h->cur->box.collapse = h->st->box[e].collapse;
  } else if (!strcmp(el, "hr") && last && last->type == MU_HR) {
    last->level = hr_styled(h, d, e);
  }
  if (kind == BOX_INSIDE) {
    box_push(h, d, e);
  } else if (kind == BOX_ON && h->cur != was &&
             (h->cur->type == MU_LIST || h->cur->type == MU_QUOTE)) {
    box_on(h, d, e, h->cur);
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
      int kind = button_kind(d, e);
      ctui_wm_markup_html_ctl(h, kind ? kind | CTUI_WM_MARKUP_CTL_EDGE : 0);
      ctl_open(h, d, e);
      ctui_wm_markup_html_word(h, "[ ", 2, CTUI_WM_MARKUP_MARK);
      h->m->ctl = kind;
    } else {
      ctl_open(h, d, e);
    }
    if (kind == BOX_NONE && !(mode & (W_BLOCK | W_NOTAG)) &&
        inline_chip(h, d, e)) {
      ctui_wm_markup_html_ctl(h, CTUI_WM_MARKUP_CTL_CHIP);
      h->chip = e + 1;
      chip_edge(h, 0);
    } else if (kind == BOX_NONE && st->display == CTUI_WM_CSS_INLINE) {
      spacer(h, &h->st->box[e], CTUI_WM_CSS_LEFT);
    }
    generated(h, st->before);
  }
}

static void el_close(MU_HTML *h, const CTUI_WM_DOM *d, int e, int mode) {
  MU_TAG t;
  const char *nm = ctui_wm_dom_name(d, e);
  if (h->st && !h->st->el[e].hidden) {
    h->css_attr = h->st->el[e].attr;
    h->css_hue = h->st->el[e].hue;
    generated(h, h->st->el[e].after);
    if (!strcmp(nm, "button")) {
      if (h->m->ctl) {
        h->m->ctl |= CTUI_WM_MARKUP_CTL_EDGE;
      }
      ctui_wm_markup_html_word(h, " ]", 2, CTUI_WM_MARKUP_MARK);
      h->m->ctl = 0;
    }
    ctl_close(h, e);
    if (h->chip == e + 1) {
      chip_edge(h, 1);
      h->chip = 0;
    } else if (!h->box[e] && h->st->el[e].display == CTUI_WM_CSS_INLINE &&
               !(mode & (W_BLOCK | W_NOTAG))) {
      spacer(h, &h->st->box[e], CTUI_WM_CSS_RIGHT);
    }
  }
  /* an item's box is inside it: closed before it */
  if (h->box && h->box[e] && !strcmp(nm, "li")) {
    box_pop(h, e);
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
    tag(h, &t);
  } else if (!(mode & W_NOTAG)) {
    as_tag(d, e, 1, &t);
    if (t.name[0]) {
      tag(h, &t);
    }
  }
  h->mono -= (mode & W_MONO) != 0;
  box_pop(h, e);
  if (mode & W_BLOCK) {
    leaf_close(h);
  }
  if (spaced(h, d, e, mode)) {
    /* below the last block it made (or the one before: an empty
     * element's margins collapse through) */
    int bottom = vspace(h, d, e, 1);
    MU_NODE *k = h->cur->nkids ? h->cur->kids[h->cur->nkids - 1] : NULL;
    if (bottom >= 0 && k && bottom > k->space[1]) {
      k->space[1] = (int8_t)bottom;
    }
    if (!strcmp(nm, "legend")) {
      h->legend = 0;
    }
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
  if (!h->st) {
    ctui_wm_markup_html_text(h, d->src + n->off, n->len);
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
  if ((h->sup > 0 || h->sub > 0) && script(h, d->src + n->off, n->len)) {
    h->preline = 0;
    h->m->bg = 0;
    return;
  }
  if (st->transform == CTUI_WM_CSS_TT_NONE) {
    ctui_wm_markup_html_text(h, d->src + n->off, n->len);
  } else {
    char *c = malloc(n->len ? n->len : 1);
    if (!c) {
      return;
    }
    memcpy(c, d->src + n->off, n->len);
    int word = h->space;
    for (uint32_t i = 0; i < n->len; i++) {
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
    ctui_wm_markup_html_text(h, c, n->len);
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
      CTUI_WM_BUF b = {0};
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
          box_pop(h, e); /* a void one has no end tag to close it */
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
  CTUI_WM_CSS_STYLES st;
  if (ns >= 0 && ctui_wm_css_cascade(d, sheets, ns, &g_media, &st) == 0) {
    h.st = &st;
    h.box = calloc((size_t)d->nnodes, sizeof *h.box);
    if (!h.box || grids_take(m, &st, d->nnodes) != 0) {
      ctui_wm_css_styles_free(&st);
      h.st = NULL;
    }
  }
  ctui_wm_css_sheets_free(sheets, ns > 0 ? ns : 0);
  walk(&h, d, 0, span);
  if (h.st) {
    ctui_wm_css_styles_free(&st);
  }
  free(h.box);
  leaf_close(&h);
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
  if (m->dom) {
    ctui_wm_markup_state_apply(m->dom, state);
    m->dom_span = malloc(sizeof(int32_t) * 2 * (size_t)m->dom->nnodes);
    for (int i = 0; m->dom_span && i < m->dom->nnodes * 2; i++) {
      m->dom_span[i] = -1;
    }
    html_dom(m, m->root, m->dom, m->dom_span, linked);
  }
  m->root->open = 0;
  ctui_logf(E_DBG,
            "[CTUI_WM:MARKUP] - html: %zu bytes, %d spans, %d links @ tick "
            "%d\n",
            len, m->nspans, m->nlinks, ctui_tick_advance());
  return m;
}
