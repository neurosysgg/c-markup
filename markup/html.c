/* strdup, strndup, strncasecmp are POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/css.h"
#include "markup/dom.h"
#include "markup/markup_internal.h"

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

typedef struct {
  CTUI_WM_MARKUP *m;
  MU_NODE *cur;  /* the container taking blocks */
  MU_NODE *leaf; /* the paragraph/heading taking text, or NULL */
  int leaf_role, leaf_attr;
  MU_NODE *code; /* an open <pre> */
  int count[6];  /* open b/i/u/s/small/code tags */
  int link;
  int space; /* the last text ended in white space (or none yet) */
  /* the computed styles (css.h), NULL = the tags alone decide: then the
   * text's attributes by CSS, the open inline monospace elements (code),
   * and whether newlines break (white-space: pre-line) */
  const CTUI_WM_CSS_STYLES *st;
  int css_attr;
  int css_hue; /* the text's colour, CTUI_WM_CSS_HUE_* */
  int mono;
  int preline;
  int role;     /* a role the next text takes over all (-1 none) */
  int marking;  /* open <mark>s */
  int sup, sub; /* open <sup>s, <sub>s */
  int align;    /* the text's text-align (CTUI_WM_CSS_ALIGN_*) */
} H;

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

static void leaf_close(H *h) {
  if (h->leaf == NULL) {
    return;
  }
  /* its last white space goes */
  CTUI_WM_MARKUP *m = h->m;
  if (m->nspans > h->leaf->sp) {
    MU_SPAN *l = &m->spans[m->nspans - 1];
    while (!l->brk && l->len > 0 && m->text.s[l->off + l->len - 1] == ' ') {
      l->len--;
    }
  }
  h->leaf->nsp = m->nspans - h->leaf->sp;
  h->leaf->open = 0;
  h->leaf = NULL;
  h->space = 1;
}

static MU_NODE *leaf_open(H *h, int type, int level) {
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
    h->cur = at;
  }
  MU_NODE *n = ctui_wm_markup_node(at, type);
  if (n == NULL) {
    return NULL;
  }
  n->level = level;
  n->talign = h->align == CTUI_WM_CSS_ALIGN_CENTER ? MU_ALIGN_CENTER
              : h->align == CTUI_WM_CSS_ALIGN_END  ? MU_ALIGN_RIGHT
                                                   : MU_ALIGN_NONE;
  n->sp = ctui_wm_markup_leaf(h->m);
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

static void add_text(H *h, const char *s, size_t n) {
  if (n == 0) {
    return;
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
  int role = h->role >= 0     ? h->role
             : code           ? CTUI_WM_MARKUP_CODE
             : h->link >= 0   ? CTUI_WM_MARKUP_LINK
             : h->marking > 0 ? CTUI_WM_MARKUP_MARK
                              : h->leaf_role;
  ctui_wm_markup_span_hue(h->m, s, n, role, attr, h->link, h->css_hue);
  h->space = s[n - 1] == ' ';
}

/* s[0..n) into the open <pre>, in the text's colour */
static void code_add(H *h, const char *s, size_t n) {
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
static void text(H *h, const char *s, size_t n) {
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
      add_text(h, ent, strlen(ent));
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
        add_text(h, " ", 1);
      }
    } else {
      size_t e = i + 1; /* at least the '&' that wasn't an entity */
      while (e < n && !is_ws(s[e]) && s[e] != '&') {
        e++;
      }
      add_text(h, s + i, e - i);
      i = e;
    }
  }
}

/* the nearest open node of type from cur up (not past a table when
 * looking for a list, and so on: the first container of another kind
 * that holds blocks stops it), or NULL */
static MU_NODE *up_to(H *h, int type) {
  for (MU_NODE *n = h->cur; n; n = n->parent) {
    if (n->type == type) {
      return n;
    }
    if ((n->type == MU_CELL && type != MU_CELL && type != MU_ROW &&
         type != MU_TABLE) ||
        (n->type == MU_TABLE && type != MU_TABLE)) {
      return NULL;
    }
  }
  return NULL;
}

static void pop_to(H *h, MU_NODE *n) {
  if (n && n->parent) {
    leaf_close(h);
    for (MU_NODE *k = h->cur; k != n->parent; k = k->parent) {
      k->open = 0;
    }
    h->cur = n->parent;
  }
}

static MU_NODE *push(H *h, int type) {
  leaf_close(h);
  if (ctui_wm_markup_depth(h->cur) > MU_MAX_DEPTH) {
    return NULL;
  }
  MU_NODE *n = ctui_wm_markup_node(h->cur, type);
  if (n) {
    h->cur = n;
  }
  return n;
}

static const char *const skipped[] = {"script",   "style", "head", "title",
                                      "template", "svg",   "math", NULL};
static const char *const blocks[] = {
    "p",        "div",     "section", "article",    "header",
    "footer",   "main",    "nav",     "aside",      "center",
    "details",  "summary", "figure",  "figcaption", "body",
    "html",     "dl",      "dt",      "dd",         "form",
    "fieldset", "address", "caption", "picture",    NULL};

static void tag(H *h, const MU_TAG *t) {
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
      ctui_wm_buf_add(&h->code->text, "", 0);
    }
  } else if (strcmp(nm, "hr") == 0) {
    leaf_close(h);
    if (h->cur->type != MU_TABLE && h->cur->type != MU_ROW) {
      MU_NODE *hr = ctui_wm_markup_node(h->cur, MU_HR);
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
      add_text(h, " ", 1);
    }
    int saved = h->leaf_role;
    if (h->link < 0) {
      h->leaf_role = CTUI_WM_MARKUP_DIM;
    }
    add_text(h, "[", 1);
    if (t->alt_len) {
      text(h, t->alt, t->alt_len);
    } else {
      add_text(h, "image", 5);
    }
    add_text(h, "]", 1);
    h->leaf_role = saved;
  } else if (strcmp(nm, "a") == 0) {
    h->link = !t->close && t->href
                  ? ctui_wm_markup_link(h->m, t->href, t->href_len)
                  : -1;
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

static int walk_mode(const H *h, const CTUI_WM_DOM *d, int e) {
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

/* s as its own words: a control's or a placeholder's, in role */
static void word(H *h, const char *s, size_t n, int role) {
  int keep = h->role;
  h->role = role;
  text(h, s, n);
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
static void media_link(H *h, const char *label, const char *url, size_t len) {
  int keep = h->link;
  if (!h->space && h->leaf) {
    add_text(h, " ", 1);
  }
  if (url && len) {
    h->link = ctui_wm_markup_link(h->m, url, len);
  }
  word(h, label, strlen(label), h->link >= 0 ? -1 : CTUI_WM_MARKUP_DIM);
  h->link = keep;
}

/* an element drawn as a whole, its children not walked (a form control,
 * a video, an svg's title): 1 if e is one */
static int replaced(H *h, const CTUI_WM_DOM *d, int e) {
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
      add_text(h, " ", 1);
    }
    if (!strcasecmp(type, "checkbox")) {
      v = ctui_wm_dom_attr(d, e, "checked") ? "☑" : "☐";
      word(h, v, strlen(v), CTUI_WM_MARKUP_MARK);
    } else if (!strcasecmp(type, "radio")) {
      v = ctui_wm_dom_attr(d, e, "checked") ? "(•)" : "( )";
      word(h, v, strlen(v), CTUI_WM_MARKUP_MARK);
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
      word(h, b.s, b.len, CTUI_WM_MARKUP_MARK);
    } else {
      const char *ph = ctui_wm_dom_attr(d, e, "placeholder");
      int empty = !val || !*val;
      int secret = !strcasecmp(type, "password");
      ctui_wm_buf_printf(&b, "[ %s%s ]",
                         empty    ? (ph ? ph : "")
                         : secret ? "••••"
                                  : val,
                         empty ? "…" : "");
      word(h, b.s, b.len, empty ? CTUI_WM_MARKUP_DIM : CTUI_WM_MARKUP_MARK);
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
      add_text(h, " ", 1);
    }
    ctui_wm_buf_add(&b, "[ ", 2);
    if (pick >= 0) {
      ctui_wm_dom_text(d, pick, &b, 60);
    }
    ctui_wm_buf_add(&b, " ▾ ]", strlen(" ▾ ]"));
    word(h, b.s, b.len, CTUI_WM_MARKUP_MARK);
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
      add_text(h, " ", 1);
    }
    word(h, b.s, b.len, empty ? CTUI_WM_MARKUP_DIM : CTUI_WM_MARKUP_MARK);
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

static void generated(H *h, uint32_t off) {
  if (off && !h->code) {
    text(h, h->st->text.s + off, strlen(h->st->text.s + off));
  }
}

static void el_open(H *h, const CTUI_WM_DOM *d, int e, int mode) {
  MU_TAG t;
  if (mode & W_BLOCK) {
    leaf_close(h);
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
  } else {
    as_tag(d, e, 0, &t);
    if (t.id_len) {
      ctui_wm_markup_anchor(h->m, t.id, t.id_len);
    }
  }
  if (!h->st) {
    return;
  }
  const CTUI_WM_CSS_STYLE *st = &h->st->el[e];
  if (!strcmp(ctui_wm_dom_name(d, e), "li") && !(mode & W_NOTAG) &&
      h->cur->type == MU_ITEM) {
    h->cur->mark = st->display == CTUI_WM_CSS_LIST_ITEM
                       ? st->list + 1
                       : CTUI_WM_CSS_LIST_NONE + 1;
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
        add_text(h, " ", 1);
      }
      word(h, "[ ", 2, CTUI_WM_MARKUP_MARK);
    }
    generated(h, st->before);
  }
}

static void el_close(H *h, const CTUI_WM_DOM *d, int e, int mode) {
  MU_TAG t;
  const char *nm = ctui_wm_dom_name(d, e);
  if (h->st && !h->st->el[e].hidden) {
    h->css_attr = h->st->el[e].attr;
    h->css_hue = h->st->el[e].hue;
    generated(h, h->st->el[e].after);
    if (!strcmp(nm, "button")) {
      word(h, " ]", 2, CTUI_WM_MARKUP_MARK);
    }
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
  if (mode & W_BLOCK) {
    leaf_close(h);
  }
}

/* text in <sup> / <sub> as Unicode's super- and subscripts when all of
 * it has them ("x²", "H₂O"): 1 if it did */
static int script(H *h, const char *s, size_t n) {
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
  add_text(h, out, o);
  h->css_attr = keep;
  return 1;
}

/* a text node's text: hidden, transformed, its newlines kept (pre-line) */
static void el_text(H *h, const CTUI_WM_DOM *d, int e) {
  const CTUI_WM_DOM_NODE *n = &d->nodes[e];
  if (!h->st) {
    text(h, d->src + n->off, n->len);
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
  if ((h->sup > 0 || h->sub > 0) && script(h, d->src + n->off, n->len)) {
    h->preline = 0;
    return;
  }
  if (st->transform == CTUI_WM_CSS_TT_NONE) {
    text(h, d->src + n->off, n->len);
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
    text(h, c, n->len);
    free(c);
  }
  h->preline = 0;
}

/* d's nodes under root, in document order, as the tags and text they
 * were (as their computed styles say, with them); span (d's size x 2, or
 * NULL) gets each element's first span and the one after its last */
static void walk(H *h, const CTUI_WM_DOM *d, int root, int32_t *span) {
  int e = d->nodes[root].first;
  while (e >= 0) {
    const CTUI_WM_DOM_NODE *n = &d->nodes[e];
    int into = 0;
    if (n->type == CTUI_WM_DOM_TEXT) {
      el_text(h, d, e);
    } else if (n->type == CTUI_WM_DOM_ELEM) {
      int mode = walk_mode(h, d, e);
      if (!(mode & W_SKIP)) {
        h->m->nojoin = 1;
        if (span) {
          span[e * 2] = h->m->nspans;
        }
        el_open(h, d, e, mode);
        into = n->first >= 0;
        if (h->st && !h->st->el[e].hidden && replaced(h, d, e)) {
          into = 0;
        }
        if (!into && !is_void(d, e)) {
          el_close(h, d, e, mode);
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

void ctui_wm_markup_set_viewport(int cols, int rows, int dark) {
  g_media = (CTUI_WM_CSS_MEDIA){.width = cols > 0 ? cols * 8 : 640,
                                .height = rows > 0 ? rows * 16 : 400,
                                .dark = dark};
}

static void html_dom(CTUI_WM_MARKUP *m, MU_NODE *parent, const CTUI_WM_DOM *d,
                     int32_t *span, const CTUI_WM_CSS_LINKED *linked) {
  H h = {.m = m, .cur = parent, .link = -1, .space = 1, .role = -1};
  /* its styles: the page's <style>s and linked sheets, style attributes,
   * HTML's own */
  CTUI_WM_CSS_SHEET **sheets = NULL;
  int ns = ctui_wm_css_page_sheets(d, &g_media, linked, &sheets);
  CTUI_WM_CSS_STYLES st;
  if (ns >= 0 && ctui_wm_css_cascade(d, sheets, ns, &g_media, &st) == 0) {
    h.st = &st;
  }
  ctui_wm_css_sheets_free(sheets, ns > 0 ? ns : 0);
  walk(&h, d, 0, span);
  if (h.st) {
    ctui_wm_css_styles_free(&st);
  }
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
  CTUI_WM_MARKUP *m = ctui_wm_markup_new();
  if (m == NULL) {
    return NULL;
  }
  /* the document keeps its tree, and where each element's spans are */
  m->dom = ctui_wm_dom_parse(text, len);
  if (m->dom) {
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
