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
  /* html.c's as_tag(): the attributes set since the parse, escaped */
  char *room;
  size_t room_cap;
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

/* what an element's computed style does to the walk */
enum {
  W_SKIP = 1,  /* not shown: nothing of it */
  W_NOTAG = 2, /* no tag of its own (display: contents; a block tag made
                * inline: a nav's items in a row), only its content */
  W_BLOCK = 4, /* an inline tag made a block: a paragraph of its own */
  W_PRE = 8,   /* white-space kept (pre, pre-wrap): a <pre> of its own */
  W_MONO = 16, /* monospace starting inline: code */
};

/* how an element's box goes into the model */
enum {
  BOX_NONE,
  BOX_AROUND, /* a box node pushed before its own (a div, a paragraph) */
  BOX_INSIDE, /* pushed inside its own (an item: the marker outside) */
  BOX_ON,     /* on its own node (a list, a quote) */
};

/* --- html.c's own, split by concern: html_build.c (the markup nodes
 * made and the tags' handler), html_box.c (CSS boxes, chips, spacing),
 * html.c (the element tree walked) --- */

/* html_build.c */
/* what html.c skips (its text and all) and the tags it makes blocks of */
extern const char *const ctui_wm_markup_html_skipped[];
extern const char *const ctui_wm_markup_html_blocks[];
int ctui_wm_markup_html_in_list(const char *name, const char *const *list);
void ctui_wm_markup_html_leaf_close(MU_HTML *h);
MU_NODE *ctui_wm_markup_html_leaf_open(MU_HTML *h, int type, int level);
void ctui_wm_markup_html_pop_to(MU_HTML *h, MU_NODE *n);
MU_NODE *ctui_wm_markup_html_push(MU_HTML *h, int type);
void ctui_wm_markup_html_tag(MU_HTML *h, const MU_TAG *t);

/* html_box.c */
int ctui_wm_markup_html_box_kind(const MU_HTML *h, const CTUI_WM_DOM *d, int e,
                                 int mode);
void ctui_wm_markup_html_box_push(MU_HTML *h, const CTUI_WM_DOM *d, int e);
void ctui_wm_markup_html_box_on(MU_HTML *h, const CTUI_WM_DOM *d, int e,
                                MU_NODE *n);
void ctui_wm_markup_html_box_pop(MU_HTML *h, int e);
void ctui_wm_markup_html_spacer(MU_HTML *h, const CTUI_WM_CSS_BOX *b, int side);
int ctui_wm_markup_html_inline_chip(const MU_HTML *h, const CTUI_WM_DOM *d,
                                    int e);
void ctui_wm_markup_html_chip_edge(MU_HTML *h, int right);
void ctui_wm_markup_html_generated(MU_HTML *h, uint32_t off);
int ctui_wm_markup_html_button_kind(const CTUI_WM_DOM *d, int e);
int ctui_wm_markup_html_alert_of(const CTUI_WM_DOM *d, int e);
int ctui_wm_markup_html_hr_styled(const MU_HTML *h, const CTUI_WM_DOM *d,
                                  int e);
int ctui_wm_markup_html_cell_valign(const MU_HTML *h, const CTUI_WM_DOM *d,
                                    int e);
int ctui_wm_markup_html_spaced(const MU_HTML *h, const CTUI_WM_DOM *d, int e,
                               int mode);
int ctui_wm_markup_html_vspace(const MU_HTML *h, const CTUI_WM_DOM *d, int e,
                               int side);

/* html.c */
int ctui_wm_markup_html_is_block(int display);

#endif
