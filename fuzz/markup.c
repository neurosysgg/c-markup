/* the markup library (markup/): a document as markdown, HTML or plain
 * text, laid out at a width and written out as plain text (plain.c). First
 * byte: below 128, its low bit picks HTML over markdown and the rest is the
 * width (1-64); from 128 on, the width in bits 1-6 and the low bit picking a
 * web page in reader mode (reader.c) over plain text (a mail's); the rest of
 * the input is the document, NULs and all. HTML is parsed as a browser's page
 * view does (a state: its controls as links), each control then worked (form.c)
 * and the page parsed again with what that left. */
#include "fuzz.h"

#include "markup/markup.h"

#include "json/buf.h"

static void check(const CMARKUP_LINES *l, int nimages) {
  size_t text = 0;
  for (size_t r = 0; r < l->nruns; r++) {
    size_t end = (size_t)l->runs[r].off + l->runs[r].len;
    text = end > text ? end : text;
    FUZZ_CHECK(l->runs[r].link >= -1 && l->runs[r].link < l->nlinks,
               "a run's link %d of %d", l->runs[r].link, l->nlinks);
    FUZZ_CHECK(l->runs[r].role < CMARKUP_ROLES, "role %d", l->runs[r].role);
  }
  FUZZ_CHECK(l->nruns == 0 || text <= strlen(l->text),
             "a run past the text's end");
  size_t next = 0;
  for (int i = 0; i < l->nlines; i++) {
    FUZZ_CHECK(l->lines[i].run == next, "line %d's runs don't follow on", i);
    const CMARKUP_LINE *ln = &l->lines[i];
    FUZZ_CHECK(!ln->marquee ||
                   (ln->marquee <= CMARKUP_MARQUEE_ALTERNATE &&
                    ln->mq_col >= 0 && ln->mq_w > 0 && ln->mq_len >= 0),
               "line %d: marquee %d at %d, %d wide, %d long", i, ln->marquee,
               ln->mq_col, ln->mq_w, ln->mq_len);
    next += l->lines[i].nrun;
  }
  FUZZ_CHECK(next == l->nruns, "runs outside the lines");
  for (int i = 0; i < l->nlinks; i++) {
    FUZZ_CHECK(l->links[i] && l->link_line[i] < l->nlines, "link %d's line", i);
  }
  for (int i = 0; i < l->nframes; i++) {
    const CMARKUP_FRAME *f = &l->frames[i];
    FUZZ_CHECK(f->first >= 0 && f->first <= f->last && f->last < l->nlines &&
                   f->col >= 0 && f->cols >= 1 &&
                   f->col + f->cols <= (l->width > 2 ? l->width : 2) + 2 &&
                   f->style >= 1 && f->style <= CMARKUP_FRAME_IMAGE &&
                   (f->style != CMARKUP_FRAME_IMAGE ||
                    (f->img >= 0 && f->img < nimages)) &&
                   f->sides <= 0xf && f->px >= 1 && f->px <= 2 &&
                   (i == 0 || f[-1].first <= f->first),
               "frame %d: lines %d-%d, cols %d+%d of %d, style %d", i, f->first,
               f->last, f->col, f->cols, l->width, f->style);
    FUZZ_CHECK(f->fill < CMARKUP_CSS_PANELS &&
                   f->ink <= CMARKUP_CSS_HUE_MAGENTA && f->gap >= 0 &&
                   f->gap_cols >= 0 && f->gap + f->gap_cols <= f->cols,
               "frame %d: fill %d, ink %d, gap %d+%d of %d", i, f->fill, f->ink,
               f->gap, f->gap_cols, f->cols);
  }
  for (size_t r = 0; r < l->nruns; r++) {
    FUZZ_CHECK(l->runs[r].bg < CMARKUP_CSS_PANELS, "run %zu's background %d", r,
               l->runs[r].bg);
  }
  for (int i = 0; i < l->nanchors; i++) {
    FUZZ_CHECK(l->anchors[i] && l->anchor_line[i] >= -1 &&
                   l->anchor_line[i] < l->nlines &&
                   cmarkup_anchor_line(l, l->anchors[i]) >= -1,
               "anchor %d's line", i);
  }
}

/* m's controls followed, a field given text, a select's first option
 * picked, into st: then the document parsed again with it */
static CMARKUP_MARKUP *work(CMARKUP_MARKUP *m, const char *buf, size_t n,
                            CMARKUP_STATE *st) {
  CMARKUP_LINES l = {0};
  if (cmarkup_layout(m, 40, &l) != 0) {
    return m;
  }
  for (int k = 0, done = 0; k < l.nlinks && done < 16; k++) {
    if (cmarkup_control(m, k) < 0) {
      continue;
    }
    done++;
    CMARKUP_DID did = {0};
    int r = cmarkup_control_do(m, k, st, &did);
    if (r == CMARKUP_DO_TEXT) {
      free(did.url.s);
      did.url = (CTUI_BUF){0};
      r = cmarkup_control_text(m, did.node, "a b&c=%", st, &did);
    } else if (r == CMARKUP_DO_CHOOSE) {
      r = cmarkup_control_pick(m, k, 0, st);
    }
    FUZZ_CHECK(r >= CMARKUP_DO_NONE && r <= CMARKUP_DO_POST, "a control did %d",
               r);
    FUZZ_CHECK((r != CMARKUP_DO_GET && r != CMARKUP_DO_POST) ||
                   (did.url.s && strlen(did.url.s) == did.url.len),
               "a form sent without its URL");
    FUZZ_CHECK(r != CMARKUP_DO_POST ||
                   (did.type[0] && (!did.body.len || did.body.s)),
               "a POST without its type or body");
    free(did.url.s);
    free(did.body.s);
  }
  cmarkup_lines_free(&l);
  CMARKUP_MARKUP *again = cmarkup_page_as(buf, n, 0, NULL, NULL, st);
  if (again) {
    cmarkup_free(m);
    return again;
  }
  return m;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (size == 0) {
    return 0;
  }
  int plain = (data[0] & 0x81) == 0x80;
  int page = (data[0] & 0x81) == 0x81;
  int html = !(data[0] & 0x80) && (data[0] & 1);
  int width = ((data[0] >> 1) & 0x3F) + 1;
  /* its own allocation, so reading past it is caught */
  char *buf = malloc(size);
  memcpy(buf, data + 1, size - 1);
  CMARKUP_PAGE info;
  CMARKUP_STATE st = {0};
  CMARKUP_MARKUP *m = plain  ? cmarkup_text(buf, size - 1)
                      : page ? cmarkup_page(buf, size - 1, 1, &info, NULL)
                      : html
                          ? cmarkup_page_as(buf, size - 1, 0, NULL, NULL, &st)
                          : cmarkup_md(buf, size - 1);
  if (m && html) {
    m = work(m, buf, size - 1, &st);
  }
  if (page) {
    FUZZ_CHECK(memchr(info.title, 0, sizeof info.title) &&
                   memchr(info.base, 0, sizeof info.base) &&
                   memchr(info.refresh, 0, sizeof info.refresh),
               "the page's info unterminated");
  }
  if (m) {
    CMARKUP_LINES l = {0};
    const CMARKUP_IMAGE *im;
    int ni = cmarkup_images(m, &im);
    if (cmarkup_layout(m, width, &l) == 0) {
      check(&l, ni);
      /* as plain text: every link shown numbered and listed once */
      CTUI_BUF t = {0};
      FUZZ_CHECK(cmarkup_plain(&l, &t) == 0, "plain text out of memory");
      FUZZ_CHECK(!t.s || strlen(t.s) == t.len, "plain text with a NUL");
      free(t.s);
    }
    if (cmarkup_layout(m, 1, &l) == 0) {
      check(&l, ni);
    }
    /* as where controls are drawn: one-line bordered boxes as chips,
     * what spans lines as frames */
    if (cmarkup_layout_as(m, width, CMARKUP_LAYOUT_CHIPS, &l) == 0) {
      check(&l, ni);
    }
    if (cmarkup_layout_as(
            m, width, CMARKUP_LAYOUT_CHIPS | CMARKUP_LAYOUT_FRAMES, &l) == 0) {
      check(&l, ni);
    }
    /* the pictures' own sizes come (from the input's bytes), some fail */
    for (int i = 0; i < ni; i++) {
      unsigned char a = data[(size_t)i % size],
                    b = data[(size_t)(i * 7) % size];
      cmarkup_image_size(m, i, a % 5 ? a * 13 : 0, b * 11 + 1);
      if (b % 3 == 0) {
        /* an iframe back to its link line (an empty page came) */
        cmarkup_iframe_text(m, i);
      }
    }
    if (ni && cmarkup_layout_as(m, width,
                                CMARKUP_LAYOUT_CHIPS | CMARKUP_LAYOUT_FRAMES,
                                &l) == 0) {
      check(&l, ni);
    }
    cmarkup_lines_free(&l);
    cmarkup_free(m);
  }
  cmarkup_state_clear(&st);
  free(buf);
  return 0;
}
