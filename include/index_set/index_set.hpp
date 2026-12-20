// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// index_set.hpp
//
// OVERVIEW
// index_set is a container that holds a set of unsigned integer indices, such as vertex, tet or
// element numbers, drawn from a fixed range [0, capacity). The range is bounded, not the full
// 64-bit range, but it reaches 2^32, about 4.3 billion, and the containers are built to hold
// hundreds of millions of items. It stores one bit per possible index, so 100 million indices fit
// in 12.7 MB, and insert, erase, lookup and each iteration step take constant time, with members
// visited in ascending order. Use it in place of std::set<std::uint32_t> or std::unordered_set when
// the indices come from a known range and many of them are used: for marking work, removing
// duplicates, visiting in order, and combining sets with &, |, ^ and -, on one thread or many.
//
// CONTENTS
//   Overview:                    WHEN TO USE IT, QUICK START, KEY FEATURES, DIFFERENCES FROM std::set
//   Behaviour you can rely on:   THREAD SAFETY, ITERATOR GUARANTEES, COMPLEXITY
//   Traversal:                   FAST AND PARALLEL TRAVERSAL, SET EXPRESSIONS
//   Implementation notes:        how it works (not part of the interface), at the end of this comment
//
// WHEN TO USE IT
//   Use it wherever you would keep a std::set<uint32_t> or std::unordered_set of IDs drawn
//   from a known range: vertex, tet or element indices. It suits sets that are marked
//   repeatedly (the same index arriving many times), visited in order, and cleared or
//   extracted every round.
//
// QUICK START
//   index_set pending(vertexCount);       // members are indices in [0, vertexCount)
//   pending.insert(v);                   // adds v; inserting a duplicate does nothing
//   pending.insert<concurrent>(v);       // the same, callable from many threads at once
//   pending.erase(v);                    // removes v if present
//   if (pending.contains(v)) ...         // membership test (also: pending[v])
//   for (VertexIndex v : pending) ...    // visits the members in ascending order
//   pending.for_each(f);                 // the same, faster, if f does not modify the set
//   parallel_for_each(pending, f);       // f on many threads (index_set_parallel.hpp)
//   (pending - done).for_each(f);        // lazy set algebra: & | ^ -, nothing is allocated
//   auto work = pending.extract();       // removes every member, returned as a sorted vector
//
// KEY FEATURES
//   * Compact: one bit per index plus about 1.6% overhead, however many members the set holds.
//     80 million indices take about 10 MB, and 100 million take 12.7 MB (measured). A
//     std::set<uint32_t> needs about 48 bytes per member (measured: 48 MB for 1 million members,
//     188 MB for 4 million), so index_set is smaller once more than about 1 index in 380 is a
//     member, and it never allocates per element.
//   * Constant time insert, erase and iteration, with a hard bound that does not depend on the
//     number of members: insert and erase touch at most 6 memory locations and an iterator step
//     reads at most 11. (Formally O(log64 capacity); the bound is constant because the capacity is
//     at most 2^32.) The average is far lower and falls towards 1 as the set gets denser.
//     Iterating n members is O(n).
//   * Duplicate removal is free: inserting a member that is already present costs one read and
//     changes nothing, so marking the same index from many places is cheap.
//   * Members come out in ascending order, like std::set.
//   * insert<concurrent>() is safe to call from many threads at once (lock-free). The default
//     insert() is, like the rest of the interface, for one thread at a time. See THREAD SAFETY.
//   * Parallel traversal: blocks() splits the members into ranges a scheduler such as
//     tbb::parallel_for can balance, skipping empty regions. See FAST AND PARALLEL TRAVERSAL.
//
// DIFFERENCES FROM std::set
//   * Members must be integers in [0, capacity). The capacity is set at construction (grow
//     it with reserve(), or copy into another capacity with clone(n)) and is at most 2^32.
//     There is no comparator.
//   * Same names where they exist: insert, erase(key) (returns the number removed),
//     erase(iterator) (returns the next iterator), erase_if(pred), contains, count(key),
//     lower_bound, begin/end, empty, clear, extract (here: all members, as a vector).
//     insert() returns void, and there is no find, upper_bound or emplace. Extras: min()
//     and max() (the smallest and largest member), reserve(), shrink_to_fit(), clone(n),
//     for_each(), for_each_block(), blocks(), and lazy set expressions a & b, a | b,
//     a ^ b, a - b (std::set has none; std::bitset's operators build a new bitset).
//   * size() is LINEAR, not constant: use empty() to test for "no members".
//   * Memory depends on the capacity, not on the number of members: a set with very few members
//     over a huge range is cheaper as a std::set or a sorted vector.
//   * Move-only (copy with clone()). A moved-from set is empty with capacity 0, and usable.
//     Iterators return values and stay valid across every modification, which is stronger than
//     std::set (see ITERATOR GUARANTEES).
//
// THREAD SAFETY
//   As for the standard containers: const calls (contains, count, begin, ++, *, min, max, size,
//   for_each, blocks and the block_range_t calls, ...) may overlap each other, but a call that
//   modifies the set (insert, erase, erase_if, clear, extract, reserve, shrink_to_fit, |=, &=, -=)
//   must not overlap any other call from another thread.
//   The one exception is insert<concurrent>(i): any number of threads may call it at once, with
//   each other (lock-free; several threads may insert the same index). It must not overlap any
//   other kind of call, including the default insert() (exclusive mode). Doing so is a data race
//   (undefined behaviour), not merely a stale read, and ThreadSanitizer reports it.
//   Separate the phases with a barrier (thread join, or the end of a parallel loop).
//   Within one thread, or between barriers, any call may follow any other, including insert()
//   in the middle of an iteration.
//
// ITERATOR GUARANTEES   (terminology as in [container.reqmts] and [associative.reqmts])
//   An iterator is a position in the ordered index space: ++ moves to the first member greater
//   than its position in the set's CURRENT contents. Therefore:
//     * No member function invalidates any iterator. This covers insert, erase, erase_if,
//       clear, extract, reserve, shrink_to_fit, |=, &= and -=.
//     * Exceptions: move construction, move assignment and destruction of the index_set
//       invalidate all iterators, because iterators refer to the set object.
//     * An iterator whose member was erased stays valid: *it still returns that index, which
//       is no longer a member, and ++ gives the next member. (Stronger than std::set, where
//       iterators to an erased element are invalidated.)
//     * A member inserted greater than an iterator's position is visited when it advances.
//       One inserted less is not. A member erased ahead of an iterator is not visited.
//       (Same observable behaviour as std::set.)
//     * Iterators of one set compare equal iff they are at the same index. end() is a
//       single sentinel whatever the set contains.
//     * Iterating does NOT yield flags: *it is a member index, like std::set<uint32_t>.
//       Use contains(i) for a boolean.
//     * Complexity: begin(), lower_bound() and ++ read at most 11 memory locations, so they are
//       constant time. A typical step in a dense set reads 1.
//   Because iterators tolerate every modification, the standard idioms work:
//       for (auto it = s.begin(); it != s.end(); ) it = pred(*it) ? s.erase(it) : std::next(it);
//   For the fastest traversal of a set that is NOT modified during the walk, use for_each(),
//   or blocks() to spread it over threads.
//
// COMPLEXITY   (every public operation; the same bound is repeated on each declaration)
//   Notation, used throughout:
//     C    capacity(): the index range is [0, C)
//     E    the number of members of this set (what size() returns)
//     W    the number of blocks of this set: words holding at least one member (see WORDS AND
//          BLOCKS).
//          W <= E and W <= C/64, so a bound in W is never worse than the same bound in E.
//     E', W'   the same for the other set an operation takes
//     N    the length of a list the caller passes in
//     L    the number of levels, at most 6, so O(L) is O(1)
//   Time is counted in 64-bit word reads and writes, so O(C) means about C/64 words. Memory is
//   C/8 * 64/63 bytes whatever E is.
//
//   Operation                          Time          Notes
//   index_set(C)                        O(C)          zeroes C/64 words
//   from_span(values[, C])             O(N + C)      N inserts, plus O(N) for the maximum if C is omitted
//   move construct, move assign        O(1)
//   insert, insert<concurrent>         O(1)          at most L words; a duplicate costs one read; lock-free
//   erase(i), erase(iterator)          O(1)          at most L words
//   contains, operator[], count        O(1)          one word
//   empty, min, max                    O(1)          at most L word reads, no scanning
//   begin, lower_bound, ++, *          O(1)          at most 2L - 1 = 11 word reads; all E members: O(E)
//   size                               O(W)          NOT O(1)
//   for_each                           O(E)          one call per member
//   for_each_block                     O(W)          one call per block (used word)
//   blocks, block_range_t splitting    O(1)          at most 2L - 1 word reads
//   block_range_t::for_each                O(E in range) plus O(1) to start
//   block_range_t iteration (++)        O(1)          per block, empty regions skipped
//   block_t: size, front, back        O(1)          its for_each and iteration: O(its members)
//   a & b, a | b, a ^ b, a - b         O(1)          builds the lazy expression only
//   traversing a | b, a ^ b            O(W_a + W_b)  for_each, empty, to_set, blocks pieces
//   traversing a & b                   O(min(W_a, W_b))  leapfrog steps, each O(L)
//   traversing a - b                   O(W_a)
//   expr.to_set()                      O(c + candidate words)  c = its capacity, zeroed
//   clear                             O(W)          independent of C
//   extract                            O(E)          time and memory (the result has E entries)
//   erase_if                           O(E)          one predicate call per member
//   |=                                 O(W')         the occupied words of the OTHER set
//   &=, -=                             O(W)          the occupied words of THIS set, not of the other one
//   clone(), clone(n)                  O(C + W)      zeroes the new set (n for clone(n)), copies W words
//   reserve(n)                         O(n)          grows to exactly n: O(1) if n <= C; copies on reallocation
//   shrink_to_fit                      O(c + W)      builds a copy; c = capacity after shrinking
//   validate                           O(C)          diagnostics: checks every word
//   levels, capacity                    O(1)          levels() is O(L) = O(1)
//
// WORDS AND BLOCKS
//   A word is the underlying storage: 64 bits, one per index, covering indices 64k to 64k + 63.
//   A block is a word that holds at least one member. Traversal visits only blocks: empty words
//   are skipped in O(1) per empty region through the summary levels, as a hive skips its empty
//   blocks. A block is handed out as a block_t, a small copied value holding the word's bits
//   and its first index; iterate it, or call its for_each, to visit its members.
//
// FAST AND PARALLEL TRAVERSAL
//   Three calls visit the members faster than iterators do. None of them tolerates modification:
//   the set must not change while they run (iterators remain the way to modify while walking).
//     set.for_each(f)              f(member) for each member, ascending, on the calling thread.
//     set.for_each_block(f)        f(block_t) for each block, ascending: the members grouped
//                                  by 64-index word.
//     set.blocks(grain)        a block_range_t over the whole set: loop over it for the blocks
//                                  (for (auto b : set.blocks())), or hand it to a parallel
//                                  scheduler, which splits it.
//   A block_range_t models the TBB Range concept: tbb::parallel_for splits it recursively and
//   balances the load by work stealing, so regions of different density or cost are handled for
//   you. It splits between blocks, never inside one, so a word is never shared between two
//   tasks, and empty regions are skipped in O(1) through the summary levels instead of becoming
//   tasks. Each piece offers for_each, for_each_block and a loop over its blocks, limited to its
//   own words.
//     tbb::parallel_for(set.blocks(), [&](const index_set::block_range_t& r) { r.for_each(f); });
//   index_set_parallel.hpp wraps exactly this as parallel_for_each(set, f, grain); this header
//   does not depend on TBB. The grain is in words: ranges of that many words or fewer are not
//   split. The smallest unit of work is one word (up to 64 members).
//   The word layout itself is not part of the interface.
//
// SET EXPRESSIONS
//   a & b, a | b, a ^ b and a - b (intersection, union, symmetric difference, difference) do not
//   build a set. They return a small lazy expression that refers to a and b, and they nest:
//   (a | b) - c. An expression offers for_each(f), for_each_block(f), blocks(grain) (so
//   parallel_for_each works on it too), empty(), capacity() and to_set(). It is computed a word
//   at a time during traversal, and the operands' summaries skip regions that cannot hold members:
//     a | b, a ^ b   the words used by a or by b               O(W_a + W_b)
//     a & b          the words used by both (leapfrog)        O(min(W_a, W_b)) steps
//     a - b          the words used by a                      O(W_a)
//   Only | is exactly output-sensitive. &, ^ and - may visit words whose result is empty: the even
//   and the odd indices intersect to nothing after min(W) steps, and a - b visits all of a even
//   when b covers it. There is no complement: it has no empty regions to skip.
//   An expression holds references, like std::string_view: its operands must outlive it and must
//   not be modified while it is used. Temporary sets are refused at compile time
//   (a & b.clone() does not compile). Operands may differ in capacity: the result's capacity is
//   the smaller one for &, the larger for | and ^, and a's for a - b. For in-place algebra on a
//   set, |=, &= and -= remain.
//     (pending - done).for_each([&](VertexIndex v) { ... });
//     index_set both = (a & b).to_set();
//     if (!(a & b).empty()) ...            // do they intersect?
//
// =========================== IMPLEMENTATION NOTES ===========================================
// How it works. None of this is part of the interface; it may change without notice.
//
// STRUCTURE
//   The type is recursive. An index_set holds one flat array of 64-bit words (bits_) and a
//   summary_ index_set whose members are the indices of the NON-EMPTY words of bits_. The
//   summary has kWordBits (64) times fewer bits, so the chain ends in a single word.
//   Invariant: bit w of the summary is set exactly when word w of bits_ is non-zero
//   (validate() checks it).
//
// MEMORY
//   The word array takes capacity/8 bytes. The summary is 1/64 of that, the next level 1/4096,
//   and so on, so the total is capacity/8 * (1 + 1/64 + 1/64^2 + ...) = capacity/8 * 64/63, about
//   1.6% more. For 80 million indices that is 10 MB plus 0.16 MB. Nothing is allocated per member.
//
// LEVELS AND COST BOUNDS
//   Each level is 64 times smaller than the one below, so a capacity of up to 2^32 needs at most
//   6 levels (64^5 is about 1.07 billion, so capacities above that, including 2 billion, use 6;
//   see levels(capacity)). insert and erase touch at most one word per level. An iterator step climbs
//   at most `levels` words to find the next occupied region and descends at most levels - 1 to
//   the exact word, so it reads at most 2*levels - 1 = 11 words. min() and max() only descend,
//   one word per level.
//
// INSERT
//   insert<exclusive> reads the word, sets the bit and, only if the word was empty, inserts the
//   word's number into the summary. insert<concurrent> does the same through std::atomic_ref (a
//   relaxed load, then fetch_or). Its early returns are safe: no bits are cleared during the
//   concurrent phase, so each word makes exactly one empty-to-occupied transition and exactly one
//   thread observes it; that thread propagates to the summary and the others may return knowing
//   it will. The summary can lag behind the words while threads are running, but nothing reads it
//   until the barrier that ends the phase, so the barrier publishes everything and relaxed
//   ordering is enough (checked by exhaustive interleaving of a small instance, and by
//   ThreadSanitizer). Overlapping an erase would break this: an erase could clear a summary bit
//   after a concurrent insert had skipped setting it again. That is why insert<concurrent> is the
//   single exception in THREAD SAFETY. insert<exclusive> avoids the atomic read-modify-write,
//   which compiles to a compare-and-swap loop because the old value is needed.
//
// ITERATORS
//   An iterator stores the set and the index it is at, nothing else, and ++ searches the live
//   contents from there. An earlier version cached the rest of the current word to be faster
//   (about 4x when dense) but returned stale members after modifications, so it was rejected in
//   favour of the stronger guarantees. begin() uses the generic search, which is cheaper than
//   descending from the top when the smallest member is near the start.
//
// MODIFICATION
//   erase clears the bit and, if the word became empty, erases the word's number from the
//   summary. erase_if erases through erase() so that every level is consistent at each step: the
//   predicate may iterate the set, which reads the summary. clear zeroes the words named by the
//   summary's bits and then clears the summary the same way, so it costs O(occupied words).
//   extract counts the bits over the occupied-word list it needs anyway and reserves exactly,
//   rather than calling size(): measured about 2x faster for dense sets than letting the vector
//   grow, while a separate size() pass would cost as much as a sparse extraction.
//
// CAPACITY CHANGES
//   reserve grows every level (the summary recursively) and reserves storage first, so the only
//   calls that can throw happen before anything changes: a strong exception guarantee. Old
//   padding bits are already zero, so growth needs no clearing. There is no in-place shrink:
//   clone(n) builds a fresh set of the new size, copies the whole words that still exist and
//   masks off the padding bits of the last word, and shrink_to_fit uses it. An in-place
//   version had to resize, create or drop summary levels and needed a rollback, which was not
//   worth the complexity.
//
// WORDS, ATOMICS AND PLATFORM
//   Set expressions are private node types (Leaf, And, Or, Xor, Minus) under a CRTP base, Expr,
//   that holds the public interface. Each node answers next(w) (first candidate word >= w),
//   word(w) and cap(), reached only through the private Access struct. block_range_t is the same
//   splittable range over a Leaf.
//   The words are plain integers, not std::atomic, so that every exclusive operation compiles to
//   ordinary loads and stores; only insert<concurrent> goes through std::atomic_ref. Bits at or
//   above capacity() in the last word are always zero (clone(n) maintains this). std::atomic_ref
//   needs lock-free 64-bit atomics (static_assert at the end of the file) and aligned storage
//   (asserted in the constructor).
/// @file
/// @brief index_set: a compact set of 32-bit indices with constant-time insert, erase, lookup and iteration.
#pragma once

#include <algorithm>
#include <atomic>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace mmj::containers {

/// @brief Insertion mode for index_set::insert<Mode>(): the caller guarantees that no other thread touches the set during the call. The default, as for every other call and for the standard containers.
struct exclusive {};
/// @brief Insertion mode for index_set::insert<Mode>(): any number of threads may call `insert<concurrent>` at the same time (lock-free), with no other call on the set in the same phase.
struct concurrent {};
/// @brief An insertion mode: exclusive or concurrent.
/// @tparam M The type to test.
template <class M> concept insert_mode = std::same_as<M, exclusive> || std::same_as<M, concurrent>;

/// @brief A set of unsigned integer indices drawn from a fixed range `[0, capacity)`, up to 2^32, stored as one bit per possible index.
///
/// Use it in place of `std::set<std::uint32_t>` or `std::unordered_set` when the indices come
/// from a known range, such as vertex or element numbers, and many of them are used: for marking
/// work, removing duplicates, visiting in order, and combining sets, on one thread or many.
/// 100 million indices fit in 12.7 MB.
///
/// @code
/// index_set pending(vertexCount);       // members are indices in [0, vertexCount)
/// pending.insert(v);                    // inserting a duplicate does nothing
/// pending.insert<concurrent>(v);        // the same, callable from many threads at once
/// pending.erase(v);
/// if (pending.contains(v)) ...
/// for (auto v : pending) ...            // ascending
/// pending.for_each(f);                  // the same, faster, if f does not modify the set
/// (pending - done).for_each(f);         // lazy set algebra: & | ^ -, nothing is allocated
/// auto work = pending.extract();        // removes every member, as a sorted vector
/// @endcode
///
/// - **Constant time.** insert and erase touch at most 6 words and an iterator step reads at
///   most 11, whatever the number of members (formally O(log64 capacity), at most 6 levels).
///   Iterating n members is O(n). size() is the exception: it is linear; use empty().
/// - **Iterators hold positions**, so no member function invalidates them, not even erase of
///   their own member; only moving or destroying the set does. Members come out ascending.
/// - **Threads.** As for the standard containers, const calls may overlap and modifying calls
///   may not, with one exception: any number of threads may call `insert<concurrent>` at once
///   (lock-free), with no other kind of call in the same phase.
/// - **Fast and parallel traversal.** for_each(), for_each_block() and blocks() visit the members
///   faster than iterators, but the set must not change while they run. blocks() is a TBB Range;
///   parallel_for_each() in index_set_parallel.hpp wraps it.
/// - **Set expressions.** `a & b`, `a | b`, `a ^ b` and `a - b` return lazy expressions that
///   refer to their operands, computed a word at a time during traversal, with `for_each()`,
///   `for_each_block()`, `blocks()`, `empty()`, `capacity()` and `to_set()`. Their operands must
///   outlive them; temporaries are refused at compile time. `|=`, `&=` and `-=` work in place.
/// - Move-only: copy with clone(). Memory depends on the capacity, not on the number of members.
///
/// The header comment of index_set.hpp has the full complexity table and implementation notes.
///
/// [Benchmark results for index_set](results.html#index_set)
/// @see index_map, parallel_for_each
class index_set {
public:
    using value_type = std::uint32_t;  ///< Members are 32-bit unsigned indices.
    static constexpr std::size_t npos = ~std::size_t{0};  ///< Not an index: the default capacity of from_span().

    /// @brief The largest capacity: 2^32, since members are 32-bit indices (SIZE_MAX where `size_t` is 32 bits).
    ///
    /// Largest capacity: members are 32-bit indices, so 2^32. Platform limit: where size_t is 32
    /// bits, 2^32 does not fit, so the cap is SIZE_MAX (2^32 - 1) and index 0xFFFFFFFF cannot be
    /// used. 32-bit targets are not a goal of this library; they work, with that one index fewer.
    /// @return The maximum capacity.
    static constexpr std::size_t max_size() {
        constexpr std::uint64_t full = std::uint64_t{std::numeric_limits<value_type>::max()} + 1;
        return full <= std::numeric_limits<std::size_t>::max() ? std::size_t(full)
                                                                : std::numeric_limits<std::size_t>::max();
    }

    /// @brief How many internal levels a set of this capacity uses, at most 6 (diagnostics, mainly for tests).
    ///
    /// Diagnostics: how many internal levels a set of this capacity uses (at most 6; see
    /// IMPLEMENTATION NOTES). Mainly for tests.
    ///
    /// Complexity: O(1)   constexpr; at most 6 iterations.
    /// @param capacity The capacity.
    /// @return The number of levels.
    static constexpr std::size_t levels(std::size_t capacity) {
        std::size_t count = 0, n = capacity;
        do { n = words_for(n); ++count; } while (n > 1);
        return count;
    }

    /// @brief An empty set of capacity 0.
    ///
    /// Members are indices in [0, capacity). Like std::vector::capacity, size() <= capacity()
    /// always holds, because each index can be a member at most once.
    index_set() : index_set(0) {}                          // empty, capacity 0

    /// @brief Builds a set from a list of indices.
    ///
    /// Build a set from a list of indices.
    ///
    /// @code
    /// auto a = index_set::from_span(ids);                       // capacity = max + 1 (0 if empty)
    /// auto b = index_set::from_span(ids, mesh.vertexCount());   // exact capacity; every id must be below it
    /// @endcode
    ///
    /// Complexity: O(N + C)   N inserts and C/64 words zeroed, plus O(N) to find the maximum when C is omitted.
    /// @param values The indices to insert.
    /// @param capacity The capacity; by default the largest value plus 1 (0 if `values` is empty).
    /// @pre Every value is below `capacity`.
    /// @return The new set.
    static index_set from_span(std::span<const std::uint32_t> values, std::size_t capacity = npos) {
        if (capacity == npos)
            capacity = values.empty() ? 0 : std::size_t{*std::max_element(values.begin(), values.end())} + 1;
        index_set set(capacity);
        for (std::uint32_t v : values) {
            assert(v < capacity);
            set.insert(v);
        }
        return set;
    }

    /// @brief An empty set for indices in `[0, capacity)`. Throws `std::length_error` if `capacity > max_size()`.
    ///
    /// Complexity: O(C)   zeroes C/64 words (and a further 1/64 of that for each summary level).
    /// @param capacity The capacity: every member must be below it.
    explicit index_set(std::size_t capacity)
        : capacity_(capacity), bits_(words_for(capacity)) {
        if (capacity > max_size())
            throw std::length_error("index_set capacity exceeds 32-bit index range");
        assert(reinterpret_cast<std::uintptr_t>(bits_.data()) % std::atomic_ref<std::uint64_t>::required_alignment == 0);
        if (bits_.size() > 1) summary_ = std::make_unique<index_set>(bits_.size());
    }
    /// @brief Takes `o`'s members and capacity in O(1).
    ///
    /// Complexity: O(1)   move construction and move assignment.
    /// The moved-from set is left empty with capacity 0, fully usable (reserve() revives it).
    /// Invalidates iterators, see above.
    /// @param o The set to move from; it is left empty with capacity 0, fully usable (reserve() revives it).
    index_set(index_set&& o) noexcept
        : capacity_(std::exchange(o.capacity_, 0)), bits_(std::move(o.bits_)), summary_(std::move(o.summary_)) {
        o.bits_.clear();
    }
    /// @brief Takes `o`'s members and capacity in O(1); `o` is left empty with capacity 0.
    /// @param o The set to move from.
    /// @return `*this`.
    index_set& operator=(index_set&& o) noexcept {
        if (this != &o) {
            capacity_ = std::exchange(o.capacity_, 0);
            bits_     = std::move(o.bits_);
            summary_  = std::move(o.summary_);
            o.bits_.clear();
        }
        return *this;
    }

    /// @brief The capacity: every member is below it. O(1).
    ///
    /// Complexity: O(1)
    /// @return The capacity.
    std::size_t capacity() const { return capacity_; }   // indices must be < capacity()
    /// @brief The number of internal levels of this set; equals levels(capacity()). Diagnostics.
    ///
    /// Diagnostics: the number of internal levels of this set; equals levels(capacity()).
    ///
    /// Complexity: O(L) = O(1)   L is at most 6.
    /// @return The number of levels.
    std::size_t levels() const { return 1 + (summary_ ? summary_->levels() : 0); }

    // ---- Insertion -----------------------------------------------------------------

    /// @brief Adds `i`. Inserting a member that is already present does nothing and costs one read.
    ///
    /// Adds i (requires i < capacity()). Inserting a member that is already present does nothing
    /// and costs one read.
    /// Like every other call, and like the standard containers, insert() assumes the caller has
    /// exclusive access. To insert from many threads at once, ask for the concurrent mode:
    ///
    /// @code
    /// parallel_for(touched.size(), [&](size_t k) { pending.insert<concurrent>(touched[k]); });
    /// @endcode
    ///
    /// insert<concurrent> is lock-free and the threads may all insert the same index. Do not mix it
    /// with any other call from another thread in the same phase, including the default insert().
    /// The default is faster when only one thread is inserting (measured up to 4.6x for sequential
    /// inserts, about 1.5x for random ones); duplicates cost the same in both modes.
    ///
    /// Complexity: O(1)   at most L (6) words; a member already present costs one read. The concurrent
    ///
    /// @code
    /// mode is lock-free: no waiting, whatever the other threads do.
    /// @endcode
    /// @tparam Mode exclusive (the default) or concurrent.
    /// @param i The index to add.
    /// @pre `i < capacity()`.
    template <insert_mode Mode = exclusive>
    void insert(std::size_t i) {
        assert(i < capacity_);
        const std::size_t w = word_of(i);
        const std::uint64_t bit = mask_of(i);
        if constexpr (std::same_as<Mode, concurrent>) {
            std::atomic_ref<std::uint64_t> cell(bits_[w]);
            if (cell.load(kRelaxed) & bit) return;                   // already a member
            if (cell.fetch_or(bit, kRelaxed) != 0) return;           // word was occupied: its summary bit is set,
                                                                     // or the thread that occupied it will set it
        } else {
            const std::uint64_t old = bits_[w];
            if (old & bit) return;                                   // already a member
            bits_[w] = old | bit;
            if (old != 0) return;                                    // word was occupied: summary bit already set
        }
        if (summary_) summary_->insert<Mode>(w);                     // newly occupied word
    }

    // ---- Queries -------------------------------------------------------------------

    /// @brief Whether `i` is a member; total like std::set::contains, so false for any `i >= capacity()`.
    ///
    /// Membership test, total like std::set::contains: false for any i >= capacity().
    ///
    /// Complexity: O(1)   one word read.
    /// @param i The index to test.
    /// @return true if `i` is a member.
    bool contains(std::size_t i) const { return i < capacity_ && (word(word_of(i)) & mask_of(i)) != 0; }

    /// @brief Whether `i` is a member, like std::bitset::operator[] const, without the range check.
    ///
    /// Flag access, like std::bitset::operator[] const: true if i is a member.
    /// Unchecked fast path: requires i < capacity() (asserted in debug builds); use
    /// contains(i) when i may be out of range. Returns a plain bool, not a proxy, and there
    /// is no non-const overload, so `set[i] = true` does not compile. Change membership
    /// with insert(i) and erase(i). Note that iteration yields MEMBERS, not flags:
    ///
    /// @code
    /// for (VertexIndex v : set) ...   // visits members, and set[v] is true for each
    /// @endcode
    ///
    /// Complexity: O(1)   one word read.
    /// @param i The index to test.
    /// @pre `i < capacity()` (asserted in debug builds).
    /// @return true if `i` is a member.
    bool operator[](std::size_t i) const {
        assert(i < capacity_);
        return (word(word_of(i)) & mask_of(i)) != 0;
    }

    /// @brief The number of members equal to `i`: 1 if `i` is a member, otherwise 0, as std::set::count(key).
    ///
    /// Number of members equal to i: 1 if i is a member, otherwise 0 (std::set::count(key)).
    /// Total, like contains(). Note this takes a key; it is not std::bitset::count(), which
    /// counts all members (here that is size(), and it is linear).
    ///
    /// Complexity: O(1)   one word read.
    /// @param i The index to test.
    /// @return 1 or 0.
    std::size_t count(std::size_t i) const { return contains(i) ? 1 : 0; }

    /// @brief Whether the set has no members. Prefer this to `size() == 0`.
    ///
    /// Cheap test for "no members". Prefer this to size() == 0.
    ///
    /// Complexity: O(1)   at most L (6) word reads, no scanning.
    /// @return true if there are no members.
    bool empty() const { return summary_ ? summary_->empty() : first_word() == 0; }

    /// @brief The smallest member, or std::nullopt when the set is empty.
    ///
    /// Smallest and largest member, or std::nullopt when the set is empty. Together they give
    /// the range of the members. Constant time: at most 6 memory reads each, with no scanning.
    ///
    /// @code
    /// if (auto lo = pending.min()) { auto hi = *pending.max(); /* members lie in [*lo, hi] */ }
    /// @endcode
    ///
    /// Complexity: O(1)   each: at most L (6) word reads, no scanning.
    /// (On Windows, define NOMINMAX before <windows.h>, which otherwise defines min/max macros.)
    /// @return The smallest member.
    std::optional<value_type> min() const { const std::size_t i = lowest();  return i == npos ? std::nullopt : std::optional<value_type>(static_cast<value_type>(i)); }
    /// @brief The largest member, or std::nullopt when the set is empty. O(1): at most 6 word reads.
    /// @return The largest member.
    std::optional<value_type> max() const { const std::size_t i = highest(); return i == npos ? std::nullopt : std::optional<value_type>(static_cast<value_type>(i)); }

    /// @brief The number of members. Linear cost, not O(1).
    ///
    /// Number of members.
    ///
    /// WARNING: LINEAR COST, not O(1). It takes about as long as one pass over the set
    /// (std::distance(begin(), end()) is slower still). Do not call it in loops or hot paths. Use
    /// empty() for the "no members" test, and keep your own counter if you need the size often.
    ///
    /// Complexity: O(W)   one popcount per occupied word (W <= E and W <= C/64). Not O(1).
    /// @return The number of members.
    std::size_t size() const {
        std::size_t n = 0;
        for_each_occupied_word([&](std::size_t w) { n += std::popcount(word(w)); });
        return n;
    }

    // ---- Iteration: ascending members (guarantees in the header comment) ------------
    //   for (VertexIndex v : pending) ...
    // Complexity: begin(), lower_bound(), ++ and *: O(1)   at most 2L - 1 (11) word reads, typically 1.
    //             visiting all E members one by one: O(E).
    /// @brief A forward iterator over the members, ascending. It holds a position, so it stays valid when other members are inserted or erased.
    class const_iterator {
    public:
        using iterator_concept  = std::forward_iterator_tag;  ///< A forward iterator.
        using iterator_category = std::input_iterator_tag;   ///< Legacy tag: the reference is a value.
        using value_type        = std::uint32_t;  ///< A member.
        using reference         = value_type;  ///< Members are returned by value.
        using pointer           = void;  ///< No pointer type.
        using difference_type   = std::ptrdiff_t;  ///< `std::ptrdiff_t`.
        /// @brief A singular iterator, equal to end().
        const_iterator() = default;
        /// @brief The member. O(1).
        /// @return The member index.
        reference operator*() const { assert(position_ != npos); return static_cast<value_type>(position_); }
        /// @brief Steps to the next member: at most 11 word reads, typically 1.
        /// @return `*this`.
        const_iterator& operator++() { assert(position_ != npos); position_ = set_->next(position_ + 1); return *this; }
        /// @brief Steps to the next member.
        /// @return The iterator before the step.
        const_iterator operator++(int) { auto t = *this; ++*this; return t; }
        friend bool operator==(const const_iterator& a, const const_iterator& b) { return a.position_ == b.position_; }
    private:
        friend class index_set;
        const_iterator(const index_set* s, std::size_t cur) : set_(s), position_(cur) {}
        const index_set* set_ = nullptr;
        std::size_t     position_ = npos;                         // the position: a member index, or npos for end()
    };
    /// @brief An iterator to the smallest member, or end(). O(1).
    /// @return The first member's iterator.
    const_iterator begin() const { return {this, next(0)}; }
    /// @brief The iterator past the largest member.
    /// @return The end iterator.
    const_iterator end()   const { return {this, npos}; }
    /// @brief An iterator to the first member `>= i`, or end(), as std::set::lower_bound.
    ///
    /// First member >= i, or end().   (std::set::lower_bound)
    ///
    /// Complexity: O(1)   at most 11 word reads.
    /// @param i The index to search from.
    /// @return The iterator.
    const_iterator lower_bound(std::size_t i) const { return {this, next(i)}; }

    // ---- Fast traversal (the set must NOT be modified during the call) --------------
    // See FAST AND PARALLEL TRAVERSAL in the header comment.

    /// @brief Calls `f(member)` for each member, ascending: faster than iterating, but `f` must not change this set.
    ///
    /// Calls f(member) for each member, ascending. Faster than iterating (measured 5x to 9x at 50%
    /// to 100% density, 1.6x at 1%), but unlike iterators it does not tolerate modification: f must
    /// not change this set.
    ///
    /// @code
    /// set.for_each([&](VertexIndex v) { visit(v); });
    /// @endcode
    ///
    /// Complexity: O(E)   one pass: a step per block and a call of f per member.
    /// @tparam F A callable taking a `value_type`.
    /// @param f The function to call.
    template <class F>
    void for_each(F&& f) const {
        for_each_occupied_word([&](std::size_t w) { for_each_in_word(w, f); });
    }

    /// @brief One block of the set: a word holding at least one member, with the first index it covers.
    ///
    /// One block of the set: a word holding at least one member, with the first index it covers.
    /// A small value: it holds a copy of the block, so it is unaffected by later changes to the set
    /// and stays valid after the set is gone. Iterable (members ascending) and has for_each.
    class block_t {
    public:
        /// @brief A forward iterator over the block's members, ascending.
        class iterator {
        public:
            using iterator_concept  = std::forward_iterator_tag;  ///< A forward iterator.
            using iterator_category = std::input_iterator_tag;   ///< Legacy tag: the reference is a value.
            using value_type        = std::uint32_t;  ///< A member.
            using reference         = value_type;  ///< Members are returned by value.
            using pointer           = void;  ///< No pointer type.
            using difference_type   = std::ptrdiff_t;  ///< `std::ptrdiff_t`.
            /// @brief A singular iterator.
            iterator() = default;
            /// @brief The member.
            /// @return The member index.
            reference operator*() const { assert(remaining_); return value_type(base_ + std::countr_zero(remaining_)); }
            /// @brief Steps to the next member of the block.
            /// @return `*this`.
            iterator& operator++() { assert(remaining_); remaining_ &= remaining_ - 1; return *this; }
            /// @brief Steps to the next member of the block.
            /// @return The iterator before the step.
            iterator operator++(int) { auto t = *this; ++*this; return t; }
            friend bool operator==(const iterator& a, const iterator& b) { return a.remaining_ == b.remaining_; }
        private:
            friend class block_t;
            iterator(std::uint64_t m, std::size_t base) : remaining_(m), base_(base) {}
            std::uint64_t remaining_ = 0;        // members not yet visited; 0 is end()
            std::size_t   base_ = 0;
        };
        /// @brief The block's smallest member.
        /// @return An iterator to it.
        iterator begin() const { return {bits_, base_}; }
        /// @brief Past the block's largest member.
        /// @return The end iterator.
        iterator end()   const { return {0, base_}; }
        /// @brief Calls `f(member)` for each member of the block, ascending. O(members), at most 64.
        /// @tparam F A callable taking a `value_type`.
        /// @param f The function to call.
        template <class F>
        void for_each(F&& f) const {
            for (std::uint64_t m = bits_; m; m &= m - 1) f(value_type(base_ + std::countr_zero(m)));
        }
        /// @brief The number of members in the block, 1 to 64. O(1).
        /// @return The member count.
        std::size_t size()  const { return std::size_t(std::popcount(bits_)); }   // 1 to 64. O(1)
        /// @brief The block's smallest member. O(1).
        /// @return The smallest member.
        value_type  front() const { return value_type(base_ + std::countr_zero(bits_)); }       // smallest. O(1)
        /// @brief The block's largest member. O(1).
        /// @return The largest member.
        value_type  back()  const { return value_type(base_ + std::bit_width(bits_) - 1); }     // largest. O(1)
    private:
        friend class index_set;
        block_t(std::uint64_t bits, std::size_t base) : bits_(bits), base_(base) {}
        std::uint64_t bits_;             // never 0
        std::size_t   base_;             // the first index of the block, a multiple of 64
    };

    /// @brief Calls `f(block_t)` once for each block (a word holding at least one member), ascending.
    ///
    /// Calls f(block_t) once for each block (a word holding at least one member), ascending.
    /// For batching per block (one lock, one prefetch or one output slot per block). f must not
    /// change this set.
    ///
    /// @code
    /// set.for_each_block([&](index_set::block_t ws) { for (VertexIndex v : ws) visit(v); });
    /// @endcode
    ///
    /// Complexity: O(W)   a step and a call of f per block.
    /// @tparam F A callable taking a block_t.
    /// @param f The function to call; it must not change this set.
    template <class F>
    void for_each_block(F&& f) const {
        for_each_occupied_word([&](std::size_t w) { f(block_t(word(w), index_of(w, 0))); });
    }

private:
    // ---- Lazy set expressions and word ranges (private types; see SET EXPRESSIONS) ----------
    // Every expression node answers three questions, asked only through Access so that they stay
    // out of the public interface:
    //   next(w)   the first word >= w that may be non-zero, or npos. The summaries do the skipping.
    //   word(w)   the value of word w (0 at and past the node's word count).
    //   cap()     the capacity of the result.
    struct Access {
        template <class E> static std::size_t   next(const E& e, std::size_t w) { return e.next(w); }
        template <class E> static std::uint64_t word(const E& e, std::size_t w) { return e.word(w); }
        template <class E> static std::size_t   cap(const E& e)                 { return e.cap(); }
    };
    template <class D> class Expr;
    class Leaf;
    template <class A, class B> class And;
    template <class A, class B> class Or;
    template <class A, class B> class Xor;
    template <class A, class B> class Minus;

    // A splittable range over the candidate words of an expression (for a plain set: its used
    // words). Public as index_set::block_range_t; the interface is documented there.
    /// @brief The type of block_range_t: a splittable range over the candidate words of a set or set expression.
    /// @tparam E The expression type.
    template <class E>
    class Range {
    public:
        /// @brief Whether the range holds no candidate word (TBB Range concept).
        /// @return true if empty.
        bool empty() const { return begin_word_ >= end_word_; }
        /// @brief Whether the range is worth splitting: more than the grain size, with a candidate word in each half (TBB Range concept).
        /// @return true if it can be split.
        bool is_divisible() const {
            return !empty() && end_word_ - begin_word_ > grain_ && Access::next(expr_, begin_word_ + 1) < end_word_;
        }
        /// @brief The splitting constructor (TBB Range concept): takes the upper half of `r`, which keeps the lower half. A proportional split is treated as halving.
        /// @tparam Split `tbb::split` or `tbb::proportional_split`.
        /// @param r The range to split.
        template <class Split>
        Range(Range& r, Split) : expr_(r.expr_), end_word_(r.end_word_), grain_(r.grain_) {
            assert(r.is_divisible());
            const std::size_t mid = r.begin_word_ + (r.end_word_ - r.begin_word_) / 2;   // > r.begin_word_, so r keeps a candidate
            begin_word_   = Access::next(expr_, mid);
            r.end_word_ = mid;
        }
        /// @brief Calls `f(member)` for each member in the range, ascending.
        /// @tparam F A callable taking a `value_type`.
        /// @param f The function to call.
        template <class F>
        void for_each(F&& f) const {
            for (std::size_t w = begin_word_; w < end_word_; w = Access::next(expr_, w + 1))
                for (std::uint64_t m = Access::word(expr_, w); m; m &= m - 1)
                    f(value_type(index_of(w, std::countr_zero(m))));
        }
        /// @brief Calls `f(block_t)` for each block in the range, ascending.
        /// @tparam F A callable taking a block_t.
        /// @param f The function to call.
        template <class F>
        void for_each_block(F&& f) const {
            for (std::size_t w = begin_word_; w < end_word_; w = Access::next(expr_, w + 1))
                if (const std::uint64_t m = Access::word(expr_, w)) f(block_t(m, index_of(w, 0)));
        }

        // The range is also a forward range of its blocks, as block_t values, ascending:
        //   for (index_set::block_t b : s.blocks()) for (auto v : b) visit(v);
        // Each ++ jumps to the next candidate word through the summary levels, so empty regions
        // cost one step, not one per empty word. A candidate whose computed word is empty (possible
        // in an expression such as a & b) is skipped.
        /// @brief A forward iterator over the range's blocks, ascending; each step skips empty regions through the summary levels.
        class iterator {
        public:
            using iterator_concept  = std::forward_iterator_tag;  ///< A forward iterator.
            using iterator_category = std::forward_iterator_tag;  ///< A forward iterator.
            using value_type        = block_t;  ///< A block.
            using reference         = block_t;  ///< Blocks are returned by value.
            using difference_type   = std::ptrdiff_t;  ///< `std::ptrdiff_t`.
            /// @brief A singular iterator.
            iterator() = default;
            /// @brief The current block.
            /// @return The block.
            block_t operator*() const { return block_t(word_bits_, index_of(word_, 0)); }
            /// @brief Steps to the next non-empty block.
            /// @return `*this`.
            iterator& operator++() { word_ = Access::next(range_->expr_, word_ + 1); settle(); return *this; }
            /// @brief Steps to the next non-empty block.
            /// @return The iterator before the step.
            iterator operator++(int) { iterator t = *this; ++*this; return t; }
            friend bool operator==(const iterator& a, const iterator& b) { return a.word_ == b.word_; }
        private:
            friend class Range;
            iterator(const Range* r, std::size_t w) : range_(r), word_(w) { settle(); }
            // Moves forward to the first block at or after word_, or to the end (word_ == end_word_).
            void settle() {
                for (; word_ < range_->end_word_; word_ = Access::next(range_->expr_, word_ + 1))
                    if ((word_bits_ = Access::word(range_->expr_, word_)) != 0) return;
                word_ = range_->end_word_;
            }
            const Range*  range_ = nullptr;
            std::size_t   word_ = 0;
            std::uint64_t word_bits_ = 0;
        };
        /// @brief The range's first block.
        /// @return An iterator to it.
        iterator begin() const { return iterator(this, begin_word_); }
        /// @brief Past the range's last block.
        /// @return The end iterator.
        iterator end()   const { iterator e; e.range_ = this; e.word_ = end_word_; return e; }
    private:
        friend class index_set;
        template <class> friend class Expr;
        Range(const E& e, std::size_t grain)
            : expr_(e), begin_word_(Access::next(e, 0)), end_word_(words_for(Access::cap(e))),
              grain_(std::max<std::size_t>(1, grain)) {}
        E           expr_;
        std::size_t begin_word_;      // a candidate word, or >= end_word_ (npos) when the range is empty
        std::size_t end_word_;      // one past the last word of the range
        std::size_t grain_;   // do not split ranges of `grain` words or fewer
    };

// The four binary operators of an expression type D. The make functions are members of Expr, so
// that they may name the private node types; the friends only forward to them.
#define MMJ_INDEX_SET_EXPR_OP(OP, NODE)                                                              \
    template <class R> requires isOperand<R>                                                          \
    friend auto operator OP(const D& l, R&& r) { return Expr::make##NODE(l, r); }                     \
    friend auto operator OP(const index_set& l, const D& r) { return Expr::make##NODE(l, r); }         \
    friend void operator OP(const index_set&&, const D&) = delete;   /* a temporary would dangle */    \
    friend void operator OP(const D&, const index_set&&) = delete;
#define MMJ_INDEX_SET_EXPR_MAKE(NODE)                                                                \
    template <class L, class R>                                                                       \
    static auto make##NODE(const L& l, const R& r) { return NODE<NodeOf<L>, NodeOf<R>>(node(l), node(r)); }

    // The public interface of every expression (see SET EXPRESSIONS), as a CRTP base.
    template <class D>
    class Expr {
        template <class T> static constexpr bool isExpr = std::is_base_of_v<Expr<T>, T>;
        // An lvalue index_set or any expression. Temporary sets are refused: the node would dangle.
        template <class R> static constexpr bool isOperand =
            (std::same_as<std::remove_cvref_t<R>, index_set> && std::is_lvalue_reference_v<R>) ||
            isExpr<std::remove_cvref_t<R>>;
        template <class R> using NodeOf =
            std::conditional_t<std::same_as<std::remove_cvref_t<R>, index_set>, Leaf, std::remove_cvref_t<R>>;
    public:
        // f(member) for each member of the result, ascending.
        template <class F> void for_each(F&& f) const { whole().for_each(f); }
        // f(block_t) for each block of the result, ascending.
        template <class F> void for_each_block(F&& f) const { whole().for_each_block(f); }
        // The result as a splittable range for parallel traversal (see block_range_t).
        Range<D> blocks(std::size_t grainWords = 16) const { return Range<D>(self(), grainWords); }
        // True if the result has no members. Stops at the first non-empty word.
        bool empty() const {
            for (std::size_t w = Access::next(self(), 0); w != npos; w = Access::next(self(), w + 1))
                if (Access::word(self(), w)) return false;
            return true;
        }
        // The capacity of the result: the smaller one for &, the larger for | and ^, a's for a - b.
        std::size_t capacity() const { return Access::cap(self()); }
        // The result as a new index_set of capacity(), built a whole word at a time.
        index_set to_set() const {
            index_set out(capacity());
            for (std::size_t w = Access::next(self(), 0); w != npos; w = Access::next(self(), w + 1))
                if (const std::uint64_t m = Access::word(self(), w)) {
                    out.bits_[w] = m;
                    if (out.summary_) out.summary_->insert(w);
                }
            return out;
        }

        MMJ_INDEX_SET_EXPR_OP(&, And)
        MMJ_INDEX_SET_EXPR_OP(|, Or)
        MMJ_INDEX_SET_EXPR_OP(^, Xor)
        MMJ_INDEX_SET_EXPR_OP(-, Minus)

    private:
        static Leaf node(const index_set& s) { return Leaf(s); }
        template <class E> static const E& node(const Expr<E>& e) { return static_cast<const E&>(e); }
        MMJ_INDEX_SET_EXPR_MAKE(And)
        MMJ_INDEX_SET_EXPR_MAKE(Or)
        MMJ_INDEX_SET_EXPR_MAKE(Xor)
        MMJ_INDEX_SET_EXPR_MAKE(Minus)

        const D& self() const { return static_cast<const D&>(*this); }
        Range<D> whole() const { return Range<D>(self(), 1); }
    };
#undef MMJ_INDEX_SET_EXPR_OP
#undef MMJ_INDEX_SET_EXPR_MAKE

    // A set as an expression operand. Holds a pointer, so expressions are copyable and assignable.
    class Leaf : public Expr<Leaf> {
    public:
        explicit Leaf(const index_set& s) : set_(&s) {}
    private:
        friend struct Access;
        std::size_t   next(std::size_t w) const { return set_->next_word(w); }
        std::uint64_t word(std::size_t w) const { return w < set_->bits_.size() ? set_->bits_[w] : 0; }
        std::size_t   cap() const { return set_->capacity_; }
        const index_set* set_;
    };

    // a & b. Candidates: words used by both, found by leapfrogging the two operands' next().
    template <class A, class B>
    class And : public Expr<And<A, B>> {
    public:
        And(const A& a, const B& b) : a_(a), b_(b) {}
    private:
        friend struct Access;
        std::size_t next(std::size_t w) const {
            for (;;) {
                if ((w = Access::next(a_, w)) == npos) return npos;
                const std::size_t v = Access::next(b_, w);
                if (v == w || v == npos) return v;
                w = v;
            }
        }
        std::uint64_t word(std::size_t w) const { return Access::word(a_, w) & Access::word(b_, w); }
        std::size_t   cap() const { return std::min(Access::cap(a_), Access::cap(b_)); }
        A a_;
        B b_;
    };

    // a | b. Candidates: words used by either (npos is the largest value, so min merges).
    template <class A, class B>
    class Or : public Expr<Or<A, B>> {
    public:
        Or(const A& a, const B& b) : a_(a), b_(b) {}
    private:
        friend struct Access;
        std::size_t   next(std::size_t w) const { return std::min(Access::next(a_, w), Access::next(b_, w)); }
        std::uint64_t word(std::size_t w) const { return Access::word(a_, w) | Access::word(b_, w); }
        std::size_t   cap() const { return std::max(Access::cap(a_), Access::cap(b_)); }
        A a_;
        B b_;
    };

    // a ^ b. Candidates as for |; a candidate word is empty where the two words are equal.
    template <class A, class B>
    class Xor : public Expr<Xor<A, B>> {
    public:
        Xor(const A& a, const B& b) : a_(a), b_(b) {}
    private:
        friend struct Access;
        std::size_t   next(std::size_t w) const { return std::min(Access::next(a_, w), Access::next(b_, w)); }
        std::uint64_t word(std::size_t w) const { return Access::word(a_, w) ^ Access::word(b_, w); }
        std::size_t   cap() const { return std::max(Access::cap(a_), Access::cap(b_)); }
        A a_;
        B b_;
    };

    // a - b. Candidates: the words used by a. b's summary cannot exclude any: a non-empty word of
    // b may or may not cover a's bits.
    template <class A, class B>
    class Minus : public Expr<Minus<A, B>> {
    public:
        Minus(const A& a, const B& b) : a_(a), b_(b) {}
    private:
        friend struct Access;
        std::size_t   next(std::size_t w) const { return Access::next(a_, w); }
        std::uint64_t word(std::size_t w) const { return Access::word(a_, w) & ~Access::word(b_, w); }
        std::size_t   cap() const { return Access::cap(a_); }
        A a_;
        B b_;
    };

public:
    /// @brief A splittable range over the blocks (used words) of a set, for parallel traversal; it models the TBB Range concept.
    ///
    /// A splittable range over the blocks (used words) of a set (or of a set expression), for parallel
    /// traversal. It models the TBB Range concept, so it works with tbb::parallel_for and
    /// tbb::parallel_reduce (and any scheduler that splits ranges recursively); the scheduler
    /// balances the load. Splitting never divides a word, so each member belongs to exactly one
    /// subrange, and subranges never share a word. Empty regions are skipped through the summary
    /// levels and never become tasks. Its calls:
    ///
    /// @code
    /// empty(), is_divisible(), and the splitting constructor block_range_t(block_range_t&, tbb::split)
    ///   (given tbb::proportional_split, the proportion is ignored and the range is halved);
    /// for_each(f)             f(member) for each member in the range, ascending;
    /// for_each_block(f)       f(block_t) for each block in the range, ascending;
    /// begin(), end()          the range is a forward range of its blocks, as block_t:
    ///                         for (index_set::block_t b : r) { ... }
    /// @endcode
    ///
    /// The set must not be modified, moved or destroyed while a block_range_t of it is in use.
    ///
    /// @code
    /// tbb::parallel_for(set.blocks(), [&](const index_set::block_range_t& r) {
    ///     r.for_each([&](VertexIndex v) { visit(v); });
    /// });
    /// @endcode
    ///
    /// or simply parallel_for_each(set, f) from index_set_parallel.hpp. The range of an expression,
    /// (a & b).blocks(), has another type: take it as `const auto&` in the body.
    ///
    /// Complexity: construction, empty(), is_divisible() and splitting: O(1) for a set, at most
    ///
    /// @code
    /// 2L - 1 word reads each. for_each: O(members in the range), like index_set::for_each.
    /// @endcode
    using block_range_t = Range<Leaf>;

    /// @brief The whole set as a block_range_t, for parallel traversal.
    ///
    /// The whole set as a block_range_t. grainWords is the scheduler's grain size in words (64 indices
    /// each): a range of that many words or fewer is not split further. Lower it when the work per
    /// member is large or very uneven.
    ///
    /// Complexity: O(1)   at most 2L - 1 word reads, to find the first block.
    /// @param grainWords The grain size in words (64 indices each): a range of that many words or fewer is not split further. Lower it when the work per member is large or very uneven.
    /// @return The range.
    block_range_t blocks(std::size_t grainWords = 16) const { return block_range_t(Leaf(*this), grainWords); }

    // ---- Set expressions (see SET EXPRESSIONS in the header comment) ----------------------------
    // a & b, a | b, a ^ b, a - b: lazy, computed during traversal, nothing is allocated.
    //   (pending - done).for_each([&](VertexIndex v) { ... });
    //   index_set both = (a & b).to_set();
    // Temporaries are refused, because the expression would refer to a destroyed set.
#define MMJ_INDEX_SET_SET_OP(OP, NODE)                                                               \
    friend auto operator OP(const index_set& a, const index_set& b) { return NODE<Leaf, Leaf>(Leaf(a), Leaf(b)); } \
    friend void operator OP(const index_set&&, const index_set&)  = delete;                            \
    friend void operator OP(const index_set&,  const index_set&&) = delete;                            \
    friend void operator OP(const index_set&&, const index_set&&) = delete;
    MMJ_INDEX_SET_SET_OP(&, And)
    MMJ_INDEX_SET_SET_OP(|, Or)
    MMJ_INDEX_SET_SET_OP(^, Xor)
    MMJ_INDEX_SET_SET_OP(-, Minus)
#undef MMJ_INDEX_SET_SET_OP

    // ---- Modification (not for concurrent use) -------------------------------------

    /// @brief Removes `i` if it is a member, as std::set::erase(key).
    ///
    /// Removes i if it is a member. Returns the number removed, 0 or 1 (std::set::erase(key)).
    /// Total, like contains(): any i is accepted, and i >= capacity() removes nothing.
    ///
    /// Complexity: O(1)   at most L (6) words.
    /// @param i The index to remove; any value is accepted, and `i >= capacity()` removes nothing.
    /// @return The number removed, 0 or 1.
    std::size_t erase(std::size_t i) {
        if (!contains(i)) return 0;                                  // total, like contains()
        const std::size_t w = word_of(i);
        store_word(w, word(w) & ~mask_of(i));
        return 1;
    }
    /// @brief Removes the member at `pos`, as std::set::erase(iterator).
    ///
    /// Removes the member at pos and returns an iterator to the next member
    /// (std::set::erase(iterator)). Iterators stay valid, see the header comment.
    ///
    /// Complexity: O(1)   an erase and a lower_bound.
    /// @param pos An iterator to a member.
    /// @return An iterator to the next member, or end().
    const_iterator erase(const_iterator pos) {
        const std::size_t i = *pos;
        erase(i);
        return lower_bound(i + 1);
    }

    /// @brief Raises the capacity to at least `newCapacity`; never shrinks it and never removes members.
    ///
    /// Raise the capacity to at least newCapacity (exclusive phase only: not concurrent with any
    /// other call). It never shrinks the capacity and never removes members: a request that is
    /// not larger than capacity() does nothing. To shrink, copy into a smaller set with clone(n).
    /// After reserve(n), indices below n may be inserted. Unlike std::vector::reserve, capacity()
    /// is exactly n and is a hard limit on index values, not an allocation hint.
    ///
    /// @code
    /// * The new indices are non-members; existing members are kept.
    /// * Iterators stay valid (they hold positions). Block ranges from blocks() are invalidated.
    /// * Strong exception guarantee: if memory runs out (std::bad_alloc) the set is unchanged.
    ///   Throws std::length_error above max_size().
    /// @endcode
    ///
    /// Complexity: O(n)   where n = newCapacity: the added words are zeroed, and the existing words are
    ///
    /// @code
    /// copied if the storage reallocates. O(1) when n <= capacity(). The capacity becomes exactly n and
    /// std::vector::reserve typically allocates exactly what it is asked for, so calling this every round
    /// with a slightly larger n reallocates and copies every round. Reserve headroom once instead.
    /// pending.reserve(vertexCount);     // after new vertices were created, between rounds
    /// @endcode
    /// @param newCapacity The capacity wanted. Throws `std::length_error` above max_size().
    void reserve(std::size_t newCapacity) {
        if (newCapacity > max_size()) throw std::length_error("index_set capacity exceeds 32-bit index range");
        if (newCapacity <= capacity_) return;
        const std::size_t newWords = words_for(newCapacity);

        bits_.reserve(newWords);                                    // may throw; nothing has changed yet
        if (summary_) {
            summary_->reserve(newWords);                            // recursion: one bit per word
        } else if (newWords > 1) {                                  // was one word: create the summary
            summary_ = std::make_unique<index_set>(newWords);
            if (first_word() != 0) summary_->insert(0);
        }
        bits_.resize(newWords, 0);                                  // already reserved: cannot throw
        capacity_ = newCapacity;                                    // old padding bits were zero, so no clearing
    }

    /// @brief Reduces capacity() to max() + 1, the smallest that still holds every member, releasing the memory beyond it.
    ///
    /// Reduce capacity() to max() + 1: the smallest capacity that still holds every member (0 for an
    /// empty set), releasing the memory beyond it. No member is removed. exclusive phase only.
    /// Unlike std::vector::shrink_to_fit this is exact, not a request. Afterwards only indices
    /// below the new capacity may be inserted; call reserve() to raise it again.
    ///
    /// Strong exception guarantee. Iterators stay valid; block ranges from blocks() are invalidated. Cost: it
    /// builds a copy, so it is proportional to the new capacity and needs the memory of a second
    /// set while it runs.
    ///
    /// Complexity: O(c + W)   where c is the capacity after shrinking: it builds a copy, zeroing c/64
    ///
    /// @code
    /// words and copying the W occupied ones.
    /// pending.shrink_to_fit();
    /// @endcode
    void shrink_to_fit() {
        const std::optional<value_type> hi = max();
        const std::size_t fit = hi ? std::size_t{*hi} + 1 : 0;
        if (fit < capacity_) *this = clone(fit);
    }

    /// @brief Removes every member. The cost depends on the number of members, not on the capacity.
    ///
    /// Removes every member. The cost depends on the number of members, not on the capacity, so
    /// clearing a sparse set is fast.
    ///
    /// Complexity: O(W)   one word zeroed per occupied word (W <= E), whatever the capacity.
    void clear() {
        if (!summary_) { if (!bits_.empty()) bits_[0] = 0; return; }
        summary_->for_each_occupied_word([&](std::size_t sw) {
            for (std::uint64_t m = summary_->word(sw); m; m &= m - 1)
                bits_[index_of(sw, std::countr_zero(m))] = 0;
        });
        summary_->clear();
    }

    /// @brief Removes every member and returns them in ascending order.
    ///
    /// Removes every member and returns them in ascending order (like std::set::extract, it
    /// removes what it returns). The cost is proportional to the number of members.
    ///
    /// @code
    /// auto work = pending.extract();
    /// @endcode
    ///
    /// Complexity: O(E)   a pass to count, a pass to list, then clear(): O(W) + O(E) + O(W). Memory O(E)
    ///
    /// @code
    /// for the result.
    /// @endcode
    /// @return The former members, ascending.
    std::vector<value_type> extract() {
        const std::vector<std::uint32_t> words = occupied_words();
        std::size_t n = 0;
        for (std::uint32_t w : words) n += std::popcount(word(w));
        std::vector<value_type> out;
        out.reserve(n);
        for (std::uint32_t w : words) for_each_in_word(w, [&](value_type v) { out.push_back(v); });
        clear();
        return out;
    }

    /// @brief A deep copy (the class is move-only).
    ///
    /// Deep copy (the class is move-only). clone(n) copies into a set of capacity n instead:
    /// members >= n are left out. Since there is no in-place shrink, this is how to shrink a set
    /// (it can also raise the capacity). The source is not modified.
    ///
    /// @code
    /// s = s.clone(smaller);                    // shrink, dropping members >= smaller
    /// index_set copy = s.clone();               // plain copy
    /// @endcode
    ///
    /// Complexity: O(n + W)   where n is the new capacity: n/64 words zeroed and W words copied. It needs
    ///
    /// @code
    /// the memory of a second set while it runs.
    /// @endcode
    /// @return The copy.
    index_set clone() const { return clone(capacity_); }
    /// @brief A copy with capacity `newCapacity`, leaving out members `>= newCapacity`: how to shrink a set, or raise its capacity.
    /// @param newCapacity The capacity of the copy.
    /// @return The copy.
    index_set clone(std::size_t newCapacity) const {
        index_set c(newCapacity);                                    // right size, every level, empty
        for_each_occupied_word([&](std::size_t w) {                    // copy the whole words that still exist
            if (w < c.bits_.size()) {
                c.bits_[w] = word(w);
                if (c.summary_) c.summary_->insert(w);
            }
        });
        // Bits of the last word at or above newCapacity (padding) must be zero: mask them off. (Not
        // through erase(), which is total and ignores indices >= capacity().)
        const std::size_t last = c.bits_.size() - 1;
        const std::size_t used = newCapacity - index_of(last, 0);    // bits of the last word in range, 0 to 64
        if (used < kWordBits) c.store_word(last, c.bits_[last] & ((std::uint64_t{1} << used) - 1));
        return c;
    }

    /// @brief Adds every member of `o` (union), in place. O(occupied words of `o`).
    ///
    /// Set algebra, in place, on the calling thread. Both sets must have the same capacity. The
    /// cost depends on the number of members, not on the capacity. Named as for std::bitset: |= is
    /// union and &= is intersection; -= is set difference (as in boost::dynamic_bitset). Each returns
    /// *this, so they chain, and `s |= s`, `s &= s` and `s -= s` are well defined (the last one empties s).
    ///
    /// @code
    /// pending |= touched;   pending -= done;   active &= candidates;
    /// @endcode
    ///
    /// Complexity: |=   O(W')   the occupied words of the OTHER set.
    ///
    /// @code
    /// &=   O(W)    the occupied words of THIS set.
    /// -=   O(W)    the occupied words of THIS set, not of the other one: subtracting a small
    ///              set from a large one still visits every occupied word of the large one.
    /// @endcode
    /// @param o A set of the same capacity.
    /// @return `*this`.
    index_set& operator|=(const index_set& o) {
        assert(o.capacity_ == capacity_);
        o.for_each_occupied_word([&](std::size_t w) {
            std::uint64_t old = word(w);
            bits_[w] = old | o.word(w);
            if (old == 0 && summary_) summary_->insert(w);
        });
        return *this;
    }
    /// @brief Keeps only the members also in `o` (intersection), in place. O(occupied words of this set).
    /// @param o A set of the same capacity.
    /// @return `*this`.
    index_set& operator&=(const index_set& o) {
        assert(o.capacity_ == capacity_);
        for_each_occupied_word([&](std::size_t w) { store_word(w, word(w) & o.word(w)); });
        return *this;
    }
    /// @brief Removes every member of `o` (difference), in place. O(occupied words of this set).
    /// @param o A set of the same capacity.
    /// @return `*this`.
    index_set& operator-=(const index_set& o) {
        assert(o.capacity_ == capacity_);
        for_each_occupied_word([&](std::size_t w) { store_word(w, word(w) & ~o.word(w)); });
        return *this;
    }

    /// @brief Removes the members for which `pred` returns true, as std::erase_if.
    ///
    /// Remove the members for which the predicate is true, and return how many were removed
    /// (like std::erase_if). Members are visited in ascending order and each is erased as soon as
    /// its predicate returns true, exactly as in the loop that the standard specifies:
    ///
    /// @code
    /// for each member v, ascending:  if (pred(v)) erase(v);
    /// @endcode
    ///
    /// So the predicate may read the set (contains, count, min, max, iteration) and sees every
    /// earlier erasure, never a later one. It is called exactly once per member and must not
    /// modify the set.
    ///
    /// @code
    /// auto n = pending.erase_if([&](VertexIndex v) { return removed[v]; });
    /// @endcode
    ///
    /// Complexity: O(E)   one predicate call per member and one O(1) erase per removal.
    /// @tparam P A predicate on `value_type`.
    /// @param pred Called exactly once per member, ascending; it may read the set but must not modify it.
    /// @return The number removed.
    template <class P>
    std::size_t erase_if(P&& pred) {
        std::size_t erased = 0;
        for_each_occupied_word([&](std::size_t w) {
            // m holds the members of this word not yet visited. Erasing only clears bits that have
            // already been visited, so m stays valid, and erase() keeps every level consistent at
            // each step (the predicate may use iteration, which reads the summary).
            for (std::uint64_t m = word(w); m; m &= m - 1) {
                const std::size_t i = index_of(w, std::countr_zero(m));
                if (pred(value_type(i))) erased += erase(i);
            }
        });
        return erased;
    }

    /// @brief Checks the set's internal consistency, for tests and debugging. O(capacity).
    ///
    /// Checks the set's internal consistency (see IMPLEMENTATION NOTES). For tests and debugging;
    /// returns true if consistent.
    ///
    /// Complexity: O(C)   checks every word and every summary level. Diagnostics only.
    /// @return true if consistent.
    bool validate() const {
        if (!summary_) return true;
        for (std::size_t w = 0; w < bits_.size(); ++w)
            if (summary_->contains(w) != (word(w) != 0)) return false;
        return summary_->validate();
    }

private:
    // ---- Implementation (see IMPLEMENTATION NOTES in the header comment) -------------------
    static constexpr auto kRelaxed = std::memory_order_relaxed;

    // Each word holds kWordBits members. The summary level is kWordBits times smaller.
    // Division and modulo by this constant power of two compile to a shift and a mask.
    static constexpr std::size_t kWordBits = std::numeric_limits<std::uint64_t>::digits;   // 64
    static_assert(std::has_single_bit(kWordBits));

    static constexpr std::size_t   word_of(std::size_t i)  { return i / kWordBits; }    // which word
    static constexpr std::size_t   bit_of(std::size_t i)   { return i % kWordBits; }    // which bit in it
    static constexpr std::uint64_t mask_of(std::size_t i)  { return std::uint64_t{1} << bit_of(i); }
    static constexpr std::size_t   index_of(std::size_t w, std::size_t b) { return w * kWordBits + b; }
    static constexpr std::size_t   words_for(std::size_t bits) {                        // words to hold `bits`
        // Rounds up without adding first, so bits near SIZE_MAX (32-bit targets) cannot wrap.
        return std::max<std::size_t>(1, bits / kWordBits + (bits % kWordBits != 0));
    }

    // Visit each non-empty word index of bits_, ascending. These are the summary's
    // members, or the single word when there is no summary. Iterators are live, so the
    // callback may clear words behind the cursor (used by erase_if and the set algebra).
    template <class F>
    void for_each_occupied_word(F&& f) const {
        if (summary_) { for (std::size_t w : *summary_) f(w); }
        else if (first_word() != 0) f(0);
    }

    // Indices of the non-empty words, ascending. O(W) time and memory.
    std::vector<std::uint32_t> occupied_words() const {
        std::vector<std::uint32_t> out;
        for_each_occupied_word([&](std::size_t w) { out.push_back(std::uint32_t(w)); });
        return out;
    }

    // The first non-empty word >= w, or npos. The summary levels skip empty regions.
    std::size_t next_word(std::size_t w) const {
        if (summary_) return summary_->next(w);
        return (w == 0 && first_word() != 0) ? 0 : npos;
    }

    std::uint64_t word(std::size_t w) const { return bits_[w]; }
    // Word 0 of a set without a summary. bits_ is empty only in a moved-from set (capacity 0).
    std::uint64_t first_word() const { return bits_.empty() ? 0 : bits_[0]; }

    // Calls f(member) for each member in word w, ascending.
    template <class F>
    void for_each_in_word(std::size_t w, F&& f) const {
        for (std::uint64_t m = word(w); m; m &= m - 1) f(value_type(index_of(w, std::countr_zero(m))));
    }

    void store_word(std::size_t w, std::uint64_t v) {
        bits_[w] = v;
        if (v == 0 && summary_) summary_->erase(w);
    }

    // Lowest / highest member index, or npos when empty. Each summary names the occupied words
    // below it, so both descend from the top reading one word per level.
    std::size_t lowest() const {
        if (!summary_) { const std::uint64_t m = first_word(); return m ? index_of(0, std::countr_zero(m)) : npos; }
        const std::size_t sw = summary_->lowest();
        return sw == npos ? npos : index_of(sw, std::countr_zero(word(sw)));
    }
    std::size_t highest() const {
        if (!summary_) { const std::uint64_t m = first_word(); return m ? index_of(0, std::bit_width(m) - 1) : npos; }
        const std::size_t sw = summary_->highest();
        return sw == npos ? npos : index_of(sw, std::bit_width(word(sw)) - 1);
    }

    // First member >= idx, or npos. If this word has nothing left, the summary
    // supplies the next occupied word.
    std::size_t next(std::size_t idx) const {
        const std::size_t w = word_of(idx);
        if (w >= bits_.size()) return npos;
        if (auto m = word(w) & (~std::uint64_t{0} << bit_of(idx))) return index_of(w, std::countr_zero(m));
        if (!summary_) return npos;
        const std::size_t pw = summary_->next(w + 1);
        return pw == npos ? npos : index_of(pw, std::countr_zero(word(pw)));
    }

    std::size_t capacity_;
    // Test hook: tests/complexity/ defines MMJ_INDEX_SET_WORD_STORAGE as a std::vector<uint64_t>
    // whose operator[] counts calls, to check the word bounds in COMPLEXITY. Every word access
    // goes through operator[]. Not for other use: it changes the class, so the whole program
    // must agree on it.
#ifdef MMJ_INDEX_SET_WORD_STORAGE
    MMJ_INDEX_SET_WORD_STORAGE bits_;
#else
    std::vector<std::uint64_t> bits_;           // plain words; insert() uses std::atomic_ref
#endif
    std::unique_ptr<index_set> summary_;         // members = indices of non-empty words of bits_
};

static_assert(std::forward_iterator<index_set::const_iterator>);
static_assert(std::forward_iterator<index_set::block_t::iterator>);
static_assert(std::ranges::forward_range<index_set::block_t>);
static_assert(std::is_copy_constructible_v<index_set::block_range_t>);
static_assert(std::is_copy_assignable_v<index_set::block_range_t>);
static_assert(std::ranges::forward_range<index_set::block_range_t>);
static_assert(std::atomic_ref<std::uint64_t>::is_always_lock_free);
static_assert(index_set::levels(64) == 1 && index_set::levels(4096) == 2);
static_assert(index_set::levels(std::size_t{1} << 30) == 5);
static_assert(index_set::levels(2'000'000'000) == 6);
static_assert(index_set::levels(index_set::max_size()) == 6);

}  // namespace mmj::containers
