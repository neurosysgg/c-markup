#include "markup/css.h"
#include "markup/layout_internal.h"

#include "core/cell.h"
#include "core/utf8.h"
#include "json/buf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The model at a width: every block becomes lines of runs. A container
 * lays its children out at its own width less what it draws beside them
 * (a quote's bar, an item's marker, a CSS box's padding and borders),
 * then puts that before each line; a table lays each cell out at its
 * column's width and zips them (layout_table.c), and so does a flex row
 * its items. So each block only knows its own width, however deep it
 * sits. */

void cmarkup_out_free(MU_OUT *out) {
  free(out->text.s);
  free(out->runs);
  free(out->lines);
  free(out->frames);
  memset(out, 0, sizeof *out);
}

void cmarkup_frame(MU_OUT *out, int first, int last, int col, int cols,
                   int style, int sides, int px, int flush) {
  if (cols < 1 || first < 0 || last < first || col < 0) {
    return;
  }

  if (out->nframes == out->frames_cap) {
    int cap = out->frames_cap ? out->frames_cap * 2 : 8;
    CMARKUP_FRAME *grown = realloc(out->frames, (size_t)cap * sizeof *grown);

    if (grown == NULL) {
      return;
    }

    out->frames = grown;
    out->frames_cap = cap;
  }

  out->frames[out->nframes++] = (CMARKUP_FRAME){
      .first = first,
      .last = last,
      .col = (int16_t)(col > INT16_MAX ? INT16_MAX : col),
      .cols = (int16_t)(cols > INT16_MAX ? INT16_MAX : cols),
      .style = (uint8_t)style,
      .sides = (uint8_t)sides,
      .px = (uint8_t)(px < 1   ? 1
                      : px > 2 ? 2
                               : px),
      .flush = (uint8_t)flush,
  };
}

void cmarkup_frames_in(MU_OUT *out, int from) {
  for (int i = from < 0 ? 0 : from; i < out->nframes; i++) {
    if (out->frames[i].depth < 32) {
      out->frames[i].depth++;
    }
  }
}

/* a total order: qsort isn't stable (musl's is smoothsort), so ties --
 * the cells of one table row -- go by column, as they were made */
int cmarkup_frame_cmp(const void *a, const void *b) {
  const CMARKUP_FRAME *left = a;
  const CMARKUP_FRAME *right = b;
  int keys[][2] = {{left->first, right->first}, {left->depth, right->depth},
                   {left->col, right->col},     {left->last, right->last},
                   {left->cols, right->cols},   {left->style, right->style}};

  for (size_t i = 0; i < sizeof keys / sizeof *keys; i++) {
    if (keys[i][0] != keys[i][1]) {
      return (keys[i][0] > keys[i][1]) - (keys[i][0] < keys[i][1]);
    }
  }

  return 0;
}

/* src's frames starting on line li put where it lands: dst's last line,
 * from column col */
static void frames_move(MU_OUT *dst, MU_OUT *src, int li, int col) {
  if (!src->fsorted) {
    qsort(src->frames, (size_t)src->nframes, sizeof *src->frames,
          cmarkup_frame_cmp);
    src->fsorted = 1;
    src->fnext = 0;
  }

  while (src->fnext < src->nframes && src->frames[src->fnext].first < li) {
    src->fnext++; /* its line wasn't copied: dropped */
  }

  for (; src->fnext < src->nframes && src->frames[src->fnext].first == li;
       src->fnext++) {
    const CMARKUP_FRAME *frame = &src->frames[src->fnext];
    int at = dst->nlines - 1;
    int was = dst->nframes;

    cmarkup_frame(dst, at, at + frame->last - frame->first, col + frame->col,
                  frame->cols, frame->style, frame->sides, frame->px,
                  frame->flush);
    if (dst->nframes > was) {
      CMARKUP_FRAME *moved = &dst->frames[dst->nframes - 1];
      moved->depth = frame->depth;
      moved->fill = frame->fill;
      moved->ink = frame->ink;
      moved->gap = frame->gap;
      moved->gap_cols = frame->gap_cols;
      moved->img = frame->img;
    }
  }
}

void cmarkup_line_new(MU_OUT *out, int fill) {
  if (out->nlines == out->lines_cap) {
    int cap = out->lines_cap ? out->lines_cap * 2 : 32;
    CMARKUP_LINE *grown = realloc(out->lines, (size_t)cap * sizeof *grown);

    if (grown == NULL) {
      return;
    }

    out->lines = grown;
    out->lines_cap = cap;
  }

  out->lines[out->nlines++] =
      (CMARKUP_LINE){.run = (uint32_t)out->nruns, .fill = (uint8_t)fill};
}

/* a run of the model's span (its index; -1 = the layout's own marks);
 * ctl a form control's bits | its number << 8 | its background << 16 */
void cmarkup_run_span(MU_OUT *out, const char *text, size_t len, int role,
                      int attr, int hue, int link, int32_t span, int ctl) {
  if (len == 0) {
    return;
  }

  if (out->nlines == 0) {
    cmarkup_line_new(out, 0);
    if (out->nlines == 0) {
      return;
    }
  }

  CMARKUP_LINE *line = &out->lines[out->nlines - 1];
  CMARKUP_RUN *last = line->nrun ? &out->runs[out->nruns - 1] : NULL;

  ctui_buf_add(&out->text, text, len);
  if (last && last->role == role && last->attr == attr && last->hue == hue &&
      last->link == link && last->ctl == (ctl & 0xff) &&
      last->ctl_id == (ctl >> 8 & 0xff) && last->bg == (ctl >> 16 & 0xff) &&
      last->off + last->len == out->text.len - len &&
      /* another span's (an element of its own): a run of its own, so a
       * cell tells which one it is (hit.c) */
      (span < 0 || last->span < 0 || last->span == span)) {
    last->len += (uint32_t)len;
    if (span >= 0) {
      last->span = span;
    }

    return;
  }

  if (out->nruns == out->runs_cap) {
    size_t cap = out->runs_cap ? out->runs_cap * 2 : 64;
    CMARKUP_RUN *grown = realloc(out->runs, cap * sizeof *grown);

    if (grown == NULL) {
      return;
    }

    out->runs = grown;
    out->runs_cap = cap;
  }

  out->runs[out->nruns++] = (CMARKUP_RUN){
      .off = (uint32_t)(out->text.len - len),
      .len = (uint32_t)len,
      .role = (uint8_t)role,
      .attr = (uint16_t)attr,
      .hue = (uint8_t)hue,
      .ctl = (uint8_t)ctl,
      .ctl_id = (uint8_t)(ctl >> 8),
      .bg = (uint8_t)(ctl >> 16),
      .link = (int16_t)link,
      .span = span,
  };
  line->nrun++;
}

void cmarkup_run_add(MU_OUT *out, const char *text, size_t len, int role,
                     int attr, int link) {
  cmarkup_run_span(out, text, len, role, attr, 0, link, -1, 0);
}

void cmarkup_run_ctl(MU_OUT *out, const char *text, size_t len, int role,
                     int ctl) {
  cmarkup_run_span(out, text, len, role, 0, 0, -1, -1, ctl);
}

void cmarkup_repeat(MU_OUT *out, const char *text, int times, int role) {
  for (int i = 0; i < times; i++) {
    cmarkup_run_add(out, text, strlen(text), role, 0, -1);
  }
}

void cmarkup_copy_line(MU_OUT *dst, MU_OUT *src, int li) {
  cmarkup_copy_line_as(dst, src, li, 0);
}

void cmarkup_copy_line_as(MU_OUT *dst, MU_OUT *src, int li, int ctl) {
  const CMARKUP_LINE *line = &src->lines[li];
  int at = dst->nlines ? cmarkup_line_width(dst, dst->nlines - 1) : 0;

  if (src->nframes && dst->nlines) {
    frames_move(dst, src, li, at);
  }

  if (dst->nlines && line->marquee) {
    /* its scrolling text where it lands in the line */
    CMARKUP_LINE *onto = &dst->lines[dst->nlines - 1];
    onto->marquee = line->marquee;
    onto->mq_col = (int16_t)(line->mq_col + at);
    onto->mq_w = line->mq_w;
    onto->mq_len = line->mq_len;
  }

  for (uint32_t r = line->run; r < line->run + line->nrun; r++) {
    const CMARKUP_RUN *run = &src->runs[r];
    cmarkup_run_span(dst, src->text.s + run->off, run->len, run->role,
                     run->attr, run->hue, run->link, run->span,
                     (ctl ? ctl : run->ctl | run->ctl_id << 8) | run->bg << 16);
  }

  if (dst->nlines && line->fill) {
    dst->lines[dst->nlines - 1].fill = line->fill;
  }
}

int cmarkup_text_width(const char *text, size_t len) {
  /* printable ASCII is a column a byte, no cluster joining it (the
   * layout's own blanks: nested boxes' lines are mostly them, and widths
   * are asked line by line at every level) */
  size_t ascii = 0;
  while (ascii < len && (unsigned char)text[ascii] >= 0x20 &&
         (unsigned char)text[ascii] < 0x7f) {
    ascii++;
  }

  if (ascii == len) {
    return (int)len;
  }

  int width = 0;
  size_t i = 0;

  while (i < len) {
    int cluster_w;
    size_t cluster_len = ctui_utf8_cluster(text + i, len - i, NULL, &cluster_w);

    if (cluster_len == 0) {
      break;
    }

    width += cluster_w;
    i += cluster_len;
  }

  return width;
}

int cmarkup_line_width(const MU_OUT *out, int li) {
  const CMARKUP_LINE *line = &out->lines[li];
  int width = 0;

  for (uint32_t r = line->run; r < line->run + line->nrun; r++) {
    width +=
        cmarkup_text_width(out->text.s + out->runs[r].off, out->runs[r].len);
  }

  return width;
}

/* span stands for a quiet picture (an icon's inline <svg>) the text tier
 * leaves out */
int cmarkup_quiet(const MU_LAY *layout, const MU_SPAN *span) {
  return !layout->frames && span->img >= 0 && span->img < layout->m->nimages &&
         layout->m->images[span->img].quiet;
}

int cmarkup_empty(const MU_LAY *layout, const MU_NODE *node) {
  switch (node->type) {
  case MU_PARA:
  case MU_HEADING:
    for (int i = node->sp; i < node->sp + node->nsp; i++) {
      if (layout->m->spans[i].len &&
          !cmarkup_quiet(layout, &layout->m->spans[i])) {
        return 0; /* breaks alone draw nothing */
      }
    }

    return 1;
  case MU_CODE:
  case MU_HR:
  case MU_ITEM:
    return 0;
  default:
    for (int i = 0; i < node->nkids; i++) {
      if (!cmarkup_empty(layout, node->kids[i])) {
        return 0;
      }
    }

    return 1;
  }
}

/* --- blocks --- */

static void wrap(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                 int width) {
  cmarkup_wrap_beside(layout, out, node, width, 0, width, NULL);
}

/* a frame's edges along its cells' outer side, all four */
#define BOTH (CMARKUP_FLUSH_ROWS | CMARKUP_FLUSH_COLS)

/* sub's lines, each after first (the first) or rest; an empty one after
 * blank, so no line ends in white space */
static void prefixed(MU_OUT *out, MU_OUT *sub, const char *first,
                     const char *rest, const char *blank, int role) {
  for (int i = 0; i < sub->nlines; i++) {
    cmarkup_line_new(out, 0);
    const char *prefix = i == 0 ? first : sub->lines[i].nrun ? rest : blank;

    cmarkup_run_add(out, prefix, strlen(prefix), role, 0, -1);
    cmarkup_copy_line(out, sub, i);
  }
}

/* the columns of the word text starts with (up to a blank) */
static int word_cols(const char *text, size_t len) {
  int cols = 0;
  for (size_t i = 0; i < len && text[i] != ' ';) {
    int cluster_w;
    size_t cluster_len = ctui_utf8_cluster(text + i, len - i, NULL, &cluster_w);

    if (cluster_len == 0) {
      break;
    }

    cols += cluster_w;
    i += cluster_len;
  }

  return cols;
}

static void code(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                 int width) {
  int first = out->nlines;
  const char *text = node->text.s ? node->text.s : "";
  size_t len = node->text.s ? node->text.len : 0;
  size_t skip = 0; /* bytes of node->text before text (for its hues) */

  if (len && text[0] == '\n' && !node->fence && !node->bare) {
    text++; /* <pre>'s first line break isn't its */
    len--;
    skip = 1;
  }

  while (len && (text[len - 1] == '\n' || text[len - 1] == ' ')) {
    len--;
  }

  /* a source is text: no background, no margin, no field */
  int role = node->bare ? CMARKUP_TEXT : CMARKUP_CODE;
  int pad = !node->bare;
  int room = width > 1 + pad ? width - pad : 1;

  if (node->info[0]) {
    cmarkup_line_new(out, CMARKUP_CODE);
    cmarkup_run_add(out, " ", 1, CMARKUP_CODE, 0, -1);
    cmarkup_run_add(out, node->info, strlen(node->info), CMARKUP_DIM, 0, -1);
  }

  const MU_LINKED *linked = (const MU_LINKED *)node->linked.s;
  size_t nlinked = node->linked.len / sizeof *linked;
  size_t linked_at = 0;
  size_t i = 0;

  do {
    const char *nl = memchr(text + i, '\n', len - i);
    size_t line_end = nl ? (size_t)(nl - text) : len;

    cmarkup_line_new(out, role);
    if (pad) {
      cmarkup_run_add(out, " ", 1, role, 0, -1);
    }

    int col = 0;
    while (i < line_end) {
      int cluster_w;
      size_t cluster_len =
          ctui_utf8_cluster(text + i, line_end - i, NULL, &cluster_w);

      if (cluster_len == 0) {
        break;
      }

      /* a source wraps at blanks: a word that doesn't fit on what's
       * left of the line starts the next (one longer than a line is cut) */
      int wrap = col + cluster_w > room;
      if (node->bare && !wrap && col > 0 && text[i] != ' ' &&
          text[i - 1] == ' ') {
        wrap = col + word_cols(text + i, line_end - i) > room;
      }

      if (wrap && col > 0) {
        cmarkup_line_new(out, role);
        if (pad) {
          cmarkup_run_add(out, " ", 1, role, 0, -1);
        }

        col = 0;
        if (node->bare && text[i] == ' ') {
          i += cluster_len; /* the blank it wrapped at */
          continue;
        }
      }

      size_t at = skip + i;
      int hue = at < node->hues.len ? (unsigned char)node->hues.s[at] : 0;

      /* a source's link: underlined in its value's colour */
      while (linked_at < nlinked && linked[linked_at].to <= at) {
        linked_at++;
      }

      int link = linked_at < nlinked && linked[linked_at].from <= at
                     ? linked[linked_at].link
                     : -1;
      cmarkup_run_span(out, text + i, cluster_len, role,
                       link >= 0 ? CTUI_ATTR_UNDERLINE : 0, hue, link, -1, 0);
      col += cluster_w;
      i += cluster_len;
    }

    i = line_end + 1;
  } while (i <= len);

  if (layout->frames && !MEASURING(width) && !node->bare) {
    cmarkup_frame(out, first, out->nlines - 1, 0, width, CMARKUP_FRAME_FIELD,
                  0xf, 2, BOTH);
  }
}

static int list_depth(const MU_NODE *node) {
  int depth = 0;
  for (node = node->parent; node; node = node->parent) {
    depth += node->type == MU_LIST;
  }

  return depth;
}

/* number as a roman numeral (1..3999; else in digits) into out */
static void roman(long number, int upper, char *out, size_t cap) {
  static const struct {
    int v;
    const char *s;
  } numerals[] = {{1000, "m"}, {900, "cm"}, {500, "d"}, {400, "cd"}, {100, "c"},
                  {90, "xc"},  {50, "l"},   {40, "xl"}, {10, "x"},   {9, "ix"},
                  {5, "v"},    {4, "iv"},   {1, "i"}};
  if (number < 1 || number > 3999) {
    snprintf(out, cap, "%ld", number);
    return;
  }

  size_t len = 0;
  out[0] = '\0';

  for (size_t i = 0; i < sizeof numerals / sizeof *numerals; i++) {
    while (number >= numerals[i].v && len + 3 < cap) {
      for (const char *letter = numerals[i].s; *letter; letter++) {
        out[len++] = upper ? (char)(*letter - 'a' + 'A') : *letter;
      }

      number -= numerals[i].v;
    }
  }

  out[len] = '\0';
}

/* item i's marker (without the padding), its role in *role */
static void marker(const MU_NODE *node, const MU_NODE *item, int i, int digits,
                   char *mark, size_t cap, int *role) {
  static const char *const bullets[] = {"• ", "◦ ", "▪ "};
  *role = item->mhue ? cmarkup_hue_role(item->mhue) : CMARKUP_MARK;
  *role = *role == CMARKUP_TEXT ? CMARKUP_MARK : *role;
  long number = node->start + i;

  if (item->type != MU_ITEM) {
    mark[0] = '\0';
  }

  else if (item->mtext && item->task < 0) {
    /* ::marker's content (its own spaces, as written) */
    snprintf(mark, cap, "%s", item->mtext);
  }

  else if (item->task >= 0) {
    snprintf(mark, cap, "%s ", item->task ? "☑" : "☐");
    *role = item->task ? CMARKUP_TIP : CMARKUP_MARK;
  }

  else if (item->mark) {
    char number_text[32];
    switch (item->mark - 1) {
    case CMARKUP_CSS_LIST_NONE:
      mark[0] = '\0';
      return;
    case CMARKUP_CSS_LIST_DISC:
      snprintf(mark, cap, "%s", bullets[0]);
      return;
    case CMARKUP_CSS_LIST_CIRCLE:
      snprintf(mark, cap, "%s", bullets[1]);
      return;
    case CMARKUP_CSS_LIST_SQUARE:
      snprintf(mark, cap, "%s", bullets[2]);
      return;
    case CMARKUP_CSS_LIST_LOWER_ALPHA:
    case CMARKUP_CSS_LIST_UPPER_ALPHA: {
      char first_letter =
          item->mark - 1 == CMARKUP_CSS_LIST_LOWER_ALPHA ? 'a' : 'A';
      size_t nletters = 0;
      char rev[16];

      for (long rest = number > 0 ? number : 1;
           rest > 0 && nletters < sizeof rev; rest = (rest - 1) / 26) {
        rev[nletters++] = (char)(first_letter + (rest - 1) % 26);
      }

      for (size_t j = 0; j < nletters; j++) {
        number_text[j] = rev[nletters - 1 - j];
      }

      number_text[nletters] = '\0';
      snprintf(mark, cap, "%s. ", number_text);
      return;
    }

    case CMARKUP_CSS_LIST_LOWER_ROMAN:
    case CMARKUP_CSS_LIST_UPPER_ROMAN:
      roman(number, item->mark - 1 == CMARKUP_CSS_LIST_UPPER_ROMAN, number_text,
            sizeof number_text);
      snprintf(mark, cap, "%s. ", number_text);
      return;
    default:
      snprintf(mark, cap, "%*ld. ", digits, number);
      return;
    }
  }

  else if (node->ordered) {
    snprintf(mark, cap, "%*ld. ", digits, number);
  }

  else {
    snprintf(mark, cap, "%s", bullets[list_depth(node) % 3]);
  }
}

static void list(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                 int width) {
  long last = node->start + node->nkids - 1;
  int digits = 1;

  for (long rest = last > 0 ? last : 1; rest >= 10; rest /= 10) {
    digits++;
  }

  /* the markers' column: the widest one's */
  int marker_w = 0;
  for (int i = 0; i < node->nkids; i++) {
    char mark[48];
    int role;
    marker(node, node->kids[i], i, digits, mark, sizeof mark, &role);

    int mark_w = cmarkup_text_width(mark, strlen(mark));
    marker_w = mark_w > marker_w ? mark_w : marker_w;
  }

  if (marker_w == 0 && (node->nkids == 0 || node->kids[0]->mark == 0)) {
    marker_w = node->ordered ? digits + 2 : 2;
  }

  /* the page's padding before the markers (they stand at its end, as a
   * browser's do); a list without markers in another list is indented
   * as a browser's 40 px would, quantised */
  int lead = node->css_indent ? node->css_indent - 1 - marker_w
             : marker_w == 0 && list_depth(node) > 0 ? 2
                                                     : 0;
  lead = lead < 0 ? 0 : lead > 32 ? 32 : lead;

  if (lead > width / 4) {
    lead = width / 4;
  }

  marker_w += lead;
  if (marker_w >= width) {
    marker_w = width > 1 ? width - 1 : 0;
    lead = 0;
  }

  for (int i = 0; i < node->nkids; i++) {
    const MU_NODE *item = node->kids[i];
    if (i > 0 && node->loose) {
      cmarkup_line_new(out, 0);
    }

    MU_OUT sub = {0};
    if (item->type == MU_ITEM) {
      cmarkup_blocks(layout, &sub, item, width - marker_w, !node->loose);
    }

    else {
      /* HTML's <ul><ul>: a list right in a list, under no marker */
      cmarkup_block(layout, &sub, item, width - marker_w);
    }

    if (sub.nlines == 0) {
      cmarkup_line_new(&sub, 0);
    }

    /* the marker padded to marker_w (cut to it when there's no room) */
    char one[48];
    char mark[96];
    char pad[80];
    int role;
    marker(node, item, i, digits, one, sizeof one, &role);

    int mark_w = cmarkup_text_width(one, strlen(one));
    snprintf(pad, sizeof pad, "%*s", marker_w, "");

    if (mark_w > marker_w - lead) {
      snprintf(mark, sizeof mark, "%s", pad);
    }

    else {
      snprintf(mark, sizeof mark, "%*s%s%*s", lead, "", one,
               marker_w - lead - mark_w, "");
    }

    prefixed(out, &sub, mark, pad, "", role);
    cmarkup_out_free(&sub);
  }
}

/* an alert's columns before its text where it is a message box: a
 * margin, its icon, a gap */
#define ALERT_PAD 6

static void quote(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                  int width) {
  static const char *const labels[] = {"Note", "Tip", "Important", "Warning",
                                       "Caution"};
  int role = node->alert   ? node->alert
             : node->level ? CMARKUP_QUOTE1 + (node->level - 1) % 3
                           : CMARKUP_MARK;
  MU_OUT sub = {0};

  if (node->alert && !node->titled) {
    const char *label = labels[node->alert - CMARKUP_NOTE];
    cmarkup_line_new(&sub, 0);
    cmarkup_run_add(&sub, label, strlen(label), role, CTUI_ATTR_BOLD, -1);

    if (node->nkids) {
      cmarkup_line_new(&sub, 0);
    }
  }

  if (node->alert && layout->frames && !MEASURING(width) &&
      width > ALERT_PAD + 8) {
    /* a message box: raised, its icon at the top left */
    cmarkup_blocks(layout, &sub, node, width - ALERT_PAD - 1, 0);
    int first = out->nlines;
    int mark = out->nframes;
    static const char pad[] = "      ";

    prefixed(out, &sub, pad, pad, pad, CMARKUP_TEXT);
    cmarkup_frames_in(out, mark);
    cmarkup_frame(out, first, out->nlines - 1, 0, width,
                  CMARKUP_CSS_BORDER_OUTSET, 0xf, 2, BOTH);
    static const int icons[] = {CMARKUP_FRAME_INFO, CMARKUP_FRAME_INFO,
                                CMARKUP_FRAME_INFO, CMARKUP_FRAME_WARNING,
                                CMARKUP_FRAME_ERROR};
    int last = out->nlines - 1 > first ? first + 1 : first;
    int frame_at = out->nframes;

    cmarkup_frame(out, first, last, 1, ALERT_PAD - 2,
                  icons[node->alert - CMARKUP_NOTE], 0, 1, BOTH);
    if (out->nframes > frame_at) {
      out->frames[frame_at].depth = 1;
    }

    cmarkup_out_free(&sub);
    return;
  }

  cmarkup_blocks(layout, &sub, node, width > 3 ? width - 2 : 1, 0);
  prefixed(out, &sub, "▎ ", "▎ ", "▎", role);
  cmarkup_out_free(&sub);
}

/* a <marquee>'s text laid out this wide at most (a line of it) */
#define MARQUEE_W 2000

/* a paragraph wrapped, each line centred or put right (text-align); not
 * while a table measures its cells. A <marquee>'s isn't wrapped: its
 * lines scroll through the width */
static void aligned(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                    int width) {
  if (node->marquee && !MEASURING(width) && width > 0) {
    int first = out->nlines;
    wrap(layout, out, node, MARQUEE_W);

    for (int i = first; i < out->nlines; i++) {
      CMARKUP_LINE *line = &out->lines[i];
      line->marquee = (uint8_t)node->marquee;
      line->mq_col = 0;
      line->mq_w = (int16_t)width;
      line->mq_len = (int16_t)cmarkup_line_width(out, i);
    }

    return;
  }

  if ((node->talign != MU_ALIGN_CENTER && node->talign != MU_ALIGN_RIGHT) ||
      MEASURING(width)) {
    wrap(layout, out, node, width);
    return;
  }

  MU_OUT sub = {0};
  wrap(layout, &sub, node, width);

  for (int i = 0; i < sub.nlines; i++) {
    int pad = width - cmarkup_line_width(&sub, i);
    pad = node->talign == MU_ALIGN_CENTER ? pad / 2 : pad;
    cmarkup_line_new(out, 0);

    for (; pad > 0; pad--) {
      cmarkup_run_add(out, " ", 1, CMARKUP_TEXT, 0, -1);
    }

    cmarkup_copy_line(out, &sub, i);
  }

  cmarkup_out_free(&sub);
}

/* what node draws itself, inside its box */
void cmarkup_content(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                     int width) {
  if (node->boxed == 1 && node->box.flow == CMARKUP_CSS_FLEX_ROW) {
    cmarkup_flex(layout, out, node, width);
    return;
  }

  if (node->boxed == 1 && node->box.flow == CMARKUP_CSS_GRID_FLOW &&
      node->box.grid > 0 && node->box.grid <= layout->m->ngrids) {
    cmarkup_grid(layout, out, node, width);
    return;
  }

  switch (node->type) {
  case MU_PARA:
    aligned(layout, out, node, width);
    break;
  case MU_HEADING:
    aligned(layout, out, node, width);
    if (node->level <= 2) {
      cmarkup_line_new(out, 0);
      cmarkup_repeat(out, node->level == 1 ? "━" : "─",
                     MEASURING(width) ? 1 : width,
                     node->level == 1 ? CMARKUP_HEADING : CMARKUP_DIM);
    }

    break;
  case MU_CODE:
    code(layout, out, node, width);
    break;
  case MU_HR:
    cmarkup_line_new(out, 0);
    if (layout->frames && !MEASURING(width)) {
      /* 95's etched line (a styled one flat) */
      cmarkup_repeat(out, " ", width, CMARKUP_TEXT);
      cmarkup_frame(out, out->nlines - 1, out->nlines - 1, 0, width,
                    node->level ? CMARKUP_CSS_BORDER_SOLID
                                : CMARKUP_CSS_BORDER_GROOVE,
                    1 << CMARKUP_CSS_TOP, node->level ? 1 : 2, 0);
      break;
    }

    cmarkup_repeat(out, "─", MEASURING(width) ? 1 : width, CMARKUP_DIM);
    break;
  case MU_QUOTE:
    quote(layout, out, node, width);
    break;
  case MU_LIST:
    list(layout, out, node, width);
    break;
  case MU_TABLE:
    cmarkup_table(layout, out, node, width);
    break;
  default: /* a div, an item or cell reached directly, a row; an item's
            * box keeps its list's tightness */
    cmarkup_blocks(layout, out, node, width,
                   node->type == MU_DIV && node->parent &&
                       node->parent->type == MU_ITEM && node->parent->parent &&
                       !node->parent->parent->loose);
    break;
  }
}

void cmarkup_block(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                   int width) {
  if (cmarkup_boxed(layout, node)) {
    cmarkup_box(layout, out, node, width);
  }

  else {
    cmarkup_content(layout, out, node, width);
  }
}

/* the lines between two blocks where frames are drawn: the margins
 * said, collapsed (the more of the two; one not said counts as the
 * blank line), the blank line when neither is */
static int gap(int below, int above) {
  if (below < 0 && above < 0) {
    return 1;
  }

  below = below < 0 ? 1 : below;
  above = above < 0 ? 1 : above;
  return below > above ? below : above;
}

static void float_pad(MU_OUT *out, int to) {
  int col = out->nlines ? cmarkup_line_width(out, out->nlines - 1) : 0;
  for (; col < to; col++) {
    cmarkup_run_add(out, " ", 1, CMARKUP_TEXT, 0, -1);
  }
}

/* sub's line li (NULL: none) as out's next line, with the float's next one
 * beside it while it has any */
static void float_line(MU_OUT *out, MU_FLOAT *floated, MU_OUT *sub, int li) {
  cmarkup_line_new(out, 0);
  int has_text = sub && sub->lines[li].nrun;

  if (floated->next >= floated->f.nlines) {
    if (sub) {
      cmarkup_copy_line(out, sub, li);
    }

    return;
  }

  if (floated->side == CMARKUP_CSS_FLOAT_LEFT) {
    cmarkup_copy_line(out, &floated->f, floated->next);
    if (has_text) {
      float_pad(out, floated->cols);
      cmarkup_copy_line(out, sub, li);
    }
  }

  else {
    if (has_text) {
      cmarkup_copy_line(out, sub, li);
    }

    float_pad(out, floated->at);
    cmarkup_copy_line(out, &floated->f, floated->next);
  }

  out->lines[out->nlines - 1].fill = 0;
  floated->next++;
}

/* the float's lines left, alone */
static void float_end(MU_OUT *out, MU_FLOAT *floated) {
  while (floated->side && floated->next < floated->f.nlines) {
    float_line(out, floated, NULL, 0);
  }

  cmarkup_out_free(&floated->f);
  floated->side = 0;
  floated->next = 0;
}

/* 1 if node (a float) went beside what follows: laid out into floated at its
 * width -- its own, else what it holds --, with room for FLOAT_TEXT
 * columns of text beside it */
static int float_start(const MU_LAY *layout, const MU_NODE *node, int width,
                       MU_FLOAT *floated) {
  if (!cmarkup_boxed(layout, node) || !node->box.floated || MEASURING(width)) {
    return 0;
  }

  const CMARKUP_CSS_BOX *box = &node->box;
  int margin_left =
      box->margin[CMARKUP_CSS_LEFT] > 0 ? box->margin[CMARKUP_CSS_LEFT] : 0;
  int margin_right =
      box->margin[CMARKUP_CSS_RIGHT] > 0 ? box->margin[CMARKUP_CSS_RIGHT] : 0;

  margin_left = margin_left > 4 ? 4 : margin_left;
  margin_right = margin_right > 4 ? 4 : margin_right;
  int cols = -1;
  const CMARKUP_CSS_SIZE *sizes[] = {&box->width, &box->max_width};

  for (int i = 0; i < 2; i++) {
    if (sizes[i]->v >= 0) {
      int size_cols =
          sizes[i]->pct ? (int)((long)width * sizes[i]->v / 100) + sizes[i]->off
                        : sizes[i]->v;
      size_cols = size_cols > 0 ? size_cols : 0;
      cols = cols < 0 || size_cols < cols ? size_cols : cols;
    }
  }

  cols = cols >= 0 ? cols : cmarkup_natural(layout, node);
  /* a table: at least room for its grid (table()'s three a column) */
  const MU_NODE *table = node->nkids ? node->kids[0] : NULL;

  for (int r = 0; table && table->type == MU_TABLE && r < table->nkids; r++) {
    int grid = table->kids[r]->nkids * 6 + 1;
    cols = grid > cols ? grid : cols;
  }

  cols += margin_left + margin_right;
  /* the side towards the text keeps a column from it */
  int side = box->floated == CMARKUP_CSS_FLOAT_LEFT ? CMARKUP_CSS_FLOAT_LEFT
                                                    : CMARKUP_CSS_FLOAT_RIGHT;
  int apart =
      (side == CMARKUP_CSS_FLOAT_LEFT ? margin_right : margin_left) > 0 ? 0 : 1;

  if (cols < 1 || cols + apart + FLOAT_TEXT > width ||
      cols * 100 > width * FLOAT_MOST) {
    return 0;
  }

  MU_OUT laid = {0};
  cmarkup_block(layout, &laid, node, cols);

  if (laid.nlines == 0) {
    cmarkup_out_free(&laid);
    return 0;
  }

  floated->f = laid;
  floated->side = side;
  floated->cols = cols + (side == CMARKUP_CSS_FLOAT_LEFT ? apart : 0);
  floated->text = width - cols - apart;
  floated->at = width - cols;
  floated->next = 0;

  return 1;
}

/* node laid out beside the float, after lines blank ones: a paragraph as
 * wide as there's room for (wider below the float), anything else in
 * the columns beside it. With no float there, a paragraph whose picture
 * floats starts one. */
static void float_beside(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                         int width, MU_FLOAT *floated, int lines) {
  MU_OUT sub = {0};
  for (int blank = 0; blank < lines; blank++) {
    cmarkup_line_new(&sub, 0);
  }

  int was = floated->side;
  int left = floated->f.nlines - floated->next - lines;
  int column = 0; /* past the float's end, node's lines stay in its column */

  floated->from = 0;
  if (node->type == MU_PARA && !cmarkup_boxed(layout, node) && !node->marquee &&
      node->talign != MU_ALIGN_CENTER && node->talign != MU_ALIGN_RIGHT) {
    cmarkup_wrap_beside(layout, &sub, node, was ? floated->text : width,
                        was && left > 0 ? left : 0, width,
                        was ? NULL : floated);
  }

  else {
    cmarkup_block(layout, &sub, node, was ? floated->text : width);
    column = was == CMARKUP_CSS_FLOAT_LEFT ? floated->cols : 0;
  }

  for (int i = 0; i < sub.nlines; i++) {
    if (floated->side && i >= floated->from &&
        floated->next < floated->f.nlines) {
      float_line(out, floated, &sub, i);
    }

    else {
      cmarkup_line_new(out, 0);
      if (column && sub.lines[i].nrun) {
        float_pad(out, column);
        cmarkup_copy_line(out, &sub, i);
        out->lines[out->nlines - 1].fill = 0;
      }

      else {
        cmarkup_copy_line(out, &sub, i);
      }
    }
  }

  cmarkup_out_free(&sub);
}

/* node's children one after another, a blank line between (none in a tight
 * list's item; the margins' lines where frames are drawn); a div's
 * children count as node's own. *below: the last block's bottom margin, or
 * those of the empty ones after it (-1 none said); -2 before the first.
 * A float goes beside the blocks after it (floated). */
static void kids(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                 int width, int tight, int *below, MU_FLOAT *floated) {
  for (int i = 0; i < node->nkids; i++) {
    const MU_NODE *kid = node->kids[i];
    if (kid == layout->skip) {
      continue;
    }

    if (cmarkup_empty(layout, kid)) {
      /* its margins collapse through it */
      if (*below > -2 && kid->space[0] > *below) {
        *below = kid->space[0];
      }

      if (*below > -2 && kid->space[1] > *below) {
        *below = kid->space[1];
      }

      continue;
    }

    if (floated->side &&
        (floated->next >= floated->f.nlines || (kid->clear & floated->side))) {
      float_end(out, floated);
    }

    if (kid->type == MU_DIV && !cmarkup_boxed(layout, kid)) {
      kids(layout, out, kid, width, tight, below, floated);
      continue;
    }

    int lines = 0;
    if (*below > -2 && !tight) {
      lines = layout->frames ? gap(*below, kid->space[0]) : 1;
    }

    MU_FLOAT next = {0};
    if (float_start(layout, kid, width, &next)) {
      if (floated->side == next.side && next.cols <= floated->cols) {
        /* under the one still there, a line apart */
        cmarkup_line_new(&floated->f, 0);
        for (int li = 0; li < next.f.nlines; li++) {
          cmarkup_line_new(&floated->f, 0);
          if (floated->side == CMARKUP_CSS_FLOAT_RIGHT) {
            float_pad(&floated->f, floated->cols - next.cols);
          }

          cmarkup_copy_line(&floated->f, &next.f, li);
        }

        cmarkup_out_free(&next.f);
        continue;
      }

      float_end(out, floated);
      for (int blank = 0; blank < lines; blank++) {
        cmarkup_line_new(out, 0);
      }

      *floated = next;
      *below = -2; /* the next block starts on its first line */
      continue;
    }

    if (floated->side && floated->f.nlines - floated->next <= lines) {
      /* it ends beside the lines before kid */
      for (; floated->next < floated->f.nlines; lines--) {
        float_line(out, floated, NULL, 0);
      }

      float_end(out, floated);
    }

    if (floated->side || (kid->floats && layout->frames &&
                          kid->type == MU_PARA && !MEASURING(width))) {
      float_beside(layout, out, kid, width, floated, lines);
    }

    else {
      for (int blank = 0; blank < lines; blank++) {
        cmarkup_line_new(out, 0);
      }

      cmarkup_block(layout, out, kid, width);
    }

    *below = kid->space[1];
  }
}

void cmarkup_blocks(const MU_LAY *layout, MU_OUT *out, const MU_NODE *node,
                    int width, int tight) {
  int below = -2;
  MU_FLOAT floated = {0};

  kids(layout, out, node, width < 1 ? 1 : width, tight, &below, &floated);
  float_end(out, &floated);
}
