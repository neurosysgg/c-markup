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

/* the element child of e with class cls, -1 none */
static int child(const CMARKUP_DOM *d, int e, const char *cls) {
  for (int c = d->nodes[e].first; c >= 0; c = d->nodes[c].next) {
    if (d->nodes[c].type == CMARKUP_DOM_ELEM &&
        cmarkup_dom_has_class(d, c, cls)) {
      return c;
    }
  }
  return -1;
}

static int named(const CMARKUP_DOM *d, int e, const char *name) {
  return e > 0 && d->nodes[e].type == CMARKUP_DOM_ELEM &&
         !strcmp(cmarkup_dom_name(d, e), name);
}

/* the element up from e (e itself not) with class cls within depth
 * parents, -1 none */
static int up(const CMARKUP_DOM *d, int e, const char *cls, int depth) {
  for (int p = d->nodes[e].parent; p > 0 && depth-- > 0;
       p = d->nodes[p].parent) {
    if (cmarkup_dom_has_class(d, p, cls)) {
      return p;
    }
  }
  return -1;
}

/* --- Wikidot: [[collapsible]] and [[tabview]] --- */

/* div.collapsible-block > div.collapsible-block-folded > a.link, and
 * div.collapsible-block-unfolded (display:none) holding a second link (to
 * fold it again) and the content: the block a link of e folds or
 * unfolds, -1 none */
static int wd_fold_block(const CMARKUP_DOM *d, int e) {
  if (!named(d, e, "a") ||
      !cmarkup_dom_has_class(d, e, "collapsible-block-link")) {
    return -1;
  }
  int b = up(d, e, "collapsible-block", 3);
  return b > 0 && child(d, b, "collapsible-block-folded") > 0 &&
                 child(d, b, "collapsible-block-unfolded") > 0
             ? b
             : -1;
}

/* div.yui-navset > ul.yui-nav > li > a (li.selected the tab shown), and
 * div.yui-content > a div per tab (all but the shown one display:none):
 * e's tab's number (from 0) with its navset in *set, -1 none */
static int wd_tab(const CMARKUP_DOM *d, int e, int *set) {
  if (!named(d, e, "a")) {
    return -1;
  }
  int li = d->nodes[e].parent;
  int nav = named(d, li, "li") ? d->nodes[li].parent : -1;
  if (nav <= 0 || !cmarkup_dom_has_class(d, nav, "yui-nav")) {
    return -1;
  }
  int s = d->nodes[nav].parent;
  if (s <= 0 || !cmarkup_dom_has_class(d, s, "yui-navset") ||
      child(d, s, "yui-content") < 0) {
    return -1;
  }
  int k = 0;
  for (int c = d->nodes[nav].first; c >= 0 && c != li; c = d->nodes[c].next) {
    k += named(d, c, "li");
  }
  *set = s;
  return k;
}

static int wd_kind(const CMARKUP_DOM *d, int e) {
  int set;
  return wd_fold_block(d, e) > 0 ? up(d, e, "collapsible-block-unfolded", 2) > 0
                                       ? CMARKUP_WIDGET_CLOSE
                                       : CMARKUP_WIDGET_OPEN
         : wd_tab(d, e, &set) >= 0 ? CMARKUP_WIDGET_TAB
                                   : CMARKUP_WIDGET_NONE;
}

static int wd_do(const CMARKUP_DOM *d, CMARKUP_STATE *st, int e) {
  int b = wd_fold_block(d, e);
  if (b > 0) {
    /* WIKIDOT.combined.js swaps the halves' display */
    int open = cmarkup_state_attr(d, st, b, "data-open") == NULL;
    int folded = child(d, b, "collapsible-block-folded");
    int unfolded = child(d, b, "collapsible-block-unfolded");
    return cmarkup_state_set(st, d, b, "data-open", open ? "" : NULL) ||
                   cmarkup_state_set(st, d, folded, "style",
                                     open ? "display:none" : "") ||
                   cmarkup_state_set(st, d, unfolded, "style",
                                     open ? "" : "display:none")
               ? -1
               : 0;
  }
  int set, k = wd_tab(d, e, &set);
  if (k < 0) {
    return -1;
  }
  /* YUI's TabView: the tab's li selected, its panel the one shown */
  int nav = d->nodes[d->nodes[e].parent].parent;
  int i = 0;
  for (int c = d->nodes[nav].first; c >= 0; c = d->nodes[c].next) {
    if (named(d, c, "li") &&
        cmarkup_state_set(st, d, c, "class", i++ == k ? "selected" : "")) {
      return -1;
    }
  }
  i = 0;
  int content = child(d, set, "yui-content");
  for (int c = d->nodes[content].first; c >= 0; c = d->nodes[c].next) {
    if (d->nodes[c].type == CMARKUP_DOM_ELEM &&
        cmarkup_state_set(st, d, c, "style", i++ == k ? "" : "display:none")) {
      return -1;
    }
  }
  return 0;
}

/* e is a collapsible or a tab view as a whole */
static int wd_root(const CMARKUP_DOM *d, int e) {
  return (cmarkup_dom_has_class(d, e, "collapsible-block") &&
          child(d, e, "collapsible-block-folded") > 0 &&
          child(d, e, "collapsible-block-unfolded") > 0) ||
         (cmarkup_dom_has_class(d, e, "yui-navset") &&
          child(d, e, "yui-nav") > 0 && child(d, e, "yui-content") > 0);
}

/* e a part of the widget -- its folded and unfolded halves, its tab bar,
 * a tab's panel: its root, -1 not one */
static int wd_part(const CMARKUP_DOM *d, int e) {
  int p = d->nodes[e].parent;
  if ((cmarkup_dom_has_class(d, e, "collapsible-block-unfolded") ||
       cmarkup_dom_has_class(d, e, "collapsible-block-folded") ||
       cmarkup_dom_has_class(d, e, "yui-nav")) &&
      p > 0 && wd_root(d, p)) {
    return p;
  }
  int set = p > 0 ? d->nodes[p].parent : -1;
  return p > 0 && cmarkup_dom_has_class(d, p, "yui-content") && set > 0 &&
                 wd_root(d, set)
             ? set
             : -1;
}

/* --- the table --- */

static const struct {
  int (*kind)(const CMARKUP_DOM *d, int e); /* CMARKUP_WIDGET_* */
  int (*act)(const CMARKUP_DOM *d, CMARKUP_STATE *st, int e);
  int (*root)(const CMARKUP_DOM *d, int e); /* e is a widget, whole */
  int (*part)(const CMARKUP_DOM *d, int e); /* a part it hides: its root */
} rows[] = {
    {wd_kind, wd_do, wd_root, wd_part}, /* Wikidot (the SCP wiki) */
};

int cmarkup_widget(const CMARKUP_DOM *d, int e) {
  for (size_t i = 0; e > 0 && e < d->nnodes && i < sizeof rows / sizeof *rows;
       i++) {
    if (rows[i].kind(d, e)) {
      return (int)i + 1;
    }
  }
  return 0;
}

int cmarkup_widget_kind(const CMARKUP_DOM *d, int node) {
  int r = cmarkup_widget(d, node);
  return r ? rows[r - 1].kind(d, node) : CMARKUP_WIDGET_NONE;
}

int cmarkup_widget_part(const CMARKUP_DOM *d, int e) {
  for (size_t i = 0; e > 0 && e < d->nnodes && i < sizeof rows / sizeof *rows;
       i++) {
    int r = d->nodes[e].type == CMARKUP_DOM_ELEM ? rows[i].part(d, e) : -1;
    if (r > 0) {
      return r;
    }
  }
  return -1;
}

int cmarkup_widget_around(const CMARKUP_DOM *d, int e) {
  int out = -1;
  for (; e > 0 && e < d->nnodes; e = d->nodes[e].parent) {
    for (size_t i = 0; i < sizeof rows / sizeof *rows; i++) {
      if (d->nodes[e].type == CMARKUP_DOM_ELEM && rows[i].root(d, e)) {
        out = e;
      }
    }
  }
  return out;
}

int cmarkup_widget_do(const CMARKUP_DOM *d, CMARKUP_STATE *st, int e) {
  int r = cmarkup_widget(d, e);
  return r && rows[r - 1].act(d, st, e) == 0 ? CMARKUP_DO_CHANGED
                                             : CMARKUP_DO_NONE;
}
