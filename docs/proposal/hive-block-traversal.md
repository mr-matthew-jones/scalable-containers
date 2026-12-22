---
title: "Block traversal for `std::hive`"
document: D0000R0
date: today
audience:
  - SG14
  - LEWG
author:
  - name: Matthew Jones
    email: matthew.jones@framestore.com
toc: false
---

# Abstract

`std::hive` stores its elements in blocks, but a program cannot see where one block ends and the
next begins. This paper proposes two additions, which can be voted on separately:

1. **`blocks()`**: the active blocks, as a range of small views.
2. **`for_each(f)`**: a member that visits every element, where `f` may not insert or erase.

Both are pure additions. Together they let programs divide a hive between threads without cutting
through a block, and visit elements faster than a loop over iterators: 1.7 times or more in five of
the six cases we measured. `blocks()` also shows how full each block is, which programs need in order
to tune block limits and cannot find out today.

```cpp
h.for_each([](particle& p) { p.advance(dt); });         // the whole hive, serially

for (auto b : h.blocks())                               // block by block
    b.for_each([](particle& p) { p.advance(dt); });
```

# Motivation

## Dividing a hive between threads

A hive's iterators are bidirectional, so splitting it into equal parts means stepping through it, and
the resulting parts can start or end in the middle of a block. Blocks are a better unit of work:

- **No sharing.** Tasks that hold different blocks share no block and none of its bookkeeping.
- **Known sizes.** Each block reports its number of elements in constant time, so work can be
  balanced in one pass over the blocks, without visiting an element.

Balancing matters because erasure leaves blocks unevenly filled. In our example with 52.5 million
elements in 25,008 blocks and 10 threads, giving each thread the same number of blocks left the
busiest with 1.78 times the average number of elements. Balancing by block size reduced that to
within 0.1% of the average.

## Faster serial traversal

A hive's iterators stay valid when other elements are inserted or erased, so a loop body may do
either. Each `++` must therefore read the block's current state, and the compiler can remove that
work only if it can prove that the body leaves the hive alone. It often cannot, for example when
the body calls a function it cannot see.

If `f` promises not to insert or erase, the implementation can run a simple loop over each block. A
full block can be visited as a plain array, and a partly filled one by scanning a bitmap or
skipfield many slots at a time.

## Measuring fragmentation and tuning block limits

Users can already set block limits, with the constructors and `reshape()`, but they cannot see the
effect. `size()` and `capacity()` describe the whole hive: they give one average, which also counts
empty reserved blocks. They cannot tell a hive whose blocks are all half full from one in which half
the blocks are full and the rest nearly empty.

`b.size()` and `b.capacity()` give the load factor of each block, and `blocks().size()` the number
of blocks, without visiting an element:

```cpp
auto sparse = std::ranges::count_if(h.blocks(),
    [](auto b) { return b.size() < b.capacity() / 4; });
```

A program can use this to choose limits from the block sizes and occupancy it sees in practice, and
to decide when compacting with `shrink_to_fit()` or `reshape()` is worthwhile.

# Proposal

## Part 1: `blocks()`

```cpp
for (auto b : h.blocks()) {
    b.begin(); b.end();   // the hive's own iterators
    b.size();             // elements in the block
    b.capacity();         // elements the block can hold
}
```

`blocks()` returns the active blocks in iteration order. The range knows its size, and visiting
every block's elements in turn gives the same sequence as iterating over the hive.

- **It fits the existing model.** The standard already defines active blocks, states complexity in
  terms of them and lets users limit their capacity. The unordered containers offer a similar view
  of their buckets.
- **It exposes no layout.** Slots, bitmaps and skipfields stay hidden.
- **It costs little.** The implementation must keep a count of active blocks.

## Part 2: `for_each(f)`

`h.for_each(f)` calls `f` on every element in iteration order and returns `f`, like
`std::for_each`. The difference is the precondition that `f` does not insert into or erase from
the hive. `f` may still modify the elements.

- **Why a member?** The hive's structure is needed to make it fast, as with `list::sort`. A free
  function would not be found by a call to `std::ranges::for_each`.
- **Why not improve `std::for_each`?** A library could special-case its own hive, but it has no
  stated guarantee that `f` leaves the hive alone, and a third-party hive has no portable way to
  take part.

If both parts are adopted, each block view also has `b.for_each(f)`, with the same precondition.
That gives parallel code the fast loop within each task.

# Implementation experience

Both parts are implemented and tested in the Scalable Containers library
([github.com/mr-matthew-jones/scalable-containers](https://github.com/mr-matthew-jones/scalable-containers)),
in a simple reference hive and in two optimised layouts, one based on bitmaps and the other on a
skipfield.

**Serial traversal.** Summing a hive with room for 10 million `double` elements, in nanoseconds per
element:

| Hive                 | Loop over iterators | `blocks()` with `b.for_each` | `h.for_each` |
|----------------------|--------------------:|-----------------------------:|-------------:|
| Bitmap, full         | 3.75                | 0.67                         | 0.65         |
| Bitmap, half full    | 3.16                | 0.81                         | 1.11         |
| Bitmap, 10% full     | 6.37                | 3.20                         | 3.29         |
| Skipfield, full      | 1.18                | 0.69                         | 0.67         |
| Skipfield, half full | 4.40                | 1.55                         | 1.39         |
| Skipfield, 10% full  | 4.31                | 4.34                         | 4.35         |

The two new forms do the same work, so differences between them are measurement noise. The gain
varies with the layout and occupancy, and there was none in the last row. Nested loops over `blocks()` that use
the iterators of each block run at about the speed of a plain loop, so the gain comes from
`for_each`, not from `blocks()` alone.

**What `for_each` makes possible.** None of the following is required by this proposal, but all of it
is in our library today. It explains why `for_each` is worth adding even when `blocks()` is
available. A public loop, including `for (auto& x : b)` over one block, advances one element at a
time and must allow for changes between steps. `for_each` controls the whole loop over a block, so
it can:

- **Choose the loop once per block.** The skipfield layout visits a block with no erased elements
  using plain counted loops over contiguous elements, and has other loops for partly filled and
  sparse blocks. The choice is one branch per block, instead of a test at every element.
- **Process occupancy in bulk.** The bitmap layout takes 64 slots at a time from its bitmap. In
  blocks at least a quarter full, the skipfield layout uses SIMD instructions (SSE2 or NEON) to turn
  64 skip counts into the same kind of mask. Bit scans then lead from one live element to the next,
  which avoids a hard-to-predict branch at each slot.
- **Prefetch.** In blocks more than half full, it fetches memory about 2 KiB ahead. On hives of
  100 million 16-byte slots that were at least 75% full, `for_each` was 1.3 to 1.5 times faster
  than a loop over iterators. With prefetching turned off, it was no faster than the loop.

**Parallel traversal.** Handing blocks to oneTBB tasks took a few lines of code. On 4 CPUs it ran 2
to 4 times faster than serial `for_each`, for both a trivial and a heavier loop body.

::: note
Measured with GCC 13.3 `-O3` on a shared 4-CPU Intel Xeon cloud machine. Serial times are the
best of 7 runs, and some varied by up to a third between runs. A repeat on a busier machine gave
`h.for_each` speed-ups of 1.8 to 3.8 times in the first five rows and 1.1 times in the last.
:::

**Checking.** Our debugging wrapper reports any insertion or erasure made inside `for_each`, so the
precondition can be diagnosed at run time.

**Related work.** The library provides this proposal together with its sister proposal, "Logarithmic
`get_iterator` for `std::hive`", as one collection of hive improvements. The two papers are
independent, and either can be adopted without the other.

# Wording

This is a sketch, relative to the current working draft. In \[version.syn\], add `__cpp_lib_hive_blocks` for Part 1 and `__cpp_lib_hive_for_each` for Part 2,
each with the date of adoption.

## Part 1

Add to the class synopsis in \[hive.overview\]:

::: add
```cpp
// [hive.blocks], block access
@_see below_@ blocks() noexcept;
@_see below_@ blocks() const noexcept;
```
:::

Add a new subclause \[hive.blocks\] after \[hive.operations\]:

::: wording
::: add
[#]{.pnum} A _block view_ refers to one active block of a hive. Its type is trivially copyable and,
in namespace `ranges`, models `view`, `borrowed_range`, `bidirectional_range`, `common_range` and
`sized_range`.

[#]{.pnum} For a block view `b`:

- [#.#]{.pnum} \[`b.begin()`, `b.end()`) is the range of elements in the block, in iteration order.
  Its iterators have type `iterator` if `b` was obtained from a non-const hive and `const_iterator`
  otherwise.
- [#.#]{.pnum} `b.size()` is the number of elements in the block.
- [#.#]{.pnum} `b.capacity()` is the number of elements that the block can hold.

Each of these operations has constant complexity.

```cpp
@_see below_@ blocks() noexcept;
@_see below_@ blocks() const noexcept;
```

[#]{.pnum} _Returns_: A range of block views, one for each active block of `*this`, in iteration
order. Its type, in namespace `ranges`, models `view`, `borrowed_range`, `forward_range`,
`common_range` and `sized_range`.

[#]{.pnum} _Complexity_: Constant. Obtaining the size of the range and incrementing its iterators
are also constant.

[#]{.pnum} _Remarks_: Block views, and iterators into the returned range, are invalidated by any
insertion into or erasure from the hive, and by any operation that invalidates iterators to its
elements or changes their order.
:::
:::

## Part 2

Add to the class synopsis in \[hive.overview\], and to \[hive.operations\]:

::: wording
::: add
```cpp
template<class F> F for_each(F f);
template<class F> F for_each(F f) const;
```

[#]{.pnum} _Preconditions_: `F` meets the _Cpp17MoveConstructible_ requirements. No invocation of
`f` inserts into or erases from `*this`.

[#]{.pnum} _Effects_: Equivalent to: `for (auto& x : *this) f(x);`

[#]{.pnum} _Returns_: `f`.

[#]{.pnum} _Complexity_: Applies `f` exactly `size()` times.
:::
:::

If Part 1 is also adopted, add to \[hive.blocks\]:

::: wording
::: add
```cpp
template<class F> void for_each(F&& f) const;   // member of block view
```

[#]{.pnum} _Preconditions_: No invocation of `f` inserts into or erases from the hive.

[#]{.pnum} _Effects_: Equivalent to: `for (auto& x : *this) f(x);`
:::
:::
