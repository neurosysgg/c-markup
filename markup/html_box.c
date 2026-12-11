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

static int limits(const CMARKUP_CSS_SIZE *z) {
  return z->v >= 0 && !(z->pct && z->v >= 100 && z->off >= 0);
}

/* a box that shows something of its own in the terminal: columns of
 * padding or margin, a border, a width, a row of flex items */
static int box_shows(const CMARKUP_CSS_BOX *b) {
  int border = !b->outline &&
               (b->border[0] || b->border[1] || b->border[2] || b->border[3]);
  return b->pad[CMARKUP_CSS_LEFT] > 0 || b->pad[CMARKUP_CSS_RIGHT] > 0 ||
         b->margin[CMARKUP_CSS_LEFT] > 0 || b->margin[CMARKUP_CSS_RIGHT] > 0 ||
         border || limits(&b->width) || limits(&b->max_width) ||
         b->flow == CMARKUP_CSS_FLEX_ROW || b->flow == CMARKUP_CSS_GRID_FLOW ||
         b->floated;
}

/* e's own background as a panel (CMARKUP_CSS_PANEL_*): one its parent
 * hasn't -- the page's paper again only inside another (PAPER); not the
 * page's own (html, body), nor a rule's (its line's colour) */
static int own_panel(const MU_HTML *h, const CMARKUP_DOM *d, int e) {
  int p = d->nodes[e].parent;
  const char *nm = cmarkup_dom_name(d, e);
  if (p < 0 || h->st->el[e].bg == h->st->el[p].bg || !strcmp(nm, "body") ||
      !strcmp(nm, "html") || !strcmp(nm, "hr")) {
    return CMARKUP_CSS_PANEL_NONE;
  }
  int c = h->st->el[e].panel;
  if (c != CMARKUP_CSS_PANEL_NONE ||
      h->st->el[p].panel == CMARKUP_CSS_PANEL_NONE) {
    return c;
  }
  /* back on the paper: only inside a panel that's drawn, not the body's
   * own background around the page's (Wikipedia's grey margins) */
  int a = p;
  while (d->nodes[a].parent >= 0 &&
         h->st->el[d->nodes[a].parent].bg == h->st->el[a].bg) {
    a = d->nodes[a].parent;
  }
  nm = cmarkup_dom_name(d, a);
  return d->nodes[a].parent < 0 || !strcmp(nm, "body") || !strcmp(nm, "html")
             ? CMARKUP_CSS_PANEL_NONE
             : CMARKUP_CSS_PANEL_PAPER;
}

/* a box that shows something only where frames are drawn: a background
 * of its own, a shadow, a fieldset's group box, an outline */
static int box_looks(const MU_HTML *h, const CMARKUP_DOM *d, int e) {
  return own_panel(h, d, e) || h->st->box[e].shadow || h->st->box[e].outline ||
         !strcmp(cmarkup_dom_name(d, e), "fieldset");
}

/* the box node n made for element e: as its CSS says (boxed 1), or only
 * where frames are drawn (2: a background, a shadow, a fieldset -- 95's
 * group box, a 2 px groove unless the page draws a border) */
static void box_mark(const MU_HTML *h, const CMARKUP_DOM *d, int e, MU_NODE *n,
                     int shows) {
  n->boxed = shows ? 1 : 2;
  n->panel = (uint8_t)own_panel(h, d, e);
  n->fieldset = !strcmp(cmarkup_dom_name(d, e), "fieldset");
}

static int flex_item(const MU_HTML *h, const CMARKUP_DOM *d, int e) {
  int p = d->nodes[e].parent;
  /* through display: contents, whose children are its parent's */
  while (p >= 0 && h->st->el[p].display == CMARKUP_CSS_CONTENTS) {
    p = d->nodes[p].parent;
  }
  return p >= 0 && (h->st->box[p].flow == CMARKUP_CSS_FLEX_ROW ||
                    h->st->box[p].flow == CMARKUP_CSS_GRID_FLOW);
}

/* a percentage width outside a flex row or a float would only make a
 * narrow column here (inline blocks are laid out one under another, so
 * far); a flex item's and a float's are of what they're beside */
static void unsized(CMARKUP_CSS_BOX *b, int item) {
  CMARKUP_CSS_SIZE *z[] = {&b->width, &b->max_width};
  for (int i = 0; i < 2; i++) {
    if (!item && !b->floated && z[i]->pct) {
      *z[i] = (CMARKUP_CSS_SIZE){.v = -1};
    }
  }
}

/* a button's label longer than this (bytes) is something else in one */
#define BUTTON_LABEL 48

/* what the walk draws as a control: brackets stand for its border */
static const char *const controls[] = {"button", "input", "select", "textarea",
                                       NULL};

int cmarkup_html_box_kind(const MU_HTML *h, const CMARKUP_DOM *d, int e,
                          int mode) {
  if (!h->st || (mode & W_NOTAG)) {
    return BOX_NONE;
  }
  const char *nm = cmarkup_dom_name(d, e);
  const CMARKUP_CSS_BOX *b = &h->st->box[e];
  int item = flex_item(h, d, e);
  int list = !strcmp(nm, "ul") || !strcmp(nm, "ol");
  CMARKUP_CSS_BOX sized = *b;
  unsized(&sized, item);
  if (b->floated && !strcmp(nm, "table") &&
      cmarkup_html_is_block(h->st->el[e].display)) {
    return BOX_AROUND; /* a float round its table (an infobox) */
  }
  if (cmarkup_html_in_list(nm, table_parts) ||
      !cmarkup_html_is_block(h->st->el[e].display) ||
      (!item && !box_shows(&sized) && !(list && b->left_set) &&
       !box_looks(h, d, e))) {
    return BOX_NONE;
  }
  return list || !strcmp(nm, "blockquote") ? BOX_ON
         : !strcmp(nm, "li")               ? BOX_INSIDE
                                           : BOX_AROUND;
}

void cmarkup_html_box_push(MU_HTML *h, const CMARKUP_DOM *d, int e) {
  MU_NODE *n = cmarkup_html_push(h, MU_DIV);
  if (n) {
    n->box = h->st->box[e];
    unsized(&n->box, flex_item(h, d, e));
    int shows = box_shows(&n->box) || flex_item(h, d, e);
    box_mark(h, d, e, n, shows);
    if (!strcmp(cmarkup_dom_name(d, e), "table")) {
      /* a float round a table: the table draws its own, and among the
       * blocks it looks as it did without a box */
      memset(n->box.border, 0, sizeof n->box.border);
      memset(n->box.pad, 0, sizeof n->box.pad);
      n->box.margin[CMARKUP_CSS_LEFT] = n->box.margin[CMARKUP_CSS_RIGHT] = 0;
      n->box.shadow = 0;
      n->panel = 0;
    } else if (cmarkup_html_in_list(cmarkup_dom_name(d, e), controls)) {
      /* its brackets are its border, the drawn control its looks */
      memset(n->box.border, 0, sizeof n->box.border);
      memset(n->box.pad, 0, sizeof n->box.pad);
      n->box.width = n->box.max_width = n->box.basis =
          (CMARKUP_CSS_SIZE){.v = -1};
      n->box.shadow = 0;
      n->panel = 0;
    }
    h->box[e] = n;
  }
}

/* the box on the node e's tag just made (a list's left side as its
 * indent: the markers stand in it) */
void cmarkup_html_box_on(MU_HTML *h, const CMARKUP_DOM *d, int e, MU_NODE *n) {
  CMARKUP_CSS_BOX b = h->st->box[e];
  if (n->type == MU_LIST) {
    int l = b.pad[CMARKUP_CSS_LEFT] > 0 ? b.pad[CMARKUP_CSS_LEFT] : 0;
    l += b.margin[CMARKUP_CSS_LEFT] > 0 ? b.margin[CMARKUP_CSS_LEFT] : 0;
    n->css_indent = b.left_set ? l + 1 : 0;
    b.pad[CMARKUP_CSS_LEFT] = b.margin[CMARKUP_CSS_LEFT] = 0;
  }
  unsized(&b, flex_item(h, d, e));
  n->box = b;
  int shows = box_shows(&b) || flex_item(h, d, e);
  if (shows || box_looks(h, d, e)) {
    box_mark(h, d, e, n, shows);
  }
}

/* e's box node popped, if it's still on the way up */
void cmarkup_html_box_pop(MU_HTML *h, int e) {
  MU_NODE *b = h->box ? h->box[e] : NULL;
  for (MU_NODE *k = h->cur; b && k; k = k->parent) {
    if (k == b) {
      cmarkup_html_pop_to(h, b);
      break;
    }
  }
}

/* a column of an inline element's padding or margin, as a space (its
 * right side's before what comes next, unless that's punctuation); not
 * for a background image's room */
void cmarkup_html_spacer(MU_HTML *h, const CMARKUP_CSS_BOX *b, int side) {
  if (b->pad[side] + (b->margin[side] > 0 ? b->margin[side] : 0) <= 0 ||
      b->icon || !h->leaf || h->space) {
    return;
  }
  if (side == CMARKUP_CSS_RIGHT) {
    h->gap = 1;
    return;
  }
  int keep = h->link;
  h->link = -1;
  cmarkup_html_add(h, " ", 1);
  h->link = keep;
}

/* 1 if inline element e is a chip: bordered all round, a short text
 * (a badge, a tag, a bordered link) and not in a control or code */
int cmarkup_html_inline_chip(const MU_HTML *h, const CMARKUP_DOM *d, int e) {
  const CMARKUP_CSS_BOX *b = &h->st->box[e];
  if (h->chip || h->m->ctl || h->code ||
      h->st->el[e].display != CMARKUP_CSS_INLINE) {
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
  for (int k = cmarkup_dom_next(d, e, e, 0); k >= 0;
       k = cmarkup_dom_next(d, k, e, 0)) {
    if (d->nodes[k].type != CMARKUP_DOM_ELEM || h->st->el[k].hidden) {
      continue;
    }
    if (h->st->el[k].display != CMARKUP_CSS_INLINE) {
      return 0;
    }
    for (size_t w = 0; w < sizeof whole / sizeof *whole; w++) {
      if (!strcmp(cmarkup_dom_name(d, k), whole[w])) {
        return 0;
      }
    }
  }
  CTUI_BUF t = {0};
  cmarkup_dom_text(d, e, &t, BUTTON_LABEL + 2);
  int ok = t.len > 0 && t.len <= BUTTON_LABEL;
  free(t.s);
  return ok;
}

/* a chip's edge: a column the layout only puts there when it lays chips
 * out (CMARKUP_LAYOUT_CHIPS), blank where the frame is drawn; not
 * a space, which the leaf's end would trim */
void cmarkup_html_chip_edge(MU_HTML *h, int right) {
  int keep = h->link, ctl = h->m->ctl, was = h->space;
  CMARKUP_MARKUP *m = h->m;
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
  m->ctl = ctl | CMARKUP_CTL_EDGE;
  cmarkup_html_word(h, "│", strlen("│"), CMARKUP_DIM);
  m->ctl = right ? 0 : ctl;
  if (moved) {
    cmarkup_html_add(h, " ", 1);
  }
  h->link = keep;
  h->space = was;
}

void cmarkup_html_generated(MU_HTML *h, uint32_t off) {
  if (off && !h->code) {
    cmarkup_html_text(h, h->st->text.s + off, strlen(h->st->text.s + off));
  }
}

/* a button's drawn kind (CMARKUP_CTL_BUTTON, | OFF), 0 when its
 * label is too long (a card someone made a button of: plain brackets) */
int cmarkup_html_button_kind(const CMARKUP_DOM *d, int e) {
  CTUI_BUF b = {0};
  cmarkup_dom_text(d, e, &b, BUTTON_LABEL + 2); /* past a trimmed space */
  int kind = b.len <= BUTTON_LABEL ? CMARKUP_CTL_BUTTON : 0;
  free(b.s);
  if (kind && cmarkup_dom_attr(d, e, "disabled")) {
    kind |= CMARKUP_CTL_OFF;
  }
  return kind;
}

/* GitHub's alert (div.markdown-alert-note, ...): its role, 0 if e isn't
 * one */
int cmarkup_html_alert_of(const CMARKUP_DOM *d, int e) {
  static const char *const kinds[] = {
      "markdown-alert-note", "markdown-alert-tip", "markdown-alert-important",
      "markdown-alert-warning", "markdown-alert-caution"};
  if (strcmp(cmarkup_dom_name(d, e), "div") != 0) {
    return 0;
  }
  for (int k = 0; k < 5; k++) {
    if (cmarkup_dom_has_class(d, e, kinds[k])) {
      return CMARKUP_NOTE + k;
    }
  }
  return 0;
}

/* 1 if the page styles hr element e (a border, a background of its own):
 * a flat line, not 95's etched one */
int cmarkup_html_hr_styled(const MU_HTML *h, const CMARKUP_DOM *d, int e) {
  const CMARKUP_CSS_BOX *b = &h->st->box[e];
  int p = d->nodes[e].parent;
  return b->border[CMARKUP_CSS_TOP] || b->border[CMARKUP_CSS_BOTTOM] ||
         (p >= 0 && h->st->el[e].bg != h->st->el[p].bg);
}

/* cell e's vertical-align: its own, else its row's, its row group's
 * (CSS's inherit there), else HTML's middle */
int cmarkup_html_cell_valign(const MU_HTML *h, const CMARKUP_DOM *d, int e) {
  for (int k = e; k >= 0; k = d->nodes[k].parent) {
    if (h->st->box[k].valign) {
      return h->st->box[k].valign;
    }
    if (k != e && strcmp(cmarkup_dom_name(d, k), "tr") &&
        strcmp(cmarkup_dom_name(d, k), "tbody") &&
        strcmp(cmarkup_dom_name(d, k), "thead") &&
        strcmp(cmarkup_dom_name(d, k), "tfoot")) {
      break;
    }
  }
  return CMARKUP_CSS_VALIGN_MIDDLE;
}

/* the lines a vertical gap of px leaves: none under a few px, then a
 * line, two for a wide one */
static int vlines(int px) { return px < 6 ? 0 : px < 40 ? 1 : 2; }

/* 1 if e's margins go into the lines between blocks: a block, not a
 * table's part (its rows are its own) */
int cmarkup_html_spaced(const MU_HTML *h, const CMARKUP_DOM *d, int e,
                        int mode) {
  return h->st && !(mode & W_NOTAG) &&
         cmarkup_html_is_block(h->st->el[e].display) &&
         !cmarkup_html_in_list(cmarkup_dom_name(d, e), table_parts);
}

/* the lines e leaves above it (side 0) or below (1) where frames are
 * drawn: its margin, and its padding when nothing is drawn round it
 * (else the padding is inside); -1 when the page says nothing */
int cmarkup_html_vspace(const MU_HTML *h, const CMARKUP_DOM *d, int e,
                        int side) {
  const CMARKUP_CSS_BOX *b = &h->st->box[e];
  int drawn = b->border[side ? CMARKUP_CSS_BOTTOM : CMARKUP_CSS_TOP] ||
              b->shadow || own_panel(h, d, e) ||
              !strcmp(cmarkup_dom_name(d, e), "fieldset");
  int pad = drawn ? 0 : b->vpx[2 + side];
  if (!(b->vset & (1u << side)) && pad == 0) {
    return -1;
  }
  return vlines(b->vpx[side] + pad);
}

/* a button that does something (sends or resets its form), a details'
 * <summary>, a label for a check box or radio button: a control's link
 * over its content (form.c), unless it's in a link already */
