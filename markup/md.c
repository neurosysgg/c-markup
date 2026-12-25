/* strdup, strndup, strncasecmp are POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/log.h"
#include "markup/markup_internal.h"

#include "core/cell.h"
#include "json/buf.h"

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
  CMARKUP_MARKUP *md;
  int prev_blank;
} MD_P;

static MU_NODE *last_open(const MU_NODE *node) {
  if (node->nkids == 0) {
    return NULL;
  }

  MU_NODE *last = node->kids[node->nkids - 1];
  return last->open ? last : NULL;
}

static void add_line(MU_NODE *node, const char *text) {
  ctui_buf_add(&node->text, text, strlen(text));
  ctui_buf_add(&node->text, "\n", 1);
}

static int spaces(const char *text) {
  int i = 0;
  while (text[i] == ' ') {
    i++;
  }

  return i;
}

static int is_blank(const char *text) { return text[spaces(text)] == '\0'; }

/* a thematic break: three or more of one of -*_, spaces between */
static int is_hr(const char *text) {
  char ch = *text;
  if (ch != '-' && ch != '*' && ch != '_') {
    return 0;
  }

  int count = 0;
  for (; *text; text++) {
    if (*text == ch) {
      count++;
    }

    else if (*text != ' ') {
      return 0;
    }
  }

  return count >= 3;
}

/* a list marker at text: its length (1 for "-", 3 for "12."), 0 if none */
static int list_marker(const char *text, int *ordered, long *num,
                       char *marker) {
  if ((*text == '-' || *text == '+' || *text == '*') &&
      (text[1] == ' ' || !text[1])) {
    *ordered = 0;
    *marker = *text;
    return 1;
  }

  int ndigits = 0;
  long value = 0;

  while (isdigit((unsigned char)text[ndigits]) && ndigits < 9) {
    value = value * 10 + (text[ndigits] - '0');
    ndigits++;
  }

  if (ndigits > 0 && (text[ndigits] == '.' || text[ndigits] == ')') &&
      (text[ndigits + 1] == ' ' || !text[ndigits + 1])) {
    *ordered = 1;
    *num = value;
    *marker = text[ndigits];

    return ndigits + 1;
  }

  return 0;
}

/* an opening code fence at text: its length, the char in *fence_char */
static int fence_open(const char *text, char *fence_char) {
  if (*text != '`' && *text != '~') {
    return 0;
  }

  int len = 0;
  while (text[len] == *text) {
    len++;
  }

  if (len < 3 || (*text == '`' && strchr(text + len, '`'))) {
    return 0;
  }

  *fence_char = *text;
  return len;
}

static int atx_level(const char *text) {
  int level = 0;
  while (text[level] == '#') {
    level++;
  }

  return level >= 1 && level <= 6 && (text[level] == ' ' || !text[level])
             ? level
             : 0;
}

/* would text start a block other than a paragraph (ends a lazy
 * continuation, a table) */
static int starts_block(const char *text) {
  int lead = spaces(text);
  if (lead > 3) {
    return 0;
  }

  text += lead;
  int ordered;
  long num;
  char ch;

  return *text == '>' || is_hr(text) || atx_level(text) ||
         fence_open(text, &ch) || list_marker(text, &ordered, &num, &ch);
}

/* a delimiter row's columns ("| :-- | --: |"), 0 if text isn't one */
static int table_delims(const char *text, unsigned char *align) {
  int ncols = 0;
  int pipes = 0;

  text += spaces(text);
  if (*text == '|') {
    text++;
    pipes++;
  }

  while (*text) {
    text += spaces(text);
    if (!*text) {
      break;
    }

    int left = *text == ':';
    if (left) {
      text++;
    }

    int dashes = 0;
    while (*text == '-') {
      text++;
      dashes++;
    }

    int right = *text == ':';
    if (right) {
      text++;
    }

    text += spaces(text);
    if (!dashes || (*text && *text != '|') || ncols == MU_MAX_COLS) {
      return 0;
    }

    align[ncols++] = left && right ? MU_ALIGN_CENTER
                     : right       ? MU_ALIGN_RIGHT
                     : left        ? MU_ALIGN_LEFT
                                   : MU_ALIGN_NONE;
    if (*text == '|') {
      text++;
      pipes++;
    }
  }

  return pipes || ncols > 1 ? ncols : 0;
}

/* the cells of a table row (unescaped pipes; an outer pair dropped) */
static int table_cells(const char *text, size_t len) {
  size_t i = 0;
  while (i < len && text[i] == ' ') {
    i++;
  }

  while (len > i && (text[len - 1] == ' ' || text[len - 1] == '\n')) {
    len--;
  }

  if (i < len && text[i] == '|') {
    i++;
  }

  int cells = 1;
  for (size_t k = i; k < len; k++) {
    if (text[k] == '\\' && k + 1 < len) {
      k++;
    }

    else if (text[k] == '|' && k + 1 < len) {
      cells++;
    }
  }

  return cells;
}

static char *ref_label(const char *text, size_t len) {
  char *out = malloc(len + 1);
  if (out == NULL) {
    return NULL;
  }

  size_t out_len = 0;
  int has_space = 0;

  for (size_t i = 0; i < len; i++) {
    unsigned char ch = (unsigned char)text[i];
    if (ch == ' ' || ch == '\t' || ch == '\n') {
      has_space = out_len > 0;
      continue;
    }

    if (has_space) {
      out[out_len++] = ' ';
      has_space = 0;
    }

    out[out_len++] = (char)tolower(ch);
  }

  out[out_len] = '\0';
  return out;
}

const char *cmarkup_ref(const CMARKUP_MARKUP *markup, const char *text,
                        size_t len) {
  char *label = ref_label(text, len);
  const char *url = NULL;

  for (int i = 0; label && i < markup->nrefs && !url; i++) {
    if (strcmp(markup->refs[i].label, label) == 0) {
      url = markup->refs[i].url;
    }
  }

  free(label);
  return url;
}

/* "[label]: url 'title'" at the start of text (one line): its length, 0 if
 * it isn't one; the first definition of a label counts */
static size_t ref_def(CMARKUP_MARKUP *markup, const char *text) {
  const char *cur = text + spaces(text);
  if (*cur != '[') {
    return 0;
  }

  const char *label_begin = ++cur;
  while (*cur && *cur != ']' && *cur != '\n' && *cur != '[') {
    cur += *cur == '\\' && cur[1] && cur[1] != '\n' ? 2 : 1;
  }

  if (*cur != ']' || cur == label_begin || cur[1] != ':') {
    return 0;
  }

  const char *label_end = cur;
  cur += 2;

  while (*cur == ' ') {
    cur++;
  }

  const char *url_begin = cur;
  const char *url_end;

  if (*cur == '<') {
    url_begin = ++cur;
    while (*cur && *cur != '>' && *cur != '\n') {
      cur++;
    }

    if (*cur != '>') {
      return 0;
    }

    url_end = cur++;
  }

  else {
    while (*cur && *cur != ' ' && *cur != '\n') {
      cur++;
    }

    url_end = cur;
    if (url_end == url_begin) {
      return 0;
    }
  }

  while (*cur == ' ') {
    cur++;
  }

  if (*cur == '"' || *cur == '\'' || *cur == '(') {
    char close = *cur == '(' ? ')' : *cur;
    cur++;

    while (*cur && *cur != close && *cur != '\n') {
      cur++;
    }

    if (*cur != close) {
      return 0;
    }

    cur++;
    while (*cur == ' ') {
      cur++;
    }
  }

  if (*cur && *cur != '\n') {
    return 0;
  }

  char *label = ref_label(label_begin, (size_t)(label_end - label_begin));
  if (label &&
      !cmarkup_ref(markup, label_begin, (size_t)(label_end - label_begin))) {
    if (markup->nrefs == markup->refs_cap) {
      int cap = markup->refs_cap ? markup->refs_cap * 2 : 8;
      MU_REF *grown = realloc(markup->refs, (size_t)cap * sizeof *grown);

      if (grown) {
        markup->refs = grown;
        markup->refs_cap = cap;
      }
    }

    char *url = strndup(url_begin, (size_t)(url_end - url_begin));
    if (markup->nrefs < markup->refs_cap && url) {
      markup->refs[markup->nrefs++] = (MU_REF){label, url};
      label = NULL;
      url = NULL;
    }

    free(url);
  }

  free(label);
  return (size_t)(cur - text) + (*cur == '\n');
}

static const struct {
  const char *tag;
  int role;
} alerts[] = {
    {"[!NOTE]", CMARKUP_NOTE},           {"[!TIP]", CMARKUP_TIP},
    {"[!IMPORTANT]", CMARKUP_IMPORTANT}, {"[!WARNING]", CMARKUP_WARNING},
    {"[!CAUTION]", CMARKUP_CAUTION},
};

static void node_close(CMARKUP_MARKUP *markup, MU_NODE *node) {
  MU_NODE *last = last_open(node);
  if (last) {
    node_close(markup, last);
  }

  node->open = 0;
  if (node->type == MU_PARA && node->text.s) {
    size_t at = 0;
    size_t def_len;

    while ((def_len = ref_def(markup, node->text.s + at)) > 0) {
      at += def_len;
    }

    if (at) {
      memmove(node->text.s, node->text.s + at, node->text.len - at + 1);
      node->text.len -= at;
    }
  }

  else if (node->type == MU_CODE && !node->fence && node->text.s) {
    /* an indented block's blank lines at its end aren't its */
    while (node->text.len >= 2 && node->text.s[node->text.len - 2] == '\n') {
      node->text.s[--node->text.len] = '\0';
    }
  }

  else if (node->type == MU_QUOTE && node->nkids &&
           node->kids[0]->type == MU_PARA && node->kids[0]->text.s) {
    CTUI_BUF *text = &node->kids[0]->text;
    for (size_t i = 0; i < sizeof alerts / sizeof *alerts; i++) {
      size_t len = strlen(alerts[i].tag);
      if (strncasecmp(text->s, alerts[i].tag, len) == 0 &&
          (text->s[len] == '\n' || text->s[len] == ' ')) {
        node->alert = alerts[i].role;
        len += text->s[len] == '\n' ? 1 : spaces(text->s + len);
        memmove(text->s, text->s + len, text->len - len + 1);
        text->len -= len;
        break;
      }
    }
  }
}

static void close_kids(CMARKUP_MARKUP *markup, MU_NODE *container) {
  MU_NODE *last = last_open(container);
  if (last) {
    node_close(markup, last);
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

/* container's last open child unless it's one itself: the leaf a line goes on
 * */
static MU_NODE *open_leaf(const MU_NODE *container) {
  MU_NODE *last = last_open(container);
  return last && (last->type == MU_QUOTE || last->type == MU_LIST ||
                  last->type == MU_ITEM)
             ? NULL
             : last;
}

/* 1: the open containers this line continues */
static void md_continue(MD_LINE *line) {
  const char *text = line->l;
  for (;;) {
    MU_NODE *last = last_open(line->c);
    if (last == NULL) {
      break;
    }

    if (last->type == MU_QUOTE) {
      int lead = spaces(text + line->pos);
      if (lead <= 3 && text[line->pos + lead] == '>') {
        line->pos += (size_t)lead + 1;
        line->pos += text[line->pos] == ' ';
        line->c = last;
        continue;
      }

      line->all = 0;
      break;
    }

    if (last->type == MU_LIST) {
      line->c = last;
      continue;
    }

    if (last->type == MU_ITEM) {
      if (is_blank(text + line->pos)) {
        line->pos += strlen(text + line->pos);
        line->c = last;
        continue;
      }

      if (spaces(text + line->pos) >= last->indent) {
        line->pos += (size_t)last->indent;
        line->c = last;
        continue;
      }

      line->all = 0;
    }

    break;
  }

  line->leaf = open_leaf(line->c);
}

/* the line as it is, if it can only go on what's open: code and HTML
 * when every container went on, a paragraph's lazy continuation when
 * some didn't (but the line would only be more paragraph); 1 if it went
 * so */
static int md_verbatim(MD_P *parser, const MD_LINE *line) {
  MU_NODE *leaf = line->leaf;
  const char *rest = line->l + line->pos;

  if (line->all && leaf && leaf->type == MU_CODE && leaf->fence) {
    int lead = spaces(rest);
    const char *text = rest + lead;
    int run_len = 0;

    while (text[run_len] == leaf->fence) {
      run_len++;
    }

    if (lead <= 3 && run_len >= leaf->fence_len && is_blank(text + run_len)) {
      node_close(parser->md, leaf);
    }

    else {
      int strip = lead < leaf->fence_indent ? lead : leaf->fence_indent;
      add_line(leaf, rest + strip);
    }

    parser->prev_blank = 0;
    return 1;
  }

  if (line->all && leaf && leaf->type == MU_RAW && leaf->html) {
    if (is_blank(rest)) {
      node_close(parser->md, leaf);
      parser->prev_blank = 1;
    }

    else {
      add_line(leaf, rest);
    }

    return 1;
  }

  MU_NODE *tip = parser->md->root;
  while (last_open(tip)) {
    tip = last_open(tip);
  }

  if (!line->all && tip->type == MU_PARA && !is_blank(rest) &&
      !starts_block(rest)) {
    add_line(tip, rest + spaces(rest));
    parser->prev_blank = 0;
    return 1;
  }

  return 0;
}

/* 2: new containers (quotes, list items): 0, or -1 without memory */
static int md_open(MD_P *parser, MD_LINE *line) {
  const char *text = line->l;
  MU_NODE *container = line->c;
  size_t pos = line->pos;

  for (;;) {
    int lead = spaces(text + pos);
    const char *rest = text + pos + lead;

    if (lead > 3 || cmarkup_depth(container) > MU_MAX_DEPTH) {
      break;
    }

    if (*rest == '>') {
      close_kids(parser->md, container);
      MU_NODE *quote = cmarkup_node(container, MU_QUOTE);

      if (quote == NULL) {
        return -1;
      }

      container = quote;
      pos += (size_t)lead + 1;
      pos += text[pos] == ' ';
      line->leaf = NULL;
      continue;
    }

    int ordered;
    long num = 0;
    char marker;
    int marker_len = list_marker(rest, &ordered, &num, &marker);

    if (marker_len == 0 || is_hr(rest)) {
      break;
    }

    MU_NODE *open_para = last_open(container);
    int after = spaces(rest + marker_len);
    int empty = !rest[marker_len + after];

    if (open_para && open_para->type == MU_PARA &&
        ((ordered && num != 1) || empty)) {
      break; /* can't interrupt a paragraph */
    }

    int indent = lead + marker_len + (empty || after > 4 ? 1 : after);
    if (container->type == MU_LIST &&
        (container->ordered != ordered || container->marker != marker)) {
      node_close(parser->md,
                 container); /* another kind of marker: another list */
      container = container->parent;
    }

    MU_NODE *list =
        container->type == MU_LIST ? container : last_open(container);
    if (list && list->type == MU_LIST && list->ordered == ordered &&
        list->marker == marker) {
      close_kids(parser->md, list);
      if (parser->prev_blank) {
        list->loose = 1;
      }
    }

    else {
      close_kids(parser->md, container);
      list = cmarkup_node(container, MU_LIST);

      if (list == NULL) {
        return -1;
      }

      list->ordered = ordered;
      list->start = num;
      list->marker = marker;
    }

    MU_NODE *item = cmarkup_node(list, MU_ITEM);
    if (item == NULL) {
      return -1;
    }

    item->indent = indent;
    size_t line_len = strlen(text + pos);
    pos += (size_t)indent < line_len ? (size_t)indent : line_len;
    const char *box = text + pos;

    if (box[0] == '[' && (box[1] == ' ' || box[1] == 'x' || box[1] == 'X') &&
        box[2] == ']' && (box[3] == ' ' || !box[3])) {
      item->task = box[1] != ' ';
      pos += box[3] ? 4 : 3;
    }

    container = item;
    line->leaf = NULL;
    parser->prev_blank = 0;
  }

  line->c = container;
  line->pos = pos;
  return 0;
}

/* an ATX heading (text at its first '#', level of them) in container */
static void atx_heading(MD_P *parser, MU_NODE *container, const char *text,
                        int level) {
  close_kids(parser->md, container);
  MU_NODE *heading = cmarkup_node(container, MU_HEADING);

  if (heading == NULL) {
    return;
  }

  heading->level = level;
  const char *title = text + level;
  title += spaces(title);
  size_t title_len = strlen(title);

  while (title_len > 0 && title[title_len - 1] == ' ') {
    title_len--;
  }

  size_t before_hashes = title_len;
  while (before_hashes > 0 && title[before_hashes - 1] == '#') {
    before_hashes--;
  }

  if (before_hashes == 0 || title[before_hashes - 1] == ' ') {
    title_len = before_hashes;
    while (title_len > 0 && title[title_len - 1] == ' ') {
      title_len--;
    }
  }

  ctui_buf_add(&heading->text, title, title_len);
  ctui_buf_add(&heading->text, "\n", 1);
  heading->open = 0;
}

/* a line's text (indented less than 4) in container, the open leaf there leaf:
 * the block it starts, or more of leaf */
static void md_block(MD_P *parser, MU_NODE *container, MU_NODE *leaf,
                     const char *text, int lead) {
  int is_para = leaf && leaf->type == MU_PARA;
  char fence_char;
  int fence_len = fence_open(text, &fence_char);

  if (fence_len) {
    close_kids(parser->md, container);
    MU_NODE *code = cmarkup_node(container, MU_CODE);

    if (code == NULL) {
      return;
    }

    code->fence = fence_char;
    code->fence_len = fence_len;
    code->fence_indent = lead;
    const char *info = text + fence_len + spaces(text + fence_len);
    size_t info_len = 0;

    while (info[info_len] && info[info_len] != ' ' &&
           info_len + 1 < sizeof code->info) {
      info_len++;
    }

    memcpy(code->info, info, info_len);
    return;
  }

  int level = atx_level(text);
  if (level) {
    atx_heading(parser, container, text, level);
    return;
  }

  if (is_para && (*text == '=' || *text == '-')) {
    size_t run_len = 0;
    while (text[run_len] == *text) {
      run_len++;
    }

    if (is_blank(text + run_len)) {
      node_close(parser->md, leaf); /* reference definitions go first */
      if (leaf->text.len > 0) {
        leaf->type = MU_HEADING;
        leaf->level = *text == '=' ? 1 : 2;
        return;
      }

      if (*text == '=') {
        leaf = NULL;
        is_para = 0;
      }
    }
  }

  if (is_hr(text)) {
    close_kids(parser->md, container);
    MU_NODE *hr = cmarkup_node(container, MU_HR);

    if (hr) {
      hr->open = 0;
    }

    return;
  }

  if (is_para && !strchr(leaf->text.s, '\n')[1] && strchr(leaf->text.s, '|')) {
    unsigned char align[MU_MAX_COLS];
    int cols = table_delims(text, align);

    if (cols && cols == table_cells(leaf->text.s, leaf->text.len)) {
      leaf->type = MU_RAW;
      leaf->ncols = cols;
      memcpy(leaf->align, align, (size_t)cols);

      return;
    }
  }

  if (leaf && leaf->type == MU_RAW && !leaf->html) {
    add_line(leaf, text);
    return;
  }

  if (!is_para && *text == '<' &&
      (isalpha((unsigned char)text[1]) || text[1] == '/' || text[1] == '!')) {
    close_kids(parser->md, container);
    MU_NODE *html = cmarkup_node(container, MU_RAW);

    if (html) {
      html->html = 1;
      add_line(html, text);
    }

    return;
  }

  if (!is_para) {
    close_kids(parser->md, container);
    leaf = cmarkup_node(container, MU_PARA);

    if (leaf == NULL) {
      return;
    }
  }

  add_line(leaf, text);
}

/* 3: the leaf -- what's open that the line didn't continue closed, a
 * blank line ending it, indented code, else the block it starts */
static void md_leaf(MD_P *parser, MD_LINE *line) {
  MU_NODE *container = line->c;
  MU_NODE *leaf = line->leaf;

  if (container->type == MU_LIST) {
    /* none of its items went on, and no new one came */
    node_close(parser->md, container);
    container = container->parent;
    leaf = NULL;
  }

  const char *rest = line->l + line->pos;
  if (leaf == NULL) {
    leaf = open_leaf(container);
  }

  MU_NODE *last = last_open(container);
  if (last && last != leaf) {
    close_kids(parser->md,
               container); /* a container this line didn't continue */
    leaf = NULL;
  }

  if (is_blank(rest)) {
    if (leaf && leaf->type == MU_CODE && !leaf->fence) {
      add_line(leaf, "");
    }

    else if (leaf) {
      node_close(parser->md, leaf);
    }

    parser->prev_blank = 1;
    return;
  }

  if (parser->prev_blank && container->type == MU_ITEM &&
      container->nkids > 0 && container->parent) {
    container->parent->loose = 1;
  }

  parser->prev_blank = 0;

  int lead = spaces(rest);
  int is_para = leaf && leaf->type == MU_PARA;

  if (lead >= 4 && !is_para) {
    if (!(leaf && leaf->type == MU_CODE && !leaf->fence)) {
      close_kids(parser->md, container);
      leaf = cmarkup_node(container, MU_CODE);

      if (leaf == NULL) {
        return;
      }
    }

    add_line(leaf, rest + 4);
    return;
  }

  if (lead >= 4) {
    add_line(leaf, rest + lead);
    return;
  }

  md_block(parser, container, leaf, rest + lead, lead);
}

static void md_line(MD_P *parser, char *text) {
  MD_LINE line = {.l = text, .c = parser->md->root, .all = 1};
  md_continue(&line);

  if (md_verbatim(parser, &line) || md_open(parser, &line) != 0) {
    return;
  }

  md_leaf(parser, &line);
}

/* one table row's cells (split at unescaped pipes, an outer pair
 * dropped) as cells of row, each a paragraph */
static void table_row(CMARKUP_MARKUP *markup, MU_NODE *row, const char *text,
                      size_t len, int ncols) {
  size_t i = 0;
  while (i < len && text[i] == ' ') {
    i++;
  }

  while (len > i && text[len - 1] == ' ') {
    len--;
  }

  if (i < len && text[i] == '|') {
    i++;
  }

  if (len > i && text[len - 1] == '|' && (len < 2 || text[len - 2] != '\\')) {
    len--;
  }

  for (int col = 0; col < ncols; col++) {
    size_t cell_end = i;
    while (cell_end < len && text[cell_end] != '|') {
      cell_end += text[cell_end] == '\\' && cell_end + 1 < len ? 2 : 1;
    }

    MU_NODE *cell = cmarkup_node(row, MU_CELL);
    if (cell == NULL) {
      return;
    }

    size_t begin = i;
    size_t end = cell_end < len ? cell_end : len;

    while (begin < end && text[begin] == ' ') {
      begin++;
    }

    while (end > begin && text[end - 1] == ' ') {
      end--;
    }

    MU_NODE *para = cmarkup_node(cell, MU_PARA);
    if (para == NULL) {
      return;
    }

    para->open = cell->open = 0;
    para->sp = cmarkup_leaf(markup);
    cmarkup_md_inline(markup, text + begin, end - begin, CMARKUP_TEXT,
                      row->header ? CTUI_ATTR_BOLD : 0);
    para->nsp = markup->nspans - para->sp;
    i = cell_end < len ? cell_end + 1 : len;
  }
}

/* after the blocks: every leaf's text parsed inline (reference links may
 * point forward, so not before), tables split into rows and cells, HTML
 * blocks through html.c */
static void finish(CMARKUP_MARKUP *markup, MU_NODE *node) {
  if (node->type == MU_PARA || node->type == MU_HEADING) {
    int role = node->type == MU_PARA ? CMARKUP_TEXT
               : node->level <= 2    ? CMARKUP_HEADING
                                     : CMARKUP_HEADING3;
    node->sp = cmarkup_leaf(markup);

    if (node->text.s) {
      size_t len = node->text.len;
      while (len > 0 &&
             (node->text.s[len - 1] == '\n' || node->text.s[len - 1] == ' ')) {
        len--;
      }

      cmarkup_md_inline(markup, node->text.s, len, role,
                        node->type == MU_HEADING ? CTUI_ATTR_BOLD : 0);
    }

    node->nsp = markup->nspans - node->sp;
    if (node->type == MU_HEADING) {
      cmarkup_slug(markup, node->sp);
    }

    free(node->text.s);
    node->text = (CTUI_BUF){0};
  }

  else if (node->type == MU_RAW && node->html) {
    node->type = MU_DIV;
    if (node->text.s) {
      cmarkup_html_into(markup, node, node->text.s, node->text.len);
    }

    free(node->text.s);
    node->text = (CTUI_BUF){0};
  }

  else if (node->type == MU_RAW) {
    node->type = MU_TABLE;
    const char *text = node->text.s;

    for (int r = 0; text && *text; r++) {
      const char *row_end = strchr(text, '\n');
      size_t len = row_end ? (size_t)(row_end - text) : strlen(text);
      MU_NODE *row = cmarkup_node(node, MU_ROW);

      if (row == NULL) {
        break;
      }

      row->header = r == 0;
      table_row(markup, row, text, len, node->ncols);
      text += len + (row_end != NULL);
    }

    free(node->text.s);
    node->text = (CTUI_BUF){0};
  }

  else {
    for (int i = 0; i < node->nkids; i++) {
      finish(markup, node->kids[i]);
    }
  }
}

CMARKUP_MARKUP *cmarkup_md(const char *text, size_t len) {
  CMARKUP_MARKUP *markup = cmarkup_new();
  if (markup == NULL) {
    return NULL;
  }

  MD_P parser = {.md = markup};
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
      }

      else if (ch == '\0') {
        ctui_buf_add(&line, "\xef\xbf\xbd", 3);
        col++;
      }

      else if (!(ch == '\r' && (i + 1 == len || text[i + 1] == '\n'))) {
        ctui_buf_add(&line, &ch, 1);
        col += ((unsigned char)ch & 0xc0) != 0x80;
      }
    }

    i++;
    md_line(&parser, line.s);
  }

  free(line.s);
  node_close(markup, markup->root);
  finish(markup, markup->root);
  cmarkup_logf(CMARKUP_LOG_DEBUG,
               "markdown: %zu bytes, %d spans, %d links, "
               "%d refs",
               len, markup->nspans, markup->nlinks, markup->nrefs);

  return markup;
}
