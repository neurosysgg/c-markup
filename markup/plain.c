#include "markup/markup.h"

#include "json/buf.h"

#include <stdlib.h>
#include <string.h>

static void add(CTUI_BUF *buf, const char *text) {
  ctui_buf_add(buf, text, strlen(text));
}

/* a link's number once it's shown, 0 before */
typedef struct {
  int *num;
  int *order; /* the links by number */
  int n;
} NUMBERS;

static int number(NUMBERS *numbers, int link) {
  if (!numbers->num[link]) {
    numbers->order[numbers->n] = link;
    numbers->num[link] = ++numbers->n;
  }

  return numbers->num[link];
}

/* the bytes [text, text + len) only box drawing (U+2500-U+257F: a heading's
 * rule, a table's border, <hr>) and spaces */
static int only_rules(const char *text, size_t len) {
  int any = 0;
  for (size_t i = 0; i < len;) {
    if (text[i] == ' ') {
      i++;
    }

    else if (i + 2 < len && (unsigned char)text[i] == 0xe2 &&
             ((unsigned char)text[i + 1] == 0x94 ||
              (unsigned char)text[i + 1] == 0x95)) {
      any = 1;
      i += 3;
    }

    else {
      return 0;
    }
  }

  return any;
}

/* line i written into out (its trailing blanks dropped): 0 when it holds
 * nothing but blanks, 1 otherwise */
static int put_line(const CMARKUP_LINES *lines, int i, int heading,
                    NUMBERS *numbers, CTUI_BUF *out) {
  const CMARKUP_LINE *line = &lines->lines[i];
  size_t start = out->len;

  if (heading) {
    add(out, heading == CMARKUP_HEADING ? "# " : "## ");
  }

  size_t mark = out->len;
  for (uint32_t r = line->run; r < line->run + line->nrun; r++) {
    const CMARKUP_RUN *run = &lines->runs[r];
    ctui_buf_add(out, lines->text + run->off, run->len);
    int link = run->link;
    int ends =
        link >= 0 && link < lines->nlinks &&
        (r + 1 == line->run + line->nrun || lines->runs[r + 1].link != link);

    if (ends) {
      /* trailing blanks of the link's text before its number */
      while (out->len > mark && out->s[out->len - 1] == ' ') {
        out->len--;
      }

      ctui_buf_printf(out, "[%d]", number(numbers, link));
    }
  }

  while (out->len > mark && out->s[out->len - 1] == ' ') {
    out->len--;
  }

  if (out->len == mark || only_rules(out->s + mark, out->len - mark)) {
    out->len = start;
    if (out->s) {
      out->s[out->len] = '\0';
    }

    return 0;
  }

  ctui_buf_add(out, "\n", 1);
  return 1;
}

int cmarkup_plain(const CMARKUP_LINES *lines, CTUI_BUF *out) {
  NUMBERS numbers = {0};
  if (lines->nlinks > 0) {
    numbers.num = calloc((size_t)lines->nlinks, sizeof *numbers.num);
    numbers.order = calloc((size_t)lines->nlinks, sizeof *numbers.order);

    if (!numbers.num || !numbers.order) {
      free(numbers.num);
      free(numbers.order);
      return -1;
    }
  }

  size_t start = out->len;
  int blank = 1; /* none at the top either */
  int prev_heading = 0;

  for (int i = 0; i < lines->nlines; i++) {
    const CMARKUP_LINE *line = &lines->lines[i];
    int role = line->nrun ? lines->runs[line->run].role : CMARKUP_TEXT;
    int heading =
        role == CMARKUP_HEADING || role == CMARKUP_HEADING3 ? role : 0;
    /* a heading wrapped onto lines is marked once */
    int mark = heading && heading != prev_heading ? heading : 0;

    if (put_line(lines, i, mark, &numbers, out)) {
      blank = 0;
      prev_heading = heading;
    }

    else {
      if (!blank) {
        ctui_buf_add(out, "\n", 1);
      }

      blank = 1;
      prev_heading = 0;
    }
  }

  /* nor at the end */
  if (blank && out->len > start && out->s[out->len - 1] == '\n' &&
      out->len - start >= 2 && out->s[out->len - 2] == '\n') {
    out->s[--out->len] = '\0';
  }

  if (numbers.n) {
    add(out, "\nLinks:\n");
    for (int k = 0; k < numbers.n; k++) {
      const char *url = lines->links[numbers.order[k]];
      ctui_buf_printf(out, "[%d] %s\n", k + 1, url ? url : "");
    }
  }

  free(numbers.num);
  free(numbers.order);
  return 0;
}
