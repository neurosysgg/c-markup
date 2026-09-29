#ifndef CTUI_WM_MARKUP_XML_H
#define CTUI_WM_MARKUP_XML_H

#include "base/json.h"

#include <stddef.h>

/* A lenient pull reader for XML from the net (feeds, OPML): tags, text
 * and CDATA one token at a time, pointing into the document (nothing
 * copied). Comments, doctypes and processing instructions are skipped
 * (the declaration's encoding is kept); names are as written, prefix and
 * all ("media:content"); nothing is checked for balance, a '<' that
 * starts no tag is text. Pure: the tests and the fuzzer take it as is. */

enum {
  CTUI_WM_XML_END = 0,
  CTUI_WM_XML_OPEN,  /* <name attrs> or <name attrs/> (self) */
  CTUI_WM_XML_CLOSE, /* </name> */
  CTUI_WM_XML_TEXT,  /* text as written (its entities not decoded) */
  CTUI_WM_XML_CDATA, /* <![CDATA[...]]>'s inside, raw */
};

typedef struct {
  const char *s;
  size_t n, at; /* the document, and where the next token starts */
  /* the token read last: */
  int type;
  size_t tok_at;    /* where it started */
  const char *name; /* OPEN, CLOSE */
  size_t name_len;
  const char *attrs; /* OPEN: the attributes as written */
  size_t attrs_len;
  int self;         /* OPEN: <x/>, no CLOSE follows */
  const char *text; /* TEXT, CDATA */
  size_t text_len;
  char encoding[32]; /* <?xml ... encoding="..."?>, "" if none came */
} CTUI_WM_XML;

void ctui_wm_xml_init(CTUI_WM_XML *x, const char *s, size_t n);
/* the next token: its type, CTUI_WM_XML_END at the end */
int ctui_wm_xml_next(CTUI_WM_XML *x);

/* 1 if the token's name is name (any case) */
int ctui_wm_xml_is(const CTUI_WM_XML *x, const char *name);
/* the OPEN token's attribute name (any case): 1 with its value as
 * written (entities not decoded) in *v / *len, or 0 */
int ctui_wm_xml_attr(const CTUI_WM_XML *x, const char *name, const char **v,
                     size_t *len);

/* s[0..n) with its entities decoded, appended to b */
void ctui_wm_xml_unescape(const char *s, size_t n, CTUI_WM_BUF *b);

/* after an OPEN: the element's content appended to b, read up to its
 * CLOSE (the next </name> of the same name as deep as it opened: stray
 * tags inside don't matter). raw = 0: its text only (entities decoded,
 * CDATA as is, tags dropped); raw = 1: every byte between the tags as
 * written (XHTML content). A self-closing OPEN has none. */
void ctui_wm_xml_content(CTUI_WM_XML *x, int raw, CTUI_WM_BUF *b);
/* after an OPEN: everything up to its CLOSE skipped */
void ctui_wm_xml_skip(CTUI_WM_XML *x);

#endif
