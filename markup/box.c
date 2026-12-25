/* strcasecmp is POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/css_internal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

/* The box's values (css.h, CMARKUP_CSS_BOX): padding, margins, borders,
 * widths and flex from the words the cascade kept, in cells. A column is
 * 8 px and a line 16 px (the viewport @media is told about); what comes
 * to under 3/4 of one is nothing, so the 4 px paddings of buttons and
 * badges don't cost a column each. */

int cmarkup_css_length(const CSS_TOK *token, float font,
                       const CMARKUP_CSS_MEDIA *media, float *out) {
  if (token->type == CSS_NUMBER && token->num == 0) {
    *out = 0;
    return 1;
  }

  if (token->type != CSS_DIMENSION) {
    return 0;
  }

  double number = token->num;
  const char *unit = token->unit;

  if (!strcasecmp(unit, "px")) {
    *out = (float)number;
  }

  else if (!strcasecmp(unit, "em")) {
    *out = (float)(number * font);
  }

  else if (!strcasecmp(unit, "rem")) {
    *out = (float)(number * 16);
  }

  else if (!strcasecmp(unit, "pt")) {
    *out = (float)(number * 4 / 3);
  }

  else if (!strcasecmp(unit, "vw")) {
    *out = (float)(number * media->width / 100);
  }

  else if (!strcasecmp(unit, "vh")) {
    *out = (float)(number * media->height / 100);
  }

  else if (!strcasecmp(unit, "ex") || !strcasecmp(unit, "ch")) {
    *out = (float)(number * font / 2);
  }

  else {
    return 0;
  }

  return 1;
}

/* --- calc() and its kin: a length as px plus a percentage, or a number
 * --- */

typedef struct {
  CSS_LEX *lx;
  float font;
  const CMARKUP_CSS_MEDIA *m;
} CALC;

static int calc_tok(CALC *calc, CSS_TOK *token) {
  cmarkup_css_skip_ws(calc->lx);
  return cmarkup_css_lex(calc->lx, token);
}

static int calc_peek(CALC *calc, CSS_TOK *token) {
  cmarkup_css_skip_ws(calc->lx);
  return cmarkup_css_peek(calc->lx, token);
}

static int calc_sum(CALC *calc, CSS_CALC *value, int depth);

/* value's size for min() / max(): a percentage taken of the viewport (what
 * it's of isn't known here) */
static double calc_size(const CALC *calc, const CSS_CALC *value) {
  return value->px + value->pct * calc->m->width / 100;
}

/* a calc()-like function's arguments after its '(' (calc, min, max,
 * clamp), the ')' taken: 1 with *value */
static int calc_fn(CALC *calc, const char *name, CSS_CALC *value, int depth) {
  CSS_CALC args[3];
  int nargs = 0;
  int is_calc = !strcasecmp(name, "calc");
  CSS_TOK token;

  for (;;) {
    if (nargs == 3 || !calc_sum(calc, &args[nargs], depth + 1) ||
        (nargs > 0 && args[nargs].num != args[0].num)) {
      return 0;
    }

    nargs++;
    int type = calc_tok(calc, &token);

    if (type == CSS_RPAREN) {
      break;
    }

    if (type != CSS_COMMA || is_calc) {
      return 0;
    }
  }

  if (is_calc) {
    *value = args[0];
  }

  else if (!strcasecmp(name, "min") || !strcasecmp(name, "max")) {
    int is_max = !strcasecmp(name, "max");
    *value = args[0];

    for (int i = 1; i < nargs; i++) {
      double diff = calc_size(calc, &args[i]) - calc_size(calc, value);
      *value = (is_max ? diff > 0 : diff < 0) ? args[i] : *value;
    }
  }

  else if (!strcasecmp(name, "clamp") && nargs == 3) {
    /* max(lo, min(v, hi)) */
    *value = calc_size(calc, &args[1]) > calc_size(calc, &args[2]) ? args[2]
                                                                   : args[1];
    *value =
        calc_size(calc, &args[0]) > calc_size(calc, value) ? args[0] : *value;
  }

  else {
    return 0;
  }

  return 1;
}

/* a number, a length, a percentage, ( ... ) or a calc()-like function */
static int calc_one(CALC *calc, CSS_CALC *value, int depth) {
  CSS_TOK token;
  int type = calc_tok(calc, &token);
  float px;

  *value = (CSS_CALC){0};
  if (depth > 16) {
    return 0;
  }

  if (type == CSS_NUMBER) {
    *value = (CSS_CALC){.px = token.num, .num = 1};
    return 1;
  }

  if (type == CSS_PERCENT) {
    value->pct = token.num;
    return 1;
  }

  if (type == CSS_LPAREN) {
    return calc_sum(calc, value, depth + 1) &&
           calc_tok(calc, &token) == CSS_RPAREN;
  }

  if (type == CSS_FUNCTION) {
    char name[16];
    snprintf(name, sizeof name, "%s", token.v);
    return calc_fn(calc, name, value, depth + 1);
  }

  if (type == CSS_DIMENSION &&
      cmarkup_css_length(&token, calc->font, calc->m, &px)) {
    value->px = px;
    return 1;
  }

  return 0;
}

/* products and quotients (one side a number; a number divides) */
static int calc_prod(CALC *calc, CSS_CALC *value, int depth) {
  if (!calc_one(calc, value, depth)) {
    return 0;
  }

  CSS_TOK token;
  while (calc_peek(calc, &token) == CSS_DELIM &&
         (token.delim == '*' || token.delim == '/')) {
    calc_tok(calc, &token);
    CSS_CALC operand;

    if (!calc_one(calc, &operand, depth) || (!value->num && !operand.num) ||
        (token.delim == '/' && (!operand.num || operand.px == 0))) {
      return 0;
    }

    if (token.delim == '/') {
      value->px /= operand.px;
      value->pct /= operand.px;
    }

    else if (value->num) {
      /* a number times operand: that one scaled */
      double factor = value->px;
      *value = operand;
      value->px *= factor;
      value->pct *= factor;
    }

    else {
      value->px *= operand.px;
      value->pct *= operand.px;
    }
  }

  return 1;
}

/* sums and differences (of numbers, or of lengths) */
static int calc_sum(CALC *calc, CSS_CALC *value, int depth) {
  if (!calc_prod(calc, value, depth)) {
    return 0;
  }

  CSS_TOK token;
  while (calc_peek(calc, &token) == CSS_DELIM &&
         (token.delim == '+' || token.delim == '-')) {
    calc_tok(calc, &token);
    CSS_CALC operand;

    if (!calc_prod(calc, &operand, depth) || operand.num != value->num) {
      return 0;
    }

    double sign = token.delim == '+' ? 1 : -1;
    value->px += sign * operand.px;
    value->pct += sign * operand.pct;
  }

  return 1;
}

int cmarkup_css_calc(CSS_LEX *lex, const char *name, float font,
                     const CMARKUP_CSS_MEDIA *media, CSS_CALC *out) {
  CALC calc = {.lx = lex, .font = font, .m = media};
  if (strcasecmp(name, "calc") && strcasecmp(name, "min") &&
      strcasecmp(name, "max") && strcasecmp(name, "clamp")) {
    return 0;
  }

  return calc_fn(&calc, name, out, 0) && isfinite(out->px) &&
         isfinite(out->pct);
}

int cmarkup_css_length_of(const char *text, float font,
                          const CMARKUP_CSS_MEDIA *media, float *out) {
  CSS_LEX lex = {.s = text, .n = strlen(text)};
  CSS_TOK token;

  cmarkup_css_skip_ws(&lex);
  if (cmarkup_css_lex(&lex, &token) != CSS_FUNCTION) {
    return cmarkup_css_length(&token, font, media, out);
  }

  char name[16];
  snprintf(name, sizeof name, "%s", token.v);
  CSS_CALC value;

  if (!cmarkup_css_calc(&lex, name, font, media, &value) || value.num ||
      value.pct != 0) {
    return 0;
  }

  *out = (float)value.px;
  return 1;
}

/* px as columns (horizontal) or lines */
static int16_t cells(float px, int horizontal) {
  float unit = horizontal ? 8 : 16;
  float ncells = px / unit + (px < 0 ? -0.25f : 0.25f);

  ncells = ncells > 2000 ? 2000 : ncells < -2000 ? -2000 : ncells;
  return (int16_t)ncells;
}

typedef struct {
  float font;
  const CMARKUP_CSS_MEDIA *m;
} CX;

/* a percentage kept to 0-1000 */
static float pct_of(double value) {
  return (float)(value < 0 ? 0 : value > 1000 ? 1000 : value);
}

/* one value of a side or a size at token (lex after it: a calc()'s arguments
 * taken): 1 if read -- *px, or *is_auto for auto, *pct for a percentage
 * (in *px; calc(100% - 2rem)'s px in *off, 0 without one) */
static int one(const CX *ctx, CSS_LEX *lex, const CSS_TOK *token, float *px,
               int *pct, int *is_auto, float *off) {
  *pct = 0;
  *is_auto = 0;
  *px = 0;

  if (off) {
    *off = 0;
  }

  if (token->type == CSS_IDENT && !strcasecmp(token->v, "auto")) {
    *is_auto = 1;
    return 1;
  }

  if (token->type == CSS_PERCENT) {
    *pct = 1;
    *px = pct_of(token->num);
    return 1;
  }

  if (token->type == CSS_FUNCTION) {
    char name[16];
    snprintf(name, sizeof name, "%s", token->v);
    CSS_CALC value;

    if (!cmarkup_css_calc(lex, name, ctx->font, ctx->m, &value) ||
        (value.num && value.px != 0)) {
      return 0;
    }

    if (value.pct == 0) {
      *px = (float)value.px;
    }

    else {
      *pct = 1;
      *px = pct_of(value.pct);

      if (off) {
        *off = (float)value.px;
      }
    }

    return 1;
  }

  return cmarkup_css_length(token, ctx->font, ctx->m, px);
}

/* the side's px as columns (left, right) or lines */
static int16_t side_cells(float px, int side) {
  return cells(px, side == CMARKUP_CSS_LEFT || side == CMARKUP_CSS_RIGHT);
}

/* padding / margin's 1-4 values into out[4] (percentages: nothing; auto
 * margins' sides into *autos) */
static void sides(const CX *ctx, const char *text, int16_t *out,
                  uint8_t *autos) {
  CSS_LEX lex = {.s = text, .n = strlen(text)};
  CSS_TOK token;
  float lengths[4];
  int was_auto[4];
  int count = 0;

  while (count < 4 && cmarkup_css_lex(&lex, &token) != CSS_EOF) {
    if (token.type == CSS_WS) {
      continue;
    }

    int pct;
    int is_auto;

    if (!one(ctx, &lex, &token, &lengths[count], &pct, &is_auto, NULL)) {
      return; /* calc(), a keyword: the whole value unread */
    }

    lengths[count] = pct ? 0 : lengths[count];
    was_auto[count++] = is_auto;
  }

  /* 1: all; 2: vertical, horizontal; 3: top, horizontal, bottom */
  static const int value_at[5][4] = {
      {0}, {0, 0, 0, 0}, {0, 1, 0, 1}, {0, 1, 2, 1}, {0, 1, 2, 3}};
  if (count == 0) {
    return;
  }

  for (int i = 0; i < 4; i++) {
    int from = value_at[count][i];
    out[i] = side_cells(lengths[from], i);

    if (autos) {
      *autos =
          (uint8_t)((*autos & ~(1u << i)) | ((unsigned)was_auto[from] << i));
    }
  }
}

/* one side's value (padding-left, margin-top: v) */
static void side(const CX *ctx, const char *text, int i, int16_t *out,
                 uint8_t *autos) {
  CSS_LEX lex = {.s = text, .n = strlen(text)};
  CSS_TOK token;

  cmarkup_css_skip_ws(&lex);
  cmarkup_css_lex(&lex, &token);
  float px;
  int pct;
  int is_auto;

  if (!one(ctx, &lex, &token, &px, &pct, &is_auto, NULL)) {
    return;
  }

  out[i] = pct ? 0 : side_cells(px, i);
  if (autos) {
    *autos = (uint8_t)((*autos & ~(1u << i)) | ((unsigned)is_auto << i));
  }
}

/* padding / margin's top and bottom (sides[0], [2] of 1-4 values) into
 * px[0], px[1] as px (0-999; percentages and negatives 0): 1 if read */
static int vsides(const CX *ctx, const char *text, int16_t *px) {
  CSS_LEX lex = {.s = text, .n = strlen(text)};
  CSS_TOK token;
  float lengths[4];
  int count = 0;

  while (count < 4 && cmarkup_css_lex(&lex, &token) != CSS_EOF) {
    if (token.type == CSS_WS) {
      continue;
    }

    int pct;
    int is_auto;

    if (!one(ctx, &lex, &token, &lengths[count], &pct, &is_auto, NULL)) {
      return 0;
    }

    lengths[count] = pct || is_auto || lengths[count] < 0 ? 0
                     : lengths[count] > 999               ? 999
                                                          : lengths[count];
    count++;
  }

  if (count == 0) {
    return 0;
  }

  px[0] = (int16_t)lengths[0];
  px[1] = (int16_t)lengths[count >= 3 ? 2 : 0];
  return 1;
}

/* box-shadow: 1 for a shadow that shows (an offset or a blur of 2 px or
 * more: a card's, not a 1 px ring standing for a border), 2 an inset
 * one; 0 none */
static int shadow_of(const CX *ctx, const char *text) {
  CSS_LEX lex = {.s = text, .n = strlen(text)};
  CSS_TOK token;
  int count = 0;
  int inset = 0;
  int shows = 0;

  while (cmarkup_css_lex(&lex, &token) != CSS_EOF) {
    float px;
    if (token.type == CSS_COMMA) {
      count = 0; /* the next shadow: any one that shows will do */
    }

    else if (token.type == CSS_IDENT && !strcasecmp(token.v, "inset")) {
      inset = 1;
    }

    else if (token.type == CSS_FUNCTION) {
      cmarkup_css_skip_block(&lex, CSS_RPAREN);
    }

    else if (count < 3 && cmarkup_css_length(&token, ctx->font, ctx->m, &px)) {
      shows |= px >= 2 || px <= -2 ? 1 + inset : 0;
      count++;
    }
  }

  return shows & 1 ? 1 : shows;
}

/* padding-inline / margin-inline: left [right] */
static void inline_sides(const CX *ctx, const char *text, int16_t *out,
                         uint8_t *autos) {
  CSS_LEX lex = {.s = text, .n = strlen(text)};
  CSS_TOK token;
  int count = 0;

  while (count < 2 && cmarkup_css_lex(&lex, &token) != CSS_EOF) {
    if (token.type == CSS_WS) {
      continue;
    }

    float px;
    int pct;
    int is_auto;

    if (!one(ctx, &lex, &token, &px, &pct, &is_auto, NULL)) {
      return;
    }

    int i = count++ ? CMARKUP_CSS_RIGHT : CMARKUP_CSS_LEFT;
    int16_t value = pct ? 0 : cells(px, 1);

    out[i] = value;
    if (count == 1) {
      out[CMARKUP_CSS_RIGHT] = value;
    }

    if (autos) {
      unsigned bits = (1u << i) | (count == 1 ? 1u << CMARKUP_CSS_RIGHT : 0);
      *autos = (uint8_t)(is_auto ? *autos | bits : *autos & ~bits);
    }
  }
}

static const char *const style_names[] = {"solid",  "double", "dashed",
                                          "dotted", "groove", "ridge",
                                          "inset",  "outset", NULL};

/* word a border style: 1, *drawn its CMARKUP_CSS_BORDER_* (0: none) */
static int is_style(const char *word, int *drawn) {
  for (const char *const *style = style_names; *style; style++) {
    if (!strcasecmp(word, *style)) {
      *drawn = (int)(style - style_names) + 1;
      return 1;
    }
  }

  if (!strcasecmp(word, "none") || !strcasecmp(word, "hidden")) {
    *drawn = 0;
    return 1;
  }

  return 0;
}

static int is_width(const CX *ctx, const CSS_TOK *token, float *px) {
  if (token->type == CSS_IDENT) {
    *px = !strcasecmp(token->v, "thin")     ? 1
          : !strcasecmp(token->v, "medium") ? 3
          : !strcasecmp(token->v, "thick")  ? 5
                                            : -1;
    return *px >= 0;
  }

  return cmarkup_css_length(token, ctx->font, ctx->m, px);
}

typedef struct {
  int drawn[4]; /* a style that draws: its CMARKUP_CSS_BORDER_* */
  float px[4];  /* its width */
} BORDER;

/* border / border-<side>: [width] [style] [colour] for the sides in mask
 * (a shorthand: what it leaves out is reset, medium and none) */
static void border_of(const CX *ctx, const char *text, unsigned mask,
                      BORDER *border) {
  CSS_LEX lex = {.s = text, .n = strlen(text)};
  CSS_TOK token;
  int drawn = 0;
  float px = 3;

  while (cmarkup_css_lex(&lex, &token) != CSS_EOF) {
    float width;
    if (token.type == CSS_IDENT && is_style(token.v, &drawn)) {
      continue;
    }

    if (is_width(ctx, &token, &width)) {
      px = width;
    }

    else if (token.type == CSS_FUNCTION) {
      cmarkup_css_skip_block(&lex, CSS_RPAREN);
    }
  }

  for (int i = 0; i < 4; i++) {
    if (mask & (1u << i)) {
      border->drawn[i] = drawn;
      border->px[i] = px;
    }
  }
}

/* border-style / border-width's 1-4 values */
static void border_sides(const CX *ctx, const char *text, int width,
                         BORDER *border) {
  CSS_LEX lex = {.s = text, .n = strlen(text)};
  CSS_TOK token;
  float values[4];
  int count = 0;

  while (count < 4 && cmarkup_css_lex(&lex, &token) != CSS_EOF) {
    int drawn;
    if (token.type == CSS_WS) {
      continue;
    }

    if (width ? !is_width(ctx, &token, &values[count])
              : token.type != CSS_IDENT || !is_style(token.v, &drawn)) {
      return;
    }

    values[count] = width ? values[count] : (float)drawn;
    count++;
  }

  static const int value_at[5][4] = {
      {0}, {0, 0, 0, 0}, {0, 1, 0, 1}, {0, 1, 2, 1}, {0, 1, 2, 3}};
  for (int i = 0; count && i < 4; i++) {
    if (width) {
      border->px[i] = values[value_at[count][i]];
    }

    else {
      border->drawn[i] = (int)values[value_at[count][i]];
    }
  }
}

/* width, min-width, max-width, flex-basis */
static void size_of(const CX *ctx, const char *text, CMARKUP_CSS_SIZE *size) {
  CSS_TOK token;
  CSS_LEX lex = {.s = text, .n = strlen(text)};

  cmarkup_css_skip_ws(&lex);
  cmarkup_css_lex(&lex, &token);
  float px;
  float off;
  int pct;
  int is_auto;

  if (one(ctx, &lex, &token, &px, &pct, &is_auto, &off) && !is_auto &&
      px >= 0) {
    *size = (CMARKUP_CSS_SIZE){.v = pct ? (int16_t)px : cells(px, 1),
                               .pct = (uint8_t)pct,
                               .off = cells(off, 1)};
  }

  else if (token.type == CSS_IDENT) {
    *size = (CMARKUP_CSS_SIZE){.v = -1}; /* auto, none, fit-content, ... */
  }
}

static int has_word(const char *text, const char *word) {
  CSS_LEX lex = {.s = text, .n = strlen(text)};
  CSS_TOK token;

  while (cmarkup_css_lex(&lex, &token) != CSS_EOF) {
    if (token.type == CSS_IDENT && !strcasecmp(token.v, word)) {
      return 1;
    }
  }

  return 0;
}

/* float's or clear's side in text (NULL: none): CMARKUP_CSS_FLOAT_*, 0 */
static int side_word(const char *text) {
  return !text ? 0
         : has_word(text, "left") || has_word(text, "inline-start")
             ? CMARKUP_CSS_FLOAT_LEFT
         : has_word(text, "right") || has_word(text, "inline-end")
             ? CMARKUP_CSS_FLOAT_RIGHT
             : 0;
}

/* vertical-align's word in text (NULL: none; HTML's align= on a picture
 * too: absmiddle, texttop, absbottom): CMARKUP_CSS_VALIGN_*, 0 unset */
static int valign_of(const char *text) {
  static const struct {
    const char *w;
    int v;
  } words[] = {{"top", CMARKUP_CSS_VALIGN_TOP},
               {"text-top", CMARKUP_CSS_VALIGN_TOP},
               {"texttop", CMARKUP_CSS_VALIGN_TOP},
               {"middle", CMARKUP_CSS_VALIGN_MIDDLE},
               {"absmiddle", CMARKUP_CSS_VALIGN_MIDDLE},
               {"center", CMARKUP_CSS_VALIGN_MIDDLE},
               {"bottom", CMARKUP_CSS_VALIGN_BOTTOM},
               {"text-bottom", CMARKUP_CSS_VALIGN_BOTTOM},
               {"absbottom", CMARKUP_CSS_VALIGN_BOTTOM}};
  if (!text || has_word(text, "inherit") || has_word(text, "unset") ||
      has_word(text, "initial") || has_word(text, "revert")) {
    return 0;
  }

  for (size_t i = 0; i < sizeof words / sizeof *words; i++) {
    if (has_word(text, words[i].w)) {
      return words[i].v;
    }
  }

  return CMARKUP_CSS_VALIGN_BASELINE;
}

/* flex: none | auto | <grow> [<shrink>] [<basis>] */
static void flex_of(const CX *ctx, const char *text, CMARKUP_CSS_BOX *box) {
  if (has_word(text, "none")) {
    box->grow = 0;
    box->shrink = 0;
    return;
  }

  if (has_word(text, "auto")) {
    box->grow = box->shrink = 1;
    return;
  }

  CSS_LEX lex = {.s = text, .n = strlen(text)};
  CSS_TOK token;
  int nums = 0;

  box->basis = (CMARKUP_CSS_SIZE){.v = 0, .pct = 1}; /* flex: 1 = 1 1 0% */
  while (cmarkup_css_lex(&lex, &token) != CSS_EOF) {
    if (token.type == CSS_NUMBER && nums < 2) {
      if (nums++ == 0) {
        box->grow = (float)token.num;
        box->shrink = 1;
      }

      else {
        box->shrink = (float)token.num;
      }
    }

    else if (token.type == CSS_DIMENSION || token.type == CSS_PERCENT ||
             token.type == CSS_IDENT) {
      char basis[64];
      snprintf(basis, sizeof basis, "%.*s", (int)(token.end - token.start),
               text + token.start);
      size_of(ctx, basis, &box->basis);
    }
  }
}

/* text's first token, if a number: 1 (in *num) */
static int number(const char *text, double *num) {
  CSS_LEX lex = {.s = text, .n = strlen(text)};
  CSS_TOK token;

  cmarkup_css_skip_ws(&lex);
  if (cmarkup_css_lex(&lex, &token) != CSS_NUMBER) {
    return 0;
  }

  *num = token.num;
  return 1;
}

void cmarkup_css_box(const char *const *values, float font,
                     const CMARKUP_CSS_MEDIA *media, CMARKUP_CSS_BOX *box) {
  CX ctx = {.font = font, .m = media};
  CSS_TOK token;

  *box = (CMARKUP_CSS_BOX){
      .width = {.v = -1},
      .min_width = {.v = -1},
      .max_width = {.v = -1},
      .basis = {.v = -1},
      .shrink = 1,
      .hpx = -1,
  };
  /* the shorthand, then its longhands over it */
  if (values[P_PADDING]) {
    sides(&ctx, values[P_PADDING], box->pad, NULL);
  }

  if (values[P_PADDING_INLINE]) {
    inline_sides(&ctx, values[P_PADDING_INLINE], box->pad, NULL);
  }

  for (int i = 0; i < 4; i++) {
    if (values[P_PADDING_TOP + i]) {
      side(&ctx, values[P_PADDING_TOP + i], i, box->pad, NULL);
    }

    if (values[P_MARGIN_TOP + i]) {
      side(&ctx, values[P_MARGIN_TOP + i], i, box->margin, &box->auto_margin);
    }
  }

  if (values[P_PADDING_INLINE_START]) {
    side(&ctx, values[P_PADDING_INLINE_START], CMARKUP_CSS_LEFT, box->pad,
         NULL);
  }

  if (values[P_PADDING_INLINE_END]) {
    side(&ctx, values[P_PADDING_INLINE_END], CMARKUP_CSS_RIGHT, box->pad, NULL);
  }

  if (values[P_MARGIN]) {
    int16_t margins_before[4];
    memcpy(margins_before, box->margin, sizeof margins_before);
    uint8_t autos_before = box->auto_margin;

    sides(&ctx, values[P_MARGIN], box->margin, &box->auto_margin);
    /* the sides set above are longhands: they win */
    for (int i = 0; i < 4; i++) {
      if (values[P_MARGIN_TOP + i]) {
        box->margin[i] = margins_before[i];
        box->auto_margin = (uint8_t)((box->auto_margin & ~(1u << i)) |
                                     (autos_before & (1u << i)));
      }
    }
  }

  if (values[P_MARGIN_INLINE]) {
    inline_sides(&ctx, values[P_MARGIN_INLINE], box->margin, &box->auto_margin);
  }

  if (values[P_MARGIN_INLINE_START]) {
    side(&ctx, values[P_MARGIN_INLINE_START], CMARKUP_CSS_LEFT, box->margin,
         &box->auto_margin);
  }

  if (values[P_MARGIN_INLINE_END]) {
    side(&ctx, values[P_MARGIN_INLINE_END], CMARKUP_CSS_RIGHT, box->margin,
         &box->auto_margin);
  }

  /* the vertical sides in px: the shorthand, its longhands over it */
  for (int k = 0; k < 2; k++) {
    int16_t two[2];
    int whole = k ? P_PADDING : P_MARGIN;
    int top = k ? P_PADDING_TOP : P_MARGIN_TOP;

    if (values[whole] && vsides(&ctx, values[whole], two)) {
      box->vpx[2 * k] = two[0];
      box->vpx[2 * k + 1] = two[1];
      box->vset |= k ? 0 : 3;
    }

    for (int i = 0; i < 2; i++) {
      const char *value = values[top + 2 * i]; /* top, bottom */
      if (value && vsides(&ctx, value, two)) {
        box->vpx[2 * k + i] = two[0];
        box->vset |= k ? 0 : 1u << i;
      }
    }
  }

  if (values[P_BOX_SHADOW]) {
    box->shadow = (uint8_t)shadow_of(&ctx, values[P_BOX_SHADOW]);
  }

  box->floated = (uint8_t)side_word(values[P_FLOAT]);
  box->valign = (uint8_t)valign_of(values[P_VERTICAL_ALIGN]);
  box->contains = (uint8_t)((values[P_OVERFLOW] &&
                             !has_word(values[P_OVERFLOW], "visible")) ||
                            (values[P_DISPLAY] &&
                             has_word(values[P_DISPLAY], "flow-root")));
  box->clear = (uint8_t)(values[P_CLEAR] && has_word(values[P_CLEAR], "both")
                             ? CMARKUP_CSS_FLOAT_LEFT | CMARKUP_CSS_FLOAT_RIGHT
                             : side_word(values[P_CLEAR]));
  box->fit = !values[P_OBJECT_FIT] ? CMARKUP_CSS_FIT_FILL
             : has_word(values[P_OBJECT_FIT], "contain")
                 ? CMARKUP_CSS_FIT_CONTAIN
             : has_word(values[P_OBJECT_FIT], "cover") ? CMARKUP_CSS_FIT_COVER
             : has_word(values[P_OBJECT_FIT], "scale-down")
                 ? CMARKUP_CSS_FIT_SCALE_DOWN
             : has_word(values[P_OBJECT_FIT], "none") ? CMARKUP_CSS_FIT_NONE
                                                      : CMARKUP_CSS_FIT_FILL;
  const char *image = values[P_BACKGROUND_IMAGE] ? values[P_BACKGROUND_IMAGE]
                                                 : values[P_BACKGROUND];

  box->icon = image && strstr(image, "url(") != NULL;
  box->left_set = values[P_PADDING] || values[P_PADDING_LEFT] ||
                  values[P_PADDING_INLINE] || values[P_PADDING_INLINE_START] ||
                  values[P_MARGIN] || values[P_MARGIN_LEFT] ||
                  values[P_MARGIN_INLINE] || values[P_MARGIN_INLINE_START];
  BORDER border = {.px = {3, 3, 3, 3}};

  if (values[P_BORDER]) {
    border_of(&ctx, values[P_BORDER], 0xf, &border);
  }

  if (values[P_BORDER_STYLE]) {
    border_sides(&ctx, values[P_BORDER_STYLE], 0, &border);
  }

  if (values[P_BORDER_WIDTH]) {
    border_sides(&ctx, values[P_BORDER_WIDTH], 1, &border);
  }

  for (int i = 0; i < 4; i++) {
    if (values[P_BORDER_TOP + i]) {
      border_of(&ctx, values[P_BORDER_TOP + i], 1u << i, &border);
    }

    box->border[i] = border.drawn[i] && border.px[i] > 0;
    box->border_style[i] = box->border[i] ? (uint8_t)border.drawn[i] : 0;
    float px = border.px[i] + 0.5f;

    box->border_px[i] = box->border[i] ? (uint8_t)(px > 255 ? 255
                                                   : px < 1 ? 1
                                                            : px)
                                       : 0;
  }

  /* an outline round a box without a border: drawn as its border (a
   * cell's room is too coarse for the gap between them) */
  if (!box->border[0] && !box->border[1] && !box->border[2] &&
      !box->border[3] && (values[P_OUTLINE] || values[P_OUTLINE_STYLE])) {
    BORDER outline = {.px = {3, 3, 3, 3}};
    if (values[P_OUTLINE]) {
      border_of(&ctx, values[P_OUTLINE], 0xf, &outline);
    }

    if (values[P_OUTLINE_STYLE]) {
      border_of(&ctx, values[P_OUTLINE_STYLE], 0xf, &outline);
    }

    float width = 3;
    if (values[P_OUTLINE_WIDTH]) {
      CSS_LEX lex = {.s = values[P_OUTLINE_WIDTH],
                     .n = strlen(values[P_OUTLINE_WIDTH])};
      cmarkup_css_skip_ws(&lex);
      cmarkup_css_lex(&lex, &token);

      if (is_width(&ctx, &token, &width)) {
        for (int i = 0; i < 4; i++) {
          outline.px[i] = width;
        }
      }
    }

    for (int i = 0; i < 4; i++) {
      box->border[i] = outline.drawn[i] && outline.px[i] > 0;
      box->border_style[i] = box->border[i] ? (uint8_t)outline.drawn[i] : 0;
      float px = outline.px[i] + 0.5f;

      box->border_px[i] = box->border[i] ? (uint8_t)(px > 255 ? 255
                                                     : px < 1 ? 1
                                                              : px)
                                         : 0;
    }

    box->outline = box->border[0];
  }

  box->collapse = values[P_BORDER_COLLAPSE] &&
                  has_word(values[P_BORDER_COLLAPSE], "collapse");
  if (values[P_BORDER_RADIUS]) {
    CSS_LEX lex = {.s = values[P_BORDER_RADIUS],
                   .n = strlen(values[P_BORDER_RADIUS])};
    float px;

    cmarkup_css_skip_ws(&lex);
    cmarkup_css_lex(&lex, &token);
    box->round = (token.type == CSS_PERCENT && token.num > 0) ||
                 (cmarkup_css_length(&token, font, media, &px) && px >= 2);
  }

  if (values[P_WIDTH]) {
    size_of(&ctx, values[P_WIDTH], &box->width);
  }

  if (values[P_HEIGHT]) {
    CSS_LEX lex = {.s = values[P_HEIGHT], .n = strlen(values[P_HEIGHT])};
    cmarkup_css_skip_ws(&lex);
    cmarkup_css_lex(&lex, &token);
    float px;
    int pct;
    int is_auto;

    if (one(&ctx, &lex, &token, &px, &pct, &is_auto, NULL) && !is_auto &&
        !pct && px >= 0) {
      box->hpx = (int16_t)(px > 30000 ? 30000 : px);
    }
  }

  if (values[P_MIN_WIDTH]) {
    size_of(&ctx, values[P_MIN_WIDTH], &box->min_width);
  }

  if (values[P_MAX_WIDTH]) {
    size_of(&ctx, values[P_MAX_WIDTH], &box->max_width);
  }

  /* flex: a row unless it says column; grid stacks its items (w3) */
  if (values[P_DISPLAY]) {
    if (has_word(values[P_DISPLAY], "flex")) {
      box->flow = CMARKUP_CSS_FLEX_ROW;
    }

    else if (has_word(values[P_DISPLAY], "grid")) {
      box->flow = CMARKUP_CSS_FLEX_COLUMN;
    }
  }

  const char *dir =
      values[P_FLEX_DIRECTION] ? values[P_FLEX_DIRECTION] : values[P_FLEX_FLOW];
  if (dir && box->flow == CMARKUP_CSS_FLEX_ROW) {
    if (has_word(dir, "column") || has_word(dir, "column-reverse")) {
      box->flow = CMARKUP_CSS_FLEX_COLUMN;
    }

    box->reverse =
        has_word(dir, "row-reverse") || has_word(dir, "column-reverse");
  }

  const char *wrap =
      values[P_FLEX_WRAP] ? values[P_FLEX_WRAP] : values[P_FLEX_FLOW];
  if (wrap) {
    box->wrap = has_word(wrap, "wrap") || has_word(wrap, "wrap-reverse");
  }

  if (values[P_GAP]) {
    int16_t gaps[4] = {0};
    sides(&ctx, values[P_GAP], gaps, NULL); /* row [column]: as top and right */
    box->gap[0] = gaps[CMARKUP_CSS_TOP];
    box->gap[1] = gaps[CMARKUP_CSS_RIGHT];
  }

  if (values[P_ROW_GAP]) {
    int16_t gaps[4] = {0};
    side(&ctx, values[P_ROW_GAP], CMARKUP_CSS_TOP, gaps, NULL);
    box->gap[0] = gaps[CMARKUP_CSS_TOP];
  }

  if (values[P_COLUMN_GAP]) {
    int16_t gaps[4] = {0};
    side(&ctx, values[P_COLUMN_GAP], CMARKUP_CSS_LEFT, gaps, NULL);
    box->gap[1] = gaps[CMARKUP_CSS_LEFT];
  }

  if (values[P_JUSTIFY_CONTENT]) {
    const char *justify = values[P_JUSTIFY_CONTENT];
    box->justify =
        has_word(justify, "center") ? CMARKUP_CSS_JUSTIFY_CENTER
        : has_word(justify, "flex-end") || has_word(justify, "end") ||
                has_word(justify, "right")
            ? CMARKUP_CSS_JUSTIFY_END
        : has_word(justify, "space-between") ? CMARKUP_CSS_JUSTIFY_BETWEEN
        : has_word(justify, "space-around") || has_word(justify, "space-evenly")
            ? CMARKUP_CSS_JUSTIFY_AROUND
            : CMARKUP_CSS_JUSTIFY_START;
  }

  if (values[P_ALIGN_ITEMS]) {
    const char *align = values[P_ALIGN_ITEMS];
    box->align = has_word(align, "center") ? CMARKUP_CSS_ITEMS_CENTER
                 : has_word(align, "flex-end") || has_word(align, "end")
                     ? CMARKUP_CSS_ITEMS_END
                     : CMARKUP_CSS_ITEMS_START;
  }

  if (values[P_FLEX]) {
    flex_of(&ctx, values[P_FLEX], box);
  }

  double num;
  if (values[P_FLEX_GROW] && number(values[P_FLEX_GROW], &num) && num >= 0) {
    box->grow = (float)num;
  }

  if (values[P_FLEX_SHRINK] && number(values[P_FLEX_SHRINK], &num) &&
      num >= 0) {
    box->shrink = (float)num;
  }

  if (values[P_FLEX_BASIS]) {
    size_of(&ctx, values[P_FLEX_BASIS], &box->basis);
  }

  if (values[P_ORDER] && number(values[P_ORDER], &num)) {
    box->order = (int16_t)(num > 999 ? 999 : num < -999 ? -999 : num);
  }

  cmarkup_css_grid_item(values, box);
}

/* --- rows of inline boxes --- */

/* 1 if inline box elem is a box beside the others rather than text in its
 * line: it holds a block, or is given a width (one with text alone -- a
 * nav's links, a badge -- stays in its line) */
static int box_like(const CMARKUP_DOM *dom, const CMARKUP_CSS_STYLES *styles,
                    int elem) {
  if (styles->box[elem].width.v >= 0) {
    return 1;
  }

  for (int inner = cmarkup_dom_next(dom, elem, elem, 0); inner >= 0;
       inner = cmarkup_dom_next(dom, inner, elem, styles->el[inner].gone)) {
    int display = styles->el[inner].display;
    if (dom->nodes[inner].type == CMARKUP_DOM_ELEM && !styles->el[inner].gone &&
        (display == CMARKUP_CSS_BLOCK || display == CMARKUP_CSS_LIST_ITEM ||
         display == CMARKUP_CSS_TABLE_PART)) {
      return 1;
    }
  }

  return 0;
}

static int blank(const char *text, size_t len) {
  for (size_t i = 0; i < len; i++) {
    if (text[i] != ' ' && text[i] != '\t' && text[i] != '\n' &&
        text[i] != '\r' && text[i] != '\f') {
      return 0;
    }
  }

  return 1;
}

/* 1 if all parent shows are floats to the left, at least two of them, only
 * white space between them */
static int left_floats(const CMARKUP_DOM *dom, const CMARKUP_CSS_STYLES *styles,
                       int parent) {
  int count = 0;
  for (int child = dom->nodes[parent].first; child >= 0;
       child = dom->nodes[child].next) {
    const CMARKUP_DOM_NODE *record = &dom->nodes[child];
    if (record->type == CMARKUP_DOM_TEXT) {
      size_t len;
      const char *text = cmarkup_dom_chars(dom, child, &len);

      if (!blank(text, len)) {
        return 0;
      }
    }

    else if (record->type == CMARKUP_DOM_ELEM && !styles->el[child].gone) {
      if (styles->box[child].floated != CMARKUP_CSS_FLOAT_LEFT) {
        return 0;
      }

      count++;
    }
  }

  return count >= 2;
}

/* a block holding only floats to the left (a forum's pager, an old nav's
 * links, two floated columns): they're a row, so a flex row wrapping as
 * the floats would. Laid out as floats they'd go one under another and
 * on beside what follows. Not to the right: those go from the right,
 * the first outermost, but stack in order once each is a line (PunBB's
 * post and its footer, both 100% wide). */
static void float_rows(const CMARKUP_DOM *dom, CMARKUP_CSS_STYLES *styles) {
  for (int elem = 0; elem < dom->nnodes; elem++) {
    const CMARKUP_CSS_STYLE *style = &styles->el[elem];
    if (dom->nodes[elem].type != CMARKUP_DOM_ELEM || style->gone ||
        (style->display != CMARKUP_CSS_BLOCK &&
         style->display != CMARKUP_CSS_LIST_ITEM) ||
        styles->box[elem].flow != CMARKUP_CSS_FLOW) {
      continue;
    }

    if (!left_floats(dom, styles, elem)) {
      continue;
    }

    CMARKUP_CSS_BOX *box = &styles->box[elem];
    box->flow = CMARKUP_CSS_FLEX_ROW;
    box->wrap = 1;
    box->reverse = 0;
    box->justify = CMARKUP_CSS_JUSTIFY_START;
    box->align = CMARKUP_CSS_ITEMS_START;
    /* wider than its parent: the parent is a window scrolled along it
     * (XenForo's pager, 20000em in 132px); the whole row shows instead */
    int parent = dom->nodes[elem].parent;
    CMARKUP_CSS_SIZE *parent_width =
        parent > 0 ? &styles->box[parent].width : NULL;

    if (parent_width && parent_width->v >= 0 && !parent_width->pct &&
        box->width.v > parent_width->v && !box->width.pct) {
      *parent_width = (CMARKUP_CSS_SIZE){.v = -1};
      box->width = (CMARKUP_CSS_SIZE){.v = -1};
    }

    for (int child = dom->nodes[elem].first; child >= 0;
         child = dom->nodes[child].next) {
      if (dom->nodes[child].type == CMARKUP_DOM_ELEM &&
          !styles->el[child].gone) {
        styles->box[child].floated = 0;
        styles->el[child].display = CMARKUP_CSS_BLOCK;
      }
    }
  }
}

void cmarkup_css_inline_rows(const CMARKUP_DOM *dom,
                             CMARKUP_CSS_STYLES *styles) {
  float_rows(dom, styles);
  for (int elem = 0; elem < dom->nnodes; elem++) {
    const CMARKUP_CSS_STYLE *style = &styles->el[elem];
    if (dom->nodes[elem].type != CMARKUP_DOM_ELEM || style->gone ||
        (style->display != CMARKUP_CSS_BLOCK &&
         style->display != CMARKUP_CSS_LIST_ITEM) ||
        styles->box[elem].flow != CMARKUP_CSS_FLOW) {
      continue;
    }

    /* all it shows inline boxes, at least two, one of them a box: only
     * white space between them (text or another inline beside them is
     * a line they're part of) */
    int count = 0;
    int boxes = 0;
    int first = -1;

    for (int child = dom->nodes[elem].first; child >= 0 && count >= 0;
         child = dom->nodes[child].next) {
      const CMARKUP_DOM_NODE *record = &dom->nodes[child];
      if (record->type == CMARKUP_DOM_TEXT) {
        size_t len;
        const char *text = cmarkup_dom_chars(dom, child, &len);

        count = blank(text, len) ? count : -1;
      }

      else if (record->type == CMARKUP_DOM_ELEM && !styles->el[child].gone) {
        if (!styles->el[child].atomic ||
            styles->el[child].display != CMARKUP_CSS_INLINE ||
            styles->box[child].floated) {
          count = -1;
          break;
        }

        first = first < 0 ? child : first;
        boxes += !boxes && box_like(dom, styles, child);
        count++;
      }
    }

    if (count < 2 || !boxes) {
      continue;
    }

    CMARKUP_CSS_BOX *box = &styles->box[elem];
    box->flow = CMARKUP_CSS_FLEX_ROW;
    box->wrap = 1;
    box->reverse = 0;
    box->justify =
        style->align == CMARKUP_CSS_ALIGN_CENTER ? CMARKUP_CSS_JUSTIFY_CENTER
        : style->align == CMARKUP_CSS_ALIGN_END  ? CMARKUP_CSS_JUSTIFY_END
                                                 : CMARKUP_CSS_JUSTIFY_START;
    /* on their baselines, a box's being its last line's: their bottoms */
    int valign = styles->box[first].valign;

    box->align = valign == CMARKUP_CSS_VALIGN_TOP ? CMARKUP_CSS_ITEMS_START
                 : valign == CMARKUP_CSS_VALIGN_MIDDLE
                     ? CMARKUP_CSS_ITEMS_CENTER
                     : CMARKUP_CSS_ITEMS_END;
    for (int child = dom->nodes[elem].first; child >= 0;
         child = dom->nodes[child].next) {
      if (dom->nodes[child].type == CMARKUP_DOM_ELEM &&
          !styles->el[child].gone) {
        styles->el[child].display = CMARKUP_CSS_BLOCK;
      }
    }
  }
}

/* --- grids (w3) --- */

uint32_t cmarkup_css_name_hash(const char *text) {
  uint32_t hash = 2166136261u;
  for (; *text; text++) {
    hash = (hash ^ (unsigned char)*text) * 16777619u;
  }

  return hash ? hash : 1;
}

/* a line name at line (1 the first) kept in grid, as itself and, ending in
 * -start / -end, as the start / end of what it names */
static void line_name(CMARKUP_CSS_GRID *grid, const char *name, int line) {
  size_t len = strlen(name);
  for (int k = 0; k < 2 && grid->nlines < CMARKUP_CSS_GRID_LINES; k++) {
    const char *suffix = k ? "-end" : "-start";
    size_t suffix_len = strlen(suffix);

    if (len > suffix_len && !strcasecmp(name + len - suffix_len, suffix)) {
      char base[128];
      snprintf(base, sizeof base, "%.*s", (int)(len - suffix_len), name);
      grid->lines[grid->nlines].name = cmarkup_css_name_hash(base);
      grid->lines[grid->nlines].line = (uint8_t)line;
      grid->lines[grid->nlines++].kind = (uint8_t)(k + 1);
    }
  }

  if (grid->nlines < CMARKUP_CSS_GRID_LINES) {
    grid->lines[grid->nlines].name = cmarkup_css_name_hash(name);
    grid->lines[grid->nlines].line = (uint8_t)line;
    grid->lines[grid->nlines++].kind = 0;
  }
}

/* one track size at token (lex after it): *size, *off and *kind
 * (CMARKUP_CSS_TRACK_*): 1 if read */
static int track_size(const CX *ctx, CSS_LEX *lex, const CSS_TOK *token,
                      int16_t *size, int16_t *off, uint8_t *kind) {
  float px;
  float offset;
  int pct;
  int is_auto;

  *off = 0;
  if (token->type == CSS_FUNCTION) {
    /* calc(): a length, or a percentage and columns more */
    if (!one(ctx, lex, token, &px, &pct, &is_auto, &offset) || px < 0) {
      return 0;
    }

    *size = pct ? (int16_t)(px > 100 ? 100 : px) : cells(px, 1);
    *off = pct ? cells(offset, 1) : 0;
    *kind = pct ? CMARKUP_CSS_TRACK_PCT : CMARKUP_CSS_TRACK_CELLS;
  }

  else if (token->type == CSS_DIMENSION && !strcasecmp(token->unit, "fr")) {
    double share = token->num < 0 ? 0 : token->num > 300 ? 300 : token->num;
    *size = (int16_t)(share * 100 + 0.5);
    *kind = CMARKUP_CSS_TRACK_FR;
  }

  else if (token->type == CSS_IDENT && (!strcasecmp(token->v, "auto") ||
                                        !strcasecmp(token->v, "max-content"))) {
    *size = 0;
    *kind = CMARKUP_CSS_TRACK_AUTO;
  }

  else if (token->type == CSS_IDENT && !strcasecmp(token->v, "min-content")) {
    *size = 0;
    *kind = CMARKUP_CSS_TRACK_MIN;
  }

  else if (token->type == CSS_PERCENT) {
    *size = (int16_t)(token->num < 0 ? 0 : token->num > 100 ? 100 : token->num);
    *kind = CMARKUP_CSS_TRACK_PCT;
  }

  else if (cmarkup_css_length(token, ctx->font, ctx->m, &px) && px >= 0) {
    *size = cells(px, 1);
    *kind = CMARKUP_CSS_TRACK_CELLS;
  }

  else {
    return 0;
  }

  return 1;
}

/* a track from a size: an fr's least is its content's, a min-content's
 * most its widest word */
static CMARKUP_CSS_TRACK track_of(int16_t size, int16_t off, uint8_t kind) {
  CMARKUP_CSS_TRACK track = {.lo = size,
                             .hi = size,
                             .lo_off = off,
                             .hi_off = off,
                             .lo_kind = kind,
                             .hi_kind = kind};
  if (kind == CMARKUP_CSS_TRACK_FR || kind == CMARKUP_CSS_TRACK_MIN) {
    track.lo = track.lo_off = 0;
    track.lo_kind = CMARKUP_CSS_TRACK_AUTO;
  }

  return track;
}

/* the next token that isn't white space */
static int next_tok(CSS_LEX *lex, CSS_TOK *token) {
  int type;
  while ((type = cmarkup_css_lex(lex, token)) == CSS_WS) {
  }

  return type;
}

/* a function's arguments skipped to its ')' */
static void skip_args(CSS_LEX *lex) {
  CSS_TOK token;
  for (int depth = 1, type;
       depth > 0 && (type = cmarkup_css_lex(lex, &token)) != CSS_EOF;) {
    depth += type == CSS_FUNCTION || type == CSS_LPAREN ? 1
             : type == CSS_RPAREN                       ? -1
                                                        : 0;
  }
}

/* tracks from lex into grid up to its end or a ')' (inside repeat()): 0, or
 * -1 for what isn't read (subgrid, masonry) */
static int tracks(const CX *ctx, CSS_LEX *lex, CMARKUP_CSS_GRID *grid,
                  int depth) {
  CSS_TOK token;
  for (int type; (type = next_tok(lex, &token)) != CSS_EOF;) {
    if (type == CSS_RPAREN) {
      return depth > 0 ? 0 : -1;
    }

    if (type == CSS_LBRACK) {
      /* [names]: of the line before the next track */
      while ((type = next_tok(lex, &token)) != CSS_EOF && type != CSS_RBRACK) {
        if (type == CSS_IDENT) {
          line_name(grid, token.v, grid->n + 1);
        }
      }

      continue;
    }

    CMARKUP_CSS_TRACK track;
    if (type == CSS_FUNCTION && !strcasecmp(token.v, "minmax")) {
      CSS_TOK least;
      CSS_TOK most;
      int16_t least_size;
      int16_t most_size;
      int16_t least_off;
      int16_t most_off;
      uint8_t least_kind;
      uint8_t most_kind;

      if (!track_size(ctx, lex, (next_tok(lex, &least), &least), &least_size,
                      &least_off, &least_kind) ||
          next_tok(lex, &token) != CSS_COMMA ||
          !track_size(ctx, lex, (next_tok(lex, &most), &most), &most_size,
                      &most_off, &most_kind) ||
          next_tok(lex, &token) != CSS_RPAREN) {
        return -1;
      }

      /* a share as the least is its content's */
      track = (CMARKUP_CSS_TRACK){
          .lo = least_kind == CMARKUP_CSS_TRACK_FR ? 0 : least_size,
          .hi = most_size,
          .lo_off = least_off,
          .hi_off = most_off,
          .lo_kind = least_kind == CMARKUP_CSS_TRACK_FR ||
                             least_kind == CMARKUP_CSS_TRACK_MIN
                         ? CMARKUP_CSS_TRACK_AUTO
                         : least_kind,
          .hi_kind = most_kind};
    }

    else if (type == CSS_FUNCTION && !strcasecmp(token.v, "fit-content")) {
      skip_args(lex);
      track = track_of(0, 0, CMARKUP_CSS_TRACK_AUTO);
    }

    else if (type == CSS_FUNCTION && !strcasecmp(token.v, "repeat") &&
             depth == 0) {
      int times = 0;
      int fill = 0;

      if (next_tok(lex, &token) == CSS_NUMBER && token.num >= 1) {
        times = token.num > CMARKUP_CSS_TRACKS ? CMARKUP_CSS_TRACKS
                                               : (int)token.num;
      }

      else if (token.type == CSS_IDENT && !strcasecmp(token.v, "auto-fill")) {
        fill = 1;
      }

      else if (token.type == CSS_IDENT && !strcasecmp(token.v, "auto-fit")) {
        fill = 2;
      }

      CMARKUP_CSS_GRID repeated = {0};
      if ((!times && !fill) || next_tok(lex, &token) != CSS_COMMA ||
          tracks(ctx, lex, &repeated, 1) != 0 || repeated.n == 0) {
        return -1;
      }

      if (fill) {
        /* the pattern is the grid (tracks beside it are dropped) */
        *grid = repeated;
        grid->fill = (uint8_t)fill;
        grid->nlines = 0;
        continue;
      }

      for (int r = 0; r < times && grid->n < CMARKUP_CSS_TRACKS; r++) {
        for (int i = 0; i < repeated.n && grid->n < CMARKUP_CSS_TRACKS; i++) {
          grid->t[grid->n++] = repeated.t[i];
        }
      }

      continue;
    }

    else {
      int16_t size;
      int16_t off;
      uint8_t kind;

      if (!track_size(ctx, lex, &token, &size, &off, &kind)) {
        return -1;
      }

      track = track_of(size, off, kind);
    }

    if (grid->n < CMARKUP_CSS_TRACKS && !grid->fill) {
      grid->t[grid->n++] = track;
    }
  }

  return depth > 0 ? -1 : 0;
}

/* text's part after its '/' at the top (grid-template's, grid's columns),
 * NULL if it has none */
static const char *after_slash(const char *text) {
  CSS_LEX lex = {.s = text, .n = strlen(text)};
  CSS_TOK token;

  for (int depth = 0, type;
       (type = cmarkup_css_lex(&lex, &token)) != CSS_EOF;) {
    depth += type == CSS_FUNCTION || type == CSS_LPAREN ? 1
             : type == CSS_RPAREN                       ? -1
                                                        : 0;
    if (type == CSS_DELIM && token.delim == '/' && depth == 0) {
      return text + token.end;
    }
  }

  return NULL;
}

/* the line of grid's that name's kind of line is on (row: between rows),
 * NULL if none */
static CMARKUP_CSS_GRID_LINE *line_of(CMARKUP_CSS_GRID *grid, uint32_t name,
                                      int kind, int row) {
  for (int i = 0; i < grid->nlines; i++) {
    if (grid->lines[i].name == name && grid->lines[i].kind == kind &&
        grid->lines[i].row == row) {
      return &grid->lines[i];
    }
  }

  return NULL;
}

/* grid-template-areas' strings ("head head" "side main"): its columns
 * (the first row's), each area's start and end lines named in grid, those
 * between columns and those between rows; *rows how many strings */
static int areas(const char *text, CMARKUP_CSS_GRID *grid, int *rows) {
  CSS_LEX lex = {.s = text, .n = strlen(text)};
  CSS_TOK token;
  int cols = 0;

  *rows = 0;
  while (cmarkup_css_lex(&lex, &token) != CSS_EOF) {
    if (token.type != CSS_STRING) {
      continue;
    }

    CSS_LEX row_lex = {.s = token.v, .n = strlen(token.v)};
    CSS_TOK word;
    int col = 0;
    int row = ++*rows;
    char prev[128] = "";

    while (next_tok(&row_lex, &word) != CSS_EOF) {
      col++;
      const char *name = word.type == CSS_IDENT ? word.v : "";

      if (!name[0] || !strcmp(name, prev)) {
        CMARKUP_CSS_GRID_LINE *end =
            name[0] ? line_of(grid, cmarkup_css_name_hash(name), 2, 0) : NULL;
        if (end && end->line == col) {
          end->line = (uint8_t)(col + 1); /* the area goes on: its end moves */
        }

        snprintf(prev, sizeof prev, "%s", name);
        continue;
      }

      snprintf(prev, sizeof prev, "%s", name);
      uint32_t hash = cmarkup_css_name_hash(name);
      CMARKUP_CSS_GRID_LINE *below = line_of(grid, hash, 2, 1);

      if (below) {
        /* an area seen in a row above: it goes on down */
        below->line = (uint8_t)(row + 1);
        continue;
      }

      if (grid->nlines + 4 > CMARKUP_CSS_GRID_LINES) {
        continue;
      }

      grid->lines[grid->nlines++] =
          (CMARKUP_CSS_GRID_LINE){hash, (uint8_t)col, 1, 0};
      grid->lines[grid->nlines++] =
          (CMARKUP_CSS_GRID_LINE){hash, (uint8_t)(col + 1), 2, 0};
      grid->lines[grid->nlines++] =
          (CMARKUP_CSS_GRID_LINE){hash, (uint8_t)row, 1, 1};
      grid->lines[grid->nlines++] =
          (CMARKUP_CSS_GRID_LINE){hash, (uint8_t)(row + 1), 2, 1};
    }

    cols = cols ? cols : col;
  }

  return cols;
}

/* text's part before its '/' at the top (grid-template's rows), in out */
static void before_slash(const char *text, char *out, size_t cap) {
  const char *after = after_slash(text);
  size_t len = after ? (size_t)(after - text - 1) : strlen(text);

  snprintf(out, cap, "%.*s", (int)len, text);
}

/* grid-template-rows' (or grid-template's rows') count and line names
 * into grid; sizes aren't kept, strings (areas) not read here */
static void row_tracks(const CX *ctx, const char *text,
                       CMARKUP_CSS_GRID *grid) {
  if (strchr(text, '"') || strchr(text, '\'') || has_word(text, "auto-flow")) {
    return;
  }

  CMARKUP_CSS_GRID rows = {0};
  CSS_LEX lex = {.s = text, .n = strlen(text)};

  if (tracks(ctx, &lex, &rows, 0) != 0 || rows.fill) {
    return;
  }

  grid->nrows = rows.n > grid->nrows ? rows.n : grid->nrows;
  for (int i = 0; i < rows.nlines && grid->nlines < CMARKUP_CSS_GRID_LINES;
       i++) {
    grid->lines[grid->nlines] = rows.lines[i];
    grid->lines[grid->nlines++].row = 1;
  }
}

int cmarkup_css_grid(const char *const *values, float font,
                     const CMARKUP_CSS_MEDIA *media, CMARKUP_CSS_GRID *grid) {
  memset(grid, 0, sizeof *grid);
  if (!values[P_DISPLAY] || !has_word(values[P_DISPLAY], "grid")) {
    return 0;
  }

  CX ctx = {.font = font, .m = media};
  const char *cols = values[P_GRID_TEMPLATE_COLUMNS];
  const char *tmpl =
      values[P_GRID_TEMPLATE] ? values[P_GRID_TEMPLATE] : values[P_GRID];

  if (!cols && tmpl) {
    /* rows / columns ("auto-flow" there: no columns of its own) */
    cols = after_slash(tmpl);
    if (cols && has_word(cols, "auto-flow")) {
      cols = NULL;
    }
  }

  const char *area_text =
      values[P_GRID_TEMPLATE_AREAS] ? values[P_GRID_TEMPLATE_AREAS] : tmpl;
  int rows = 0;
  int from_areas = area_text ? areas(area_text, grid, &rows) : 0;

  if (cols) {
    CSS_LEX lex = {.s = cols, .n = strlen(cols)};
    if (tracks(&ctx, &lex, grid, 0) != 0) {
      return 0;
    }
  }

  /* the rows: the areas' strings, and those said (their names) */
  grid->nrows = (uint8_t)(rows < 64 ? rows : 64);
  if (values[P_GRID_TEMPLATE_ROWS]) {
    row_tracks(&ctx, values[P_GRID_TEMPLATE_ROWS], grid);
  }

  else if (tmpl && after_slash(tmpl)) {
    char row_text[512];
    before_slash(tmpl, row_text, sizeof row_text);
    row_tracks(&ctx, row_text, grid);
  }

  if (!cols && from_areas > 1) {
    /* columns from the areas alone: shares alike */
    for (int i = 0; i < from_areas && i < CMARKUP_CSS_TRACKS; i++) {
      grid->t[grid->n++] = track_of(100, 0, CMARKUP_CSS_TRACK_FR);
    }
  }

  return grid->fill || grid->n > 1;
}

/* one grid line (grid-column-start's, -end's): a number (*line, negative
 * from the end), span N (*span), a name (*name's hash); auto none */
static void grid_line(const char *text, size_t len, int8_t *line, uint8_t *span,
                      uint32_t *name) {
  CSS_LEX lex = {.s = text, .n = len};
  CSS_TOK token;
  int spanned = 0;

  for (int type; (type = next_tok(&lex, &token)) != CSS_EOF;) {
    if (type == CSS_IDENT && !strcasecmp(token.v, "span")) {
      spanned = 1;
    }

    else if (type == CSS_NUMBER && token.num != 0) {
      int count = token.num > 64 ? 64 : token.num < -64 ? -64 : (int)token.num;
      if (spanned) {
        *span = (uint8_t)(count > 0 ? count : 1);
      }

      else {
        *line = (int8_t)count;
      }
    }

    else if (type == CSS_IDENT && strcasecmp(token.v, "auto")) {
      *name = cmarkup_css_name_hash(token.v);
      *span = spanned ? (uint8_t)(*span ? *span : 1) : *span;
    }
  }
}

/* text's top-level parts split at '/' into parts[0..max): their count */
static int slashes(const char *text, const char **parts, size_t *lens,
                   int max) {
  CSS_LEX lex = {.s = text, .n = strlen(text)};
  CSS_TOK token;
  int count = 0;
  size_t from = 0;

  for (int depth = 0, type;
       (type = cmarkup_css_lex(&lex, &token)) != CSS_EOF;) {
    depth += type == CSS_FUNCTION || type == CSS_LPAREN ? 1
             : type == CSS_RPAREN                       ? -1
                                                        : 0;
    if (type == CSS_DELIM && token.delim == '/' && depth == 0 && count < max) {
      parts[count] = text + from;
      lens[count++] = token.start - from;
      from = token.end;
    }
  }

  if (count < max) {
    parts[count] = text + from;
    lens[count++] = strlen(text) - from;
  }

  return count;
}

void cmarkup_css_grid_item(const char *const *values, CMARKUP_CSS_BOX *box) {
  const char *parts[4];
  size_t lens[4];

  if (values[P_GRID_AREA]) {
    /* row-start / column-start / row-end / column-end, or one name for
     * all four; an end left out is its start's name, if a name */
    int nparts = slashes(values[P_GRID_AREA], parts, lens, 4);
    grid_line(parts[0], lens[0], &box->row_start, &box->row_span,
              &box->row_name[0]);

    if (nparts >= 3) {
      grid_line(parts[2], lens[2], &box->row_end, &box->row_span,
                &box->row_name[1]);
    }

    else {
      box->row_name[1] = box->row_name[0];
    }

    if (nparts == 1) {
      box->col_name[0] = box->col_name[1] = box->row_name[0];
    }

    else {
      grid_line(parts[1], lens[1], &box->col_start, &box->col_span,
                &box->col_name[0]);
      if (nparts >= 4) {
        grid_line(parts[3], lens[3], &box->col_end, &box->col_span,
                  &box->col_name[1]);
      }

      else {
        box->col_name[1] = box->col_name[0];
      }
    }
  }

  if (values[P_GRID_ROW]) {
    int nparts = slashes(values[P_GRID_ROW], parts, lens, 2);
    box->row_start = box->row_end = 0;
    box->row_span = 0;
    box->row_name[0] = box->row_name[1] = 0;
    grid_line(parts[0], lens[0], &box->row_start, &box->row_span,
              &box->row_name[0]);

    if (nparts == 2) {
      grid_line(parts[1], lens[1], &box->row_end, &box->row_span,
                &box->row_name[1]);
    }

    else {
      box->row_name[1] = box->row_name[0];
    }
  }

  if (values[P_GRID_ROW_START]) {
    grid_line(values[P_GRID_ROW_START], strlen(values[P_GRID_ROW_START]),
              &box->row_start, &box->row_span, &box->row_name[0]);
  }

  if (values[P_GRID_ROW_END]) {
    grid_line(values[P_GRID_ROW_END], strlen(values[P_GRID_ROW_END]),
              &box->row_end, &box->row_span, &box->row_name[1]);
  }

  if (values[P_GRID_COLUMN]) {
    int nparts = slashes(values[P_GRID_COLUMN], parts, lens, 2);
    box->col_start = box->col_end = 0;
    box->col_span = 0;
    box->col_name[0] = box->col_name[1] = 0;
    grid_line(parts[0], lens[0], &box->col_start, &box->col_span,
              &box->col_name[0]);

    if (nparts == 2) {
      grid_line(parts[1], lens[1], &box->col_end, &box->col_span,
                &box->col_name[1]);
    }

    else {
      box->col_name[1] = box->col_name[0];
    }
  }

  if (values[P_GRID_COLUMN_START]) {
    grid_line(values[P_GRID_COLUMN_START], strlen(values[P_GRID_COLUMN_START]),
              &box->col_start, &box->col_span, &box->col_name[0]);
  }

  if (values[P_GRID_COLUMN_END]) {
    grid_line(values[P_GRID_COLUMN_END], strlen(values[P_GRID_COLUMN_END]),
              &box->col_end, &box->col_span, &box->col_name[1]);
  }
}
