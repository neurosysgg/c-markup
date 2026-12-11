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

static int is_space(unsigned char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static int hex(unsigned char c) {
  return c >= '0' && c <= '9'   ? c - '0'
         : c >= 'a' && c <= 'f' ? c - 'a' + 10
         : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                : -1;
}

/* cp as UTF-8 at out[*o] (room kept for the NUL) */
static void put_cp(char *out, size_t cap, size_t *o, unsigned cp) {
  char b[4];
  int n = cp < 0x80      ? (b[0] = (char)cp, 1)
          : cp < 0x800   ? (b[0] = (char)(0xc0 | cp >> 6),
                            b[1] = (char)(0x80 | (cp & 0x3f)), 2)
          : cp < 0x10000 ? (b[0] = (char)(0xe0 | cp >> 12),
                            b[1] = (char)(0x80 | ((cp >> 6) & 0x3f)),
                            b[2] = (char)(0x80 | (cp & 0x3f)), 3)
                         : (b[0] = (char)(0xf0 | cp >> 18),
                            b[1] = (char)(0x80 | ((cp >> 12) & 0x3f)),
                            b[2] = (char)(0x80 | ((cp >> 6) & 0x3f)),
                            b[3] = (char)(0x80 | (cp & 0x3f)), 4);
  for (int k = 0; k < n && *o + 1 < cap; k++) {
    out[(*o)++] = b[k];
  }
}

/* the argument of a function at s[*i] (just past its '('): a string
 * (its CSS escapes undone) or what's written up to ')' (trimmed), into
 * out; *i past the ')'. 0, or -1 (unclosed, too long) */
static int argument(const char *s, size_t n, size_t *i, char *out, size_t cap) {
  size_t k = *i, o = 0;
  while (k < n && is_space((unsigned char)s[k])) {
    k++;
  }
  if (k < n && (s[k] == '"' || s[k] == '\'')) {
    char q = s[k++];
    while (k < n && s[k] != q) {
      unsigned char c = (unsigned char)s[k++];
      if (c == '\n') {
        return -1;
      }
      if (c != '\\') {
        if (o + 1 >= cap) {
          return -1;
        }
        out[o++] = (char)c;
        continue;
      }
      if (k >= n) {
        break;
      }
      if (s[k] == '\n') {
        k++;
        continue;
      }
      if (hex((unsigned char)s[k]) >= 0) {
        unsigned cp = 0;
        for (int d = 0; d < 6 && k < n && hex((unsigned char)s[k]) >= 0; d++) {
          cp = cp * 16 + (unsigned)hex((unsigned char)s[k++]);
        }
        if (k < n && is_space((unsigned char)s[k])) {
          k++;
        }
        put_cp(out, cap, &o, cp && cp <= 0x10ffff ? cp : 0xfffd);
        continue;
      }
      if (o + 1 >= cap) {
        return -1;
      }
      out[o++] = s[k++];
    }
    if (k >= n) {
      return -1;
    }
    k++;
    while (k < n && is_space((unsigned char)s[k])) {
      k++;
    }
  } else {
    size_t a = k;
    while (k < n && s[k] != ')') {
      k++;
    }
    size_t b = k;
    while (b > a && is_space((unsigned char)s[b - 1])) {
      b--;
    }
    if (b - a + 1 > cap) {
      return -1;
    }
    memcpy(out, s + a, b - a);
    o = b - a;
  }
  if (k >= n || s[k] != ')') {
    return -1;
  }
  out[o] = '\0';
  *i = k + 1;
  return 0;
}

/* url's host (no userinfo, no port), its length; 0 none */
static size_t host_of(const char *url, const char **h) {
  const char *p = strstr(url, "://");
  if (!p) {
    return 0;
  }
  p += 3;
  size_t n = strcspn(p, "/?#");
  const char *at = memchr(p, '@', n);
  if (at) {
    n -= (size_t)(at + 1 - p);
    p = at + 1;
  }
  if (*p != '[') {
    const char *colon = memchr(p, ':', n);
    n = colon ? (size_t)(colon - p) : n;
  }
  *h = p;
  return n;
}

static int domain_match(const char *url, const char *d) {
  const char *h;
  size_t hn = host_of(url, &h), dn = strlen(d);
  if (!hn || !dn) {
    return 0;
  }
  if (hn == dn) {
    return !strncasecmp(h, d, dn);
  }
  return hn > dn && h[hn - dn - 1] == '.' && !strncasecmp(h + hn - dn, d, dn);
}

/* a JavaScript regexp as POSIX extended, whole-string anchored, into out:
 * 0, or -1 for what it can't say */
static int js_to_ere(const char *re, char *out, size_t cap) {
  size_t o = 0;
  int in_class = 0;
#define PUT(str)                                                               \
  do {                                                                         \
    size_t l_ = strlen(str);                                                   \
    if (o + l_ + 3 >= cap) {                                                   \
      return -1;                                                               \
    }                                                                          \
    memcpy(out + o, str, l_);                                                  \
    o += l_;                                                                   \
  } while (0)
  PUT("^(");
  for (size_t i = 0; re[i]; i++) {
    char c = re[i], one[2] = {c, 0};
    if (c == '\\') {
      char e = re[++i];
      if (!e) {
        return -1;
      }
      const char *cls = e == 'd'   ? "0-9"
                        : e == 'w' ? "A-Za-z0-9_"
                        : e == 's' ? "[:space:]"
                                   : NULL;
      if (cls && in_class) {
        PUT(cls);
        continue;
      }
      if (e == 'd' || e == 'w' || e == 's' || e == 'D' || e == 'W' ||
          e == 'S') {
        PUT(e == 'd'   ? "[0-9]"
            : e == 'w' ? "[A-Za-z0-9_]"
            : e == 's' ? "[[:space:]]"
            : e == 'D' ? "[^0-9]"
            : e == 'W' ? "[^A-Za-z0-9_]"
                       : "[^[:space:]]");
        continue;
      }
      if (e == 't' || e == 'n' || e == 'r') {
        one[0] = e == 't' ? '\t' : e == 'n' ? '\n' : '\r';
        PUT(one);
        continue;
      }
      if ((e >= 'a' && e <= 'z') || (e >= 'A' && e <= 'Z') ||
          (e >= '0' && e <= '9')) {
        return -1; /* \b, \B, \1, \u...: not said in POSIX */
      }
      one[0] = e;
      if (in_class) {
        if (e == ']' || e == '\\' || e == '^' || e == '-') {
          return -1;
        }
        PUT(one);
      } else if (strchr(".[]()*+?{}|^$\\", e)) {
        PUT("\\");
        PUT(one);
      } else {
        PUT(one);
      }
      continue;
    }
    if (in_class) {
      in_class = c != ']';
      PUT(one);
      continue;
    }
    if (c == '[') {
      in_class = 1;
      PUT("[");
      if (re[i + 1] == '^') {
        PUT("^");
        i++;
      }
      if (re[i + 1] == ']') {
        return -1; /* JS's empty class */
      }
      continue;
    }
    if (c == '(' && re[i + 1] == '?') {
      if (re[i + 2] != ':') {
        return -1; /* lookarounds, named groups */
      }
      PUT("(");
      i += 2;
      continue;
    }
    if (c == '?' && i > 0 &&
        (re[i - 1] == '*' || re[i - 1] == '+' || re[i - 1] == '?' ||
         re[i - 1] == '}') &&
        (i < 2 || re[i - 2] != '\\')) {
      continue; /* lazy: the same whole-string match */
    }
    PUT(one);
  }
  if (in_class) {
    return -1;
  }
  PUT(")$");
#undef PUT
  out[o] = '\0';
  return 0;
}

static int regexp_match(const char *url, const char *re) {
  char ere[ARG_MAX_LEN * 3];
  regex_t rx;
  if (js_to_ere(re, ere, sizeof ere) != 0 ||
      regcomp(&rx, ere, REG_EXTENDED | REG_NOSUB) != 0) {
    cmarkup_logf(CMARKUP_LOG_INFO,
                 "css: @-moz-document regexp(\"%.200s\") "
                 "not understood: its block left out",
                 re);
    return 0;
  }
  int ok = regexec(&rx, url, 0, NULL, 0) == 0;
  regfree(&rx);
  return ok;
}

int cmarkup_css_document_match(const char *s, size_t n, const char *url) {
  if (!url) {
    return 0;
  }
  size_t i = 0;
  char arg[ARG_MAX_LEN];
  while (i < n) {
    while (i < n && (is_space((unsigned char)s[i]) || s[i] == ',')) {
      i++;
    }
    size_t a = i;
    while (i < n && s[i] != '(' && !is_space((unsigned char)s[i]) &&
           s[i] != ',') {
      i++;
    }
    if (i >= n || s[i] != '(') {
      return 0; /* not a function: the whole condition is bad */
    }
    size_t fn = i - a;
    const char *f = s + a;
    i++;
    if (argument(s, n, &i, arg, sizeof arg) != 0) {
      return 0;
    }
#define FN(name) (fn == strlen(name) && !strncasecmp(f, name, fn))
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
