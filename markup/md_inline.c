/* strdup, strndup, strncasecmp are POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/markup_internal.h"

#include "ctui.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Markdown's inline phase: a leaf's text into pieces (text, and runs of
 * * _ ~ that may become emphasis), links and images resolved as they're
 * met (their text parsed the same way, one level down), then CommonMark's
 * "process emphasis" pairs the runs, and the pieces become spans. Inline
 * HTML goes through markup.c's tag reader: its style tags hold for the
 * rest of the leaf until closed. */

#define MU_MAX_NEST 8

typedef struct {
  const char *s; /* in the source, or NULL: the text is in small */
  size_t n;
  char small[8];
  uint8_t role, attr, brk;
  int16_t link;
  int16_t img; /* the picture it stands for (the model's images), -1 none */
  /* a delimiter run */
  char dch;
  int dcount, dorig;
  uint8_t can_open, can_close;
} PIECE;

typedef struct {
  PIECE *p;
  int n, cap;
} PIECES;

typedef struct {
  CTUI_WM_MARKUP *m;
  int html_count[6]; /* open b/i/u/s/small/code tags, by kind */
  int html_link;
} CTX;

static PIECE *piece(PIECES *ps) {
  if (ps->n == ps->cap) {
    int cap = ps->cap ? ps->cap * 2 : 32;
    PIECE *p = realloc(ps->p, (size_t)cap * sizeof *p);
    if (p == NULL) {
      return NULL;
    }
    ps->p = p;
    ps->cap = cap;
  }
  PIECE *p = &ps->p[ps->n++];
  memset(p, 0, sizeof *p);
  p->link = -1;
  p->img = -1;
  return p;
}

static const int html_bits[] = {CTUI_ATTR_BOLD, CTUI_ATTR_ITALIC,
                                CTUI_ATTR_UNDERLINE, CTUI_ATTR_STRIKE,
                                CTUI_ATTR_DIM};

static int html_attr(const CTX *c) {
  int a = 0;
  for (int i = 0; i < 5; i++) {
    if (c->html_count[i] > 0) {
      a |= html_bits[i];
    }
  }
  return a;
}

static void text(CTX *c, PIECES *ps, const char *s, size_t n, int role,
                 int attr, int link) {
  if (n == 0) {
    return;
  }
  PIECE *p = piece(ps);
  if (p) {
    p->s = s;
    p->n = n;
    p->role = (uint8_t)(c->html_count[5] > 0 ? CTUI_WM_MARKUP_CODE : role);
    p->attr = (uint8_t)(attr | html_attr(c));
    p->link = (int16_t)(link >= 0 ? link : c->html_link);
  }
}

static void gen(CTX *c, PIECES *ps, const char *s, int role, int attr,
                int link) {
  PIECE *p = piece(ps);
  if (p) {
    p->n = strlen(s) < sizeof p->small ? strlen(s) : sizeof p->small - 1;
    memcpy(p->small, s, p->n);
    p->role = (uint8_t)(c->html_count[5] > 0 ? CTUI_WM_MARKUP_CODE : role);
    p->attr = (uint8_t)(attr | html_attr(c));
    p->link = (int16_t)(link >= 0 ? link : c->html_link);
  }
}

static int is_space(char c) { return c == ' ' || c == '\n' || c == '\0'; }

/* the pieces from `from` on stand for picture img (-1: none made) */
static void pictured(PIECES *ps, int from, int img) {
  for (int i = from; img >= 0 && i < ps->n; i++) {
    ps->p[i].img = (int16_t)img;
  }
}
static int is_punct(char c) { return ispunct((unsigned char)c); }

/* the text piece before a line break loses its trailing spaces */
static void trim_last(PIECES *ps) {
  if (ps->n && ps->p[ps->n - 1].s && !ps->p[ps->n - 1].dch) {
    PIECE *l = &ps->p[ps->n - 1];
    while (l->n > 0 && l->s[l->n - 1] == ' ') {
      l->n--;
    }
  }
}

static void hard_break(PIECES *ps) {
  trim_last(ps);
  PIECE *p = piece(ps);
  if (p) {
    p->brk = 1;
  }
}

static void parse(CTX *c, PIECES *ps, const char *s, size_t n, int role,
                  int attr, int link, int nest);

/* the matching ']' of the '[' at s[0], or 0 */
static size_t bracket_end(const char *s, size_t n) {
  int depth = 0;
  for (size_t i = 0; i < n; i++) {
    if (s[i] == '\\' && i + 1 < n) {
      i++;
    } else if (s[i] == '[') {
      depth++;
    } else if (s[i] == ']' && --depth == 0) {
      return i;
    }
  }
  return 0;
}

/* "(dest 'title')" at s: its length, the destination in *u / *ul, the
 * title in *ti / *tl (0 long: none); 0 if it isn't one */
static size_t inline_dest(const char *s, size_t n, const char **u, size_t *ul,
                          const char **ti, size_t *tl) {
  *tl = 0;
  size_t i = 1;
  while (i < n && (s[i] == ' ' || s[i] == '\n')) {
    i++;
  }
  if (i < n && s[i] == '<') {
    *u = s + ++i;
    while (i < n && s[i] != '>' && s[i] != '\n') {
      i++;
    }
    if (i >= n || s[i] != '>') {
      return 0;
    }
    *ul = (size_t)(s + i - *u);
    i++;
  } else {
    *u = s + i;
    int depth = 0;
    while (i < n && !is_space(s[i]) && (s[i] != ')' || depth > 0)) {
      depth += s[i] == '(';
      depth -= s[i] == ')';
      i += s[i] == '\\' && i + 1 < n ? 2 : 1;
    }
    *ul = (size_t)(s + i - *u);
  }
  while (i < n && (s[i] == ' ' || s[i] == '\n')) {
    i++;
  }
  if (i < n && (s[i] == '"' || s[i] == '\'' || s[i] == '(')) {
    char close = s[i] == '(' ? ')' : s[i];
    *ti = s + i + 1;
    for (i++; i < n && s[i] != close; i++) {
      i += s[i] == '\\' && i + 1 < n;
    }
    if (i >= n) {
      return 0;
    }
    *tl = (size_t)(s + i - *ti);
    i++;
    while (i < n && (s[i] == ' ' || s[i] == '\n')) {
      i++;
    }
  }
  return i < n && s[i] == ')' ? i + 1 : 0;
}

/* the pieces of sub (a link's text, an image's alt) added to ps as they
 * are: their emphasis already paired */
static void process(PIECES *ps);
static void splice(PIECES *ps, PIECES *sub) {
  process(sub);
  for (int i = 0; i < sub->n; i++) {
    PIECE *p = piece(ps);
    if (p == NULL) {
      break;
    }
    *p = sub->p[i];
    if (p->dch) {
      /* what's left of an unpaired run is text now */
      int k = p->dcount < (int)sizeof p->small ? p->dcount
                                               : (int)sizeof p->small - 1;
      memset(p->small, p->dch, (size_t)k);
      p->s = NULL;
      p->n = (size_t)k;
      p->dch = 0;
    }
  }
  free(sub->p);
}

/* a link or image at s ("[" or "!["): its length, 0 if it isn't one */
static size_t link_at(CTX *c, PIECES *ps, const char *s, size_t n, int role,
                      int attr, int link, int nest) {
  int img = s[0] == '!';
  const char *t = s + img;
  size_t tn = n - (size_t)img;
  size_t close = bracket_end(t, tn);
  if (close == 0 || nest >= MU_MAX_NEST || (link >= 0 && !img)) {
    return 0;
  }
  const char *label = t + 1;
  size_t label_n = close - 1;
  size_t after = close + 1, used = 0;
  const char *u = NULL, *ti = NULL;
  size_t ul = 0, tl = 0;
  char *owned = NULL;
  if (after < tn && t[after] == '(' &&
      (used = inline_dest(t + after, tn - after, &u, &ul, &ti, &tl)) > 0) {
    after += used;
  } else {
    const char *ref = NULL;
    if (after + 1 < tn && t[after] == '[') {
      size_t rc = bracket_end(t + after, tn - after);
      if (rc > 1) {
        ref = ctui_wm_markup_ref(c->m, t + after + 1, rc - 1);
        after = ref ? after + rc + 1 : after;
      } else if (rc == 1) {
        ref = ctui_wm_markup_ref(c->m, label, label_n);
        after = ref ? after + 2 : after;
      }
    } else if (label_n > 0) {
      ref = ctui_wm_markup_ref(c->m, label, label_n);
    }
    if (ref == NULL) {
      return 0;
    }
    u = owned = strdup(ref);
    ul = owned ? strlen(owned) : 0;
    if (owned == NULL) {
      return 0;
    }
  }
  PIECES sub = {0};
  if (img) {
    /* an image: its alt text, dimmed, in brackets (inside a link: the
     * link's colour and target) */
    int r = link >= 0 ? role : CTUI_WM_MARKUP_DIM;
    gen(c, &sub, "[", r, attr, link);
    if (label_n) {
      parse(c, &sub, label, label_n, r, attr, link, nest + 1);
    } else {
      gen(c, &sub, "image", r, attr, link);
    }
    gen(c, &sub, "]", r, attr, link);
    /* the picture where frames are drawn */
    pictured(&sub, 0, ul ? ctui_wm_markup_image(c->m, u, ul) : -1);
  } else {
    int l = ctui_wm_markup_link(c->m, u, ul);
    if (l >= 0 && tl) {
      ctui_wm_markup_link_title(c->m, l, ti, tl);
    }
    parse(c, &sub, label, label_n, CTUI_WM_MARKUP_LINK, attr, l, nest + 1);
  }
  free(owned);
  splice(ps, &sub);
  return (size_t)img + after;
}

/* an autolink "<scheme:...>" or "<a@b.c>" at s: its length, or 0 */
static size_t autolink(CTX *c, PIECES *ps, const char *s, size_t n, int attr) {
  size_t i = 1;
  while (i < n && (isalnum((unsigned char)s[i]) || s[i] == '+' || s[i] == '.' ||
                   s[i] == '-')) {
    i++;
  }
  int scheme =
      i >= 3 && i <= 33 && i < n && s[i] == ':' && isalpha((unsigned char)s[1]);
  int at = 0;
  size_t e = 1;
  while (e < n && s[e] != '>' && s[e] != '<' && !is_space(s[e])) {
    at += s[e] == '@';
    e++;
  }
  if (e >= n || s[e] != '>' || e == 1 || !(scheme || at == 1)) {
    return 0;
  }
  CTUI_WM_BUF url = {0};
  if (!scheme) {
    ctui_wm_buf_add(&url, "mailto:", 7);
  }
  ctui_wm_buf_add(&url, s + 1, e - 1);
  int l = url.s ? ctui_wm_markup_link(c->m, url.s, url.len) : -1;
  free(url.s);
  text(c, ps, s + 1, e - 1, CTUI_WM_MARKUP_LINK, attr, l);
  return e + 1;
}

/* GitHub's bare "https://..." / "www...." at a word's start: its length */
static size_t bare_url(CTX *c, PIECES *ps, const char *s, size_t n, int attr) {
  size_t skip = 0;
  if (n > 8 && strncmp(s, "https://", 8) == 0) {
    skip = 8;
  } else if (n > 7 && strncmp(s, "http://", 7) == 0) {
    skip = 7;
  } else if (n > 4 && strncmp(s, "www.", 4) == 0) {
    skip = 4;
  } else {
    return 0;
  }
  size_t e = skip;
  int parens = 0;
  while (e < n && !is_space(s[e]) && s[e] != '<') {
    parens += s[e] == '(';
    parens -= s[e] == ')';
    e++;
  }
  while (e > skip &&
         (strchr("?!.,:*_~'\"", s[e - 1]) || (s[e - 1] == ')' && parens < 0))) {
    parens += s[e - 1] == ')';
    e--;
  }
  if (e == skip || memchr(s + skip, '.', e - skip) == NULL) {
    return 0;
  }
  CTUI_WM_BUF url = {0};
  if (skip == 4) {
    ctui_wm_buf_add(&url, "http://", 7);
  }
  ctui_wm_buf_add(&url, s, e);
  int l = url.s ? ctui_wm_markup_link(c->m, url.s, url.len) : -1;
  free(url.s);
  text(c, ps, s, e, CTUI_WM_MARKUP_LINK, attr, l);
  return e;
}

/* an inline HTML tag at s: its length, or 0 */
static size_t html_tag(CTX *c, PIECES *ps, const char *s, size_t n, int role,
                       int attr, int link) {
  MU_TAG t;
  size_t len = ctui_wm_markup_tag(s, n, &t);
  if (len == 0) {
    return 0;
  }
  if (strcmp(t.name, "br") == 0) {
    hard_break(ps);
  } else if (strcmp(t.name, "img") == 0 && !t.close) {
    int r = link >= 0 || c->html_link >= 0 ? role : CTUI_WM_MARKUP_DIM;
    int from = ps->n;
    gen(c, ps, "[", r, attr, link);
    if (t.alt_len) {
      text(c, ps, t.alt, t.alt_len, r, attr, link);
    } else {
      gen(c, ps, "image", r, attr, link);
    }
    gen(c, ps, "]", r, attr, link);
    int img = t.src_len ? ctui_wm_markup_image(c->m, t.src, t.src_len) : -1;
    if (img >= 0) {
      CTUI_WM_MARKUP_IMAGE *im = &c->m->images[img];
      int pct = 0;
      im->w = ctui_wm_markup_px_attr(t.width, t.width_len, &im->pct);
      im->h = ctui_wm_markup_px_attr(t.height, t.height_len, &pct);
      im->h = pct ? 0 : im->h;
    }
    pictured(ps, from, img);
  } else if (strcmp(t.name, "a") == 0) {
    c->html_link = !t.close && t.href && link < 0
                       ? ctui_wm_markup_link(c->m, t.href, t.href_len)
                       : -1;
    if (c->html_link >= 0 && t.title_len) {
      ctui_wm_markup_link_title(c->m, c->html_link, t.title, t.title_len);
    }
  } else {
    int r = -1;
    int a = ctui_wm_markup_tag_style(t.name, &r);
    int kind = r >= 0 ? 5 : -1;
    for (int i = 0; i < 5 && kind < 0; i++) {
      if (a == html_bits[i]) {
        kind = i;
      }
    }
    if (kind >= 0) {
      c->html_count[kind] +=
          t.close ? (c->html_count[kind] > 0 ? -1 : 0) : !t.self;
    }
  }
  return len;
}

static void parse(CTX *c, PIECES *ps, const char *s, size_t n, int role,
                  int attr, int link, int nest) {
  size_t i = 0;
  while (i < n) {
    char ch = s[i];
    if (ch == '\\' && i + 1 < n && is_punct(s[i + 1])) {
      text(c, ps, s + i + 1, 1, role, attr, link);
      i += 2;
    } else if (ch == '\\' && i + 1 < n && s[i + 1] == '\n') {
      hard_break(ps);
      i += 2;
    } else if (ch == '`') {
      size_t k = 0;
      while (i + k < n && s[i + k] == '`') {
        k++;
      }
      size_t j = i + k, end = 0;
      while (j < n && !end) {
        if (s[j] == '`') {
          size_t r = 0;
          while (j + r < n && s[j + r] == '`') {
            r++;
          }
          end = r == k ? j : 0;
          j += r;
        } else {
          j++;
        }
      }
      if (!end) {
        text(c, ps, s + i, k, role, attr, link);
        i += k;
        continue;
      }
      const char *a = s + i + k;
      size_t len = end - (i + k);
      int all_space = 1;
      for (size_t q = 0; q < len; q++) {
        all_space &= a[q] == ' ' || a[q] == '\n';
      }
      if (len >= 2 && !all_space && (a[0] == ' ' || a[0] == '\n') &&
          (a[len - 1] == ' ' || a[len - 1] == '\n')) {
        a++;
        len -= 2;
      }
      /* line breaks inside a code span are spaces */
      while (len > 0) {
        const char *nl = memchr(a, '\n', len);
        size_t seg = nl ? (size_t)(nl - a) : len;
        text(c, ps, a, seg, CTUI_WM_MARKUP_CODE, attr, link);
        if (nl) {
          gen(c, ps, " ", CTUI_WM_MARKUP_CODE, attr, link);
          seg++;
        }
        a += seg;
        len -= seg;
      }
      i = end + k;
    } else if (ch == '*' || ch == '_' || ch == '~') {
      size_t k = 0;
      while (i + k < n && s[i + k] == ch) {
        k++;
      }
      char before = i > 0 ? s[i - 1] : ' ';
      char after = i + k < n ? s[i + k] : ' ';
      int left = !is_space(after) &&
                 (!is_punct(after) || is_space(before) || is_punct(before));
      int right = !is_space(before) &&
                  (!is_punct(before) || is_space(after) || is_punct(after));
      PIECE *p = (ch == '~' && k > 2) ? NULL : piece(ps);
      if (p == NULL) {
        text(c, ps, s + i, k, role, attr, link);
      } else {
        p->s = s + i;
        p->n = k;
        p->dch = ch;
        p->dcount = p->dorig = (int)k;
        p->role = (uint8_t)role;
        p->attr = (uint8_t)(attr | html_attr(c));
        p->link = (int16_t)(link >= 0 ? link : c->html_link);
        if (ch == '_') {
          p->can_open = left && (!right || is_punct(before));
          p->can_close = right && (!left || is_punct(after));
        } else {
          p->can_open = (uint8_t)left;
          p->can_close = (uint8_t)right;
        }
      }
      i += k;
    } else if (ch == '[' || (ch == '!' && i + 1 < n && s[i + 1] == '[')) {
      size_t len = link_at(c, ps, s + i, n - i, role, attr, link, nest);
      if (len == 0) {
        len = ch == '!' ? 2 : 1;
        text(c, ps, s + i, len, role, attr, link);
      }
      i += len;
    } else if (ch == '<') {
      size_t len = autolink(c, ps, s + i, n - i, attr);
      if (len == 0) {
        len = html_tag(c, ps, s + i, n - i, role, attr, link);
      }
      if (len == 0) {
        text(c, ps, s + i, 1, role, attr, link);
        len = 1;
      }
      i += len;
    } else if (ch == '&') {
      char ent[8];
      size_t len = ctui_wm_markup_entity(s + i, n - i, ent);
      if (len) {
        gen(c, ps, ent, role, attr, link);
      } else {
        text(c, ps, s + i, 1, role, attr, link);
        len = 1;
      }
      i += len;
    } else if (ch == '\n') {
      size_t sp = 0;
      while (sp < i && s[i - 1 - sp] == ' ') {
        sp++;
      }
      if (sp >= 2) {
        hard_break(ps);
      } else {
        trim_last(ps);
        gen(c, ps, " ", role, attr, link);
      }
      i++;
      while (i < n && s[i] == ' ') {
        i++;
      }
    } else {
      size_t len = 0;
      if ((ch == 'h' || ch == 'w') && link < 0 && c->html_link < 0 &&
          (i == 0 || is_space(s[i - 1]) || strchr("(*_~", s[i - 1]))) {
        len = bare_url(c, ps, s + i, n - i, attr);
      }
      if (len == 0) {
        len = 1;
        while (i + len < n && !strchr("\\`*_~[!<&\nhw", s[i + len])) {
          len++;
        }
        text(c, ps, s + i, len, role, attr, link);
      }
      i += len;
    }
  }
}

/* CommonMark's "process emphasis": each closer, left to right, pairs
 * with the nearest opener of its character (the rule of three aside);
 * what lies between gets the attribute, the runs lose what they used */
static void process(PIECES *ps) {
  /* openers_bottom, by character, closer length mod 3 and can_open */
  int bottom[3][3][2];
  for (int a = 0; a < 3; a++) {
    for (int b = 0; b < 3; b++) {
      bottom[a][b][0] = bottom[a][b][1] = -1;
    }
  }
  for (int ci = 0; ci < ps->n; ci++) {
    PIECE *cl = &ps->p[ci];
    if (!cl->dch || !cl->can_close || cl->dcount == 0) {
      continue;
    }
    int kind = cl->dch == '*' ? 0 : cl->dch == '_' ? 1 : 2;
    int *bot = &bottom[kind][cl->dorig % 3][cl->can_open];
    int oi = ci - 1, found = -1;
    for (; oi > *bot; oi--) {
      PIECE *op = &ps->p[oi];
      if (op->dch != cl->dch || !op->can_open || op->dcount == 0) {
        continue;
      }
      if (cl->dch == '~') {
        if (op->dcount == cl->dcount) {
          found = oi;
          break;
        }
        continue;
      }
      if ((op->can_close || cl->can_open) && (op->dorig + cl->dorig) % 3 == 0 &&
          !(op->dorig % 3 == 0 && cl->dorig % 3 == 0)) {
        continue;
      }
      found = oi;
      break;
    }
    if (found < 0) {
      *bot = ci - 1;
      if (!cl->can_open) {
        cl->can_close = 0;
      }
      continue;
    }
    PIECE *op = &ps->p[found];
    int use = cl->dch == '~'                       ? cl->dcount
              : op->dcount >= 2 && cl->dcount >= 2 ? 2
                                                   : 1;
    int a = cl->dch == '~' ? CTUI_ATTR_STRIKE
            : use == 2     ? CTUI_ATTR_BOLD
                           : CTUI_ATTR_ITALIC;
    for (int k = found + 1; k < ci; k++) {
      ps->p[k].attr |= (uint8_t)a;
      if (ps->p[k].dch) {
        ps->p[k].can_open = ps->p[k].can_close = 0;
      }
    }
    op->dcount -= use;
    cl->dcount -= use;
    if (cl->dcount > 0) {
      ci--; /* the same closer again */
    }
  }
}

static void emit(CTUI_WM_MARKUP *m, PIECES *ps) {
  for (int i = 0; i < ps->n; i++) {
    PIECE *p = &ps->p[i];
    m->img = p->img;
    if (p->brk) {
      ctui_wm_markup_break(m);
    } else if (p->dch) {
      /* what's left of a run is text: the chars nearest the text it
       * wraps were used, the outer ones stay */
      for (int k = 0; k < p->dcount; k++) {
        ctui_wm_markup_span(m, &p->dch, 1, p->role, p->attr, p->link);
      }
    } else {
      ctui_wm_markup_span(m, p->s ? p->s : p->small, p->n, p->role, p->attr,
                          p->link);
    }
  }
  m->img = -1;
}

void ctui_wm_markup_md_inline(CTUI_WM_MARKUP *m, const char *s, size_t n,
                              int role, int attr) {
  CTX c = {.m = m, .html_link = -1};
  PIECES ps = {0};
  parse(&c, &ps, s, n, role, attr, -1, 0);
  process(&ps);
  emit(m, &ps);
  free(ps.p);
}
