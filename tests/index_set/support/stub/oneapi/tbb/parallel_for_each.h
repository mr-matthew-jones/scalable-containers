// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
#pragma once
namespace tbb {
template <class It, class B> void parallel_for_each(It first, It last, const B& b) {
    for (; first != last; ++first) b(*first); } }
