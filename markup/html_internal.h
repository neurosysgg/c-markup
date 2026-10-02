#ifndef CTUI_WM_HTML_INTERNAL_H
#define CTUI_WM_HTML_INTERNAL_H

/* What html.c (the walk: tags into the model, CSS boxes) and controls.c
 * (elements drawn whole: form controls, media, an svg's title) share. */

#include "markup/css.h"
#include "markup/markup_internal.h"

/* the walk's state */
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
  int role;      /* a role the next text takes over all (-1 none) */
  int marking;   /* open <mark>s */
  int sup, sub;  /* open <sup>s, <sub>s */
  int align;     /* the text's text-align (CTUI_WM_CSS_ALIGN_*) */
  MU_NODE **box; /* per element: the box node pushed for it, or NULL */
  int gap;       /* an inline element's right padding ended: a space before
                  * the next text, unless it's punctuation */
  int chip;      /* the inline element being a chip + 1 (0 none) */
  /* lines the next block made leaves above it (its elements' margins,
   * collapsed: the most of them), -1 none said */
  int pend;
  int pend_clear; /* and the floats it goes below (clear: CTUI_WM_CSS_FLOAT_*
                   * bits) */
  int legend;     /* a fieldset's legend open, its leaf not made yet */
  int img;        /* the picture the <img> just read made, -1 none */
  int marquee;    /* in a <marquee>: its CTUI_WM_MARKUP_MARQUEE_*, 0 none */
  int last_a, last_link; /* the last <a> made a link (element, link) */
  /* the open button, <summary> or label that is a control's link
   * (form.c): its element, its link (its text keeps its own role), the
   * link it took over from; -1 none */
  int ctl_el, ctl_link, ctl_keep;
} MU_HTML;

/* s[0..n) as text of the open leaf (one made where there's none), in the
 * styles open */
void ctui_wm_markup_html_add(MU_HTML *h, const char *s, size_t n);
/* text between tags: entities decoded, white space collapsed (kept in a
 * <pre>) */
void ctui_wm_markup_html_text(MU_HTML *h, const char *s, size_t n);
/* s as its own words: a control's or a placeholder's, in role */
void ctui_wm_markup_html_word(MU_HTML *h, const char *s, size_t n, int role);
/* the spans added from now on are part of a new form control
 * (CTUI_WM_MARKUP_CTL_* bits), or of none (0) */
void ctui_wm_markup_html_ctl(MU_HTML *h, int ctl);
/* an element drawn as a whole, its children not walked (a form control,
 * a video, an svg's title): 1 if e is one */
int ctui_wm_markup_html_replaced(MU_HTML *h, const CTUI_WM_DOM *d, int e);

#endif
