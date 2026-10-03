/* strcasecmp is POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/css_internal.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

/* The box's values (css.h, CTUI_WM_CSS_BOX): padding, margins, borders,
 * widths and flex from the words the cascade kept, in cells. A column is
 * 8 px and a line 16 px (the viewport @media is told about); what comes
 * to under 3/4 of one is nothing, so the 4 px paddings of buttons and
 * badges don't cost a column each. */

int ctui_wm_css_length(const CSS_TOK *t, float font, const CTUI_WM_CSS_MEDIA *m,
                       float *out) {
  if (t->type == CSS_NUMBER && t->num == 0) {
    *out = 0;
    return 1;
  }
  if (t->type != CSS_DIMENSION) {
    return 0;
  }
  double v = t->num;
  const char *u = t->unit;
  if (!strcasecmp(u, "px")) {
    *out = (float)v;
  } else if (!strcasecmp(u, "em")) {
    *out = (float)(v * font);
  } else if (!strcasecmp(u, "rem")) {
    *out = (float)(v * 16);
  } else if (!strcasecmp(u, "pt")) {
    *out = (float)(v * 4 / 3);
  } else if (!strcasecmp(u, "vw")) {
    *out = (float)(v * m->width / 100);
  } else if (!strcasecmp(u, "vh")) {
    *out = (float)(v * m->height / 100);
  } else if (!strcasecmp(u, "ex") || !strcasecmp(u, "ch")) {
    *out = (float)(v * font / 2);
  } else {
    return 0;
  }
  return 1;
}

/* px as columns (h) or lines */
static int16_t cells(float px, int h) {
  float unit = h ? 8 : 16;
  float c = px / unit + (px < 0 ? -0.25f : 0.25f);
  c = c > 2000 ? 2000 : c < -2000 ? -2000 : c;
  return (int16_t)c;
}

typedef struct {
  float font;
  const CTUI_WM_CSS_MEDIA *m;
} CX;

/* one value of a side or a size: 1 if read -- *px, or *is_auto for
 * auto, *pct for a percentage (in *px) */
static int one(const CX *c, const CSS_TOK *t, float *px, int *pct,
               int *is_auto) {
  *pct = 0;
  *is_auto = 0;
  *px = 0;
  if (t->type == CSS_IDENT && !strcasecmp(t->v, "auto")) {
    *is_auto = 1;
    return 1;
  }
  if (t->type == CSS_PERCENT) {
    *pct = 1;
    *px = (float)(t->num < 0 ? 0 : t->num > 1000 ? 1000 : t->num);
    return 1;
  }
  return ctui_wm_css_length(t, c->font, c->m, px);
}

/* the side's px as columns (left, right) or lines */
static int16_t side_cells(float px, int side) {
  return cells(px, side == CTUI_WM_CSS_LEFT || side == CTUI_WM_CSS_RIGHT);
}

/* padding / margin's 1-4 values into out[4] (percentages: nothing; auto
 * margins' sides into *autos) */
static void sides(const CX *c, const char *s, int16_t *out, uint8_t *autos) {
  CSS_LEX lx = {.s = s, .n = strlen(s)};
  CSS_TOK t;
  float v[4];
  int a[4], n = 0;
  while (n < 4 && ctui_wm_css_lex(&lx, &t) != CSS_EOF) {
    if (t.type == CSS_WS) {
      continue;
    }
    int pct, is_auto;
    if (!one(c, &t, &v[n], &pct, &is_auto)) {
      return; /* calc(), a keyword: the whole value unread */
    }
    v[n] = pct ? 0 : v[n];
    a[n++] = is_auto;
  }
  /* 1: all; 2: vertical, horizontal; 3: top, horizontal, bottom */
  static const int at[5][4] = {
      {0}, {0, 0, 0, 0}, {0, 1, 0, 1}, {0, 1, 2, 1}, {0, 1, 2, 3}};
  if (n == 0) {
    return;
  }
  for (int i = 0; i < 4; i++) {
    int k = at[n][i];
    out[i] = side_cells(v[k], i);
    if (autos) {
      *autos = (uint8_t)((*autos & ~(1u << i)) | ((unsigned)a[k] << i));
    }
  }
}

/* one side's value (padding-left, margin-top: v) */
static void side(const CX *c, const char *s, int i, int16_t *out,
                 uint8_t *autos) {
  CSS_LEX lx = {.s = s, .n = strlen(s)};
  CSS_TOK t;
  ctui_wm_css_skip_ws(&lx);
  ctui_wm_css_lex(&lx, &t);
  float px;
  int pct, is_auto;
  if (!one(c, &t, &px, &pct, &is_auto)) {
    return;
  }
  out[i] = pct ? 0 : side_cells(px, i);
  if (autos) {
    *autos = (uint8_t)((*autos & ~(1u << i)) | ((unsigned)is_auto << i));
  }
}

/* padding / margin's top and bottom (sides[0], [2] of 1-4 values) into
 * px[0], px[1] as px (0-999; percentages and negatives 0): 1 if read */
static int vsides(const CX *c, const char *s, int16_t *px) {
  CSS_LEX lx = {.s = s, .n = strlen(s)};
  CSS_TOK t;
  float v[4];
  int n = 0;
  while (n < 4 && ctui_wm_css_lex(&lx, &t) != CSS_EOF) {
    if (t.type == CSS_WS) {
      continue;
    }
    int pct, is_auto;
    if (!one(c, &t, &v[n], &pct, &is_auto)) {
      return 0;
    }
    v[n] = pct || is_auto || v[n] < 0 ? 0 : v[n] > 999 ? 999 : v[n];
    n++;
  }
  if (n == 0) {
    return 0;
  }
  px[0] = (int16_t)v[0];
  px[1] = (int16_t)v[n >= 3 ? 2 : 0];
  return 1;
}

/* box-shadow: 1 for a shadow that shows (an offset or a blur of 2 px or
 * more: a card's, not a 1 px ring standing for a border), 2 an inset
 * one; 0 none */
static int shadow_of(const CX *c, const char *s) {
  CSS_LEX lx = {.s = s, .n = strlen(s)};
  CSS_TOK t;
  int n = 0, inset = 0, shows = 0;
  while (ctui_wm_css_lex(&lx, &t) != CSS_EOF) {
    float px;
    if (t.type == CSS_COMMA) {
      n = 0; /* the next shadow: any one that shows will do */
    } else if (t.type == CSS_IDENT && !strcasecmp(t.v, "inset")) {
      inset = 1;
    } else if (t.type == CSS_FUNCTION) {
      ctui_wm_css_skip_block(&lx, CSS_RPAREN);
    } else if (n < 3 && ctui_wm_css_length(&t, c->font, c->m, &px)) {
      shows |= px >= 2 || px <= -2 ? 1 + inset : 0;
      n++;
    }
  }
  return shows & 1 ? 1 : shows;
}

/* padding-inline / margin-inline: left [right] */
static void inline_sides(const CX *c, const char *s, int16_t *out,
                         uint8_t *autos) {
  CSS_LEX lx = {.s = s, .n = strlen(s)};
  CSS_TOK t;
  int n = 0;
  while (n < 2 && ctui_wm_css_lex(&lx, &t) != CSS_EOF) {
    if (t.type == CSS_WS) {
      continue;
    }
    float px;
    int pct, is_auto;
    if (!one(c, &t, &px, &pct, &is_auto)) {
      return;
    }
    int i = n++ ? CTUI_WM_CSS_RIGHT : CTUI_WM_CSS_LEFT;
    int16_t v = pct ? 0 : cells(px, 1);
    out[i] = v;
    if (n == 1) {
      out[CTUI_WM_CSS_RIGHT] = v;
    }
    if (autos) {
      unsigned bits = (1u << i) | (n == 1 ? 1u << CTUI_WM_CSS_RIGHT : 0);
      *autos = (uint8_t)(is_auto ? *autos | bits : *autos & ~bits);
    }
  }
}

static const char *const styles[] = {"solid",  "double", "dashed",
                                     "dotted", "groove", "ridge",
                                     "inset",  "outset", NULL};

/* w a border style: 1, *drawn its CTUI_WM_CSS_BORDER_* (0: none) */
static int is_style(const char *w, int *drawn) {
  for (const char *const *k = styles; *k; k++) {
    if (!strcasecmp(w, *k)) {
      *drawn = (int)(k - styles) + 1;
      return 1;
    }
  }
  if (!strcasecmp(w, "none") || !strcasecmp(w, "hidden")) {
    *drawn = 0;
    return 1;
  }
  return 0;
}

static int is_width(const CX *c, const CSS_TOK *t, float *px) {
  if (t->type == CSS_IDENT) {
    *px = !strcasecmp(t->v, "thin")     ? 1
          : !strcasecmp(t->v, "medium") ? 3
          : !strcasecmp(t->v, "thick")  ? 5
                                        : -1;
    return *px >= 0;
  }
  return ctui_wm_css_length(t, c->font, c->m, px);
}

typedef struct {
  int drawn[4]; /* a style that draws: its CTUI_WM_CSS_BORDER_* */
  float px[4];  /* its width */
} BORDER;

/* border / border-<side>: [width] [style] [colour] for the sides in mask
 * (a shorthand: what it leaves out is reset, medium and none) */
static void border_of(const CX *c, const char *s, unsigned mask, BORDER *b) {
  CSS_LEX lx = {.s = s, .n = strlen(s)};
  CSS_TOK t;
  int drawn = 0;
  float px = 3;
  while (ctui_wm_css_lex(&lx, &t) != CSS_EOF) {
    float w;
    if (t.type == CSS_IDENT && is_style(t.v, &drawn)) {
      continue;
    }
    if (is_width(c, &t, &w)) {
      px = w;
    } else if (t.type == CSS_FUNCTION) {
      ctui_wm_css_skip_block(&lx, CSS_RPAREN);
    }
  }
  for (int i = 0; i < 4; i++) {
    if (mask & (1u << i)) {
      b->drawn[i] = drawn;
      b->px[i] = px;
    }
  }
}

/* border-style / border-width's 1-4 values */
static void border_sides(const CX *c, const char *s, int width, BORDER *b) {
  CSS_LEX lx = {.s = s, .n = strlen(s)};
  CSS_TOK t;
  float v[4];
  int n = 0;
  while (n < 4 && ctui_wm_css_lex(&lx, &t) != CSS_EOF) {
    int drawn;
    if (t.type == CSS_WS) {
      continue;
    }
    if (width ? !is_width(c, &t, &v[n])
              : t.type != CSS_IDENT || !is_style(t.v, &drawn)) {
      return;
    }
    v[n] = width ? v[n] : (float)drawn;
    n++;
  }
  static const int at[5][4] = {
      {0}, {0, 0, 0, 0}, {0, 1, 0, 1}, {0, 1, 2, 1}, {0, 1, 2, 3}};
  for (int i = 0; n && i < 4; i++) {
    if (width) {
      b->px[i] = v[at[n][i]];
    } else {
      b->drawn[i] = (int)v[at[n][i]];
    }
  }
}

/* width, min-width, max-width, flex-basis */
static void size_of(const CX *c, const char *s, CTUI_WM_CSS_SIZE *z) {
  CSS_TOK t;
  CSS_LEX lx = {.s = s, .n = strlen(s)};
  ctui_wm_css_skip_ws(&lx);
  ctui_wm_css_lex(&lx, &t);
  float px;
  int pct, is_auto;
  if (one(c, &t, &px, &pct, &is_auto) && !is_auto && px >= 0) {
    *z = (CTUI_WM_CSS_SIZE){.v = pct ? (int16_t)px : cells(px, 1),
                            .pct = (uint8_t)pct};
  } else if (t.type == CSS_IDENT) {
    *z = (CTUI_WM_CSS_SIZE){.v = -1}; /* auto, none, fit-content, ... */
  }
}

static int has_word(const char *s, const char *w) {
  CSS_LEX lx = {.s = s, .n = strlen(s)};
  CSS_TOK t;
  while (ctui_wm_css_lex(&lx, &t) != CSS_EOF) {
    if (t.type == CSS_IDENT && !strcasecmp(t.v, w)) {
      return 1;
    }
  }
  return 0;
}

/* float's or clear's side in s (NULL: none): CTUI_WM_CSS_FLOAT_*, 0 */
static int side_word(const char *s) {
  return !s ? 0
         : has_word(s, "left") || has_word(s, "inline-start")
             ? CTUI_WM_CSS_FLOAT_LEFT
         : has_word(s, "right") || has_word(s, "inline-end")
             ? CTUI_WM_CSS_FLOAT_RIGHT
             : 0;
}

/* vertical-align's word s (NULL: none; HTML's align= on a picture
 * too: absmiddle, texttop, absbottom): CTUI_WM_CSS_VALIGN_*, 0 unset */
static int valign_of(const char *s) {
  static const struct {
    const char *w;
    int v;
  } words[] = {{"top", CTUI_WM_CSS_VALIGN_TOP},
               {"text-top", CTUI_WM_CSS_VALIGN_TOP},
               {"texttop", CTUI_WM_CSS_VALIGN_TOP},
               {"middle", CTUI_WM_CSS_VALIGN_MIDDLE},
               {"absmiddle", CTUI_WM_CSS_VALIGN_MIDDLE},
               {"center", CTUI_WM_CSS_VALIGN_MIDDLE},
               {"bottom", CTUI_WM_CSS_VALIGN_BOTTOM},
               {"text-bottom", CTUI_WM_CSS_VALIGN_BOTTOM},
               {"absbottom", CTUI_WM_CSS_VALIGN_BOTTOM}};
  if (!s || has_word(s, "inherit") || has_word(s, "unset") ||
      has_word(s, "initial") || has_word(s, "revert")) {
    return 0;
  }
  for (size_t i = 0; i < sizeof words / sizeof *words; i++) {
    if (has_word(s, words[i].w)) {
      return words[i].v;
    }
  }
  return CTUI_WM_CSS_VALIGN_BASELINE;
}

/* flex: none | auto | <grow> [<shrink>] [<basis>] */
static void flex_of(const CX *c, const char *s, CTUI_WM_CSS_BOX *b) {
  if (has_word(s, "none")) {
    b->grow = 0;
    b->shrink = 0;
    return;
  }
  if (has_word(s, "auto")) {
    b->grow = b->shrink = 1;
    return;
  }
  CSS_LEX lx = {.s = s, .n = strlen(s)};
  CSS_TOK t;
  int nums = 0;
  b->basis = (CTUI_WM_CSS_SIZE){.v = 0, .pct = 1}; /* flex: 1 = 1 1 0% */
  while (ctui_wm_css_lex(&lx, &t) != CSS_EOF) {
    if (t.type == CSS_NUMBER && nums < 2) {
      if (nums++ == 0) {
        b->grow = (float)t.num;
        b->shrink = 1;
      } else {
        b->shrink = (float)t.num;
      }
    } else if (t.type == CSS_DIMENSION || t.type == CSS_PERCENT ||
               t.type == CSS_IDENT) {
      char one_v[64];
      snprintf(one_v, sizeof one_v, "%.*s", (int)(t.end - t.start),
               s + t.start);
      size_of(c, one_v, &b->basis);
    }
  }
}

/* s's first token, if a number: 1 (in *num) */
static int number(const char *s, double *num) {
  CSS_LEX lx = {.s = s, .n = strlen(s)};
  CSS_TOK t;
  ctui_wm_css_skip_ws(&lx);
  if (ctui_wm_css_lex(&lx, &t) != CSS_NUMBER) {
    return 0;
  }
  *num = t.num;
  return 1;
}

void ctui_wm_css_box(const char *const *v, float font,
                     const CTUI_WM_CSS_MEDIA *m, CTUI_WM_CSS_BOX *b) {
  CX c = {.font = font, .m = m};
  CSS_TOK t;
  *b = (CTUI_WM_CSS_BOX){
      .width = {.v = -1},
      .min_width = {.v = -1},
      .max_width = {.v = -1},
      .basis = {.v = -1},
      .shrink = 1,
      .hpx = -1,
  };
  /* the shorthand, then its longhands over it */
  if (v[P_PADDING]) {
    sides(&c, v[P_PADDING], b->pad, NULL);
  }
  if (v[P_PADDING_INLINE]) {
    inline_sides(&c, v[P_PADDING_INLINE], b->pad, NULL);
  }
  for (int i = 0; i < 4; i++) {
    if (v[P_PADDING_TOP + i]) {
      side(&c, v[P_PADDING_TOP + i], i, b->pad, NULL);
    }
    if (v[P_MARGIN_TOP + i]) {
      side(&c, v[P_MARGIN_TOP + i], i, b->margin, &b->auto_margin);
    }
  }
  if (v[P_PADDING_INLINE_START]) {
    side(&c, v[P_PADDING_INLINE_START], CTUI_WM_CSS_LEFT, b->pad, NULL);
  }
  if (v[P_PADDING_INLINE_END]) {
    side(&c, v[P_PADDING_INLINE_END], CTUI_WM_CSS_RIGHT, b->pad, NULL);
  }
  if (v[P_MARGIN]) {
    int16_t keep[4];
    memcpy(keep, b->margin, sizeof keep);
    uint8_t ak = b->auto_margin;
    sides(&c, v[P_MARGIN], b->margin, &b->auto_margin);
    /* the sides set above are longhands: they win */
    for (int i = 0; i < 4; i++) {
      if (v[P_MARGIN_TOP + i]) {
        b->margin[i] = keep[i];
        b->auto_margin =
            (uint8_t)((b->auto_margin & ~(1u << i)) | (ak & (1u << i)));
      }
    }
  }
  if (v[P_MARGIN_INLINE]) {
    inline_sides(&c, v[P_MARGIN_INLINE], b->margin, &b->auto_margin);
  }
  if (v[P_MARGIN_INLINE_START]) {
    side(&c, v[P_MARGIN_INLINE_START], CTUI_WM_CSS_LEFT, b->margin,
         &b->auto_margin);
  }
  if (v[P_MARGIN_INLINE_END]) {
    side(&c, v[P_MARGIN_INLINE_END], CTUI_WM_CSS_RIGHT, b->margin,
         &b->auto_margin);
  }
  /* the vertical sides in px: the shorthand, its longhands over it */
  for (int k = 0; k < 2; k++) {
    int16_t two[2];
    int whole = k ? P_PADDING : P_MARGIN,
        top = k ? P_PADDING_TOP : P_MARGIN_TOP;
    if (v[whole] && vsides(&c, v[whole], two)) {
      b->vpx[2 * k] = two[0];
      b->vpx[2 * k + 1] = two[1];
      b->vset |= k ? 0 : 3;
    }
    for (int i = 0; i < 2; i++) {
      const char *one_v = v[top + 2 * i]; /* top, bottom */
      if (one_v && vsides(&c, one_v, two)) {
        b->vpx[2 * k + i] = two[0];
        b->vset |= k ? 0 : 1u << i;
      }
    }
  }
  if (v[P_BOX_SHADOW]) {
    b->shadow = (uint8_t)shadow_of(&c, v[P_BOX_SHADOW]);
  }
  b->floated = (uint8_t)side_word(v[P_FLOAT]);
  b->valign = (uint8_t)valign_of(v[P_VERTICAL_ALIGN]);
  b->clear = (uint8_t)(v[P_CLEAR] && has_word(v[P_CLEAR], "both")
                           ? CTUI_WM_CSS_FLOAT_LEFT | CTUI_WM_CSS_FLOAT_RIGHT
                           : side_word(v[P_CLEAR]));
  b->fit = !v[P_OBJECT_FIT]                       ? CTUI_WM_CSS_FIT_FILL
           : has_word(v[P_OBJECT_FIT], "contain") ? CTUI_WM_CSS_FIT_CONTAIN
           : has_word(v[P_OBJECT_FIT], "cover")   ? CTUI_WM_CSS_FIT_COVER
           : has_word(v[P_OBJECT_FIT], "scale-down")
               ? CTUI_WM_CSS_FIT_SCALE_DOWN
           : has_word(v[P_OBJECT_FIT], "none") ? CTUI_WM_CSS_FIT_NONE
                                               : CTUI_WM_CSS_FIT_FILL;
  const char *img =
      v[P_BACKGROUND_IMAGE] ? v[P_BACKGROUND_IMAGE] : v[P_BACKGROUND];
  b->icon = img && strstr(img, "url(") != NULL;
  b->left_set = v[P_PADDING] || v[P_PADDING_LEFT] || v[P_PADDING_INLINE] ||
                v[P_PADDING_INLINE_START] || v[P_MARGIN] || v[P_MARGIN_LEFT] ||
                v[P_MARGIN_INLINE] || v[P_MARGIN_INLINE_START];
  BORDER br = {.px = {3, 3, 3, 3}};
  if (v[P_BORDER]) {
    border_of(&c, v[P_BORDER], 0xf, &br);
  }
  if (v[P_BORDER_STYLE]) {
    border_sides(&c, v[P_BORDER_STYLE], 0, &br);
  }
  if (v[P_BORDER_WIDTH]) {
    border_sides(&c, v[P_BORDER_WIDTH], 1, &br);
  }
  for (int i = 0; i < 4; i++) {
    if (v[P_BORDER_TOP + i]) {
      border_of(&c, v[P_BORDER_TOP + i], 1u << i, &br);
    }
    b->border[i] = br.drawn[i] && br.px[i] > 0;
    b->border_style[i] = b->border[i] ? (uint8_t)br.drawn[i] : 0;
    float px = br.px[i] + 0.5f;
    b->border_px[i] = b->border[i] ? (uint8_t)(px > 255 ? 255
                                               : px < 1 ? 1
                                                        : px)
                                   : 0;
  }
  /* an outline round a box without a border: drawn as its border (a
   * cell's room is too coarse for the gap between them) */
  if (!b->border[0] && !b->border[1] && !b->border[2] && !b->border[3] &&
      (v[P_OUTLINE] || v[P_OUTLINE_STYLE])) {
    BORDER ol = {.px = {3, 3, 3, 3}};
    if (v[P_OUTLINE]) {
      border_of(&c, v[P_OUTLINE], 0xf, &ol);
    }
    if (v[P_OUTLINE_STYLE]) {
      border_of(&c, v[P_OUTLINE_STYLE], 0xf, &ol);
    }
    float w = 3;
    if (v[P_OUTLINE_WIDTH]) {
      CSS_LEX lx = {.s = v[P_OUTLINE_WIDTH], .n = strlen(v[P_OUTLINE_WIDTH])};
      ctui_wm_css_skip_ws(&lx);
      ctui_wm_css_lex(&lx, &t);
      if (is_width(&c, &t, &w)) {
        for (int i = 0; i < 4; i++) {
          ol.px[i] = w;
        }
      }
    }
    for (int i = 0; i < 4; i++) {
      b->border[i] = ol.drawn[i] && ol.px[i] > 0;
      b->border_style[i] = b->border[i] ? (uint8_t)ol.drawn[i] : 0;
      float px = ol.px[i] + 0.5f;
      b->border_px[i] = b->border[i] ? (uint8_t)(px > 255 ? 255
                                                 : px < 1 ? 1
                                                          : px)
                                     : 0;
    }
    b->outline = b->border[0];
  }
  b->collapse =
      v[P_BORDER_COLLAPSE] && has_word(v[P_BORDER_COLLAPSE], "collapse");
  if (v[P_BORDER_RADIUS]) {
    CSS_LEX lx = {.s = v[P_BORDER_RADIUS], .n = strlen(v[P_BORDER_RADIUS])};
    float px;
    ctui_wm_css_skip_ws(&lx);
    ctui_wm_css_lex(&lx, &t);
    b->round = (t.type == CSS_PERCENT && t.num > 0) ||
               (ctui_wm_css_length(&t, font, m, &px) && px >= 2);
  }
  if (v[P_WIDTH]) {
    size_of(&c, v[P_WIDTH], &b->width);
  }
  if (v[P_HEIGHT]) {
    CSS_LEX lx = {.s = v[P_HEIGHT], .n = strlen(v[P_HEIGHT])};
    ctui_wm_css_skip_ws(&lx);
    ctui_wm_css_lex(&lx, &t);
    float px;
    int pct, is_auto;
    if (one(&c, &t, &px, &pct, &is_auto) && !is_auto && !pct && px >= 0) {
      b->hpx = (int16_t)(px > 30000 ? 30000 : px);
    }
  }
  if (v[P_MIN_WIDTH]) {
    size_of(&c, v[P_MIN_WIDTH], &b->min_width);
  }
  if (v[P_MAX_WIDTH]) {
    size_of(&c, v[P_MAX_WIDTH], &b->max_width);
  }
  /* flex: a row unless it says column; grid stacks its items (w3) */
  if (v[P_DISPLAY]) {
    if (has_word(v[P_DISPLAY], "flex")) {
      b->flow = CTUI_WM_CSS_FLEX_ROW;
    } else if (has_word(v[P_DISPLAY], "grid")) {
      b->flow = CTUI_WM_CSS_FLEX_COLUMN;
    }
  }
  const char *dir = v[P_FLEX_DIRECTION] ? v[P_FLEX_DIRECTION] : v[P_FLEX_FLOW];
  if (dir && b->flow == CTUI_WM_CSS_FLEX_ROW) {
    if (has_word(dir, "column") || has_word(dir, "column-reverse")) {
      b->flow = CTUI_WM_CSS_FLEX_COLUMN;
    }
    b->reverse =
        has_word(dir, "row-reverse") || has_word(dir, "column-reverse");
  }
  const char *wr = v[P_FLEX_WRAP] ? v[P_FLEX_WRAP] : v[P_FLEX_FLOW];
  if (wr) {
    b->wrap = has_word(wr, "wrap") || has_word(wr, "wrap-reverse");
  }
  if (v[P_GAP]) {
    int16_t g[4] = {0};
    sides(&c, v[P_GAP], g, NULL); /* row [column]: as top and right */
    b->gap[0] = g[CTUI_WM_CSS_TOP];
    b->gap[1] = g[CTUI_WM_CSS_RIGHT];
  }
  if (v[P_ROW_GAP]) {
    int16_t g[4] = {0};
    side(&c, v[P_ROW_GAP], CTUI_WM_CSS_TOP, g, NULL);
    b->gap[0] = g[CTUI_WM_CSS_TOP];
  }
  if (v[P_COLUMN_GAP]) {
    int16_t g[4] = {0};
    side(&c, v[P_COLUMN_GAP], CTUI_WM_CSS_LEFT, g, NULL);
    b->gap[1] = g[CTUI_WM_CSS_LEFT];
  }
  if (v[P_JUSTIFY_CONTENT]) {
    const char *j = v[P_JUSTIFY_CONTENT];
    b->justify =
        has_word(j, "center") ? CTUI_WM_CSS_JUSTIFY_CENTER
        : has_word(j, "flex-end") || has_word(j, "end") || has_word(j, "right")
            ? CTUI_WM_CSS_JUSTIFY_END
        : has_word(j, "space-between") ? CTUI_WM_CSS_JUSTIFY_BETWEEN
        : has_word(j, "space-around") || has_word(j, "space-evenly")
            ? CTUI_WM_CSS_JUSTIFY_AROUND
            : CTUI_WM_CSS_JUSTIFY_START;
  }
  if (v[P_ALIGN_ITEMS]) {
    const char *a = v[P_ALIGN_ITEMS];
    b->align = has_word(a, "center") ? CTUI_WM_CSS_ITEMS_CENTER
               : has_word(a, "flex-end") || has_word(a, "end")
                   ? CTUI_WM_CSS_ITEMS_END
                   : CTUI_WM_CSS_ITEMS_START;
  }
  if (v[P_FLEX]) {
    flex_of(&c, v[P_FLEX], b);
  }
  double num;
  if (v[P_FLEX_GROW] && number(v[P_FLEX_GROW], &num) && num >= 0) {
    b->grow = (float)num;
  }
  if (v[P_FLEX_SHRINK] && number(v[P_FLEX_SHRINK], &num) && num >= 0) {
    b->shrink = (float)num;
  }
  if (v[P_FLEX_BASIS]) {
    size_of(&c, v[P_FLEX_BASIS], &b->basis);
  }
  if (v[P_ORDER] && number(v[P_ORDER], &num)) {
    b->order = (int16_t)(num > 999 ? 999 : num < -999 ? -999 : num);
  }
}

/* --- rows of inline boxes --- */

/* 1 if inline box e is a box beside the others rather than text in its
 * line: it holds a block, or is given a width (one with text alone -- a
 * nav's links, a badge -- stays in its line) */
static int box_like(const CTUI_WM_DOM *d, const CTUI_WM_CSS_STYLES *st, int e) {
  if (st->box[e].width.v >= 0) {
    return 1;
  }
  for (int k = ctui_wm_dom_next(d, e, e, 0); k >= 0;
       k = ctui_wm_dom_next(d, k, e, st->el[k].gone)) {
    int dp = st->el[k].display;
    if (d->nodes[k].type == CTUI_WM_DOM_ELEM && !st->el[k].gone &&
        (dp == CTUI_WM_CSS_BLOCK || dp == CTUI_WM_CSS_LIST_ITEM ||
         dp == CTUI_WM_CSS_TABLE_PART)) {
      return 1;
    }
  }
  return 0;
}

static int blank(const char *s, size_t n) {
  for (size_t i = 0; i < n; i++) {
    if (s[i] != ' ' && s[i] != '\t' && s[i] != '\n' && s[i] != '\r' &&
        s[i] != '\f') {
      return 0;
    }
  }
  return 1;
}

void ctui_wm_css_inline_rows(const CTUI_WM_DOM *d, CTUI_WM_CSS_STYLES *st) {
  for (int p = 0; p < d->nnodes; p++) {
    const CTUI_WM_CSS_STYLE *ps = &st->el[p];
    if (d->nodes[p].type != CTUI_WM_DOM_ELEM || ps->gone ||
        (ps->display != CTUI_WM_CSS_BLOCK &&
         ps->display != CTUI_WM_CSS_LIST_ITEM) ||
        st->box[p].flow != CTUI_WM_CSS_FLOW) {
      continue;
    }
    /* all it shows inline boxes, at least two, one of them a box: only
     * white space between them (text or another inline beside them is
     * a line they're part of) */
    int n = 0, boxes = 0, first = -1;
    for (int k = d->nodes[p].first; k >= 0 && n >= 0; k = d->nodes[k].next) {
      const CTUI_WM_DOM_NODE *x = &d->nodes[k];
      if (x->type == CTUI_WM_DOM_TEXT) {
        n = blank(d->src + x->off, x->len) ? n : -1;
      } else if (x->type == CTUI_WM_DOM_ELEM && !st->el[k].gone) {
        if (!st->el[k].atomic || st->el[k].display != CTUI_WM_CSS_INLINE ||
            st->box[k].floated) {
          n = -1;
          break;
        }
        first = first < 0 ? k : first;
        boxes += !boxes && box_like(d, st, k);
        n++;
      }
    }
    if (n < 2 || !boxes) {
      continue;
    }
    CTUI_WM_CSS_BOX *b = &st->box[p];
    b->flow = CTUI_WM_CSS_FLEX_ROW;
    b->wrap = 1;
    b->reverse = 0;
    b->justify =
        ps->align == CTUI_WM_CSS_ALIGN_CENTER ? CTUI_WM_CSS_JUSTIFY_CENTER
        : ps->align == CTUI_WM_CSS_ALIGN_END  ? CTUI_WM_CSS_JUSTIFY_END
                                              : CTUI_WM_CSS_JUSTIFY_START;
    /* on their baselines, a box's being its last line's: their bottoms */
    int va = st->box[first].valign;
    b->align = va == CTUI_WM_CSS_VALIGN_TOP      ? CTUI_WM_CSS_ITEMS_START
               : va == CTUI_WM_CSS_VALIGN_MIDDLE ? CTUI_WM_CSS_ITEMS_CENTER
                                                 : CTUI_WM_CSS_ITEMS_END;
    for (int k = d->nodes[p].first; k >= 0; k = d->nodes[k].next) {
      if (d->nodes[k].type == CTUI_WM_DOM_ELEM && !st->el[k].gone) {
        st->el[k].display = CTUI_WM_CSS_BLOCK;
      }
    }
  }
}
