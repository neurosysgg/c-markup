#include "markup/layout_internal.h"

#include "core/utf8.h"

#include <stdlib.h>
#include <string.h>

/* CSS boxes in cells (w2): a box's margins and padding as columns, its
 * borders as box-drawing lines, its width; a flex row's items side by
 * side, measured at their natural widths (memoized: nested rows measure
 * the same nodes) and shared out when they don't fit. */

/* widths[0..count) for things whose natural widths are nat[] in avail
 * columns: all of theirs if they fit; else the narrow ones keep theirs
 * and the rest share what's left evenly (water filling) */
void cmarkup_share(const int *nat, int count, int avail, int *widths) {
  int sum = 0;
  for (int i = 0; i < count; i++) {
    widths[i] = nat[i] < 1 ? 1 : nat[i];
    sum += widths[i];
  }

  if (sum <= avail || count == 0) {
    return;
  }

  char *done = calloc((size_t)count, 1);
  if (!done) {
    for (int i = 0; i < count; i++) {
      widths[i] = avail / count > 1 ? avail / count : 1;
    }

    return;
  }

  int left = avail;
  int open = count;

  for (int changed = 1; changed && open > 0;) {
    changed = 0;
    int fair = left / open;

    for (int i = 0; i < count; i++) {
      if (!done[i] && widths[i] <= fair) {
        done[i] = 1;
        left -= widths[i];
        open--;
        changed = 1;
      }
    }
  }

  int extra = open ? left % open : 0;
  for (int i = 0; i < count; i++) {
    if (!done[i]) {
      widths[i] = left / open + (extra-- > 0);
      widths[i] = widths[i] < 1 ? 1 : widths[i];
    }
  }

  free(done);
}

/* the box frame out->frames[frame_at] split by its sides' styles and colours
 * (CSS's per side): it keeps the first side's, each other kind of side a
 * frame of its own over the same cells (drawn over it, no fill) */
static void split_sides(MU_OUT *out, int frame_at, const CMARKUP_CSS_BOX *box) {
  const CMARKUP_FRAME whole = out->frames[frame_at];
  int done = 0;
  int first = 1;

  for (int i = 0; i < 4; i++) {
    if (!(whole.sides & (1 << i)) || (done & (1 << i))) {
      continue;
    }

    int style = box->border_style[i] ? box->border_style[i] : whole.style;
    int hue = box->side_hue[i];
    int mask = 0;

    for (int k = i; k < 4; k++) {
      int other_style =
          box->border_style[k] ? box->border_style[k] : whole.style;
      int other_hue = box->side_hue[k];

      if ((whole.sides & (1 << k)) && !(done & (1 << k)) &&
          other_style == style && other_hue == hue) {
        mask |= 1 << k;
      }
    }

    done |= mask;
    if (first) {
      out->frames[frame_at].sides = (uint8_t)mask;
      out->frames[frame_at].style = (uint8_t)style;
      out->frames[frame_at].ink = (uint8_t)hue;
      first = 0;
      continue;
    }

    int added_at = out->nframes;
    cmarkup_frame(out, whole.first, whole.last, whole.col, whole.cols, style,
                  mask, whole.px, whole.flush);

    if (out->nframes > added_at) {
      CMARKUP_FRAME *added = &out->frames[added_at];
      added->depth = whole.depth;
      added->ink = (uint8_t)hue;
      added->gap = (mask & (1 << CMARKUP_CSS_TOP)) ? whole.gap : 0;
      added->gap_cols = (mask & (1 << CMARKUP_CSS_TOP)) ? whole.gap_cols : 0;
    }
  }
}

static void memo_put(MU_MEMO *memo, const MU_NODE *node, int width);

/* node's widest line laid out unwrapped */
int cmarkup_natural(const MU_LAY *layout, const MU_NODE *node) {
  MU_MEMO *memo = layout->memo;
  uintptr_t hash = ((uintptr_t)node >> 4) * 2654435761u;

  for (int i = 0; memo && memo->cap; i++) {
    const MU_NAT *slot =
        &memo->t[(hash + (uintptr_t)i) & (uintptr_t)(memo->cap - 1)];
    if (slot->n == node) {
      return slot->w;
    }

    if (slot->n == NULL) {
      break;
    }
  }

  MU_OUT sub = {0};
  cmarkup_block(layout, &sub, node, MEASURE);
  int widest = 0;

  for (int i = 0; i < sub.nlines; i++) {
    int line_w = cmarkup_line_width(&sub, i);
    widest = line_w > widest ? line_w : widest;
  }

  cmarkup_out_free(&sub);
  if (memo) {
    memo_put(memo, node, widest);
  }

  return widest;
}

static void memo_put(MU_MEMO *memo, const MU_NODE *node, int width) {
  if ((memo->used + 1) * 2 > memo->cap) {
    int cap = memo->cap ? memo->cap * 2 : 64;
    MU_NAT *slots = calloc((size_t)cap, sizeof *slots);

    if (!slots) {
      return;
    }

    for (int i = 0; i < memo->cap; i++) {
      if (!memo->t[i].n) {
        continue;
      }

      uintptr_t hash = ((uintptr_t)memo->t[i].n >> 4) * 2654435761u;
      size_t slot = hash & (uintptr_t)(cap - 1);

      while (slots[slot].n) {
        slot = (slot + 1) & (size_t)(cap - 1);
      }

      slots[slot] = memo->t[i];
    }

    free(memo->t);
    memo->t = slots;
    memo->cap = cap;
  }

  uintptr_t hash = ((uintptr_t)node >> 4) * 2654435761u;
  size_t slot = hash & (uintptr_t)(memo->cap - 1);

  while (memo->t[slot].n && memo->t[slot].n != node) {
    slot = (slot + 1) & (size_t)(memo->cap - 1);
  }

  memo->used += memo->t[slot].n == NULL;
  memo->t[slot] = (MU_NAT){node, width};
}

/* --- CSS boxes (w2) --- */

/* a percentage size of width in columns (its off columns more) */
static int pct_in(const CMARKUP_CSS_SIZE *size, int width) {
  int cols = (int)((long)width * size->v / 100) + size->off;
  return cols > 0 ? cols : 0;
}

/* the size of a box in width columns (-1: none; a percentage of a
 * width being measured is none too) */
static int size_in(const CMARKUP_CSS_SIZE *size, int width) {
  if (size->v < 0 ||
      (size->pct && ((size->v >= 100 && size->off >= 0) || MEASURING(width)))) {
    return -1;
  }

  return size->pct ? pct_in(size, width) : size->v;
}

/* a flex item's size in width columns: as size_in(), but 100% is the
 * whole row */
static int basis_in(const CMARKUP_CSS_SIZE *size, int width) {
  if (size->v < 0 || (size->pct && MEASURING(width))) {
    return -1;
  }

  return size->pct ? pct_in(size, width) : size->v;
}

void cmarkup_trim(MU_OUT *out) {
  if (out->nlines == 0) {
    return;
  }

  CMARKUP_LINE *line = &out->lines[out->nlines - 1];
  while (line->nrun) {
    CMARKUP_RUN *run = &out->runs[line->run + line->nrun - 1];
    if (run->span >= 0 || run->link >= 0 || line->fill) {
      return;
    }

    while (run->len && out->text.s[run->off + run->len - 1] == ' ') {
      run->len--;
    }

    if (run->len) {
      return;
    }

    line->nrun--;
    out->nruns--; /* the last run of all: lines are built in order */
  }
}

/* count blanks, a control's (ctl, 0 = none) */
static void spaces_ctl(MU_OUT *out, int count, int role, int ctl) {
  static const char blanks[] = "                                ";
  while (count > 0) {
    int chunk = count > 32 ? 32 : count;
    cmarkup_run_ctl(out, blanks, (size_t)chunk, role, ctl);
    count -= chunk;
  }
}

static void spaces(MU_OUT *out, int count, int role) {
  spaces_ctl(out, count, role, 0);
}

/* 1 if the one line sub holds can be a chip: nothing on it is a control
 * already, nothing fills the row */
static int chip_fits(const MU_OUT *sub) {
  if (sub->nlines != 1 || sub->lines[0].fill) {
    return 0;
  }

  const CMARKUP_LINE *line = &sub->lines[0];
  for (uint32_t r = line->run; r < line->run + line->nrun; r++) {
    if (sub->runs[r].ctl) {
      return 0;
    }
  }

  return 1;
}

/* sub's one line as a chip: its edges a column each (blank where the
 * frame is drawn), the padding and the rest of the inner width the
 * chip's too, so the frame takes in all of it */
static void chip(const MU_LAY *layout, MU_OUT *out, MU_OUT *sub, int lead,
                 int pad_left, int inner, int pad_right, int after) {
  *layout->chip_id = *layout->chip_id % 255 + 1;
  int ctl = CMARKUP_CTL_CHIP | *layout->chip_id << 8;
  int edge = ctl | CMARKUP_CTL_EDGE;

  cmarkup_line_new(out, 0);
  spaces(out, lead, CMARKUP_TEXT);
  cmarkup_run_ctl(out, "│", strlen("│"), CMARKUP_DIM, edge);
  spaces_ctl(out, pad_left, CMARKUP_TEXT, ctl);
  cmarkup_copy_line_as(out, sub, 0, ctl);
  int rest = inner - cmarkup_line_width(sub, 0);

  spaces_ctl(out, (rest > 0 ? rest : 0) + pad_right, CMARKUP_TEXT, ctl);
  cmarkup_run_ctl(out, "│", strlen("│"), CMARKUP_DIM, edge);
  spaces(out, after, CMARKUP_TEXT);
}

/* a border's lines in box drawing, by its style: across (0) and down
 * (1) */
static const char *line_of(int style, int down) {
  switch (style) {
  case CMARKUP_CSS_BORDER_DOUBLE:
    return down ? "║" : "═";
  case CMARKUP_CSS_BORDER_DASHED:
    return down ? "┆" : "┄";
  case CMARKUP_CSS_BORDER_DOTTED:
    return down ? "┊" : "┈";
  default:
    return down ? "│" : "─";
  }
}

/* one of a box's border lines: a top (corners left, right) or bottom one, its
 * line by style, in role (blank where frames are drawn: layout->frames) */
static void edge(const MU_LAY *layout, MU_OUT *out, int lead, const char *left,
                 int mid, const char *right, int style, int role) {
  cmarkup_line_new(out, 0);
  spaces(out, lead, CMARKUP_TEXT);

  if (layout->frames) {
    spaces(out, (left ? 1 : 0) + mid + (right ? 1 : 0), CMARKUP_TEXT);
    return;
  }

  if (left) {
    cmarkup_run_add(out, left, strlen(left), role, 0, -1);
  }

  cmarkup_repeat(out, line_of(style, 0), mid, role);
  if (right) {
    cmarkup_run_add(out, right, strlen(right), role, 0, -1);
  }
}

/* a box's side line (blank where frames are drawn) */
static void side_line(const MU_LAY *layout, MU_OUT *out, int style, int role) {
  const char *line = layout->frames ? " " : line_of(style, 1);
  cmarkup_run_add(out, line, strlen(line), layout->frames ? CMARKUP_TEXT : role,
                  0, -1);
}

/* node's first block, if it's a legend (a fieldset's: put in its top edge) */
static const MU_NODE *legend_of(const MU_LAY *layout, const MU_NODE *node) {
  for (int i = 0; i < node->nkids; i++) {
    if (!cmarkup_empty(layout, node->kids[i])) {
      return node->kids[i]->legend ? node->kids[i] : NULL;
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

/* node's content in its box: margins and padding as columns, borders as
 * lines (a side each; a chip's two columns when layout says so and it is one
 * line), a width or max-width (auto margins centring it).
 * A side takes at most a tenth of the width -- a mail's nested cells add
 * their paddings up -- and a box too narrow for its sides draws its
 * content alone. Vertical margins aren't drawn (the blank line between
 * blocks stands for them; where frames are drawn, the lines blocks()
 * leaves), vertical padding only inside a border.
 * Where frames are drawn (layout->frames) a shadow raises the box (edges all
 * round), a fieldset without a border has 95's groove, a background is
 * painted inside (node->panel: then padding counts inside it too), a
 * fieldset's legend sits in the top edge. */
void cmarkup_box(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                 int width) {
  const CMARKUP_CSS_BOX *box = &node->box;
  int measuring = MEASURING(width);
  int cap = measuring ? 64 : width / 10 > 2 ? width / 10 : 2;
  int shadow = layout->frames ? box->shadow : 0;
  int groove = layout->frames && node->fieldset && !box->border[0] &&
               !box->border[1] && !box->border[2] && !box->border[3];
  int panel = layout->frames ? node->panel : 0;
  int on[4];

  for (int k = 0; k < 4; k++) {
    on[k] = box->border[k] || shadow || groove;
  }

  int side[2][3]; /* left, right: margin, border, padding */
  for (int k = 0; k < 2; k++) {
    int which = k ? CMARKUP_CSS_RIGHT : CMARKUP_CSS_LEFT;
    int pad = box->pad[which] > 0 ? box->pad[which] : 0;
    int margin = box->margin[which] > 0 ? box->margin[which] : 0;

    /* columns are dear: padding keeps two at most, a margin four */
    pad = pad > 2 ? 2 : pad;
    margin = margin > 4 ? 4 : margin;
    pad = pad > cap ? cap : pad;
    margin = margin > cap - pad ? cap - pad : margin;
    side[k][0] = margin;
    side[k][1] = on[which];
    /* text against a border reads as part of it: a column at least (the
     * same against a panel's edge) */
    side[k][2] = (on[which] || panel) && pad < 1 ? 1 : pad;
  }

  int avail = width - side[0][0] - side[1][0];
  int box_w = avail;
  /* a flex row's item is as wide as the row made it, a float as the
   * blocks beside it did (kids()) */
  /* (an <li>'s box is inside its item: the item is the row's) */
  const MU_NODE *up = node->parent;

  if (up && up->type == MU_ITEM && cmarkup_item_box(up) == node) {
    up = up->parent;
  }

  int item = (up && up->boxed &&
              (up->box.flow == CMARKUP_CSS_FLEX_ROW ||
               up->box.flow == CMARKUP_CSS_GRID_FLOW)) ||
             box->floated;
  int set_width = item ? -1 : size_in(&box->width, width);
  int max_width = item ? -1 : size_in(&box->max_width, width);

  if (set_width >= 0 && set_width < box_w) {
    box_w = set_width;
  }

  if (max_width >= 0 && max_width < box_w) {
    box_w = max_width;
  }

  /* a width narrower than a few words reads as a column of single words */
  if (box_w < avail && box_w < 20) {
    box_w = avail < 20 ? avail : 20;
  }

  int lead = side[0][0];
  if (!measuring && box_w < avail) {
    int left = box->auto_margin & (1u << CMARKUP_CSS_LEFT);
    int right = box->auto_margin & (1u << CMARKUP_CSS_RIGHT);

    lead += left && right ? (avail - box_w) / 2 : left ? avail - box_w : 0;
  }

  int edge_left = side[0][1];
  int edge_right = side[1][1];
  int edge_top = on[CMARKUP_CSS_TOP];
  int edge_bottom = on[CMARKUP_CSS_BOTTOM];
  int pad_left = side[0][2];
  int pad_right = side[1][2];
  int inner = box_w - edge_left - edge_right - pad_left - pad_right;

  /* too narrow for its sides, unless all of it fits (a tag, a badge) */
  if (inner < 8 &&
      (inner < 1 || (!measuring && cmarkup_natural(layout, node) > box_w))) {
    edge_left = edge_right = edge_top = edge_bottom = pad_left = pad_right = 0;
    inner = box_w;
  }

  /* a legend in the top edge: laid out on its own, not among the rest */
  const MU_NODE *legend =
      layout->frames && !measuring && edge_top && node->fieldset
          ? legend_of(layout, node)
          : NULL;
  MU_LAY inside = *layout;
  inside.skip = legend ? legend : layout->skip;
  MU_OUT sub = {0};

  cmarkup_content(&inside, &sub, node, inner < 1 ? 1 : inner);
  if (sub.nlines == 0 && !legend) {
    cmarkup_out_free(&sub);
    return;
  }

  if (measuring && set_width < 0) {
    /* measured: as wide as what it holds */
    inner = 1;
    for (int i = 0; i < sub.nlines; i++) {
      int line_w = cmarkup_line_width(&sub, i);
      inner = line_w > inner ? line_w : inner;
    }
  }

  /* a heading's own rule at the end stands for a bottom border */
  if (edge_bottom && !edge_left && !edge_right && sub.nlines) {
    const CMARKUP_LINE *last_line = &sub.lines[sub.nlines - 1];
    const char *text =
        last_line->nrun ? sub.text.s + sub.runs[last_line->run].off : "";

    if (last_line->nrun == 1 && sub.runs[last_line->run].span < 0 &&
        (!strncmp(text, "─", strlen("─")) ||
         !strncmp(text, "━", strlen("━")))) {
      edge_bottom = 0;
    }
  }

  int framed = edge_left || edge_right || edge_top || edge_bottom;
  int pad_top = framed && box->pad[CMARKUP_CSS_TOP] > 0;
  int pad_bottom = framed && box->pad[CMARKUP_CSS_BOTTOM] > 0;
  /* top / bottom edge along the rows' outer side */
  int flush_top = 0;
  int flush_bottom = 0;

  if (layout->frames) {
    /* padding in px: in the edge row, or lines of the panel */
    pad_top =
        edge_top || panel ? pad_lines(box->vpx[2], edge_top, &flush_top) : 0;
    pad_bottom = edge_bottom || panel
                     ? pad_lines(box->vpx[3], edge_bottom, &flush_bottom)
                     : 0;
  }

  int full = edge_left && edge_right && edge_top && edge_bottom;
  int style = 0;
  int px = 1;

  for (int k = 0; k < 4; k++) {
    if (box->border[k]) {
      style = style ? style : box->border_style[k];
      px = box->border_px[k] >= 2 ? 2 : px;
    }
  }

  if (shadow || groove) {
    style = shadow == 1   ? CMARKUP_CSS_BORDER_OUTSET
            : shadow == 2 ? CMARKUP_CSS_BORDER_INSET
                          : CMARKUP_CSS_BORDER_GROOVE;
    px = 2;
  }

  int role = box->border_hue ? cmarkup_hue_role(box->border_hue) : CMARKUP_DIM;
  if (layout->chips && full && chip_fits(&sub) &&
      (!layout->frames || measuring)) {
    chip(layout, out, &sub, lead, pad_left, inner, pad_right,
         measuring ? side[1][0] : 0);
    cmarkup_out_free(&sub);
    return;
  }

  if (layout->frames && full && !legend && chip_fits(&sub) && !flush_top &&
      !flush_bottom) {
    /* a chip drawn as a frame in its own style: edges a column each
     * (with padding above or below, a box in rows of its own) */
    int first = out->nlines;
    int mark = out->nframes;

    cmarkup_line_new(out, 0);
    spaces(out, lead + 1 + pad_left, CMARKUP_TEXT);
    cmarkup_copy_line(out, &sub, 0);
    int rest = inner - cmarkup_line_width(&sub, 0);

    spaces(out, (rest > 0 ? rest : 0) + pad_right + 1, CMARKUP_TEXT);
    cmarkup_frames_in(out, mark);
    int frame_at = out->nframes;

    cmarkup_frame(out, first, first, lead, pad_left + inner + pad_right + 2,
                  style ? style : CMARKUP_CSS_BORDER_SOLID, 0xf, px,
                  CMARKUP_FLUSH_ROWS | CMARKUP_FLUSH_COLS);
    if (out->nframes > frame_at) {
      out->frames[frame_at].fill = (uint8_t)panel;
      out->frames[frame_at].ink = box->border_hue;

      if (!shadow && !groove) {
        split_sides(out, frame_at, box);
      }
    }

    cmarkup_out_free(&sub);
    return;
  }

  const uint8_t *border_styles = box->border_style;
  int style_top = border_styles[CMARKUP_CSS_TOP];
  int style_bottom = border_styles[CMARKUP_CSS_BOTTOM];
  int style_left = border_styles[CMARKUP_CSS_LEFT];
  int style_right = border_styles[CMARKUP_CSS_RIGHT];
  int is_double = full && style_top == CMARKUP_CSS_BORDER_DOUBLE &&
                  style_left == CMARKUP_CSS_BORDER_DOUBLE;
  const char *top_left = is_double ? "╔" : box->round ? "╭" : "┌";
  const char *top_right = is_double ? "╗" : box->round ? "╮" : "┐";
  const char *bottom_left = is_double ? "╚" : box->round ? "╰" : "└";
  const char *bottom_right = is_double ? "╝" : box->round ? "╯" : "┘";
  int mid = pad_left + inner + pad_right;
  int first = out->nlines;
  int mark = out->nframes;
  int gap = 0;
  int gap_cols = 0;

  if (legend) {
    /* the legend over the top edge, a column clear either side */
    MU_OUT legend_out = {0};
    cmarkup_block(layout, &legend_out, legend, mid - 4 > 1 ? mid - 4 : 1);
    cmarkup_line_new(out, 0);
    spaces(out, lead + edge_left + 2, CMARKUP_TEXT);
    int legend_w = 0;

    if (legend_out.nlines && mid >= 6) {
      cmarkup_copy_line(out, &legend_out, 0);
      legend_w = cmarkup_line_width(&legend_out, 0);
      gap = edge_left + 1;
      gap_cols = legend_w + 2;
    }

    spaces(out, mid - 2 - legend_w + edge_right, CMARKUP_TEXT);
    cmarkup_out_free(&legend_out);
  }

  else if (edge_top) {
    edge(layout, out, lead,
         edge_left ? (full ? top_left : line_of(style_top, 0)) : NULL, mid,
         edge_right ? (full ? top_right : line_of(style_top, 0)) : NULL,
         style_top, role);
  }

  for (int i = -pad_top; i < sub.nlines + pad_bottom; i++) {
    int has_line = i >= 0 && i < sub.nlines;
    int fill = has_line ? sub.lines[i].fill : 0;

    cmarkup_line_new(out, 0);
    if (!has_line || sub.lines[i].nrun == 0) {
      /* an empty line: only what's drawn on it */
      if (edge_left || edge_right) {
        spaces(out, lead, CMARKUP_TEXT);
      }

      if (edge_left) {
        side_line(layout, out, style_left, role);
      }

      if (edge_right) {
        spaces(out, mid, CMARKUP_TEXT);
        side_line(layout, out, style_right, role);
      }

      continue;
    }

    spaces(out, lead, CMARKUP_TEXT);
    if (edge_left) {
      side_line(layout, out, style_left, role);
    }

    spaces(out, pad_left, fill ? fill : CMARKUP_TEXT);
    cmarkup_copy_line(out, &sub, i);

    if (edge_right) {
      /* the fill stops at the border */
      out->lines[out->nlines - 1].fill = 0;
      int rest = inner - cmarkup_line_width(&sub, i);

      spaces(out, (rest > 0 ? rest : 0) + pad_right,
             fill ? fill : CMARKUP_TEXT);
      side_line(layout, out, style_right, role);
    }

    if (measuring) {
      /* measured, the right side counts though nothing's drawn there */
      spaces(out, (edge_right ? 0 : pad_right) + side[1][0], CMARKUP_TEXT);
    }
  }

  if (edge_bottom) {
    edge(layout, out, lead,
         edge_left ? (full ? bottom_left : line_of(style_bottom, 0)) : NULL,
         mid,
         edge_right ? (full ? bottom_right : line_of(style_bottom, 0)) : NULL,
         style_bottom, role);
  }

  if (layout->frames && (framed || panel) && !measuring &&
      out->nlines > first) {
    /* drawn under the blanks: one style (the first side's), its edges
     * 2 px from a 2 px border; the background inside; an edge with no
     * line there along the rows' or columns' outer side */
    int sides = (edge_top ? 1 << CMARKUP_CSS_TOP : 0) |
                (edge_right ? 1 << CMARKUP_CSS_RIGHT : 0) |
                (edge_bottom ? 1 << CMARKUP_CSS_BOTTOM : 0) |
                (edge_left ? 1 << CMARKUP_CSS_LEFT : 0);
    int flush = (flush_top || !edge_top ? CMARKUP_FLUSH_TOP : 0) |
                (flush_bottom || !edge_bottom ? CMARKUP_FLUSH_BOTTOM : 0) |
                (!edge_left && !edge_right ? CMARKUP_FLUSH_COLS
                 : !edge_left              ? CMARKUP_FLUSH_LEFT
                 : !edge_right             ? CMARKUP_FLUSH_RIGHT
                                           : 0);
    cmarkup_frames_in(out, mark);
    int frame_at = out->nframes;

    cmarkup_frame(out, first, out->nlines - 1, lead,
                  mid + edge_left + edge_right,
                  style ? style : CMARKUP_CSS_BORDER_SOLID, sides, px, flush);
    if (out->nframes > frame_at) {
      CMARKUP_FRAME *frame = &out->frames[frame_at];
      frame->fill = (uint8_t)panel;
      frame->ink = box->border_hue;
      frame->gap = (int16_t)gap;
      frame->gap_cols = (int16_t)gap_cols;

      if (!shadow && !groove) {
        split_sides(out, frame_at, box);
      }
    }
  }

  cmarkup_out_free(&sub);
}

int cmarkup_longest(const MU_LAY *layout, const MU_NODE *node) {
  int widest = 0;
  if (node->type == MU_PARA || node->type == MU_HEADING) {
    int word_w = 0;
    for (int i = node->sp; i < node->sp + node->nsp; i++) {
      const MU_SPAN *span = &layout->m->spans[i];
      const char *text = layout->m->text.s + span->off;

      for (uint32_t at = 0; at < span->len;) {
        int cluster_w;
        size_t cluster_len =
            ctui_utf8_cluster(text + at, span->len - at, NULL, &cluster_w);

        if (cluster_len == 0) {
          break;
        }

        /* a picture's alt text stands for one box: not broken */
        word_w = text[at] == ' ' && span->role != CMARKUP_CODE && span->img < 0
                     ? 0
                     : word_w + cluster_w;
        widest = word_w > widest ? word_w : widest;
        at += (uint32_t)cluster_len;
      }

      word_w = span->brk ? 0 : word_w;
    }
  }

  else if (node->type == MU_CODE || node->type == MU_TABLE) {
    widest = 12;
  }

  else {
    for (int i = 0; i < node->nkids; i++) {
      int kid_w = cmarkup_longest(layout, node->kids[i]);
      widest = kid_w > widest ? kid_w : widest;
    }

    widest += node->type == MU_LIST ? 3 : node->type == MU_QUOTE ? 2 : 0;
  }

  if (cmarkup_boxed(layout, node)) {
    for (int side = CMARKUP_CSS_RIGHT; side <= CMARKUP_CSS_LEFT; side += 2) {
      widest += (node->box.pad[side] > 0 ? node->box.pad[side] : 0) +
                node->box.border[side] +
                (node->box.margin[side] > 0 ? node->box.margin[side] : 0);
    }
  }

  return widest > 24 ? 24 : widest;
}

const MU_NODE *cmarkup_item_box(const MU_NODE *item) {
  if (!item->boxed && item->type == MU_ITEM && item->nkids == 1) {
    item = item->kids[0];
  }

  return item->boxed ? item : NULL;
}

/* a flex row's item */
typedef struct {
  const MU_NODE *n;
  int basis, nat, w;
  int order, at; /* CSS's order, then the document's */
} ITEM;

static int item_cmp(const void *a, const void *b) {
  const ITEM *left = a;
  const ITEM *right = b;
  return left->order != right->order
             ? (left->order > right->order) - (left->order < right->order)
             : left->at - right->at;
}

void cmarkup_row(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                 const MU_NODE *const *items, const int *widths, int nitems,
                 int lead, const int *gaps, int measure) {
  MU_OUT *sub = nitems > 0 ? calloc((size_t)nitems, sizeof *sub) : NULL;
  if (!sub) {
    return;
  }

  int height = 0;
  for (int i = 0; i < nitems; i++) {
    cmarkup_block(layout, &sub[i], items[i], widths[i]);
    height = sub[i].nlines > height ? sub[i].nlines : height;
  }

  for (int li = 0; li < height; li++) {
    cmarkup_line_new(out, 0);
    /* the blanks before an item's line, put only once one follows */
    int pend = lead;

    for (int i = 0; i < nitems; i++) {
      int top = node->box.align == CMARKUP_CSS_ITEMS_CENTER
                    ? (height - sub[i].nlines) / 2
                : node->box.align == CMARKUP_CSS_ITEMS_END
                    ? height - sub[i].nlines
                    : 0;
      int at = li - top;
      int line_w = 0;

      if (at >= 0 && at < sub[i].nlines) {
        spaces(out, pend, CMARKUP_TEXT);
        pend = 0;
        cmarkup_copy_line(out, &sub[i], at);
        out->lines[out->nlines - 1].fill = 0;
        line_w = cmarkup_line_width(&sub[i], at);
      }

      pend += widths[i] - line_w + (i + 1 < nitems ? gaps[i] : 0);
    }

    if (measure) {
      spaces(out, pend, CMARKUP_TEXT);
    }

    else {
      cmarkup_trim(out); /* measured, the row is as wide as its items say */
    }
  }

  for (int i = 0; i < nitems; i++) {
    cmarkup_out_free(&sub[i]);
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
void cmarkup_flex(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                  int width) {
  int nitems = 0;
  ITEM *items = malloc(sizeof *items * (size_t)(node->nkids ? node->nkids : 1));
  int *gaps = malloc(sizeof *gaps * (size_t)(node->nkids ? node->nkids : 1));
  int *nat = malloc(sizeof *nat * (size_t)(node->nkids ? node->nkids : 1));

  if (!items || !gaps || !nat) {
    free(items);
    free(gaps);
    free(nat);
    cmarkup_blocks(layout, out, node, width, 0);

    return;
  }

  int measuring = MEASURING(width);
  for (int i = 0; i < node->nkids; i++) {
    const MU_NODE *kid = node->kids[i];
    if (cmarkup_empty(layout, kid)) {
      continue;
    }

    ITEM item = {.n = kid, .at = node->box.reverse ? -i : i};
    const MU_NODE *box_node = cmarkup_item_box(kid);

    item.order = box_node ? box_node->box.order : 0;
    item.nat = cmarkup_natural(layout, kid);
    int basis = box_node ? basis_in(&box_node->box.basis, width) : -1;

    if (basis < 0 && box_node) {
      basis = basis_in(&box_node->box.width, width);
    }

    /* flex: 1 (a basis of 0%) is "share the room": from its content up */
    if (basis == 0 && box_node && box_node->box.grow > 0) {
      basis = item.nat < width / 4 ? item.nat : width / 4;
    }

    item.basis = basis >= 0 ? basis : item.nat;
    int max_width = box_node ? basis_in(&box_node->box.max_width, width) : -1;

    if (max_width >= 0 && item.basis > max_width) {
      item.basis = max_width;
    }

    /* never under its widest word: a flex item's automatic minimum */
    int least = cmarkup_longest(layout, kid);
    item.basis = item.basis < least ? least : item.basis;
    item.basis = item.basis < 1 ? 1 : item.basis > width ? width : item.basis;
    items[nitems++] = item;
  }

  qsort(items, (size_t)nitems, sizeof *items, item_cmp);
  int gap = node->box.gap[1] > 1 ? node->box.gap[1] : 1;
  int first = 1;

  for (int from = 0; from < nitems;) {
    /* this row: as many as fit (flex-wrap; by the page's gap, so halves
     * of 50% stay side by side), or all */
    int to = from + 1;
    int sum = items[from].basis;
    int fit = items[from].basis;

    while (to < nitems && (!node->box.wrap || measuring ||
                           fit + node->box.gap[1] + items[to].basis <= width)) {
      sum += gap + items[to].basis;
      fit += node->box.gap[1] + items[to].basis;
      to++;
    }

    int count = to - from;
    int room = width - gap * (count - 1);
    int lead = 0;

    for (int i = 0; i < count; i++) {
      gaps[i] = gap;
      items[from + i].w = items[from + i].basis;
      nat[i] = items[from + i].basis;
    }

    int stack = 0;
    if (sum > width && !measuring) {
      /* shared; then each at least its widest word, taken from those
       * with room to spare -- or, when even those don't fit, stacked */
      cmarkup_share(nat, count, room, nat);
      int need = 0;

      for (int i = 0; i < count; i++) {
        int least = cmarkup_longest(layout, items[from + i].n);
        items[from + i].nat =
            least < items[from + i].basis ? least : items[from + i].basis;
        need += items[from + i].nat;
      }

      stack = count > 1 && need > room;
      for (int i = 0; i < count && !stack; i++) {
        while (nat[i] < items[from + i].nat) {
          int give = -1;
          for (int j = 0; j < count; j++) {
            if (nat[j] > items[from + j].nat &&
                (give < 0 || nat[j] - items[from + j].nat >
                                 nat[give] - items[from + give].nat)) {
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

      for (int i = 0; i < count; i++) {
        items[from + i].w = nat[i];
      }
    }

    else if (!measuring) {
      int free_cols = width - sum;
      float grow = 0;

      for (int i = 0; i < count; i++) {
        const MU_NODE *box_node = cmarkup_item_box(items[from + i].n);
        grow += box_node ? box_node->box.grow : 0;
      }

      if (grow > 0) {
        int given = 0;
        int last = -1;

        for (int i = 0; i < count; i++) {
          const MU_NODE *box_node = cmarkup_item_box(items[from + i].n);
          if (box_node && box_node->box.grow > 0) {
            int share = (int)((float)free_cols * box_node->box.grow / grow);
            items[from + i].w += share;
            given += share;
            last = i;
          }
        }

        if (last >= 0) {
          items[from + last].w += free_cols - given;
        }
      }

      else {
        switch (node->box.justify) {
        case CMARKUP_CSS_JUSTIFY_CENTER:
          lead = free_cols / 2;
          break;
        case CMARKUP_CSS_JUSTIFY_END:
          lead = free_cols;
          break;
        case CMARKUP_CSS_JUSTIFY_BETWEEN:
          for (int i = 0; count > 1 && i < count - 1; i++) {
            gaps[i] += free_cols / (count - 1) + (i < free_cols % (count - 1));
          }

          break;
        case CMARKUP_CSS_JUSTIFY_AROUND:
          lead = free_cols / (2 * count);
          for (int i = 0; i < count - 1; i++) {
            gaps[i] += free_cols / count;
          }

          break;
        default:
          break;
        }
      }
    }

    if (!first) {
      for (int blank = 0; blank < node->box.gap[0]; blank++) {
        cmarkup_line_new(out, 0);
      }
    }

    first = 0;
    if (stack) {
      /* one under another, as blocks */
      for (int i = from; i < to; i++) {
        if (i > from) {
          cmarkup_line_new(out, 0);
        }

        cmarkup_block(layout, out, items[i].n, width);
      }
    }

    else {
      const MU_NODE **row_nodes = malloc(sizeof *row_nodes * (size_t)count);
      int *row_widths = malloc(sizeof *row_widths * (size_t)count);

      for (int i = 0; row_nodes && row_widths && i < count; i++) {
        row_nodes[i] = items[from + i].n;
        row_widths[i] = items[from + i].w;
      }

      if (row_nodes && row_widths) {
        cmarkup_row(layout, out, node, row_nodes, row_widths, count, lead, gaps,
                    measuring);
      }

      free(row_nodes);
      free(row_widths);
    }

    from = to;
  }

  free(items);
  free(gaps);
  free(nat);
}
