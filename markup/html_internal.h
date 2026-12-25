#ifndef CMARKUP_HTML_INTERNAL_H
#define CMARKUP_HTML_INTERNAL_H

/* What html.c (the walk: tags into the model, CSS boxes) and controls.c
 * (elements drawn whole: form controls, media, an svg's title) share. */

#include "markup/css.h"
#include "markup/markup_internal.h"

/* the walk's state */
typedef struct {
  CMARKUP_MARKUP *m;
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
  const CMARKUP_CSS_STYLES *st;
  int css_attr;
  int css_hue; /* the text's colour, CMARKUP_CSS_HUE_* */
  int mono;
  int preline;
  int role;      /* a role the next text takes over all (-1 none) */
  int marking;   /* open <mark>s */
  int sup, sub;  /* open <sup>s, <sub>s */
  int align;     /* the text's text-align (CMARKUP_CSS_ALIGN_*) */
  MU_NODE **box; /* per element: the box node pushed for it, or NULL */
  int gap;       /* an inline element's right padding ended: a space before
                  * the next text, unless it's punctuation */
  int chip;      /* the inline element being a chip + 1 (0 none) */
  /* lines the next block made leaves above it (its elements' margins,
   * collapsed: the most of them), -1 none said */
  int pend;
  int pend_clear; /* and the floats it goes below (clear: CMARKUP_CSS_FLOAT_*
                   * bits) */
  int legend;     /* a fieldset's legend open, its leaf not made yet */
  int img;        /* the picture the <img> just read made, -1 none */
  int marquee;    /* in a <marquee>: its CMARKUP_MARQUEE_*, 0 none */
  int last_a, last_link; /* the last <a> made a link (element, link) */
  /* the open button, <summary> or label that is a control's link
   * (form.c): its element, its link (its text keeps its own role), the
   * link it took over from; -1 none */
  int ctl_el, ctl_link, ctl_keep;
  /* html.c's as_tag(): the attributes set since the parse, escaped */
  char *room;
  size_t room_cap;
} MU_HTML;

/* text[0..len) as text of the open leaf (one made where there's none), in the
 * styles open */
void cmarkup_html_add(MU_HTML *html, const char *text, size_t len);
/* text between tags: entities decoded, white space collapsed (kept in a
 * <pre>) */
void cmarkup_html_text(MU_HTML *html, const char *text, size_t len);
/* text as its own words: a control's or a placeholder's, in role */
void cmarkup_html_word(MU_HTML *html, const char *text, size_t len, int role);
/* the spans added from now on are part of a new form control
 * (CMARKUP_CTL_* bits), or of none (0) */
void cmarkup_html_ctl(MU_HTML *html, int ctl);
/* an element drawn as a whole, its children not walked (a form control,
 * a video, an svg's title): 1 if elem is one */
int cmarkup_html_replaced(MU_HTML *html, const CMARKUP_DOM *dom, int elem);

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
extern const char *const cmarkup_html_skipped[];
extern const char *const cmarkup_html_blocks[];
int cmarkup_html_in_list(const char *name, const char *const *list);
void cmarkup_html_leaf_close(MU_HTML *html);
MU_NODE *cmarkup_html_leaf_open(MU_HTML *html, int type, int level);
void cmarkup_html_pop_to(MU_HTML *html, MU_NODE *node);
MU_NODE *cmarkup_html_push(MU_HTML *html, int type);
void cmarkup_html_tag(MU_HTML *html, const MU_TAG *tag);

/* html_box.c */
int cmarkup_html_box_kind(const MU_HTML *html, const CMARKUP_DOM *dom, int elem,
                          int mode);
void cmarkup_html_box_push(MU_HTML *html, const CMARKUP_DOM *dom, int elem);
void cmarkup_html_box_on(MU_HTML *html, const CMARKUP_DOM *dom, int elem,
                         MU_NODE *node);
void cmarkup_html_box_pop(MU_HTML *html, int elem);
void cmarkup_html_spacer(MU_HTML *html, const CMARKUP_CSS_BOX *box, int side);
int cmarkup_html_inline_chip(const MU_HTML *html, const CMARKUP_DOM *dom,
                             int elem);
void cmarkup_html_chip_edge(MU_HTML *html, int right);
void cmarkup_html_generated(MU_HTML *html, uint32_t off);
int cmarkup_html_button_kind(const CMARKUP_DOM *dom, int elem);
int cmarkup_html_alert_of(const CMARKUP_DOM *dom, int elem);
int cmarkup_html_hr_styled(const MU_HTML *html, const CMARKUP_DOM *dom,
                           int elem);
int cmarkup_html_cell_valign(const MU_HTML *html, const CMARKUP_DOM *dom,
                             int elem);
int cmarkup_html_spaced(const MU_HTML *html, const CMARKUP_DOM *dom, int elem,
                        int mode);
int cmarkup_html_vspace(const MU_HTML *html, const CMARKUP_DOM *dom, int elem,
                        int side);

/* html.c */
int cmarkup_html_is_block(int display);

#endif
