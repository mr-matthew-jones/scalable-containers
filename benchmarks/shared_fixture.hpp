// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// One large read-only input shared by consecutive benchmarks, built once rather than once per
// benchmark and repetition. Only one is kept at a time, so asking for another frees the last:
// register the benchmarks that share an input next to each other.
#pragma once
#include <memory>
#include <string>
#include <utility>

namespace mmj_bench {

struct shared_slot {
    std::string key;
    std::shared_ptr<void> value;
};
inline shared_slot& the_shared_slot() {  // one for every type, so a new input frees the last
    static shared_slot slot;
    return slot;
}

template <class T, class Build>
const T& shared(const std::string& key, Build&& build) {
    shared_slot& slot = the_shared_slot();
    if (slot.key != key || !slot.value) {
        slot.value.reset();  // free the previous input before building the next
        slot.value = std::make_shared<T>(std::forward<Build>(build)());
        slot.key = key;
    }
    return *static_cast<const T*>(slot.value.get());
}

}  // namespace mmj_bench
