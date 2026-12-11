#!/usr/bin/env python3
"""The fuzzers' seeds: fuzz/seeds.py DIR NAME writes fuzz-NAME's into DIR
(made if missing), one file per seed. libFuzzer starts from them and grows
DIR as it finds more:

    fuzz/seeds.py build/corpus-css css && build/O2-fuzz/bin/fuzz-css build/corpus-css

NAME is css (the element tree, selectors matched, the cascade), dom (the
tree edited, events, the page made again and laid out), markup (markdown,
HTML and plain text laid out at a width) or source (View Source: HTML /
CSS / plain text coloured and laid out). Carried over from ctui-wm's
tools/fuzz.py, inputs and first bytes unchanged, so its corpora still
read the same."""
import glob
import hashlib
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NAMES = ("css", "dom", "markup", "source")


def read(path, cap=1 << 16):
    try:
        with open(path, "rb") as f:
            return f.read(cap)
    except OSError:
        return b""


def seeds(name):
    if name == "css":
        pages = sorted(glob.glob(os.path.join(ROOT, "tests", "data", "pages",
                                              "*.html")))
        sels = [b"p", b"div > p:first-child", b"a[href^='http' i]",
                b":is(h1, h2):has(+ p)", b"li:nth-child(2n+1 of .x)",
                b"*:not(:empty) ~ span", b"p:contains(the)", b"#a .b[c|=d]",
                b"::before", b":root > * > *"]
        sheet = (b"\0:root{--a:none} .x{display:var(--a,block)} p::before{"
                 b"content:'>' attr(id)} @media (max-width:700px){li{font:"
                 b"bold 12px/2 monospace}} .x{&>li{visibility:hidden} & + *{"
                 b"opacity:0}} @supports not (a:b){*{clip-path:inset(50%)}}"
                 b"#a{position:absolute;left:-9999px;clip:rect(0,0,0,0)}"
                 b"ul{list-style:none;white-space:pre-line} @font-face{x:y}")
        return ([s + b"\0" + read(f) for s in sels[:3] for f in pages] +
                [s + b"\0<ul class=x><li id=a>1<li class=x>2<li>3</ul>"
                 b"<h1>T</h1><p>the p<span>s</span><div c=d-e><p>q</div>"
                 b"<svg><title>t</title><path/></svg><table><tr><td>c"
                 b"<style>td{text-transform:uppercase}</style>" + sheet
                 for s in sels] +
                [b"p\0<link rel=stylesheet href=a.css><style>p{x:y}</style>"
                 b"<link rel='alternate stylesheet' href=b><link rel=stylesheet"
                 b" media=print href=c><link REL=StyleSheet href=d disabled>"
                 b"<p class=x>t" + sheet] +
                [b"q\0<link rel=stylesheet href=a.css><style>@import 'b'"
                 b";</style><p><q>a<q>b</q></q>\0@charset 'x';@import url("
                 b"a.css) layer(l) supports(display:grid) screen;@import "
                 b"'c' supports(not (a:b));@import 'd' print;q{quotes:'<' '>'"
                 b" '(' ')'} p{quotes:none} q::after{content:close-quote "
                 b"no-open-quote} @import 'late';"] +
                [b"li\0<body text=336699 bgcolor=#fff><font color=red>r"
                 b"</font><ol><li>a<ol><li>b</ol><li class=s>c</ol><pre>"
                 b"<span class=k>k</span> x</pre><h2>h</h2>\0body{color:"
                 b"#24292f;background:url(x) linear-gradient(red,blue)} .k{"
                 b"color:oklch(60% .2 30 / .5)} li{color:rgb(10 200 30 / 50%)"
                 b";background-color:hsl(120deg 50% 20%)} p{color:light-dark("
                 b"#000,#fff)} ol{counter-reset:item 2 x;list-style:none} "
                 b"li::before{counter-increment:item -1;content:counters("
                 b"item,'.',upper-roman) counter(x,lower-alpha)} .s{"
                 b"counter-set:item 9} h2::before{counter-increment:h;"
                 b"content:counter(h,decimal-leading-zero) counter(h,disc)}"
                 b"pre{color:hwb(200 10% 10%)} i{color:#abcd;background:#1234}"] +
                [b"https://www.x.test/a/b?c=1#d\0<p class=c>t<i>u</i>\0"
                 b"@-moz-document domain(x.test), url(\"https://x\"){p{"
                 b"color:red}}@-moz-document regexp(\"https?://(?:www\\\\.)?"
                 b"x\\\\.test/\\\\w+/[^/]*?\\\\?c=\\\\d#.*\"){i{color:blue}"
                 b"}@document url-prefix('\\68 ttps://'),regexp('(?=x)'){.c"
                 b"{x:y}}@media screen{@-moz-document domain(test){p{z:w}}}"
                 b"a{b:c}"])
    if name == "source":
        pages = sorted(glob.glob(os.path.join(ROOT, "tests", "data", "pages",
                                              "*.html")))
        return ([bytes([1 | 60 << 2]) + read(f) for f in pages] +
                [bytes([1 | 10 << 2]) + b"<!DOCTYPE html><!-- c --><p a=b "
                 b"c='d' e>x &amp; y<style>.a,#b{c:d!important;e:1px #fff}"
                 b"@media x{p{q:r}}/* z */</style><script>a<b</script><a "
                 b"href='x",
                 bytes([2 | 30 << 2]) + b"@import url(a.css);a{b:c;d:e f}"
                 b"@font-face{x:y}@keyframes k{from{a:b}}/* c */ p{&:hover"
                 b"{x:y}}",
                 bytes([0 | 5 << 2]) + b"plain\ttext\r\nlines  here"])
    if name == "dom":
        pages = sorted(glob.glob(os.path.join(ROOT, "tests", "data", "pages",
                                              "*.html")))
        ops = bytes([12, 0, 3, 0, 1, 10, 0, 0, 2, 13, 14, 255, 2, 12, 4, 255,
                     6, 4, 0, 1, 5, 4, 9, 0, 3, 5, 0, 0, 2, 5, 1, 255,
                     4, 6, 0, 0, 7, 3, 2, 4, 7, 4, 1, 0, 6, 2, 1, 6, 0])
        return ([ops + read(f) for f in pages] +
                [ops + b"<style>.a{color:red}</style><div class=a><p>x<b>y"
                 b"</b></p><ul><li>1<li>2</ul></div><details><summary>s"
                 b"</summary>in</details><table><tr><td>c</table>",
                 bytes([0]) + b"<p>no edits",
                 bytes([6, 0x51, 3, 4, 2, 0xf6, 4, 5, 1, 0x72, 5, 6, 3,
                        0xd0, 6, 7, 4, 0x53, 2, 8, 5, 0xc1, 7, 9, 6]) +
                 b"<div><p><a href=x>a</a><b>b</b></p><ul><li>1<li>2</ul>"
                 b"</div>"])
    if name == "markup":
        docs = [read(os.path.join(ROOT, p)) for p in
                ("README.md", "CLAUDE.md", "ctui/README.md",
                 "ctui/docs/core-api.md")]
        pages = sorted(glob.glob(os.path.join(ROOT, "tests", "data", "pages",
                                              "*.html")))
        return ([bytes([80]) + d for d in docs if d] +
                [bytes([0x81 | 60]) + read(f) for f in pages] +
                [bytes([0x81 | 20]) + b"<html><head><title>T &amp; u</title>"
                 b"<base href=/b/><meta http-equiv=refresh content='0;url=/x'>"
                 b"</head><body><nav><h1>site</h1></nav><article><header><h2>"
                 b"H</h2></header><p>text, more text, text text text</p>"
                 b"<aside>no</aside><div class=comments>no<p>x</div>"
                 b"<p id=a>b</article><footer>f</footer>"] +
                [bytes([0x80 | 60]) + b"Hi,\n> quoted https://a.b/c.\n>> "
                 b"deeper www.x.de!\n\n-- \nsig\ttab",
                 bytes([81]) + b"<html><body><h1>T</h1><p>a <b>b</b> "
                 b"<a href='x'>c</a><br><img alt=i></p><iframe src=f.html width=50% "
                 b"title=t></iframe><iframe src=//h/e height=9></iframe>"
                 b"<ul><li>1<li>2"
                 b"<ol><li>x</ol></ul><table><tr><th>A<td>B<tr><td><table>"
                 b"<tr><td>in</table></table><pre> x\n y</pre>&amp;&#x41;"
                 b"<script>no</script></body></html>",
                 bytes([40]) + b"> [!NOTE]\n> - [x] **a** _b_ ~~c~~ `d`\n"
                 b">   1. [l](u 't') [r][] <https://a.b> www.c.de\n\n"
                 b"| a | b |\n|:-|-:|\n| 1 | 2 |\n\n```c\nx\n```\n"
                 b"<p align=center><img src=x alt=y></p>\n\n[r]: /u\n",
                 bytes([81]) + b"<style>body{color:#222} .e{color:#c00} "
                 b".m{color:#888} li::before{counter-increment:n;content:"
                 b"counter(n) '. '}</style><p>ok <span class=e>bad</span> "
                 b"<a class=e href=x>l</a></p><pre><span class=e>a\n b"
                 b"</span> c\n<b class=m>d</b></pre><ul><li>x<li>y</ul>",
                 bytes([60]) + b"<style>.f{display:flex;flex-flow:row wrap;"
                 b"gap:8px 16px;justify-content:space-around;align-items:"
                 b"center} .f>*{flex:1 0 30%;border:1px solid;border-radius:"
                 b"4px;padding:4px 12px;order:-1} .b{margin:0 auto;max-width:"
                 b"200px;border-left:4px solid;padding-left:2em} ul{padding:0"
                 b";list-style:none} ul ul{margin-left:2em} .n{padding-right:"
                 b".5em} h2::before{content:'1';margin-right:8px} .c{display"
                 b":flex} .c>div{flex:0 0 100%} .w{width:50%;float:left}"
                 b"</style><div class=f><span>a</span><p>bb cc</p>text<b>d"
                 b"</b></div><div class=b><h2>H</h2><ul><li><span class=n>1"
                 b"</span>x<ul><li>y</ul></ul></div><table><tr><td><div "
                 b"class=f><i>z</i><button>Go</button></div><td>q</table>"
                 b"<div class=c><div class=w>l</div><div>r</div></div>",
                 bytes([50]) + b"<style>.b,.t span{border:1px solid;padding:"
                 b"0 6px} .t{display:flex;gap:8px} .n{border:2px solid}"
                 b"</style><p>x<span class=b>MIT </span>, y<span class=b>"
                 b"<a href=u>v1</a></span>z <span class=b>a<div>b</div>"
                 b"</span></p><div class=t><span>c</span><span>d e</span>"
                 b"</div><div class=n>one <b>line</b></div><div class=n>"
                 b"<input></div>",
                 bytes([70]) + b"<style>p{margin:0 0 8px} .g{background:"
                 b"#c0c0c0;padding:8px 16px;margin-top:48px} .c{box-shadow:"
                 b"0 1px 3px #0004;padding:12px} .e{border:2px solid #d00;"
                 b"padding:40px 4px} mark{background:#ff0}</style><p>most "
                 b"text on the paper <mark>hi</mark></p><div class=g><p>g"
                 b"</p><div class=c style='background:#fff'><p>c</p></div>"
                 b"</div><fieldset><legend>Group</legend><p>x</p><div "
                 b"class=e>e</div></fieldset><table><tr><td bgcolor=#fcc>r"
                 b"<td>p<tr><td>q<td bgcolor=#cfc>s</table>",
                 bytes([60]) + b"<p>an <img src=a.png width=16 height=16 "
                 b"alt=dot> icon <img src=b.jpg alt='a cat'> and <a href=x>"
                 b"<img src=c.gif width=50% alt=half></a></p><ul><li><img "
                 b"src=d style='width:200px;height:48px'></ul><table><tr><td>"
                 b"<img src='e?x&amp;y' width=1 height=1><td><img src=f "
                 b"height=300></table><pre><img src=g></pre>"])
    return []


def main():
    if len(sys.argv) != 3 or sys.argv[2] not in NAMES:
        sys.exit(f"usage: fuzz/seeds.py DIR {{{'|'.join(NAMES)}}}")
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    for s in seeds(sys.argv[2]):
        with open(os.path.join(out, hashlib.sha1(s).hexdigest()), "wb") as f:
            f.write(s)


if __name__ == "__main__":
    main()
