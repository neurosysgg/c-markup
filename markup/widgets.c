/* strcmp's kin; nothing POSIX */
#include "markup/markup_internal.h"

#include <string.h>

/* Sites' own widgets (web v2's k1, k2; notes/scp-wiki.md): what a site's
 * scripts do to its collapsibles and tab views, done here as the page's
 * state (markup.h) -- the widget's activator a control, following it
 * edits the tree as the script would (a style, a class), and the page is
 * restyled. A small table, a row a site's markup; matched by that markup's
 * shape, not by the site's address, so a page saved or shown in reader
 * mode (no scripts there) keeps them. */

/* the element child of elem with class class_name, -1 none */
static int child(const CMARKUP_DOM *dom, int elem, const char *class_name) {
  for (int kid = dom->nodes[elem].first; kid >= 0; kid = dom->nodes[kid].next) {
    if (dom->nodes[kid].type == CMARKUP_DOM_ELEM &&
        cmarkup_dom_has_class(dom, kid, class_name)) {
      return kid;
    }
  }

  return -1;
}

static int named(const CMARKUP_DOM *dom, int elem, const char *name) {
  return elem > 0 && dom->nodes[elem].type == CMARKUP_DOM_ELEM &&
         !strcmp(cmarkup_dom_name(dom, elem), name);
}

/* the element up from elem (elem itself not) with class class_name within depth
 * parents, -1 none */
static int up(const CMARKUP_DOM *dom, int elem, const char *class_name,
              int depth) {
  for (int above = dom->nodes[elem].parent; above > 0 && depth-- > 0;
       above = dom->nodes[above].parent) {
    if (cmarkup_dom_has_class(dom, above, class_name)) {
      return above;
    }
  }

  return -1;
}

/* --- Wikidot: [[collapsible]] and [[tabview]] --- */

/* div.collapsible-block > div.collapsible-block-folded > a.link, and
 * div.collapsible-block-unfolded (display:none) holding a second link (to
 * fold it again) and the content: the block a link elem folds or
 * unfolds, -1 none */
static int wd_fold_block(const CMARKUP_DOM *dom, int elem) {
  if (!named(dom, elem, "a") ||
      !cmarkup_dom_has_class(dom, elem, "collapsible-block-link")) {
    return -1;
  }

  int block = up(dom, elem, "collapsible-block", 3);
  return block > 0 && child(dom, block, "collapsible-block-folded") > 0 &&
                 child(dom, block, "collapsible-block-unfolded") > 0
             ? block
             : -1;
}

/* div.yui-navset > ul.yui-nav > li > a (li.selected the tab shown), and
 * div.yui-content > a div per tab (all but the shown one display:none):
 * elem's tab's number (from 0) with its navset in *set, -1 none */
static int wd_tab(const CMARKUP_DOM *dom, int elem, int *set) {
  if (!named(dom, elem, "a")) {
    return -1;
  }

  int li = dom->nodes[elem].parent;
  int nav = named(dom, li, "li") ? dom->nodes[li].parent : -1;

  if (nav <= 0 || !cmarkup_dom_has_class(dom, nav, "yui-nav")) {
    return -1;
  }

  int navset = dom->nodes[nav].parent;
  if (navset <= 0 || !cmarkup_dom_has_class(dom, navset, "yui-navset") ||
      child(dom, navset, "yui-content") < 0) {
    return -1;
  }

  int index = 0;
  for (int tab = dom->nodes[nav].first; tab >= 0 && tab != li;
       tab = dom->nodes[tab].next) {
    index += named(dom, tab, "li");
  }

  *set = navset;
  return index;
}

static int wd_kind(const CMARKUP_DOM *dom, int elem) {
  int set;
  return wd_fold_block(dom, elem) > 0
             ? up(dom, elem, "collapsible-block-unfolded", 2) > 0
                   ? CMARKUP_WIDGET_CLOSE
                   : CMARKUP_WIDGET_OPEN
         : wd_tab(dom, elem, &set) >= 0 ? CMARKUP_WIDGET_TAB
                                        : CMARKUP_WIDGET_NONE;
}

static int wd_do(const CMARKUP_DOM *dom, CMARKUP_STATE *state, int elem) {
  int block = wd_fold_block(dom, elem);
  if (block > 0) {
    /* WIKIDOT.combined.js swaps the halves' display */
    int open = cmarkup_state_attr(dom, state, block, "data-open") == NULL;
    int folded = child(dom, block, "collapsible-block-folded");
    int unfolded = child(dom, block, "collapsible-block-unfolded");

    return cmarkup_state_set(state, dom, block, "data-open",
                             open ? "" : NULL) ||
                   cmarkup_state_set(state, dom, folded, "style",
                                     open ? "display:none" : "") ||
                   cmarkup_state_set(state, dom, unfolded, "style",
                                     open ? "" : "display:none")
               ? -1
               : 0;
  }

  int set;
  int index = wd_tab(dom, elem, &set);

  if (index < 0) {
    return -1;
  }

  /* YUI's TabView: the tab's li selected, its panel the one shown */
  int nav = dom->nodes[dom->nodes[elem].parent].parent;
  int i = 0;

  for (int tab = dom->nodes[nav].first; tab >= 0; tab = dom->nodes[tab].next) {
    if (named(dom, tab, "li") &&
        cmarkup_state_set(state, dom, tab, "class",
                          i++ == index ? "selected" : "")) {
      return -1;
    }
  }

  i = 0;
  int content = child(dom, set, "yui-content");

  for (int panel = dom->nodes[content].first; panel >= 0;
       panel = dom->nodes[panel].next) {
    if (dom->nodes[panel].type == CMARKUP_DOM_ELEM &&
        cmarkup_state_set(state, dom, panel, "style",
                          i++ == index ? "" : "display:none")) {
      return -1;
    }
  }

  return 0;
}

/* elem is a collapsible or a tab view as a whole */
static int wd_root(const CMARKUP_DOM *dom, int elem) {
  return (cmarkup_dom_has_class(dom, elem, "collapsible-block") &&
          child(dom, elem, "collapsible-block-folded") > 0 &&
          child(dom, elem, "collapsible-block-unfolded") > 0) ||
         (cmarkup_dom_has_class(dom, elem, "yui-navset") &&
          child(dom, elem, "yui-nav") > 0 &&
          child(dom, elem, "yui-content") > 0);
}

/* elem a part of the widget -- its folded and unfolded halves, its tab bar,
 * a tab's panel: its root, -1 not one */
static int wd_part(const CMARKUP_DOM *dom, int elem) {
  int parent = dom->nodes[elem].parent;
  if ((cmarkup_dom_has_class(dom, elem, "collapsible-block-unfolded") ||
       cmarkup_dom_has_class(dom, elem, "collapsible-block-folded") ||
       cmarkup_dom_has_class(dom, elem, "yui-nav")) &&
      parent > 0 && wd_root(dom, parent)) {
    return parent;
  }

  int set = parent > 0 ? dom->nodes[parent].parent : -1;
  return parent > 0 && cmarkup_dom_has_class(dom, parent, "yui-content") &&
                 set > 0 && wd_root(dom, set)
             ? set
             : -1;
}

/* --- the table --- */

static const struct {
  int (*kind)(const CMARKUP_DOM *dom, int elem); /* CMARKUP_WIDGET_* */
  int (*act)(const CMARKUP_DOM *dom, CMARKUP_STATE *state, int elem);
  int (*root)(const CMARKUP_DOM *dom, int elem); /* elem is a widget, whole */
  int (*part)(const CMARKUP_DOM *dom, int elem); /* a part it hides: its root */
} rows[] = {
    {wd_kind, wd_do, wd_root, wd_part}, /* Wikidot (the SCP wiki) */
};

int cmarkup_widget(const CMARKUP_DOM *dom, int elem) {
  for (size_t i = 0;
       elem > 0 && elem < dom->nnodes && i < sizeof rows / sizeof *rows; i++) {
    if (rows[i].kind(dom, elem)) {
      return (int)i + 1;
    }
  }

  return 0;
}

int cmarkup_widget_kind(const CMARKUP_DOM *dom, int node) {
  int row = cmarkup_widget(dom, node);
  return row ? rows[row - 1].kind(dom, node) : CMARKUP_WIDGET_NONE;
}

int cmarkup_widget_part(const CMARKUP_DOM *dom, int elem) {
  for (size_t i = 0;
       elem > 0 && elem < dom->nnodes && i < sizeof rows / sizeof *rows; i++) {
    int root = dom->nodes[elem].type == CMARKUP_DOM_ELEM
                   ? rows[i].part(dom, elem)
                   : -1;
    if (root > 0) {
      return root;
    }
  }

  return -1;
}

int cmarkup_widget_around(const CMARKUP_DOM *dom, int elem) {
  int out = -1;
  for (; elem > 0 && elem < dom->nnodes; elem = dom->nodes[elem].parent) {
    for (size_t i = 0; i < sizeof rows / sizeof *rows; i++) {
      if (dom->nodes[elem].type == CMARKUP_DOM_ELEM &&
          rows[i].root(dom, elem)) {
        out = elem;
      }
    }
  }

  return out;
}

int cmarkup_widget_do(const CMARKUP_DOM *dom, CMARKUP_STATE *state, int elem) {
  int row = cmarkup_widget(dom, elem);
  return row && rows[row - 1].act(dom, state, elem) == 0 ? CMARKUP_DO_CHANGED
                                                         : CMARKUP_DO_NONE;
}
