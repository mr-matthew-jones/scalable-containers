---
title: "Scalable `std::hive`: logarithmic `get_iterator` and block traversal"
document: D0000R0
date: today
audience:
  - SG14
  - LEWG
author:
  - name: Matthew Jones
    email: matthew.jones@framestore.com
toc: true
toc-depth: 2
---

# Abstract

This paper proposes three additions to C++26 `std::hive` ([P0447](https://wg21.link/p0447)), in
priority order:

1. **Logarithmic `get_iterator()`:** a complexity bound logarithmic in the number of active
   blocks, in place of linear, with constant time permitted;
2. **Member `for_each(f)`:** whose function object may not insert or erase;
3. **`blocks()`:** the active blocks as a sized range of block views, with `block(pos)` to find
   the block holding an element.

**Item 1 makes every per-element operation scale.** `get_iterator` is the only per-element
operation whose cost grows in proportion to the hive. With the new bound, none grows faster than
the logarithm of the hive's size. Erasing 10% of a 100M-element hive through stored pointers,
projected from measured per-call times, takes 2.6 s with the logarithmic bound met portably and
0.82 s with our constant-time implementation, against 10.9 hours with the block search of the
reference implementation, plf::hive: 15,000 to 48,000 times faster, and the gap grows with the
hive.

**Items 2 and 3 make traversal scale.** `for_each` is up to 2.7 times faster than a plain loop on
a full hive, and splitting a 10M-element hive by block runs 3.3 times faster on 4 CPUs than serial
`for_each` (see [Performance](#performance)). Today there is no way to find block boundaries short
of a linear pass over the elements.

**The items are independent and implemented.** Item 1 tightens an existing bound and changes no
interface, though it may affect implementations that have already shipped (see
[Impact on implementations](#impact-on-implementations)). Items 2 and 3 are pure additions, and
item 3 completes the block model the standard already specifies. [Proposed polls](#proposed-polls)
asks about each separately. All three are implemented, tested and measured in the Scalable
Containers library
([github.com/mr-matthew-jones/scalable-containers](https://github.com/mr-matthew-jones/scalable-containers)),
whose `mmj::containers::hive<T>` is a drop-in replacement for `std::hive<T>`, and the author uses
them in production on large datasets.

# Motivation

## `get_iterator` is the one operation that does not scale

**A hive is chosen for constant-time operations and stable addresses, and `get_iterator` is where
the two meet.** Insertion, erasure and iteration are O(1) per element and addresses never change,
so other structures can refer to elements by plain pointer. Sooner or later such a program erases
an element it holds only a pointer to, which needs `get_iterator(p)`. C++26 lets that take time
linear in the number of active blocks: the only per-element operation whose cost depends on the
size of the container.

**More elements means more blocks, so "linear in blocks" is linear in elements.** Every hive caps
its block size (`block_capacity_hard_limits()`): 255 slots for small elements in plf::hive, about
65,000 in our skipfield layout, 4,096 in our bitmap layout. Beyond that, ten times the elements
means at least ten times the blocks. `hive_limits` can make blocks smaller, never larger than the
cap.

**So erasing through stored pointers is quadratic.** Erasing 10% of the elements makes a number of
lookups that grows with the hive, and each lookup slows as the hive grows: ten times the data
takes a hundred times as long. Large blocks keep small hives fast, so the problem shows only as
data grows. Typical programs (`examples/hive/` has the first and third):

- **Entity and particle systems.** Objects are created and destroyed by handle every frame.
- **Graphs and object pools.** Nodes are unlinked through the pointers held by their neighbours.
- **Meshes and triangulations.** A cavity of triangles found by neighbour pointers is erased and
  refilled (Bowyer–Watson Delaunay, adaptive refinement).

**The proposed bound makes the loop close to linear in the erasures.** Plain pointers can then
serve as handles. Without it, clients keep a parallel iterator table (often 16 extra bytes per
element, plus a structure to keep in step) or give up on `std::hive`. At 100M elements the
difference is hours against seconds (see [Performance](#performance)).

**This workload is at the centre of hive's design, not outside it.** Every container has
workloads it serves poorly, and nobody expects `std::vector` to erase from the front cheaply. But
stable addresses and O(1) erasure are the reasons to choose a hive, and erasing through a stored
address is where they meet. The current bound is the only thing in the specification that makes
a hive a poor fit for its own best workloads at scale.

## Iteration cannot use the block structure

**Through iterators, every step must allow for the loop body changing the hive.** Hive keeps
iterators valid across insertion and erasure, so each increment must re-read the block's current
state, and neither the implementation nor the optimiser may process a block's live slots in bulk.
`for_each` with a no-modification precondition, and `blocks()` exposing the unit of storage,
remove that constraint. In our implementation `for_each` is 1.5–2.7 times faster than a loop on
full hives of 1M elements; more importantly, it lets the visitor be compiled into a per-block
loop that the optimiser treats as plain array code (see
[Implementation latitude](#implementation-latitude-informative)). These measurements are of one
implementation; the argument does not rest on them.

# Proposed extensions

**Three independent additions, each with its own poll and feature-test macro:**

- **Logarithmic `get_iterator()`:** a tighter bound, with no change to the interface.
- **Member `for_each(f)`:** a traversal whose function object may not insert or erase.
- **`blocks()` and `block(pos)`:** the hive's active blocks as a range of views.

## Logarithmic `get_iterator()`

**Change the complexity of `get_iterator(const_pointer p)` from linear to logarithmic in the
number of active blocks.** The signature and semantics do not change, so no user code changes.
Constant time meets the new bound and stays permitted.

**Rationale.**

1. **It is the only per-element operation that grows with the container.** Insertion, erasure,
   dereference and increment are constant time (increment amortised). Yet `get_iterator` is what
   makes stable addresses useful: it turns a stored pointer back into an iterator the program can
   erase or iterate from.
2. **The current bound is effectively O(_N_).** _B_ is at least _N_ / _C_ for a block cap _C_,
   so the bound differs from a linear search of the elements only by the fixed factor _C_ (255 to
   about 65,000 in the implementations measured). Users cannot choose a large _C_ portably, and
   `hive_limits` can only make it smaller.
3. **Portable code cannot rely on an implementation doing better.** Such code keeps a parallel
   table of iterators, which costs memory per element and must be kept in step, undoing the reason
   for choosing a hive.
4. **The bound can be met on every platform.** Keep the active blocks in an index ordered by
   address (a balanced tree or similar) compared with `std::less`, which gives a strict total
   order over all pointers; `get_iterator(p)` finds the last block whose start is not after `p`.
   It needs no change to the block layout and no assumption about how pointers convert to
   integers.
5. **Insertion and erasure keep their bounds.** The index changes only when a block is allocated
   or freed, at O(log _B_), so at most O(log _B_ / _C_) amortised per insertion. Container
   complexity counts operations on the contained objects (\[container.requirements.pre\]), and
   index updates perform none, so `emplace` and `insert` stay constant (\[hive.modifiers\]).
   Erasure that empties a block may already take time linear in the blocks (\[hive.modifiers\]).
6. **Constant time remains available.** The markers described under
   [Implementation experience](#implementation-experience) give it at small cost (our bitmap
   hive's total overhead at 1M 8-byte elements is 6%, against 16% for plf::hive), on platforms
   with flat addressing. The polls ask whether constant time should be required instead.

**What does not change.** The signature, the `noexcept` specification and the precondition (`p`
points to an element of `*this`) stay as they are. An implementation need not detect a pointer
that is not in the hive, so the guarantee adds no validation cost.

## Member `for_each(f)`

```cpp
template<class F> constexpr F for_each(F f);
template<class F> constexpr F for_each(F f) const;
template<class ExecutionPolicy, class F>
  void for_each(ExecutionPolicy&& policy, F f);
template<class ExecutionPolicy, class F>
  void for_each(ExecutionPolicy&& policy, F f) const;
```

**Calls `f(x)` for every element in iteration order and returns `f`, as `std::for_each` does,
with the precondition that `f` does not insert into or erase from `*this`.**

**Why the current interface cannot provide this.** The precondition is the substance of the
proposal.

1. **A loop must tolerate modification.** Hive keeps iterators valid across insertion and
   erasure, so a loop body may do either. Each `++` must read the block's skip or occupancy state
   as it is at that moment: it cannot cache a live-slot mask, treat a full block as an array, or
   hoist block metadata out of the loop.
2. **The optimiser cannot recover the guarantee.** It would have to prove the body never modifies
   the hive, which fails whenever the body calls a function it cannot see or writes through a
   pointer that may alias the hive's metadata. For `char` or `std::byte` elements, every write may
   alias.
3. **`std::for_each` does not give the guarantee portably.** The standard does not say, for hive,
   that its function object leaves the container unchanged. Vendors do traverse their own
   containers whole inside the algorithms (see
   [Prior art](#prior-art-segmented-traversal-in-the-standard-libraries)), but that is an
   internal choice that portable code and third-party hives cannot rely on.

**Precedent: containers already have member algorithms where their structure helps.** The
standard has `list::sort`,
`list::remove_if`, `list::unique` and `list::merge`; the associative and unordered `find`,
`count` and `contains`; and in C++26 `hive::sort`, `hive::unique` and `hive::splice`. A member
`for_each` is the same kind of addition: an algorithm the generic version cannot match because
it cannot see the container's structure.

**The precondition is narrower than rules the standard already has.** \[algorithms.requirements\]
forbids a predicate from applying non-constant functions through the dereferenced iterator. The
proposed precondition lets elements be modified and forbids only changes to the hive's structure.
A debugging implementation can check it at run time (see
[Implementation experience](#implementation-experience)), so it adds no undiagnosable undefined
behaviour in practice.

**What it permits: the cheapest loop for each block.** With the hive known not to change, an
implementation may visit a full block as a contiguous array of `T`, a partly
filled block by bit scans over its live-slot words, or by masks built from the skipfield. The
function object is then called from inside a simple per-block loop, where it can be inlined and
optimised as ordinary array code.

**Design choices.**

- _Member, not free function._ See Precedent above. `for_each` also matches the block view's own
  `b.for_each(f)`. Scalable Containers first shipped a free `for_each(h, f)` and has since
  replaced it with the member.
- _Why not a `std::for_each` overload._ A free `for_each(h, f)` or a hidden friend would be found
  by an unqualified call, but `std::ranges::for_each` is a function object that deliberately
  bypasses argument-dependent lookup, so `ranges::for_each(h, f)` would never reach it. Users
  would get different performance depending on the spelling. A member makes the fast path
  explicit.
- _Name._ `for_each` is the name every C++ programmer already reads as "call `f` on each
  element, in order". `visit` suggests variant dispatch and `apply` suggests tuple unpacking,
  both established meanings in the standard library.
- _Signature._ It takes `F` by value and returns it, matching `std::for_each`. The `const`
  overload visits `const T&`. Elements may be modified through the reference, as in a loop.
- _Execution policies._ The policy overloads follow `std::for_each(policy, first, last, f)`.
  Under `std::execution::unseq` and `par_unseq` the caller gives up serial, in-order calls, so an
  implementation may vectorise the visitor itself outright, not only under the as-if rule; under
  `par` it may split the work by block. Senders and receivers (`std::execution`, C++26) need no
  hive-specific overload: `bulk` over `h.blocks()` already expresses it (item 3).

### Prior art: segmented traversal in the standard libraries

**Standard libraries already traverse their own segmented containers segment by segment**, with
an outer loop over segments and an inner loop within each:

- _libstdc++ (GCC 13)_ overloads its internal helpers for `std::deque` iterators to process one
  buffer at a time: `fill`, `copy` and `move` (forward and backward), `equal` and
  `lexicographical_compare` (`bits/deque.tcc`). Its `std::for_each` is a plain loop.
- _libc++ (LLVM 23)_ has an internal `__segmented_iterator_traits`, specialised for `deque` and
  `join_view` iterators, which `for_each`, `for_each_n`, `copy`, `move`, `fill`, `find` and
  `equal` use to loop over segments and then within each. It also specialises `for_each` and
  `ranges::for_each` for `map` and `set` to walk the tree directly.

**But only for their own containers, and only where they read the algorithm as forbidding
modification.** The traits are reserved internal names a third-party container cannot specialise,
and a vendor's `std::hive` could use the pattern in `std::for_each` only by assuming the function
object does not insert or erase, which the proposed precondition makes certain. A standard
customisation point for segmented traversal would generalise this; it is left as future work.

## `blocks()`: the hive as a range of blocks

```cpp
@_block-range_@ blocks() noexcept;
@_const-block-range_@ blocks() const noexcept;
@_block-view_@ block(const_iterator pos) noexcept;
@_const-block-view_@ block(const_iterator pos) const noexcept;
```

**`blocks()` returns the active blocks in iteration order as a sized forward range.** Each element
is a block view: a small value holding the block's first live element, its end, and its live
count, which is itself a sized bidirectional range of the hive's own iterators. Both the range
and its block views are cheap, non-owning views and borrowed ranges: their iterators refer into
the hive, so they compose with `std::views` and stay valid after the view object is gone, for as
long as the hive's own iterators would. Together the blocks visit
exactly what `begin()`..`end()` visits, in the same order; empty reserved blocks are never
visited.

**Why the current interface cannot provide this: blocks are specified but cannot be used.** The
wording stores elements in blocks, states complexities in active blocks, and lets the user size
blocks through `hive_limits`, `block_capacity_limits()`, `reshape()` and `trim_capacity()`. But a
program can neither count the active blocks nor find where one ends and the next begins, and
nothing in the iterator interface can offer block boundaries without a new member.

**This completes an existing interface rather than adding a concept.** A block view can be
obtained from the hive or from any element, measured with `size()` and `capacity()`, and
traversed with `begin()`, `end()` and `for_each(f)`, as the unordered containers already allow
for buckets (see the precedent below).

**What it permits.**

- **Block-level iteration at no cost.** A block view's `for_each(f)` gives item 2's fast path one
  block at a time, and a full loop through `blocks()` costs within about 10% of a plain loop.
- **Parallelism.** Blocks are the natural unit of parallel work. Our `parallel_for_each` is a few
  lines over `blocks()` and a task library; a sender's `bulk` can do the same.
- **Inspection in constant time.** `h.size() / h.blocks().size()` is an O(1) fragmentation check.

**Splitting a hive by block gives each task four things.**

- **Whole blocks.** No two tasks share a block, its header, or its bitmap or skipfield.
- **A known amount of work.** Each block's `size()` is O(1), so one pass over the blocks, touching
  no element, splits a hive into runs within one block of an equal share, and a scheduler can
  split a run again.
- **The per-block fast path.** Each task runs `for_each` over its blocks.
- **Output sized up front.** One correctly sized result buffer per block can be allocated before
  any traversal.

**The cost to an implementation is a count of active blocks.** It is maintained on block
allocation and release; nothing else in the hive's state changes.

**A block view is invalidated by anything that invalidates its iterators, and by insert or erase
in its own block or the next.** The second rule lets a view hold its end as the first element of
the following block and so stay a small value; an implementation may invalidate less.

**The block's behaviour is specified, not its layout.** Exposing blocks does not expose slots,
skipfields or bitmaps: a block's capacity is a count. `block(pos)` returns the view of the block
holding an element in constant time, so a program can find its statistics or neighbours without a
search.

**Precedent: the unordered containers' bucket interface.** `std::unordered_set` and
`std::unordered_map` already expose their internal grouping so programs can measure and traverse
it, and `blocks()` offers the same for a hive:

| Unordered containers  | Hive                                                                 |
|-----------------------|----------------------------------------------------------------------|
| `bucket_count()`      | `blocks().size()`                                                    |
| `bucket(key)`         | `block(pos)`, the block holding the element at `pos`                 |
| `begin(n)`, `end(n)`  | `b.begin()`, `b.end()` for a block view `b`                          |
| `bucket_size(n)`      | `b.size()`                                                           |
| `load_factor()`       | `size() / blocks().size()`                                           |
| (no equivalent)       | `b.capacity()`, so `b.size() / b.capacity()` is the block's occupancy |

**Blocks are walked rather than indexed by number**, because a block's position changes as
blocks are freed and reused, while bucket numbers stay fixed until a rehash.

**Per-block occupancy shows where erasures have left a hive sparse.** `b.size() / b.capacity()`
gives it, counting only slots that can hold elements, and a program can use it to decide when to
compact with `shrink_to_fit()` or `reshape()`. Hive-wide, `size() / capacity()` also counts
reserved empty blocks.

# Implementation experience

**We have implemented all three items in three hives**, in the Scalable Containers library. All
three pass the same test suite, with and without the extensions:

- **`hive_simple`: O(log _B_) `get_iterator`, the proposed bound.** The reference implementation,
  written for clarity: a block index ordered with `std::less`, and plain per-slot loops.
- **Bitmap hive (the default): O(1) `get_iterator`, beyond the bound.** One live bit per slot,
  64-bit words with a summary word per block, and markers for lookup. Highly optimised: bit-scan
  traversal, cached bitmap words in the iterator, branch hints on the hot paths, and software
  prefetching in `for_each`.
- **Skipfield hive: O(1) `get_iterator`, beyond the bound.** A 16-bit skip count per slot, and
  markers for lookup. Highly optimised: SIMD live-slot masks in `for_each` (SSE2 on x86-64, NEON
  on ARM64), branch hints on the hot paths, and software prefetching in `for_each`.

The subsections below give the result for each, then the shared pieces.

## `hive_simple`: logarithmic `get_iterator`

**At 10M 8-byte elements a lookup takes 81 ns, against 1.4 µs when the same hive searched its
blocks one by one, and the gap grows with the hive.** This is the portable technique item 1
describes.

- **Index.** The blocks sit in an intrusive scapegoat tree ordered by address with `std::less`.
  Each block header gains a left and a right link; the tree allocates nothing and its height
  stays within log~3/2~ _B_.
- **Updates.** The index changes when a block is allocated or freed, or moved between hives,
  never when an element is inserted or erased.
- **Measured from outside.** The complexity tests count link hops: lookups stay within the
  tree's depth bound at every size.
- **Cost.** `splice` rebuilds both indexes, in time linear in their blocks, which the current
  `splice` bound allows.

## Bitmap and skipfield hives: constant-time `get_iterator`

**A lookup is one dependent memory read at any size: 14–16 ns at 10M 8-byte elements, at most
82 ns at 100M once the hive outgrows the cache.** `hive<T>` (bitmap layout, the default) and
`hive<T, Allocator>` are drop-in replacements for `std::hive<T>` and `std::hive<T, Allocator>`;
the layout parameter is a library extension and is not proposed here.

The technique is **markers**: every _M_ bytes of block memory, _M_ a power of two, one slot holds
a link to its block. Rounding an element's address down to a multiple of _M_ finds a marker. The
slots a marker overlaps are never used for elements.

- **Memory.** One slot in every _M_ bytes is lost to a marker. _M_ is chosen per element type;
  for 8-byte elements the bitmap hive's total overhead is about 6% at 1M elements, markers
  included.
- **Writes.** Markers are written as appending reaches them (lazily in the skipfield layout), so
  creating a block and `splice` stay O(1) per block.
- **Flat address space.** The scheme converts an element pointer to `std::uintptr_t`, rounds the
  value down to a multiple of _M_ and converts it back. The standard leaves the meaning of a
  pointer's integer value implementation-defined, so this relies on the integer being the
  address, as it is on every mainstream platform. A standard library is written for known
  platforms and can rely on what they guarantee; the proposed bound does not require this
  technique.
- **Fancy pointers and capability hardware.** Fancy-pointer allocators work if memory moves only
  by multiples of _M_ (our default cap is 4096). Capability hardware such as CHERI needs a
  different scheme (see [Open questions](#open-questions)).

## `for_each` and `blocks()`

**Both are implemented in both scalable layouts and in `hive_simple`.** In our implementation
`for_each` runs 1.5–2.7 times faster than a loop on full hives of 1M elements, and splitting a
10M-element hive by block runs 3.3 times faster on 4 CPUs than serial `for_each` (see
[Performance](#performance)).

## Checking the preconditions

**Every hive also runs under `hive_checked<H>`, a wrapper that diagnoses what the standard leaves
undefined.** Among its checks are the use of an invalidated iterator and, for this proposal, any
insertion into or erasure from the hive inside `for_each` or `erase_if`: the precondition of
item 2 is checkable at run time in a debugging build.

## `reshape()` beyond the draft

**`reshape()` moves only the elements of blocks outside the new limits, keeps reserved blocks that
fit, and gives the strong guarantee if allocation fails.** This is not proposed, but it shows that
the compaction step a program takes after inspecting `blocks()` can be cheap.

# Implementation latitude (informative)

**This section shows what `for_each` and `blocks()` allow an implementation to do.** None of it is
proposed as a requirement. There are four techniques, all used in our hives:

- **Per-block loops:** the visitor is compiled into plain array code for each block.
- **Vectorised live-slot masks:** 64 slots' state turned into one mask with SIMD.
- **Parallel traversal by block:** whole blocks handed to tasks.
- **Software prefetching:** fetches issued ahead across page and block boundaries.

## The main benefit: the visitor joins the per-block loop

**Through iterators, the hive's state must be re-read after every call of the visitor**, even
when everything is inlined, unless the optimiser can prove the visitor never inserts or erases.
That proof fails whenever the visitor calls a function the optimiser cannot see, or writes
through a pointer that may alias the hive's metadata, so bulk processing of a block is ruled out.

**Inside `for_each`, the implementation writes the loop it wants for each kind of block** and calls
the visitor from inside it:

```cpp
// Full block: plain array code
for (T* p = first; p != last; ++p) f(*p);

// Partly filled block: one mask per 64 slots
for (auto m = live_mask(word); m; m &= m - 1) f(base[std::countr_zero(m)]);
```

**For a full block, the result is ordinary array code.** The visitor is inlined into a counted
loop over contiguous `T` with no hive state in it. The semantics stay serial and in order, but the
as-if rule now lets the optimiser unroll the loop and, where the result is the same, vectorise the
visitor's own work (for example `p.x += p.vx * dt`), exactly as it would over a `std::vector`.
Predicates gain the same way: evaluated over a group of slots at once, they yield a mask of
elements to act on, which `erase_if` could use too.

**This is why a visitor beats faster iterators.** However fast `++` becomes, it remains a step the
optimiser must keep between bodies; a visitor lets the body and the traversal be optimised as one
loop.

## Example: vectorised live-slot masks

**On a half-full skipfield hive, SIMD masks take traversal from 2.16 to 1.21 ns per element.**
Our `for_each` converts 64 of the layout's 16-bit skip counts at a time into a 64-bit live mask
(SSE2 on x86-64, NEON on ARM64) and visits the set bits. This is legal only because nothing can
change the skipfield during the visit, and reachable only because the visit is a block at a time.

**Why this belongs in the standard interface.** An implementation can optimise like this only if
the standard interface permits it. Otherwise the optimised container needs a custom interface,
and code written against `std::hive` cannot benefit.

## Example: parallel traversal by block

**On 4 CPUs, splitting by block runs 3.3 times faster than serial `for_each`** (0.31 against
1.03 ns per element, bitmap hive, full). Our `parallel_for_each` is a few lines over `blocks()`
and oneTBB; the same split works with any task system, including `std::execution`.

## Example: software prefetching

**Because `for_each` knows where the live runs are, it can prefetch across page and block
boundaries**, where hardware prefetchers stop at 4 KiB pages, and only in blocks dense enough to
benefit. Scalable Containers does this in both layouts; it helps traversals limited by cache
misses. A loop over iterators cannot, because it learns the next address one step at a time.

# Performance

**The headline results:**

- **`get_iterator`:** 15,000 to 48,000 times faster than block search at 100M elements, and the
  gap grows with the hive.
- **`for_each`:** up to 2.7 times faster than a plain loop on 1M elements.
- **`blocks()`:** a block-by-block walk costs within 10% of a plain loop, and a parallel split
  gives 3.3× on 4 CPUs.

**All figures are from Scalable Containers' benchmarks** (GCC 13.3, `-O3`, a 4-CPU Intel Xeon
cloud machine). Differences under about 10–15% are noise.

**The figures come from one implementation, compiler and machine, and the case does not rest on
them.**

- Item 1 rests on the complexity argument; items 2 and 3 on what the interface permits.
- The `get_iterator` loop costs are projected from measured per-call times.
- CI runs the benchmarks with Clang and MSVC without recording timings; a later revision will add
  other platforms.

## `get_iterator()`

**At 100M elements one `get_iterator()` costs 70–82 ns with markers, 262 ns with an address
index, and 3.9 ms with a block search**, and the last gap widens with every doubling. The marker
cost rises from 2 to 80 ns only through cache misses; it stays one memory read. plf::hive is
slowest because its 255-slot blocks for small elements make many blocks to search.

Erasing 10% of the hive through stored pointers, projected from the per-call times (lookups
only):

| Hive size | O(1): markers (bitmap hive) | O(log _B_) = O(log _N_): address index (reference hive) | O(_B_) = O(_N_): block search (plf::hive) |
|-----------|----------------------------:|--------------------------------------------------------:|------------------------------------------:|
| 1M        | 1.5 ms                | 4.4 ms                         | 0.63 s                   |
| 10M       | 49 ms                 | 81 ms                          | 4.8 min                  |
| 100M      | 0.82 s                | 2.6 s                          | 10.9 h                   |

_B_ is the number of active blocks and _N_ the number of elements. Every active block holds at
least one element and at most the hard maximum _C_, so _N_ / _C_ ≤ _B_ ≤ _N_: _B_ grows in
proportion to _N_, and log _B_ in proportion to log _N_.

**Only block search makes the loop quadratic.** With markers each call stays one memory read.
With the address index each call adds a few tree steps per tenfold growth (44 ns at 1M, 81 ns at
10M, 262 ns at 100M, where cache misses dominate). With block search each call itself grows 7–46
times per tenfold growth: the quadratic loop of the Motivation.

## `for_each` against a loop

1M 8-byte elements, ns per element:

| Hive                 | Plain loop | `for_each` | Speed-up |
|----------------------|-----------:|-----------:|---------:|
| bitmap, full         | 1.98       | 0.73       | 2.7×     |
| bitmap, half full    | 1.90       | 1.16       | 1.6×     |
| bitmap, 10% full     | 5.19       | 2.69       | 1.9×     |
| skipfield, full      | 0.83       | 0.55       | 1.5×     |
| skipfield, half full | 2.16       | 1.21       | 1.8×     |
| skipfield, 10% full  | 3.88       | 3.72       | 1.0×     |

**The gain is largest where a loop's `++` does the most bookkeeping**: the bitmap layout's
cached-word check, and the skipfield layout's half-full blocks, which `for_each` visits by SIMD
live-slot masks.

**When the gain disappears: a trivial visitor on a hive much larger than the cache.** It is
limited by memory access, not bookkeeping, so removing the bookkeeping alone does not help. Clearing one member of a 16-byte element, with random erasures down to each
occupancy, best of 5 runs, without software prefetching:

| Occupancy | bitmap, 100M slots | skipfield, 100M slots | bitmap, 1M slots | skipfield, 1M slots |
|-----------|-------------------:|----------------------:|-----------------:|--------------------:|
| 100%      | 0.98×              | 1.04×                 | 1.70×            | 1.03×               |
| 90%       | 1.04×              | 1.02×                 | 2.07×            | 1.87×               |
| 75%       | 1.12×              | 1.03×                 | 1.65×            | 2.00×               |
| 50%       | 1.09×              | 1.07×                 | 1.15×            | 1.57×               |
| 25%       | 1.00×              | 0.98×                 | 0.89×            | 1.02×               |
| 10%       | 0.97×              | 0.99×                 | 0.93×            | 0.98×               |
| 5%        | 0.94×              | 1.01×                 | 0.98×            | 0.99×               |

**`for_each` alone helps where traversal is bound by computation or cache; for a memory-bound
sweep the gain comes from what it lets the implementation add, such as prefetching.** Speed-up is
loop time over `for_each` time. At 100M slots both take about 2.4 ns per slot, dominated by cache
misses; at 1M slots (16 MB, largely cached) the same visitor gains up to 2× at 50–90% occupancy.

## `blocks()`

**Walking by block costs within about 10% of a plain loop, and splitting by block gives 3.3× on
4 CPUs.** Both at 10M elements; the parallel figure is 0.31 against 1.03 ns per element for serial
`for_each` (bitmap hive, full, cheap body).

# Impact on implementations

**Only item 1 can affect an implementation that has shipped; items 2 and 3 are additions, and no
user code changes meaning.**

**Item 1 is the only part that can affect a shipped implementation, so it is cheapest before
`std::hive` ships with ABI guarantees.** A block-searching implementation such as plf::hive needs
new state: an address index in the hive object, which changes its size. Markers change the block
layout instead. Either breaks a stable ABI; the logarithmic bound avoids pointer arithmetic, not
an ABI change.

**Constant evaluation: no `get_iterator` bounded in blocks can be written portably today.**
C++26 does not make `get_iterator` `constexpr`; [P3933](https://wg21.link/p3933) proposes it for
C++29. During constant evaluation pointers have no global order, so neither `<` nor `std::less`
can compare pointers into different blocks. P3933 relies on [P3852](https://wg21.link/p3852)
(`std::is_pointer_within`), [P3952](https://wg21.link/p3952) (`is_pointer_in_range`) or a
library-only builtin. Those test whether a pointer lies in a block, not how blocks are ordered, so
with them alone a lookup is linear in blocks; the logarithmic bound would need an ordering test or
a builtin. Comparing for equality with every slot is permitted but linear in elements, so it meets
neither bound.

**Items 2 and 3 are pure additions.** A conforming `for_each` may simply loop over the hive's
iterators and be optimised later. Item 3 needs a count of active blocks and a small view type, and
constrains the layout no further than the standard already does.

**Users: no existing code changes meaning.** Programs that keep an iterator table beside a hive
can drop it once they can rely on the new bound.

# Feature-test macros

**Each item gets its own macro, so it can be adopted and tested on its own.** `__cpp_lib_hive` is
bumped only for the complexity change, which adds no new name to test for.

| Macro                     | Header                | Value               | Signals                                             |
|---------------------------|-----------------------|---------------------|-----------------------------------------------------|
| `__cpp_lib_hive`          | `<hive>`, `<version>` | bumped to `20XXXXL` | `get_iterator()` is logarithmic in the number of blocks |
| `__cpp_lib_hive_for_each` | `<hive>`, `<version>` | `20XXXXL`           | member `for_each(f)` and its execution-policy overloads |
| `__cpp_lib_hive_blocks`   | `<hive>`, `<version>` | `20XXXXL`           | `blocks()`, `block(pos)` and the block view type     |

**The editor fills in `20XXXXL` at adoption** (for example `202711L`); code tests for the
guarantee with `#if __cpp_lib_hive >= 20XXXXL`.

**Until adoption, implementations use their own prefix**, because `__cpp_lib_` names are reserved.
Scalable Containers would use, for example,
`MMJ_HIVE_HAS_CONSTANT_GET_ITERATOR`, `MMJ_HIVE_HAS_FOR_EACH` and `MMJ_HIVE_HAS_BLOCKS`, alongside
its existing `MMJ_HIVE_EXTENSIONS` switch.

# Proposed polls

**The items are independent, so each has its own poll.**

1. We want `std::hive::get_iterator` to have a complexity better than linear in the number of
   active blocks.
2. If (1): the bound should be logarithmic in the number of active blocks, as proposed, with
   constant time permitted. Alternatively, constant time should be required.
3. We want a member `for_each(f)` on `std::hive`, with a precondition that `f` does not insert
   into or erase from the hive, and execution-policy overloads.
4. We want `std::hive` to expose its active blocks as a range of block views (`blocks()` and
   `block(pos)`).
5. Forward items with consensus to LEWG (from SG14) or to LWG (from LEWG), in separate papers if
   the group prefers.

# Wording

This is a sketch, relative to the C++26 working draft. Section names are those of the hive
subclauses.

## \[hive.operations\]: logarithmic `get_iterator`

Modify the specification of `get_iterator`:

::: wording
```cpp
iterator get_iterator(const_pointer p) noexcept;
const_iterator get_iterator(const_pointer p) const noexcept;
```

_Preconditions_: `p` points to an element in `*this`.

_Returns_: An `iterator` or `const_iterator` pointing to the same element as `p`.

_Complexity_: [Linear]{.rm} [Logarithmic]{.add} in the number of active blocks in `*this`.

::: add
[*Note*: An implementation can keep its active blocks in an index ordered by address using
`less<const_pointer>`. Updating such an index when a block becomes active or stops being active
performs no operations on contained objects, and so does not affect the complexity of insertion
or erasure ([container.requirements.pre]). --- *end note*]
:::
:::

## \[hive.overview\]: synopsis

Add to the class synopsis of `hive`, after `get_iterator`:

::: add
```cpp
// [hive.blocks], block access
using block_type       = @_implementation-defined_@; // see [hive.blocks]
using const_block_type = @_implementation-defined_@; // see [hive.blocks]
@_block-range_@ blocks() noexcept;
@_const-block-range_@ blocks() const noexcept;
block_type block(const_iterator pos) noexcept;
const_block_type block(const_iterator pos) const noexcept;

template<class F> constexpr F for_each(F f);
template<class F> constexpr F for_each(F f) const;
template<class ExecutionPolicy, class F>
  void for_each(ExecutionPolicy&& policy, F f);
template<class ExecutionPolicy, class F>
  void for_each(ExecutionPolicy&& policy, F f) const;
```
:::

## \[hive.operations\]: `for_each`

Add at the end of \[hive.operations\]:

::: wording
::: add
```cpp
template<class F> constexpr F for_each(F f);
template<class F> constexpr F for_each(F f) const;
```

[#]{.pnum} _Preconditions_: No invocation of `f` inserts into or erases from `*this`.

[#]{.pnum} _Effects_: Equivalent to: `for (auto&& x : *this) f(x);`

[#]{.pnum} _Returns_: `f`.

[#]{.pnum} _Complexity_: Exactly `size()` invocations of `f`, and O(`size()` + _B_) in total,
where _B_ is the number of active blocks in `*this`.

```cpp
template<class ExecutionPolicy, class F>
  void for_each(ExecutionPolicy&& policy, F f);
template<class ExecutionPolicy, class F>
  void for_each(ExecutionPolicy&& policy, F f) const;
```

[#]{.pnum} _Constraints_: `is_execution_policy_v<remove_cvref_t<ExecutionPolicy>>` is `true`.

[#]{.pnum} _Preconditions_: No invocation of `f` inserts into or erases from `*this`.

[#]{.pnum} _Effects_: Equivalent to: `std::for_each(std::forward<ExecutionPolicy>(policy), begin(), end(), f);`
:::
:::

## \[hive.blocks\]: new subclause

Add a new subclause after \[hive.operations\]:

::: wording
::: add
**Block access \[hive.blocks\]**

[#]{.pnum} A _block view_ refers to one active block of a hive. `block_type` and
`const_block_type` are block view types. Each models `ranges::bidirectional_range`,
`ranges::sized_range`, `ranges::common_range`, `ranges::view` and `ranges::borrowed_range`, with
iterator type `iterator` (respectively `const_iterator`), and is trivially copyable. For a block view `b`, `b.begin()`, `b.end()`, `b.size()` and `b.capacity()`
are constant time; `b.size()` is the number of elements in the block, and `b.capacity()` is the
number of elements the block can hold. `b.for_each(f)` has the effects, preconditions and return
value of `for_each(f)` restricted to the elements of the block.

```cpp
@_block-range_@ blocks() noexcept;
@_const-block-range_@ blocks() const noexcept;
```

[#]{.pnum} _Returns_: A range that models `ranges::forward_range`, `ranges::sized_range`,
`ranges::common_range`, `ranges::view` and `ranges::borrowed_range`, whose elements are block
views of the active blocks of `*this`, in iteration order. No block view in the range is empty. Concatenating the elements
of the block views in order yields the sequence \[`begin()`, `end()`).

[#]{.pnum} _Complexity_: Constant, as are the range's `size()` and each increment of its
iterator.

```cpp
block_type block(const_iterator pos) noexcept;
const_block_type block(const_iterator pos) const noexcept;
```

[#]{.pnum} _Preconditions_: `pos` is a dereferenceable iterator into `*this`.

[#]{.pnum} _Returns_: The block view of the block containing `*pos`.

[#]{.pnum} _Complexity_: Constant.

[#]{.pnum} _Remarks_: A block view is invalidated by any operation that invalidates its
iterators, and by insertion into or erasure from the block it refers to or the block that
follows it.
:::
:::

## \[version.syn\]

Bump `__cpp_lib_hive`, and add `__cpp_lib_hive_for_each` and `__cpp_lib_hive_blocks`, as listed
under [Feature-test macros](#feature-test-macros).

# Design alternatives

**We considered these alternatives and chose against each:**

- **Constant-time `get_iterator` required.** The bound could be constant rather than
  logarithmic, as in our implementation, making every per-element operation constant time.
  Markers meet it at small cost, but they rely on flat addressing, and capability hardware such
  as CHERI needs a different scheme. Requiring the logarithmic bound and permitting constant
  time removes the quadratic loop on every platform; the polls offer the stronger bound for
  groups that prefer it.
- **Constant time with an address index.** A radix tree keyed by block address (as memory
  allocators use to find the metadata for a pointer) has a fixed depth for a given address width,
  so lookups and updates are constant time, again with no markers and no change to the block
  layout. It costs memory for the tree's nodes and is harder to implement; it shows that the
  constant bound does not depend on the marker technique.
- **Leave it to quality of implementation.** Implementations may already be faster than linear,
  but portable code cannot rely on it, so clients still keep iterator tables.
- **Keep a side table, or use a slot map.** Programs can map handles to iterators themselves, or
  use a container built around handles. Both work, but both give up what a hive offers: plain
  pointers as handles, no second structure to keep in step, and no extra memory per element. A
  hive user who needs `get_iterator` at scale would be choosing a hive for its stable addresses
  and then paying again to use them.
- **Free function or `std::ranges::for_each` overload.** Generic code could call a free function
  uniformly across containers, as it does `erase_if`, but `ranges::for_each` would not find it,
  and the segmented-iterator machinery the libraries use internally is not available to user
  containers.
- **Expose blocks as iterator pairs only.** Smaller, but loses O(1) per-block `size()` and the
  per-block fast `for_each`.
- **Faster iterators instead of new functions.** Implementations can and do tune `++`, but it
  must still re-read block state on every step. Under the as-if rule the optimiser may remove
  those reads only if it can prove the loop body never inserts or erases, which it cannot when
  the body is not inlined, calls a function it cannot see, or writes through a pointer that may
  alias the hive's metadata. In those cases, which are the common ones, the step stays between
  bodies. The gains measured for `for_each` come from removing that step, not from making it
  cheaper.
- **A block callback, `for_each_block(h, g)`.** Passing each block to `g` would serve items 2 and
  3 with one function, but gives up composition with ranges, standard algorithms and task
  libraries that a range of blocks provides.

# Open questions

**These are the points we would like the committee's view on:**

- Confirm the exact C++26 complexity wording and the current `__cpp_lib_hive` value against the
  latest working draft.
- Should constant time be required instead of the logarithmic bound, at the cost of
  conformance on platforms without flat addressing?
- If `std::hive` becomes `constexpr` ([P3933](https://wg21.link/p3933)), should the logarithmic
  bound apply during constant evaluation, which needs an ordering test for pointers into
  different blocks there, or only at run time?
- Name of the block view type: `hive::block_type`, `hive_block`, or unspecified?
- Should `erase_if` gain the same explicit wording, so that implementations may evaluate
  predicates a block at a time?
- Should the block view model `ranges::view` and `ranges::borrowed_range`, so it can be passed
  into range adaptors freely?
- Should `reshape()` be required to move only the elements of blocks outside the new limits, with
  the strong guarantee on allocation failure, as Scalable Containers implements?
- Do the standard algorithms permit a function object that inserts into or erases from the
  container, given that libc++ traverses `map` and `set` trees directly inside `for_each`? Are
  parallel range algorithms ([P3179](https://wg21.link/p3179)) in C++26, and if so should policy-taking range forms be
  added?

