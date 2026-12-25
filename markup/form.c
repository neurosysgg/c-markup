/* strcasecmp, strdup are POSIX, not C11 */
#define _POSIX_C_SOURCE 200809L

#include "markup/markup_internal.h"

#include "json/buf.h"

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

int cmarkup_state_edit(CMARKUP_STATE *state, const CMARKUP_DOM *dom, int op,
                       int node, const char *name, const char *value) {
  if (node <= 0 || node >= dom->nnodes ||
      dom->nodes[node].type == CMARKUP_DOM_FREE) {
    return -1;
  }

  uint32_t gen = dom->nodes[node].gen;
  name = op == CMARKUP_EDIT_ATTR && name ? name : "";
  value = op == CMARKUP_EDIT_REMOVE ? NULL : value;
  char *copy = value ? strdup(value) : NULL;

  if (value && !copy) {
    return -1;
  }

  /* an earlier one of the same goes: this one comes last */
  for (int i = 0; op != CMARKUP_EDIT_REMOVE && i < state->n; i++) {
    CMARKUP_EDIT *edit = &state->edits[i];
    if (edit->op == op && edit->node == node && edit->gen == gen &&
        !strcmp(edit->name, name)) {
      free(edit->value);
      memmove(edit, edit + 1, sizeof *edit * (size_t)(state->n - i - 1));
      state->n--;
      break;
    }
  }

  if (state->n >= state->cap) {
    int cap = state->cap > 0 ? state->cap * 2 : 8;
    CMARKUP_EDIT *grown = realloc(state->edits, (size_t)cap * sizeof *grown);

    if (!grown) {
      free(copy);
      return -1;
    }

    state->edits = grown;
    state->cap = cap;
  }

  CMARKUP_EDIT *edit = &state->edits[state->n++];
  *edit = (CMARKUP_EDIT){
      .op = op, .node = node, .gen = gen, .seq = ++state->seq, .value = copy};
  snprintf(edit->name, sizeof edit->name, "%s", name);

  return 0;
}

int cmarkup_state_set(CMARKUP_STATE *state, const CMARKUP_DOM *dom, int node,
                      const char *name, const char *value) {
  return cmarkup_state_edit(state, dom, CMARKUP_EDIT_ATTR, node, name, value);
}

void cmarkup_state_clear(CMARKUP_STATE *state) {
  for (int i = 0; i < state->n; i++) {
    free(state->edits[i].value);
  }

  free(state->edits);
  free(state->target);
  *state = (CMARKUP_STATE){0};
}

int cmarkup_state_target(CMARKUP_STATE *state, const char *frag) {
  char *decoded = NULL;
  if (frag && *frag) {
    size_t len = strlen(frag);
    decoded = malloc(len + 1);

    if (!decoded) {
      return 0;
    }

    size_t decoded_len = 0;
    for (size_t i = 0; i < len; i++) {
      if (frag[i] == '%' && i + 2 < len &&
          isxdigit((unsigned char)frag[i + 1]) &&
          isxdigit((unsigned char)frag[i + 2])) {
        char hex[3] = {frag[i + 1], frag[i + 2], '\0'};
        decoded[decoded_len++] = (char)strtol(hex, NULL, 16);
        i += 2;
      }

      else {
        decoded[decoded_len++] = frag[i];
      }
    }

    decoded[decoded_len] = '\0';
  }

  int changed = (decoded == NULL) != (state->target == NULL) ||
                (decoded && strcmp(decoded, state->target));
  free(state->target);
  state->target = decoded;

  return changed;
}

void cmarkup_state_apply(CMARKUP_DOM *dom, const CMARKUP_STATE *state) {
  /* those not made to it yet, each to the node it was made to (a slot
   * since reused isn't it) */
  for (int i = 0; state && i < state->n; i++) {
    const CMARKUP_EDIT *edit = &state->edits[i];
    int node = cmarkup_dom_deref(dom, (CMARKUP_DOM_REF){edit->node, edit->gen});

    if (edit->seq <= dom->seq || node <= 0) {
      continue;
    }

    switch (edit->op) {
    case CMARKUP_EDIT_ATTR:
      cmarkup_dom_set_attr(dom, node, edit->name, edit->value);
      break;
    case CMARKUP_EDIT_TEXT:
      cmarkup_dom_set_text(dom, node, edit->value ? edit->value : "");
      break;
    default:
      cmarkup_dom_remove(dom, node);
    }
  }

  dom->seq = state ? state->seq : dom->seq;
  int hover = state ? cmarkup_dom_deref(dom, state->hover) : -1;
  int focus = state ? cmarkup_dom_deref(dom, state->focus) : -1;

  dom->hover = hover > 0 ? hover : 0;
  dom->focus = focus > 0 ? focus : 0;
  dom->target = 0;
  const char *target = state ? state->target : NULL;

  for (int pass = 0; target && pass < 2 && !dom->target; pass++) {
    for (int elem = cmarkup_dom_next(dom, 0, 0, 0); elem >= 0;
         elem = cmarkup_dom_next(dom, elem, 0, 0)) {
      const char *value = dom->nodes[elem].type != CMARKUP_DOM_ELEM ? NULL
                          : pass == 0 ? cmarkup_dom_attr(dom, elem, "id")
                          : !strcmp(cmarkup_dom_name(dom, elem), "a")
                              ? cmarkup_dom_attr(dom, elem, "name")
                              : NULL;
      if (value && !strcmp(value, target)) {
        dom->target = elem;
        break;
      }
    }
  }
}

/* node's attribute name as state has it now: its latest edit, else the
 * tree's (made with the edits there were when it was parsed) */
static const char *attr(const CMARKUP_DOM *dom, const CMARKUP_STATE *state,
                        int node, const char *name) {
  for (int i = state ? state->n - 1 : -1; i >= 0; i--) {
    const CMARKUP_EDIT *edit = &state->edits[i];
    if (edit->op == CMARKUP_EDIT_ATTR && edit->node == node &&
        edit->gen == dom->nodes[node].gen && !strcmp(edit->name, name)) {
      return edit->value;
    }
  }

  return cmarkup_dom_attr(dom, node, name);
}

const char *cmarkup_state_attr(const CMARKUP_DOM *dom,
                               const CMARKUP_STATE *state, int node,
                               const char *name) {
  return attr(dom, state, node, name);
}

/* --- the controls' links --- */

int cmarkup_control_link(CMARKUP_MARKUP *markup, int node) {
  if (markup->nctls == markup->ctls_cap) {
    int cap = markup->ctls_cap ? markup->ctls_cap * 2 : 16;
    void *grown = realloc(markup->ctls, (size_t)cap * sizeof *markup->ctls);

    if (!grown) {
      return -1;
    }

    markup->ctls = grown;
    markup->ctls_cap = cap;
  }

  int link = cmarkup_link(markup, "", 0);
  if (link >= 0) {
    markup->ctls[markup->nctls].link = link;
    markup->ctls[markup->nctls++].node = node;
  }

  return link;
}

int cmarkup_uses_target(const CMARKUP_MARKUP *markup) {
  return markup && markup->targets;
}

/* 1 if node is elem or one of its ancestors */
static int holds(const CMARKUP_DOM *dom, int node, int elem) {
  for (; elem > 0; elem = dom->nodes[elem].parent) {
    if (elem == node) {
      return 1;
    }
  }

  return 0;
}

int cmarkup_live_moved(const CMARKUP_MARKUP *markup, int bit, int was,
                       int now) {
  if (!markup || !markup->dom || (!markup->live && !markup->live_all) ||
      was == now) {
    return 0;
  }

  if (markup->live_all & bit) {
    return 1;
  }

  if (!markup->live) {
    return 0;
  }

  const CMARKUP_DOM *dom = markup->dom;
  int nnodes = markup->dom->nnodes;

  was = was < nnodes ? was : 0;
  now = now < nnodes ? now : 0;

  /* the elements one chain has and the other hasn't: their :hover
   * (:focus-within) is what changed */
  for (int k = 0; k < 2; k++) {
    int from = k ? now : was;
    int other = k ? was : now;

    for (int elem = from; elem > 0; elem = dom->nodes[elem].parent) {
      if (holds(dom, elem, other)) {
        break;
      }

      if (elem >= markup->nlive || (markup->live[elem] & bit)) {
        return 1;
      }
    }
  }

  return 0;
}

int cmarkup_control(const CMARKUP_MARKUP *markup, int link) {
  for (int i = 0; link >= 0 && i < markup->nctls; i++) {
    if (markup->ctls[i].link == link) {
      return markup->ctls[i].node;
    }
  }

  return -1;
}

static int named(const CMARKUP_DOM *dom, int elem, const char *name) {
  return dom->nodes[elem].type == CMARKUP_DOM_ELEM &&
         !strcmp(cmarkup_dom_name(dom, elem), name);
}

/* the element whose id= is id, -1 none */
static int by_id(const CMARKUP_DOM *dom, const char *id) {
  for (int elem = id && *id ? cmarkup_dom_next(dom, 0, 0, 0) : -1; elem >= 0;
       elem = cmarkup_dom_next(dom, elem, 0, 0)) {
    const char *other_id = dom->nodes[elem].type == CMARKUP_DOM_ELEM
                               ? cmarkup_dom_attr(dom, elem, "id")
                               : NULL;
    if (other_id && !strcmp(other_id, id)) {
      return elem;
    }
  }

  return -1;
}

static int labelable(const CMARKUP_DOM *dom, int elem) {
  return named(dom, elem, "input") || named(dom, elem, "select") ||
         named(dom, elem, "textarea") || named(dom, elem, "button");
}

int cmarkup_label_for(const CMARKUP_DOM *dom, int node) {
  const char *for_id = cmarkup_dom_attr(dom, node, "for");
  if (for_id) {
    int elem = by_id(dom, for_id);
    return elem >= 0 && labelable(dom, elem) ? elem : -1;
  }

  for (int elem = node; (elem = cmarkup_dom_next(dom, elem, node, 0)) >= 0;) {
    if (labelable(dom, elem)) {
      return elem;
    }
  }

  return -1;
}

/* an input's type, lower case ("text" without one); a button's
 * ("submit" without one) */
static const char *type_of(const CMARKUP_DOM *dom, int elem) {
  const char *type = cmarkup_dom_attr(dom, elem, "type");
  static const char *const types[] = {
      "text",  "hidden", "checkbox", "radio",          "submit", "image",
      "reset", "button", "file",     "password",       "search", "email",
      "url",   "tel",    "number",   "range",          "color",  "date",
      "time",  "month",  "week",     "datetime-local", NULL};

  for (int i = 0; type && types[i]; i++) {
    if (!strcasecmp(type, types[i])) {
      return types[i];
    }
  }

  return named(dom, elem, "button") ? "submit" : "text";
}

/* a field typed into: a textarea, an input that isn't a box, a button, a
 * file or hidden */
static int is_field(const CMARKUP_DOM *dom, int elem) {
  if (named(dom, elem, "textarea")) {
    return 1;
  }

  if (!named(dom, elem, "input")) {
    return 0;
  }

  static const char *const excluded[] = {
      "hidden", "checkbox", "radio", "submit", "image", "reset",
      "button", "file",     "range", "color",  NULL};
  const char *type = type_of(dom, elem);

  for (int i = 0; excluded[i]; i++) {
    if (!strcmp(type, excluded[i])) {
      return 0;
    }
  }

  return 1;
}

static int is_submit(const CMARKUP_DOM *dom, int elem) {
  const char *type = type_of(dom, elem);
  return (named(dom, elem, "input") &&
          (!strcmp(type, "submit") || !strcmp(type, "image"))) ||
         (named(dom, elem, "button") && !strcmp(type, "submit"));
}

/* disabled itself, or in a disabled fieldset */
static int disabled(const CMARKUP_DOM *dom, int elem) {
  for (int above = elem; above > 0; above = dom->nodes[above].parent) {
    if ((above == elem || named(dom, above, "fieldset")) &&
        cmarkup_dom_attr(dom, above, "disabled")) {
      return 1;
    }
  }

  return 0;
}

/* the form control elem belongs to: its form= one, else the one it's in;
 * -1 none */
static int form_of(const CMARKUP_DOM *dom, int elem) {
  const char *form_id = cmarkup_dom_attr(dom, elem, "form");
  if (form_id) {
    int form = by_id(dom, form_id);
    return form >= 0 && named(dom, form, "form") ? form : -1;
  }

  for (int above = dom->nodes[elem].parent; above > 0;
       above = dom->nodes[above].parent) {
    if (named(dom, above, "form")) {
      return above;
    }
  }

  return -1;
}

int cmarkup_is_field(const CMARKUP_DOM *dom, int node) {
  return node > 0 && node < dom->nnodes &&
         dom->nodes[node].type == CMARKUP_DOM_ELEM && is_field(dom, node) &&
         !disabled(dom, node);
}

int cmarkup_form_of(const CMARKUP_DOM *dom, int node) {
  return node > 0 && node < dom->nnodes &&
                 dom->nodes[node].type == CMARKUP_DOM_ELEM
             ? form_of(dom, node)
             : -1;
}

void cmarkup_state_make(CMARKUP_MARKUP *markup, const CMARKUP_STATE *state) {
  if (markup && markup->dom) {
    cmarkup_state_apply(markup->dom, state);
  }
}

/* elem is one of form's controls */
static int owned(const CMARKUP_DOM *dom, int form, int elem) {
  return labelable(dom, elem) && form_of(dom, elem) == form;
}

/* --- a form sent --- */

/* text as application/x-www-form-urlencoded (a space a '+') onto buf */
static void urlencode(CTUI_BUF *buf, const char *text) {
  for (; text && *text; text++) {
    unsigned char ch = (unsigned char)*text;
    if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
        (ch >= '0' && ch <= '9') || ch == '*' || ch == '-' || ch == '.' ||
        ch == '_') {
      ctui_buf_add(buf, text, 1);
    }

    else if (ch == ' ') {
      ctui_buf_add(buf, "+", 1);
    }

    else {
      ctui_buf_printf(buf, "%%%02X", ch);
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
static void quoted(CTUI_BUF *buf, const char *text) {
  for (; *text; text++) {
    if (*text == '"') {
      ctui_buf_add(buf, "%22", 3);
    }

    else if (*text == '\r') {
      ctui_buf_add(buf, "%0D", 3);
    }

    else if (*text == '\n') {
      ctui_buf_add(buf, "%0A", 3);
    }

    else {
      ctui_buf_add(buf, text, 1);
    }
  }
}

/* an entry; file: a file input's (sent empty: there's no picking one) */
static void entry(ENC *encoded, const char *name, const char *value, int file) {
  CTUI_BUF *buf = &encoded->b;
  if (encoded->how == ENC_MULTI) {
    ctui_buf_printf(buf, "--%s\r\nContent-Disposition: form-data; name=\"",
                    encoded->boundary);
    quoted(buf, name);
    ctui_buf_add(buf, "\"", 1);

    if (file) {
      const char file_header[] = "; filename=\"\"\r\nContent-Type: "
                                 "application/octet-stream";
      ctui_buf_add(buf, file_header, sizeof file_header - 1);
    }

    ctui_buf_add(buf, "\r\n\r\n", 4);
    ctui_buf_add(buf, value, strlen(value));
    ctui_buf_add(buf, "\r\n", 2);
  }

  else if (encoded->how == ENC_TEXT) {
    ctui_buf_printf(buf, "%s=%s\r\n", name, value);
  }

  else if (!file) {
    if (buf->len) {
      ctui_buf_add(buf, "&", 1);
    }

    urlencode(buf, name);
    ctui_buf_add(buf, "=", 1);
    urlencode(buf, value);
  }
}

static void pair(ENC *encoded, const char *name, const char *value) {
  entry(encoded, name, value, 0);
}

/* a textarea's text now: its value edit, else its content */
static void area_text(const CMARKUP_DOM *dom, const CMARKUP_STATE *state,
                      int elem, CTUI_BUF *out) {
  const char *value = attr(dom, state, elem, "value");
  if (value) {
    ctui_buf_add(out, value, strlen(value));
  }

  else {
    cmarkup_dom_text(dom, elem, out, 0);
  }

  ctui_buf_add(out, "", 0);
}

int cmarkup_select_options(const CMARKUP_DOM *dom, int sel, int *options,
                           int cap) {
  int count = 0;
  for (int at = sel;
       count < cap && (at = cmarkup_dom_next(dom, at, sel, 0)) >= 0;) {
    if (named(dom, at, "option") && !cmarkup_dom_attr(dom, at, "disabled")) {
      options[count++] = at;
    }
  }

  return count;
}

/* an option's value: its value=, else its text */
static void option_pair(const CMARKUP_DOM *dom, int option, const char *name,
                        ENC *encoded) {
  const char *value = cmarkup_dom_attr(dom, option, "value");
  CTUI_BUF text = {0};

  if (!value) {
    cmarkup_dom_text(dom, option, &text, 0);
  }

  pair(encoded, name, value ? value : text.s ? text.s : "");
  free(text.s);
}

/* the select's entries: its options chosen (the first one when none is,
 * unless it's multiple) */
static void select_pairs(const CMARKUP_DOM *dom, const CMARKUP_STATE *state,
                         int elem, const char *name, ENC *encoded) {
  int options[256];
  int count = cmarkup_select_options(dom, elem, options, 256);
  int multi = cmarkup_dom_attr(dom, elem, "multiple") != NULL;
  int any = 0;

  for (int i = 0; i < count; i++) {
    if (attr(dom, state, options[i], "selected")) {
      option_pair(dom, options[i], name, encoded);
      any = 1;

      if (!multi) {
        return;
      }
    }
  }

  if (!any && !multi && count) {
    option_pair(dom, options[0], name, encoded);
  }
}

/* form's entries (sent by submitter, -1 none) onto encoded */
static void entries(const CMARKUP_DOM *dom, const CMARKUP_STATE *state,
                    int form, int submitter, ENC *encoded) {
  for (int elem = 0; (elem = cmarkup_dom_next(dom, elem, 0, 0)) >= 0;) {
    if (!owned(dom, form, elem) || disabled(dom, elem)) {
      continue;
    }

    const char *name = cmarkup_dom_attr(dom, elem, "name");
    const char *type = type_of(dom, elem);
    int image = named(dom, elem, "input") && !strcmp(type, "image");

    if (image && elem == submitter) {
      /* where it was clicked: its corner */
      CTUI_BUF key = {0};
      ctui_buf_printf(&key, "%s%sx", name ? name : "", name ? "." : "");
      pair(encoded, key.s, "0");
      key.s[key.len - 1] = 'y';
      pair(encoded, key.s, "0");
      free(key.s);
      continue;
    }

    if (!name || !*name) {
      continue;
    }

    if (named(dom, elem, "select")) {
      select_pairs(dom, state, elem, name, encoded);
    }

    else if (named(dom, elem, "textarea")) {
      CTUI_BUF area = {0};
      area_text(dom, state, elem, &area);
      pair(encoded, name, area.s ? area.s : "");
      free(area.s);
    }

    else if (named(dom, elem, "button") ||
             (named(dom, elem, "input") &&
              (!strcmp(type, "submit") || !strcmp(type, "reset") ||
               !strcmp(type, "button") || image))) {
      /* the button that sent it alone */
      if (elem == submitter && is_submit(dom, elem)) {
        const char *value = cmarkup_dom_attr(dom, elem, "value");
        pair(encoded, name, value ? value : "");
      }
    }

    else if (!strcmp(type, "checkbox") || !strcmp(type, "radio")) {
      if (attr(dom, state, elem, "checked")) {
        const char *value = cmarkup_dom_attr(dom, elem, "value");
        pair(encoded, name, value ? value : "on");
      }
    }

    else if (!strcmp(type, "file")) {
      entry(encoded, name, "", 1);
    }

    else {
      const char *value = attr(dom, state, elem, "value");
      pair(encoded, name, value ? value : "");
    }
  }
}

/* form sent by submitter (-1: by Enter in a field, none): GET / POST
 * with did->url (and a POST's body and type), NONE when there's no form */
static int submit(const CMARKUP_DOM *dom, const CMARKUP_STATE *state, int form,
                  int submitter, CMARKUP_DID *did) {
  if (form < 0) {
    return CMARKUP_DO_NONE;
  }

  const char *method =
      submitter >= 0 ? cmarkup_dom_attr(dom, submitter, "formmethod") : NULL;
  method = method ? method : cmarkup_dom_attr(dom, form, "method");
  const char *action =
      submitter >= 0 ? cmarkup_dom_attr(dom, submitter, "formaction") : NULL;

  action = action ? action : cmarkup_dom_attr(dom, form, "action");
  action = action ? action : "";
  const char *enctype =
      submitter >= 0 ? cmarkup_dom_attr(dom, submitter, "formenctype") : NULL;
  enctype = enctype ? enctype : cmarkup_dom_attr(dom, form, "enctype");
  int post = method && !strcasecmp(method, "post");
  ENC encoded = {.how = !post || !enctype ? ENC_URL
                        : !strcasecmp(enctype, "multipart/form-data")
                            ? ENC_MULTI
                        : !strcasecmp(enctype, "text/plain") ? ENC_TEXT
                                                             : ENC_URL};

  entries(dom, state, form, submitter, &encoded);
  if (encoded.how == ENC_MULTI) {
    /* the boundary from what's sent (no randomness: the same form makes
     * the same body), so it can't be in it */
    ENC urlencoded = {.how = ENC_URL};
    entries(dom, state, form, submitter, &urlencoded);
    unsigned long long hash = 0xcbf29ce484222325ULL;

    for (size_t i = 0; i < urlencoded.b.len; i++) {
      hash = (hash ^ (unsigned char)urlencoded.b.s[i]) * 0x100000001b3ULL;
    }

    free(urlencoded.b.s);
    free(encoded.b.s);
    encoded.b = (CTUI_BUF){0};
    snprintf(encoded.boundary, sizeof encoded.boundary, "----ctui-web-%016llx",
             hash);
    entries(dom, state, form, submitter, &encoded);
    ctui_buf_printf(&encoded.b, "--%s--\r\n", encoded.boundary);
  }

  /* a GET's query is the form's, the action's own (and its fragment)
   * give way; a POST keeps the action's query */
  size_t cut = strcspn(action, post ? "#" : "?#");
  ctui_buf_add(&did->url, action, cut);

  if (!post) {
    ctui_buf_add(&did->url, "?", 1);
    if (encoded.b.len) {
      ctui_buf_add(&did->url, encoded.b.s, encoded.b.len);
    }

    free(encoded.b.s);
  }

  else {
    did->body = encoded.b;
    ctui_buf_add(&did->body, "", 0);
    snprintf(did->type, sizeof did->type, "%s%s",
             encoded.how == ENC_MULTI  ? "multipart/form-data; boundary="
             : encoded.how == ENC_TEXT ? "text/plain; charset=UTF-8"
                                       : "application/x-www-form-urlencoded",
             encoded.how == ENC_MULTI ? encoded.boundary : "");
  }

  ctui_buf_add(&did->url, "", 0);
  return post ? CMARKUP_DO_POST : CMARKUP_DO_GET;
}

/* --- following a control --- */

/* the select option elem is in, -1 none */
static int select_of(const CMARKUP_DOM *dom, int elem) {
  for (int above = dom->nodes[elem].parent; above > 0;
       above = dom->nodes[above].parent) {
    if (named(dom, above, "select")) {
      return above;
    }
  }

  return -1;
}

/* form's controls back as the page had them: their edits dropped */
static void reset(const CMARKUP_DOM *dom, CMARKUP_STATE *state, int form) {
  int kept = 0;
  for (int i = 0; i < state->n; i++) {
    int elem = state->edits[i].node;
    if (elem > 0 && elem < dom->nnodes && named(dom, elem, "option")) {
      elem = select_of(dom, elem);
    }

    if (elem > 0 && elem < dom->nnodes && owned(dom, form, elem)) {
      free(state->edits[i].value);
    }

    else {
      state->edits[kept++] = state->edits[i];
    }
  }

  state->n = kept;
}

/* radio button elem chosen: the others of its group (its name, its form)
 * not */
static int radio(const CMARKUP_DOM *dom, CMARKUP_STATE *state, int elem) {
  const char *name = cmarkup_dom_attr(dom, elem, "name");
  int form = form_of(dom, elem);

  if (name && *name) {
    for (int other = 0; (other = cmarkup_dom_next(dom, other, 0, 0)) >= 0;) {
      const char *other_name = other != elem && named(dom, other, "input") &&
                                       !strcmp(type_of(dom, other), "radio")
                                   ? cmarkup_dom_attr(dom, other, "name")
                                   : NULL;
      if (other_name && !strcmp(other_name, name) &&
          form_of(dom, other) == form && attr(dom, state, other, "checked") &&
          cmarkup_state_set(state, dom, other, "checked", NULL) != 0) {
        return CMARKUP_DO_NONE;
      }
    }
  }

  return cmarkup_state_set(state, dom, elem, "checked", "") == 0
             ? CMARKUP_DO_CHANGED
             : CMARKUP_DO_NONE;
}

int cmarkup_control_do(const CMARKUP_MARKUP *markup, int link,
                       CMARKUP_STATE *state, CMARKUP_DID *did) {
  const CMARKUP_DOM *dom = markup->dom;
  int elem = cmarkup_control(markup, link);

  did->node = elem;
  if (!dom || elem <= 0 || elem >= dom->nnodes) {
    return CMARKUP_DO_NONE;
  }

  if (cmarkup_widget(dom, elem)) {
    return cmarkup_widget_do(dom, state, elem);
  }

  if (named(dom, elem, "summary")) {
    int details = dom->nodes[elem].parent;
    if (details <= 0 || !named(dom, details, "details")) {
      return CMARKUP_DO_NONE;
    }

    return cmarkup_state_set(state, dom, details, "open",
                             attr(dom, state, details, "open") ? NULL : "") == 0
               ? CMARKUP_DO_CHANGED
               : CMARKUP_DO_NONE;
  }

  if (named(dom, elem, "label")) {
    elem = cmarkup_label_for(dom, elem);
    did->node = elem;

    if (elem < 0) {
      return CMARKUP_DO_NONE;
    }
  }

  if (disabled(dom, elem)) {
    return CMARKUP_DO_NONE;
  }

  const char *type = type_of(dom, elem);
  if (named(dom, elem, "select")) {
    return CMARKUP_DO_CHOOSE;
  }

  if (is_field(dom, elem)) {
    return CMARKUP_DO_TEXT;
  }

  if (named(dom, elem, "input") && !strcmp(type, "checkbox")) {
    return cmarkup_state_set(state, dom, elem, "checked",
                             attr(dom, state, elem, "checked") ? NULL : "") == 0
               ? CMARKUP_DO_CHANGED
               : CMARKUP_DO_NONE;
  }

  if (named(dom, elem, "input") && !strcmp(type, "radio")) {
    return radio(dom, state, elem);
  }

  if (!strcmp(type, "reset") && form_of(dom, elem) >= 0) {
    reset(dom, state, form_of(dom, elem));
    return CMARKUP_DO_CHANGED;
  }

  if (is_submit(dom, elem)) {
    return submit(dom, state, form_of(dom, elem), elem, did);
  }

  return CMARKUP_DO_NONE;
}

void cmarkup_control_value(const CMARKUP_MARKUP *markup, int node,
                           CTUI_BUF *out, CTUI_BUF *label) {
  const CMARKUP_DOM *dom = markup->dom;
  if (!dom || node <= 0 || node >= dom->nnodes) {
    return;
  }

  if (named(dom, node, "textarea")) {
    area_text(dom, NULL, node, out);
  }

  else {
    const char *value = cmarkup_dom_attr(dom, node, "value");
    ctui_buf_add(out, value ? value : "", value ? strlen(value) : 0);
    ctui_buf_add(out, "", 0);
  }

  if (!label) {
    return;
  }

  /* what says what it is: a label for it, else its placeholder, its
   * aria-label, its name */
  for (int elem = cmarkup_dom_next(dom, 0, 0, 0); elem >= 0;
       elem = cmarkup_dom_next(dom, elem, 0, 0)) {
    if (named(dom, elem, "label") && cmarkup_label_for(dom, elem) == node) {
      cmarkup_dom_text(dom, elem, label, 60);
      if (label->len) {
        return;
      }
    }
  }

  static const char *const says[] = {"placeholder", "aria-label", "title",
                                     "name", NULL};
  for (int i = 0; says[i]; i++) {
    const char *value = cmarkup_dom_attr(dom, node, says[i]);
    if (value && *value) {
      ctui_buf_add(label, value, strlen(value));
      ctui_buf_add(label, "", 0);
      return;
    }
  }
}

int cmarkup_control_text(const CMARKUP_MARKUP *markup, int node,
                         const char *text, CMARKUP_STATE *state,
                         CMARKUP_DID *did) {
  const CMARKUP_DOM *dom = markup->dom;
  did->node = node;

  if (!dom || node <= 0 || node >= dom->nnodes || !is_field(dom, node) ||
      cmarkup_state_set(state, dom, node, "value", text) != 0) {
    return CMARKUP_DO_NONE;
  }

  /* Enter sends the form by its first submit button, or when the field
   * is the only one in it to type in */
  int form = form_of(dom, node);
  if (form < 0 || named(dom, node, "textarea")) {
    return CMARKUP_DO_CHANGED;
  }

  int fields = 0;
  for (int elem = 0; (elem = cmarkup_dom_next(dom, elem, 0, 0)) >= 0;) {
    if (!owned(dom, form, elem)) {
      continue;
    }

    if (is_submit(dom, elem)) {
      return disabled(dom, elem) ? CMARKUP_DO_CHANGED
                                 : submit(dom, state, form, elem, did);
    }

    fields += is_field(dom, elem) && named(dom, elem, "input");
  }

  return fields == 1 ? submit(dom, state, form, -1, did) : CMARKUP_DO_CHANGED;
}

int cmarkup_control_pick(const CMARKUP_MARKUP *markup, int link, int item,
                         CMARKUP_STATE *state) {
  const CMARKUP_DOM *dom = markup->dom;
  int elem = cmarkup_control(markup, link);

  if (!dom || elem <= 0 || !named(dom, elem, "select") || disabled(dom, elem)) {
    return CMARKUP_DO_NONE;
  }

  int options[CMARKUP_MENU_ITEMS];
  int count = cmarkup_select_options(dom, elem, options, CMARKUP_MENU_ITEMS);

  if (item < 0 || item >= count) {
    return CMARKUP_DO_NONE;
  }

  if (cmarkup_dom_attr(dom, elem, "multiple")) {
    /* one more chosen, or one less */
    int on = attr(dom, state, options[item], "selected") != NULL;
    return cmarkup_state_set(state, dom, options[item], "selected",
                             on ? NULL : "") == 0
               ? CMARKUP_DO_CHANGED
               : CMARKUP_DO_NONE;
  }

  for (int i = 0; i < count; i++) {
    if (cmarkup_state_set(state, dom, options[i], "selected",
                          i == item ? "" : NULL) != 0) {
      return CMARKUP_DO_NONE;
    }
  }

  return CMARKUP_DO_CHANGED;
}
