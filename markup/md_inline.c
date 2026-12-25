/* strdup, strndup, strncasecmp are POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/markup_internal.h"

#include "core/cell.h"
#include "json/buf.h"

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
  CMARKUP_MARKUP *m;
  int html_count[6]; /* open b/i/u/s/small/code tags, by kind */
  int html_link;
} CTX;

static PIECE *piece(PIECES *pieces) {
  if (pieces->n == pieces->cap) {
    int cap = pieces->cap ? pieces->cap * 2 : 32;
    PIECE *grown = realloc(pieces->p, (size_t)cap * sizeof *grown);

    if (grown == NULL) {
      return NULL;
    }

    pieces->p = grown;
    pieces->cap = cap;
  }

  PIECE *part = &pieces->p[pieces->n++];
  memset(part, 0, sizeof *part);
  part->link = -1;
  part->img = -1;

  return part;
}

static const int html_bits[] = {CTUI_ATTR_BOLD, CTUI_ATTR_ITALIC,
                                CTUI_ATTR_UNDERLINE, CTUI_ATTR_STRIKE,
                                CTUI_ATTR_DIM};

static int html_attr(const CTX *ctx) {
  int attr = 0;
  for (int i = 0; i < 5; i++) {
    if (ctx->html_count[i] > 0) {
      attr |= html_bits[i];
    }
  }

  return attr;
}

static void text(CTX *ctx, PIECES *pieces, const char *text, size_t len,
                 int role, int attr, int link) {
  if (len == 0) {
    return;
  }

  PIECE *part = piece(pieces);
  if (part) {
    part->s = text;
    part->n = len;
    part->role = (uint8_t)(ctx->html_count[5] > 0 ? CMARKUP_CODE : role);
    part->attr = (uint8_t)(attr | html_attr(ctx));
    part->link = (int16_t)(link >= 0 ? link : ctx->html_link);
  }
}

static void gen(CTX *ctx, PIECES *pieces, const char *text, int role, int attr,
                int link) {
  PIECE *part = piece(pieces);
  if (part) {
    part->n = strlen(text) < sizeof part->small ? strlen(text)
                                                : sizeof part->small - 1;
    memcpy(part->small, text, part->n);
    part->role = (uint8_t)(ctx->html_count[5] > 0 ? CMARKUP_CODE : role);
    part->attr = (uint8_t)(attr | html_attr(ctx));
    part->link = (int16_t)(link >= 0 ? link : ctx->html_link);
  }
}

static int is_space(char ch) { return ch == ' ' || ch == '\n' || ch == '\0'; }

/* the pieces from `from` on stand for picture img (-1: none made) */
static void pictured(PIECES *pieces, int from, int img) {
  for (int i = from; img >= 0 && i < pieces->n; i++) {
    pieces->p[i].img = (int16_t)img;
  }
}
static int is_punct(char ch) { return ispunct((unsigned char)ch); }

/* the text piece before a line break loses its trailing spaces */
static void trim_last(PIECES *pieces) {
  if (pieces->n && pieces->p[pieces->n - 1].s &&
      !pieces->p[pieces->n - 1].dch) {
    PIECE *last = &pieces->p[pieces->n - 1];
    while (last->n > 0 && last->s[last->n - 1] == ' ') {
      last->n--;
    }
  }
}

static void hard_break(PIECES *pieces) {
  trim_last(pieces);
  PIECE *part = piece(pieces);

  if (part) {
    part->brk = 1;
  }
}

static void parse(CTX *ctx, PIECES *pieces, const char *src, size_t src_len,
                  int role, int attr, int link, int nest);

/* the matching ']' of the '[' at src[0], or 0 */
static size_t bracket_end(const char *src, size_t src_len) {
  int depth = 0;
  for (size_t i = 0; i < src_len; i++) {
    if (src[i] == '\\' && i + 1 < src_len) {
      i++;
    }

    else if (src[i] == '[') {
      depth++;
    }

    else if (src[i] == ']' && --depth == 0) {
      return i;
    }
  }

  return 0;
}

/* "(dest 'title')" at src: its length, the destination in *url / *url_len, the
 * title in *title / *title_len (0 long: none); 0 if it isn't one */
static size_t inline_dest(const char *src, size_t src_len, const char **url,
                          size_t *url_len, const char **title,
                          size_t *title_len) {
  *title_len = 0;
  size_t i = 1;

  while (i < src_len && (src[i] == ' ' || src[i] == '\n')) {
    i++;
  }

  if (i < src_len && src[i] == '<') {
    *url = src + ++i;
    while (i < src_len && src[i] != '>' && src[i] != '\n') {
      i++;
    }

    if (i >= src_len || src[i] != '>') {
      return 0;
    }

    *url_len = (size_t)(src + i - *url);
    i++;
  }

  else {
    *url = src + i;
    int depth = 0;

    while (i < src_len && !is_space(src[i]) && (src[i] != ')' || depth > 0)) {
      depth += src[i] == '(';
      depth -= src[i] == ')';
      i += src[i] == '\\' && i + 1 < src_len ? 2 : 1;
    }

    *url_len = (size_t)(src + i - *url);
  }

  while (i < src_len && (src[i] == ' ' || src[i] == '\n')) {
    i++;
  }

  if (i < src_len && (src[i] == '"' || src[i] == '\'' || src[i] == '(')) {
    char close = src[i] == '(' ? ')' : src[i];
    *title = src + i + 1;

    for (i++; i < src_len && src[i] != close; i++) {
      i += src[i] == '\\' && i + 1 < src_len;
    }

    if (i >= src_len) {
      return 0;
    }

    *title_len = (size_t)(src + i - *title);
    i++;

    while (i < src_len && (src[i] == ' ' || src[i] == '\n')) {
      i++;
    }
  }

  return i < src_len && src[i] == ')' ? i + 1 : 0;
}

/* the pieces of sub (a link's text, an image's alt) added to pieces as they
 * are: their emphasis already paired */
static void process(PIECES *pieces);
static void splice(PIECES *pieces, PIECES *sub) {
  process(sub);
  for (int i = 0; i < sub->n; i++) {
    PIECE *part = piece(pieces);
    if (part == NULL) {
      break;
    }

    *part = sub->p[i];
    if (part->dch) {
      /* what's left of an unpaired run is text now */
      int count = part->dcount < (int)sizeof part->small
                      ? part->dcount
                      : (int)sizeof part->small - 1;
      memset(part->small, part->dch, (size_t)count);
      part->s = NULL;
      part->n = (size_t)count;
      part->dch = 0;
    }
  }

  free(sub->p);
}

/* a link or image at src ("[" or "!["): its length, 0 if it isn't one */
static size_t link_at(CTX *ctx, PIECES *pieces, const char *src, size_t src_len,
                      int role, int attr, int link, int nest) {
  int img = src[0] == '!';
  const char *bracket = src + img;
  size_t bracket_len = src_len - (size_t)img;
  size_t close = bracket_end(bracket, bracket_len);

  if (close == 0 || nest >= MU_MAX_NEST || (link >= 0 && !img)) {
    return 0;
  }

  const char *label = bracket + 1;
  size_t label_len = close - 1;
  size_t after = close + 1;
  size_t used = 0;
  const char *url = NULL;
  const char *title = NULL;
  size_t url_len = 0;
  size_t title_len = 0;
  char *owned = NULL;

  if (after < bracket_len && bracket[after] == '(' &&
      (used = inline_dest(bracket + after, bracket_len - after, &url, &url_len,
                          &title, &title_len)) > 0) {
    after += used;
  }

  else {
    const char *ref = NULL;
    if (after + 1 < bracket_len && bracket[after] == '[') {
      size_t ref_end = bracket_end(bracket + after, bracket_len - after);
      if (ref_end > 1) {
        ref = cmarkup_ref(ctx->m, bracket + after + 1, ref_end - 1);
        after = ref ? after + ref_end + 1 : after;
      }

      else if (ref_end == 1) {
        ref = cmarkup_ref(ctx->m, label, label_len);
        after = ref ? after + 2 : after;
      }
    }

    else if (label_len > 0) {
      ref = cmarkup_ref(ctx->m, label, label_len);
    }

    if (ref == NULL) {
      return 0;
    }

    url = owned = strdup(ref);
    url_len = owned ? strlen(owned) : 0;

    if (owned == NULL) {
      return 0;
    }
  }

  PIECES sub = {0};
  if (img) {
    /* an image: its alt text, dimmed, in brackets (inside a link: the
     * link's colour and target) */
    int text_role = link >= 0 ? role : CMARKUP_DIM;
    gen(ctx, &sub, "[", text_role, attr, link);

    if (label_len) {
      parse(ctx, &sub, label, label_len, text_role, attr, link, nest + 1);
    }

    else {
      gen(ctx, &sub, "image", text_role, attr, link);
    }

    gen(ctx, &sub, "]", text_role, attr, link);
    /* the picture where frames are drawn */
    pictured(&sub, 0, url_len ? cmarkup_image(ctx->m, url, url_len) : -1);
  }

  else {
    int made = cmarkup_link(ctx->m, url, url_len);
    if (made >= 0 && title_len) {
      cmarkup_link_title(ctx->m, made, title, title_len);
    }

    parse(ctx, &sub, label, label_len, CMARKUP_LINK, attr, made, nest + 1);
  }

  free(owned);
  splice(pieces, &sub);
  return (size_t)img + after;
}

/* an autolink "<scheme:...>" or "<a@b.c>" at src: its length, or 0 */
static size_t autolink(CTX *ctx, PIECES *pieces, const char *src,
                       size_t src_len, int attr) {
  size_t i = 1;
  while (i < src_len && (isalnum((unsigned char)src[i]) || src[i] == '+' ||
                         src[i] == '.' || src[i] == '-')) {
    i++;
  }

  int scheme = i >= 3 && i <= 33 && i < src_len && src[i] == ':' &&
               isalpha((unsigned char)src[1]);
  int at = 0;
  size_t end = 1;

  while (end < src_len && src[end] != '>' && src[end] != '<' &&
         !is_space(src[end])) {
    at += src[end] == '@';
    end++;
  }

  if (end >= src_len || src[end] != '>' || end == 1 || !(scheme || at == 1)) {
    return 0;
  }

  CTUI_BUF url = {0};
  if (!scheme) {
    ctui_buf_add(&url, "mailto:", 7);
  }

  ctui_buf_add(&url, src + 1, end - 1);
  int made = url.s ? cmarkup_link(ctx->m, url.s, url.len) : -1;

  free(url.s);
  text(ctx, pieces, src + 1, end - 1, CMARKUP_LINK, attr, made);
  return end + 1;
}

/* GitHub's bare "https://..." / "www...." at a word's start: its length */
static size_t bare_url(CTX *ctx, PIECES *pieces, const char *src,
                       size_t src_len, int attr) {
  size_t skip = 0;
  if (src_len > 8 && strncmp(src, "https://", 8) == 0) {
    skip = 8;
  }

  else if (src_len > 7 && strncmp(src, "http://", 7) == 0) {
    skip = 7;
  }

  else if (src_len > 4 && strncmp(src, "www.", 4) == 0) {
    skip = 4;
  }

  else {
    return 0;
  }

  size_t end = skip;
  int parens = 0;

  while (end < src_len && !is_space(src[end]) && src[end] != '<') {
    parens += src[end] == '(';
    parens -= src[end] == ')';
    end++;
  }

  while (end > skip && (strchr("?!.,:*_~'\"", src[end - 1]) ||
                        (src[end - 1] == ')' && parens < 0))) {
    parens += src[end - 1] == ')';
    end--;
  }

  if (end == skip || memchr(src + skip, '.', end - skip) == NULL) {
    return 0;
  }

  CTUI_BUF url = {0};
  if (skip == 4) {
    ctui_buf_add(&url, "http://", 7);
  }

  ctui_buf_add(&url, src, end);
  int made = url.s ? cmarkup_link(ctx->m, url.s, url.len) : -1;

  free(url.s);
  text(ctx, pieces, src, end, CMARKUP_LINK, attr, made);
  return end;
}

/* an inline HTML tag at src: its length, or 0 */
static size_t html_tag(CTX *ctx, PIECES *pieces, const char *src,
                       size_t src_len, int role, int attr, int link) {
  MU_TAG tag;
  size_t len = cmarkup_tag(src, src_len, &tag);

  if (len == 0) {
    return 0;
  }

  if (strcmp(tag.name, "br") == 0) {
    hard_break(pieces);
  }

  else if (strcmp(tag.name, "img") == 0 && !tag.close) {
    int text_role = link >= 0 || ctx->html_link >= 0 ? role : CMARKUP_DIM;
    int from = pieces->n;

    gen(ctx, pieces, "[", text_role, attr, link);
    if (tag.alt_len) {
      text(ctx, pieces, tag.alt, tag.alt_len, text_role, attr, link);
    }

    else {
      gen(ctx, pieces, "image", text_role, attr, link);
    }

    gen(ctx, pieces, "]", text_role, attr, link);
    int img = tag.src_len ? cmarkup_image(ctx->m, tag.src, tag.src_len) : -1;

    if (img >= 0) {
      CMARKUP_IMAGE *image = &ctx->m->images[img];
      int pct = 0;

      image->w = cmarkup_px_attr(tag.width, tag.width_len, &image->pct);
      image->h = cmarkup_px_attr(tag.height, tag.height_len, &pct);
      image->h = pct ? 0 : image->h;
    }

    pictured(pieces, from, img);
  }

  else if (strcmp(tag.name, "a") == 0) {
    ctx->html_link = !tag.close && tag.href && link < 0
                         ? cmarkup_link(ctx->m, tag.href, tag.href_len)
                         : -1;
    if (ctx->html_link >= 0 && tag.title_len) {
      cmarkup_link_title(ctx->m, ctx->html_link, tag.title, tag.title_len);
    }
  }

  else {
    int tag_role = -1;
    int tag_attr = cmarkup_tag_style(tag.name, &tag_role);
    int kind = tag_role >= 0 ? 5 : -1;

    for (int i = 0; i < 5 && kind < 0; i++) {
      if (tag_attr == html_bits[i]) {
        kind = i;
      }
    }

    if (kind >= 0) {
      ctx->html_count[kind] +=
          tag.close ? (ctx->html_count[kind] > 0 ? -1 : 0) : !tag.self;
    }
  }

  return len;
}

static void parse(CTX *ctx, PIECES *pieces, const char *src, size_t src_len,
                  int role, int attr, int link, int nest) {
  size_t i = 0;
  while (i < src_len) {
    char ch = src[i];
    if (ch == '\\' && i + 1 < src_len && is_punct(src[i + 1])) {
      text(ctx, pieces, src + i + 1, 1, role, attr, link);
      i += 2;
    }

    else if (ch == '\\' && i + 1 < src_len && src[i + 1] == '\n') {
      hard_break(pieces);
      i += 2;
    }

    else if (ch == '`') {
      size_t run_len = 0;
      while (i + run_len < src_len && src[i + run_len] == '`') {
        run_len++;
      }

      size_t at = i + run_len;
      size_t end = 0;

      while (at < src_len && !end) {
        if (src[at] == '`') {
          size_t ticks = 0;
          while (at + ticks < src_len && src[at + ticks] == '`') {
            ticks++;
          }

          end = ticks == run_len ? at : 0;
          at += ticks;
        }

        else {
          at++;
        }
      }

      if (!end) {
        text(ctx, pieces, src + i, run_len, role, attr, link);
        i += run_len;
        continue;
      }

      const char *code = src + i + run_len;
      size_t len = end - (i + run_len);
      int all_space = 1;

      for (size_t code_at = 0; code_at < len; code_at++) {
        all_space &= code[code_at] == ' ' || code[code_at] == '\n';
      }

      if (len >= 2 && !all_space && (code[0] == ' ' || code[0] == '\n') &&
          (code[len - 1] == ' ' || code[len - 1] == '\n')) {
        code++;
        len -= 2;
      }

      /* line breaks inside a code span are spaces */
      while (len > 0) {
        const char *nl = memchr(code, '\n', len);
        size_t seg = nl ? (size_t)(nl - code) : len;

        text(ctx, pieces, code, seg, CMARKUP_CODE, attr, link);
        if (nl) {
          gen(ctx, pieces, " ", CMARKUP_CODE, attr, link);
          seg++;
        }

        code += seg;
        len -= seg;
      }

      i = end + run_len;
    }

    else if (ch == '*' || ch == '_' || ch == '~') {
      size_t run_len = 0;
      while (i + run_len < src_len && src[i + run_len] == ch) {
        run_len++;
      }

      char before = i > 0 ? src[i - 1] : ' ';
      char after = i + run_len < src_len ? src[i + run_len] : ' ';
      int left = !is_space(after) &&
                 (!is_punct(after) || is_space(before) || is_punct(before));
      int right = !is_space(before) &&
                  (!is_punct(before) || is_space(after) || is_punct(after));
      PIECE *part = (ch == '~' && run_len > 2) ? NULL : piece(pieces);

      if (part == NULL) {
        text(ctx, pieces, src + i, run_len, role, attr, link);
      }

      else {
        part->s = src + i;
        part->n = run_len;
        part->dch = ch;
        part->dcount = part->dorig = (int)run_len;
        part->role = (uint8_t)role;
        part->attr = (uint8_t)(attr | html_attr(ctx));
        part->link = (int16_t)(link >= 0 ? link : ctx->html_link);

        if (ch == '_') {
          part->can_open = left && (!right || is_punct(before));
          part->can_close = right && (!left || is_punct(after));
        }

        else {
          part->can_open = (uint8_t)left;
          part->can_close = (uint8_t)right;
        }
      }

      i += run_len;
    }

    else if (ch == '[' || (ch == '!' && i + 1 < src_len && src[i + 1] == '[')) {
      size_t len =
          link_at(ctx, pieces, src + i, src_len - i, role, attr, link, nest);
      if (len == 0) {
        len = ch == '!' ? 2 : 1;
        text(ctx, pieces, src + i, len, role, attr, link);
      }

      i += len;
    }

    else if (ch == '<') {
      size_t len = autolink(ctx, pieces, src + i, src_len - i, attr);
      if (len == 0) {
        len = html_tag(ctx, pieces, src + i, src_len - i, role, attr, link);
      }

      if (len == 0) {
        text(ctx, pieces, src + i, 1, role, attr, link);
        len = 1;
      }

      i += len;
    }

    else if (ch == '&') {
      char entity[8];
      size_t len = cmarkup_entity(src + i, src_len - i, entity);

      if (len) {
        gen(ctx, pieces, entity, role, attr, link);
      }

      else {
        text(ctx, pieces, src + i, 1, role, attr, link);
        len = 1;
      }

      i += len;
    }

    else if (ch == '\n') {
      size_t nspaces = 0;
      while (nspaces < i && src[i - 1 - nspaces] == ' ') {
        nspaces++;
      }

      if (nspaces >= 2) {
        hard_break(pieces);
      }

      else {
        trim_last(pieces);
        gen(ctx, pieces, " ", role, attr, link);
      }

      i++;
      while (i < src_len && src[i] == ' ') {
        i++;
      }
    }

    else {
      size_t len = 0;
      if ((ch == 'h' || ch == 'w') && link < 0 && ctx->html_link < 0 &&
          (i == 0 || is_space(src[i - 1]) || strchr("(*_~", src[i - 1]))) {
        len = bare_url(ctx, pieces, src + i, src_len - i, attr);
      }

      if (len == 0) {
        len = 1;
        while (i + len < src_len && !strchr("\\`*_~[!<&\nhw", src[i + len])) {
          len++;
        }

        text(ctx, pieces, src + i, len, role, attr, link);
      }

      i += len;
    }
  }
}

/* CommonMark's "process emphasis": each closer, left to right, pairs
 * with the nearest opener of its character (the rule of three aside);
 * what lies between gets the attribute, the runs lose what they used */
static void process(PIECES *pieces) {
  /* openers_bottom, by character, closer length mod 3 and can_open */
  int bottom[3][3][2];
  for (int delim = 0; delim < 3; delim++) {
    for (int mod = 0; mod < 3; mod++) {
      bottom[delim][mod][0] = bottom[delim][mod][1] = -1;
    }
  }

  for (int closer_at = 0; closer_at < pieces->n; closer_at++) {
    PIECE *closer = &pieces->p[closer_at];
    if (!closer->dch || !closer->can_close || closer->dcount == 0) {
      continue;
    }

    int kind = closer->dch == '*' ? 0 : closer->dch == '_' ? 1 : 2;
    int *lowest = &bottom[kind][closer->dorig % 3][closer->can_open];
    int opener_at = closer_at - 1;
    int found = -1;

    for (; opener_at > *lowest; opener_at--) {
      PIECE *opener = &pieces->p[opener_at];
      if (opener->dch != closer->dch || !opener->can_open ||
          opener->dcount == 0) {
        continue;
      }

      if (closer->dch == '~') {
        if (opener->dcount == closer->dcount) {
          found = opener_at;
          break;
        }

        continue;
      }

      if ((opener->can_close || closer->can_open) &&
          (opener->dorig + closer->dorig) % 3 == 0 &&
          !(opener->dorig % 3 == 0 && closer->dorig % 3 == 0)) {
        continue;
      }

      found = opener_at;
      break;
    }

    if (found < 0) {
      *lowest = closer_at - 1;
      if (!closer->can_open) {
        closer->can_close = 0;
      }

      continue;
    }

    PIECE *opener = &pieces->p[found];
    int use = closer->dch == '~'                           ? closer->dcount
              : opener->dcount >= 2 && closer->dcount >= 2 ? 2
                                                           : 1;
    int attr = closer->dch == '~' ? CTUI_ATTR_STRIKE
               : use == 2         ? CTUI_ATTR_BOLD
                                  : CTUI_ATTR_ITALIC;

    for (int k = found + 1; k < closer_at; k++) {
      pieces->p[k].attr |= (uint8_t)attr;
      if (pieces->p[k].dch) {
        pieces->p[k].can_open = pieces->p[k].can_close = 0;
      }
    }

    opener->dcount -= use;
    closer->dcount -= use;

    if (closer->dcount > 0) {
      closer_at--; /* the same closer again */
    }
  }
}

static void emit(CMARKUP_MARKUP *markup, PIECES *pieces) {
  for (int i = 0; i < pieces->n; i++) {
    PIECE *part = &pieces->p[i];
    markup->img = part->img;

    if (part->brk) {
      cmarkup_break(markup);
    }

    else if (part->dch) {
      /* what's left of a run is text: the chars nearest the text it
       * wraps were used, the outer ones stay */
      for (int k = 0; k < part->dcount; k++) {
        cmarkup_span(markup, &part->dch, 1, part->role, part->attr, part->link);
      }
    }

    else {
      cmarkup_span(markup, part->s ? part->s : part->small, part->n, part->role,
                   part->attr, part->link);
    }
  }

  markup->img = -1;
}

void cmarkup_md_inline(CMARKUP_MARKUP *markup, const char *src, size_t src_len,
                       int role, int attr) {
  CTX ctx = {.m = markup, .html_link = -1};
  PIECES pieces = {0};

  parse(&ctx, &pieces, src, src_len, role, attr, -1, 0);
  process(&pieces);
  emit(markup, &pieces);
  free(pieces.p);
}
