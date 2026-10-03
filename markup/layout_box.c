#include "markup/layout_internal.h"

#include "ctui.h"

#include <stdlib.h>
#include <string.h>

/* CSS boxes in cells (w2): a box's margins and padding as columns, its
 * borders as box-drawing lines, its width; a flex row's items side by
 * side, measured at their natural widths (memoized: nested rows measure
 * the same nodes) and shared out when they don't fit. */

/* widths w[0..n) for things whose natural widths are nat[] in avail
 * columns: all of theirs if they fit; else the narrow ones keep theirs
 * and the rest share what's left evenly (water filling) */
void ctui_wm_markup_share(const int *nat, int n, int avail, int *w) {
  int sum = 0;
  for (int i = 0; i < n; i++) {
    w[i] = nat[i] < 1 ? 1 : nat[i];
    sum += w[i];
  }
  if (sum <= avail || n == 0) {
    return;
  }
  char *done = calloc((size_t)n, 1);
  if (!done) {
    for (int i = 0; i < n; i++) {
      w[i] = avail / n > 1 ? avail / n : 1;
    }
    return;
  }
  int left = avail, open = n;
  for (int changed = 1; changed && open > 0;) {
    changed = 0;
    int fair = left / open;
    for (int i = 0; i < n; i++) {
      if (!done[i] && w[i] <= fair) {
        done[i] = 1;
        left -= w[i];
        open--;
        changed = 1;
      }
    }
  }
  int extra = open ? left % open : 0;
  for (int i = 0; i < n; i++) {
    if (!done[i]) {
      w[i] = left / open + (extra-- > 0);
      w[i] = w[i] < 1 ? 1 : w[i];
    }
  }
  free(done);
}

/* the box frame o->frames[nf] split by its sides' styles and colours
 * (CSS's per side): it keeps the first side's, each other kind of side a
 * frame of its own over the same cells (drawn over it, no fill) */
static void split_sides(MU_OUT *o, int nf, const CTUI_WM_CSS_BOX *b) {
  const CTUI_WM_MARKUP_FRAME f0 = o->frames[nf];
  int done = 0, first = 1;
  for (int i = 0; i < 4; i++) {
    if (!(f0.sides & (1 << i)) || (done & (1 << i))) {
      continue;
    }
    int st = b->border_style[i] ? b->border_style[i] : f0.style;
    int hue = b->side_hue[i];
    int mask = 0;
    for (int k = i; k < 4; k++) {
      int sk = b->border_style[k] ? b->border_style[k] : f0.style;
      int hk = b->side_hue[k];
      if ((f0.sides & (1 << k)) && !(done & (1 << k)) && sk == st &&
          hk == hue) {
        mask |= 1 << k;
      }
    }
    done |= mask;
    if (first) {
      o->frames[nf].sides = (uint8_t)mask;
      o->frames[nf].style = (uint8_t)st;
      o->frames[nf].ink = (uint8_t)hue;
      first = 0;
      continue;
    }
    int n = o->nframes;
    ctui_wm_markup_frame(o, f0.first, f0.last, f0.col, f0.cols, st, mask, f0.px,
                         f0.flush);
    if (o->nframes > n) {
      CTUI_WM_MARKUP_FRAME *g = &o->frames[n];
      g->depth = f0.depth;
      g->ink = (uint8_t)hue;
      g->gap = (mask & (1 << CTUI_WM_CSS_TOP)) ? f0.gap : 0;
      g->gap_cols = (mask & (1 << CTUI_WM_CSS_TOP)) ? f0.gap_cols : 0;
    }
  }
}

static void memo_put(MU_MEMO *mm, const MU_NODE *n, int w);

/* n's widest line laid out unwrapped */
int ctui_wm_markup_natural(const MU_LAY *L, const MU_NODE *n) {
  MU_MEMO *mm = L->memo;
  uintptr_t h = ((uintptr_t)n >> 4) * 2654435761u;
  for (int i = 0; mm && mm->cap; i++) {
    const MU_NAT *x = &mm->t[(h + (uintptr_t)i) & (uintptr_t)(mm->cap - 1)];
    if (x->n == n) {
      return x->w;
    }
    if (x->n == NULL) {
      break;
    }
  }
  MU_OUT sub = {0};
  ctui_wm_markup_block(L, &sub, n, MEASURE);
  int w = 0;
  for (int i = 0; i < sub.nlines; i++) {
    int lw = ctui_wm_markup_line_width(&sub, i);
    w = lw > w ? lw : w;
  }
  ctui_wm_markup_out_free(&sub);
  if (mm) {
    memo_put(mm, n, w);
  }
  return w;
}

static void memo_put(MU_MEMO *mm, const MU_NODE *n, int w) {
  if ((mm->used + 1) * 2 > mm->cap) {
    int cap = mm->cap ? mm->cap * 2 : 64;
    MU_NAT *t = calloc((size_t)cap, sizeof *t);
    if (!t) {
      return;
    }
    for (int i = 0; i < mm->cap; i++) {
      if (!mm->t[i].n) {
        continue;
      }
      uintptr_t h = ((uintptr_t)mm->t[i].n >> 4) * 2654435761u;
      size_t k = h & (uintptr_t)(cap - 1);
      while (t[k].n) {
        k = (k + 1) & (size_t)(cap - 1);
      }
      t[k] = mm->t[i];
    }
    free(mm->t);
    mm->t = t;
    mm->cap = cap;
  }
  uintptr_t h = ((uintptr_t)n >> 4) * 2654435761u;
  size_t k = h & (uintptr_t)(mm->cap - 1);
  while (mm->t[k].n && mm->t[k].n != n) {
    k = (k + 1) & (size_t)(mm->cap - 1);
  }
  mm->used += mm->t[k].n == NULL;
  mm->t[k] = (MU_NAT){n, w};
}

/* --- CSS boxes (w2) --- */

/* a percentage size z of width in columns (its off columns more) */
static int pct_in(const CTUI_WM_CSS_SIZE *z, int width) {
  int c = (int)((long)width * z->v / 100) + z->off;
  return c > 0 ? c : 0;
}

/* the size z of a box in width columns (-1: none; a percentage of a
 * width being measured is none too) */
static int size_in(const CTUI_WM_CSS_SIZE *z, int width) {
  if (z->v < 0 ||
      (z->pct && ((z->v >= 100 && z->off >= 0) || MEASURING(width)))) {
    return -1;
  }
  return z->pct ? pct_in(z, width) : z->v;
}

/* a flex item's size z in width columns: as size_in(), but 100% is the
 * whole row */
static int basis_in(const CTUI_WM_CSS_SIZE *z, int width) {
  if (z->v < 0 || (z->pct && MEASURING(width))) {
    return -1;
  }
  return z->pct ? pct_in(z, width) : z->v;
}

void ctui_wm_markup_trim(MU_OUT *o) {
  if (o->nlines == 0) {
    return;
  }
  CTUI_WM_MARKUP_LINE *l = &o->lines[o->nlines - 1];
  while (l->nrun) {
    CTUI_WM_MARKUP_RUN *r = &o->runs[l->run + l->nrun - 1];
    if (r->span >= 0 || r->link >= 0 || l->fill) {
      return;
    }
    while (r->len && o->text.s[r->off + r->len - 1] == ' ') {
      r->len--;
    }
    if (r->len) {
      return;
    }
    l->nrun--;
    o->nruns--; /* the last run of all: lines are built in order */
  }
}

/* n blanks, a control's (ctl, 0 = none) */
static void spaces_ctl(MU_OUT *o, int n, int role, int ctl) {
  static const char sp[] = "                                ";
  while (n > 0) {
    int k = n > 32 ? 32 : n;
    ctui_wm_markup_run_ctl(o, sp, (size_t)k, role, ctl);
    n -= k;
  }
}

static void spaces(MU_OUT *o, int n, int role) { spaces_ctl(o, n, role, 0); }

/* 1 if the one line sub holds can be a chip: nothing on it is a control
 * already, nothing fills the row */
static int chip_fits(const MU_OUT *sub) {
  if (sub->nlines != 1 || sub->lines[0].fill) {
    return 0;
  }
  const CTUI_WM_MARKUP_LINE *l = &sub->lines[0];
  for (uint32_t r = l->run; r < l->run + l->nrun; r++) {
    if (sub->runs[r].ctl) {
      return 0;
    }
  }
  return 1;
}

/* sub's one line as a chip: its edges a column each (blank where the
 * frame is drawn), the padding and the rest of the inner width the
 * chip's too, so the frame takes in all of it */
static void chip(const MU_LAY *L, MU_OUT *o, MU_OUT *sub, int lead, int pl,
                 int inner, int pr, int after) {
  *L->chip_id = *L->chip_id % 255 + 1;
  int ctl = CTUI_WM_MARKUP_CTL_CHIP | *L->chip_id << 8;
  int edge = ctl | CTUI_WM_MARKUP_CTL_EDGE;
  ctui_wm_markup_line_new(o, 0);
  spaces(o, lead, CTUI_WM_MARKUP_TEXT);
  ctui_wm_markup_run_ctl(o, "│", strlen("│"), CTUI_WM_MARKUP_DIM, edge);
  spaces_ctl(o, pl, CTUI_WM_MARKUP_TEXT, ctl);
  ctui_wm_markup_copy_line_as(o, sub, 0, ctl);
  int rest = inner - ctui_wm_markup_line_width(sub, 0);
  spaces_ctl(o, (rest > 0 ? rest : 0) + pr, CTUI_WM_MARKUP_TEXT, ctl);
  ctui_wm_markup_run_ctl(o, "│", strlen("│"), CTUI_WM_MARKUP_DIM, edge);
  spaces(o, after, CTUI_WM_MARKUP_TEXT);
}

/* a border's lines in box drawing, by its style: across (0) and down
 * (1) */
static const char *line_of(int style, int down) {
  switch (style) {
  case CTUI_WM_CSS_BORDER_DOUBLE:
    return down ? "║" : "═";
  case CTUI_WM_CSS_BORDER_DASHED:
    return down ? "┆" : "┄";
  case CTUI_WM_CSS_BORDER_DOTTED:
    return down ? "┊" : "┈";
  default:
    return down ? "│" : "─";
  }
}

/* one of a box's border lines: a top (corners l, r) or bottom one, its
 * line by style, in role (blank where frames are drawn: L->frames) */
static void edge(const MU_LAY *L, MU_OUT *o, int lead, const char *l, int mid,
                 const char *r, int style, int role) {
  ctui_wm_markup_line_new(o, 0);
  spaces(o, lead, CTUI_WM_MARKUP_TEXT);
  if (L->frames) {
    spaces(o, (l ? 1 : 0) + mid + (r ? 1 : 0), CTUI_WM_MARKUP_TEXT);
    return;
  }
  if (l) {
    ctui_wm_markup_run_add(o, l, strlen(l), role, 0, -1);
  }
  ctui_wm_markup_repeat(o, line_of(style, 0), mid, role);
  if (r) {
    ctui_wm_markup_run_add(o, r, strlen(r), role, 0, -1);
  }
}

/* a box's side line (blank where frames are drawn) */
static void side_line(const MU_LAY *L, MU_OUT *o, int style, int role) {
  const char *s = L->frames ? " " : line_of(style, 1);
  ctui_wm_markup_run_add(o, s, strlen(s),
                         L->frames ? CTUI_WM_MARKUP_TEXT : role, 0, -1);
}

/* n's first block, if it's a legend (a fieldset's: put in its top edge) */
static const MU_NODE *legend_of(const MU_LAY *L, const MU_NODE *n) {
  for (int i = 0; i < n->nkids; i++) {
    if (!ctui_wm_markup_empty(L, n->kids[i])) {
      return n->kids[i]->legend ? n->kids[i] : NULL;
    }
  }
  return NULL;
}

/* where frames are drawn, a box's padding of px over a line drawn
 * through the middle of its edge row: that row holds a gap of a few px
 * (the edge then along its outer side, *flush), a wide one a line more;
 * with no edge there, the lines it takes in the panel */
static int pad_lines(int px, int edged, int *flush) {
  if (edged) {
    *flush = px >= 6;
    return px >= 40;
  }
  *flush = 1;
  return px < 6 ? 0 : px < 40 ? 1 : 2;
}

/* n's content in its box: margins and padding as columns, borders as
 * lines (a side each; a chip's two columns when L says so and it is one
 * line), a width or max-width (auto margins centring it).
 * A side takes at most a tenth of the width -- a mail's nested cells add
 * their paddings up -- and a box too narrow for its sides draws its
 * content alone. Vertical margins aren't drawn (the blank line between
 * blocks stands for them; where frames are drawn, the lines blocks()
 * leaves), vertical padding only inside a border.
 * Where frames are drawn (L->frames) a shadow raises the box (edges all
 * round), a fieldset without a border has 95's groove, a background is
 * painted inside (n->panel: then padding counts inside it too), a
 * fieldset's legend sits in the top edge. */
void ctui_wm_markup_box(const MU_LAY *L, MU_OUT *o, const MU_NODE *n,
                        int width) {
  const CTUI_WM_CSS_BOX *b = &n->box;
  int measuring = MEASURING(width);
  int cap = measuring ? 64 : width / 10 > 2 ? width / 10 : 2;
  int shadow = L->frames ? b->shadow : 0;
  int groove = L->frames && n->fieldset && !b->border[0] && !b->border[1] &&
               !b->border[2] && !b->border[3];
  int panel = L->frames ? n->panel : 0;
  int on[4];
  for (int k = 0; k < 4; k++) {
    on[k] = b->border[k] || shadow || groove;
  }
  int side[2][3]; /* left, right: margin, border, padding */
  for (int k = 0; k < 2; k++) {
    int s = k ? CTUI_WM_CSS_RIGHT : CTUI_WM_CSS_LEFT;
    int pad = b->pad[s] > 0 ? b->pad[s] : 0;
    int mar = b->margin[s] > 0 ? b->margin[s] : 0;
    /* columns are dear: padding keeps two at most, a margin four */
    pad = pad > 2 ? 2 : pad;
    mar = mar > 4 ? 4 : mar;
    pad = pad > cap ? cap : pad;
    mar = mar > cap - pad ? cap - pad : mar;
    side[k][0] = mar;
    side[k][1] = on[s];
    /* text against a border reads as part of it: a column at least (the
     * same against a panel's edge) */
    side[k][2] = (on[s] || panel) && pad < 1 ? 1 : pad;
  }
  int avail = width - side[0][0] - side[1][0];
  int w = avail;
  /* a flex row's item is as wide as the row made it, a float as the
   * blocks beside it did (kids()) */
  /* (an <li>'s box is inside its item: the item is the row's) */
  const MU_NODE *up = n->parent;
  if (up && up->type == MU_ITEM && ctui_wm_markup_item_box(up) == n) {
    up = up->parent;
  }
  int item = (up && up->boxed &&
              (up->box.flow == CTUI_WM_CSS_FLEX_ROW ||
               up->box.flow == CTUI_WM_CSS_GRID_FLOW)) ||
             b->floated;
  int sw = item ? -1 : size_in(&b->width, width);
  int mx = item ? -1 : size_in(&b->max_width, width);
  if (sw >= 0 && sw < w) {
    w = sw;
  }
  if (mx >= 0 && mx < w) {
    w = mx;
  }
  /* a width narrower than a few words reads as a column of single words */
  if (w < avail && w < 20) {
    w = avail < 20 ? avail : 20;
  }
  int lead = side[0][0];
  if (!measuring && w < avail) {
    int left = b->auto_margin & (1u << CTUI_WM_CSS_LEFT);
    int right = b->auto_margin & (1u << CTUI_WM_CSS_RIGHT);
    lead += left && right ? (avail - w) / 2 : left ? avail - w : 0;
  }
  int bl = side[0][1], br = side[1][1];
  int bt = on[CTUI_WM_CSS_TOP], bb = on[CTUI_WM_CSS_BOTTOM];
  int pl = side[0][2], pr = side[1][2];
  int inner = w - bl - br - pl - pr;
  /* too narrow for its sides, unless all of it fits (a tag, a badge) */
  if (inner < 8 &&
      (inner < 1 || (!measuring && ctui_wm_markup_natural(L, n) > w))) {
    bl = br = bt = bb = pl = pr = 0;
    inner = w;
  }
  /* a legend in the top edge: laid out on its own, not among the rest */
  const MU_NODE *lg =
      L->frames && !measuring && bt && n->fieldset ? legend_of(L, n) : NULL;
  MU_LAY inside = *L;
  inside.skip = lg ? lg : L->skip;
  MU_OUT sub = {0};
  ctui_wm_markup_content(&inside, &sub, n, inner < 1 ? 1 : inner);
  if (sub.nlines == 0 && !lg) {
    ctui_wm_markup_out_free(&sub);
    return;
  }
  if (measuring && sw < 0) {
    /* measured: as wide as what it holds */
    inner = 1;
    for (int i = 0; i < sub.nlines; i++) {
      int lw = ctui_wm_markup_line_width(&sub, i);
      inner = lw > inner ? lw : inner;
    }
  }
  /* a heading's own rule at the end stands for a bottom border */
  if (bb && !bl && !br && sub.nlines) {
    const CTUI_WM_MARKUP_LINE *ll = &sub.lines[sub.nlines - 1];
    const char *t = ll->nrun ? sub.text.s + sub.runs[ll->run].off : "";
    if (ll->nrun == 1 && sub.runs[ll->run].span < 0 &&
        (!strncmp(t, "─", strlen("─")) || !strncmp(t, "━", strlen("━")))) {
      bb = 0;
    }
  }
  int framed = bl || br || bt || bb;
  int pt = framed && b->pad[CTUI_WM_CSS_TOP] > 0;
  int pb = framed && b->pad[CTUI_WM_CSS_BOTTOM] > 0;
  int ft = 0, fb = 0; /* top / bottom edge along the rows' outer side */
  if (L->frames) {
    /* padding in px: in the edge row, or lines of the panel */
    pt = bt || panel ? pad_lines(b->vpx[2], bt, &ft) : 0;
    pb = bb || panel ? pad_lines(b->vpx[3], bb, &fb) : 0;
  }
  int full = bl && br && bt && bb;
  int style = 0, px = 1;
  for (int k = 0; k < 4; k++) {
    if (b->border[k]) {
      style = style ? style : b->border_style[k];
      px = b->border_px[k] >= 2 ? 2 : px;
    }
  }
  if (shadow || groove) {
    style = shadow == 1   ? CTUI_WM_CSS_BORDER_OUTSET
            : shadow == 2 ? CTUI_WM_CSS_BORDER_INSET
                          : CTUI_WM_CSS_BORDER_GROOVE;
    px = 2;
  }
  int role = b->border_hue ? ctui_wm_markup_hue_role(b->border_hue)
                           : CTUI_WM_MARKUP_DIM;
  if (L->chips && full && chip_fits(&sub) && (!L->frames || measuring)) {
    chip(L, o, &sub, lead, pl, inner, pr, measuring ? side[1][0] : 0);
    ctui_wm_markup_out_free(&sub);
    return;
  }
  if (L->frames && full && !lg && chip_fits(&sub) && !ft && !fb) {
    /* a chip drawn as a frame in its own style: edges a column each
     * (with padding above or below, a box in rows of its own) */
    int first = o->nlines, mark = o->nframes;
    ctui_wm_markup_line_new(o, 0);
    spaces(o, lead + 1 + pl, CTUI_WM_MARKUP_TEXT);
    ctui_wm_markup_copy_line(o, &sub, 0);
    int rest = inner - ctui_wm_markup_line_width(&sub, 0);
    spaces(o, (rest > 0 ? rest : 0) + pr + 1, CTUI_WM_MARKUP_TEXT);
    ctui_wm_markup_frames_in(o, mark);
    int nf = o->nframes;
    ctui_wm_markup_frame(o, first, first, lead, pl + inner + pr + 2,
                         style ? style : CTUI_WM_CSS_BORDER_SOLID, 0xf, px,
                         CTUI_WM_MARKUP_FLUSH_ROWS | CTUI_WM_MARKUP_FLUSH_COLS);
    if (o->nframes > nf) {
      o->frames[nf].fill = (uint8_t)panel;
      o->frames[nf].ink = b->border_hue;
      if (!shadow && !groove) {
        split_sides(o, nf, b);
      }
    }
    ctui_wm_markup_out_free(&sub);
    return;
  }
  const uint8_t *bs = b->border_style;
  int st = bs[CTUI_WM_CSS_TOP], sb = bs[CTUI_WM_CSS_BOTTOM];
  int sl = bs[CTUI_WM_CSS_LEFT], sr = bs[CTUI_WM_CSS_RIGHT];
  int dbl = full && st == CTUI_WM_CSS_BORDER_DOUBLE &&
            sl == CTUI_WM_CSS_BORDER_DOUBLE;
  const char *tl = dbl ? "╔" : b->round ? "╭" : "┌";
  const char *tr = dbl ? "╗" : b->round ? "╮" : "┐";
  const char *dl = dbl ? "╚" : b->round ? "╰" : "└";
  const char *dr = dbl ? "╝" : b->round ? "╯" : "┘";
  int mid = pl + inner + pr;
  int first = o->nlines, mark = o->nframes;
  int gap = 0, gap_cols = 0;
  if (lg) {
    /* the legend over the top edge, a column clear either side */
    MU_OUT lo = {0};
    ctui_wm_markup_block(L, &lo, lg, mid - 4 > 1 ? mid - 4 : 1);
    ctui_wm_markup_line_new(o, 0);
    spaces(o, lead + bl + 2, CTUI_WM_MARKUP_TEXT);
    int lw = 0;
    if (lo.nlines && mid >= 6) {
      ctui_wm_markup_copy_line(o, &lo, 0);
      lw = ctui_wm_markup_line_width(&lo, 0);
      gap = bl + 1;
      gap_cols = lw + 2;
    }
    spaces(o, mid - 2 - lw + br, CTUI_WM_MARKUP_TEXT);
    ctui_wm_markup_out_free(&lo);
  } else if (bt) {
    edge(L, o, lead, bl ? (full ? tl : line_of(st, 0)) : NULL, mid,
         br ? (full ? tr : line_of(st, 0)) : NULL, st, role);
  }
  for (int i = -pt; i < sub.nlines + pb; i++) {
    int has = i >= 0 && i < sub.nlines;
    int fill = has ? sub.lines[i].fill : 0;
    ctui_wm_markup_line_new(o, 0);
    if (!has || sub.lines[i].nrun == 0) {
      /* an empty line: only what's drawn on it */
      if (bl || br) {
        spaces(o, lead, CTUI_WM_MARKUP_TEXT);
      }
      if (bl) {
        side_line(L, o, sl, role);
      }
      if (br) {
        spaces(o, mid, CTUI_WM_MARKUP_TEXT);
        side_line(L, o, sr, role);
      }
      continue;
    }
    spaces(o, lead, CTUI_WM_MARKUP_TEXT);
    if (bl) {
      side_line(L, o, sl, role);
    }
    spaces(o, pl, fill ? fill : CTUI_WM_MARKUP_TEXT);
    ctui_wm_markup_copy_line(o, &sub, i);
    if (br) {
      /* the fill stops at the border */
      o->lines[o->nlines - 1].fill = 0;
      int rest = inner - ctui_wm_markup_line_width(&sub, i);
      spaces(o, (rest > 0 ? rest : 0) + pr, fill ? fill : CTUI_WM_MARKUP_TEXT);
      side_line(L, o, sr, role);
    }
    if (measuring) {
      /* measured, the right side counts though nothing's drawn there */
      spaces(o, (br ? 0 : pr) + side[1][0], CTUI_WM_MARKUP_TEXT);
    }
  }
  if (bb) {
    edge(L, o, lead, bl ? (full ? dl : line_of(sb, 0)) : NULL, mid,
         br ? (full ? dr : line_of(sb, 0)) : NULL, sb, role);
  }
  if (L->frames && (framed || panel) && !measuring && o->nlines > first) {
    /* drawn under the blanks: one style (the first side's), its edges
     * 2 px from a 2 px border; the background inside; an edge with no
     * line there along the rows' or columns' outer side */
    int sides =
        (bt ? 1 << CTUI_WM_CSS_TOP : 0) | (br ? 1 << CTUI_WM_CSS_RIGHT : 0) |
        (bb ? 1 << CTUI_WM_CSS_BOTTOM : 0) | (bl ? 1 << CTUI_WM_CSS_LEFT : 0);
    int flush = (ft || !bt ? CTUI_WM_MARKUP_FLUSH_TOP : 0) |
                (fb || !bb ? CTUI_WM_MARKUP_FLUSH_BOTTOM : 0) |
                (!bl && !br ? CTUI_WM_MARKUP_FLUSH_COLS
                 : !bl      ? CTUI_WM_MARKUP_FLUSH_LEFT
                 : !br      ? CTUI_WM_MARKUP_FLUSH_RIGHT
                            : 0);
    ctui_wm_markup_frames_in(o, mark);
    int nf = o->nframes;
    ctui_wm_markup_frame(o, first, o->nlines - 1, lead, mid + bl + br,
                         style ? style : CTUI_WM_CSS_BORDER_SOLID, sides, px,
                         flush);
    if (o->nframes > nf) {
      CTUI_WM_MARKUP_FRAME *f = &o->frames[nf];
      f->fill = (uint8_t)panel;
      f->ink = b->border_hue;
      f->gap = (int16_t)gap;
      f->gap_cols = (int16_t)gap_cols;
      if (!shadow && !groove) {
        split_sides(o, nf, b);
      }
    }
  }
  ctui_wm_markup_out_free(&sub);
}

int ctui_wm_markup_longest(const MU_LAY *L, const MU_NODE *n) {
  int w = 0;
  if (n->type == MU_PARA || n->type == MU_HEADING) {
    int cur = 0;
    for (int i = n->sp; i < n->sp + n->nsp; i++) {
      const MU_SPAN *sp = &L->m->spans[i];
      const char *t = L->m->text.s + sp->off;
      for (uint32_t k = 0; k < sp->len;) {
        int cw;
        size_t c = ctui_utf8_cluster(t + k, sp->len - k, NULL, &cw);
        if (c == 0) {
          break;
        }
        /* a picture's alt text stands for one box: not broken */
        cur = t[k] == ' ' && sp->role != CTUI_WM_MARKUP_CODE && sp->img < 0
                  ? 0
                  : cur + cw;
        w = cur > w ? cur : w;
        k += (uint32_t)c;
      }
      cur = sp->brk ? 0 : cur;
    }
  } else if (n->type == MU_CODE || n->type == MU_TABLE) {
    w = 12;
  } else {
    for (int i = 0; i < n->nkids; i++) {
      int k = ctui_wm_markup_longest(L, n->kids[i]);
      w = k > w ? k : w;
    }
    w += n->type == MU_LIST ? 3 : n->type == MU_QUOTE ? 2 : 0;
  }
  if (ctui_wm_markup_boxed(L, n)) {
    for (int s = CTUI_WM_CSS_RIGHT; s <= CTUI_WM_CSS_LEFT; s += 2) {
      w += (n->box.pad[s] > 0 ? n->box.pad[s] : 0) + n->box.border[s] +
           (n->box.margin[s] > 0 ? n->box.margin[s] : 0);
    }
  }
  return w > 24 ? 24 : w;
}

const MU_NODE *ctui_wm_markup_item_box(const MU_NODE *c) {
  if (!c->boxed && c->type == MU_ITEM && c->nkids == 1) {
    c = c->kids[0];
  }
  return c->boxed ? c : NULL;
}

/* a flex row's item */
typedef struct {
  const MU_NODE *n;
  int basis, nat, w;
  int order, at; /* CSS's order, then the document's */
} ITEM;

static int item_cmp(const void *a, const void *b) {
  const ITEM *x = a, *y = b;
  return x->order != y->order ? (x->order > y->order) - (x->order < y->order)
                              : x->at - y->at;
}

void ctui_wm_markup_row(const MU_LAY *L, MU_OUT *o, const MU_NODE *n,
                        const MU_NODE *const *items, const int *w, int k,
                        int lead, const int *gaps, int measure) {
  MU_OUT *sub = k > 0 ? calloc((size_t)k, sizeof *sub) : NULL;
  if (!sub) {
    return;
  }
  int h = 0;
  for (int i = 0; i < k; i++) {
    ctui_wm_markup_block(L, &sub[i], items[i], w[i]);
    h = sub[i].nlines > h ? sub[i].nlines : h;
  }
  for (int li = 0; li < h; li++) {
    ctui_wm_markup_line_new(o, 0);
    /* the blanks before an item's line, put only once one follows */
    int pend = lead;
    for (int i = 0; i < k; i++) {
      int top = n->box.align == CTUI_WM_CSS_ITEMS_CENTER
                    ? (h - sub[i].nlines) / 2
                : n->box.align == CTUI_WM_CSS_ITEMS_END ? h - sub[i].nlines
                                                        : 0;
      int at = li - top, lw = 0;
      if (at >= 0 && at < sub[i].nlines) {
        spaces(o, pend, CTUI_WM_MARKUP_TEXT);
        pend = 0;
        ctui_wm_markup_copy_line(o, &sub[i], at);
        o->lines[o->nlines - 1].fill = 0;
        lw = ctui_wm_markup_line_width(&sub[i], at);
      }
      pend += w[i] - lw + (i + 1 < k ? gaps[i] : 0);
    }
    if (measure) {
      spaces(o, pend, CTUI_WM_MARKUP_TEXT);
    } else {
      ctui_wm_markup_trim(
          o); /* measured, the row is as wide as its items say */
    }
  }
  for (int i = 0; i < k; i++) {
    ctui_wm_markup_out_free(&sub[i]);
  }
  free(sub);
}

/* a flex row: its items side by side at their natural widths (or
 * flex-basis, width), wrapped onto more rows with flex-wrap, the room
 * left given to the growing ones or spread by justify-content; too wide,
 * the narrow ones keep theirs and the rest share (as a table's columns).
 * At least a column between items: what a browser shows as their padding
 * is under a column here more often than not. No item gets less than its
 * widest word (a flex item's automatic minimum); when those don't fit
 * side by side, they go one under another. */
void ctui_wm_markup_flex(const MU_LAY *L, MU_OUT *o, const MU_NODE *n,
                         int width) {
  int k = 0;
  ITEM *it = malloc(sizeof *it * (size_t)(n->nkids ? n->nkids : 1));
  int *gaps = malloc(sizeof *gaps * (size_t)(n->nkids ? n->nkids : 1));
  int *nat = malloc(sizeof *nat * (size_t)(n->nkids ? n->nkids : 1));
  if (!it || !gaps || !nat) {
    free(it);
    free(gaps);
    free(nat);
    ctui_wm_markup_blocks(L, o, n, width, 0);
    return;
  }
  int measuring = MEASURING(width);
  for (int i = 0; i < n->nkids; i++) {
    const MU_NODE *c = n->kids[i];
    if (ctui_wm_markup_empty(L, c)) {
      continue;
    }
    ITEM x = {.n = c, .at = n->box.reverse ? -i : i};
    const MU_NODE *bx = ctui_wm_markup_item_box(c);
    x.order = bx ? bx->box.order : 0;
    x.nat = ctui_wm_markup_natural(L, c);
    int bs = bx ? basis_in(&bx->box.basis, width) : -1;
    if (bs < 0 && bx) {
      bs = basis_in(&bx->box.width, width);
    }
    /* flex: 1 (a basis of 0%) is "share the room": from its content up */
    if (bs == 0 && bx && bx->box.grow > 0) {
      bs = x.nat < width / 4 ? x.nat : width / 4;
    }
    x.basis = bs >= 0 ? bs : x.nat;
    int mx = bx ? basis_in(&bx->box.max_width, width) : -1;
    if (mx >= 0 && x.basis > mx) {
      x.basis = mx;
    }
    /* never under its widest word: a flex item's automatic minimum */
    int lo = ctui_wm_markup_longest(L, c);
    x.basis = x.basis < lo ? lo : x.basis;
    x.basis = x.basis < 1 ? 1 : x.basis > width ? width : x.basis;
    it[k++] = x;
  }
  qsort(it, (size_t)k, sizeof *it, item_cmp);
  int gap = n->box.gap[1] > 1 ? n->box.gap[1] : 1;
  int first = 1;
  for (int a = 0; a < k;) {
    /* this row: as many as fit (flex-wrap; by the page's gap, so halves
     * of 50% stay side by side), or all */
    int b = a + 1, sum = it[a].basis, fit = it[a].basis;
    while (b < k && (!n->box.wrap || measuring ||
                     fit + n->box.gap[1] + it[b].basis <= width)) {
      sum += gap + it[b].basis;
      fit += n->box.gap[1] + it[b].basis;
      b++;
    }
    int m = b - a;
    int room = width - gap * (m - 1);
    int lead = 0;
    for (int i = 0; i < m; i++) {
      gaps[i] = gap;
      it[a + i].w = it[a + i].basis;
      nat[i] = it[a + i].basis;
    }
    int stack = 0;
    if (sum > width && !measuring) {
      /* shared; then each at least its widest word, taken from those
       * with room to spare -- or, when even those don't fit, stacked */
      ctui_wm_markup_share(nat, m, room, nat);
      int need = 0;
      for (int i = 0; i < m; i++) {
        int lo = ctui_wm_markup_longest(L, it[a + i].n);
        it[a + i].nat = lo < it[a + i].basis ? lo : it[a + i].basis;
        need += it[a + i].nat;
      }
      stack = m > 1 && need > room;
      for (int i = 0; i < m && !stack; i++) {
        while (nat[i] < it[a + i].nat) {
          int give = -1;
          for (int j = 0; j < m; j++) {
            if (nat[j] > it[a + j].nat &&
                (give < 0 ||
                 nat[j] - it[a + j].nat > nat[give] - it[a + give].nat)) {
              give = j;
            }
          }
          if (give < 0) {
            break;
          }
          nat[give]--;
          nat[i]++;
        }
      }
      for (int i = 0; i < m; i++) {
        it[a + i].w = nat[i];
      }
    } else if (!measuring) {
      int free_cols = width - sum;
      float grow = 0;
      for (int i = 0; i < m; i++) {
        const MU_NODE *c = ctui_wm_markup_item_box(it[a + i].n);
        grow += c ? c->box.grow : 0;
      }
      if (grow > 0) {
        int given = 0, last = -1;
        for (int i = 0; i < m; i++) {
          const MU_NODE *c = ctui_wm_markup_item_box(it[a + i].n);
          if (c && c->box.grow > 0) {
            int g = (int)((float)free_cols * c->box.grow / grow);
            it[a + i].w += g;
            given += g;
            last = i;
          }
        }
        if (last >= 0) {
          it[a + last].w += free_cols - given;
        }
      } else {
        switch (n->box.justify) {
        case CTUI_WM_CSS_JUSTIFY_CENTER:
          lead = free_cols / 2;
          break;
        case CTUI_WM_CSS_JUSTIFY_END:
          lead = free_cols;
          break;
        case CTUI_WM_CSS_JUSTIFY_BETWEEN:
          for (int i = 0; m > 1 && i < m - 1; i++) {
            gaps[i] += free_cols / (m - 1) + (i < free_cols % (m - 1));
          }
          break;
        case CTUI_WM_CSS_JUSTIFY_AROUND:
          lead = free_cols / (2 * m);
          for (int i = 0; i < m - 1; i++) {
            gaps[i] += free_cols / m;
          }
          break;
        default:
          break;
        }
      }
    }
    if (!first) {
      for (int g = 0; g < n->box.gap[0]; g++) {
        ctui_wm_markup_line_new(o, 0);
      }
    }
    first = 0;
    if (stack) {
      /* one under another, as blocks */
      for (int i = a; i < b; i++) {
        if (i > a) {
          ctui_wm_markup_line_new(o, 0);
        }
        ctui_wm_markup_block(L, o, it[i].n, width);
      }
    } else {
      const MU_NODE **items = malloc(sizeof *items * (size_t)m);
      int *ws = malloc(sizeof *ws * (size_t)m);
      for (int i = 0; items && ws && i < m; i++) {
        items[i] = it[a + i].n;
        ws[i] = it[a + i].w;
      }
      if (items && ws) {
        ctui_wm_markup_row(L, o, n, items, ws, m, lead, gaps, measuring);
      }
      free(items);
      free(ws);
    }
    a = b;
  }
  free(it);
  free(gaps);
  free(nat);
}
