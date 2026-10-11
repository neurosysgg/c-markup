/* strcasecmp, strdup are POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/markup_internal.h"

#include "ctui.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* A page's form controls, <summary>s and labels as links (markup.h): what
 * following one does, kept as edits to the page's tree, and a form sent
 * by GET as the URL to go to (HTML's form submission, the
 * application/x-www-form-urlencoded way). */

/* --- the state --- */

int ctui_wm_markup_state_edit(CTUI_WM_MARKUP_STATE *s, const CTUI_WM_DOM *d,
                              int op, int node, const char *name,
                              const char *value) {
  if (node <= 0 || node >= d->nnodes ||
      d->nodes[node].type == CTUI_WM_DOM_FREE) {
    return -1;
  }
  uint32_t gen = d->nodes[node].gen;
  name = op == CTUI_WM_MARKUP_EDIT_ATTR && name ? name : "";
  value = op == CTUI_WM_MARKUP_EDIT_REMOVE ? NULL : value;
  char *v = value ? strdup(value) : NULL;
  if (value && !v) {
    return -1;
  }
  /* an earlier one of the same goes: this one comes last */
  for (int i = 0; op != CTUI_WM_MARKUP_EDIT_REMOVE && i < s->n; i++) {
    CTUI_WM_MARKUP_EDIT *e = &s->edits[i];
    if (e->op == op && e->node == node && e->gen == gen &&
        !strcmp(e->name, name)) {
      free(e->value);
      memmove(e, e + 1, sizeof *e * (size_t)(s->n - i - 1));
      s->n--;
      break;
    }
  }
  if (s->n >= s->cap) {
    int cap = s->cap > 0 ? s->cap * 2 : 8;
    CTUI_WM_MARKUP_EDIT *e = realloc(s->edits, (size_t)cap * sizeof *e);
    if (!e) {
      free(v);
      return -1;
    }
    s->edits = e;
    s->cap = cap;
  }
  CTUI_WM_MARKUP_EDIT *e = &s->edits[s->n++];
  *e = (CTUI_WM_MARKUP_EDIT){
      .op = op, .node = node, .gen = gen, .seq = ++s->seq, .value = v};
  snprintf(e->name, sizeof e->name, "%s", name);
  return 0;
}

int ctui_wm_markup_state_set(CTUI_WM_MARKUP_STATE *s, const CTUI_WM_DOM *d,
                             int node, const char *name, const char *value) {
  return ctui_wm_markup_state_edit(s, d, CTUI_WM_MARKUP_EDIT_ATTR, node, name,
                                   value);
}

void ctui_wm_markup_state_clear(CTUI_WM_MARKUP_STATE *s) {
  for (int i = 0; i < s->n; i++) {
    free(s->edits[i].value);
  }
  free(s->edits);
  free(s->target);
  *s = (CTUI_WM_MARKUP_STATE){0};
}

int ctui_wm_markup_state_target(CTUI_WM_MARKUP_STATE *s, const char *frag) {
  char *t = NULL;
  if (frag && *frag) {
    size_t n = strlen(frag);
    t = malloc(n + 1);
    if (!t) {
      return 0;
    }
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
      if (frag[i] == '%' && i + 2 < n && isxdigit((unsigned char)frag[i + 1]) &&
          isxdigit((unsigned char)frag[i + 2])) {
        char hex[3] = {frag[i + 1], frag[i + 2], '\0'};
        t[k++] = (char)strtol(hex, NULL, 16);
        i += 2;
      } else {
        t[k++] = frag[i];
      }
    }
    t[k] = '\0';
  }
  int changed =
      (t == NULL) != (s->target == NULL) || (t && strcmp(t, s->target));
  free(s->target);
  s->target = t;
  return changed;
}

void ctui_wm_markup_state_apply(CTUI_WM_DOM *d,
                                const CTUI_WM_MARKUP_STATE *state) {
  /* those not made to it yet, each to the node it was made to (a slot
   * since reused isn't it) */
  for (int i = 0; state && i < state->n; i++) {
    const CTUI_WM_MARKUP_EDIT *e = &state->edits[i];
    int n = ctui_wm_dom_deref(d, (CTUI_WM_DOM_REF){e->node, e->gen});
    if (e->seq <= d->seq || n <= 0) {
      continue;
    }
    switch (e->op) {
    case CTUI_WM_MARKUP_EDIT_ATTR:
      ctui_wm_dom_set_attr(d, n, e->name, e->value);
      break;
    case CTUI_WM_MARKUP_EDIT_TEXT:
      ctui_wm_dom_set_text(d, n, e->value ? e->value : "");
      break;
    default:
      ctui_wm_dom_remove(d, n);
    }
  }
  d->seq = state ? state->seq : d->seq;
  int h = state ? ctui_wm_dom_deref(d, state->hover) : -1;
  int f = state ? ctui_wm_dom_deref(d, state->focus) : -1;
  d->hover = h > 0 ? h : 0;
  d->focus = f > 0 ? f : 0;
  d->target = 0;
  const char *t = state ? state->target : NULL;
  for (int pass = 0; t && pass < 2 && !d->target; pass++) {
    for (int e = ctui_wm_dom_next(d, 0, 0, 0); e >= 0;
         e = ctui_wm_dom_next(d, e, 0, 0)) {
      const char *v = d->nodes[e].type != CTUI_WM_DOM_ELEM ? NULL
                      : pass == 0 ? ctui_wm_dom_attr(d, e, "id")
                      : !strcmp(ctui_wm_dom_name(d, e), "a")
                          ? ctui_wm_dom_attr(d, e, "name")
                          : NULL;
      if (v && !strcmp(v, t)) {
        d->target = e;
        break;
      }
    }
  }
}

/* node's attribute name as state has it now: its latest edit, else the
 * tree's (made with the edits there were when it was parsed) */
static const char *attr(const CTUI_WM_DOM *d, const CTUI_WM_MARKUP_STATE *st,
                        int node, const char *name) {
  for (int i = st ? st->n - 1 : -1; i >= 0; i--) {
    const CTUI_WM_MARKUP_EDIT *e = &st->edits[i];
    if (e->op == CTUI_WM_MARKUP_EDIT_ATTR && e->node == node &&
        e->gen == d->nodes[node].gen && !strcmp(e->name, name)) {
      return e->value;
    }
  }
  return ctui_wm_dom_attr(d, node, name);
}

const char *ctui_wm_markup_state_attr(const CTUI_WM_DOM *d,
                                      const CTUI_WM_MARKUP_STATE *st, int node,
                                      const char *name) {
  return attr(d, st, node, name);
}

/* --- the controls' links --- */

int ctui_wm_markup_control_link(CTUI_WM_MARKUP *m, int node) {
  if (m->nctls == m->ctls_cap) {
    int cap = m->ctls_cap ? m->ctls_cap * 2 : 16;
    void *c = realloc(m->ctls, (size_t)cap * sizeof *m->ctls);
    if (!c) {
      return -1;
    }
    m->ctls = c;
    m->ctls_cap = cap;
  }
  int link = ctui_wm_markup_link(m, "", 0);
  if (link >= 0) {
    m->ctls[m->nctls].link = link;
    m->ctls[m->nctls++].node = node;
  }
  return link;
}

int ctui_wm_markup_uses_target(const CTUI_WM_MARKUP *m) {
  return m && m->targets;
}

/* 1 if node is e or one of its ancestors */
static int holds(const CTUI_WM_DOM *d, int node, int e) {
  for (; e > 0; e = d->nodes[e].parent) {
    if (e == node) {
      return 1;
    }
  }
  return 0;
}

int ctui_wm_markup_live_moved(const CTUI_WM_MARKUP *m, int bit, int was,
                              int now) {
  if (!m || !m->dom || (!m->live && !m->live_all) || was == now) {
    return 0;
  }
  if (m->live_all & bit) {
    return 1;
  }
  if (!m->live) {
    return 0;
  }
  const CTUI_WM_DOM *d = m->dom;
  int nn = m->dom->nnodes;
  was = was < nn ? was : 0;
  now = now < nn ? now : 0;
  /* the elements one chain has and the other hasn't: their :hover
   * (:focus-within) is what changed */
  for (int k = 0; k < 2; k++) {
    int from = k ? now : was, other = k ? was : now;
    for (int e = from; e > 0; e = d->nodes[e].parent) {
      if (holds(d, e, other)) {
        break;
      }
      if (e >= m->nlive || (m->live[e] & bit)) {
        return 1;
      }
    }
  }
  return 0;
}

int ctui_wm_markup_control(const CTUI_WM_MARKUP *m, int link) {
  for (int i = 0; link >= 0 && i < m->nctls; i++) {
    if (m->ctls[i].link == link) {
      return m->ctls[i].node;
    }
  }
  return -1;
}

static int named(const CTUI_WM_DOM *d, int e, const char *name) {
  return d->nodes[e].type == CTUI_WM_DOM_ELEM &&
         !strcmp(ctui_wm_dom_name(d, e), name);
}

/* the element whose id= is id, -1 none */
static int by_id(const CTUI_WM_DOM *d, const char *id) {
  for (int e = id && *id ? ctui_wm_dom_next(d, 0, 0, 0) : -1; e >= 0;
       e = ctui_wm_dom_next(d, e, 0, 0)) {
    const char *v = d->nodes[e].type == CTUI_WM_DOM_ELEM
                        ? ctui_wm_dom_attr(d, e, "id")
                        : NULL;
    if (v && !strcmp(v, id)) {
      return e;
    }
  }
  return -1;
}

static int labelable(const CTUI_WM_DOM *d, int e) {
  return named(d, e, "input") || named(d, e, "select") ||
         named(d, e, "textarea") || named(d, e, "button");
}

int ctui_wm_markup_label_for(const CTUI_WM_DOM *d, int node) {
  const char *f = ctui_wm_dom_attr(d, node, "for");
  if (f) {
    int e = by_id(d, f);
    return e >= 0 && labelable(d, e) ? e : -1;
  }
  for (int e = node; (e = ctui_wm_dom_next(d, e, node, 0)) >= 0;) {
    if (labelable(d, e)) {
      return e;
    }
  }
  return -1;
}

/* an input's type, lower case ("text" without one); a button's
 * ("submit" without one) */
static const char *type_of(const CTUI_WM_DOM *d, int e) {
  const char *t = ctui_wm_dom_attr(d, e, "type");
  static const char *const types[] = {
      "text",  "hidden", "checkbox", "radio",          "submit", "image",
      "reset", "button", "file",     "password",       "search", "email",
      "url",   "tel",    "number",   "range",          "color",  "date",
      "time",  "month",  "week",     "datetime-local", NULL};
  for (int i = 0; t && types[i]; i++) {
    if (!strcasecmp(t, types[i])) {
      return types[i];
    }
  }
  return named(d, e, "button") ? "submit" : "text";
}

/* a field typed into: a textarea, an input that isn't a box, a button, a
 * file or hidden */
static int is_field(const CTUI_WM_DOM *d, int e) {
  if (named(d, e, "textarea")) {
    return 1;
  }
  if (!named(d, e, "input")) {
    return 0;
  }
  static const char *const not[] = {"hidden", "checkbox", "radio",  "submit",
                                    "image",  "reset",    "button", "file",
                                    "range",  "color",    NULL};
  const char *t = type_of(d, e);
  for (int i = 0; not[i]; i++) {
    if (!strcmp(t, not[i])) {
      return 0;
    }
  }
  return 1;
}

static int is_submit(const CTUI_WM_DOM *d, int e) {
  const char *t = type_of(d, e);
  return (named(d, e, "input") &&
          (!strcmp(t, "submit") || !strcmp(t, "image"))) ||
         (named(d, e, "button") && !strcmp(t, "submit"));
}

/* disabled itself, or in a disabled fieldset */
static int disabled(const CTUI_WM_DOM *d, int e) {
  for (int a = e; a > 0; a = d->nodes[a].parent) {
    if ((a == e || named(d, a, "fieldset")) &&
        ctui_wm_dom_attr(d, a, "disabled")) {
      return 1;
    }
  }
  return 0;
}

/* the form control e belongs to: its form= one, else the one it's in;
 * -1 none */
static int form_of(const CTUI_WM_DOM *d, int e) {
  const char *f = ctui_wm_dom_attr(d, e, "form");
  if (f) {
    int x = by_id(d, f);
    return x >= 0 && named(d, x, "form") ? x : -1;
  }
  for (int a = d->nodes[e].parent; a > 0; a = d->nodes[a].parent) {
    if (named(d, a, "form")) {
      return a;
    }
  }
  return -1;
}

int ctui_wm_markup_is_field(const CTUI_WM_DOM *d, int node) {
  return node > 0 && node < d->nnodes &&
         d->nodes[node].type == CTUI_WM_DOM_ELEM && is_field(d, node) &&
         !disabled(d, node);
}

int ctui_wm_markup_form_of(const CTUI_WM_DOM *d, int node) {
  return node > 0 && node < d->nnodes && d->nodes[node].type == CTUI_WM_DOM_ELEM
             ? form_of(d, node)
             : -1;
}

void ctui_wm_markup_state_make(CTUI_WM_MARKUP *m,
                               const CTUI_WM_MARKUP_STATE *state) {
  if (m && m->dom) {
    ctui_wm_markup_state_apply(m->dom, state);
  }
}

/* e is one of form's controls */
static int owned(const CTUI_WM_DOM *d, int form, int e) {
  return labelable(d, e) && form_of(d, e) == form;
}

/* --- a form sent --- */

/* s as application/x-www-form-urlencoded (a space a '+') onto b */
static void urlencode(CTUI_BUF *b, const char *s) {
  for (; s && *s; s++) {
    unsigned char c = (unsigned char)*s;
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '*' || c == '-' || c == '.' ||
        c == '_') {
      ctui_buf_add(b, s, 1);
    } else if (c == ' ') {
      ctui_buf_add(b, "+", 1);
    } else {
      ctui_buf_printf(b, "%%%02X", c);
    }
  }
}

/* how a form's entries are written: urlencoded (a query, a POST's
 * default), multipart/form-data (between boundary lines) or text/plain */
enum { ENC_URL, ENC_MULTI, ENC_TEXT };

typedef struct {
  CTUI_BUF b;
  int how;
  char boundary[48];
} ENC;

/* a multipart name: '"' and line breaks escaped as the HTML spec says */
static void quoted(CTUI_BUF *b, const char *s) {
  for (; *s; s++) {
    if (*s == '"') {
      ctui_buf_add(b, "%22", 3);
    } else if (*s == '\r') {
      ctui_buf_add(b, "%0D", 3);
    } else if (*s == '\n') {
      ctui_buf_add(b, "%0A", 3);
    } else {
      ctui_buf_add(b, s, 1);
    }
  }
}

/* an entry; file: a file input's (sent empty: there's no picking one) */
static void entry(ENC *q, const char *name, const char *value, int file) {
  CTUI_BUF *b = &q->b;
  if (q->how == ENC_MULTI) {
    ctui_buf_printf(b, "--%s\r\nContent-Disposition: form-data; name=\"",
                    q->boundary);
    quoted(b, name);
    ctui_buf_add(b, "\"", 1);
    if (file) {
      const char f[] = "; filename=\"\"\r\nContent-Type: "
                       "application/octet-stream";
      ctui_buf_add(b, f, sizeof f - 1);
    }
    ctui_buf_add(b, "\r\n\r\n", 4);
    ctui_buf_add(b, value, strlen(value));
    ctui_buf_add(b, "\r\n", 2);
  } else if (q->how == ENC_TEXT) {
    ctui_buf_printf(b, "%s=%s\r\n", name, value);
  } else if (!file) {
    if (b->len) {
      ctui_buf_add(b, "&", 1);
    }
    urlencode(b, name);
    ctui_buf_add(b, "=", 1);
    urlencode(b, value);
  }
}

static void pair(ENC *q, const char *name, const char *value) {
  entry(q, name, value, 0);
}

/* a textarea's text now: its value edit, else its content */
static void area_text(const CTUI_WM_DOM *d, const CTUI_WM_MARKUP_STATE *st,
                      int e, CTUI_BUF *out) {
  const char *v = attr(d, st, e, "value");
  if (v) {
    ctui_buf_add(out, v, strlen(v));
  } else {
    ctui_wm_dom_text(d, e, out, 0);
  }
  ctui_buf_add(out, "", 0);
}

int ctui_wm_markup_select_options(const CTUI_WM_DOM *d, int sel, int *opts,
                                  int cap) {
  int n = 0;
  for (int c = sel; n < cap && (c = ctui_wm_dom_next(d, c, sel, 0)) >= 0;) {
    if (named(d, c, "option") && !ctui_wm_dom_attr(d, c, "disabled")) {
      opts[n++] = c;
    }
  }
  return n;
}

/* an option's value: its value=, else its text */
static void option_pair(const CTUI_WM_DOM *d, int o, const char *name, ENC *q) {
  const char *v = ctui_wm_dom_attr(d, o, "value");
  CTUI_BUF t = {0};
  if (!v) {
    ctui_wm_dom_text(d, o, &t, 0);
  }
  pair(q, name, v ? v : t.s ? t.s : "");
  free(t.s);
}

/* the select's entries: its options chosen (the first one when none is,
 * unless it's multiple) */
static void select_pairs(const CTUI_WM_DOM *d, const CTUI_WM_MARKUP_STATE *st,
                         int e, const char *name, ENC *q) {
  int opts[256];
  int n = ctui_wm_markup_select_options(d, e, opts, 256);
  int multi = ctui_wm_dom_attr(d, e, "multiple") != NULL, any = 0;
  for (int i = 0; i < n; i++) {
    if (attr(d, st, opts[i], "selected")) {
      option_pair(d, opts[i], name, q);
      any = 1;
      if (!multi) {
        return;
      }
    }
  }
  if (!any && !multi && n) {
    option_pair(d, opts[0], name, q);
  }
}

/* form's entries (sent by submitter, -1 none) onto q */
static void entries(const CTUI_WM_DOM *d, const CTUI_WM_MARKUP_STATE *st,
                    int form, int submitter, ENC *q) {
  for (int e = 0; (e = ctui_wm_dom_next(d, e, 0, 0)) >= 0;) {
    if (!owned(d, form, e) || disabled(d, e)) {
      continue;
    }
    const char *name = ctui_wm_dom_attr(d, e, "name");
    const char *t = type_of(d, e);
    int image = named(d, e, "input") && !strcmp(t, "image");
    if (image && e == submitter) {
      /* where it was clicked: its corner */
      CTUI_BUF k = {0};
      ctui_buf_printf(&k, "%s%sx", name ? name : "", name ? "." : "");
      pair(q, k.s, "0");
      k.s[k.len - 1] = 'y';
      pair(q, k.s, "0");
      free(k.s);
      continue;
    }
    if (!name || !*name) {
      continue;
    }
    if (named(d, e, "select")) {
      select_pairs(d, st, e, name, q);
    } else if (named(d, e, "textarea")) {
      CTUI_BUF a = {0};
      area_text(d, st, e, &a);
      pair(q, name, a.s ? a.s : "");
      free(a.s);
    } else if (named(d, e, "button") ||
               (named(d, e, "input") &&
                (!strcmp(t, "submit") || !strcmp(t, "reset") ||
                 !strcmp(t, "button") || image))) {
      /* the button that sent it alone */
      if (e == submitter && is_submit(d, e)) {
        const char *v = ctui_wm_dom_attr(d, e, "value");
        pair(q, name, v ? v : "");
      }
    } else if (!strcmp(t, "checkbox") || !strcmp(t, "radio")) {
      if (attr(d, st, e, "checked")) {
        const char *v = ctui_wm_dom_attr(d, e, "value");
        pair(q, name, v ? v : "on");
      }
    } else if (!strcmp(t, "file")) {
      entry(q, name, "", 1);
    } else {
      const char *v = attr(d, st, e, "value");
      pair(q, name, v ? v : "");
    }
  }
}

/* form sent by submitter (-1: by Enter in a field, none): GET / POST
 * with did->url (and a POST's body and type), NONE when there's no form */
static int submit(const CTUI_WM_DOM *d, const CTUI_WM_MARKUP_STATE *st,
                  int form, int submitter, CTUI_WM_MARKUP_DID *did) {
  if (form < 0) {
    return CTUI_WM_MARKUP_DO_NONE;
  }
  const char *method =
      submitter >= 0 ? ctui_wm_dom_attr(d, submitter, "formmethod") : NULL;
  method = method ? method : ctui_wm_dom_attr(d, form, "method");
  const char *action =
      submitter >= 0 ? ctui_wm_dom_attr(d, submitter, "formaction") : NULL;
  action = action ? action : ctui_wm_dom_attr(d, form, "action");
  action = action ? action : "";
  const char *enc =
      submitter >= 0 ? ctui_wm_dom_attr(d, submitter, "formenctype") : NULL;
  enc = enc ? enc : ctui_wm_dom_attr(d, form, "enctype");
  int post = method && !strcasecmp(method, "post");
  ENC q = {.how = !post || !enc                             ? ENC_URL
                  : !strcasecmp(enc, "multipart/form-data") ? ENC_MULTI
                  : !strcasecmp(enc, "text/plain")          ? ENC_TEXT
                                                            : ENC_URL};
  entries(d, st, form, submitter, &q);
  if (q.how == ENC_MULTI) {
    /* the boundary from what's sent (no randomness: the same form makes
     * the same body), so it can't be in it */
    ENC u = {.how = ENC_URL};
    entries(d, st, form, submitter, &u);
    unsigned long long h = 0xcbf29ce484222325ULL;
    for (size_t i = 0; i < u.b.len; i++) {
      h = (h ^ (unsigned char)u.b.s[i]) * 0x100000001b3ULL;
    }
    free(u.b.s);
    free(q.b.s);
    q.b = (CTUI_BUF){0};
    snprintf(q.boundary, sizeof q.boundary, "----ctui-web-%016llx", h);
    entries(d, st, form, submitter, &q);
    ctui_buf_printf(&q.b, "--%s--\r\n", q.boundary);
  }
  /* a GET's query is the form's, the action's own (and its fragment)
   * give way; a POST keeps the action's query */
  size_t cut = strcspn(action, post ? "#" : "?#");
  ctui_buf_add(&did->url, action, cut);
  if (!post) {
    ctui_buf_add(&did->url, "?", 1);
    if (q.b.len) {
      ctui_buf_add(&did->url, q.b.s, q.b.len);
    }
    free(q.b.s);
  } else {
    did->body = q.b;
    ctui_buf_add(&did->body, "", 0);
    snprintf(did->type, sizeof did->type, "%s%s",
             q.how == ENC_MULTI  ? "multipart/form-data; boundary="
             : q.how == ENC_TEXT ? "text/plain; charset=UTF-8"
                                 : "application/x-www-form-urlencoded",
             q.how == ENC_MULTI ? q.boundary : "");
  }
  ctui_buf_add(&did->url, "", 0);
  return post ? CTUI_WM_MARKUP_DO_POST : CTUI_WM_MARKUP_DO_GET;
}

/* --- following a control --- */

/* the select option e is in, -1 none */
static int select_of(const CTUI_WM_DOM *d, int e) {
  for (int a = d->nodes[e].parent; a > 0; a = d->nodes[a].parent) {
    if (named(d, a, "select")) {
      return a;
    }
  }
  return -1;
}

/* form's controls back as the page had them: their edits dropped */
static void reset(const CTUI_WM_DOM *d, CTUI_WM_MARKUP_STATE *st, int form) {
  int k = 0;
  for (int i = 0; i < st->n; i++) {
    int e = st->edits[i].node;
    if (e > 0 && e < d->nnodes && named(d, e, "option")) {
      e = select_of(d, e);
    }
    if (e > 0 && e < d->nnodes && owned(d, form, e)) {
      free(st->edits[i].value);
    } else {
      st->edits[k++] = st->edits[i];
    }
  }
  st->n = k;
}

/* radio button e chosen: the others of its group (its name, its form)
 * not */
static int radio(const CTUI_WM_DOM *d, CTUI_WM_MARKUP_STATE *st, int e) {
  const char *name = ctui_wm_dom_attr(d, e, "name");
  int form = form_of(d, e);
  if (name && *name) {
    for (int x = 0; (x = ctui_wm_dom_next(d, x, 0, 0)) >= 0;) {
      const char *n =
          x != e && named(d, x, "input") && !strcmp(type_of(d, x), "radio")
              ? ctui_wm_dom_attr(d, x, "name")
              : NULL;
      if (n && !strcmp(n, name) && form_of(d, x) == form &&
          attr(d, st, x, "checked") &&
          ctui_wm_markup_state_set(st, d, x, "checked", NULL) != 0) {
        return CTUI_WM_MARKUP_DO_NONE;
      }
    }
  }
  return ctui_wm_markup_state_set(st, d, e, "checked", "") == 0
             ? CTUI_WM_MARKUP_DO_CHANGED
             : CTUI_WM_MARKUP_DO_NONE;
}

int ctui_wm_markup_control_do(const CTUI_WM_MARKUP *m, int link,
                              CTUI_WM_MARKUP_STATE *state,
                              CTUI_WM_MARKUP_DID *did) {
  const CTUI_WM_DOM *d = m->dom;
  int e = ctui_wm_markup_control(m, link);
  did->node = e;
  if (!d || e <= 0 || e >= d->nnodes) {
    return CTUI_WM_MARKUP_DO_NONE;
  }
  if (ctui_wm_markup_widget(d, e)) {
    return ctui_wm_markup_widget_do(d, state, e);
  }
  if (named(d, e, "summary")) {
    int p = d->nodes[e].parent;
    if (p <= 0 || !named(d, p, "details")) {
      return CTUI_WM_MARKUP_DO_NONE;
    }
    return ctui_wm_markup_state_set(state, d, p, "open",
                                    attr(d, state, p, "open") ? NULL : "") == 0
               ? CTUI_WM_MARKUP_DO_CHANGED
               : CTUI_WM_MARKUP_DO_NONE;
  }
  if (named(d, e, "label")) {
    e = ctui_wm_markup_label_for(d, e);
    did->node = e;
    if (e < 0) {
      return CTUI_WM_MARKUP_DO_NONE;
    }
  }
  if (disabled(d, e)) {
    return CTUI_WM_MARKUP_DO_NONE;
  }
  const char *t = type_of(d, e);
  if (named(d, e, "select")) {
    return CTUI_WM_MARKUP_DO_CHOOSE;
  }
  if (is_field(d, e)) {
    return CTUI_WM_MARKUP_DO_TEXT;
  }
  if (named(d, e, "input") && !strcmp(t, "checkbox")) {
    return ctui_wm_markup_state_set(state, d, e, "checked",
                                    attr(d, state, e, "checked") ? NULL : "") ==
                   0
               ? CTUI_WM_MARKUP_DO_CHANGED
               : CTUI_WM_MARKUP_DO_NONE;
  }
  if (named(d, e, "input") && !strcmp(t, "radio")) {
    return radio(d, state, e);
  }
  if (!strcmp(t, "reset") && form_of(d, e) >= 0) {
    reset(d, state, form_of(d, e));
    return CTUI_WM_MARKUP_DO_CHANGED;
  }
  if (is_submit(d, e)) {
    return submit(d, state, form_of(d, e), e, did);
  }
  return CTUI_WM_MARKUP_DO_NONE;
}

void ctui_wm_markup_control_value(const CTUI_WM_MARKUP *m, int node,
                                  CTUI_BUF *out, CTUI_BUF *label) {
  const CTUI_WM_DOM *d = m->dom;
  if (!d || node <= 0 || node >= d->nnodes) {
    return;
  }
  if (named(d, node, "textarea")) {
    area_text(d, NULL, node, out);
  } else {
    const char *v = ctui_wm_dom_attr(d, node, "value");
    ctui_buf_add(out, v ? v : "", v ? strlen(v) : 0);
    ctui_buf_add(out, "", 0);
  }
  if (!label) {
    return;
  }
  /* what says what it is: a label for it, else its placeholder, its
   * aria-label, its name */
  for (int e = ctui_wm_dom_next(d, 0, 0, 0); e >= 0;
       e = ctui_wm_dom_next(d, e, 0, 0)) {
    if (named(d, e, "label") && ctui_wm_markup_label_for(d, e) == node) {
      ctui_wm_dom_text(d, e, label, 60);
      if (label->len) {
        return;
      }
    }
  }
  static const char *const says[] = {"placeholder", "aria-label", "title",
                                     "name", NULL};
  for (int i = 0; says[i]; i++) {
    const char *v = ctui_wm_dom_attr(d, node, says[i]);
    if (v && *v) {
      ctui_buf_add(label, v, strlen(v));
      ctui_buf_add(label, "", 0);
      return;
    }
  }
}

int ctui_wm_markup_control_text(const CTUI_WM_MARKUP *m, int node,
                                const char *text, CTUI_WM_MARKUP_STATE *state,
                                CTUI_WM_MARKUP_DID *did) {
  const CTUI_WM_DOM *d = m->dom;
  did->node = node;
  if (!d || node <= 0 || node >= d->nnodes || !is_field(d, node) ||
      ctui_wm_markup_state_set(state, d, node, "value", text) != 0) {
    return CTUI_WM_MARKUP_DO_NONE;
  }
  /* Enter sends the form by its first submit button, or when the field
   * is the only one in it to type in */
  int form = form_of(d, node);
  if (form < 0 || named(d, node, "textarea")) {
    return CTUI_WM_MARKUP_DO_CHANGED;
  }
  int fields = 0;
  for (int e = 0; (e = ctui_wm_dom_next(d, e, 0, 0)) >= 0;) {
    if (!owned(d, form, e)) {
      continue;
    }
    if (is_submit(d, e)) {
      return disabled(d, e) ? CTUI_WM_MARKUP_DO_CHANGED
                            : submit(d, state, form, e, did);
    }
    fields += is_field(d, e) && named(d, e, "input");
  }
  return fields == 1 ? submit(d, state, form, -1, did)
                     : CTUI_WM_MARKUP_DO_CHANGED;
}

int ctui_wm_markup_control_pick(const CTUI_WM_MARKUP *m, int link, int item,
                                CTUI_WM_MARKUP_STATE *state) {
  const CTUI_WM_DOM *d = m->dom;
  int e = ctui_wm_markup_control(m, link);
  if (!d || e <= 0 || !named(d, e, "select") || disabled(d, e)) {
    return CTUI_WM_MARKUP_DO_NONE;
  }
  int opts[CTUI_WM_MARKUP_MENU_ITEMS];
  int n = ctui_wm_markup_select_options(d, e, opts, CTUI_WM_MARKUP_MENU_ITEMS);
  if (item < 0 || item >= n) {
    return CTUI_WM_MARKUP_DO_NONE;
  }
  if (ctui_wm_dom_attr(d, e, "multiple")) {
    /* one more chosen, or one less */
    int on = attr(d, state, opts[item], "selected") != NULL;
    return ctui_wm_markup_state_set(state, d, opts[item], "selected",
                                    on ? NULL : "") == 0
               ? CTUI_WM_MARKUP_DO_CHANGED
               : CTUI_WM_MARKUP_DO_NONE;
  }
  for (int i = 0; i < n; i++) {
    if (ctui_wm_markup_state_set(state, d, opts[i], "selected",
                                 i == item ? "" : NULL) != 0) {
      return CTUI_WM_MARKUP_DO_NONE;
    }
  }
  return CTUI_WM_MARKUP_DO_CHANGED;
}
