# c-markup

HTML, CSS and markdown laid out into lines of styled runs, in C11: an
element tree (`markup/dom.h`), CSS parsed, matched and cascaded
(`markup/css.h`), HTML, markdown and plain text into one block model, a
web page's reader mode, and the layout at a width in terminal cells
(boxes, floats, tables, flex and grid, wrapping). What comes out is lines
of runs, each with its role, attributes and colour hints; drawing them is
the host's. It was taken out of ctui-wm's `src/markup/` on 2026-12-11
with its history; ctui-web, ctui-feeds, ctui-files and ctui-mail draw it
there (ctui-wm's `src/markup/view.c`).

```c
#include "markup/markup.h"

CMARKUP_MARKUP *markup = cmarkup_page(html, len, /*reader=*/1, NULL, NULL);
CMARKUP_LINES lines = {0};
cmarkup_layout(markup, 80, &lines);
CTUI_BUF text = {0};
cmarkup_plain(&lines, &text); /* headings marked, links numbered and listed */
cmarkup_lines_free(&lines);
cmarkup_free(markup);
```

It is written on [ctui](https://github.com/neurosysgg/ctui)'s core (its
buffers, UTF-8 clusters and JSON), vendored as the `ctui/` submodule; none
of ctui's terminal comes along. A host compiles `markup/*.c` into itself
with `-I.` (headers are included as `"markup/X.h"`) and ctui's
`src/` on its include path, and points the log hook (`markup/log.h`) at
its own log: unset, the library says nothing.

`NAMES.md` says in plain words what the short names in the code are.

## Building

```sh
git submodule update --init
make -j$(nproc)          # build/O2/libcmarkup.a and ctui's core as libctui-core.a
make test                # the suites (T=css for one)
make SAN=1 test          # under ASan + UBSan
make FUZZ=1 fuzz         # the fuzzers (clang): build/O2-fuzz/bin/fuzz-NAME
fuzz/seeds.py DIR NAME   # a fuzzer's seeds (css, dom, markup, source)
make lint                # clang-format, clang-tidy, cppcheck
make check               # all of the above: the gate before a commit
make CTUI_DIR=../ctui    # against a ctui checkout
```

MIT licensed (LICENSE).
