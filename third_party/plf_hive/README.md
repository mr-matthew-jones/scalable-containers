# plf::hive (third-party, fetched, not committed)

**Third-party code. Not part of Scalable Containers, and never used by the library headers.**
Only this README is in the repository: `plf_hive.h` is downloaded when needed.

plf::hive is used only to compare against, in the hive benchmark (`benchmarks/hive/bench.cpp`) and in a run
of our hive test suite against plf::hive. The library and its own tests never need it.

| | |
|---|---|
| Project | plf::hive, by Matthew Bentley |
| Source | https://github.com/mattreecebentley/plf_hive |
| Pinned version | v1.56.00, commit `1378d52731c57b22c842cab03beef080c23d6278`; `plf_hive.h` SHA-256 `89d187ca526341fa99f91a3e8642e64af7e59993519a8efe690ba30f77e61ee0` |
| Licence | zlib (`LICENSE.md` upstream; also at the top of `plf_hive.h`) |
| Changes | none: the unmodified upstream file |

## Getting it

- **CMake:** configure with `-DMMJ_PLF_COMPARISON=ON`. CMake downloads the pinned file with
  FetchContent and checks its hash, then builds `hive_bench` with plf and adds `hive_test_plf`.
- **Offline:** put `plf_hive.h` in this folder (it is gitignored), or set `-DMMJ_PLF_DIR=<folder>`.
  Either is used instead of downloading.
- **Makefile:** `make bench-plf` and `make test-plf` in `tests/hive/` first run `make fetch-plf`,
  which downloads the pinned file (and its `LICENSE.md`) into this folder and checks its hash.
  `PLF=<folder>` uses another copy.

To move to a newer plf, change the commit and hash in `CMakeLists.txt` and `hive/Makefile`.
If a local change is ever needed, keep it in a separate, clearly named file with a note of what
changed, since the zlib licence requires altered versions to be plainly marked.
