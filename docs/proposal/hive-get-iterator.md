---
title: "Logarithmic `get_iterator` for `std::hive`"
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

`std::hive::get_iterator(p)` turns a pointer to an element back into an iterator. C++26 allows it to
take time linear in the number of active blocks, which makes erasing by pointer too slow in a large
hive. This paper proposes *logarithmic* in the number of active blocks as the worst case, with constant time
still permitted. The signature, preconditions and results do not change.

We have implemented the bound portably with a balanced tree of blocks. We have also implemented a
constant-time lookup for platforms with flat addressing.

# Motivation

A hive balances fast insertion, erasure and iteration with compact memory and stable addresses. Because
addresses are stable, other data structures can hold plain pointers to the elements. To erase an element
through such a pointer, the hive must first turn the pointer back into an iterator:

```cpp
std::hive<T> hive = /* ... */;          // n elements
std::vector<T*> finished = /* ... */;   // k pointers to elements of hive

for (T* p : finished) {                 // O(k n) in total, in the worst case
    auto it = hive.get_iterator(p);     // O(n): may search every block
    hive.erase(it);                     // O(1), unless it empties a block
}
```

Not every use of a hive needs this lookup, but its cost is a gap in the performance guarantees of
`std::hive`. The current bound has three consequences:

- erasing _k_ elements through stored pointers takes O(_k_ _n_) time in the worst case, which is quadratic
  when _k_ is a fixed fraction of _n_;
- avoiding that cost takes extra memory; and
- one operation is much more expensive than all the others.

The lookup is linear in _n_ because blocks have a maximum capacity, so their number grows in proportion to
the size of the hive. *Quadratic* time makes erasing by pointer impractical at scale.

Portable code can avoid the lookup only by storing iterators. However, these are typically two or three
times the size of a pointer, and must be kept in sync with the hive.

No other operation on a single element may cost this much on *every* call. `erase` may also take time
linear in the blocks, but only when it empties one, and that cost is normally amortised over the elements
that the block held.

With a *logarithmic* bound, the _k_ lookups take O(_k_ log _n_) time in the worst case, and plain pointers can
serve as handles in hives of any size. For example, a hive
of 2^32^ elements in blocks of 2^16^ has 65,536 blocks. A block search may take up to 65,536 steps for
each lookup, but a balanced tree takes about 16. Implementations may still do better than the bound
requires. Our bitmap and skipfield hives look up any element in constant time, also in the worst case.

The following table gives the time per erasure in the loop above, when it erases a tenth of the
elements in random order:

| Lookup                                    | Element  | 1M elements | 10M elements | 100M elements |
|-------------------------------------------|----------|------------:|-------------:|--------------:|
| Block search, plf::hive                   | 8 bytes  | 6.2 µs      | 153 µs       | 2,440 µs      |
| Block search, plf::hive                   | 16 bytes | 0.098 µs    | 1.0 µs       | 94 µs         |
| Logarithmic: tree, our reference hive     | 8 bytes  | 0.044 µs    | 0.076 µs     | 0.22 µs       |
| Logarithmic: tree, our reference hive     | 16 bytes | 0.044 µs    | 0.075 µs     | 0.20 µs       |
| Constant: markers, our bitmap hive        | 8 bytes  | 0.008 µs    | 0.014 µs     | 0.040 µs      |
| Constant: markers, our bitmap hive        | 16 bytes | 0.009 µs    | 0.016 µs     | 0.044 µs      |

At these rates, erasing 10 million of 100 million 8-byte elements takes nearly 7 hours with the block
search and about 2 seconds with the tree. The block search is faster with 16-byte elements because
plf::hive then allows 8,192 elements in a block instead of 255. Larger blocks delay the problem but do
not remove it.

::: note
Each time is the best of 5 repetitions and includes both lookup and erasure. Block searches are timed
over the first 10,000 erasures, or 1,000 at 100M elements. For details, see the
[library's benchmarks](https://github.com/mr-matthew-jones/scalable-containers/blob/main/benchmarks/results/platforms.md), which cover x86-64 and ARM.
:::

# Proposal

Change the complexity of `get_iterator` from linear to logarithmic in the number of active blocks. The
bound applies to every call. It is a *worst-case* bound, not an amortised or expected one.

The precondition does not change. As today, `p` must point to an element of `*this`. The bound covers finding the element, not checking that
`p` belongs to the hive.

The complexity of insertion and erasure does not change either. An index of blocks changes only when a block
becomes active, stops being active or moves between hives.
Container complexity counts operations on the contained objects (\[container.requirements.pre\]), and
updating the index performs none.

The cost of updating the index is low. Blocks are added and removed infrequently, and the cost is normally
amortised over all the elements in the block. For example, inserting 2^32^ elements in blocks of 2^16^
adds 65,536 blocks, each at an amortised cost in the order of 16 steps. That is about a million steps for
four billion insertions.

An implementation that searches its blocks today would need to add an index, which changes the layout of
the hive or its blocks. The change is cheapest before implementations commit to an ABI.

## Alternatives considered

We could require constant time. However, our constant-time technique relies on pointer arithmetic that
treats addresses as integers, so it requires a flat address space. Our implementation already supports
allocators with fancy pointers, such as offset pointers into shared memory that each process maps at a
different address. The mappings must differ by a multiple of the marker spacing, and pointers that hold more
than an address, such as CHERI capabilities, are not supported.

A hash table keyed by rounded address would usually take constant time, but only as an *expected* cost. One
lookup can take much longer when keys collide, and adding a block may have to allocate and rehash the table. A radix tree keyed by block address would give constant time in the worst case, but it also treats addresses
as integers, and it needs more memory and code. We know of no portable method that takes constant time in the worst case.

The logarithmic bound avoids these issues. It still removes the quadratic behaviour on every platform, and
the measurements above show that the improvement is large in practice.

The bound could also stay as it is, leaving a faster lookup to implementations. Portable code could not
rely on one, so it would have to store iterators at the expense of memory, accept slow erasure on some platforms, or use another container.

# Implementation experience

Both techniques are implemented and tested in the Scalable Containers library
([github.com/mr-matthew-jones/scalable-containers](https://github.com/mr-matthew-jones/scalable-containers)).

## Logarithmic: a tree of blocks

Our reference hive, `hive_simple`, keeps its blocks in a binary search tree ordered by address.
`get_iterator(p)` finds the last block that starts at or before `p`.

The tree is portable. Addresses are compared with `std::less`, which gives a strict total order over pointers. Nothing is
assumed about how pointers convert to integers.

The tree allocates no memory, and each block header gains two links. We use a scapegoat tree because it stores no balancing data in the
blocks, but any balanced tree would do.

A lookup takes logarithmic time in the worst case, because the depth of the tree is always bounded. Only
adding or removing a block is amortised: one update may rebuild the tree in linear time, but the amortised
cost is logarithmic in the number of blocks. `splice` merges the two trees in time linear in their blocks,
which its current bound allows.

Our tree also holds reserved blocks, so its lookups are logarithmic in all blocks. Adding a block only
when it becomes active would meet the proposed bound exactly.

## Constant: markers at regular addresses

Our bitmap and skipfield hives place a small marker in block memory at every multiple of _M_ bytes,
where _M_ is a power of two. `get_iterator(p)` rounds the address down to a multiple of _M_ and reads
the marker there, which leads to the block.

The lookup takes the same steps on every call, for any number of blocks, so it is constant in the worst case.
It still slows on large hives as markers fall
out of cache. The slots that a marker overlaps cannot hold elements. The bitmap hive's total memory overhead for 1M
8-byte elements is 6%, markers included.

## Related work

The library also implements the sister proposal, "Block traversal for `std::hive`". The two form a
collection of hive improvements, and each can be adopted without the other.

# Interaction with other proposals

[LWG4600](https://cplusplus.github.io/LWG/issue4600) suggests removing the precondition, so that
`get_iterator` returns `end()` for a pointer that is not to an element of the hive. This paper does not
depend on that change. The tree could support it, by comparing `p` with the bounds of the block it finds.
Markers could not, because reading a marker is valid only if `p` points into a block.

[P3933](https://wg21.link/p3933) proposes a `constexpr` hive for C++29. Pointers into different blocks
cannot be ordered during constant evaluation, so the bound may need to apply only at run time.

# Wording

Relative to the current working draft. Modify \[hive.operations\]:

::: wording
```cpp
iterator get_iterator(const_pointer p) noexcept;
const_iterator get_iterator(const_pointer p) const noexcept;
```

_Preconditions_: `p` points to an element in `*this`.

_Returns_: An `iterator` or `const_iterator` pointing to the same element as `p`.

_Complexity_: [Linear]{.rm} [Logarithmic]{.add} in the number of active blocks in `*this`.
:::

In \[version.syn\], update the value of `__cpp_lib_hive` to the date of adoption.
