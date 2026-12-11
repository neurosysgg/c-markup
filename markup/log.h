#ifndef CMARKUP_LOG_H
#define CMARKUP_LOG_H

/* What c-markup has to say (a page parsed, a rule left out), handed to one
 * process-wide hook: a host points it at its own log. With none set (the
 * default) the library says nothing and formats nothing. Set it before
 * the first parse; it's read from whichever thread parses. */

typedef enum {
  CMARKUP_LOG_DEBUG, /* one line per parse, cascade or layout: its sizes */
  CMARKUP_LOG_INFO,  /* something on a page left out, not understood */
} CMARKUP_LOG_LEVEL;

/* line: one line, without its newline */
typedef void (*CMARKUP_LOG_FN)(CMARKUP_LOG_LEVEL level, const char *line,
                               void *ud);

/* fn (NULL: none) gets every line from now on */
void cmarkup_log_set(CMARKUP_LOG_FN fn, void *ud);

void cmarkup_logf(CMARKUP_LOG_LEVEL level, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

#endif
