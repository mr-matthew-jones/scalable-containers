# Proposals

Drafts of WG21 papers based on this library, written in
[mpark/wg21](https://github.com/mpark/wg21) Markdown (Pandoc Markdown with a YAML header and
`[added]{.add}` / `[removed]{.rm}` wording markup).

- [`hive-extensions.md`](hive-extensions.md): constant-time `get_iterator`, member `for_each`,
  and block ranges for `std::hive`.

To render, run `make` here (or `make hive-extensions.pdf` with LaTeX installed). The HTML is
written beside its source and committed, so the docs site links to it; rerun `make` after editing
the Markdown. The first run clones mpark/wg21 into `wg21/` at a pinned commit, downloads its own
Pandoc and Python packages, and fetches the WG21 paper index from wg21.link. The Proposal workflow
renders the HTML on every change here and uploads it as an artifact.
