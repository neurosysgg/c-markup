/* strcasecmp is POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/css_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define PI 3.14159265358979323846

/* Colours (css.h): CSS colour values read into sRGB, and what an author's
 * colour says once the page is drawn in the terminal's own colours
 * (notes/web-subset.md, "Colours: close to the system theme"). */

typedef struct {
  const char *name;
  uint32_t rgb;
} NAMED;

/* css-color-4's named colours, sorted for bsearch */
static const NAMED named[] = {
    {"aliceblue", 0xf0f8ff},
    {"antiquewhite", 0xfaebd7},
    {"aqua", 0x00ffff},
    {"aquamarine", 0x7fffd4},
    {"azure", 0xf0ffff},
    {"beige", 0xf5f5dc},
    {"bisque", 0xffe4c4},
    {"black", 0x000000},
    {"blanchedalmond", 0xffebcd},
    {"blue", 0x0000ff},
    {"blueviolet", 0x8a2be2},
    {"brown", 0xa52a2a},
    {"burlywood", 0xdeb887},
    {"cadetblue", 0x5f9ea0},
    {"chartreuse", 0x7fff00},
    {"chocolate", 0xd2691e},
    {"coral", 0xff7f50},
    {"cornflowerblue", 0x6495ed},
    {"cornsilk", 0xfff8dc},
    {"crimson", 0xdc143c},
    {"cyan", 0x00ffff},
    {"darkblue", 0x00008b},
    {"darkcyan", 0x008b8b},
    {"darkgoldenrod", 0xb8860b},
    {"darkgray", 0xa9a9a9},
    {"darkgreen", 0x006400},
    {"darkgrey", 0xa9a9a9},
    {"darkkhaki", 0xbdb76b},
    {"darkmagenta", 0x8b008b},
    {"darkolivegreen", 0x556b2f},
    {"darkorange", 0xff8c00},
    {"darkorchid", 0x9932cc},
    {"darkred", 0x8b0000},
    {"darksalmon", 0xe9967a},
    {"darkseagreen", 0x8fbc8f},
    {"darkslateblue", 0x483d8b},
    {"darkslategray", 0x2f4f4f},
    {"darkslategrey", 0x2f4f4f},
    {"darkturquoise", 0x00ced1},
    {"darkviolet", 0x9400d3},
    {"deeppink", 0xff1493},
    {"deepskyblue", 0x00bfff},
    {"dimgray", 0x696969},
    {"dimgrey", 0x696969},
    {"dodgerblue", 0x1e90ff},
    {"firebrick", 0xb22222},
    {"floralwhite", 0xfffaf0},
    {"forestgreen", 0x228b22},
    {"fuchsia", 0xff00ff},
    {"gainsboro", 0xdcdcdc},
    {"ghostwhite", 0xf8f8ff},
    {"gold", 0xffd700},
    {"goldenrod", 0xdaa520},
    {"gray", 0x808080},
    {"green", 0x008000},
    {"greenyellow", 0xadff2f},
    {"grey", 0x808080},
    {"honeydew", 0xf0fff0},
    {"hotpink", 0xff69b4},
    {"indianred", 0xcd5c5c},
    {"indigo", 0x4b0082},
    {"ivory", 0xfffff0},
    {"khaki", 0xf0e68c},
    {"lavender", 0xe6e6fa},
    {"lavenderblush", 0xfff0f5},
    {"lawngreen", 0x7cfc00},
    {"lemonchiffon", 0xfffacd},
    {"lightblue", 0xadd8e6},
    {"lightcoral", 0xf08080},
    {"lightcyan", 0xe0ffff},
    {"lightgoldenrodyellow", 0xfafad2},
    {"lightgray", 0xd3d3d3},
    {"lightgreen", 0x90ee90},
    {"lightgrey", 0xd3d3d3},
    {"lightpink", 0xffb6c1},
    {"lightsalmon", 0xffa07a},
    {"lightseagreen", 0x20b2aa},
    {"lightskyblue", 0x87cefa},
    {"lightslategray", 0x778899},
    {"lightslategrey", 0x778899},
    {"lightsteelblue", 0xb0c4de},
    {"lightyellow", 0xffffe0},
    {"lime", 0x00ff00},
    {"limegreen", 0x32cd32},
    {"linen", 0xfaf0e6},
    {"magenta", 0xff00ff},
    {"maroon", 0x800000},
    {"mediumaquamarine", 0x66cdaa},
    {"mediumblue", 0x0000cd},
    {"mediumorchid", 0xba55d3},
    {"mediumpurple", 0x9370db},
    {"mediumseagreen", 0x3cb371},
    {"mediumslateblue", 0x7b68ee},
    {"mediumspringgreen", 0x00fa9a},
    {"mediumturquoise", 0x48d1cc},
    {"mediumvioletred", 0xc71585},
    {"midnightblue", 0x191970},
    {"mintcream", 0xf5fffa},
    {"mistyrose", 0xffe4e1},
    {"moccasin", 0xffe4b5},
    {"navajowhite", 0xffdead},
    {"navy", 0x000080},
    {"oldlace", 0xfdf5e6},
    {"olive", 0x808000},
    {"olivedrab", 0x6b8e23},
    {"orange", 0xffa500},
    {"orangered", 0xff4500},
    {"orchid", 0xda70d6},
    {"palegoldenrod", 0xeee8aa},
    {"palegreen", 0x98fb98},
    {"paleturquoise", 0xafeeee},
    {"palevioletred", 0xdb7093},
    {"papayawhip", 0xffefd5},
    {"peachpuff", 0xffdab9},
    {"peru", 0xcd853f},
    {"pink", 0xffc0cb},
    {"plum", 0xdda0dd},
    {"powderblue", 0xb0e0e6},
    {"purple", 0x800080},
    {"rebeccapurple", 0x663399},
    {"red", 0xff0000},
    {"rosybrown", 0xbc8f8f},
    {"royalblue", 0x4169e1},
    {"saddlebrown", 0x8b4513},
    {"salmon", 0xfa8072},
    {"sandybrown", 0xf4a460},
    {"seagreen", 0x2e8b57},
    {"seashell", 0xfff5ee},
    {"sienna", 0xa0522d},
    {"silver", 0xc0c0c0},
    {"skyblue", 0x87ceeb},
    {"slateblue", 0x6a5acd},
    {"slategray", 0x708090},
    {"slategrey", 0x708090},
    {"snow", 0xfffafa},
    {"springgreen", 0x00ff7f},
    {"steelblue", 0x4682b4},
    {"tan", 0xd2b48c},
    {"teal", 0x008080},
    {"thistle", 0xd8bfd8},
    {"tomato", 0xff6347},
    {"turquoise", 0x40e0d0},
    {"violet", 0xee82ee},
    {"wheat", 0xf5deb3},
    {"white", 0xffffff},
    {"whitesmoke", 0xf5f5f5},
    {"yellow", 0xffff00},
    {"yellowgreen", 0x9acd32},
};

static int by_name(const void *key, const void *entry) {
  return strcasecmp(key, ((const NAMED *)entry)->name);
}

static double clamp01(double x) { return x < 0 ? 0 : x > 1 ? 1 : x; }

static uint32_t rgb_of(double r, double g, double b) {
  return (uint32_t)lround(clamp01(r) * 255) << 16 |
         (uint32_t)lround(clamp01(g) * 255) << 8 |
         (uint32_t)lround(clamp01(b) * 255);
}

/* a hue in degrees (deg, turn, rad, grad, or a number) */
static double hue_deg(const CSS_TOK *token) {
  double h = token->num;
  if (token->type == CSS_DIMENSION) {
    h = !strcasecmp(token->unit, "turn")   ? h * 360
        : !strcasecmp(token->unit, "rad")  ? h * 180 / PI
        : !strcasecmp(token->unit, "grad") ? h * 0.9
                                           : h;
  }

  h = fmod(h, 360);
  return h < 0 ? h + 360 : h;
}

static double hsl_channel(double h, double s, double l, int n) {
  double k = fmod(n + h / 30, 12);
  double a = s * (l < 1 - l ? l : 1 - l);
  double m = k - 3 < 9 - k ? k - 3 : 9 - k;

  m = m < 1 ? m : 1;
  return l - a * (m > -1 ? m : -1);
}

static double srgb_gamma(double x) {
  x = clamp01(x);
  return x <= 0.0031308 ? 12.92 * x : 1.055 * pow(x, 1 / 2.4) - 0.055;
}

static uint32_t from_oklab(double L, double a, double b) {
  double l = L + 0.3963377774 * a + 0.2158037573 * b;
  double m = L - 0.1055613458 * a - 0.0638541728 * b;
  double s = L - 0.0894841775 * a - 1.2914855480 * b;

  l = l * l * l;
  m = m * m * m;
  s = s * s * s;

  return rgb_of(
      srgb_gamma(4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s),
      srgb_gamma(-1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s),
      srgb_gamma(-0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s));
}

static int hexval(char ch) {
  return ch >= '0' && ch <= '9'   ? ch - '0'
         : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10
         : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10
                                  : -1;
}

/* #rgb, #rgba, #rrggbb, #rrggbbaa (text without the '#'): 1 if it's one */
static int hex(const char *text, size_t len, uint32_t *rgb, int *alpha) {
  int digits[8];
  if (len != 3 && len != 4 && len != 6 && len != 8) {
    return 0;
  }

  for (size_t i = 0; i < len; i++) {
    if ((digits[i] = hexval(text[i])) < 0) {
      return 0;
    }
  }

  int short_ = len <= 4;
  int channels[4] = {0, 0, 0, 255};

  for (size_t i = 0; i < (short_ ? len : len / 2); i++) {
    channels[i] =
        short_ ? digits[i] * 17 : digits[i * 2] * 16 + digits[i * 2 + 1];
  }

  *rgb = (uint32_t)channels[0] << 16 | (uint32_t)channels[1] << 8 |
         (uint32_t)channels[2];
  *alpha = channels[3];
  return 1;
}

/* a colour function's arguments after its name: up to 3 channels and an
 * alpha (after '/' or a fourth comma's), "none" as 0. 1 if read to ')' */
static int args(CSS_LEX *lex, CSS_TOK channels[3], double *alpha) {
  CSS_TOK token;
  int count = 0;
  int slash = 0;

  *alpha = 1;
  while (cmarkup_css_lex(lex, &token) != CSS_EOF && token.type != CSS_RPAREN) {
    if (token.type == CSS_WS || token.type == CSS_COMMA) {
      continue;
    }

    if (token.type == CSS_DELIM && token.delim == '/') {
      slash = 1;
      continue;
    }

    if (token.type == CSS_IDENT && !strcasecmp(token.v, "none")) {
      token.type = CSS_NUMBER;
      token.num = 0;
    }

    if (token.type != CSS_NUMBER && token.type != CSS_PERCENT &&
        token.type != CSS_DIMENSION) {
      if (token.type == CSS_FUNCTION || token.type == CSS_LPAREN) {
        cmarkup_css_skip_block(lex,
                               CSS_RPAREN); /* calc(), from ...: not ours */
      }

      return 0;
    }

    if (slash || count == 3) {
      *alpha = token.type == CSS_PERCENT ? token.num / 100 : token.num;
      slash = 0;
      count = 4;
    }

    else if (count < 3) {
      channels[count++] = token;
    }
  }

  return token.type == CSS_RPAREN && count >= 3;
}

/* a channel as 0-1: a percentage, else the number over full */
static double unit(const CSS_TOK *token, double full) {
  return token->type == CSS_PERCENT ? token->num / 100 : token->num / full;
}

static int color_at(CSS_LEX *lex, const CSS_TOK *token, uint32_t cur, int dark,
                    uint32_t *rgb, int *alpha);

/* the colour function token names (its '(' taken) */
static int function(CSS_LEX *lex, const CSS_TOK *token, uint32_t cur, int dark,
                    uint32_t *rgb, int *alpha) {
  const char *name = token->v;
  if (!strcasecmp(name, "light-dark")) {
    uint32_t colors[2] = {0, 0};
    int alphas[2] = {0, 0};
    int got = 0;
    CSS_TOK next;

    while (got < 2 && cmarkup_css_lex(lex, &next) != CSS_EOF &&
           next.type != CSS_RPAREN) {
      if (next.type == CSS_WS || next.type == CSS_COMMA) {
        continue;
      }

      if (!color_at(lex, &next, cur, dark, &colors[got], &alphas[got])) {
        return 0;
      }

      got++;
    }

    if (got < 2) {
      return 0;
    }

    cmarkup_css_skip_block(lex, CSS_RPAREN);
    *rgb = colors[dark != 0];
    *alpha = alphas[dark != 0];

    return 1;
  }

  CSS_TOK channels[3] = {{0}};
  double opacity;

  if (!args(lex, channels, &opacity)) {
    return 0;
  }

  *alpha = (int)lround(clamp01(opacity) * 255);
  if (!strcasecmp(name, "rgb") || !strcasecmp(name, "rgba")) {
    *rgb = rgb_of(unit(&channels[0], 255), unit(&channels[1], 255),
                  unit(&channels[2], 255));
  }

  else if (!strcasecmp(name, "hsl") || !strcasecmp(name, "hsla")) {
    double h = hue_deg(&channels[0]);
    double s = clamp01(unit(&channels[1], 100));
    double l = clamp01(unit(&channels[2], 100));

    *rgb = rgb_of(hsl_channel(h, s, l, 0), hsl_channel(h, s, l, 8),
                  hsl_channel(h, s, l, 4));
  }

  else if (!strcasecmp(name, "hwb")) {
    double h = hue_deg(&channels[0]);
    double w = clamp01(unit(&channels[1], 100));
    double b = clamp01(unit(&channels[2], 100));

    if (w + b >= 1) {
      double grey = w / (w + b);
      *rgb = rgb_of(grey, grey, grey);
    }

    else {
      double mixed[3];
      for (int i = 0; i < 3; i++) {
        mixed[i] =
            hsl_channel(h, 1, 0.5, (int[]){0, 8, 4}[i]) * (1 - w - b) + w;
      }

      *rgb = rgb_of(mixed[0], mixed[1], mixed[2]);
    }
  }

  else if (!strcasecmp(name, "oklab")) {
    *rgb =
        from_oklab(unit(&channels[0], 1),
                   channels[1].type == CSS_PERCENT ? channels[1].num / 100 * 0.4
                                                   : channels[1].num,
                   channels[2].type == CSS_PERCENT ? channels[2].num / 100 * 0.4
                                                   : channels[2].num);
  }

  else if (!strcasecmp(name, "oklch")) {
    double c = channels[1].type == CSS_PERCENT ? channels[1].num / 100 * 0.4
                                               : channels[1].num;
    double h = hue_deg(&channels[2]) * PI / 180;

    *rgb = from_oklab(unit(&channels[0], 1), c * cos(h), c * sin(h));
  }

  else {
    return 0;
  }

  return 1;
}

static int color_at(CSS_LEX *lex, const CSS_TOK *token, uint32_t cur, int dark,
                    uint32_t *rgb, int *alpha) {
  if (token->type == CSS_HASH) {
    return hex(token->v, strlen(token->v), rgb, alpha);
  }

  if (token->type == CSS_FUNCTION) {
    /* another function (a gradient): not taken, its colours may be read */
    static const char *const functions[] = {
        "rgb", "rgba", "hsl", "hsla", "hwb", "oklab", "oklch", "light-dark"};
    for (size_t i = 0; i < sizeof functions / sizeof *functions; i++) {
      if (!strcasecmp(token->v, functions[i])) {
        return function(lex, token, cur, dark, rgb, alpha);
      }
    }

    return 0;
  }

  if (token->type != CSS_IDENT) {
    return 0;
  }

  *alpha = 255;
  if (!strcasecmp(token->v, "currentcolor")) {
    *rgb = cur;
    return 1;
  }

  if (!strcasecmp(token->v, "transparent")) {
    *rgb = 0;
    *alpha = 0;
    return 1;
  }

  /* the system colours a page uses for its own paper and ink */
  if (!strcasecmp(token->v, "canvas") || !strcasecmp(token->v, "field") ||
      !strcasecmp(token->v, "buttonface")) {
    *rgb = 0xffffff;
    return 1;
  }

  if (!strcasecmp(token->v, "canvastext") ||
      !strcasecmp(token->v, "fieldtext") ||
      !strcasecmp(token->v, "buttontext")) {
    *rgb = 0;
    return 1;
  }

  const NAMED *found = bsearch(token->v, named, sizeof named / sizeof *named,
                               sizeof *named, by_name);
  if (found) {
    *rgb = found->rgb;
  }

  return found != NULL;
}

int cmarkup_css_color(const char *value, int any, uint32_t cur, int dark,
                      uint32_t *rgb, int *alpha) {
  /* HTML's legacy colours: bgcolor="FFFFFF", hex without its '#' */
  size_t len = strlen(value);
  while (len && (value[len - 1] == ' ' || value[len - 1] == '\t')) {
    len--;
  }

  while (len && (*value == ' ' || *value == '\t')) {
    value++;
    len--;
  }

  if ((len == 3 || len == 6) && hex(value, len, rgb, alpha)) {
    return 1;
  }

  CSS_LEX lex = {.s = value, .n = len};
  CSS_TOK token;

  while (cmarkup_css_lex(&lex, &token) != CSS_EOF) {
    if (token.type == CSS_WS) {
      continue;
    }

    if (color_at(&lex, &token, cur, dark, rgb, alpha)) {
      return 1;
    }

    if (!any) {
      return 0;
    }
  }

  return 0;
}

uint32_t cmarkup_css_blend(uint32_t over, int alpha, uint32_t under) {
  uint32_t out = 0;
  for (int shift = 16; shift >= 0; shift -= 8) {
    int top = (int)(over >> shift & 0xff);
    int bottom = (int)(under >> shift & 0xff);

    out |= (uint32_t)((top * alpha + bottom * (255 - alpha) + 127) / 255)
           << shift;
  }

  return out;
}

/* how light, 0-255 (Rec. 601) */
static int luma(uint32_t rgb) {
  return (int)((rgb >> 16 & 0xff) * 299 + (rgb >> 8 & 0xff) * 587 +
               (rgb & 0xff) * 114) /
         1000;
}

/* a colour's hue (CMARKUP_CSS_HUE_RED..), chroma over 0 */
static int hue_of(int r, int g, int b, int max, int chroma) {
  double h = max == r   ? fmod((double)(g - b) / chroma + 6, 6)
             : max == g ? (double)(b - r) / chroma + 2
                        : (double)(r - g) / chroma + 4;
  h *= 60;
  return h < 15 || h >= 330 ? CMARKUP_CSS_HUE_RED
         : h < 65           ? CMARKUP_CSS_HUE_YELLOW
         : h < 170          ? CMARKUP_CSS_HUE_GREEN
         : h < 200          ? CMARKUP_CSS_HUE_CYAN
         : h < 260          ? CMARKUP_CSS_HUE_BLUE
                            : CMARKUP_CSS_HUE_MAGENTA;
}

int cmarkup_css_hue(uint32_t rgb, uint32_t bg, uint32_t body) {
  if (rgb == body) {
    return CMARKUP_CSS_HUE_NONE; /* the page's own ink says nothing */
  }

  int r = (int)(rgb >> 16 & 0xff);
  int g = (int)(rgb >> 8 & 0xff);
  int b = (int)(rgb & 0xff);
  int max = r > g ? (r > b ? r : b) : (g > b ? g : b);
  int min = r < g ? (r < b ? r : b) : (g < b ? g : b);
  int chroma = max - min;

  if (chroma < 64) {
    /* a grey (or nearly): fainter than the page's text = secondary (on a
     * paper the page's ink doesn't read on, than a text that would) */
    int contrast = abs(luma(rgb) - luma(bg));
    int full_contrast = abs(luma(body) - luma(bg));

    full_contrast = full_contrast > 200 ? full_contrast : 200;
    return contrast * 100 < full_contrast * 74 ? CMARKUP_CSS_HUE_DIM
                                               : CMARKUP_CSS_HUE_NONE;
  }

  return hue_of(r, g, b, max, chroma);
}

int cmarkup_css_panel(uint32_t rgb, uint32_t paper) {
  int r = (int)(rgb >> 16 & 0xff);
  int g = (int)(rgb >> 8 & 0xff);
  int b = (int)(rgb & 0xff);
  int furthest = 0;

  for (int shift = 0; shift < 24; shift += 8) {
    int diff = abs((int)(rgb >> shift & 0xff) - (int)(paper >> shift & 0xff));
    furthest = diff > furthest ? diff : furthest;
  }

  if (furthest <= 6) {
    return CMARKUP_CSS_PANEL_NONE;
  }

  int max = r > g ? (r > b ? r : b) : (g > b ? g : b);
  int min = r < g ? (r < b ? r : b) : (g < b ? g : b);
  int chroma = max - min;

  /* a colour by its saturation, so pale ones count (GitHub's #ddf4ff) */
  if (chroma >= 24 && chroma * 100 >= 35 * (255 - abs(max + min - 255))) {
    return CMARKUP_CSS_PANEL_RED + hue_of(r, g, b, max, chroma) -
           CMARKUP_CSS_HUE_RED;
  }

  return abs(luma(rgb) - luma(paper)) < 48 ? CMARKUP_CSS_PANEL_LIGHT
                                           : CMARKUP_CSS_PANEL_FACE;
}
