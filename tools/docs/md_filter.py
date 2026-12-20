#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 Matthew Jones
"""Doxygen input filter for the Markdown pages in docs/ (FILTER_PATTERNS in docs/Doxyfile.in).

The pages stay ordinary GitHub Markdown in the repository; this rewrites them for Doxygen:

  * the benchmark markers of tools/bench/fill_docs.py, [](#m:ID)value[](#/m) and
    [//]: # (gen:NAME), are dropped, keeping the value;
  * the first heading names the page after its file (hive_README, index_set_README, ...), and
    each other heading gets the id PAGE-SLUG, SLUG in GitHub's style, with in-page #SLUG links
    rewritten to match, so ids stay unique across pages;
  * links to files outside docs/ (examples, tests) point at the file on GitHub, and links to
    other files in docs/ are made relative to the flat HTML output;
  * a bare @ outside code is escaped, so "@Matthew" is not read as a command.

The pages in docs/api/ are written for Doxygen and pass through unchanged.

    python3 tools/docs/md_filter.py docs/hive/README.md
"""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))
DOCS = os.path.join(ROOT, 'docs')
BLOB = 'https://github.com/mr-matthew-jones/scalable-containers/blob/main/'


def slug(text):
    """GitHub's heading anchor: lower case, punctuation dropped, spaces to hyphens."""
    text = re.sub(r'[`*_\\]|\{#[^}]*\}', '', text).strip().lower()
    text = re.sub(r'[^\w\- ]', '', text)
    return text.replace(' ', '-')


def page_label(path):
    rel = os.path.relpath(path, DOCS)
    return re.sub(r'\W', '_', os.path.splitext(rel)[0])


def fix_link(target, src_dir):
    if re.match(r'[a-z]+:|#|/', target):
        return target
    path, _, frag = target.partition('#')
    full = os.path.normpath(os.path.join(src_dir, path))
    if not full.startswith(DOCS + os.sep):
        return BLOB + os.path.relpath(full, ROOT).replace(os.sep, '/') + ('#' + frag if frag else '')
    if full.endswith('.md'):
        return target   # Doxygen resolves links between Markdown pages itself
    if re.search(r'\.(svg|png|jpg|gif)$', full):
        return os.path.basename(full)   # copied flat from IMAGE_PATH
    return os.path.relpath(full, DOCS).replace(os.sep, '/') + ('#' + frag if frag else '')


def filter_text(text, path):
    if os.path.dirname(os.path.abspath(path)) == os.path.join(DOCS, 'api'):
        return text   # the reference's own pages, written for Doxygen
    src_dir = os.path.dirname(os.path.abspath(path))
    out, in_code, first = [], False, True
    page = page_label(path)
    for line in text.split('\n'):
        if line.lstrip().startswith('```'):
            in_code = not in_code
            out.append(line)
            continue
        if in_code:
            out.append(line)
            continue
        if re.match(r'\[//\]: # \(', line):
            continue
        line = re.sub(r'\[\]\(#m:[^)]*\)|\[\]\(#/m\)', '', line)
        line = re.sub(r'(\]\()([^)\s]+)(\))', lambda m: m.group(1) + fix_link(m.group(2), src_dir) + m.group(3), line)
        line = re.sub(r'\]\(#([\w-]+)\)', lambda m: '](#' + page + '-' + m.group(1) + ')', line)
        # escape @ outside inline code
        parts = re.split(r'(`[^`]*`)', line)
        line = ''.join(p if p.startswith('`') else re.sub(r'(?<![\\\w])@', r'\\@', p) for p in parts)
        h = re.match(r'(#{1,6})\s+(.*?)\s*$', line)
        if h and '{#' not in line:
            label = page if first and len(h.group(1)) == 1 else page + '-' + slug(h.group(2))
            line = f'{h.group(1)} {h.group(2)} {{#{label}}}'
            first = False
        out.append(line)
    return '\n'.join(out)


if __name__ == '__main__':
    with open(sys.argv[1], encoding='utf-8') as f:
        sys.stdout.write(filter_text(f.read(), sys.argv[1]))
