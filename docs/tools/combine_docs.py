# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 Matthew Jones
# Usage: python3 docs/tools/combine_docs.py <workspace root>
# Builds docs/scalable_containers.html: the overview, the hive reference and the index containers
# reference in one self-contained file, so every link is an in-page anchor and works in any viewer.
import re, sys
ws = sys.argv[1]
P = {'o': 'docs/index.html', 'i': 'docs/index_set/index_containers_reference.html', 'h': 'docs/hive/hive_reference.html'}
FILE = {'i': 'docs/index_set/index_containers_reference.html', 'h': 'docs/hive/hive_reference.html'}
src = {k: open(f'{ws}/{p}').read() for k, p in P.items()}

def main_of(s):
    # Without the copyright footer: the combined page has it once, at the end.
    return s[s.index('<main>') + 6:s.index('<footer>')]

def retarget(body, k):
    # Cross-file links become anchors in the combined page.
    def cross(m):
        path, anchor = m.group(1), m.group(2)
        if path.split('/')[-1] == 'index.html':
            return f'href="#{anchor or "overview"}"'
        for key, f in FILE.items():
            if path.endswith(f.split('/')[-1]):
                return f'href="#{key}-{anchor or "overview"}"'
        # Pages kept separate (the proposal drafts) stay links; the combined page sits in docs/,
        # beside index.html, so the overview's relative links still resolve.
        if k == 'o' and path.startswith('proposal/'):
            return m.group(0)
        raise SystemExit(f'unknown link {path}')
    # Relative links to another page (not http:, not an in-page #anchor).
    body = re.sub(r'href="((?!https?:)[^"#:]+\.html)(?:#([^"]*))?"', cross, body)
    # Other relative links (files in the repo) are written from docs/<lib>/; the combined page
    # sits one folder up in docs/.
    if k != 'o':
        body = re.sub(r'href="\.\./\.\./([^"#:]+)"', r'href="../\1"', body)
    if k != 'o':
        body = re.sub(r'\bid="([^"]+)"', lambda m: f'id="{k}-{m.group(1)}"', body)
        body = re.sub(r'href="#([^"]+)"', lambda m: f'href="#{k}-{m.group(1)}"', body)
    return body

o = src['o']
head = o[:o.index('<header>')]
head = re.sub(r'<title>.*?</title>', '<title>Scalable Containers: all documentation</title>', head)
# Style blocks the reference pages keep in their own body (before <main>), such as the
# Extension badges, are carried over too.
for k in ('i', 'h'):
    pre = src[k][:src[k].index('<main>')]
    for blk in re.findall(r'<style>\n\.ext\{.*?</style>\n', pre, flags=re.S):
        if blk not in head:
            head += blk
header = ('<header><div class="in"><b>Scalable Containers</b><nav id="nav">\n'
          '<a href="#overview">Overview</a><a href="#h-overview">hive</a>'
          '<a href="#i-index-set">index_set</a><a href="#i-index-map">index_map</a>\n</nav></div></header>\n')
parts = []
for k in ('o', 'h', 'i'):
    body = retarget(main_of(src[k]), k)
    if k != 'o':
        body = body.replace('class="page on"', 'class="page"')
    parts.append(body)
tail = o[o.index('<footer>'):]
out = head + header + '\n<main>' + '\n'.join(parts) + tail
ids = re.findall(r'\bid="([^"]+)"', out)
dups = {x for x in ids if ids.count(x) > 1}
missing = sorted({h for h in re.findall(r'href="#([^"]+)"', out)} - set(ids))
if dups or missing:
    raise SystemExit(f'duplicate ids {sorted(dups)[:10]}, missing anchors {missing[:10]}')
open(f'{ws}/docs/scalable_containers.html', 'w').write(out)
print('ok', len(out))
