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

This paper proposes three additions to C++26 `std::hive` ([P0447](https://wg21.link/p0447)), in priority order:

1. a complexity requirement for `get_iterator()` logarithmic in the number of active blocks,
   in place of linear;
2. a member `for_each(f)` whose function object may not insert or erase;
3. a member `blocks()` that returns the active blocks as a sized range of block views, with
   `block(pos)` to find the block holding an element.

The extensions make `std::hive` scalable in two senses. First, item 1 changes the only
per-element operation whose cost grows in proportion to the container, so that no per-element
operation grows faster than the logarithm of the hive's size; constant time stays permitted, and
is what our implementation provides. Second, items 2 and 3 let work scale across cores: blocks
can be gathered and dispatched as independent tasks in time proportional to the number of blocks,
and their O(1) `size()` lets a scheduler balance the load, which the current interface, with no
way to find block boundaries short of a linear pass over the elements, cannot do.

Together they target large datasets, of hundreds of millions of elements,
where a hive's constant-time guarantees matter most. On a common workload, erasing elements
through stored pointers, item 1 turns a quadratic loop into one that grows only logarithmically faster
than the number of erasures. Projected from measured per-call times, erasing 10% of a 100M-element hive takes 2.6 s with
the logarithmic bound met portably (an address-ordered block index) and 0.82 s with our
constant-time markers, instead of 10.9 hours with the block search of the reference
implementation, plf::hive: a speed-up of roughly 15,000 to 48,000 times.
The gap grows in proportion to the hive's size. The author uses these extensions in production
on large datasets, where loops built on a block-searching `get_iterator()` would run for hours. Items 2 and 3 speed up traversal: `for_each` is up to
2 times faster than a plain loop when traversal is bound by computation or cache, and splitting
a full 10M-element hive by block runs 3.3 times faster on 4 CPUs than serial `for_each` (see
[Performance](#performance)).

Item 1 tightens an existing bound and changes no interface, though it may affect implementations
that have already shipped (see [Impact on implementations](#impact-on-implementations)). Items 2
and 3 are pure additions; item 3 completes the block model that the standard already specifies in
detail. Each permits implementation techniques that the current interface rules out. They are
independent: each can be adopted, rejected or split into its own paper without the others, and
[Proposed polls](#proposed-polls) asks about each separately. All three are implemented, tested and measured in two hive layouts in the
Scalable Containers library ([github.com/mr-matthew-jones/scalable-containers](https://github.com/mr-matthew-jones/scalable-containers)),
whose `mmj::containers::hive<T>` is a drop-in replacement for `std::hive<T>`.

# Motivation

A hive is chosen where constant-time guarantees, stable element addresses and low overhead are the
deciding factors. Its value over `std::vector`, `std::deque` and `std::list` is that insertion,
erasure and iteration are all O(1) per element, element addresses never change, and the memory
overhead stays small. Stable addresses are what let other structures refer to elements by plain
pointer, and a program that does so will sooner or later need to erase an element it holds only
a pointer to. That requires `get_iterator(p)`, which C++26
permits to take time linear in the number of active blocks. It is the only per-element operation
of `std::hive` whose cost depends on the size of the container.

_More elements means more blocks._ Every hive has a maximum block size, reported by
`block_capacity_hard_limits()`, because each slot's skip or index entry has a fixed width:
8-bit skipfield entries cap plf::hive's blocks at 255 slots for small elements, 16-bit entries
cap our skipfield layout at about 65,000, and our bitmap layout caps at 4,096. Once blocks reach
that size, the only way for a hive to grow is to add more of them: ten times the elements means
at least ten times the blocks. A lookup that searches the blocks therefore slows down in step
with the number of elements, and the standard's "linear in the number of blocks" amounts in
practice to "linear in the number of elements". Users cannot avoid this by asking for larger
blocks: `hive_limits` can make blocks smaller, never larger than the built-in maximum.

_So the overall loop is quadratic._ A program that erases, say, 10% of its elements through
stored pointers makes a number of lookups that grows with the hive, and each lookup also gets
slower as the hive grows. Doubling the data doubles the lookups and doubles the cost of each,
so the loop takes four times as long; ten times the data takes a hundred times as long. The
large block size keeps small hives fast, which is why the problem is easy to miss in testing
and appears only as data grows. Programs with this pattern include the following (the library's
`examples/hive/` has a complete program for the first and third):

- **Entity and particle systems.** Objects are created and destroyed by handle every frame, from
  collision or lifetime checks.
- **Graphs and object pools.** Nodes are unlinked through the pointers held by their neighbours.
- **Meshes and triangulations.** A cavity of triangles found by neighbour pointers is erased and
  refilled (Bowyer–Watson Delaunay, adaptive refinement).

The proposed bound limits each lookup to the logarithm of the number of blocks, so the loop
grows little faster than the number of erasures, and plain pointers can serve as handles with no
side table. An implementation that provides constant time, as ours does, makes the loop's cost
proportional to the number of erasures. Without it,
clients keep a parallel iterator table (often 16 extra bytes per element, plus a second
structure to keep in step) or give up on `std::hive`. Projected from measured per-call times, at
100M elements the difference is minutes or hours against under a second (see
[Performance](#performance)).

Every standard container has workloads it serves poorly, and that alone would not justify a
change: nobody expects `std::vector` to erase from the front cheaply. The difference here is
that this workload is not outside hive's design but at its centre. Stable addresses and O(1)
erasure are the reasons to choose a hive over the alternatives, and erasing through a stored
address is where the two meet. The workloads above are the ones a hive is otherwise the best
fit for, and the current bound is the only thing in the specification that makes it a poor fit
for them at scale.

Items 2 and 3 address the cost of iteration, the other operation hive clients perform most.
Through the standard iterator interface, a traversal must allow for the loop body inserting into
or erasing from the hive, because hive guarantees not to invalidate iterators. Every increment
must therefore re-read the block's current state, and neither the implementation nor the
optimiser may process a block's live slots in bulk. `for_each` with a no-modification
precondition, and `blocks()` exposing the unit of storage, remove that constraint. In our
implementation `for_each` is 1.5–2.7× faster than a loop on full hives of 1M elements. These are
measurements of one implementation with one compiler, and a different implementation may gain
more or less; the argument does not rest on them. More importantly, it lets the visitor be compiled into a per-block loop that the optimiser can treat
as plain array code (see [Implementation latitude](#implementation-latitude-informative)).

# Proposed extensions

## Logarithmic `get_iterator()`

Change the complexity of `get_iterator(const_pointer p)` from linear in the number of active
blocks to logarithmic in the number of active blocks. The signature and semantics do not change,
so no user code changes. Constant time meets the new bound and stays permitted.

**Rationale.**

1. _Consistency._ Insertion, erasure, dereference and increment are all constant time (increment
   amortised). `get_iterator` is the only per-element operation whose bound grows in proportion
   to the container, yet it is the operation that makes the hive's stable addresses useful: it
   turns a stored pointer back into an iterator the program can erase or iterate from.
2. _The current bound is effectively O(N)._ As shown in the Motivation, _B_ is at least
   _N_ / _C_. The existing bound therefore differs from a linear search of the elements only by
   the constant factor _C_. That factor is large (255 to about 65,000 in the implementations
   measured) but fixed, so it does not change how the cost grows with _N_. An implementation with
   a large _C_ makes each search cheaper, but users cannot choose one portably, and `hive_limits`
   lets them make _C_ smaller, never larger.
3. _Portability._ An implementation may already do better, but code that must run on every
   conforming implementation cannot rely on it. Such code keeps a parallel table of iterators,
   which costs memory per element and must be kept in step with the hive, undoing the reason for
   choosing it.
4. _Implementability on every platform._ The bound can be met portably. An implementation keeps
   its active blocks in an index ordered by block address, a balanced tree or similar, compared
   with `std::less`, which gives a strict total order over all pointers. `get_iterator(p)` finds
   the last block whose start is not after `p`. The index changes only when a block becomes
   active or stops being active, not on every insertion or erasure, and it needs no change to
   the block layout and no assumption about how pointers convert to integers.
5. _Insertion and erasure keep their bounds._ Updating the index costs O(log _B_) when a block is
   allocated or freed: at most once per _C_ insertions, so O(log _B_ / _C_) amortised per
   insertion. Container complexity requirements count operations on the contained objects
   (\[container.requirements.pre\]), and index updates perform none, so the constant bounds for
   `emplace` and `insert` (\[hive.modifiers\]) are not affected. Erasure that empties a block is
   already allowed time linear in the number of blocks (\[hive.modifiers\]), so removing the
   block from the index is well within its bound.
6. _Constant time remains available._ [Implementation experience](#implementation-experience)
   describes a constant-time technique that relies on flat addressing, at small cost in memory:
   with it, our bitmap hive's total memory overhead at 1M 8-byte elements is 6%, against 16% for
   plf::hive. Implementations on platforms where it applies can offer it as a quality of
   implementation; the polls ask whether constant time should be required instead.

**What does not change.** The signature, the `noexcept` specification and the precondition (`p`
points to an element of `*this`) stay as they are. An implementation need not detect a pointer
that is not in the hive, so the guarantee places no validation cost on the lookup.

## Member `for_each(f)`

```cpp
template<class F> constexpr F for_each(F f);
template<class F> constexpr F for_each(F f) const;
template<class ExecutionPolicy, class F>
  void for_each(ExecutionPolicy&& policy, F f);
template<class ExecutionPolicy, class F>
  void for_each(ExecutionPolicy&& policy, F f) const;
```

Calls `f(x)` for every element in iteration order and returns `f`, as `std::for_each` does.
**Precondition:** `f` does not insert into or erase from `*this`.

**Why the current interface cannot provide this.** The precondition is the substance of the
proposal.

1. _A loop must tolerate modification._ hive keeps iterators valid across insertion and across
   erasure of other elements, so a loop body may do either while the loop holds an iterator.
   Each `++` must therefore read the block's skip or occupancy state as it is at that moment. It
   cannot cache a block's live-slot mask, treat a full block as an array, or hoist any block
   metadata out of the loop.
2. _The optimiser cannot recover the guarantee._ To hoist that state, the compiler would have to
   prove the body never modifies the hive. That fails whenever the body calls a function it
   cannot see, or writes through a pointer that may alias the hive's metadata. For element types
   such as `char` or `std::byte`, every write may alias.
3. _The guarantee is not portable through `std::for_each`._ The standard does not state, for
   hive, that the function object passed to `std::for_each` or `std::ranges::for_each` leaves the
   container unchanged, and hive insertion does not invalidate the iterators the algorithm holds.
   Library vendors do read the algorithms as allowing whole-structure traversal of their own
   containers (see [Prior art](#prior-art-segmented-traversal-in-the-standard-libraries)), but
   that is a vendor's internal choice: it cannot be relied on portably, and a hive that is not
   the vendor's own cannot hook into it.

**Precedent.** The standard already gives containers member versions of algorithms when the
container's structure lets them do better than the generic algorithm: `list::sort`,
`list::remove_if`, `list::unique` and `list::merge`; the associative and unordered `find`,
`count` and `contains`; and in C++26 `hive::sort`, `hive::unique` and `hive::splice`. A member
`for_each` is the same kind of addition: an algorithm the generic version cannot match because
it cannot see the container's structure.

The precondition also has precedent, though it is the lesser point. \[algorithms.requirements\]
already forbids a predicate from applying non-constant functions through the dereferenced
iterator. `for_each`'s function object is deliberately free of that rule, since modifying the
element is its purpose, and nothing restricts what it does to the container. The proposed
precondition is narrower than the predicate rule: elements may be modified, only the hive's
structure may not. A debugging implementation can check it at run time (see
[Implementation experience](#implementation-experience)), so it adds no undiagnosable undefined
behaviour in practice.

**What it permits.** With the hive known not to change, an implementation may visit each block
with the cheapest loop its layout allows: a full block as a contiguous array of `T`, a partly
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

Implementations already optimise traversal of their own segmented containers internally, with
the same outer loop over segments and inner loop within each, and no help from the standard:

- _libstdc++ (GCC 13)_ overloads its internal helpers for `std::deque` iterators to process one
  buffer at a time: `fill`, `copy` and `move` (forward and backward), `equal` and
  `lexicographical_compare` (`bits/deque.tcc`). Its `std::for_each` is a plain loop.
- _libc++ (LLVM 23)_ has an internal `__segmented_iterator_traits`, specialised for `deque` and
  `join_view` iterators, which `for_each`, `for_each_n`, `copy`, `move`, `fill`, `find` and
  `equal` use to loop over segments and then within each. It also specialises `for_each` and
  `ranges::for_each` for `map` and `set` to walk the tree directly.

Two limits follow. Each library can do this only for its own containers, because the traits are
reserved internal names a third-party container cannot specialise. And a vendor's `std::hive`
could apply the same pattern to `std::for_each`, but only if the vendor reads the algorithm as
forbidding insertion and erasure during the call, which the proposal's explicit precondition
makes certain. A standard customisation point for segmented traversal, usable by any container
and honoured by every algorithm, would generalise this; it needs further standard support and is
left as future work.

## `blocks()`: the hive as a range of blocks

```cpp
@_block-range_@ blocks() noexcept;
@_const-block-range_@ blocks() const noexcept;
@_block-view_@ block(const_iterator pos) noexcept;
@_const-block-view_@ block(const_iterator pos) const noexcept;
```

`blocks()` returns the active blocks in iteration order as a sized forward range. Each element
is a block view: a small value holding the block's first live element, its end, and its live
count, which is itself a sized bidirectional range of the hive's own iterators. Both the range
and its block views are cheap, non-owning views and borrowed ranges: their iterators refer into
the hive, so they compose with `std::views` and stay valid after the view object is gone, for as
long as the hive's own iterators would. Together the blocks visit
exactly what `begin()`..`end()` visits, in the same order; empty reserved blocks are never
visited.

**Why the current interface cannot provide this.** Blocks are central to `std::hive`'s
specification, which describes them in detail. The wording describes elements as stored in blocks, states complexities in terms
of the number of active blocks, and lets the user control block sizes through `hive_limits`,
`block_capacity_limits()`, `block_capacity_hard_limits()`, `reshape()` and `trim_capacity()`.
What the standard does not provide is any way to use blocks when traversing a hive: a program
can neither count the active blocks nor find where one ends and the next begins. Nothing in the
iterator interface lets an implementation offer block boundaries without a new member.

This proposal completes that interface rather than adding a new concept. It makes the block a
first-class part of the interface: a block view that can be
obtained from the hive or from any element, measured with `size()` and `capacity()`, and
traversed with its own `begin()`, `end()` and `for_each(f)`, as the unordered containers already
let programs inspect and traverse each bucket (see the precedent below).

**What it permits.**

- Block-level iteration: a block view's `for_each(f)` gives the same fast path as item 2, one
  block at a time, and a full loop through `blocks()` costs within about 10% of a plain loop, so
  walking a hive by block costs nothing over walking it by element.
- Parallelism: blocks are the natural unit of parallel work. Our `parallel_for_each` is a few
  lines over `blocks()` and a task library, and a sender's `bulk` can do the same. Summing each
  block's O(1) `size()` splits a hive into runs of whole blocks with equal numbers of elements,
  each within one block of its ideal share, in one pass over the blocks that touches no element.
- Inspection: `h.blocks().size()` and each block's `size()` are O(1), so
  `h.size() / h.blocks().size()` is a constant-time fragmentation check.

**Block access and parallel work.** Handing a hive to several threads by block gives each task:

- _Whole blocks._ No two tasks share a block, or its header and bitmap or skipfield.
- _A known amount of work._ Each block view's `size()` is O(1), so a task can split its share
  again, or a work-stealing scheduler can divide it, without visiting any element.
- _The per-block fast path._ Each task runs `for_each` over its blocks with the tight loop of
  item 2.
- _Output sized up front._ `h.blocks().size()` and each block's `size()` are O(1), so a program
  can allocate one result slot or output buffer per block, of the right size, before any
  traversal, and each task writes only its own.

The cost to an implementation is small. O(1) `blocks().size()` needs a count of active blocks,
which an implementation that does not already keep one must maintain on block allocation and
release; nothing else in the hive's state changes.

A block view is invalidated by anything that invalidates its iterators, and by insert or erase
in its own block or the next one. The second rule lets a view hold its end as the first element
of the following block, as a plain iterator pair would, and so stay a small value; an
implementation that stores the end differently is free to invalidate less.

The proposal specifies the block view's observable behaviour (a sized range of the hive's
iterators, with `size()`, `capacity()`, `begin()`, `end()` and `for_each(f)`), not its
representation, so implementations remain free in how a block is laid out. Exposing blocks does
not expose slots, skipfields or bitmaps; a block's capacity is a count, not a layout.
`block(pos)` returns the view of the block holding a given element in constant time, so a program
that holds an element can find its block's statistics or its neighbours without a search.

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

The one difference is that blocks are walked as views rather than indexed by number, because a
block's position in the sequence changes as blocks are freed and reused, while bucket numbers
stay fixed until a rehash.

`load_factor()` is the average number of elements per bucket, so its exact analogue is the
average number of elements per active block. Occupancy is a different measure:
`b.size() / b.capacity()` gives it per block, and `size() / capacity()` gives it hive-wide,
though the hive's `capacity()` also counts reserved empty blocks. A block's `capacity()` counts
the slots that can hold elements (any an implementation reserves internally are not counted).
Per-block occupancy shows where erasures have left a hive sparse, which a program can use to
decide when to compact with `shrink_to_fit()` or `reshape()`.

# Implementation experience

Scalable Containers implements all three items in three hives, all passing the same test suite,
with and without the extensions:

- `hive_simple`, the reference implementation: logarithmic `get_iterator`, the proposed bound.
- The bitmap and skipfield hives, `mmj::containers::hive<T, Allocator, Layout>`: constant-time
  `get_iterator`, beyond the proposed bound.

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

This section describes what `for_each` and `blocks()` allow an implementation to do, using
vectorisation as the example. None of it is proposed as a requirement.

## The main benefit: the visitor joins the per-block loop

Through iterators, each call of the visitor sits between two increments that must read the
hive's current state. This holds even when the increment and the visitor are fully inlined.
Unless the optimiser can prove the visitor never inserts or erases, the as-if rule still requires
the loop to behave as though the block's skip or occupancy state were reloaded after every call,
so those loads stay inside the loop and bulk processing of a block is ruled out. That proof fails
whenever the visitor calls a function the optimiser cannot see, or writes through a pointer that
may alias the hive's metadata.

Inside `for_each`, the implementation can write the loop it wants for each kind of block and call
the visitor from inside it:

```cpp
// Full block: plain array code
for (T* p = first; p != last; ++p) f(*p);

// Partly filled block: one mask per 64 slots
for (auto m = live_mask(word); m; m &= m - 1) f(base[std::countr_zero(m)]);
```

The visitor is a template argument, so it is inlined into these loops. For a full block the
result is a counted loop over contiguous `T` with no hive state in it, which the optimiser treats
like a loop over an array. The semantics do not change: `for_each` is specified as calling `f` on
each element serially, in iteration order. Within that, the as-if rule lets the optimiser unroll
the loop and, where it can show the result is the same, vectorise the visitor's own work (for
example `p.x += p.vx * dt`, which has no dependence between elements). These are the same
transformations, under the same conditions, that it already applies to a loop over a
`std::vector`. Through iterators they are typically blocked by the reads of hive state between
elements; the proposed interface removes those reads from the loop.

The same applies to predicates. A predicate inlined into a per-block loop can, where the as-if
rule allows, be evaluated over a group of slots at once, producing a mask of elements to act on.
That is a technique `erase_if` could use as well.

This is the principal reason to prefer a visitor interface over faster iterators. However fast
`++` becomes, it remains a step the optimiser must keep between bodies; a visitor lets the body
and the traversal be optimised as one loop.

## Example: vectorised live-slot masks

The skipfield layout stores a 16-bit count per slot. Our `for_each` converts 64 counts at a time
into a 64-bit mask of live slots, using SSE2 on x86-64 and NEON on ARM64, then visits the set
bits. On a half-full skipfield hive this takes the traversal from 2.16 to 1.21 ns per element.
The technique is only legal because nothing can change the skipfield during the visit, and only
reachable because the visit happens a block at a time.

**Why this belongs in the standard interface.** The vectorised mask above is an example of a hive
that is optimised for performance yet conforms to the (proposed) standard. A high-quality
implementation can apply optimisations of this kind only if the standard interface permits them.
Without that, the optimised container must be shipped with a custom interface, which makes it
less reusable and harder to discover, and code written against `std::hive` cannot benefit from
it.

## Example: parallel traversal by block

`blocks()` gives each task whole blocks, so tasks never share a block's memory and need no
pre-pass to divide the work. Our `parallel_for_each` is a few lines over `blocks()` and oneTBB,
and runs at 0.31 ns per element on 4 CPUs against 1.03 ns for serial `for_each` (bitmap hive,
full). The same split works with any task system, including `std::execution`.

## Example: software prefetching

Within a block, a high-occupancy hive presents long contiguous runs of elements, which hardware
prefetchers follow, though typically only within a 4 KiB page. Because `for_each` owns the loop
and knows where the live runs are, it can issue software prefetches a fixed distance ahead,
across page and block boundaries, and only in blocks dense enough to benefit. Scalable Containers
does this in both layouts. Prefetching hides memory latency, so the traversals that gain are
those limited by cache misses rather than by peak bandwidth. A loop over iterators cannot do the
same, because the next element's address is known only one step at a time.

# Performance

All figures are from Scalable Containers' benchmarks: GCC 13.3, `-O3`, a 4-CPU Intel Xeon cloud
machine. Differences under about 10–15% are noise.

The figures have limits a reader should weigh. They come from one implementation, one compiler
and one machine; the library's CI builds and runs the same benchmarks with Clang and MSVC but
does not record their timings. The `get_iterator` loop costs are projected from measured
per-call times, not measured end to end. The case for item 1 rests on the complexity argument,
which no benchmark is needed to establish; the case for items 2 and 3 rests on what the
interface permits, and the figures show only that one implementation can use it. A later
revision will add measurements from other compilers and platforms.

## `get_iterator()`

With markers, `get_iterator()` costs 70–82 ns at 100M elements; searching an address-ordered
index of the blocks (our reference hive, which meets the proposed bound portably) costs 262 ns;
searching the blocks one by one (plf::hive) costs 3.9 ms, and that gap widens with every
doubling of the hive. The marker cost rises from
2 ns to 80 ns only because large hives miss the cache; the number of memory reads stays at one.
The search cost rises with the number of blocks, which is why plf::hive, with 255-slot blocks for
small elements, is slowest.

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

With markers each call stays one memory read, at most 82 ns once the hive outgrows the cache, so
the loop grows with the number of erasures. With the address index each call is a tree search
of about log~2~ _B_ steps, so it grows by a few steps for every tenfold growth of the hive (44 ns
at 1M elements, 81 ns at 10M, 262 ns at 100M, where cache misses dominate). With block search
each call itself grows 7–46 times for every tenfold growth of the hive: that is the quadratic
loop of the Motivation.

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

The gain is largest where a loop's `++` does the most bookkeeping: the bitmap layout's
cached-word check, and the skipfield layout's half-full blocks, which `for_each` visits by SIMD
live-slot masks.

**When the gain disappears.** A trivial visitor on a hive much larger than the cache is limited
by memory access rather than by per-element bookkeeping, so removing the bookkeeping alone does
not change it. Clearing one member of a 16-byte element, with random erasures down to each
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

Speed-up is loop time over `for_each` time. At 100M slots both take about 2.4 ns per slot at high
occupancy, dominated by cache misses. At 1M slots (16 MB, largely cached) the same visitor gains
up to 2× at 50–90% occupancy. `for_each` alone therefore helps where traversal is bound by
computation or cache, and with visitors the optimiser can vectorise; for a memory-bound sweep with
a trivial body, the gain comes from what `for_each` lets the implementation add, such as the
prefetching described above.

## `blocks()`

At 10M elements, a full loop through `blocks()` costs within about 10% of a plain loop in every
layout and fill. Built on it, `parallel_for_each` with a cheap body runs at 0.31 ns per element
on 4 CPUs against 1.03 ns for serial `for_each` (bitmap hive, full), a 3.3× speed-up.

# Impact on implementations

**Item 1.** The complexity change is the only part of this paper that can affect an
implementation that has already shipped. An implementation that searches its blocks, as
plf::hive does, would need new state to meet the logarithmic bound: an index of block addresses
kept in the hive object, which changes the object's size. Markers, for constant time, change the
block layout instead. Either is an ABI break for an implementation that has promised a stable
ABI, so the logarithmic bound does not avoid an ABI change; what it avoids is pointer
arithmetic. The practical consequence is one of
timing: the change is cheapest before implementations ship `std::hive` with ABI guarantees.

**Constant evaluation.** C++26 does not make `get_iterator` `constexpr`, but
[P3933](https://wg21.link/p3933) proposes making all of `std::hive` `constexpr` for C++29. During
constant evaluation pointers have no global order, so neither the built-in `<` nor `std::less` can
compare pointers into different blocks, and no `get_iterator` with a bound in blocks, linear or
logarithmic, can be written in portable code. P3933 relies on [P3852](https://wg21.link/p3852)
(`std::is_pointer_within`) or [P3952](https://wg21.link/p3952) (`is_pointer_in_range`), or on a
builtin available only to the library, to test which block holds a pointer. Those tests answer
whether a pointer lies in a block, not how two blocks are ordered, so with them alone a lookup is
linear in the number of blocks; the logarithmic bound would need an ordering test, or a builtin,
under constant evaluation too. Comparing the pointer for equality with every slot is permitted but
linear in the number of elements, so it meets neither bound.

**Items 2 and 3.** Both are additions. A conforming `for_each` may simply loop over the hive's
iterators, so an implementation can provide item 2 at no cost and optimise it later. Item 3 needs
a count of active blocks and a small view type; it does not constrain the block layout beyond
what the standard already requires, since blocks, their capacities and their order are already
part of the specification.

**Users.** No existing code changes meaning. Programs that keep an iterator table beside a hive
can drop it once they can rely on the new bound.

# Feature-test macros

Each item gets its own macro so it can be adopted, implemented and tested on its own.
`__cpp_lib_hive` is bumped only for the complexity change, which adds no new name to test for.

| Macro                     | Header                | Value               | Signals                                             |
|---------------------------|-----------------------|---------------------|-----------------------------------------------------|
| `__cpp_lib_hive`          | `<hive>`, `<version>` | bumped to `20XXXXL` | `get_iterator()` is logarithmic in the number of blocks |
| `__cpp_lib_hive_for_each` | `<hive>`, `<version>` | `20XXXXL`           | member `for_each(f)` and its execution-policy overloads |
| `__cpp_lib_hive_blocks`   | `<hive>`, `<version>` | `20XXXXL`           | `blocks()`, `block(pos)` and the block view type     |

`20XXXXL` is filled in by the project editor at adoption, as the year and month (for example
`202711L`). Code tests for the guarantee with `#if __cpp_lib_hive >= 20XXXXL`.

Until adoption, an implementation must not define `__cpp_lib_` names of its own, because they are
reserved to the standard. Scalable Containers would use its own prefix, for example
`MMJ_HIVE_HAS_CONSTANT_GET_ITERATOR`, `MMJ_HIVE_HAS_FOR_EACH` and `MMJ_HIVE_HAS_BLOCKS`, alongside
its existing `MMJ_HIVE_EXTENSIONS` switch.

# Proposed polls

The items are independent, so each has its own poll.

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

