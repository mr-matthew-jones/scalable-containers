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
next begins. This paper proposes two additions:

1. **`blocks()`**: the active blocks, as a range of small views.
2. **`for_each(f)`**: a member that visits every element, where `f` may not insert or erase.

The two parts are independent and can be voted on separately. Neither changes the existing interface
of `std::hive`. With `blocks()`, a program can divide a hive between threads without sharing blocks.
With `for_each`, it can visit elements faster than with a loop over iterators. The gain was 1.5 times
or more in five of the six cases we measured. `blocks()` also shows how full each block is, which programs need in order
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

- **Active blocks only.** The standard already divides a hive's blocks into active blocks, which
  contain elements, and reserved blocks, which do not. Reserved blocks have nothing to traverse, so
  `blocks()` leaves them out and no block view is ever empty. Their total capacity is still
  available, as `h.capacity()` less the sum of `b.capacity()`.
- **It fits the existing model.** The standard already states complexity in terms of active blocks
  and lets users limit their capacity. The unordered containers offer a similar view
  of their buckets.
- **Every step takes constant time.** Moving to the next block takes constant time, however many
  elements or erased slots the current block has. The iterators within a block are the hive's own
  iterators, so incrementing them takes amortized constant time, as the standard requires of every
  iterator. In our three implementations, both steps take constant time in the worst case.
- **The members are fixed, but the type has no public name.** The wording defines the block view as an
  exposition-only class, as the standard does for the iterators of many views. Programs can rely on
  its members and use `auto` for its type. Implementations choose what it stores, so slots, bitmaps
  and skipfields stay hidden.
- **Why not a callback?** A range also works with standard algorithms and parallel libraries.
- **It costs little.** The implementation must keep a count of active blocks.

## Part 2: `for_each(f)`

`h.for_each(f)` calls `f` on every element in iteration order and returns `f`, like
`std::for_each`. The difference is the precondition that `f` does not insert into or erase from
the hive. `f` may still modify the elements.

- **Why a member?** The hive's structure is needed to make it fast, as with `list::sort`. A free
  function would not be found by a call to `std::ranges::for_each`.
- **Why not improve `std::for_each`?** A library could special-case its own hive, as libc++ does for
  `deque`, which it visits one segment at a time. However, nothing states that `f` leaves the hive
  alone, and a third-party hive has no portable way to take part.

If both parts are adopted, each block view also has `b.for_each(f)`, with the same precondition.
That gives parallel code the fast loop within each task.

# Implementation experience

Both parts are implemented and tested in the Scalable Containers library
([github.com/mr-matthew-jones/scalable-containers](https://github.com/mr-matthew-jones/scalable-containers)),
in a simple reference hive and in two optimised layouts, one based on bitmaps and the other on a
skipfield.

**Serial traversal.** The benchmark sums the elements of a hive with room for 10 million `double`
values. The table compares these two loops:

```cpp
// Loop over iterators
for (double x : h) sum += x;

// h.for_each
h.for_each([&](double x) { sum += x; });
```

Times are in nanoseconds per element:

| Hive                 | Loop over iterators | `h.for_each` | Speed-up |
|----------------------|--------------------:|-------------:|---------:|
| Bitmap, full         | 3.10                | 0.57         | 5.5×     |
| Bitmap, half full    | 2.23                | 0.88         | 2.5×     |
| Bitmap, 10% full     | 5.24                | 2.29         | 2.3×     |
| Skipfield, full      | 1.22                | 0.57         | 2.2×     |
| Skipfield, half full | 3.40                | 1.44         | 2.4×     |
| Skipfield, 10% full  | 4.13                | 3.40         | 1.2×     |

On a second architecture the speed-ups were 1.1 to 2.6 times. We also timed two loops over
`blocks()`:

```cpp
// Nested loop: about as fast as the loop over iterators
for (auto b : h.blocks())
    for (double x : b) sum += x;

// b.for_each: about as fast as h.for_each
for (auto b : h.blocks())
    b.for_each([&](double x) { sum += x; });
```

The gain therefore comes from `for_each`, not from `blocks()` alone.

**What `for_each` makes possible.** Because `for_each` controls the whole loop over a block, an
implementation can choose a loop suited to dense or sparse blocks, use heuristics to improve branch
prediction and cache prefetching, and process the bitmap or skipfield with vector instructions to
reduce branch mispredictions. A public loop over a block's iterators advances one element at a time,
so it leaves little room for these. Our library uses all of them. How much each one helps depends on
the processor, but together they give the speed-ups above. Our proposal permits these
optimisations but does not require them.

**Parallel traversal.** `blocks()` is convenient to use with common parallel libraries, because each
block is an independent work item. Our library includes an example that uses Intel oneTBB. We
compared these two loops, where `work` is a heavier function that updates one element:

```cpp
// Serial loop over iterators
for (double& x : h) work(x);

// Parallel, one task for each block
auto blocks = h.blocks();
tbb::parallel_for_each(blocks.begin(), blocks.end(), [](auto b) { b.for_each(work); });
```

With 4 threads, the parallel loop ran 2 to 4 times faster.

::: note
Each time is the best of 5 repetitions. For details, see the
[library's benchmarks](https://github.com/mr-matthew-jones/scalable-containers/blob/main/benchmarks/results/platforms.md), which cover x86-64 and ARM.
:::

**Diagnostic checks.** Both parts are compatible with diagnostic layers. Our library includes a
checked hive that detects an insertion or erasure made inside `for_each`, which would otherwise be
undefined behaviour.

**Related work.** The library also implements the sister proposal, "Logarithmic `get_iterator` for
`std::hive`". The two form a collection of hive improvements, and each can be adopted without the other.

# Wording

This is a sketch, relative to the current working draft. In \[version.syn\], add `__cpp_lib_hive_blocks` for Part 1 and `__cpp_lib_hive_for_each` for Part 2,
each with the date of adoption.

## Part 1

Add to the class synopsis in \[hive.overview\]:

::: add
```cpp
// [hive.blocks], block access
template<bool Const> class @_block-view_@;    // exposition only
@_see below_@ blocks() noexcept;
@_see below_@ blocks() const noexcept;
```
:::

Add a new subclause \[hive.blocks\] after \[hive.operations\]:

::: wording
::: add
```cpp
template<class T, class Allocator>
template<bool Const>
class hive<T, Allocator>::@_block-view_@ {    // exposition only
public:
  using iterator = conditional_t<Const, hive::const_iterator, hive::iterator>;

  iterator begin() const noexcept;
  iterator end() const noexcept;
  size_type size() const noexcept;
  bool empty() const noexcept { return size() == 0; }
  size_type capacity() const noexcept;
};
```

[#]{.pnum} An object of type _`block-view`_ obtained from a hive refers to one active block
(\[hive.overview\]) of that hive. _`block-view`_ is trivially copyable and, in namespace `ranges`,
models `view`, `borrowed_range`, `bidirectional_range`, `common_range` and `sized_range`.

[#]{.pnum} Each member function of _`block-view`_ in this synopsis has constant complexity. [*Note*:
Incrementing or decrementing an iterator into the block takes amortized constant time
(\[iterator.requirements.general\]). --- *end note*]

```cpp
iterator begin() const noexcept;
iterator end() const noexcept;
```

[#]{.pnum} _Returns_: Iterators such that \[`begin()`, `end()`) is the range of elements in the
block, in iteration order.

```cpp
size_type size() const noexcept;
```

[#]{.pnum} _Returns_: The number of elements in the block.

```cpp
size_type capacity() const noexcept;
```

[#]{.pnum} _Returns_: The number of elements that the block can hold.

```cpp
@_see below_@ blocks() noexcept;
@_see below_@ blocks() const noexcept;
```

[#]{.pnum} _Returns_: A range with one _`block-view`_ object for each active block of `*this`, in
iteration order. Its reference type is _`block-view`_`<false>` for the first overload and
_`block-view`_`<true>` for the second. Its type, in namespace `ranges`, models `view`, `borrowed_range`, `forward_range`,
`common_range` and `sized_range`. Concatenating the elements
of these objects in order yields \[`begin()`, `end()`). [*Note*: Reserved blocks are not included, so no _`block-view`_ in the
range is empty. --- *end note*]

[#]{.pnum} _Complexity_: Constant. For the returned range, obtaining its size, calling `begin()` or
`end()`, and incrementing or dereferencing its iterators each have constant complexity.

[#]{.pnum} _Remarks_: _`block-view`_ objects, and iterators into the returned range, are invalidated by any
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

If Part 1 is also adopted, add this public member to _`block-view`_ in \[hive.blocks\]:

::: wording
::: add
```cpp
template<class F> void for_each(F&& f) const;
```

[#]{.pnum} _Preconditions_: No invocation of `f` inserts into or erases from the hive.

[#]{.pnum} _Effects_: Equivalent to: `for (auto& x : *this) f(x);`
:::
:::
