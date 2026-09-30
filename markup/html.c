/* strdup, strndup, strncasecmp are POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/markup_internal.h"

#include "ctui.h"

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
  char skip[12]; /* inside script/style/...: until its closing tag */
  int count[6];  /* open b/i/u/s/small/code tags */
  int link;
  int space; /* the last text ended in white space (or none yet) */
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
  int attr = h->leaf_attr;
  for (int i = 0; i < 5; i++) {
    if (h->count[i] > 0) {
      attr |= style_bits[i];
    }
  }
  int role = h->count[5] > 0 ? CTUI_WM_MARKUP_CODE
             : h->link >= 0  ? CTUI_WM_MARKUP_LINK
                             : h->leaf_role;
  ctui_wm_markup_span(h->m, s, n, role, attr, h->link);
  h->space = s[n - 1] == ' ';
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
        ctui_wm_buf_add(&h->code->text, ent, strlen(ent));
        i += k;
      } else if (s[i] != '\r') {
        ctui_wm_buf_add(&h->code->text, s + i, 1);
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
      while (i < n && is_ws(s[i])) {
        i++;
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
    memcpy(h->skip, nm, sizeof h->skip);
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

void ctui_wm_markup_html_into(CTUI_WM_MARKUP *m, MU_NODE *parent, const char *s,
                              size_t n) {
  H h = {.m = m, .cur = parent, .link = -1, .space = 1};
  size_t i = 0;
  while (i < n) {
    if (h.skip[0]) {
      /* raw text until "</name" */
      size_t k = strlen(h.skip);
      while (i < n &&
             !(s[i] == '<' && i + 1 < n && s[i + 1] == '/' && i + 2 + k <= n &&
               strncasecmp(s + i + 2, h.skip, k) == 0)) {
        i++;
      }
      h.skip[0] = '\0';
      continue;
    }
    if (s[i] == '<') {
      MU_TAG t;
      size_t len = ctui_wm_markup_tag(s + i, n - i, &t);
      if (len) {
        if (t.name[0]) {
          tag(&h, &t);
        }
        i += len;
        continue;
      }
    }
    size_t e = i + 1;
    while (e < n && s[e] != '<') {
      e++;
    }
    text(&h, s + i, e - i);
    i = e;
  }
  leaf_close(&h);
  if (h.code) {
    h.code->open = 0;
  }
  for (MU_NODE *k = h.cur; k && k != parent; k = k->parent) {
    k->open = 0;
  }
}

CTUI_WM_MARKUP *ctui_wm_markup_html(const char *text, size_t len) {
  CTUI_WM_MARKUP *m = ctui_wm_markup_new();
  if (m == NULL) {
    return NULL;
  }
  ctui_wm_markup_html_into(m, m->root, text, len);
  m->root->open = 0;
  ctui_logf(E_DBG,
            "[CTUI_WM:MARKUP] - html: %zu bytes, %d spans, %d links @ tick "
            "%d\n",
            len, m->nspans, m->nlinks, ctui_tick_advance());
  return m;
}
