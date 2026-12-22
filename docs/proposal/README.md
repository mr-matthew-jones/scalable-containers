# Proposals

Drafts of WG21 papers based on this library, written in
[mpark/wg21](https://github.com/mpark/wg21) Markdown (Pandoc Markdown with a YAML header and
`[added]{.add}` / `[removed]{.rm}` wording markup).

- [`hive-extensions.md`](hive-extensions.md): constant-time `get_iterator`, member `for_each`,
  and block ranges for `std::hive`.
- [`hive-get-iterator.md`](hive-get-iterator.md): a short paper with only the logarithmic
  `get_iterator`.
- [`hive-block-traversal.md`](hive-block-traversal.md): its sister paper, with only `blocks()` and
  member `for_each`.

To render, run `make` here for HTML, and `make hive-extensions.pdf hive-get-iterator.pdf hive-block-traversal.pdf` for PDF (needs XeLaTeX; on
Ubuntu, `texlive-xetex texlive-latex-extra texlive-plain-generic texlive-fonts-extra`). Both are
written beside the source and committed, so the docs site links to them; rebuild both after
editing the Markdown. CI renders only the HTML. The first run clones mpark/wg21 into `wg21/` at a pinned commit, downloads its own
Pandoc and Python packages, and fetches the WG21 paper index from wg21.link. The Proposal workflow
renders the HTML on every change here and uploads it as an artifact.
