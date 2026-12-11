#include "markup/markup.h"

#include "json/buf.h"

#include <stdlib.h>
#include <string.h>

static void add(CTUI_BUF *b, const char *s) { ctui_buf_add(b, s, strlen(s)); }

/* a link's number once it's shown, 0 before */
typedef struct {
  int *num;
  int *order; /* the links by number */
  int n;
} NUMBERS;

static int number(NUMBERS *nb, int link) {
  if (!nb->num[link]) {
    nb->order[nb->n] = link;
    nb->num[link] = ++nb->n;
  }
  return nb->num[link];
}

/* the bytes [s, s + n) only box drawing (U+2500-U+257F: a heading's
 * rule, a table's border, <hr>) and spaces */
static int only_rules(const char *s, size_t n) {
  int any = 0;
  for (size_t i = 0; i < n;) {
    if (s[i] == ' ') {
      i++;
    } else if (i + 2 < n && (unsigned char)s[i] == 0xe2 &&
               ((unsigned char)s[i + 1] == 0x94 ||
                (unsigned char)s[i + 1] == 0x95)) {
      any = 1;
      i += 3;
    } else {
      return 0;
    }
  }
  return any;
}

/* line i written into out (its trailing blanks dropped): 0 when it holds
 * nothing but blanks, 1 otherwise */
static int put_line(const CMARKUP_LINES *l, int i, int heading, NUMBERS *nb,
                    CTUI_BUF *out) {
  const CMARKUP_LINE *x = &l->lines[i];
  size_t start = out->len;
  if (heading) {
    add(out, heading == CMARKUP_HEADING ? "# " : "## ");
  }
  size_t mark = out->len;
  for (uint32_t r = x->run; r < x->run + x->nrun; r++) {
    const CMARKUP_RUN *span = &l->runs[r];
    ctui_buf_add(out, l->text + span->off, span->len);
    int k = span->link;
    int ends = k >= 0 && k < l->nlinks &&
               (r + 1 == x->run + x->nrun || l->runs[r + 1].link != k);
    if (ends) {
      /* trailing blanks of the link's text before its number */
      while (out->len > mark && out->s[out->len - 1] == ' ') {
        out->len--;
      }
      ctui_buf_printf(out, "[%d]", number(nb, k));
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

int cmarkup_plain(const CMARKUP_LINES *l, CTUI_BUF *out) {
  NUMBERS nb = {0};
  if (l->nlinks > 0) {
    nb.num = calloc((size_t)l->nlinks, sizeof *nb.num);
    nb.order = calloc((size_t)l->nlinks, sizeof *nb.order);
    if (!nb.num || !nb.order) {
      free(nb.num);
      free(nb.order);
      return -1;
    }
  }
  size_t start = out->len;
  int blank = 1; /* none at the top either */
  int prev_heading = 0;
  for (int i = 0; i < l->nlines; i++) {
    const CMARKUP_LINE *x = &l->lines[i];
    int role = x->nrun ? l->runs[x->run].role : CMARKUP_TEXT;
    int heading =
        role == CMARKUP_HEADING || role == CMARKUP_HEADING3 ? role : 0;
    /* a heading wrapped onto lines is marked once */
    int mark = heading && heading != prev_heading ? heading : 0;
    if (put_line(l, i, mark, &nb, out)) {
      blank = 0;
      prev_heading = heading;
    } else {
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
  if (nb.n) {
    add(out, "\nLinks:\n");
    for (int k = 0; k < nb.n; k++) {
      const char *u = l->links[nb.order[k]];
      ctui_buf_printf(out, "[%d] %s\n", k + 1, u ? u : "");
    }
  }
  free(nb.num);
  free(nb.order);
  return 0;
}
