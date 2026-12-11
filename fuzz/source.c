/* a document's source coloured (markup/source.c: View > Document
 * Source): the DOM's and the CSS lexer's reading of it as hues, laid
 * out at a width, wrapped at blanks; its links (href= / src=, url(),
 * @import) on runs, each link starting on a line. First byte: its low two bits
 * the language (0 plain, 1 HTML, 2 CSS, 3 HTML), the rest the width (1-64); the
 * rest of the input is the document, NULs and all. */
#include "fuzz.h"

#include "markup/markup.h"

#include "core/cell.h"

static void check(const CMARKUP_LINES *l) {
  size_t next = 0;
  for (int i = 0; i < l->nlines; i++) {
    FUZZ_CHECK(l->lines[i].run == next, "line %d's runs don't follow on", i);
    next += l->lines[i].nrun;
  }
  FUZZ_CHECK(next == l->nruns, "runs outside the lines");
  for (size_t r = 0; r < l->nruns; r++) {
    FUZZ_CHECK(l->runs[r].hue <= CMARKUP_CSS_HUE_MAGENTA &&
                   l->runs[r].role == CMARKUP_TEXT && l->runs[r].link >= -1 &&
                   l->runs[r].link < l->nlinks &&
                   (l->runs[r].link < 0) ==
                       !(l->runs[r].attr & CTUI_ATTR_UNDERLINE) &&
                   (size_t)l->runs[r].off + l->runs[r].len <= strlen(l->text),
               "run %zu: hue %d, role %d", r, l->runs[r].hue, l->runs[r].role);
  }
  for (int i = 0; i < l->nlinks; i++) {
    FUZZ_CHECK(l->link_line[i] >= -1 && l->link_line[i] < l->nlines &&
                   l->links[i] && l->links[i][0],
               "link %d: line %d", i, l->link_line[i]);
  }
  FUZZ_CHECK(l->nframes == 0, "a source has no frames (%d)", l->nframes);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (size == 0) {
    return 0;
  }
  int lang = data[0] & 3;
  lang = lang == 3 ? CMARKUP_SOURCE_HTML : lang;
  int width = (data[0] >> 2) % 64 + 1;
  /* its own allocation, so reading past it is caught */
  char *buf = malloc(size);
  memcpy(buf, data + 1, size - 1);
  CMARKUP_MARKUP *m = cmarkup_source(buf, size - 1, lang);
  if (m) {
    CMARKUP_LINES l = {0};
    if (cmarkup_layout(m, width, &l) == 0) {
      check(&l);
    }
    if (cmarkup_layout_as(m, width, CMARKUP_LAYOUT_FRAMES, &l) == 0) {
      check(&l);
    }
    cmarkup_lines_free(&l);
    cmarkup_free(m);
  }
  free(buf);
  return 0;
}
