/* a document's source coloured (markup/source.c: View > Document
 * Source): the DOM's and the CSS lexer's reading of it as hues, laid
 * out at a width, wrapped at blanks; its links (href= / src=, url(),
 * @import) on runs, each link starting on a line. First byte: its low two bits
 * the language (0 plain, 1 HTML, 2 CSS, 3 HTML), the rest the width (1-64); the
 * rest of the input is the document, NULs and all. */
#include "fuzz.h"

#include "markup/markup.h"

#include "core/cell.h"

static void check(const CMARKUP_LINES *lines) {
  size_t next = 0;
  for (int i = 0; i < lines->nlines; i++) {
    FUZZ_CHECK(lines->lines[i].run == next, "line %d's runs don't follow on",
               i);
    next += lines->lines[i].nrun;
  }

  FUZZ_CHECK(next == lines->nruns, "runs outside the lines");
  for (size_t r = 0; r < lines->nruns; r++) {
    FUZZ_CHECK(
        lines->runs[r].hue <= CMARKUP_CSS_HUE_MAGENTA &&
            lines->runs[r].role == CMARKUP_TEXT && lines->runs[r].link >= -1 &&
            lines->runs[r].link < lines->nlinks &&
            (lines->runs[r].link < 0) ==
                !(lines->runs[r].attr & CTUI_ATTR_UNDERLINE) &&
            (size_t)lines->runs[r].off + lines->runs[r].len <=
                strlen(lines->text),
        "run %zu: hue %d, role %d", r, lines->runs[r].hue, lines->runs[r].role);
  }

  for (int i = 0; i < lines->nlinks; i++) {
    FUZZ_CHECK(lines->link_line[i] >= -1 &&
                   lines->link_line[i] < lines->nlines && lines->links[i] &&
                   lines->links[i][0],
               "link %d: line %d", i, lines->link_line[i]);
  }

  FUZZ_CHECK(lines->nframes == 0, "a source has no frames (%d)",
             lines->nframes);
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
  CMARKUP_MARKUP *markup = cmarkup_source(buf, size - 1, lang);

  if (markup) {
    CMARKUP_LINES lines = {0};
    if (cmarkup_layout(markup, width, &lines) == 0) {
      check(&lines);
    }

    if (cmarkup_layout_as(markup, width, CMARKUP_LAYOUT_FRAMES, &lines) == 0) {
      check(&lines);
    }

    cmarkup_lines_free(&lines);
    cmarkup_free(markup);
  }

  free(buf);
  return 0;
}
