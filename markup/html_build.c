/* HTML into markup nodes: the open leaf and containers, text added in the
 * styles open, what each tag does (html_internal.h) */
/* strdup, strndup, strncasecmp are POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/html_internal.h"

#include "markup/css.h"

#include "core/cell.h"
#include "json/buf.h"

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

int cmarkup_html_in_list(const char *name, const char *const *list) {
  for (; *list; list++) {
    if (strcmp(name, *list) == 0) {
      return 1;
    }
  }
  return 0;
}

void cmarkup_html_leaf_close(MU_HTML *h) {
  if (h->leaf == NULL) {
    return;
  }
  /* its last white space goes (that before a quiet picture at its end
   * too: the text tier leaves the picture out) */
  CMARKUP_MARKUP *m = h->m;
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

MU_NODE *cmarkup_html_leaf_open(MU_HTML *h, int type, int level) {
  cmarkup_html_leaf_close(h);
  MU_NODE *at = h->cur;
  if (at->type == MU_TABLE || at->type == MU_ROW) {
    return NULL; /* text between cells: browsers move it out; dropped */
  }
  if (at->type == MU_LIST) {
    at = cmarkup_node(at, MU_ITEM);
    if (at == NULL) {
      return NULL;
    }
    made(h, at);
    h->cur = at;
  }
  MU_NODE *n = cmarkup_node(at, type);
  if (n == NULL) {
    return NULL;
  }
  made(h, n);
  n->level = level;
  n->talign = h->align == CMARKUP_CSS_ALIGN_CENTER ? MU_ALIGN_CENTER
              : h->align == CMARKUP_CSS_ALIGN_END  ? MU_ALIGN_RIGHT
                                                   : MU_ALIGN_NONE;
  n->sp = cmarkup_leaf(h->m);
  n->marquee = h->marquee;
  h->leaf = n;
  h->leaf_role = type == MU_HEADING
                     ? (level <= 2 ? CMARKUP_HEADING : CMARKUP_HEADING3)
                     : CMARKUP_TEXT;
  h->leaf_attr = type == MU_HEADING || (at->type == MU_CELL && at->header)
                     ? CTUI_ATTR_BOLD
                     : 0;
  h->space = 1;
  return n;
}

void cmarkup_html_add(MU_HTML *h, const char *s, size_t n) {
  if (n == 0) {
    return;
  }
  if (h->gap) {
    h->gap = 0;
    if (h->leaf && !h->space && !strchr(".,;:!?)]}", s[0])) {
      int keep = h->link;
      h->link = -1;
      cmarkup_html_add(h, " ", 1);
      h->link = keep;
    }
  }
  if (h->leaf == NULL && !cmarkup_html_leaf_open(h, MU_PARA, 0)) {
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
             : code                                   ? CMARKUP_CODE
             : h->link >= 0 && h->link != h->ctl_link ? CMARKUP_LINK
             : h->marking > 0                         ? CMARKUP_MARK
                                                      : h->leaf_role;
  cmarkup_span_hue(h->m, s, n, role, attr, h->link, h->css_hue);
  h->space = s[n - 1] == ' ';
}

/* s[0..n) into the open <pre>, in the text's colour */
static void code_add(MU_HTML *h, const char *s, size_t n) {
  MU_NODE *c = h->code;
  if (h->css_hue && !c->hues.s) {
    ctui_buf_add(&c->hues, "", 0);
    for (size_t k = 0; k < c->text.len; k++) {
      ctui_buf_add(&c->hues, "", 1);
    }
  }
  ctui_buf_add(&c->text, s, n);
  for (size_t k = 0; c->hues.s && k < n; k++) {
    char hue = (char)h->css_hue;
    ctui_buf_add(&c->hues, &hue, 1);
  }
}

/* text between tags: entities decoded; white space collapsed, or kept
 * as it is inside <pre> */
void cmarkup_html_text(MU_HTML *h, const char *s, size_t n) {
  size_t i = 0;
  while (i < n) {
    char ent[8];
    size_t k = s[i] == '&' ? cmarkup_entity(s + i, n - i, ent) : 0;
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
      cmarkup_html_add(h, ent, strlen(ent));
      i += k;
    } else if (is_ws(s[i])) {
      int lines = 0;
      while (i < n && is_ws(s[i])) {
        lines += s[i] == '\n';
        i++;
      }
      if (h->preline && lines &&
          (h->leaf || cmarkup_html_leaf_open(h, MU_PARA, 0))) {
        for (int li = 0; li < lines; li++) {
          cmarkup_break(h->m);
        }
        h->space = 1;
        continue;
      }
      if (!h->space && h->leaf) {
        cmarkup_html_add(h, " ", 1);
      }
    } else {
      size_t e = i + 1; /* at least the '&' that wasn't an entity */
      while (e < n && !is_ws(s[e]) && s[e] != '&') {
        e++;
      }
      cmarkup_html_add(h, s + i, e - i);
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

void cmarkup_html_pop_to(MU_HTML *h, MU_NODE *n) {
  if (n && n->parent) {
    cmarkup_html_leaf_close(h);
    for (MU_NODE *k = h->cur; k != n->parent; k = k->parent) {
      k->open = 0;
    }
    h->cur = n->parent;
  }
}

MU_NODE *cmarkup_html_push(MU_HTML *h, int type) {
  cmarkup_html_leaf_close(h);
  if (cmarkup_depth(h->cur) > MU_MAX_DEPTH) {
    return NULL;
  }
  MU_NODE *n = cmarkup_node(h->cur, type);
  if (n) {
    made(h, n);
    h->cur = n;
  }
  return n;
}

const char *const cmarkup_html_skipped[] = {
    "script", "style", "head", "title", "template", "svg", "math", NULL};
const char *const cmarkup_html_blocks[] = {
    "p",       "div",        "section",  "article", "header",  "footer",
    "main",    "nav",        "aside",    "center",  "details", "summary",
    "figure",  "figcaption", "body",     "html",    "dl",      "dt",
    "dd",      "form",       "fieldset", "address", "caption", "picture",
    "marquee", NULL};

void cmarkup_html_tag(MU_HTML *h, const MU_TAG *t) {
  const char *nm = t->name;
  if (h->code) {
    if (t->close && strcmp(nm, "pre") == 0) {
      h->code->open = 0;
      h->code = NULL;
    }
    return;
  }
  if (!t->close && !t->self && cmarkup_html_in_list(nm, cmarkup_html_skipped)) {
    return;
  }
  if (!t->close && t->id_len) {
    cmarkup_anchor(h->m, t->id, t->id_len);
  }
  if (!t->close && t->nm_len && strcmp(nm, "a") == 0) {
    cmarkup_anchor(h->m, t->nm, t->nm_len);
  }
  if (nm[0] == 'h' && nm[1] >= '1' && nm[1] <= '6' && !nm[2]) {
    if (t->close) {
      cmarkup_html_leaf_close(h);
    } else {
      cmarkup_html_leaf_open(h, MU_HEADING, nm[1] - '0');
    }
  } else if (cmarkup_html_in_list(nm, cmarkup_html_blocks)) {
    cmarkup_html_leaf_close(h);
    if (strcmp(nm, "marquee") == 0) {
      /* its text scrolls by: right, or back and forth */
      h->marquee =
          t->close ? 0
          : t->behavior_len == 9 && !strncasecmp(t->behavior, "alternate", 9)
              ? CMARKUP_MARQUEE_ALTERNATE
          : t->direction_len == 5 && !strncasecmp(t->direction, "right", 5)
              ? CMARKUP_MARQUEE_RIGHT
              : CMARKUP_MARQUEE_LEFT;
    }
    if (!t->close && strcmp(nm, "summary") == 0 &&
        cmarkup_html_leaf_open(h, MU_PARA, 0)) {
      h->leaf_attr = CTUI_ATTR_BOLD;
    }
  } else if (strcmp(nm, "ul") == 0 || strcmp(nm, "ol") == 0) {
    if (t->close) {
      cmarkup_html_pop_to(h, up_to(h, MU_LIST));
    } else {
      MU_NODE *l = cmarkup_html_push(h, MU_LIST);
      if (l) {
        l->ordered = nm[0] == 'o';
        l->start = 1;
      }
    }
  } else if (strcmp(nm, "li") == 0) {
    if (t->close) {
      cmarkup_html_pop_to(h, up_to(h, MU_ITEM));
      return;
    }
    /* an item still open in the same list ends here */
    MU_NODE *list = up_to(h, MU_LIST);
    if (list) {
      cmarkup_html_leaf_close(h);
      for (MU_NODE *k = h->cur; k != list; k = k->parent) {
        k->open = 0;
      }
      h->cur = list;
    } else if (!cmarkup_html_push(h, MU_LIST)) {
      return;
    }
    cmarkup_html_push(h, MU_ITEM);
  } else if (strcmp(nm, "blockquote") == 0) {
    if (t->close) {
      cmarkup_html_pop_to(h, up_to(h, MU_QUOTE));
    } else {
      cmarkup_html_push(h, MU_QUOTE);
    }
  } else if (strcmp(nm, "table") == 0) {
    if (t->close) {
      cmarkup_html_pop_to(h, up_to(h, MU_TABLE));
    } else {
      cmarkup_html_push(h, MU_TABLE);
    }
  } else if (strcmp(nm, "tr") == 0) {
    MU_NODE *table = up_to(h, MU_TABLE);
    if (t->close) {
      cmarkup_html_pop_to(h, up_to(h, MU_ROW));
    } else if (table) {
      cmarkup_html_leaf_close(h);
      h->cur = table;
      cmarkup_html_push(h, MU_ROW);
    }
  } else if (strcmp(nm, "td") == 0 || strcmp(nm, "th") == 0) {
    if (t->close) {
      cmarkup_html_pop_to(h, up_to(h, MU_CELL));
      return;
    }
    MU_NODE *row = up_to(h, MU_ROW);
    MU_NODE *table = up_to(h, MU_TABLE);
    if (row == NULL && table) {
      cmarkup_html_leaf_close(h);
      h->cur = table;
      row = cmarkup_html_push(h, MU_ROW);
    }
    if (row) {
      cmarkup_html_leaf_close(h);
      h->cur = row;
      MU_NODE *cell = cmarkup_html_push(h, MU_CELL);
      if (cell && nm[1] == 'h') {
        cell->header = row->header = 1;
      }
    }
  } else if (strcmp(nm, "pre") == 0 && !t->close) {
    cmarkup_html_leaf_close(h);
    if (h->cur->type != MU_TABLE && h->cur->type != MU_ROW &&
        (h->code = cmarkup_node(h->cur, MU_CODE)) != NULL) {
      made(h, h->code);
      ctui_buf_add(&h->code->text, "", 0);
    }
  } else if (strcmp(nm, "hr") == 0) {
    cmarkup_html_leaf_close(h);
    if (h->cur->type != MU_TABLE && h->cur->type != MU_ROW) {
      MU_NODE *hr = cmarkup_node(h->cur, MU_HR);
      made(h, hr);
      if (hr) {
        hr->open = 0;
      }
    }
  } else if (strcmp(nm, "br") == 0) {
    if (h->leaf || cmarkup_html_leaf_open(h, MU_PARA, 0)) {
      cmarkup_break(h->m);
      h->space = 1;
    }
  } else if (strcmp(nm, "img") == 0) {
    if (!h->space && h->leaf) {
      cmarkup_html_add(h, " ", 1);
    }
    int saved = h->leaf_role;
    if (h->link < 0) {
      h->leaf_role = CMARKUP_DIM;
    }
    /* its alt text stands for it (the picture where frames are drawn) */
    int img = t->src_len ? cmarkup_image(h->m, t->src, t->src_len) : -1;
    if (img >= 0) {
      CMARKUP_IMAGE *im = &h->m->images[img];
      im->w = cmarkup_px_attr(t->width, t->width_len, &im->pct);
      int pct = 0;
      im->h = cmarkup_px_attr(t->height, t->height_len, &pct);
      im->h = pct ? 0 : im->h;
    }
    h->img = img;
    h->m->img = img;
    cmarkup_html_add(h, "[", 1);
    if (t->alt_len) {
      cmarkup_html_text(h, t->alt, t->alt_len);
    } else {
      cmarkup_html_add(h, "image", 5);
    }
    cmarkup_html_add(h, "]", 1);
    h->m->img = -1;
    h->leaf_role = saved;
  } else if (strcmp(nm, "a") == 0) {
    h->link = !t->close && t->href
                  ? cmarkup_link(h->m, t->href, t->href_len)
                  : h->ctl_link; /* a label's link again after one in it */
    if (h->link >= 0 && t->title_len) {
      cmarkup_link_title(h->m, h->link, t->title, t->title_len);
    }
    if (h->link >= 0 && !t->close && t->href && t->target_len) {
      cmarkup_link_target(h->m, h->link, t->target, t->target_len);
    }
  } else {
    int role = -1;
    int a = cmarkup_tag_style(nm, &role);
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
