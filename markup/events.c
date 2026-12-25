/* A tree's listeners and events told up it (dom.h's events): what a
 * script host will stand on, C's for now. */
#include "markup/dom.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
  CMARKUP_DOM_REF at; /* the node it listens on (a removed one's dead) */
  char type[16];
  CMARKUP_DOM_LISTENER fn;
  void *ctx;
  int dead; /* unlistened while an event went up: dropped after it */
} EAR;

struct CMARKUP_DOM_EARS {
  EAR *e;
  int n, cap;
  int busy; /* dispatches going on (a listener can dispatch too) */
};

/* deeper than this, an event stops going up (a tree is no deeper) */
#define EV_MAX_PATH 300

static int same(const EAR *ear, CMARKUP_DOM_REF at, const char *type,
                CMARKUP_DOM_LISTENER fn, void *ctx) {
  return !ear->dead && ear->at.node == at.node && ear->at.gen == at.gen &&
         ear->fn == fn && ear->ctx == ctx && !strcmp(ear->type, type);
}

int cmarkup_dom_listen(CMARKUP_DOM *dom, int node, const char *type,
                       CMARKUP_DOM_LISTENER fn, void *ctx) {
  CMARKUP_DOM_REF at = cmarkup_dom_ref(dom, node);
  if (!fn || !type || !*type || strlen(type) >= sizeof((EAR){0}).type ||
      cmarkup_dom_deref(dom, at) != node) {
    return -1;
  }

  if (!dom->ears && !(dom->ears = calloc(1, sizeof *dom->ears))) {
    return -1;
  }

  struct CMARKUP_DOM_EARS *ears = dom->ears;
  for (int i = 0; i < ears->n; i++) {
    if (same(&ears->e[i], at, type, fn, ctx)) {
      return 0;
    }
  }

  if (ears->n == ears->cap) {
    int cap = ears->cap ? ears->cap * 2 : 8;
    EAR *grown = realloc(ears->e, sizeof *grown * (size_t)cap);

    if (!grown) {
      return -1;
    }

    ears->e = grown;
    ears->cap = cap;
  }

  EAR *ear = &ears->e[ears->n++];
  *ear = (EAR){.at = at, .fn = fn, .ctx = ctx};
  strcpy(ear->type, type);

  return 0;
}

/* the dead ones (and those on removed nodes) dropped, when nothing goes
 * up the tree */
static void sweep(CMARKUP_DOM *dom) {
  struct CMARKUP_DOM_EARS *ears = dom->ears;
  if (!ears || ears->busy) {
    return;
  }

  int kept = 0;
  for (int i = 0; i < ears->n; i++) {
    if (!ears->e[i].dead && cmarkup_dom_deref(dom, ears->e[i].at) >= 0) {
      ears->e[kept++] = ears->e[i];
    }
  }

  ears->n = kept;
}

void cmarkup_dom_unlisten(CMARKUP_DOM *dom, int node, const char *type,
                          CMARKUP_DOM_LISTENER fn, void *ctx) {
  struct CMARKUP_DOM_EARS *ears = dom->ears;
  CMARKUP_DOM_REF at = cmarkup_dom_ref(dom, node);

  for (int i = 0; ears && i < ears->n; i++) {
    if (same(&ears->e[i], at, type, fn, ctx)) {
      ears->e[i].dead = 1;
    }
  }

  sweep(dom);
}

int cmarkup_dom_heard_at(const CMARKUP_DOM *dom, int node, const char *type) {
  const struct CMARKUP_DOM_EARS *ears = dom->ears;
  for (int i = 0; ears && i < ears->n; i++) {
    if (!ears->e[i].dead && ears->e[i].at.node == node &&
        !strcmp(ears->e[i].type, type) &&
        cmarkup_dom_deref(dom, ears->e[i].at) == node) {
      return 1;
    }
  }

  return 0;
}

int cmarkup_dom_heard(const CMARKUP_DOM *dom, const char *type) {
  const struct CMARKUP_DOM_EARS *ears = dom->ears;
  for (int i = 0; ears && i < ears->n; i++) {
    if (!ears->e[i].dead && !strcmp(ears->e[i].type, type) &&
        cmarkup_dom_deref(dom, ears->e[i].at) >= 0) {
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

int cmarkup_dom_dispatch(CMARKUP_DOM *dom, CMARKUP_DOM_EVENT *event) {
  struct CMARKUP_DOM_EARS *ears = dom->ears;
  if (!ears || event->target < 0 || event->target >= dom->nnodes ||
      dom->nodes[event->target].type == CMARKUP_DOM_FREE) {
    return !event->cancel;
  }

  static unsigned serial; /* the process's events (frames' documents too) */
  event->serial = ++serial ? serial : ++serial;
  /* the way up, taken before anyone hears it */
  CMARKUP_DOM_REF path[EV_MAX_PATH];
  int path_len = 0;
  int bubbles = !flat(event->type);

  for (int at = event->target; at >= 0 && path_len < EV_MAX_PATH;
       at = bubbles ? dom->nodes[at].parent : -1) {
    path[path_len++] = cmarkup_dom_ref(dom, at);
  }

  ears->busy++;
  for (int k = 0; k < path_len && !event->stop; k++) {
    int node = cmarkup_dom_deref(dom, path[k]);
    if (node < 0) {
      continue;
    }

    event->node = node;
    /* those listening when it got here (one added now hears the next) */
    int listening = ears->n;

    for (int i = 0; i < listening; i++) {
      EAR ear = dom->ears->e[i];
      if (!ear.dead && ear.at.node == node && ear.at.gen == path[k].gen &&
          !strcmp(ear.type, event->type)) {
        ear.fn(ear.ctx, dom, event);
      }
    }
  }

  ears->busy--;
  sweep(dom);
  return !event->cancel;
}

void cmarkup_dom_ears_free(CMARKUP_DOM *dom) {
  if (dom->ears) {
    free(dom->ears->e);
    free(dom->ears);
    dom->ears = NULL;
  }
}
