#!/usr/bin/env python3
"""Write docs/user-guide/README.md from docs/user-guide/index.html.

Usage:
  python tools/guide_md.py

The HTML guide is the source (it ships in the release as "User Guide\\index.html"); the Markdown copy is what GitHub
shows. Run this after editing the HTML. Section ids stay the same, so links such as #import work in both.
"""
import html
import os
import re
from html.parser import HTMLParser

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "docs", "user-guide", "index.html")
DST = os.path.join(ROOT, "docs", "user-guide", "README.md")
VOID = {"img", "br", "meta", "link", "hr", "input"}
SKIP = {"head", "script", "style", "nav", "details", "footer"}


class Node:
    def __init__(self, tag, attrs, parent):
        self.tag, self.attrs, self.parent, self.kids = tag, dict(attrs), parent, []

    def cls(self):
        return self.attrs.get("class", "").split()


class Tree(HTMLParser):
    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.root = Node("root", [], None)
        self.cur = self.root

    def handle_starttag(self, tag, attrs):
        n = Node(tag, attrs, self.cur)
        self.cur.kids.append(n)
        if tag not in VOID:
            self.cur = n

    def handle_endtag(self, tag):
        n = self.cur
        while n is not self.root and n.tag != tag:
            n = n.parent
        if n is not self.root:
            self.cur = n.parent

    def handle_data(self, data):
        self.cur.kids.append(data)


def inline(n):
    """Render a node's children as one line of Markdown."""
    out = []
    for k in n.kids:
        if isinstance(k, str):
            out.append(re.sub(r"\s+", " ", k).replace("*", r"\*").replace("_", r"\_"))
            continue
        t = inline(k)
        if k.tag == "kbd":
            out.append(f"<kbd>{t.strip()}</kbd>")
        elif k.tag == "b" or (k.tag == "span" and "ui" in k.cls()):
            out.append(wrap("**", t))
        elif k.tag == "i":
            out.append(wrap("*", t))
        elif k.tag == "code":
            out.append(f"`{''.join(x for x in k.kids if isinstance(x, str))}`")
        elif k.tag == "a":
            out.append(f"[{t.strip()}]({k.attrs.get('href', '')})")
        elif k.tag == "br":
            out.append("<br>")
        elif k.tag in SKIP:
            continue
        else:
            out.append(t)
    return "".join(out)


def wrap(mark, t):
    s = t.strip()
    if not s:
        return t
    lead = " " if t[:1].isspace() else ""
    trail = " " if t[-1:].isspace() else ""
    return f"{lead}{mark}{s}{mark}{trail}"


def clean(s):
    return re.sub(r" {2,}", " ", s).strip()


def anchor(n):
    i = n.attrs.get("id")
    return f'<a id="{i}"></a>\n\n' if i and i != "top" else ""


def table(n):
    rows = []
    for tr in walk(n, "tr"):
        cells = [k for k in tr.kids if isinstance(k, Node) and k.tag in ("td", "th")]
        rows.append(([clean(inline(c)).replace("|", r"\|") for c in cells], any(c.tag == "th" for c in cells)))
    if not rows:
        return ""
    width = max(len(r) for r, _ in rows)
    if rows[0][1]:
        head, body = rows[0][0], [r for r, _ in rows[1:]]
    else:  # a table without a header row (the shortcut tables)
        head, body = ["Keys", "Does"][:width] + [""] * (width - 2), [r for r, _ in rows]
    lines = ["| " + " | ".join(head) + " |", "|" + "---|" * width]
    lines += ["| " + " | ".join(r + [""] * (width - len(r))) + " |" for r in body]
    return "\n".join(lines)


def walk(n, tag):
    for k in n.kids:
        if isinstance(k, Node):
            if k.tag == tag:
                yield k
            else:
                yield from walk(k, tag)


def items(n, ordered, depth):
    lines, num = [], 0
    for li in n.kids:
        if not (isinstance(li, Node) and li.tag == "li"):
            continue
        num += 1
        nested = [k for k in li.kids if isinstance(k, Node) and k.tag in ("ul", "ol")]
        flat = Node("li", [], None)
        flat.kids = [k for k in li.kids if k not in nested]
        if "start" in n.cls() and flat.kids and isinstance(flat.kids[0], Node) and flat.kids[0].tag == "b":
            text = f"**{clean(inline(flat.kids[0]))}**: " + clean(inline(_with(flat.kids[1:])))
        else:
            text = clean(inline(flat))
        lines.append("   " * depth + (f"{num}. " if ordered else "- ") + text)
        for sub in nested:
            lines.append(items(sub, sub.tag == "ol", depth + 1))
    return "\n".join(lines)


def _with(kids):
    n = Node("x", [], None)
    n.kids = kids
    return n


def blocks(n, out):
    for k in n.kids:
        if isinstance(k, str):
            if k.strip():
                out.append(clean(re.sub(r"\s+", " ", k)))
            continue
        tag, cls = k.tag, k.cls()
        if tag in SKIP:
            continue
        if tag in ("h1", "h2", "h3", "h4"):
            out.append(anchor(k) + "#" * int(tag[1]) + " " + clean(inline(k)))
        elif tag == "p" and "sub" in cls:
            out.append("*" + clean(inline(k)) + "*")
        elif tag == "p":
            out.append(anchor(k) + clean(inline(k)))
        elif tag in ("ul", "ol"):
            out.append(items(k, tag == "ol", 0))
        elif tag == "table":
            out.append(table(k))
        elif tag == "figure":
            img = next(walk(k, "img"), None)
            cap = next(walk(k, "figcaption"), None)
            if img is not None:
                out.append(f"![{html.escape(img.attrs.get('alt', ''), quote=False)}]({img.attrs['src']})")
            if cap is not None:
                out.append("*" + clean(inline(cap)) + "*")
        elif tag == "div" and "note" in cls:
            out.append("> " + clean(inline(k)))
        else:  # header, main, div containers
            if k.attrs.get("id") and tag not in ("main", "header"):
                out.append(anchor(k).strip())
            blocks(k, out)


def main():
    t = Tree()
    t.feed(open(SRC, encoding="utf-8").read())
    body = next(walk(t.root, "body"))
    out = []
    blocks(body, out)
    toc = [f"- [{clean(inline(h))}](#{h.attrs['id']})" for h in walk(body, "h2") if h.attrs.get("id")]
    # The contents go after the opening section (title, lede, first screenshot, quick start).
    first_h2 = next(i for i, b in enumerate(out) if "## " in b and not b.startswith("# "))
    out[first_h2:first_h2] = ["## Contents\n\n" + "\n".join(toc)]
    text = "\n\n".join(b for b in out if b.strip()) + "\n"
    text = ("<!-- Generated from index.html by tools/guide_md.py: edit the HTML, then run the script. -->\n\n" + text)
    open(DST, "w", encoding="utf-8", newline="\n").write(text)
    print(f"{DST}: {text.count(chr(10))} lines, {len(toc)} sections")


if __name__ == "__main__":
    main()
