// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// Debug-build contract checks: for_each(h, f) and erase_if(h, pred) must abort when f or pred
// inserts into or erases from h. Each run takes a layout (b, s or r) and a case (0: for_each,
// 1: erase_if) and is expected to abort (exit code 1), so CTest marks these WILL_FAIL.
#undef NDEBUG  // the checks are assertions: keep them on in every build type
#include "hive/hive.hpp"
#include "hive/hive_simple.hpp"
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifdef _WIN32
#include <crtdbg.h>
#include <stdlib.h>
#endif

using namespace mmj::containers;

template <class H>
void violate(int which) {
    H h;
    for (int i = 0; i < 100; ++i) h.insert(i);
    if (which == 0) for_each(h, [&](int& x) { if (x == 50) h.insert(1); });
    if (which == 1) erase_if(h, [&](int x) { if (x == 50) h.erase(h.begin()); return false; });
}

int main(int argc, char** argv) {
    if (argc != 3) return 0;
    // CTest counts a crash as a failure even with WILL_FAIL, so turn the assertion's abort into
    // an ordinary failing exit code.
    std::signal(SIGABRT, [](int) { std::_Exit(1); });
#ifdef _WIN32
    // The Windows CRT would otherwise show a dialog box for the failed assert and the abort,
    // which hangs an unattended run. Report to stderr instead.
    _set_error_mode(_OUT_TO_STDERR);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
#endif
    const int which = std::atoi(argv[2]);
    if (!std::strcmp(argv[1], "b")) violate<hive<int, hive_layout::bitmap>>(which);
    if (!std::strcmp(argv[1], "s")) violate<hive<int, hive_layout::skipfield>>(which);
    if (!std::strcmp(argv[1], "r")) violate<hive_simple<int>>(which);
    std::puts("contract violation was not caught");
    return 0;  // reaching here means the check did not fire: WILL_FAIL turns this into a failure
}
