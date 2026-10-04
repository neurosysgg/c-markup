/* strcasecmp is POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/css_internal.h"

#include <math.h>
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

/* --- calc() and its kin: a length as px plus a percentage, or a number
 * --- */

typedef struct {
  CSS_LEX *lx;
  float font;
  const CTUI_WM_CSS_MEDIA *m;
} CALC;

static int calc_tok(CALC *q, CSS_TOK *t) {
  ctui_wm_css_skip_ws(q->lx);
  return ctui_wm_css_lex(q->lx, t);
}

static int calc_peek(CALC *q, CSS_TOK *t) {
  ctui_wm_css_skip_ws(q->lx);
  return ctui_wm_css_peek(q->lx, t);
}

static int calc_sum(CALC *q, CSS_CALC *v, int depth);

/* v's size for min() / max(): a percentage taken of the viewport (what
 * it's of isn't known here) */
static double calc_size(const CALC *q, const CSS_CALC *v) {
  return v->px + v->pct * q->m->width / 100;
}

/* a calc()-like function's arguments after its '(' (calc, min, max,
 * clamp), the ')' taken: 1 with *v */
static int calc_fn(CALC *q, const char *name, CSS_CALC *v, int depth) {
  CSS_CALC a[3];
  int n = 0, calc = !strcasecmp(name, "calc");
  CSS_TOK t;
  for (;;) {
    if (n == 3 || !calc_sum(q, &a[n], depth + 1) ||
        (n > 0 && a[n].num != a[0].num)) {
      return 0;
    }
    n++;
    int type = calc_tok(q, &t);
    if (type == CSS_RPAREN) {
      break;
    }
    if (type != CSS_COMMA || calc) {
      return 0;
    }
  }
  if (calc) {
    *v = a[0];
  } else if (!strcasecmp(name, "min") || !strcasecmp(name, "max")) {
    int mx = !strcasecmp(name, "max");
    *v = a[0];
    for (int i = 1; i < n; i++) {
      double d = calc_size(q, &a[i]) - calc_size(q, v);
      *v = (mx ? d > 0 : d < 0) ? a[i] : *v;
    }
  } else if (!strcasecmp(name, "clamp") && n == 3) {
    /* max(lo, min(v, hi)) */
    *v = calc_size(q, &a[1]) > calc_size(q, &a[2]) ? a[2] : a[1];
    *v = calc_size(q, &a[0]) > calc_size(q, v) ? a[0] : *v;
  } else {
    return 0;
  }
  return 1;
}

/* a number, a length, a percentage, ( ... ) or a calc()-like function */
static int calc_one(CALC *q, CSS_CALC *v, int depth) {
  CSS_TOK t;
  int type = calc_tok(q, &t);
  float px;
  *v = (CSS_CALC){0};
  if (depth > 16) {
    return 0;
  }
  if (type == CSS_NUMBER) {
    *v = (CSS_CALC){.px = t.num, .num = 1};
    return 1;
  }
  if (type == CSS_PERCENT) {
    v->pct = t.num;
    return 1;
  }
  if (type == CSS_LPAREN) {
    return calc_sum(q, v, depth + 1) && calc_tok(q, &t) == CSS_RPAREN;
  }
  if (type == CSS_FUNCTION) {
    char name[16];
    snprintf(name, sizeof name, "%s", t.v);
    return calc_fn(q, name, v, depth + 1);
  }
  if (type == CSS_DIMENSION && ctui_wm_css_length(&t, q->font, q->m, &px)) {
    v->px = px;
    return 1;
  }
  return 0;
}

/* products and quotients (one side a number; a number divides) */
static int calc_prod(CALC *q, CSS_CALC *v, int depth) {
  if (!calc_one(q, v, depth)) {
    return 0;
  }
  CSS_TOK t;
  while (calc_peek(q, &t) == CSS_DELIM && (t.delim == '*' || t.delim == '/')) {
    calc_tok(q, &t);
    CSS_CALC w;
    if (!calc_one(q, &w, depth) || (!v->num && !w.num) ||
        (t.delim == '/' && (!w.num || w.px == 0))) {
      return 0;
    }
    if (t.delim == '/') {
      v->px /= w.px;
      v->pct /= w.px;
    } else if (v->num) {
      /* a number times w: w scaled */
      double k = v->px;
      *v = w;
      v->px *= k;
      v->pct *= k;
    } else {
      v->px *= w.px;
      v->pct *= w.px;
    }
  }
  return 1;
}

/* sums and differences (of numbers, or of lengths) */
static int calc_sum(CALC *q, CSS_CALC *v, int depth) {
  if (!calc_prod(q, v, depth)) {
    return 0;
  }
  CSS_TOK t;
  while (calc_peek(q, &t) == CSS_DELIM && (t.delim == '+' || t.delim == '-')) {
    calc_tok(q, &t);
    CSS_CALC w;
    if (!calc_prod(q, &w, depth) || w.num != v->num) {
      return 0;
    }
    double s = t.delim == '+' ? 1 : -1;
    v->px += s * w.px;
    v->pct += s * w.pct;
  }
  return 1;
}

int ctui_wm_css_calc(CSS_LEX *lx, const char *name, float font,
                     const CTUI_WM_CSS_MEDIA *m, CSS_CALC *out) {
  CALC q = {.lx = lx, .font = font, .m = m};
  if (strcasecmp(name, "calc") && strcasecmp(name, "min") &&
      strcasecmp(name, "max") && strcasecmp(name, "clamp")) {
    return 0;
  }
  return calc_fn(&q, name, out, 0) && isfinite(out->px) && isfinite(out->pct);
}

int ctui_wm_css_length_of(const char *s, float font, const CTUI_WM_CSS_MEDIA *m,
                          float *out) {
  CSS_LEX lx = {.s = s, .n = strlen(s)};
  CSS_TOK t;
  ctui_wm_css_skip_ws(&lx);
  if (ctui_wm_css_lex(&lx, &t) != CSS_FUNCTION) {
    return ctui_wm_css_length(&t, font, m, out);
  }
  char name[16];
  snprintf(name, sizeof name, "%s", t.v);
  CSS_CALC v;
  if (!ctui_wm_css_calc(&lx, name, font, m, &v) || v.num || v.pct != 0) {
    return 0;
  }
  *out = (float)v.px;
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

/* a percentage kept to 0-1000 */
static float pct_of(double v) {
  return (float)(v < 0 ? 0 : v > 1000 ? 1000 : v);
}

/* one value of a side or a size at t (lx after it: a calc()'s arguments
 * taken): 1 if read -- *px, or *is_auto for auto, *pct for a percentage
 * (in *px; calc(100% - 2rem)'s px in *off, 0 without one) */
static int one(const CX *c, CSS_LEX *lx, const CSS_TOK *t, float *px, int *pct,
               int *is_auto, float *off) {
  *pct = 0;
  *is_auto = 0;
  *px = 0;
  if (off) {
    *off = 0;
  }
  if (t->type == CSS_IDENT && !strcasecmp(t->v, "auto")) {
    *is_auto = 1;
    return 1;
  }
  if (t->type == CSS_PERCENT) {
    *pct = 1;
    *px = pct_of(t->num);
    return 1;
  }
  if (t->type == CSS_FUNCTION) {
    char name[16];
    snprintf(name, sizeof name, "%s", t->v);
    CSS_CALC v;
    if (!ctui_wm_css_calc(lx, name, c->font, c->m, &v) ||
        (v.num && v.px != 0)) {
      return 0;
    }
    if (v.pct == 0) {
      *px = (float)v.px;
    } else {
      *pct = 1;
      *px = pct_of(v.pct);
      if (off) {
        *off = (float)v.px;
      }
    }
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
    if (!one(c, &lx, &t, &v[n], &pct, &is_auto, NULL)) {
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
  if (!one(c, &lx, &t, &px, &pct, &is_auto, NULL)) {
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
    if (!one(c, &lx, &t, &v[n], &pct, &is_auto, NULL)) {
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
    if (!one(c, &lx, &t, &px, &pct, &is_auto, NULL)) {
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
  float px, off;
  int pct, is_auto;
  if (one(c, &lx, &t, &px, &pct, &is_auto, &off) && !is_auto && px >= 0) {
    *z = (CTUI_WM_CSS_SIZE){.v = pct ? (int16_t)px : cells(px, 1),
                            .pct = (uint8_t)pct,
                            .off = cells(off, 1)};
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
  b->contains =
      (uint8_t)((v[P_OVERFLOW] && !has_word(v[P_OVERFLOW], "visible")) ||
                (v[P_DISPLAY] && has_word(v[P_DISPLAY], "flow-root")));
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
    if (one(&c, &lx, &t, &px, &pct, &is_auto, NULL) && !is_auto && !pct &&
        px >= 0) {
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
  ctui_wm_css_grid_item(v, b);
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

/* 1 if all p shows are floats to the left, at least two of them, only
 * white space between them */
static int left_floats(const CTUI_WM_DOM *d, const CTUI_WM_CSS_STYLES *st,
                       int p) {
  int n = 0;
  for (int k = d->nodes[p].first; k >= 0; k = d->nodes[k].next) {
    const CTUI_WM_DOM_NODE *x = &d->nodes[k];
    if (x->type == CTUI_WM_DOM_TEXT) {
      size_t tn;
      const char *tx = ctui_wm_dom_chars(d, k, &tn);
      if (!blank(tx, tn)) {
        return 0;
      }
    } else if (x->type == CTUI_WM_DOM_ELEM && !st->el[k].gone) {
      if (st->box[k].floated != CTUI_WM_CSS_FLOAT_LEFT) {
        return 0;
      }
      n++;
    }
  }
  return n >= 2;
}

/* a block holding only floats to the left (a forum's pager, an old nav's
 * links, two floated columns): they're a row, so a flex row wrapping as
 * the floats would. Laid out as floats they'd go one under another and
 * on beside what follows. Not to the right: those go from the right,
 * the first outermost, but stack in order once each is a line (PunBB's
 * post and its footer, both 100% wide). */
static void float_rows(const CTUI_WM_DOM *d, CTUI_WM_CSS_STYLES *st) {
  for (int p = 0; p < d->nnodes; p++) {
    const CTUI_WM_CSS_STYLE *ps = &st->el[p];
    if (d->nodes[p].type != CTUI_WM_DOM_ELEM || ps->gone ||
        (ps->display != CTUI_WM_CSS_BLOCK &&
         ps->display != CTUI_WM_CSS_LIST_ITEM) ||
        st->box[p].flow != CTUI_WM_CSS_FLOW) {
      continue;
    }
    if (!left_floats(d, st, p)) {
      continue;
    }
    CTUI_WM_CSS_BOX *b = &st->box[p];
    b->flow = CTUI_WM_CSS_FLEX_ROW;
    b->wrap = 1;
    b->reverse = 0;
    b->justify = CTUI_WM_CSS_JUSTIFY_START;
    b->align = CTUI_WM_CSS_ITEMS_START;
    /* wider than its parent: the parent is a window scrolled along it
     * (XenForo's pager, 20000em in 132px); the whole row shows instead */
    int up = d->nodes[p].parent;
    CTUI_WM_CSS_SIZE *uw = up > 0 ? &st->box[up].width : NULL;
    if (uw && uw->v >= 0 && !uw->pct && b->width.v > uw->v && !b->width.pct) {
      *uw = (CTUI_WM_CSS_SIZE){.v = -1};
      b->width = (CTUI_WM_CSS_SIZE){.v = -1};
    }
    for (int k = d->nodes[p].first; k >= 0; k = d->nodes[k].next) {
      if (d->nodes[k].type == CTUI_WM_DOM_ELEM && !st->el[k].gone) {
        st->box[k].floated = 0;
        st->el[k].display = CTUI_WM_CSS_BLOCK;
      }
    }
  }
}

void ctui_wm_css_inline_rows(const CTUI_WM_DOM *d, CTUI_WM_CSS_STYLES *st) {
  float_rows(d, st);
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
        size_t tn;
        const char *tx = ctui_wm_dom_chars(d, k, &tn);
        n = blank(tx, tn) ? n : -1;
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

/* --- grids (w3) --- */

uint32_t ctui_wm_css_name_hash(const char *s) {
  uint32_t h = 2166136261u;
  for (; *s; s++) {
    h = (h ^ (unsigned char)*s) * 16777619u;
  }
  return h ? h : 1;
}

/* a line name n at line (1 the first) kept in g, as itself and, ending in
 * -start / -end, as the start / end of what it names */
static void line_name(CTUI_WM_CSS_GRID *g, const char *n, int line) {
  size_t len = strlen(n);
  for (int k = 0; k < 2 && g->nlines < CTUI_WM_CSS_GRID_LINES; k++) {
    const char *suf = k ? "-end" : "-start";
    size_t sl = strlen(suf);
    if (len > sl && !strcasecmp(n + len - sl, suf)) {
      char base[128];
      snprintf(base, sizeof base, "%.*s", (int)(len - sl), n);
      g->lines[g->nlines].name = ctui_wm_css_name_hash(base);
      g->lines[g->nlines].line = (uint8_t)line;
      g->lines[g->nlines++].kind = (uint8_t)(k + 1);
    }
  }
  if (g->nlines < CTUI_WM_CSS_GRID_LINES) {
    g->lines[g->nlines].name = ctui_wm_css_name_hash(n);
    g->lines[g->nlines].line = (uint8_t)line;
    g->lines[g->nlines++].kind = 0;
  }
}

/* one track size at t (lx after it): *v, *off and *kind
 * (CTUI_WM_CSS_TRACK_*): 1 if read */
static int track_size(const CX *c, CSS_LEX *lx, const CSS_TOK *t, int16_t *v,
                      int16_t *off, uint8_t *kind) {
  float px, o;
  int pct, is_auto;
  *off = 0;
  if (t->type == CSS_FUNCTION) {
    /* calc(): a length, or a percentage and columns more */
    if (!one(c, lx, t, &px, &pct, &is_auto, &o) || px < 0) {
      return 0;
    }
    *v = pct ? (int16_t)(px > 100 ? 100 : px) : cells(px, 1);
    *off = pct ? cells(o, 1) : 0;
    *kind = pct ? CTUI_WM_CSS_TRACK_PCT : CTUI_WM_CSS_TRACK_CELLS;
  } else if (t->type == CSS_DIMENSION && !strcasecmp(t->unit, "fr")) {
    double f = t->num < 0 ? 0 : t->num > 300 ? 300 : t->num;
    *v = (int16_t)(f * 100 + 0.5);
    *kind = CTUI_WM_CSS_TRACK_FR;
  } else if (t->type == CSS_IDENT &&
             (!strcasecmp(t->v, "auto") || !strcasecmp(t->v, "max-content"))) {
    *v = 0;
    *kind = CTUI_WM_CSS_TRACK_AUTO;
  } else if (t->type == CSS_IDENT && !strcasecmp(t->v, "min-content")) {
    *v = 0;
    *kind = CTUI_WM_CSS_TRACK_MIN;
  } else if (t->type == CSS_PERCENT) {
    *v = (int16_t)(t->num < 0 ? 0 : t->num > 100 ? 100 : t->num);
    *kind = CTUI_WM_CSS_TRACK_PCT;
  } else if (ctui_wm_css_length(t, c->font, c->m, &px) && px >= 0) {
    *v = cells(px, 1);
    *kind = CTUI_WM_CSS_TRACK_CELLS;
  } else {
    return 0;
  }
  return 1;
}

/* a track from a size: an fr's least is its content's, a min-content's
 * most its widest word */
static CTUI_WM_CSS_TRACK track_of(int16_t v, int16_t off, uint8_t kind) {
  CTUI_WM_CSS_TRACK k = {.lo = v,
                         .hi = v,
                         .lo_off = off,
                         .hi_off = off,
                         .lo_kind = kind,
                         .hi_kind = kind};
  if (kind == CTUI_WM_CSS_TRACK_FR || kind == CTUI_WM_CSS_TRACK_MIN) {
    k.lo = k.lo_off = 0;
    k.lo_kind = CTUI_WM_CSS_TRACK_AUTO;
  }
  return k;
}

/* the next token that isn't white space */
static int next_tok(CSS_LEX *lx, CSS_TOK *t) {
  int ty;
  while ((ty = ctui_wm_css_lex(lx, t)) == CSS_WS) {
  }
  return ty;
}

/* a function's arguments skipped to its ')' */
static void skip_args(CSS_LEX *lx) {
  CSS_TOK t;
  for (int depth = 1, ty;
       depth > 0 && (ty = ctui_wm_css_lex(lx, &t)) != CSS_EOF;) {
    depth += ty == CSS_FUNCTION || ty == CSS_LPAREN ? 1
             : ty == CSS_RPAREN                     ? -1
                                                    : 0;
  }
}

/* tracks from lx into g up to its end or a ')' (inside repeat()): 0, or
 * -1 for what isn't read (subgrid, masonry) */
static int tracks(const CX *c, CSS_LEX *lx, CTUI_WM_CSS_GRID *g, int depth) {
  CSS_TOK t;
  for (int ty; (ty = next_tok(lx, &t)) != CSS_EOF;) {
    if (ty == CSS_RPAREN) {
      return depth > 0 ? 0 : -1;
    }
    if (ty == CSS_LBRACK) {
      /* [names]: of the line before the next track */
      while ((ty = next_tok(lx, &t)) != CSS_EOF && ty != CSS_RBRACK) {
        if (ty == CSS_IDENT) {
          line_name(g, t.v, g->n + 1);
        }
      }
      continue;
    }
    CTUI_WM_CSS_TRACK k;
    if (ty == CSS_FUNCTION && !strcasecmp(t.v, "minmax")) {
      CSS_TOK a, b;
      int16_t lv, hv, lo, ho;
      uint8_t lk, hk;
      if (!track_size(c, lx, (next_tok(lx, &a), &a), &lv, &lo, &lk) ||
          next_tok(lx, &t) != CSS_COMMA ||
          !track_size(c, lx, (next_tok(lx, &b), &b), &hv, &ho, &hk) ||
          next_tok(lx, &t) != CSS_RPAREN) {
        return -1;
      }
      /* a share as the least is its content's */
      k = (CTUI_WM_CSS_TRACK){.lo = lk == CTUI_WM_CSS_TRACK_FR ? 0 : lv,
                              .hi = hv,
                              .lo_off = lo,
                              .hi_off = ho,
                              .lo_kind = lk == CTUI_WM_CSS_TRACK_FR ||
                                                 lk == CTUI_WM_CSS_TRACK_MIN
                                             ? CTUI_WM_CSS_TRACK_AUTO
                                             : lk,
                              .hi_kind = hk};
    } else if (ty == CSS_FUNCTION && !strcasecmp(t.v, "fit-content")) {
      skip_args(lx);
      k = track_of(0, 0, CTUI_WM_CSS_TRACK_AUTO);
    } else if (ty == CSS_FUNCTION && !strcasecmp(t.v, "repeat") && depth == 0) {
      int times = 0, fill = 0;
      if (next_tok(lx, &t) == CSS_NUMBER && t.num >= 1) {
        times = t.num > CTUI_WM_CSS_TRACKS ? CTUI_WM_CSS_TRACKS : (int)t.num;
      } else if (t.type == CSS_IDENT && !strcasecmp(t.v, "auto-fill")) {
        fill = 1;
      } else if (t.type == CSS_IDENT && !strcasecmp(t.v, "auto-fit")) {
        fill = 2;
      }
      CTUI_WM_CSS_GRID in = {0};
      if ((!times && !fill) || next_tok(lx, &t) != CSS_COMMA ||
          tracks(c, lx, &in, 1) != 0 || in.n == 0) {
        return -1;
      }
      if (fill) {
        /* the pattern is the grid (tracks beside it are dropped) */
        *g = in;
        g->fill = (uint8_t)fill;
        g->nlines = 0;
        continue;
      }
      for (int r = 0; r < times && g->n < CTUI_WM_CSS_TRACKS; r++) {
        for (int i = 0; i < in.n && g->n < CTUI_WM_CSS_TRACKS; i++) {
          g->t[g->n++] = in.t[i];
        }
      }
      continue;
    } else {
      int16_t v, off;
      uint8_t kind;
      if (!track_size(c, lx, &t, &v, &off, &kind)) {
        return -1;
      }
      k = track_of(v, off, kind);
    }
    if (g->n < CTUI_WM_CSS_TRACKS && !g->fill) {
      g->t[g->n++] = k;
    }
  }
  return depth > 0 ? -1 : 0;
}

/* s's part after its '/' at the top (grid-template's, grid's columns),
 * NULL if it has none */
static const char *after_slash(const char *s) {
  CSS_LEX lx = {.s = s, .n = strlen(s)};
  CSS_TOK t;
  for (int depth = 0, ty; (ty = ctui_wm_css_lex(&lx, &t)) != CSS_EOF;) {
    depth += ty == CSS_FUNCTION || ty == CSS_LPAREN ? 1
             : ty == CSS_RPAREN                     ? -1
                                                    : 0;
    if (ty == CSS_DELIM && t.delim == '/' && depth == 0) {
      return s + t.end;
    }
  }
  return NULL;
}

/* the line of g's that name's kind of line is on (row: between rows),
 * NULL if none */
static CTUI_WM_CSS_GRID_LINE *line_of(CTUI_WM_CSS_GRID *g, uint32_t name,
                                      int kind, int row) {
  for (int i = 0; i < g->nlines; i++) {
    if (g->lines[i].name == name && g->lines[i].kind == kind &&
        g->lines[i].row == row) {
      return &g->lines[i];
    }
  }
  return NULL;
}

/* grid-template-areas' strings ("head head" "side main"): its columns
 * (the first row's), each area's start and end lines named in g, those
 * between columns and those between rows; *rows how many strings */
static int areas(const char *s, CTUI_WM_CSS_GRID *g, int *rows) {
  CSS_LEX lx = {.s = s, .n = strlen(s)};
  CSS_TOK t;
  int cols = 0;
  *rows = 0;
  while (ctui_wm_css_lex(&lx, &t) != CSS_EOF) {
    if (t.type != CSS_STRING) {
      continue;
    }
    CSS_LEX in = {.s = t.v, .n = strlen(t.v)};
    CSS_TOK w;
    int col = 0, row = ++*rows;
    char prev[128] = "";
    while (next_tok(&in, &w) != CSS_EOF) {
      col++;
      const char *nm = w.type == CSS_IDENT ? w.v : "";
      if (!nm[0] || !strcmp(nm, prev)) {
        CTUI_WM_CSS_GRID_LINE *end =
            nm[0] ? line_of(g, ctui_wm_css_name_hash(nm), 2, 0) : NULL;
        if (end && end->line == col) {
          end->line = (uint8_t)(col + 1); /* the area goes on: its end moves */
        }
        snprintf(prev, sizeof prev, "%s", nm);
        continue;
      }
      snprintf(prev, sizeof prev, "%s", nm);
      uint32_t h = ctui_wm_css_name_hash(nm);
      CTUI_WM_CSS_GRID_LINE *below = line_of(g, h, 2, 1);
      if (below) {
        /* an area seen in a row above: it goes on down */
        below->line = (uint8_t)(row + 1);
        continue;
      }
      if (g->nlines + 4 > CTUI_WM_CSS_GRID_LINES) {
        continue;
      }
      g->lines[g->nlines++] = (CTUI_WM_CSS_GRID_LINE){h, (uint8_t)col, 1, 0};
      g->lines[g->nlines++] =
          (CTUI_WM_CSS_GRID_LINE){h, (uint8_t)(col + 1), 2, 0};
      g->lines[g->nlines++] = (CTUI_WM_CSS_GRID_LINE){h, (uint8_t)row, 1, 1};
      g->lines[g->nlines++] =
          (CTUI_WM_CSS_GRID_LINE){h, (uint8_t)(row + 1), 2, 1};
    }
    cols = cols ? cols : col;
  }
  return cols;
}

/* s's part before its '/' at the top (grid-template's rows), in out */
static void before_slash(const char *s, char *out, size_t cap) {
  const char *after = after_slash(s);
  size_t n = after ? (size_t)(after - s - 1) : strlen(s);
  snprintf(out, cap, "%.*s", (int)n, s);
}

/* grid-template-rows' (or grid-template's rows') count and line names
 * into g; sizes aren't kept, strings (areas) not read here */
static void row_tracks(const CX *c, const char *s, CTUI_WM_CSS_GRID *g) {
  if (strchr(s, '"') || strchr(s, '\'') || has_word(s, "auto-flow")) {
    return;
  }
  CTUI_WM_CSS_GRID r = {0};
  CSS_LEX lx = {.s = s, .n = strlen(s)};
  if (tracks(c, &lx, &r, 0) != 0 || r.fill) {
    return;
  }
  g->nrows = r.n > g->nrows ? r.n : g->nrows;
  for (int i = 0; i < r.nlines && g->nlines < CTUI_WM_CSS_GRID_LINES; i++) {
    g->lines[g->nlines] = r.lines[i];
    g->lines[g->nlines++].row = 1;
  }
}

int ctui_wm_css_grid(const char *const *v, float font,
                     const CTUI_WM_CSS_MEDIA *m, CTUI_WM_CSS_GRID *g) {
  memset(g, 0, sizeof *g);
  if (!v[P_DISPLAY] || !has_word(v[P_DISPLAY], "grid")) {
    return 0;
  }
  CX c = {.font = font, .m = m};
  const char *cols = v[P_GRID_TEMPLATE_COLUMNS];
  const char *tmpl = v[P_GRID_TEMPLATE] ? v[P_GRID_TEMPLATE] : v[P_GRID];
  if (!cols && tmpl) {
    /* rows / columns ("auto-flow" there: no columns of its own) */
    cols = after_slash(tmpl);
    if (cols && has_word(cols, "auto-flow")) {
      cols = NULL;
    }
  }
  const char *ar = v[P_GRID_TEMPLATE_AREAS] ? v[P_GRID_TEMPLATE_AREAS] : tmpl;
  int rows = 0;
  int from_areas = ar ? areas(ar, g, &rows) : 0;
  if (cols) {
    CSS_LEX lx = {.s = cols, .n = strlen(cols)};
    if (tracks(&c, &lx, g, 0) != 0) {
      return 0;
    }
  }
  /* the rows: the areas' strings, and those said (their names) */
  g->nrows = (uint8_t)(rows < 64 ? rows : 64);
  if (v[P_GRID_TEMPLATE_ROWS]) {
    row_tracks(&c, v[P_GRID_TEMPLATE_ROWS], g);
  } else if (tmpl && after_slash(tmpl)) {
    char r[512];
    before_slash(tmpl, r, sizeof r);
    row_tracks(&c, r, g);
  }
  if (!cols && from_areas > 1) {
    /* columns from the areas alone: shares alike */
    for (int i = 0; i < from_areas && i < CTUI_WM_CSS_TRACKS; i++) {
      g->t[g->n++] = track_of(100, 0, CTUI_WM_CSS_TRACK_FR);
    }
  }
  return g->fill || g->n > 1;
}

/* one grid line (grid-column-start's, -end's): a number (*line, negative
 * from the end), span N (*span), a name (*name's hash); auto none */
static void grid_line(const char *s, size_t n, int8_t *line, uint8_t *span,
                      uint32_t *name) {
  CSS_LEX lx = {.s = s, .n = n};
  CSS_TOK t;
  int spanned = 0;
  for (int ty; (ty = next_tok(&lx, &t)) != CSS_EOF;) {
    if (ty == CSS_IDENT && !strcasecmp(t.v, "span")) {
      spanned = 1;
    } else if (ty == CSS_NUMBER && t.num != 0) {
      int k = t.num > 64 ? 64 : t.num < -64 ? -64 : (int)t.num;
      if (spanned) {
        *span = (uint8_t)(k > 0 ? k : 1);
      } else {
        *line = (int8_t)k;
      }
    } else if (ty == CSS_IDENT && strcasecmp(t.v, "auto")) {
      *name = ctui_wm_css_name_hash(t.v);
      *span = spanned ? (uint8_t)(*span ? *span : 1) : *span;
    }
  }
}

/* s's top-level parts split at '/' into at[0..max): their count */
static int slashes(const char *s, const char **at, size_t *len, int max) {
  CSS_LEX lx = {.s = s, .n = strlen(s)};
  CSS_TOK t;
  int k = 0;
  size_t from = 0;
  for (int depth = 0, ty; (ty = ctui_wm_css_lex(&lx, &t)) != CSS_EOF;) {
    depth += ty == CSS_FUNCTION || ty == CSS_LPAREN ? 1
             : ty == CSS_RPAREN                     ? -1
                                                    : 0;
    if (ty == CSS_DELIM && t.delim == '/' && depth == 0 && k < max) {
      at[k] = s + from;
      len[k++] = t.start - from;
      from = t.end;
    }
  }
  if (k < max) {
    at[k] = s + from;
    len[k++] = strlen(s) - from;
  }
  return k;
}

void ctui_wm_css_grid_item(const char *const *v, CTUI_WM_CSS_BOX *b) {
  const char *at[4];
  size_t len[4];
  if (v[P_GRID_AREA]) {
    /* row-start / column-start / row-end / column-end, or one name for
     * all four; an end left out is its start's name, if a name */
    int k = slashes(v[P_GRID_AREA], at, len, 4);
    grid_line(at[0], len[0], &b->row_start, &b->row_span, &b->row_name[0]);
    if (k >= 3) {
      grid_line(at[2], len[2], &b->row_end, &b->row_span, &b->row_name[1]);
    } else {
      b->row_name[1] = b->row_name[0];
    }
    if (k == 1) {
      b->col_name[0] = b->col_name[1] = b->row_name[0];
    } else {
      grid_line(at[1], len[1], &b->col_start, &b->col_span, &b->col_name[0]);
      if (k >= 4) {
        grid_line(at[3], len[3], &b->col_end, &b->col_span, &b->col_name[1]);
      } else {
        b->col_name[1] = b->col_name[0];
      }
    }
  }
  if (v[P_GRID_ROW]) {
    int k = slashes(v[P_GRID_ROW], at, len, 2);
    b->row_start = b->row_end = 0;
    b->row_span = 0;
    b->row_name[0] = b->row_name[1] = 0;
    grid_line(at[0], len[0], &b->row_start, &b->row_span, &b->row_name[0]);
    if (k == 2) {
      grid_line(at[1], len[1], &b->row_end, &b->row_span, &b->row_name[1]);
    } else {
      b->row_name[1] = b->row_name[0];
    }
  }
  if (v[P_GRID_ROW_START]) {
    grid_line(v[P_GRID_ROW_START], strlen(v[P_GRID_ROW_START]), &b->row_start,
              &b->row_span, &b->row_name[0]);
  }
  if (v[P_GRID_ROW_END]) {
    grid_line(v[P_GRID_ROW_END], strlen(v[P_GRID_ROW_END]), &b->row_end,
              &b->row_span, &b->row_name[1]);
  }
  if (v[P_GRID_COLUMN]) {
    int k = slashes(v[P_GRID_COLUMN], at, len, 2);
    b->col_start = b->col_end = 0;
    b->col_span = 0;
    b->col_name[0] = b->col_name[1] = 0;
    grid_line(at[0], len[0], &b->col_start, &b->col_span, &b->col_name[0]);
    if (k == 2) {
      grid_line(at[1], len[1], &b->col_end, &b->col_span, &b->col_name[1]);
    } else {
      b->col_name[1] = b->col_name[0];
    }
  }
  if (v[P_GRID_COLUMN_START]) {
    grid_line(v[P_GRID_COLUMN_START], strlen(v[P_GRID_COLUMN_START]),
              &b->col_start, &b->col_span, &b->col_name[0]);
  }
  if (v[P_GRID_COLUMN_END]) {
    grid_line(v[P_GRID_COLUMN_END], strlen(v[P_GRID_COLUMN_END]), &b->col_end,
              &b->col_span, &b->col_name[1]);
  }
}
