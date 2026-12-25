/* strncasecmp is POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/log.h"
#include "markup/markup_internal.h"

#include "json/buf.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Plain text (a mail's text/plain) into the model: every line kept as it
 * is (a hard break between lines), blank lines between paragraphs, lines
 * starting with '>' as quotes nested one level per '>' ("> > a" too), bare
 * URLs linked, and what follows a "-- " line (a signature) dimmed. */

typedef struct {
  CMARKUP_MARKUP *m;
  MU_NODE *quote[MU_MAX_DEPTH]; /* the open quote per level; [0] the doc */
  int depth;                    /* levels open */
  MU_NODE *para;                /* the paragraph taking lines, or NULL */
  int role;                     /* its text's */
  int sig;                      /* past a "-- " line */
} T;

static void para_close(T *state) {
  if (state->para) {
    state->para->nsp = state->m->nspans - state->para->sp;
    state->para->open = 0;
    state->para = NULL;
  }
}

/* the quotes open made depth levels deep */
static void quote_to(T *state, int depth) {
  if (depth > MU_MAX_DEPTH - 2) {
    depth = MU_MAX_DEPTH - 2;
  }

  if (depth == state->depth) {
    return;
  }

  para_close(state);
  if (depth < state->depth) {
    state->depth = depth;
    return;
  }

  while (state->depth < depth) {
    MU_NODE *quote = cmarkup_node(state->quote[state->depth], MU_QUOTE);
    if (quote == NULL) {
      return;
    }

    quote->level = state->depth + 1;
    state->quote[++state->depth] = quote;
  }
}

/* a URL starting at text (a word's start): its length, 0 if there's none;
 * *www: it wants "https://" in front */
static size_t url_at(const char *text, size_t len, int *www) {
  static const char *const schemes[] = {"https://", "http://",
                                        "mailto:", "www."};
  size_t from = 0;

  *www = 0;
  for (size_t i = 0; i < sizeof schemes / sizeof *schemes; i++) {
    size_t scheme_len = strlen(schemes[i]);
    if (len > scheme_len && strncasecmp(text, schemes[i], scheme_len) == 0) {
      from = scheme_len;
      *www = i == 3;
      break;
    }
  }

  if (from == 0) {
    return 0;
  }

  size_t end = from;
  while (end < len && text[end] != ' ' && text[end] != '<' &&
         text[end] != '>' && text[end] != '"' &&
         (unsigned char)text[end] >= 0x21 && text[end] != 0x7F) {
    end++;
  }

  /* what ends a sentence isn't the URL's; a ')' only if it opened one */
  while (end > from) {
    char ch = text[end - 1];
    if (ch == ')' && memchr(text, '(', end) != NULL) {
      break;
    }

    if (!strchr(".,;:!?)'*", ch)) {
      break;
    }

    end--;
  }

  return end > from ? end : 0;
}

/* one line's text as spans: tabs as spaces, URLs as links */
static void line_text(T *state, const char *text, size_t len) {
  size_t i = 0;
  size_t plain = 0;

  while (i < len) {
    int www;
    size_t url_len = 0;

    if (i == 0 || text[i - 1] == ' ' || text[i - 1] == '\t' ||
        text[i - 1] == '(' || text[i - 1] == '<' || text[i - 1] == '"') {
      url_len = url_at(text + i, len - i, &www);
    }

    if (url_len == 0) {
      i++;
      continue;
    }

    for (size_t k = plain; k < i; k++) {
      cmarkup_span(state->m, text[k] == '\t' ? " " : text + k, 1, state->role,
                   0, -1);
    }

    int link;
    if (www) {
      CTUI_BUF buf = {0};
      ctui_buf_add(&buf, "https://", 8);
      ctui_buf_add(&buf, text + i, url_len);
      link = buf.s ? cmarkup_link(state->m, buf.s, buf.len) : -1;
      free(buf.s);
    }

    else {
      link = cmarkup_link(state->m, text + i, url_len);
    }

    cmarkup_span(state->m, text + i, url_len,
                 link >= 0 ? CMARKUP_LINK : state->role, 0, link);
    i += url_len;
    plain = i;
  }

  for (size_t k = plain; k < len; k++) {
    cmarkup_span(state->m, text[k] == '\t' ? " " : text + k, 1, state->role, 0,
                 -1);
  }
}

static void line(T *state, const char *text, size_t len) {
  /* its quote depth: '>'s, a space between them allowed */
  int depth = 0;
  size_t i = 0;

  while (i < len && text[i] == '>') {
    depth++;
    i++;

    if (i + 1 < len && text[i] == ' ' && text[i + 1] == '>') {
      i++;
    }
  }

  if (depth && i < len && text[i] == ' ') {
    i++;
  }

  text += i;
  len -= i;

  while (len && (text[len - 1] == ' ' || text[len - 1] == '\t')) {
    len--;
  }

  if (depth == 0 && len == 2 && text[0] == '-' && text[1] == '-' && i == 0) {
    state->sig = 1; /* "-- " with its space trimmed */
  }

  quote_to(state, depth);
  if (len == 0) {
    para_close(state);
    return;
  }

  int role = depth        ? CMARKUP_QUOTE1 + (depth - 1) % 3
             : state->sig ? CMARKUP_DIM
                          : CMARKUP_TEXT;
  if (state->para && role != state->role) {
    para_close(state);
  }

  if (state->para) {
    cmarkup_break(state->m);
  }

  else {
    state->para = cmarkup_node(state->quote[state->depth], MU_PARA);
    if (state->para == NULL) {
      return;
    }

    state->para->sp = cmarkup_leaf(state->m);
    state->role = role;
  }

  line_text(state, text, len);
}

CMARKUP_MARKUP *cmarkup_text(const char *text, size_t len) {
  CMARKUP_MARKUP *markup = cmarkup_new();
  if (markup == NULL) {
    return NULL;
  }

  T state = {.m = markup};
  state.quote[0] = markup->root;
  size_t i = 0;

  while (i < len) {
    const char *nl = memchr(text + i, '\n', len - i);
    size_t line_end = nl ? (size_t)(nl - text) : len;
    size_t line_len = line_end - i;

    if (line_len && text[i + line_len - 1] == '\r') {
      line_len--;
    }

    line(&state, text + i, line_len);
    i = line_end + 1;
  }

  para_close(&state);
  markup->root->open = 0;
  cmarkup_logf(CMARKUP_LOG_DEBUG, "text: %zu bytes, %d spans, %d links", len,
               markup->nspans, markup->nlinks);

  return markup;
}
