/* @-moz-document (and @document): which of a user's sheet's blocks hold
 * for the page it's shown on (css.h, cmarkup_css_document_match()) --
 * url(), url-prefix(), domain() and regexp(), the functions Firefox's
 * userContent.css and Stylus's exported styles use. A regexp() is a
 * JavaScript one: what POSIX's extended syntax can say is translated
 * (\d \w \s, (?:...), lazy quantifiers), the rest -- lookarounds, \b,
 * backreferences -- leaves its block out. */
#define _GNU_SOURCE

#include "markup/css.h"
#include "markup/log.h"

#include <regex.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define ARG_MAX_LEN 2048

static int is_space(unsigned char ch) {
  return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f';
}

static int hex(unsigned char ch) {
  return ch >= '0' && ch <= '9'   ? ch - '0'
         : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10
         : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10
                                  : -1;
}

/* codepoint as UTF-8 at out[*out_len] (room kept for the NUL) */
static void put_cp(char *out, size_t cap, size_t *out_len, unsigned codepoint) {
  char bytes[4];
  int nbytes = codepoint < 0x80 ? (bytes[0] = (char)codepoint, 1)
               : codepoint < 0x800
                   ? (bytes[0] = (char)(0xc0 | codepoint >> 6),
                      bytes[1] = (char)(0x80 | (codepoint & 0x3f)), 2)
               : codepoint < 0x10000
                   ? (bytes[0] = (char)(0xe0 | codepoint >> 12),
                      bytes[1] = (char)(0x80 | ((codepoint >> 6) & 0x3f)),
                      bytes[2] = (char)(0x80 | (codepoint & 0x3f)), 3)
                   : (bytes[0] = (char)(0xf0 | codepoint >> 18),
                      bytes[1] = (char)(0x80 | ((codepoint >> 12) & 0x3f)),
                      bytes[2] = (char)(0x80 | ((codepoint >> 6) & 0x3f)),
                      bytes[3] = (char)(0x80 | (codepoint & 0x3f)), 4);

  for (int k = 0; k < nbytes && *out_len + 1 < cap; k++) {
    out[(*out_len)++] = bytes[k];
  }
}

/* the argument of a function at text[*i] (just past its '('): a string
 * (its CSS escapes undone) or what's written up to ')' (trimmed), into
 * out; *i past the ')'. 0, or -1 (unclosed, too long) */
static int argument(const char *text, size_t len, size_t *i, char *out,
                    size_t cap) {
  size_t at = *i;
  size_t out_len = 0;

  while (at < len && is_space((unsigned char)text[at])) {
    at++;
  }

  if (at < len && (text[at] == '"' || text[at] == '\'')) {
    char quote = text[at++];
    while (at < len && text[at] != quote) {
      unsigned char ch = (unsigned char)text[at++];
      if (ch == '\n') {
        return -1;
      }

      if (ch != '\\') {
        if (out_len + 1 >= cap) {
          return -1;
        }

        out[out_len++] = (char)ch;
        continue;
      }

      if (at >= len) {
        break;
      }

      if (text[at] == '\n') {
        at++;
        continue;
      }

      if (hex((unsigned char)text[at]) >= 0) {
        unsigned codepoint = 0;
        for (int ndigits = 0;
             ndigits < 6 && at < len && hex((unsigned char)text[at]) >= 0;
             ndigits++) {
          codepoint = codepoint * 16 + (unsigned)hex((unsigned char)text[at++]);
        }

        if (at < len && is_space((unsigned char)text[at])) {
          at++;
        }

        put_cp(out, cap, &out_len,
               codepoint && codepoint <= 0x10ffff ? codepoint : 0xfffd);
        continue;
      }

      if (out_len + 1 >= cap) {
        return -1;
      }

      out[out_len++] = text[at++];
    }

    if (at >= len) {
      return -1;
    }

    at++;
    while (at < len && is_space((unsigned char)text[at])) {
      at++;
    }
  }

  else {
    size_t begin = at;
    while (at < len && text[at] != ')') {
      at++;
    }

    size_t end = at;
    while (end > begin && is_space((unsigned char)text[end - 1])) {
      end--;
    }

    if (end - begin + 1 > cap) {
      return -1;
    }

    memcpy(out, text + begin, end - begin);
    out_len = end - begin;
  }

  if (at >= len || text[at] != ')') {
    return -1;
  }

  out[out_len] = '\0';
  *i = at + 1;
  return 0;
}

/* url's host (no userinfo, no port), its length; 0 none */
static size_t host_of(const char *url, const char **host) {
  const char *start = strstr(url, "://");
  if (!start) {
    return 0;
  }

  start += 3;
  size_t len = strcspn(start, "/?#");
  const char *at = memchr(start, '@', len);

  if (at) {
    len -= (size_t)(at + 1 - start);
    start = at + 1;
  }

  if (*start != '[') {
    const char *colon = memchr(start, ':', len);
    len = colon ? (size_t)(colon - start) : len;
  }

  *host = start;
  return len;
}

static int domain_match(const char *url, const char *domain) {
  const char *host;
  size_t host_len = host_of(url, &host);
  size_t domain_len = strlen(domain);

  if (!host_len || !domain_len) {
    return 0;
  }

  if (host_len == domain_len) {
    return !strncasecmp(host, domain, domain_len);
  }

  return host_len > domain_len && host[host_len - domain_len - 1] == '.' &&
         !strncasecmp(host + host_len - domain_len, domain, domain_len);
}

/* a JavaScript regexp as POSIX extended, whole-string anchored, into out:
 * 0, or -1 for what it can't say */
static int js_to_ere(const char *regexp, char *out, size_t cap) {
  size_t out_len = 0;
  int in_class = 0;
#define PUT(str)                                                               \
  do {                                                                         \
    size_t str_len = strlen(str);                                              \
    if (out_len + str_len + 3 >= cap) {                                        \
      return -1;                                                               \
    }                                                                          \
    memcpy(out + out_len, str, str_len);                                       \
    out_len += str_len;                                                        \
  } while (0)
  PUT("^(");
  for (size_t i = 0; regexp[i]; i++) {
    char ch = regexp[i];
    char one[2] = {ch, 0};

    if (ch == '\\') {
      char escaped = regexp[++i];
      if (!escaped) {
        return -1;
      }

      const char *class = escaped == 'd'   ? "0-9"
                          : escaped == 'w' ? "A-Za-z0-9_"
                          : escaped == 's' ? "[:space:]"
                                           : NULL;
      if (class && in_class) {
        PUT(class);
        continue;
      }

      if (escaped == 'd' || escaped == 'w' || escaped == 's' ||
          escaped == 'D' || escaped == 'W' || escaped == 'S') {
        PUT(escaped == 'd'   ? "[0-9]"
            : escaped == 'w' ? "[A-Za-z0-9_]"
            : escaped == 's' ? "[[:space:]]"
            : escaped == 'D' ? "[^0-9]"
            : escaped == 'W' ? "[^A-Za-z0-9_]"
                             : "[^[:space:]]");
        continue;
      }

      if (escaped == 't' || escaped == 'n' || escaped == 'r') {
        one[0] = escaped == 't' ? '\t' : escaped == 'n' ? '\n' : '\r';
        PUT(one);
        continue;
      }

      if ((escaped >= 'a' && escaped <= 'z') ||
          (escaped >= 'A' && escaped <= 'Z') ||
          (escaped >= '0' && escaped <= '9')) {
        return -1; /* \b, \B, \1, \u...: not said in POSIX */
      }

      one[0] = escaped;
      if (in_class) {
        if (escaped == ']' || escaped == '\\' || escaped == '^' ||
            escaped == '-') {
          return -1;
        }

        PUT(one);
      }

      else if (strchr(".[]()*+?{}|^$\\", escaped)) {
        PUT("\\");
        PUT(one);
      }

      else {
        PUT(one);
      }

      continue;
    }

    if (in_class) {
      in_class = ch != ']';
      PUT(one);
      continue;
    }

    if (ch == '[') {
      in_class = 1;
      PUT("[");

      if (regexp[i + 1] == '^') {
        PUT("^");
        i++;
      }

      if (regexp[i + 1] == ']') {
        return -1; /* JS's empty class */
      }

      continue;
    }

    if (ch == '(' && regexp[i + 1] == '?') {
      if (regexp[i + 2] != ':') {
        return -1; /* lookarounds, named groups */
      }

      PUT("(");
      i += 2;
      continue;
    }

    if (ch == '?' && i > 0 &&
        (regexp[i - 1] == '*' || regexp[i - 1] == '+' || regexp[i - 1] == '?' ||
         regexp[i - 1] == '}') &&
        (i < 2 || regexp[i - 2] != '\\')) {
      continue; /* lazy: the same whole-string match */
    }

    PUT(one);
  }

  if (in_class) {
    return -1;
  }

  PUT(")$");
#undef PUT
  out[out_len] = '\0';
  return 0;
}

static int regexp_match(const char *url, const char *regexp) {
  char posix[ARG_MAX_LEN * 3];
  regex_t compiled;

  if (js_to_ere(regexp, posix, sizeof posix) != 0 ||
      regcomp(&compiled, posix, REG_EXTENDED | REG_NOSUB) != 0) {
    cmarkup_logf(CMARKUP_LOG_INFO,
                 "css: @-moz-document regexp(\"%.200s\") "
                 "not understood: its block left out",
                 regexp);
    return 0;
  }

  int ok = regexec(&compiled, url, 0, NULL, 0) == 0;
  regfree(&compiled);
  return ok;
}

int cmarkup_css_document_match(const char *text, size_t len, const char *url) {
  if (!url) {
    return 0;
  }

  size_t i = 0;
  char arg[ARG_MAX_LEN];

  while (i < len) {
    while (i < len && (is_space((unsigned char)text[i]) || text[i] == ',')) {
      i++;
    }

    size_t begin = i;
    while (i < len && text[i] != '(' && !is_space((unsigned char)text[i]) &&
           text[i] != ',') {
      i++;
    }

    if (i >= len || text[i] != '(') {
      return 0; /* not a function: the whole condition is bad */
    }

    size_t func_len = i - begin;
    const char *func = text + begin;

    i++;
    if (argument(text, len, &i, arg, sizeof arg) != 0) {
      return 0;
    }
#define FN(name)                                                               \
  (func_len == strlen(name) && !strncasecmp(func, name, func_len))
    if ((FN("url") && !strcmp(url, arg)) ||
        (FN("url-prefix") && !strncmp(url, arg, strlen(arg))) ||
        (FN("domain") && domain_match(url, arg)) ||
        (FN("regexp") && regexp_match(url, arg))) {
      return 1;
    }
#undef FN
  }

  return 0;
}
