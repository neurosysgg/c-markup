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

static int is_ws(char ch) {
  return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f';
}

int cmarkup_html_in_list(const char *name, const char *const *list) {
  for (; *list; list++) {
    if (strcmp(name, *list) == 0) {
      return 1;
    }
  }

  return 0;
}

void cmarkup_html_leaf_close(MU_HTML *html) {
  if (html->leaf == NULL) {
    return;
  }

  /* its last white space goes (that before a quiet picture at its end
   * too: the text tier leaves the picture out) */
  CMARKUP_MARKUP *markup = html->m;
  int last = markup->nspans - 1;

  while (last > html->leaf->sp && markup->spans[last].img >= 0 &&
         markup->spans[last].img < markup->nimages &&
         markup->images[markup->spans[last].img].quiet) {
    last--;
  }

  if (markup->nspans > html->leaf->sp) {
    MU_SPAN *span = &markup->spans[last];
    while (!span->brk && span->len > 0 &&
           markup->text.s[span->off + span->len - 1] == ' ') {
      span->len--;
    }
  }

  html->leaf->nsp = markup->nspans - html->leaf->sp;
  html->leaf->open = 0;
  html->leaf = NULL;
  html->space = 1;
  html->gap = 0;
}

/* a block just made: the lines its elements' margins leave above it,
 * and whether it's a fieldset's legend */
static void made(MU_HTML *html, MU_NODE *node) {
  if (node && html->pend >= 0) {
    node->space[0] =
        (int8_t)(node->space[0] > html->pend ? node->space[0] : html->pend);
  }

  html->pend = -1;
  if (node) {
    node->clear |= (uint8_t)html->pend_clear;
    html->pend_clear = 0;
  }

  if (node && html->legend &&
      (node->type == MU_PARA || node->type == MU_HEADING)) {
    node->legend = 1;
    html->legend = 0;
  }
}

MU_NODE *cmarkup_html_leaf_open(MU_HTML *html, int type, int level) {
  cmarkup_html_leaf_close(html);
  MU_NODE *at = html->cur;

  if (at->type == MU_TABLE || at->type == MU_ROW) {
    return NULL; /* text between cells: browsers move it out; dropped */
  }

  if (at->type == MU_LIST) {
    at = cmarkup_node(at, MU_ITEM);
    if (at == NULL) {
      return NULL;
    }

    made(html, at);
    html->cur = at;
  }

  MU_NODE *node = cmarkup_node(at, type);
  if (node == NULL) {
    return NULL;
  }

  made(html, node);
  node->level = level;
  node->talign = html->align == CMARKUP_CSS_ALIGN_CENTER ? MU_ALIGN_CENTER
                 : html->align == CMARKUP_CSS_ALIGN_END  ? MU_ALIGN_RIGHT
                                                         : MU_ALIGN_NONE;
  node->sp = cmarkup_leaf(html->m);
  node->marquee = html->marquee;
  html->leaf = node;
  html->leaf_role = type == MU_HEADING
                        ? (level <= 2 ? CMARKUP_HEADING : CMARKUP_HEADING3)
                        : CMARKUP_TEXT;
  html->leaf_attr = type == MU_HEADING || (at->type == MU_CELL && at->header)
                        ? CTUI_ATTR_BOLD
                        : 0;
  html->space = 1;

  return node;
}

void cmarkup_html_add(MU_HTML *html, const char *text, size_t len) {
  if (len == 0) {
    return;
  }

  if (html->gap) {
    html->gap = 0;
    if (html->leaf && !html->space && !strchr(".,;:!?)]}", text[0])) {
      int keep = html->link;
      html->link = -1;
      cmarkup_html_add(html, " ", 1);
      html->link = keep;
    }
  }

  if (html->leaf == NULL && !cmarkup_html_leaf_open(html, MU_PARA, 0)) {
    return;
  }

  int attr = html->leaf_attr | html->css_attr;
  for (int i = 0; i < 5 && !html->st; i++) {
    if (html->count[i] > 0) {
      attr |= style_bits[i];
    }
  }

  int code = html->st ? html->mono > 0 : html->count[5] > 0;
  int role = html->role >= 0                                   ? html->role
             : code                                            ? CMARKUP_CODE
             : html->link >= 0 && html->link != html->ctl_link ? CMARKUP_LINK
             : html->marking > 0 ? CMARKUP_MARK
                                 : html->leaf_role;

  cmarkup_span_hue(html->m, text, len, role, attr, html->link, html->css_hue);
  html->space = text[len - 1] == ' ';
}

/* text[0..len) into the open <pre>, in the text's colour */
static void code_add(MU_HTML *html, const char *text, size_t len) {
  MU_NODE *code = html->code;
  if (html->css_hue && !code->hues.s) {
    ctui_buf_add(&code->hues, "", 0);
    for (size_t k = 0; k < code->text.len; k++) {
      ctui_buf_add(&code->hues, "", 1);
    }
  }

  ctui_buf_add(&code->text, text, len);
  for (size_t k = 0; code->hues.s && k < len; k++) {
    char hue = (char)html->css_hue;
    ctui_buf_add(&code->hues, &hue, 1);
  }
}

/* text between tags: entities decoded; white space collapsed, or kept
 * as it is inside <pre> */
void cmarkup_html_text(MU_HTML *html, const char *text, size_t len) {
  size_t i = 0;
  while (i < len) {
    char entity[8];
    size_t entity_len =
        text[i] == '&' ? cmarkup_entity(text + i, len - i, entity) : 0;

    if (html->code) {
      if (entity_len) {
        code_add(html, entity, strlen(entity));
        i += entity_len;
      }

      else if (text[i] != '\r') {
        code_add(html, text + i, 1);
        i++;
      }

      else {
        i++;
      }

      continue;
    }

    if (entity_len) {
      cmarkup_html_add(html, entity, strlen(entity));
      i += entity_len;
    }

    else if (is_ws(text[i])) {
      int lines = 0;
      while (i < len && is_ws(text[i])) {
        lines += text[i] == '\n';
        i++;
      }

      if (html->preline && lines &&
          (html->leaf || cmarkup_html_leaf_open(html, MU_PARA, 0))) {
        for (int li = 0; li < lines; li++) {
          cmarkup_break(html->m);
        }

        html->space = 1;
        continue;
      }

      if (!html->space && html->leaf) {
        cmarkup_html_add(html, " ", 1);
      }
    }

    else {
      size_t end = i + 1; /* at least the '&' that wasn't an entity */
      while (end < len && !is_ws(text[end]) && text[end] != '&') {
        end++;
      }

      cmarkup_html_add(html, text + i, end - i);
      i = end;
    }
  }
}

/* the nearest open node of type from cur up (not past a table when
 * looking for a list, and so on: the first container of another kind
 * that holds blocks stops it), or NULL */
static MU_NODE *up_to(MU_HTML *html, int type) {
  for (MU_NODE *node = html->cur; node; node = node->parent) {
    if (node->type == type) {
      return node;
    }

    if ((node->type == MU_CELL && type != MU_CELL && type != MU_ROW &&
         type != MU_TABLE) ||
        (node->type == MU_TABLE && type != MU_TABLE) || node->type == MU_DIV) {
      return NULL;
    }
  }

  return NULL;
}

void cmarkup_html_pop_to(MU_HTML *html, MU_NODE *node) {
  if (node && node->parent) {
    cmarkup_html_leaf_close(html);
    for (MU_NODE *at = html->cur; at != node->parent; at = at->parent) {
      at->open = 0;
    }

    html->cur = node->parent;
  }
}

MU_NODE *cmarkup_html_push(MU_HTML *html, int type) {
  cmarkup_html_leaf_close(html);
  if (cmarkup_depth(html->cur) > MU_MAX_DEPTH) {
    return NULL;
  }

  MU_NODE *node = cmarkup_node(html->cur, type);
  if (node) {
    made(html, node);
    html->cur = node;
  }

  return node;
}

const char *const cmarkup_html_skipped[] = {
    "script", "style", "head", "title", "template", "svg", "math", NULL};
const char *const cmarkup_html_blocks[] = {
    "p",       "div",        "section",  "article", "header",  "footer",
    "main",    "nav",        "aside",    "center",  "details", "summary",
    "figure",  "figcaption", "body",     "html",    "dl",      "dt",
    "dd",      "form",       "fieldset", "address", "caption", "picture",
    "marquee", NULL};

void cmarkup_html_tag(MU_HTML *html, const MU_TAG *tag) {
  const char *name = tag->name;
  if (html->code) {
    if (tag->close && strcmp(name, "pre") == 0) {
      html->code->open = 0;
      html->code = NULL;
    }

    return;
  }

  if (!tag->close && !tag->self &&
      cmarkup_html_in_list(name, cmarkup_html_skipped)) {
    return;
  }

  if (!tag->close && tag->id_len) {
    cmarkup_anchor(html->m, tag->id, tag->id_len);
  }

  if (!tag->close && tag->nm_len && strcmp(name, "a") == 0) {
    cmarkup_anchor(html->m, tag->nm, tag->nm_len);
  }

  if (name[0] == 'h' && name[1] >= '1' && name[1] <= '6' && !name[2]) {
    if (tag->close) {
      cmarkup_html_leaf_close(html);
    }

    else {
      cmarkup_html_leaf_open(html, MU_HEADING, name[1] - '0');
    }
  }

  else if (cmarkup_html_in_list(name, cmarkup_html_blocks)) {
    cmarkup_html_leaf_close(html);
    if (strcmp(name, "marquee") == 0) {
      /* its text scrolls by: right, or back and forth */
      html->marquee =
          tag->close ? 0
          : tag->behavior_len == 9 &&
                  !strncasecmp(tag->behavior, "alternate", 9)
              ? CMARKUP_MARQUEE_ALTERNATE
          : tag->direction_len == 5 && !strncasecmp(tag->direction, "right", 5)
              ? CMARKUP_MARQUEE_RIGHT
              : CMARKUP_MARQUEE_LEFT;
    }

    if (!tag->close && strcmp(name, "summary") == 0 &&
        cmarkup_html_leaf_open(html, MU_PARA, 0)) {
      html->leaf_attr = CTUI_ATTR_BOLD;
    }
  }

  else if (strcmp(name, "ul") == 0 || strcmp(name, "ol") == 0) {
    if (tag->close) {
      cmarkup_html_pop_to(html, up_to(html, MU_LIST));
    }

    else {
      MU_NODE *made_list = cmarkup_html_push(html, MU_LIST);
      if (made_list) {
        made_list->ordered = name[0] == 'o';
        made_list->start = 1;
      }
    }
  }

  else if (strcmp(name, "li") == 0) {
    if (tag->close) {
      cmarkup_html_pop_to(html, up_to(html, MU_ITEM));
      return;
    }

    /* an item still open in the same list ends here */
    MU_NODE *list = up_to(html, MU_LIST);
    if (list) {
      cmarkup_html_leaf_close(html);
      for (MU_NODE *at = html->cur; at != list; at = at->parent) {
        at->open = 0;
      }

      html->cur = list;
    }

    else if (!cmarkup_html_push(html, MU_LIST)) {
      return;
    }

    cmarkup_html_push(html, MU_ITEM);
  }

  else if (strcmp(name, "blockquote") == 0) {
    if (tag->close) {
      cmarkup_html_pop_to(html, up_to(html, MU_QUOTE));
    }

    else {
      cmarkup_html_push(html, MU_QUOTE);
    }
  }

  else if (strcmp(name, "table") == 0) {
    if (tag->close) {
      cmarkup_html_pop_to(html, up_to(html, MU_TABLE));
    }

    else {
      cmarkup_html_push(html, MU_TABLE);
    }
  }

  else if (strcmp(name, "tr") == 0) {
    MU_NODE *table = up_to(html, MU_TABLE);
    if (tag->close) {
      cmarkup_html_pop_to(html, up_to(html, MU_ROW));
    }

    else if (table) {
      cmarkup_html_leaf_close(html);
      html->cur = table;
      cmarkup_html_push(html, MU_ROW);
    }
  }

  else if (strcmp(name, "td") == 0 || strcmp(name, "th") == 0) {
    if (tag->close) {
      cmarkup_html_pop_to(html, up_to(html, MU_CELL));
      return;
    }

    MU_NODE *row = up_to(html, MU_ROW);
    MU_NODE *table = up_to(html, MU_TABLE);

    if (row == NULL && table) {
      cmarkup_html_leaf_close(html);
      html->cur = table;
      row = cmarkup_html_push(html, MU_ROW);
    }

    if (row) {
      cmarkup_html_leaf_close(html);
      html->cur = row;
      MU_NODE *cell = cmarkup_html_push(html, MU_CELL);

      if (cell && name[1] == 'h') {
        cell->header = row->header = 1;
      }
    }
  }

  else if (strcmp(name, "pre") == 0 && !tag->close) {
    cmarkup_html_leaf_close(html);
    if (html->cur->type != MU_TABLE && html->cur->type != MU_ROW &&
        (html->code = cmarkup_node(html->cur, MU_CODE)) != NULL) {
      made(html, html->code);
      ctui_buf_add(&html->code->text, "", 0);
    }
  }

  else if (strcmp(name, "hr") == 0) {
    cmarkup_html_leaf_close(html);
    if (html->cur->type != MU_TABLE && html->cur->type != MU_ROW) {
      MU_NODE *hr = cmarkup_node(html->cur, MU_HR);
      made(html, hr);

      if (hr) {
        hr->open = 0;
      }
    }
  }

  else if (strcmp(name, "br") == 0) {
    if (html->leaf || cmarkup_html_leaf_open(html, MU_PARA, 0)) {
      cmarkup_break(html->m);
      html->space = 1;
    }
  }

  else if (strcmp(name, "img") == 0) {
    if (!html->space && html->leaf) {
      cmarkup_html_add(html, " ", 1);
    }

    int saved = html->leaf_role;
    if (html->link < 0) {
      html->leaf_role = CMARKUP_DIM;
    }

    /* its alt text stands for it (the picture where frames are drawn) */
    int img =
        tag->src_len ? cmarkup_image(html->m, tag->src, tag->src_len) : -1;
    if (img >= 0) {
      CMARKUP_IMAGE *image = &html->m->images[img];
      image->w = cmarkup_px_attr(tag->width, tag->width_len, &image->pct);
      int pct = 0;

      image->h = cmarkup_px_attr(tag->height, tag->height_len, &pct);
      image->h = pct ? 0 : image->h;
    }

    html->img = img;
    html->m->img = img;
    cmarkup_html_add(html, "[", 1);

    if (tag->alt_len) {
      cmarkup_html_text(html, tag->alt, tag->alt_len);
    }

    else {
      cmarkup_html_add(html, "image", 5);
    }

    cmarkup_html_add(html, "]", 1);
    html->m->img = -1;
    html->leaf_role = saved;
  }

  else if (strcmp(name, "a") == 0) {
    html->link =
        !tag->close && tag->href
            ? cmarkup_link(html->m, tag->href, tag->href_len)
            : html->ctl_link; /* a label's link again after one in it */
    if (html->link >= 0 && tag->title_len) {
      cmarkup_link_title(html->m, html->link, tag->title, tag->title_len);
    }

    if (html->link >= 0 && !tag->close && tag->href && tag->target_len) {
      cmarkup_link_target(html->m, html->link, tag->target, tag->target_len);
    }
  }

  else {
    int role = -1;
    int attr = cmarkup_tag_style(name, &role);
    int kind = role >= 0 ? 5 : -1;

    for (int i = 0; i < 5 && kind < 0; i++) {
      if (attr == style_bits[i]) {
        kind = i;
      }
    }

    if (kind >= 0 && !tag->self) {
      html->count[kind] += tag->close ? (html->count[kind] > 0 ? -1 : 0) : 1;
    }
  }
}
