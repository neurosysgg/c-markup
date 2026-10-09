/* strdup, strndup, strncasecmp are POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/markup_internal.h"

#include "ctui.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* CommonMark's block phase, line by line: each line first continues the
 * open containers (quotes, list items) it can, then may open new ones,
 * then lands in a leaf (paragraph, heading, code, ...). Simplified where
 * READMEs never go (HTML blocks end at a blank line whatever opened them;
 * a reference definition takes one line). */

typedef struct {
  CTUI_WM_MARKUP *md;
  int prev_blank;
} MD_P;

static MU_NODE *last_open(const MU_NODE *n) {
  if (n->nkids == 0) {
    return NULL;
  }
  MU_NODE *k = n->kids[n->nkids - 1];
  return k->open ? k : NULL;
}

static void add_line(MU_NODE *n, const char *s) {
  ctui_buf_add(&n->text, s, strlen(s));
  ctui_buf_add(&n->text, "\n", 1);
}

static int spaces(const char *s) {
  int i = 0;
  while (s[i] == ' ') {
    i++;
  }
  return i;
}

static int is_blank(const char *s) { return s[spaces(s)] == '\0'; }

/* a thematic break: three or more of one of -*_, spaces between */
static int is_hr(const char *s) {
  char c = *s;
  if (c != '-' && c != '*' && c != '_') {
    return 0;
  }
  int count = 0;
  for (; *s; s++) {
    if (*s == c) {
      count++;
    } else if (*s != ' ') {
      return 0;
    }
  }
  return count >= 3;
}

/* a list marker at s: its length (1 for "-", 3 for "12."), 0 if none */
static int list_marker(const char *s, int *ordered, long *num, char *mch) {
  if ((*s == '-' || *s == '+' || *s == '*') && (s[1] == ' ' || !s[1])) {
    *ordered = 0;
    *mch = *s;
    return 1;
  }
  int d = 0;
  long v = 0;
  while (isdigit((unsigned char)s[d]) && d < 9) {
    v = v * 10 + (s[d] - '0');
    d++;
  }
  if (d > 0 && (s[d] == '.' || s[d] == ')') && (s[d + 1] == ' ' || !s[d + 1])) {
    *ordered = 1;
    *num = v;
    *mch = s[d];
    return d + 1;
  }
  return 0;
}

/* an opening code fence at s: its length, the char in *c */
static int fence_open(const char *s, char *c) {
  if (*s != '`' && *s != '~') {
    return 0;
  }
  int n = 0;
  while (s[n] == *s) {
    n++;
  }
  if (n < 3 || (*s == '`' && strchr(s + n, '`'))) {
    return 0;
  }
  *c = *s;
  return n;
}

static int atx_level(const char *s) {
  int n = 0;
  while (s[n] == '#') {
    n++;
  }
  return n >= 1 && n <= 6 && (s[n] == ' ' || !s[n]) ? n : 0;
}

/* would s start a block other than a paragraph (ends a lazy
 * continuation, a table) */
static int starts_block(const char *s) {
  int ind = spaces(s);
  if (ind > 3) {
    return 0;
  }
  s += ind;
  int ordered;
  long num;
  char c;
  return *s == '>' || is_hr(s) || atx_level(s) || fence_open(s, &c) ||
         list_marker(s, &ordered, &num, &c);
}

/* a delimiter row's columns ("| :-- | --: |"), 0 if s isn't one */
static int table_delims(const char *s, unsigned char *align) {
  int n = 0, pipes = 0;
  s += spaces(s);
  if (*s == '|') {
    s++;
    pipes++;
  }
  while (*s) {
    s += spaces(s);
    if (!*s) {
      break;
    }
    int left = *s == ':';
    if (left) {
      s++;
    }
    int dashes = 0;
    while (*s == '-') {
      s++;
      dashes++;
    }
    int right = *s == ':';
    if (right) {
      s++;
    }
    s += spaces(s);
    if (!dashes || (*s && *s != '|') || n == MU_MAX_COLS) {
      return 0;
    }
    align[n++] = left && right ? MU_ALIGN_CENTER
                 : right       ? MU_ALIGN_RIGHT
                 : left        ? MU_ALIGN_LEFT
                               : MU_ALIGN_NONE;
    if (*s == '|') {
      s++;
      pipes++;
    }
  }
  return pipes || n > 1 ? n : 0;
}

/* the cells of a table row (unescaped pipes; an outer pair dropped) */
static int table_cells(const char *s, size_t n) {
  size_t i = 0;
  while (i < n && s[i] == ' ') {
    i++;
  }
  while (n > i && (s[n - 1] == ' ' || s[n - 1] == '\n')) {
    n--;
  }
  if (i < n && s[i] == '|') {
    i++;
  }
  int cells = 1;
  for (size_t k = i; k < n; k++) {
    if (s[k] == '\\' && k + 1 < n) {
      k++;
    } else if (s[k] == '|' && k + 1 < n) {
      cells++;
    }
  }
  return cells;
}

static char *ref_label(const char *s, size_t n) {
  char *out = malloc(n + 1);
  if (out == NULL) {
    return NULL;
  }
  size_t k = 0;
  int sp = 0;
  for (size_t i = 0; i < n; i++) {
    unsigned char c = (unsigned char)s[i];
    if (c == ' ' || c == '\t' || c == '\n') {
      sp = k > 0;
      continue;
    }
    if (sp) {
      out[k++] = ' ';
      sp = 0;
    }
    out[k++] = (char)tolower(c);
  }
  out[k] = '\0';
  return out;
}

const char *ctui_wm_markup_ref(const CTUI_WM_MARKUP *md, const char *s,
                               size_t n) {
  char *label = ref_label(s, n);
  const char *url = NULL;
  for (int i = 0; label && i < md->nrefs && !url; i++) {
    if (strcmp(md->refs[i].label, label) == 0) {
      url = md->refs[i].url;
    }
  }
  free(label);
  return url;
}

/* "[label]: url 'title'" at the start of s (one line): its length, 0 if
 * it isn't one; the first definition of a label counts */
static size_t ref_def(CTUI_WM_MARKUP *md, const char *s) {
  const char *p = s + spaces(s);
  if (*p != '[') {
    return 0;
  }
  const char *lb = ++p;
  while (*p && *p != ']' && *p != '\n' && *p != '[') {
    p += *p == '\\' && p[1] && p[1] != '\n' ? 2 : 1;
  }
  if (*p != ']' || p == lb || p[1] != ':') {
    return 0;
  }
  const char *le = p;
  p += 2;
  while (*p == ' ') {
    p++;
  }
  const char *u = p, *ue;
  if (*p == '<') {
    u = ++p;
    while (*p && *p != '>' && *p != '\n') {
      p++;
    }
    if (*p != '>') {
      return 0;
    }
    ue = p++;
  } else {
    while (*p && *p != ' ' && *p != '\n') {
      p++;
    }
    ue = p;
    if (ue == u) {
      return 0;
    }
  }
  while (*p == ' ') {
    p++;
  }
  if (*p == '"' || *p == '\'' || *p == '(') {
    char close = *p == '(' ? ')' : *p;
    p++;
    while (*p && *p != close && *p != '\n') {
      p++;
    }
    if (*p != close) {
      return 0;
    }
    p++;
    while (*p == ' ') {
      p++;
    }
  }
  if (*p && *p != '\n') {
    return 0;
  }
  char *label = ref_label(lb, (size_t)(le - lb));
  if (label && !ctui_wm_markup_ref(md, lb, (size_t)(le - lb))) {
    if (md->nrefs == md->refs_cap) {
      int cap = md->refs_cap ? md->refs_cap * 2 : 8;
      MU_REF *r = realloc(md->refs, (size_t)cap * sizeof *r);
      if (r) {
        md->refs = r;
        md->refs_cap = cap;
      }
    }
    char *url = strndup(u, (size_t)(ue - u));
    if (md->nrefs < md->refs_cap && url) {
      md->refs[md->nrefs++] = (MU_REF){label, url};
      label = NULL;
      url = NULL;
    }
    free(url);
  }
  free(label);
  return (size_t)(p - s) + (*p == '\n');
}

static const struct {
  const char *tag;
  int role;
} alerts[] = {
    {"[!NOTE]", CTUI_WM_MARKUP_NOTE},
    {"[!TIP]", CTUI_WM_MARKUP_TIP},
    {"[!IMPORTANT]", CTUI_WM_MARKUP_IMPORTANT},
    {"[!WARNING]", CTUI_WM_MARKUP_WARNING},
    {"[!CAUTION]", CTUI_WM_MARKUP_CAUTION},
};

static void node_close(CTUI_WM_MARKUP *md, MU_NODE *n) {
  MU_NODE *k = last_open(n);
  if (k) {
    node_close(md, k);
  }
  n->open = 0;
  if (n->type == MU_PARA && n->text.s) {
    size_t at = 0, d;
    while ((d = ref_def(md, n->text.s + at)) > 0) {
      at += d;
    }
    if (at) {
      memmove(n->text.s, n->text.s + at, n->text.len - at + 1);
      n->text.len -= at;
    }
  } else if (n->type == MU_CODE && !n->fence && n->text.s) {
    /* an indented block's blank lines at its end aren't its */
    while (n->text.len >= 2 && n->text.s[n->text.len - 2] == '\n') {
      n->text.s[--n->text.len] = '\0';
    }
  } else if (n->type == MU_QUOTE && n->nkids && n->kids[0]->type == MU_PARA &&
             n->kids[0]->text.s) {
    CTUI_BUF *t = &n->kids[0]->text;
    for (size_t i = 0; i < sizeof alerts / sizeof *alerts; i++) {
      size_t len = strlen(alerts[i].tag);
      if (strncasecmp(t->s, alerts[i].tag, len) == 0 &&
          (t->s[len] == '\n' || t->s[len] == ' ')) {
        n->alert = alerts[i].role;
        len += t->s[len] == '\n' ? 1 : spaces(t->s + len);
        memmove(t->s, t->s + len, t->len - len + 1);
        t->len -= len;
        break;
      }
    }
  }
}

static void close_kids(CTUI_WM_MARKUP *md, MU_NODE *c) {
  MU_NODE *k = last_open(c);
  if (k) {
    node_close(md, k);
  }
}

/* a line being read: how far (pos), the container it has reached (c),
 * the open leaf there (NULL: none, or a container), and whether every
 * open container went on (all) */
typedef struct {
  char *l;
  size_t pos;
  MU_NODE *c, *leaf;
  int all;
} MD_LINE;

/* c's last open child unless it's a container: the leaf a line goes on */
static MU_NODE *open_leaf(const MU_NODE *c) {
  MU_NODE *k = last_open(c);
  return k && (k->type == MU_QUOTE || k->type == MU_LIST || k->type == MU_ITEM)
             ? NULL
             : k;
}

/* 1: the open containers this line continues */
static void md_continue(MD_LINE *x) {
  const char *l = x->l;
  for (;;) {
    MU_NODE *k = last_open(x->c);
    if (k == NULL) {
      break;
    }
    if (k->type == MU_QUOTE) {
      int ind = spaces(l + x->pos);
      if (ind <= 3 && l[x->pos + ind] == '>') {
        x->pos += (size_t)ind + 1;
        x->pos += l[x->pos] == ' ';
        x->c = k;
        continue;
      }
      x->all = 0;
      break;
    }
    if (k->type == MU_LIST) {
      x->c = k;
      continue;
    }
    if (k->type == MU_ITEM) {
      if (is_blank(l + x->pos)) {
        x->pos += strlen(l + x->pos);
        x->c = k;
        continue;
      }
      if (spaces(l + x->pos) >= k->indent) {
        x->pos += (size_t)k->indent;
        x->c = k;
        continue;
      }
      x->all = 0;
    }
    break;
  }
  x->leaf = open_leaf(x->c);
}

/* the line as it is, if it can only go on what's open: code and HTML
 * when every container went on, a paragraph's lazy continuation when
 * some didn't (but the line would only be more paragraph); 1 if it went
 * so */
static int md_verbatim(MD_P *p, const MD_LINE *x) {
  MU_NODE *leaf = x->leaf;
  const char *rest = x->l + x->pos;
  if (x->all && leaf && leaf->type == MU_CODE && leaf->fence) {
    int ind = spaces(rest);
    const char *s = rest + ind;
    int n = 0;
    while (s[n] == leaf->fence) {
      n++;
    }
    if (ind <= 3 && n >= leaf->fence_len && is_blank(s + n)) {
      node_close(p->md, leaf);
    } else {
      int strip = ind < leaf->fence_indent ? ind : leaf->fence_indent;
      add_line(leaf, rest + strip);
    }
    p->prev_blank = 0;
    return 1;
  }
  if (x->all && leaf && leaf->type == MU_RAW && leaf->html) {
    if (is_blank(rest)) {
      node_close(p->md, leaf);
      p->prev_blank = 1;
    } else {
      add_line(leaf, rest);
    }
    return 1;
  }
  MU_NODE *tip = p->md->root;
  while (last_open(tip)) {
    tip = last_open(tip);
  }
  if (!x->all && tip->type == MU_PARA && !is_blank(rest) &&
      !starts_block(rest)) {
    add_line(tip, rest + spaces(rest));
    p->prev_blank = 0;
    return 1;
  }
  return 0;
}

/* 2: new containers (quotes, list items): 0, or -1 without memory */
static int md_open(MD_P *p, MD_LINE *x) {
  const char *l = x->l;
  MU_NODE *c = x->c;
  size_t pos = x->pos;
  for (;;) {
    int ind = spaces(l + pos);
    const char *s = l + pos + ind;
    if (ind > 3 || ctui_wm_markup_depth(c) > MU_MAX_DEPTH) {
      break;
    }
    if (*s == '>') {
      close_kids(p->md, c);
      MU_NODE *q = ctui_wm_markup_node(c, MU_QUOTE);
      if (q == NULL) {
        return -1;
      }
      c = q;
      pos += (size_t)ind + 1;
      pos += l[pos] == ' ';
      x->leaf = NULL;
      continue;
    }
    int ordered;
    long num = 0;
    char mch;
    int mlen = list_marker(s, &ordered, &num, &mch);
    if (mlen == 0 || is_hr(s)) {
      break;
    }
    MU_NODE *open_para = last_open(c);
    int after = spaces(s + mlen);
    int empty = !s[mlen + after];
    if (open_para && open_para->type == MU_PARA &&
        ((ordered && num != 1) || empty)) {
      break; /* can't interrupt a paragraph */
    }
    int indent = ind + mlen + (empty || after > 4 ? 1 : after);
    if (c->type == MU_LIST && (c->ordered != ordered || c->marker != mch)) {
      node_close(p->md, c); /* another kind of marker: another list */
      c = c->parent;
    }
    MU_NODE *list = c->type == MU_LIST ? c : last_open(c);
    if (list && list->type == MU_LIST && list->ordered == ordered &&
        list->marker == mch) {
      close_kids(p->md, list);
      if (p->prev_blank) {
        list->loose = 1;
      }
    } else {
      close_kids(p->md, c);
      list = ctui_wm_markup_node(c, MU_LIST);
      if (list == NULL) {
        return -1;
      }
      list->ordered = ordered;
      list->start = num;
      list->marker = mch;
    }
    MU_NODE *item = ctui_wm_markup_node(list, MU_ITEM);
    if (item == NULL) {
      return -1;
    }
    item->indent = indent;
    size_t line_len = strlen(l + pos);
    pos += (size_t)indent < line_len ? (size_t)indent : line_len;
    const char *t = l + pos;
    if (t[0] == '[' && (t[1] == ' ' || t[1] == 'x' || t[1] == 'X') &&
        t[2] == ']' && (t[3] == ' ' || !t[3])) {
      item->task = t[1] != ' ';
      pos += t[3] ? 4 : 3;
    }
    c = item;
    x->leaf = NULL;
    p->prev_blank = 0;
  }
  x->c = c;
  x->pos = pos;
  return 0;
}

/* an ATX heading (s at its first '#', level of them) in c */
static void atx_heading(MD_P *p, MU_NODE *c, const char *s, int level) {
  close_kids(p->md, c);
  MU_NODE *h = ctui_wm_markup_node(c, MU_HEADING);
  if (h == NULL) {
    return;
  }
  h->level = level;
  const char *t = s + level;
  t += spaces(t);
  size_t n = strlen(t);
  while (n > 0 && t[n - 1] == ' ') {
    n--;
  }
  size_t k = n;
  while (k > 0 && t[k - 1] == '#') {
    k--;
  }
  if (k == 0 || t[k - 1] == ' ') {
    n = k;
    while (n > 0 && t[n - 1] == ' ') {
      n--;
    }
  }
  ctui_buf_add(&h->text, t, n);
  ctui_buf_add(&h->text, "\n", 1);
  h->open = 0;
}

/* a line's text s (indented less than 4) in c, the open leaf there leaf:
 * the block it starts, or more of leaf */
static void md_block(MD_P *p, MU_NODE *c, MU_NODE *leaf, const char *s,
                     int ind) {
  int para = leaf && leaf->type == MU_PARA;
  char fc;
  int flen = fence_open(s, &fc);
  if (flen) {
    close_kids(p->md, c);
    MU_NODE *code = ctui_wm_markup_node(c, MU_CODE);
    if (code == NULL) {
      return;
    }
    code->fence = fc;
    code->fence_len = flen;
    code->fence_indent = ind;
    const char *info = s + flen + spaces(s + flen);
    size_t il = 0;
    while (info[il] && info[il] != ' ' && il + 1 < sizeof code->info) {
      il++;
    }
    memcpy(code->info, info, il);
    return;
  }
  int level = atx_level(s);
  if (level) {
    atx_heading(p, c, s, level);
    return;
  }
  if (para && (*s == '=' || *s == '-')) {
    size_t n = 0;
    while (s[n] == *s) {
      n++;
    }
    if (is_blank(s + n)) {
      node_close(p->md, leaf); /* reference definitions go first */
      if (leaf->text.len > 0) {
        leaf->type = MU_HEADING;
        leaf->level = *s == '=' ? 1 : 2;
        return;
      }
      if (*s == '=') {
        leaf = NULL;
        para = 0;
      }
    }
  }
  if (is_hr(s)) {
    close_kids(p->md, c);
    MU_NODE *hr = ctui_wm_markup_node(c, MU_HR);
    if (hr) {
      hr->open = 0;
    }
    return;
  }
  if (para && !strchr(leaf->text.s, '\n')[1] && strchr(leaf->text.s, '|')) {
    unsigned char align[MU_MAX_COLS];
    int cols = table_delims(s, align);
    if (cols && cols == table_cells(leaf->text.s, leaf->text.len)) {
      leaf->type = MU_RAW;
      leaf->ncols = cols;
      memcpy(leaf->align, align, (size_t)cols);
      return;
    }
  }
  if (leaf && leaf->type == MU_RAW && !leaf->html) {
    add_line(leaf, s);
    return;
  }
  if (!para && *s == '<' &&
      (isalpha((unsigned char)s[1]) || s[1] == '/' || s[1] == '!')) {
    close_kids(p->md, c);
    MU_NODE *h = ctui_wm_markup_node(c, MU_RAW);
    if (h) {
      h->html = 1;
      add_line(h, s);
    }
    return;
  }
  if (!para) {
    close_kids(p->md, c);
    leaf = ctui_wm_markup_node(c, MU_PARA);
    if (leaf == NULL) {
      return;
    }
  }
  add_line(leaf, s);
}

/* 3: the leaf -- what's open that the line didn't continue closed, a
 * blank line ending it, indented code, else the block it starts */
static void md_leaf(MD_P *p, MD_LINE *x) {
  MU_NODE *c = x->c, *leaf = x->leaf;
  if (c->type == MU_LIST) {
    /* none of its items went on, and no new one came */
    node_close(p->md, c);
    c = c->parent;
    leaf = NULL;
  }
  const char *rest = x->l + x->pos;
  if (leaf == NULL) {
    leaf = open_leaf(c);
  }
  MU_NODE *ck = last_open(c);
  if (ck && ck != leaf) {
    close_kids(p->md, c); /* a container this line didn't continue */
    leaf = NULL;
  }
  if (is_blank(rest)) {
    if (leaf && leaf->type == MU_CODE && !leaf->fence) {
      add_line(leaf, "");
    } else if (leaf) {
      node_close(p->md, leaf);
    }
    p->prev_blank = 1;
    return;
  }
  if (p->prev_blank && c->type == MU_ITEM && c->nkids > 0 && c->parent) {
    c->parent->loose = 1;
  }
  p->prev_blank = 0;

  int ind = spaces(rest);
  int para = leaf && leaf->type == MU_PARA;
  if (ind >= 4 && !para) {
    if (!(leaf && leaf->type == MU_CODE && !leaf->fence)) {
      close_kids(p->md, c);
      leaf = ctui_wm_markup_node(c, MU_CODE);
      if (leaf == NULL) {
        return;
      }
    }
    add_line(leaf, rest + 4);
    return;
  }
  if (ind >= 4) {
    add_line(leaf, rest + ind);
    return;
  }
  md_block(p, c, leaf, rest + ind, ind);
}

static void md_line(MD_P *p, char *l) {
  MD_LINE x = {.l = l, .c = p->md->root, .all = 1};
  md_continue(&x);
  if (md_verbatim(p, &x) || md_open(p, &x) != 0) {
    return;
  }
  md_leaf(p, &x);
}

/* one table row's cells (split at unescaped pipes, an outer pair
 * dropped) as cells of row, each a paragraph */
static void table_row(CTUI_WM_MARKUP *m, MU_NODE *row, const char *s, size_t n,
                      int ncols) {
  size_t i = 0;
  while (i < n && s[i] == ' ') {
    i++;
  }
  while (n > i && s[n - 1] == ' ') {
    n--;
  }
  if (i < n && s[i] == '|') {
    i++;
  }
  if (n > i && s[n - 1] == '|' && (n < 2 || s[n - 2] != '\\')) {
    n--;
  }
  for (int col = 0; col < ncols; col++) {
    size_t e = i;
    while (e < n && s[e] != '|') {
      e += s[e] == '\\' && e + 1 < n ? 2 : 1;
    }
    MU_NODE *cell = ctui_wm_markup_node(row, MU_CELL);
    if (cell == NULL) {
      return;
    }
    size_t a = i, b = e < n ? e : n;
    while (a < b && s[a] == ' ') {
      a++;
    }
    while (b > a && s[b - 1] == ' ') {
      b--;
    }
    MU_NODE *para = ctui_wm_markup_node(cell, MU_PARA);
    if (para == NULL) {
      return;
    }
    para->open = cell->open = 0;
    para->sp = ctui_wm_markup_leaf(m);
    ctui_wm_markup_md_inline(m, s + a, b - a, CTUI_WM_MARKUP_TEXT,
                             row->header ? CTUI_ATTR_BOLD : 0);
    para->nsp = m->nspans - para->sp;
    i = e < n ? e + 1 : n;
  }
}

/* after the blocks: every leaf's text parsed inline (reference links may
 * point forward, so not before), tables split into rows and cells, HTML
 * blocks through html.c */
static void finish(CTUI_WM_MARKUP *m, MU_NODE *n) {
  if (n->type == MU_PARA || n->type == MU_HEADING) {
    int role = n->type == MU_PARA ? CTUI_WM_MARKUP_TEXT
               : n->level <= 2    ? CTUI_WM_MARKUP_HEADING
                                  : CTUI_WM_MARKUP_HEADING3;
    n->sp = ctui_wm_markup_leaf(m);
    if (n->text.s) {
      size_t len = n->text.len;
      while (len > 0 &&
             (n->text.s[len - 1] == '\n' || n->text.s[len - 1] == ' ')) {
        len--;
      }
      ctui_wm_markup_md_inline(m, n->text.s, len, role,
                               n->type == MU_HEADING ? CTUI_ATTR_BOLD : 0);
    }
    n->nsp = m->nspans - n->sp;
    if (n->type == MU_HEADING) {
      ctui_wm_markup_slug(m, n->sp);
    }
    free(n->text.s);
    n->text = (CTUI_BUF){0};
  } else if (n->type == MU_RAW && n->html) {
    n->type = MU_DIV;
    if (n->text.s) {
      ctui_wm_markup_html_into(m, n, n->text.s, n->text.len);
    }
    free(n->text.s);
    n->text = (CTUI_BUF){0};
  } else if (n->type == MU_RAW) {
    n->type = MU_TABLE;
    const char *s = n->text.s;
    for (int r = 0; s && *s; r++) {
      const char *e = strchr(s, '\n');
      size_t len = e ? (size_t)(e - s) : strlen(s);
      MU_NODE *row = ctui_wm_markup_node(n, MU_ROW);
      if (row == NULL) {
        break;
      }
      row->header = r == 0;
      table_row(m, row, s, len, n->ncols);
      s += len + (e != NULL);
    }
    free(n->text.s);
    n->text = (CTUI_BUF){0};
  } else {
    for (int i = 0; i < n->nkids; i++) {
      finish(m, n->kids[i]);
    }
  }
}

CTUI_WM_MARKUP *ctui_wm_markup_md(const char *text, size_t len) {
  CTUI_WM_MARKUP *md = ctui_wm_markup_new();
  if (md == NULL) {
    return NULL;
  }
  MD_P p = {.md = md};
  CTUI_BUF line = {0};
  size_t i = 0;
  while (i < len) {
    /* one line, tabs to the next multiple of 4, a NUL as U+FFFD */
    line.len = 0;
    ctui_buf_add(&line, "", 0);
    int col = 0;
    for (; i < len && text[i] != '\n'; i++) {
      char ch = text[i];
      if (ch == '\t') {
        do {
          ctui_buf_add(&line, " ", 1);
        } while (++col % 4);
      } else if (ch == '\0') {
        ctui_buf_add(&line, "\xef\xbf\xbd", 3);
        col++;
      } else if (!(ch == '\r' && (i + 1 == len || text[i + 1] == '\n'))) {
        ctui_buf_add(&line, &ch, 1);
        col += ((unsigned char)ch & 0xc0) != 0x80;
      }
    }
    i++;
    md_line(&p, line.s);
  }
  free(line.s);
  node_close(md, md->root);
  finish(md, md->root);
  ctui_logf(E_DBG,
            "[CTUI_WM:MARKUP] - markdown: %zu bytes, %d spans, %d links, "
            "%d refs @ tick %d\n",
            len, md->nspans, md->nlinks, md->nrefs, ctui_tick_advance());
  return md;
}
