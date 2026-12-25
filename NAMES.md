# The short names, in plain words

Most names here say what they hold (`layout`, `nlines`, `child_width`). Some
stay short: the letters inside the colour formulas, so that a formula can be
held against the standard it comes from; the words of HTML and CSS
themselves; and the fields of the structs, which other repos use. This page
says what those are.

- [All over](#all-over)
- [Sizes](#sizes)
- [Colours](#colours)
- [The document (`dom.h`)](#the-document-domh)
- [CSS](#css)
- [Blocks and lines](#blocks-and-lines)
- [Grids and tables](#grids-and-tables)
- [One letter, several meanings](#one-letter-several-meanings)

## All over

| Name | What it is |
|---|---|
| `CMARKUP_`, `cmarkup_` | the library's prefix |
| `MU_` | "markup": types and constants only this library sees |
| `g_...` | one for the whole file, not a function's own |
| `n...` (`nlines`, `nkids`) | how many of them |
| `..._cap`, `cap` | how many there's room for |
| `off`, `len` | where a piece of text starts, and its length |
| `[a..b)` in a comment | from `a` up to `b`, `b` itself not in it |
| `rc` | a function's result: 0 went well, -1 didn't |
| `i` `j` `k`, `r` `c` | loop counters; `r` is a run or a row, `c` a column |
| `buf`, `cur` | a buffer; the place being read |
| `ch` | a character |
| `ap` | a printf-like function's arguments |
| `ctx` | what a callback is handed back untouched |

## Sizes

The library counts in a terminal's cells; web pages count in pixels.

| Name | What it is |
|---|---|
| `px` | pixels. A cell counts as 8 x 16 of them for a page's CSS |
| `w`, `h` | width and height |
| `pct` | a percentage, or a flag that the number beside it is one |
| `em` | a length relative to the text's size |
| `nat`, natural | how wide something is with nothing wrapped |
| `lo`, `hi` | the least and the most something may be |
| `avail`, `room` | the width there is; what is left of it |
| `g_cw`, `g_ch` | the real cell's width and height in pixels, for pictures |

## Colours

| Name | What it is |
|---|---|
| `rgb` | a colour in one number: `0xRRGGBB` |
| `r` `g` `b` | its red, green and blue: 0 to 1 in the formulas, 0 to 255 elsewhere |
| `alpha` | how opaque it is: 0 not there, 255 solid |
| `h` `s` `l` | hue (the angle on the colour wheel), saturation (how strong), lightness |
| `n`, `k`, `a`, `m` in `hsl_channel()` | CSS's own formula: `n` picks red, green or blue, `k` is where it is on the wheel, `a` how far it may swing round `l`, `m` how far it does |
| `w` `b` in `hwb()` | how much white, how much black is mixed in |
| `L` `a` `b` in `from_oklab()` | lightness, green to red, blue to yellow, spaced as the eye sees them |
| `l` `m` `s` there | what the eye's three kinds of cones get (long, medium, short waves) |
| `x` in `srgb_gamma()`, `clamp01()` | the number being converted |
| luma | how light a colour looks |
| chroma | how far it is from grey |
| `ink`, paper | the text's colour, the background's |
| `fg`, `bg` | the same, foreground and background |
| `hue` as a field | which of the terminal's colours comes nearest (`CMARKUP_CSS_HUE_...`) |

## The document (`dom.h`)

| Name | What it is |
|---|---|
| DOM, `dom` | the page as a tree of nodes |
| node | an element or a text, as its number in the tree |
| `elem`, `el` | an element. In `reader.c` an `EL` is one with its score |
| `record` | the struct behind a node's number |
| `raw` | as written: entities (`&amp;`) not decoded |
| `gen` | how often a node's place was used anew, so that an old reference is noticed |
| `seq` | a counter that tells one state from the next |
| `ctl` | a form control: a field, a button, a check box |
| `a` `p` `ul` `li` `br` `hr` `img` `svg` `alt` `ref` `sub` `sup` | mostly HTML's own words: link, paragraph, lists, line break, rule, picture, drawing, a picture's text, a reference, text set low or high |

## CSS

| Name | What it is |
|---|---|
| sheet | a style sheet |
| cascade | working out which rule wins for each element |
| `lex`, `token` | the reader of CSS text and the piece it read last |
| `v`, `num`, `unit` of a token | its text; its number; what comes after that (`px`) |
| `sel` | a selector: which elements a rule is for. A list of `x` (`SEL_COMPLEX`: `ul > li.on`) made of `c` (compounds: `li.on`) made of `s` (simple ones: `.on`). In `form.c` it is a `<select>` |
| `pc`, `pe` | a pseudo-class (`:hover`), a pseudo-element (`::before`) |
| `comb`, `rel` | how two compounds relate: inside, right inside, after |
| `spec` | specificity: how exact a selector is; the more exact one wins |
| `decl`, `prop` | a declaration (`color: red`), its property |
| `ua` | the user agent's sheet: what a browser does with no sheet at all |
| `VAR`, `var()` | a value the page named itself (`--accent`) |
| `IR` | a rule in the index the cascade looks rules up in |
| `CX` | what `cascade.c`, or `box.c`, carries from function to function |
| `MQ` | a media query (`@media`): what screen a rule is for |
| `ws` | white space |

## Blocks and lines

| Name | What it is |
|---|---|
| `MU_NODE` | a block of the page: a paragraph, a list, a table |
| `kids` | the blocks inside it |
| leaf | a block that holds text and no other blocks |
| span | a piece of a leaf's text in one style |
| run | the same once it's laid out on a line |
| line, `li` | a line on the screen; `li` its number (in `dom.c` it's HTML's list item) |
| `out` | what is being laid out into |
| `sub` | a piece laid out on its own, then copied into `out` |
| frame | a border or picture the host draws itself |
| chip | a small box that stays inside its line, like a badge |
| `boxed` | whether a block has padding, a border or a width of its own |
| `flush` | an edge drawn along the outside of its cells |
| `gap` | the space between two things |

## Grids and tables

| Name | What it is |
|---|---|
| track | a grid's column or row |
| `fr` | a share of the room left over: two columns of `1fr` get half each |
| `GI` | an item in a grid |
| `c0`, `cs` | its first column; how many it covers (`cs`: a table's cell) |
| `r0`, `r1` | a cell's first and last row |
| `n`, `at` | the block it is; its place in the document |

## One letter, several meanings

The file tells which:

| Name | In `color.c` | Elsewhere |
|---|---|---|
| `a` | the swing of a hue, or green to red | in `:nth-child(an+b)`, the step |
| `b` | blue, black, or blue to yellow | the `b` of `an+b` |
| `h` | hue | height |
| `w` | white | width |
| `l` | lightness, or the long waves | |
| `m` | the medium waves | as a field, the document being made or laid out; in `box.c` the screen |
| `n` | which channel | as a field, a count or a block |
| `x` | a number to convert | as a field, a selector's parts |
