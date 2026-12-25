/* HTML's CSS boxes (w2) into markup nodes: which elements get one, chips,
 * spacers and spacing, generated content, buttons' and alerts' kinds
 * (html_internal.h) */
/* strdup, strndup, strncasecmp are POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/html_internal.h"

#include "markup/css.h"
#include "markup/dom.h"

#include "json/buf.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* --- boxes (w2) --- */

static const char *const table_parts[] = {
    "table", "thead", "tbody", "tfoot", "tr", "td", "th", "caption", NULL};

static int limits(const CMARKUP_CSS_SIZE *size) {
  return size->v >= 0 && !(size->pct && size->v >= 100 && size->off >= 0);
}

/* a box that shows something of its own in the terminal: columns of
 * padding or margin, a border, a width, a row of flex items */
static int box_shows(const CMARKUP_CSS_BOX *box) {
  int border = !box->outline && (box->border[0] || box->border[1] ||
                                 box->border[2] || box->border[3]);
  return box->pad[CMARKUP_CSS_LEFT] > 0 || box->pad[CMARKUP_CSS_RIGHT] > 0 ||
         box->margin[CMARKUP_CSS_LEFT] > 0 ||
         box->margin[CMARKUP_CSS_RIGHT] > 0 || border || limits(&box->width) ||
         limits(&box->max_width) || box->flow == CMARKUP_CSS_FLEX_ROW ||
         box->flow == CMARKUP_CSS_GRID_FLOW || box->floated;
}

/* elem's own background as a panel (CMARKUP_CSS_PANEL_*): one its parent
 * hasn't -- the page's paper again only inside another (PAPER); not the
 * page's own (html, body), nor a rule's (its line's colour) */
static int own_panel(const MU_HTML *html, const CMARKUP_DOM *dom, int elem) {
  int parent = dom->nodes[elem].parent;
  const char *name = cmarkup_dom_name(dom, elem);

  if (parent < 0 || html->st->el[elem].bg == html->st->el[parent].bg ||
      !strcmp(name, "body") || !strcmp(name, "html") || !strcmp(name, "hr")) {
    return CMARKUP_CSS_PANEL_NONE;
  }

  int panel = html->st->el[elem].panel;
  if (panel != CMARKUP_CSS_PANEL_NONE ||
      html->st->el[parent].panel == CMARKUP_CSS_PANEL_NONE) {
    return panel;
  }

  /* back on the paper: only inside a panel that's drawn, not the body's
   * own background around the page's (Wikipedia's grey margins) */
  int above = parent;
  while (dom->nodes[above].parent >= 0 &&
         html->st->el[dom->nodes[above].parent].bg == html->st->el[above].bg) {
    above = dom->nodes[above].parent;
  }

  name = cmarkup_dom_name(dom, above);
  return dom->nodes[above].parent < 0 || !strcmp(name, "body") ||
                 !strcmp(name, "html")
             ? CMARKUP_CSS_PANEL_NONE
             : CMARKUP_CSS_PANEL_PAPER;
}

/* a box that shows something only where frames are drawn: a background
 * of its own, a shadow, a fieldset's group box, an outline */
static int box_looks(const MU_HTML *html, const CMARKUP_DOM *dom, int elem) {
  return own_panel(html, dom, elem) || html->st->box[elem].shadow ||
         html->st->box[elem].outline ||
         !strcmp(cmarkup_dom_name(dom, elem), "fieldset");
}

/* the box node made for element elem: as its CSS says (boxed 1), or only
 * where frames are drawn (2: a background, a shadow, a fieldset -- 95's
 * group box, a 2 px groove unless the page draws a border) */
static void box_mark(const MU_HTML *html, const CMARKUP_DOM *dom, int elem,
                     MU_NODE *node, int shows) {
  node->boxed = shows ? 1 : 2;
  node->panel = (uint8_t)own_panel(html, dom, elem);
  node->fieldset = !strcmp(cmarkup_dom_name(dom, elem), "fieldset");
}

static int flex_item(const MU_HTML *html, const CMARKUP_DOM *dom, int elem) {
  int parent = dom->nodes[elem].parent;
  /* through display: contents, whose children are its parent's */
  while (parent >= 0 && html->st->el[parent].display == CMARKUP_CSS_CONTENTS) {
    parent = dom->nodes[parent].parent;
  }

  return parent >= 0 && (html->st->box[parent].flow == CMARKUP_CSS_FLEX_ROW ||
                         html->st->box[parent].flow == CMARKUP_CSS_GRID_FLOW);
}

/* a percentage width outside a flex row or a float would only make a
 * narrow column here (inline blocks are laid out one under another, so
 * far); a flex item's and a float's are of what they're beside */
static void unsized(CMARKUP_CSS_BOX *box, int item) {
  CMARKUP_CSS_SIZE *sizes[] = {&box->width, &box->max_width};
  for (int i = 0; i < 2; i++) {
    if (!item && !box->floated && sizes[i]->pct) {
      *sizes[i] = (CMARKUP_CSS_SIZE){.v = -1};
    }
  }
}

/* a button's label longer than this (bytes) is something else in one */
#define BUTTON_LABEL 48

/* what the walk draws as a control: brackets stand for its border */
static const char *const controls[] = {"button", "input", "select", "textarea",
                                       NULL};

int cmarkup_html_box_kind(const MU_HTML *html, const CMARKUP_DOM *dom, int elem,
                          int mode) {
  if (!html->st || (mode & W_NOTAG)) {
    return BOX_NONE;
  }

  const char *name = cmarkup_dom_name(dom, elem);
  const CMARKUP_CSS_BOX *box = &html->st->box[elem];
  int item = flex_item(html, dom, elem);
  int list = !strcmp(name, "ul") || !strcmp(name, "ol");
  CMARKUP_CSS_BOX sized = *box;

  unsized(&sized, item);
  if (box->floated && !strcmp(name, "table") &&
      cmarkup_html_is_block(html->st->el[elem].display)) {
    return BOX_AROUND; /* a float round its table (an infobox) */
  }

  if (cmarkup_html_in_list(name, table_parts) ||
      !cmarkup_html_is_block(html->st->el[elem].display) ||
      (!item && !box_shows(&sized) && !(list && box->left_set) &&
       !box_looks(html, dom, elem))) {
    return BOX_NONE;
  }

  return list || !strcmp(name, "blockquote") ? BOX_ON
         : !strcmp(name, "li")               ? BOX_INSIDE
                                             : BOX_AROUND;
}

void cmarkup_html_box_push(MU_HTML *html, const CMARKUP_DOM *dom, int elem) {
  MU_NODE *node = cmarkup_html_push(html, MU_DIV);
  if (node) {
    node->box = html->st->box[elem];
    unsized(&node->box, flex_item(html, dom, elem));
    int shows = box_shows(&node->box) || flex_item(html, dom, elem);

    box_mark(html, dom, elem, node, shows);
    if (!strcmp(cmarkup_dom_name(dom, elem), "table")) {
      /* a float round a table: the table draws its own, and among the
       * blocks it looks as it did without a box */
      memset(node->box.border, 0, sizeof node->box.border);
      memset(node->box.pad, 0, sizeof node->box.pad);
      node->box.margin[CMARKUP_CSS_LEFT] = node->box.margin[CMARKUP_CSS_RIGHT] =
          0;
      node->box.shadow = 0;
      node->panel = 0;
    }

    else if (cmarkup_html_in_list(cmarkup_dom_name(dom, elem), controls)) {
      /* its brackets are its border, the drawn control its looks */
      memset(node->box.border, 0, sizeof node->box.border);
      memset(node->box.pad, 0, sizeof node->box.pad);
      node->box.width = node->box.max_width = node->box.basis =
          (CMARKUP_CSS_SIZE){.v = -1};
      node->box.shadow = 0;
      node->panel = 0;
    }

    html->box[elem] = node;
  }
}

/* the box on the node elem's tag just made (a list's left side as its
 * indent: the markers stand in it) */
void cmarkup_html_box_on(MU_HTML *html, const CMARKUP_DOM *dom, int elem,
                         MU_NODE *node) {
  CMARKUP_CSS_BOX box = html->st->box[elem];
  if (node->type == MU_LIST) {
    int indent = box.pad[CMARKUP_CSS_LEFT] > 0 ? box.pad[CMARKUP_CSS_LEFT] : 0;
    indent +=
        box.margin[CMARKUP_CSS_LEFT] > 0 ? box.margin[CMARKUP_CSS_LEFT] : 0;
    node->css_indent = box.left_set ? indent + 1 : 0;
    box.pad[CMARKUP_CSS_LEFT] = box.margin[CMARKUP_CSS_LEFT] = 0;
  }

  unsized(&box, flex_item(html, dom, elem));
  node->box = box;
  int shows = box_shows(&box) || flex_item(html, dom, elem);

  if (shows || box_looks(html, dom, elem)) {
    box_mark(html, dom, elem, node, shows);
  }
}

/* elem's box node popped, if it's still on the way up */
void cmarkup_html_box_pop(MU_HTML *html, int elem) {
  MU_NODE *box = html->box ? html->box[elem] : NULL;
  for (MU_NODE *at = html->cur; box && at; at = at->parent) {
    if (at == box) {
      cmarkup_html_pop_to(html, box);
      break;
    }
  }
}

/* a column of an inline element's padding or margin, as a space (its
 * right side's before what comes next, unless that's punctuation); not
 * for a background image's room */
void cmarkup_html_spacer(MU_HTML *html, const CMARKUP_CSS_BOX *box, int side) {
  if (box->pad[side] + (box->margin[side] > 0 ? box->margin[side] : 0) <= 0 ||
      box->icon || !html->leaf || html->space) {
    return;
  }

  if (side == CMARKUP_CSS_RIGHT) {
    html->gap = 1;
    return;
  }

  int keep = html->link;
  html->link = -1;
  cmarkup_html_add(html, " ", 1);
  html->link = keep;
}

/* 1 if inline element elem is a chip: bordered all round, a short text
 * (a badge, a tag, a bordered link) and not in a control or code */
int cmarkup_html_inline_chip(const MU_HTML *html, const CMARKUP_DOM *dom,
                             int elem) {
  const CMARKUP_CSS_BOX *box = &html->st->box[elem];
  if (html->chip || html->m->ctl || html->code ||
      html->st->el[elem].display != CMARKUP_CSS_INLINE) {
    return 0;
  }

  for (int side = 0; side < 4; side++) {
    if (!box->border[side]) {
      return 0;
    }
  }

  /* one line of text: nothing in it a block, a break or a control */
  static const char *const whole[] = {"br",  "button", "input",   "select",
                                      "img", "svg",    "textarea"};
  for (int inside = cmarkup_dom_next(dom, elem, elem, 0); inside >= 0;
       inside = cmarkup_dom_next(dom, inside, elem, 0)) {
    if (dom->nodes[inside].type != CMARKUP_DOM_ELEM ||
        html->st->el[inside].hidden) {
      continue;
    }

    if (html->st->el[inside].display != CMARKUP_CSS_INLINE) {
      return 0;
    }

    for (size_t i = 0; i < sizeof whole / sizeof *whole; i++) {
      if (!strcmp(cmarkup_dom_name(dom, inside), whole[i])) {
        return 0;
      }
    }
  }

  CTUI_BUF text = {0};
  cmarkup_dom_text(dom, elem, &text, BUTTON_LABEL + 2);
  int ok = text.len > 0 && text.len <= BUTTON_LABEL;

  free(text.s);
  return ok;
}

/* a chip's edge: a column the layout only puts there when it lays chips
 * out (CMARKUP_LAYOUT_CHIPS), blank where the frame is drawn; not
 * a space, which the leaf's end would trim */
void cmarkup_html_chip_edge(MU_HTML *html, int right) {
  int keep = html->link;
  int ctl = html->m->ctl;
  int was = html->space;
  CMARKUP_MARKUP *markup = html->m;
  /* the white space around it as without it: a space it ends in comes
   * after the right edge (where a leaf's end trims it) */
  MU_SPAN *last =
      markup->nspans && html->leaf && markup->nspans > html->leaf->sp
          ? &markup->spans[markup->nspans - 1]
          : NULL;
  int moved = right && was && last && !last->brk && last->len &&
              markup->text.s[last->off + last->len - 1] == ' ';

  if (moved) {
    last->len--;
  }

  html->link = -1;
  markup->ctl = ctl | CMARKUP_CTL_EDGE;
  cmarkup_html_word(html, "│", strlen("│"), CMARKUP_DIM);
  markup->ctl = right ? 0 : ctl;

  if (moved) {
    cmarkup_html_add(html, " ", 1);
  }

  html->link = keep;
  html->space = was;
}

void cmarkup_html_generated(MU_HTML *html, uint32_t off) {
  if (off && !html->code) {
    cmarkup_html_text(html, html->st->text.s + off,
                      strlen(html->st->text.s + off));
  }
}

/* a button's drawn kind (CMARKUP_CTL_BUTTON, | OFF), 0 when its
 * label is too long (a card someone made a button of: plain brackets) */
int cmarkup_html_button_kind(const CMARKUP_DOM *dom, int elem) {
  CTUI_BUF buf = {0};
  cmarkup_dom_text(dom, elem, &buf,
                   BUTTON_LABEL + 2); /* past a trimmed space */
  int kind = buf.len <= BUTTON_LABEL ? CMARKUP_CTL_BUTTON : 0;

  free(buf.s);
  if (kind && cmarkup_dom_attr(dom, elem, "disabled")) {
    kind |= CMARKUP_CTL_OFF;
  }

  return kind;
}

/* GitHub's alert (div.markdown-alert-note, ...): its role, 0 if elem isn't
 * one */
int cmarkup_html_alert_of(const CMARKUP_DOM *dom, int elem) {
  static const char *const kinds[] = {
      "markdown-alert-note", "markdown-alert-tip", "markdown-alert-important",
      "markdown-alert-warning", "markdown-alert-caution"};
  if (strcmp(cmarkup_dom_name(dom, elem), "div") != 0) {
    return 0;
  }

  for (int k = 0; k < 5; k++) {
    if (cmarkup_dom_has_class(dom, elem, kinds[k])) {
      return CMARKUP_NOTE + k;
    }
  }

  return 0;
}

/* 1 if the page styles hr element elem (a border, a background of its own):
 * a flat line, not 95's etched one */
int cmarkup_html_hr_styled(const MU_HTML *html, const CMARKUP_DOM *dom,
                           int elem) {
  const CMARKUP_CSS_BOX *box = &html->st->box[elem];
  int parent = dom->nodes[elem].parent;
  return box->border[CMARKUP_CSS_TOP] || box->border[CMARKUP_CSS_BOTTOM] ||
         (parent >= 0 && html->st->el[elem].bg != html->st->el[parent].bg);
}

/* cell elem's vertical-align: its own, else its row's, its row group's
 * (CSS's inherit there), else HTML's middle */
int cmarkup_html_cell_valign(const MU_HTML *html, const CMARKUP_DOM *dom,
                             int elem) {
  for (int at = elem; at >= 0; at = dom->nodes[at].parent) {
    if (html->st->box[at].valign) {
      return html->st->box[at].valign;
    }

    if (at != elem && strcmp(cmarkup_dom_name(dom, at), "tr") &&
        strcmp(cmarkup_dom_name(dom, at), "tbody") &&
        strcmp(cmarkup_dom_name(dom, at), "thead") &&
        strcmp(cmarkup_dom_name(dom, at), "tfoot")) {
      break;
    }
  }

  return CMARKUP_CSS_VALIGN_MIDDLE;
}

/* the lines a vertical gap of px leaves: none under a few px, then a
 * line, two for a wide one */
static int vlines(int px) { return px < 6 ? 0 : px < 40 ? 1 : 2; }

/* 1 if elem's margins go into the lines between blocks: a block, not a
 * table's part (its rows are its own) */
int cmarkup_html_spaced(const MU_HTML *html, const CMARKUP_DOM *dom, int elem,
                        int mode) {
  return html->st && !(mode & W_NOTAG) &&
         cmarkup_html_is_block(html->st->el[elem].display) &&
         !cmarkup_html_in_list(cmarkup_dom_name(dom, elem), table_parts);
}

/* the lines elem leaves above it (side 0) or below (1) where frames are
 * drawn: its margin, and its padding when nothing is drawn round it
 * (else the padding is inside); -1 when the page says nothing */
int cmarkup_html_vspace(const MU_HTML *html, const CMARKUP_DOM *dom, int elem,
                        int side) {
  const CMARKUP_CSS_BOX *box = &html->st->box[elem];
  int drawn = box->border[side ? CMARKUP_CSS_BOTTOM : CMARKUP_CSS_TOP] ||
              box->shadow || own_panel(html, dom, elem) ||
              !strcmp(cmarkup_dom_name(dom, elem), "fieldset");
  int pad = drawn ? 0 : box->vpx[2 + side];

  if (!(box->vset & (1u << side)) && pad == 0) {
    return -1;
  }

  return vlines(box->vpx[side] + pad);
}

/* a button that does something (sends or resets its form), a details'
 * <summary>, a label for a check box or radio button: a control's link
 * over its content (form.c), unless it's in a link already */
