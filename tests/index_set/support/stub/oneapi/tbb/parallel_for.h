// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
#pragma once
namespace tbb { struct split {};
template <class R, class B> void parallel_for(const R& r0, const B& b) {
    R r = r0; if (!r.is_divisible()) { b(r); return; } R right(r, split{}); parallel_for(r, b); parallel_for(right, b); } }
