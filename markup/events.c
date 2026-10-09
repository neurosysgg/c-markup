/* A tree's listeners and events told up it (dom.h's events): what a
 * script host will stand on, C's for now. */
#include "markup/dom.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
  CTUI_WM_DOM_REF at; /* the node it listens on (a removed one's dead) */
  char type[16];
  CTUI_WM_DOM_LISTENER fn;
  void *ctx;
  int dead; /* unlistened while an event went up: dropped after it */
} EAR;

struct CTUI_WM_DOM_EARS {
  EAR *e;
  int n, cap;
  int busy; /* dispatches going on (a listener can dispatch too) */
};

/* deeper than this, an event stops going up (a tree is no deeper) */
#define EV_MAX_PATH 300

static int same(const EAR *x, CTUI_WM_DOM_REF at, const char *type,
                CTUI_WM_DOM_LISTENER fn, void *ctx) {
  return !x->dead && x->at.node == at.node && x->at.gen == at.gen &&
         x->fn == fn && x->ctx == ctx && !strcmp(x->type, type);
}

int ctui_wm_dom_listen(CTUI_WM_DOM *d, int node, const char *type,
                       CTUI_WM_DOM_LISTENER fn, void *ctx) {
  CTUI_WM_DOM_REF at = ctui_wm_dom_ref(d, node);
  if (!fn || !type || !*type || strlen(type) >= sizeof((EAR){0}).type ||
      ctui_wm_dom_deref(d, at) != node) {
    return -1;
  }
  if (!d->ears && !(d->ears = calloc(1, sizeof *d->ears))) {
    return -1;
  }
  struct CTUI_WM_DOM_EARS *s = d->ears;
  for (int i = 0; i < s->n; i++) {
    if (same(&s->e[i], at, type, fn, ctx)) {
      return 0;
    }
  }
  if (s->n == s->cap) {
    int cap = s->cap ? s->cap * 2 : 8;
    EAR *e = realloc(s->e, sizeof *e * (size_t)cap);
    if (!e) {
      return -1;
    }
    s->e = e;
    s->cap = cap;
  }
  EAR *x = &s->e[s->n++];
  *x = (EAR){.at = at, .fn = fn, .ctx = ctx};
  strcpy(x->type, type);
  return 0;
}

/* the dead ones (and those on removed nodes) dropped, when nothing goes
 * up the tree */
static void sweep(CTUI_WM_DOM *d) {
  struct CTUI_WM_DOM_EARS *s = d->ears;
  if (!s || s->busy) {
    return;
  }
  int k = 0;
  for (int i = 0; i < s->n; i++) {
    if (!s->e[i].dead && ctui_wm_dom_deref(d, s->e[i].at) >= 0) {
      s->e[k++] = s->e[i];
    }
  }
  s->n = k;
}

void ctui_wm_dom_unlisten(CTUI_WM_DOM *d, int node, const char *type,
                          CTUI_WM_DOM_LISTENER fn, void *ctx) {
  struct CTUI_WM_DOM_EARS *s = d->ears;
  CTUI_WM_DOM_REF at = ctui_wm_dom_ref(d, node);
  for (int i = 0; s && i < s->n; i++) {
    if (same(&s->e[i], at, type, fn, ctx)) {
      s->e[i].dead = 1;
    }
  }
  sweep(d);
}

int ctui_wm_dom_heard_at(const CTUI_WM_DOM *d, int node, const char *type) {
  const struct CTUI_WM_DOM_EARS *s = d->ears;
  for (int i = 0; s && i < s->n; i++) {
    if (!s->e[i].dead && s->e[i].at.node == node &&
        !strcmp(s->e[i].type, type) &&
        ctui_wm_dom_deref(d, s->e[i].at) == node) {
      return 1;
    }
  }
  return 0;
}

int ctui_wm_dom_heard(const CTUI_WM_DOM *d, const char *type) {
  const struct CTUI_WM_DOM_EARS *s = d->ears;
  for (int i = 0; s && i < s->n; i++) {
    if (!s->e[i].dead && !strcmp(s->e[i].type, type) &&
        ctui_wm_dom_deref(d, s->e[i].at) >= 0) {
      return 1;
    }
  }
  return 0;
}

/* a type heard only where it happened, as the web has it (prelude.js's
 * FLAT says the same to scripts) */
static int flat(const char *type) {
  static const char *const FLAT[] = {"focus",      "blur",   "load",
                                     "unload",     "scroll", "mouseenter",
                                     "mouseleave", NULL};
  for (int i = 0; FLAT[i]; i++) {
    if (!strcmp(type, FLAT[i])) {
      return 1;
    }
  }
  return 0;
}

int ctui_wm_dom_dispatch(CTUI_WM_DOM *d, CTUI_WM_DOM_EVENT *ev) {
  struct CTUI_WM_DOM_EARS *s = d->ears;
  if (!s || ev->target < 0 || ev->target >= d->nnodes ||
      d->nodes[ev->target].type == CTUI_WM_DOM_FREE) {
    return !ev->cancel;
  }
  static unsigned serial; /* the process's events (frames' documents too) */
  ev->serial = ++serial ? serial : ++serial;
  /* the way up, taken before anyone hears it */
  CTUI_WM_DOM_REF path[EV_MAX_PATH];
  int np = 0;
  int up = !flat(ev->type);
  for (int n = ev->target; n >= 0 && np < EV_MAX_PATH;
       n = up ? d->nodes[n].parent : -1) {
    path[np++] = ctui_wm_dom_ref(d, n);
  }
  s->busy++;
  for (int k = 0; k < np && !ev->stop; k++) {
    int node = ctui_wm_dom_deref(d, path[k]);
    if (node < 0) {
      continue;
    }
    ev->node = node;
    /* those listening when it got here (one added now hears the next) */
    int n = s->n;
    for (int i = 0; i < n; i++) {
      EAR x = d->ears->e[i];
      if (!x.dead && x.at.node == node && x.at.gen == path[k].gen &&
          !strcmp(x.type, ev->type)) {
        x.fn(x.ctx, d, ev);
      }
    }
  }
  s->busy--;
  sweep(d);
  return !ev->cancel;
}

void ctui_wm_dom_ears_free(CTUI_WM_DOM *d) {
  if (d->ears) {
    free(d->ears->e);
    free(d->ears);
    d->ears = NULL;
  }
}
