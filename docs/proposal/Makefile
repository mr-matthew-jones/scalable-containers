# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Builds the proposal papers in this folder with mpark/wg21 (https://github.com/mpark/wg21):
#
#   make                         # HTML for every paper, beside its source
#   make hive-get-iterator.pdf   # PDF of one paper (needs a LaTeX installation)
#
# The framework is cloned into wg21/ on first use, pinned to the commit below, and downloads
# its own Pandoc and Python packages into wg21/deps/. It also fetches the WG21 paper index
# (wg21.link) and the draft's section labels (eel.is) once.
WG21_REPO   := https://github.com/mpark/wg21.git
WG21_COMMIT := 7ba9a1418c4128d47c60bf2a042f23dfaba9837b

ifeq ($(wildcard wg21/flat.mk),)
$(shell git clone -q $(WG21_REPO) wg21 && git -C wg21 checkout -q $(WG21_COMMIT))
endif

# The HTML is written beside its source and committed, so the docs site can link to it.
OUTDIR := .
include wg21/flat.mk
