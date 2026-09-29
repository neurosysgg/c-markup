/* strncasecmp is POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/markup_internal.h"

#include "ctui.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Plain text (a mail's text/plain) into the model: every line kept as it
 * is (a hard break between lines), blank lines between paragraphs, lines
 * starting with '>' as quotes nested one level per '>' ("> > a" too), bare
 * URLs linked, and what follows a "-- " line (a signature) dimmed. */

typedef struct {
  CTUI_WM_MARKUP *m;
  MU_NODE *quote[MU_MAX_DEPTH]; /* the open quote per level; [0] the doc */
  int depth;                    /* levels open */
  MU_NODE *para;                /* the paragraph taking lines, or NULL */
  int role;                     /* its text's */
  int sig;                      /* past a "-- " line */
} T;

static void para_close(T *t) {
  if (t->para) {
    t->para->nsp = t->m->nspans - t->para->sp;
    t->para->open = 0;
    t->para = NULL;
  }
}

/* the quotes open made depth levels deep */
static void quote_to(T *t, int depth) {
  if (depth > MU_MAX_DEPTH - 2) {
    depth = MU_MAX_DEPTH - 2;
  }
  if (depth == t->depth) {
    return;
  }
  para_close(t);
  if (depth < t->depth) {
    t->depth = depth;
    return;
  }
  while (t->depth < depth) {
    MU_NODE *q = ctui_wm_markup_node(t->quote[t->depth], MU_QUOTE);
    if (q == NULL) {
      return;
    }
    q->level = t->depth + 1;
    t->quote[++t->depth] = q;
  }
}

/* a URL starting at s (a word's start): its length, 0 if there's none;
 * *www: it wants "https://" in front */
static size_t url_at(const char *s, size_t n, int *www) {
  static const char *const schemes[] = {"https://", "http://",
                                        "mailto:", "www."};
  size_t from = 0;
  *www = 0;
  for (size_t i = 0; i < sizeof schemes / sizeof *schemes; i++) {
    size_t k = strlen(schemes[i]);
    if (n > k && strncasecmp(s, schemes[i], k) == 0) {
      from = k;
      *www = i == 3;
      break;
    }
  }
  if (from == 0) {
    return 0;
  }
  size_t e = from;
  while (e < n && s[e] != ' ' && s[e] != '<' && s[e] != '>' && s[e] != '"' &&
         (unsigned char)s[e] >= 0x21 && s[e] != 0x7F) {
    e++;
  }
  /* what ends a sentence isn't the URL's; a ')' only if it opened one */
  while (e > from) {
    char c = s[e - 1];
    if (c == ')' && memchr(s, '(', e) != NULL) {
      break;
    }
    if (!strchr(".,;:!?)'*", c)) {
      break;
    }
    e--;
  }
  return e > from ? e : 0;
}

/* one line's text as spans: tabs as spaces, URLs as links */
static void line_text(T *t, const char *s, size_t n) {
  size_t i = 0, plain = 0;
  while (i < n) {
    int www;
    size_t u = 0;
    if (i == 0 || s[i - 1] == ' ' || s[i - 1] == '\t' || s[i - 1] == '(' ||
        s[i - 1] == '<' || s[i - 1] == '"') {
      u = url_at(s + i, n - i, &www);
    }
    if (u == 0) {
      i++;
      continue;
    }
    for (size_t k = plain; k < i; k++) {
      ctui_wm_markup_span(t->m, s[k] == '\t' ? " " : s + k, 1, t->role, 0, -1);
    }
    int link;
    if (www) {
      CTUI_WM_BUF b = {0};
      ctui_wm_buf_add(&b, "https://", 8);
      ctui_wm_buf_add(&b, s + i, u);
      link = b.s ? ctui_wm_markup_link(t->m, b.s, b.len) : -1;
      free(b.s);
    } else {
      link = ctui_wm_markup_link(t->m, s + i, u);
    }
    ctui_wm_markup_span(t->m, s + i, u,
                        link >= 0 ? CTUI_WM_MARKUP_LINK : t->role, 0, link);
    i += u;
    plain = i;
  }
  for (size_t k = plain; k < n; k++) {
    ctui_wm_markup_span(t->m, s[k] == '\t' ? " " : s + k, 1, t->role, 0, -1);
  }
}

static void line(T *t, const char *s, size_t n) {
  /* its quote depth: '>'s, a space between them allowed */
  int depth = 0;
  size_t i = 0;
  while (i < n && s[i] == '>') {
    depth++;
    i++;
    if (i + 1 < n && s[i] == ' ' && s[i + 1] == '>') {
      i++;
    }
  }
  if (depth && i < n && s[i] == ' ') {
    i++;
  }
  s += i;
  n -= i;
  while (n && (s[n - 1] == ' ' || s[n - 1] == '\t')) {
    n--;
  }
  if (depth == 0 && n == 2 && s[0] == '-' && s[1] == '-' && i == 0) {
    t->sig = 1; /* "-- " with its space trimmed */
  }
  quote_to(t, depth);
  if (n == 0) {
    para_close(t);
    return;
  }
  int role = depth    ? CTUI_WM_MARKUP_QUOTE1 + (depth - 1) % 3
             : t->sig ? CTUI_WM_MARKUP_DIM
                      : CTUI_WM_MARKUP_TEXT;
  if (t->para && role != t->role) {
    para_close(t);
  }
  if (t->para) {
    ctui_wm_markup_break(t->m);
  } else {
    t->para = ctui_wm_markup_node(t->quote[t->depth], MU_PARA);
    if (t->para == NULL) {
      return;
    }
    t->para->sp = ctui_wm_markup_leaf(t->m);
    t->role = role;
  }
  line_text(t, s, n);
}

CTUI_WM_MARKUP *ctui_wm_markup_text(const char *text, size_t len) {
  CTUI_WM_MARKUP *m = ctui_wm_markup_new();
  if (m == NULL) {
    return NULL;
  }
  T t = {.m = m};
  t.quote[0] = m->root;
  size_t i = 0;
  while (i < len) {
    const char *nl = memchr(text + i, '\n', len - i);
    size_t e = nl ? (size_t)(nl - text) : len;
    size_t n = e - i;
    if (n && text[i + n - 1] == '\r') {
      n--;
    }
    line(&t, text + i, n);
    i = e + 1;
  }
  para_close(&t);
  m->root->open = 0;
  ctui_logf(E_DBG,
            "[CTUI_WM:MARKUP] - text: %zu bytes, %d spans, %d links @ tick "
            "%d\n",
            len, m->nspans, m->nlinks, ctui_tick_advance());
  return m;
}
