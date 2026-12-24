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

1. `blocks()`: the active blocks, as a range of small views.
2. `for_each(f)`: a member that visits every element, where `f` may not insert or erase.

The two parts are independent and can be voted on separately. Neither changes the existing interface of
`std::hive`.

With `for_each`, a program can visit elements faster than with a loop over iterators. In hives that were at
least 40% full, it was 1.4 to 2.1 times as fast in our main benchmark. The gains were smaller in sparser hives.
With `blocks()`, a program can divide a hive between threads
without sharing blocks. It can also see how full each block is, which it needs in order to tune block limits.

```cpp
// Standard iterators
for (particle& p : h) p.update(params);

// Blocks, then for_each within each block
for (auto b : h.blocks())
    b.for_each([&](particle& p) { p.update(params); });

// for_each on the whole hive
h.for_each([&](particle& p) { p.update(params); });
```

# Motivation

## Faster serial traversal

A hive's iterators stay valid when other elements are inserted or erased, so in general a loop body is
permitted to do either. Each iterator increment must therefore read the block's current state. The compiler
can remove that work only if it can prove that the body leaves the hive alone. Often it cannot, for example
when the body calls a function that it cannot see.

With `for_each(f)`, however, `f` promises not to insert or erase, and the implementation controls the whole loop
over a block. It can therefore cache state that is known not to change, and use techniques that are difficult
when the client advances an iterator one element at a time:

- choosing a loop at run time to suit dense or sparse blocks, such as visiting a full block as a plain array;
- using heuristics to improve branch prediction and cache prefetching; and
- processing a bitmap or skipfield many slots at a time, for example with vector instructions, to reduce branch
  mispredictions.

Our proposal permits these optimisations but does not require them.

## Efficient parallel traversal

A hive's iterators do not expose its blocks, so a parallel library can divide the work only by stepping through
the hive one element at a time. With `blocks()`, it can hand out whole blocks:

- tasks that work on different blocks share no block and none of its bookkeeping;
- each block reports its size in constant time, so a program can balance the work before it visits any element,
  which matters because erasure leaves blocks unevenly filled; and
- a prefix sum over the block sizes gives each block its own range in a shared output array, so tasks can write
  results in parallel without locks or separate buffers to merge.

## Fragmentation and tuning

Users can already set block limits, with the constructors and `reshape()`, but they cannot directly measure
the effect. `size()` and `capacity()` give only an average for the whole hive, which also counts empty
reserved blocks. The average is the same whether every block is half full, or half the blocks are full and the
rest nearly empty. A program could estimate density from the addresses of the elements, but it would have to
visit every element, and the result would not relate to blocks.

With the proposed block interface, a program can read `b.size()` and `b.capacity()` directly. From these it can
calculate the load factor of each block, and fragmentation statistics for the hive, without visiting any
element. For example, this counts the blocks that are less than a quarter full:

```cpp
auto sparse = std::ranges::count_if(h.blocks(),
    [](auto b) { return b.size() < b.capacity() / 4; });
```

A program can use this to refine block limits, and to decide when compacting with `shrink_to_fit()` or
`reshape()` is worthwhile.

# Proposal

## Part 1: `blocks()`

```cpp
for (auto b : h.blocks()) {
    b.begin(); b.end();   // the hive's own iterators
    b.size();             // elements in the block
    b.capacity();         // elements the block can hold
}
```

`blocks()` returns the active blocks in iteration order, as a range that knows its size. Visiting every
block's elements in turn gives the same sequence as iterating over the hive.

The standard already distinguishes *active* blocks, which contain elements, from *reserved* blocks, which
do not. Reserved blocks have nothing to traverse, so `blocks()` leaves them out and no block view is ever
empty. Their total capacity is `h.capacity()` less the sum of `b.capacity()`. The implementation must keep
a count of active blocks.

Moving to the next block takes constant time on every call, not just amortised constant time. The iterators
within a block are the hive's own, so incrementing them takes *amortised* constant time, as the standard
requires of every iterator. In our three implementations, both steps take constant time in the worst case.

The wording defines the block view as an exposition-only class. Programs can rely on its members and use
`auto` for its type. Implementations choose what it stores, so slots, bitmaps and skipfields stay hidden.

This fits the existing model of `std::hive`, which already states complexity in terms of active blocks and
lets users limit their capacity. The unordered containers offer a similar view of their buckets. We chose
a range instead of a callback because a range also works with standard algorithms and parallel libraries.

## Part 2: `for_each(f)`

`h.for_each(f)` calls `f` on every element in iteration order and returns `f`, like `std::for_each`.
The difference is a precondition: `f` must not insert into or erase from the hive. It may still modify
the elements.

We considered two alternatives to a member function:

- a free function; and
- a faster `std::for_each` for hives.

The hive's structure is needed to make the traversal fast, so a member is appropriate, as with
`list::sort`. A free function would not be found by a call to `std::ranges::for_each`.

A library could special-case its own hive in `std::for_each`, as libc++ does for `deque`, which it visits
one segment at a time. However, nothing states that `f` leaves the hive alone, and a third-party hive has
no portable way to take part.

If both parts are adopted, each block view also has `b.for_each(f)`, with the same precondition.

# Implementation experience

Both parts are implemented and tested in the Scalable Containers library
([github.com/mr-matthew-jones/scalable-containers](https://github.com/mr-matthew-jones/scalable-containers)),
in a simple reference hive and in two optimised layouts, one based on bitmaps and the other on a
skipfield.

## Serial traversal

Between them, our two optimised layouts apply all of the techniques listed in the motivation. In combination,
these made `for_each` 1.4 to 2.1 times as fast as a loop over iterators in hives that were at least 40% full.

The benchmark sums the elements of a hive with room for 10 million `double`
values. Occupancy is the proportion of slots that hold an element. The table compares these two
loops, in nanoseconds per element:

```cpp
// Loop over iterators
for (double x : h) sum += x;

// h.for_each
h.for_each([&](double x) { sum += x; });
```

| Hive      | Occupancy | Loop over iterators | `h.for_each` | Speed-up |
|-----------|----------:|--------------------:|-------------:|---------:|
| Bitmap    |      100% |                1.52 |         0.88 |     1.7× |
| Bitmap    |       80% |                1.62 |         0.91 |     1.8× |
| Bitmap    |       60% |                1.76 |         0.94 |     1.9× |
| Bitmap    |       40% |                1.97 |         1.20 |     1.6× |
| Bitmap    |       20% |                2.87 |         1.93 |     1.5× |
| Bitmap    |       10% |                6.12 |         4.73 |     1.3× |
| Skipfield |      100% |                1.18 |         0.86 |     1.4× |
| Skipfield |       80% |                2.19 |         1.05 |     2.1× |
| Skipfield |       60% |                2.23 |         1.20 |     1.9× |
| Skipfield |       40% |                2.33 |         1.51 |     1.5× |
| Skipfield |       20% |                2.73 |         2.45 |     1.1× |
| Skipfield |       10% |                4.77 |         4.60 |     1.0× |

On a second architecture the speed-ups were 1.1 to 2.3 times. At 40% occupancy or more, we confirmed the
speed-up for `int` and `double` elements with light visitors, both inlined and out of line, while larger elements,
handles to heap data and heavier visitors usually gained less, and a few cases were slower (see the
[benchmark details](https://github.com/mr-matthew-jones/scalable-containers/blob/main/benchmarks/results/platforms.md)).

We also timed two loops over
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

## Parallel traversal

To measure load balancing, we divided 52.5 million elements in 25,008 blocks between 10 threads. With the same
number of blocks for each thread, the busiest thread had 1.78 times the average number of elements. Balancing
by block size brought that to within 0.1% of the average.

`blocks()` works with common parallel libraries. Our library includes an example that uses Intel oneTBB. We
compared these two loops, where `work` is a heavier function that updates one element:

```cpp
// Serial loop over iterators
for (double& x : h) work(x);

// Parallel, one task for each block
auto blocks = h.blocks();
tbb::parallel_for_each(blocks.begin(), blocks.end(), [](auto b) { b.for_each(work); });
```

With 4 threads, the parallel loop ran 2 to 4 times faster. Passing `h.begin()` and `h.end()` to the same oneTBB
algorithm instead was 7 to 17 times *slower* than the serial loop, because it then hands out only a few elements
at a time.

::: note
Each time is the best of 5 repetitions. For details, see the
[library's benchmarks](https://github.com/mr-matthew-jones/scalable-containers/blob/main/benchmarks/results/platforms.md), which cover x86-64 and ARM.
:::

## Diagnostic checks

Both parts are compatible with diagnostic layers. Our library includes a
checked hive that detects an insertion or erasure made inside `for_each`, which would otherwise be
undefined behaviour.

## Related work

The library also implements the sister proposal, "Logarithmic `get_iterator` for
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
of these objects in order yields \[`begin()`, `end()`). For each _`block-view`_ object `b` in the range,
`b.size() > 0` is `true`. [*Note*: Reserved blocks are not included. --- *end note*]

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
