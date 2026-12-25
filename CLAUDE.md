# Working on c-markup

HTML, CSS and markdown into lines of styled runs (README.md has the map).
It was extracted from ctui-wm's `src/markup/` on 2026-12-11 and ctui-wm
consumes it as the `c-markup/` submodule; the earlier history of every
file is in this repo's log and in ctui-wm's HISTORY.md (ctui-web's
sessions). local-llm uses it for its web tool's page text
(`cmarkup_page(..., reader=1)` then `cmarkup_plain()`).

## Rules

- **`make check` passes before a commit**: the suites under ASan+UBSan,
  then -O2, the fuzzers built, then lint. Lint has no baseline: a
  clang-tidy or cppcheck finding fails it.
- **Every parser of outside input has a fuzz case** in `fuzz/`, its seeds
  in `fuzz/seeds.py`. A change to a parser gets a few minutes of its
  fuzzer from those seeds. A fuzz crash that was a real bug gets a
  regression test. The first bytes' meanings, once given, never change:
  corpora (ctui-wm's from before the split too) outlive the code.
- **Pure: no drawing, no I/O, no network.** Fetching a page's sheets is the
  caller's (`CMARKUP_CSS_LINKED`), drawing the lines is the host's.
- **ctui is the core and only the core**: its buffers (`json/buf.h`),
  UTF-8 (`core/utf8.h`), cells' attributes (`core/cell.h`), JSON and
  base64. Never `ctui.h`, a widget or the screen; lint fails on those.
  A ctui change is made in ctui's own checkout and pushed there, then the
  submodule bumped here.
- **What the library says goes through `log.h`'s one hook**, which a host
  points at its own log; with none set nothing is formatted.
- **Names**: `cmarkup_*` functions, `CMARKUP_*` types and constants;
  headers included as `"markup/X.h"` (a host puts this repo's root on
  `-I`, and c-serve's `kit/markup.h` exists: flat names would collide).
- **Style**: ctui's (its CLAUDE.md): C11, `.clang-format` (`make format`),
  comments that say why, tests through `tests/test.h`.
- **Parameters and locals say what they hold** (`layout`, `nlines`,
  `out_len`). The same thing has the same name everywhere: `markup`, `dom`,
  `elem`, `node`, `style`, `sheet`, `lex`, `token`, `lines`, `html`. The
  colour formulas keep CSS's letters; those and the other short names are
  explained in `NAMES.md`: a new one goes there too, in plain words.
- **Commit when asked**; ctui-wm pins a commit, so a change here is
  followed by a bump there (`git -C c-markup pull`, its `make check`).
