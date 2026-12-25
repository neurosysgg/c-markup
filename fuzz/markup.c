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

static void check(const CMARKUP_LINES *lines, int nimages) {
  size_t text = 0;
  for (size_t r = 0; r < lines->nruns; r++) {
    size_t end = (size_t)lines->runs[r].off + lines->runs[r].len;
    text = end > text ? end : text;
    FUZZ_CHECK(lines->runs[r].link >= -1 && lines->runs[r].link < lines->nlinks,
               "a run's link %d of %d", lines->runs[r].link, lines->nlinks);
    FUZZ_CHECK(lines->runs[r].role < CMARKUP_ROLES, "role %d",
               lines->runs[r].role);
  }

  FUZZ_CHECK(lines->nruns == 0 || text <= strlen(lines->text),
             "a run past the text's end");
  size_t next = 0;

  for (int i = 0; i < lines->nlines; i++) {
    FUZZ_CHECK(lines->lines[i].run == next, "line %d's runs don't follow on",
               i);
    const CMARKUP_LINE *line = &lines->lines[i];

    FUZZ_CHECK(!line->marquee ||
                   (line->marquee <= CMARKUP_MARQUEE_ALTERNATE &&
                    line->mq_col >= 0 && line->mq_w > 0 && line->mq_len >= 0),
               "line %d: marquee %d at %d, %d wide, %d long", i, line->marquee,
               line->mq_col, line->mq_w, line->mq_len);
    next += lines->lines[i].nrun;
  }

  FUZZ_CHECK(next == lines->nruns, "runs outside the lines");
  for (int i = 0; i < lines->nlinks; i++) {
    FUZZ_CHECK(lines->links[i] && lines->link_line[i] < lines->nlines,
               "link %d's line", i);
  }

  for (int i = 0; i < lines->nframes; i++) {
    const CMARKUP_FRAME *frame = &lines->frames[i];
    FUZZ_CHECK(frame->first >= 0 && frame->first <= frame->last &&
                   frame->last < lines->nlines && frame->col >= 0 &&
                   frame->cols >= 1 &&
                   frame->col + frame->cols <=
                       (lines->width > 2 ? lines->width : 2) + 2 &&
                   frame->style >= 1 && frame->style <= CMARKUP_FRAME_IMAGE &&
                   (frame->style != CMARKUP_FRAME_IMAGE ||
                    (frame->img >= 0 && frame->img < nimages)) &&
                   frame->sides <= 0xf && frame->px >= 1 && frame->px <= 2 &&
                   (i == 0 || frame[-1].first <= frame->first),
               "frame %d: lines %d-%d, cols %d+%d of %d, style %d", i,
               frame->first, frame->last, frame->col, frame->cols, lines->width,
               frame->style);
    FUZZ_CHECK(frame->fill < CMARKUP_CSS_PANELS &&
                   frame->ink <= CMARKUP_CSS_HUE_MAGENTA && frame->gap >= 0 &&
                   frame->gap_cols >= 0 &&
                   frame->gap + frame->gap_cols <= frame->cols,
               "frame %d: fill %d, ink %d, gap %d+%d of %d", i, frame->fill,
               frame->ink, frame->gap, frame->gap_cols, frame->cols);
  }

  for (size_t r = 0; r < lines->nruns; r++) {
    FUZZ_CHECK(lines->runs[r].bg < CMARKUP_CSS_PANELS,
               "run %zu's background %d", r, lines->runs[r].bg);
  }

  for (int i = 0; i < lines->nanchors; i++) {
    FUZZ_CHECK(lines->anchors[i] && lines->anchor_line[i] >= -1 &&
                   lines->anchor_line[i] < lines->nlines &&
                   cmarkup_anchor_line(lines, lines->anchors[i]) >= -1,
               "anchor %d's line", i);
  }
}

/* markup's controls followed, a field given text, a select's first option
 * picked, into state: then the document parsed again with it */
static CMARKUP_MARKUP *work(CMARKUP_MARKUP *markup, const char *buf, size_t len,
                            CMARKUP_STATE *state) {
  CMARKUP_LINES lines = {0};
  if (cmarkup_layout(markup, 40, &lines) != 0) {
    return markup;
  }

  for (int k = 0, done = 0; k < lines.nlinks && done < 16; k++) {
    if (cmarkup_control(markup, k) < 0) {
      continue;
    }

    done++;
    CMARKUP_DID did = {0};
    int result = cmarkup_control_do(markup, k, state, &did);

    if (result == CMARKUP_DO_TEXT) {
      free(did.url.s);
      did.url = (CTUI_BUF){0};
      result = cmarkup_control_text(markup, did.node, "a b&c=%", state, &did);
    }

    else if (result == CMARKUP_DO_CHOOSE) {
      result = cmarkup_control_pick(markup, k, 0, state);
    }

    FUZZ_CHECK(result >= CMARKUP_DO_NONE && result <= CMARKUP_DO_POST,
               "a control did %d", result);
    FUZZ_CHECK((result != CMARKUP_DO_GET && result != CMARKUP_DO_POST) ||
                   (did.url.s && strlen(did.url.s) == did.url.len),
               "a form sent without its URL");
    FUZZ_CHECK(result != CMARKUP_DO_POST ||
                   (did.type[0] && (!did.body.len || did.body.s)),
               "a POST without its type or body");
    free(did.url.s);
    free(did.body.s);
  }

  cmarkup_lines_free(&lines);
  CMARKUP_MARKUP *again = cmarkup_page_as(buf, len, 0, NULL, NULL, state);

  if (again) {
    cmarkup_free(markup);
    return again;
  }

  return markup;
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
  CMARKUP_STATE state = {0};
  CMARKUP_MARKUP *markup =
      plain  ? cmarkup_text(buf, size - 1)
      : page ? cmarkup_page(buf, size - 1, 1, &info, NULL)
      : html ? cmarkup_page_as(buf, size - 1, 0, NULL, NULL, &state)
             : cmarkup_md(buf, size - 1);

  if (markup && html) {
    markup = work(markup, buf, size - 1, &state);
  }

  if (page) {
    FUZZ_CHECK(memchr(info.title, 0, sizeof info.title) &&
                   memchr(info.base, 0, sizeof info.base) &&
                   memchr(info.refresh, 0, sizeof info.refresh),
               "the page's info unterminated");
  }

  if (markup) {
    CMARKUP_LINES lines = {0};
    const CMARKUP_IMAGE *images;
    int nimages = cmarkup_images(markup, &images);

    if (cmarkup_layout(markup, width, &lines) == 0) {
      check(&lines, nimages);
      /* as plain text: every link shown numbered and listed once */
      CTUI_BUF as_plain = {0};

      FUZZ_CHECK(cmarkup_plain(&lines, &as_plain) == 0,
                 "plain text out of memory");
      FUZZ_CHECK(!as_plain.s || strlen(as_plain.s) == as_plain.len,
                 "plain text with a NUL");
      free(as_plain.s);
    }

    if (cmarkup_layout(markup, 1, &lines) == 0) {
      check(&lines, nimages);
    }

    /* as where controls are drawn: one-line bordered boxes as chips,
     * what spans lines as frames */
    if (cmarkup_layout_as(markup, width, CMARKUP_LAYOUT_CHIPS, &lines) == 0) {
      check(&lines, nimages);
    }

    if (cmarkup_layout_as(markup, width,
                          CMARKUP_LAYOUT_CHIPS | CMARKUP_LAYOUT_FRAMES,
                          &lines) == 0) {
      check(&lines, nimages);
    }

    /* the pictures' own sizes come (from the input's bytes), some fail */
    for (int i = 0; i < nimages; i++) {
      unsigned char wide = data[(size_t)i % size];
      unsigned char high = data[(size_t)(i * 7) % size];

      cmarkup_image_size(markup, i, wide % 5 ? wide * 13 : 0, high * 11 + 1);
      if (high % 3 == 0) {
        /* an iframe back to its link line (an empty page came) */
        cmarkup_iframe_text(markup, i);
      }
    }

    if (nimages &&
        cmarkup_layout_as(markup, width,
                          CMARKUP_LAYOUT_CHIPS | CMARKUP_LAYOUT_FRAMES,
                          &lines) == 0) {
      check(&lines, nimages);
    }

    cmarkup_lines_free(&lines);
    cmarkup_free(markup);
  }

  cmarkup_state_clear(&state);
  free(buf);
  return 0;
}
