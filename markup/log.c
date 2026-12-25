#include "markup/log.h"

#include <stdarg.h>
#include <stdio.h>

static CMARKUP_LOG_FN g_fn;
static void *g_ud;

void cmarkup_log_set(CMARKUP_LOG_FN fn, void *ud) {
  g_fn = fn;
  g_ud = fn ? ud : NULL;
}

void cmarkup_logf(CMARKUP_LOG_LEVEL level, const char *fmt, ...) {
  if (!g_fn) {
    return;
  }

  char line[1024];
  va_list ap;

  va_start(ap, fmt);
  vsnprintf(line, sizeof line, fmt, ap);
  va_end(ap);
  g_fn(level, line, g_ud);
}
