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
hive. This paper proposes **logarithmic in the number of active blocks**, with constant time still
permitted. The signature, preconditions and results do not change.

We have implemented the bound portably with a balanced tree of blocks. We have also implemented a
constant-time lookup for platforms with flat addressing.

# Motivation

A hive balances fast insertion, erasure and iteration with compact memory and stable addresses. Many
programs choose it for that balance and never need to turn a pointer back into an iterator. This paper
closes one gap in the performance guarantees of `std::hive`, which makes hive competitive for more use
cases.

The gap affects programs that rely on stable addresses. A common use case at scale is an application
that inserts, iterates and erases frequently, in some balance, while other data structures hold
pointers or handles to the elements. Some of these programs mark finished elements as dead and leave
them in place. Others erase them to reuse the memory, and may have only their pointers:

```cpp
std::hive<T> hive = /* ... */;
std::vector<T*> finished = /* ... */;   // pointers to elements of hive

for (T* p : finished) {
    auto it = hive.get_iterator(p);
    hive.erase(it);
}
```

Examples are entities destroyed by handle, graph nodes unlinked by their neighbours, and mesh
triangles removed during refinement.

**The current bound makes this loop quadratic.** Each erasure takes constant time, but the lookup
before it may search every block. Blocks have a maximum capacity, so their number grows in proportion
to the size of the hive. When a program erases a fixed fraction of the elements, a hive ten times the
size needs ten times as many lookups, and each may search ten times as many blocks. The loop takes
about a hundred times as long. At scale, this rules out `std::hive` for programs that erase by pointer.

**The workaround gives up compact memory.** Portable code can avoid the lookup only by storing
iterators, which are often two or three times the size of a pointer and must be kept in step with the
hive.

**No other operation on a single element may cost this much on every call.** `erase` may also take time
linear in the blocks, but only when it empties one. That cost is normally amortised over the elements
that the block held.

**A logarithmic bound removes the problem.** A hive of 2^32^ elements in blocks of 2^16^ has 65,536
blocks. A block search may take up to 65,536 steps for each lookup, but a balanced tree takes about 16.
Plain pointers can then serve as handles in hives of any size.

**The bound is a ceiling, not a target.** Implementations are free to do better. Our bitmap and
skipfield hives look up any element in constant time.

The following table gives the time per erasure in the loop above, when it erases a tenth of the
elements in random order:

| Lookup                                    | Element  | 1M elements | 10M elements | 100M elements |
|-------------------------------------------|----------|------------:|-------------:|--------------:|
| Block search, plf::hive                   | 8 bytes  | 6.2 µs      | 153 µs       | 2,440 µs      |
| Block search, plf::hive                   | 16 bytes | 0.098 µs    | 1.0 µs       | 94 µs         |
| **Logarithmic: tree, our reference hive** | 8 bytes  | 0.044 µs    | 0.076 µs     | 0.22 µs       |
| **Logarithmic: tree, our reference hive** | 16 bytes | 0.044 µs    | 0.075 µs     | 0.20 µs       |
| **Constant: markers, our bitmap hive**    | 8 bytes  | 0.008 µs    | 0.014 µs     | 0.040 µs      |
| **Constant: markers, our bitmap hive**    | 16 bytes | 0.009 µs    | 0.016 µs     | 0.044 µs      |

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

Change the complexity of `get_iterator` from linear to logarithmic in the number of active blocks.

**The precondition stays.** As today, `p` must point to an element of `*this`. The bound covers finding
the element, not checking that `p` belongs to the hive.

**Insertion and erasure keep their bounds.** An index of blocks changes only when a block becomes
active, stops being active or moves between hives. Container complexity counts operations on the
contained objects (\[container.requirements.pre\]), and updating the index performs none.

**Updating the index costs little.** Blocks are added and removed infrequently, and the cost is normally
amortised over all the elements in the block. For example, inserting 2^32^ elements in blocks of 2^16^
adds 65,536 blocks at about 16 steps each. That is about one million steps for four billion insertions.

**Why not require constant time?** Our constant-time technique converts pointers to integers and back,
which is not portable. A radix tree keyed by block address would also give constant time, but it needs
more memory and code. The logarithmic bound removes the quadratic behaviour on every platform.

**Why not leave it to implementations?** Portable code can rely only on the specified bound. It would
have to store iterators at the expense of memory, accept slow erasure on some platforms, or use another
container.

**ABI.** An implementation that searches its blocks today would need to add an index, which changes the
layout of the hive or its blocks. The change is cheapest before implementations commit to an ABI.

# Implementation experience

Both techniques are implemented and tested in the Scalable Containers library
([github.com/mr-matthew-jones/scalable-containers](https://github.com/mr-matthew-jones/scalable-containers)).

## Logarithmic: a tree of blocks

Our reference hive, `hive_simple`, keeps its blocks in a binary search tree ordered by address.
`get_iterator(p)` finds the last block that starts at or before `p`.

- **Portable.** Addresses are compared with `std::less`, which gives a strict total order over
  pointers. Nothing is assumed about how pointers convert to integers.
- **Small.** Each block header gains two links, and the tree allocates nothing. We use a scapegoat tree
  because it stores no balancing data in the blocks, but any balanced tree would do.
- **Cheap to maintain.** Adding or removing a block takes amortised logarithmic time in the number of
  blocks. `splice` merges the two trees in time linear in their blocks, which its current bound allows.
- **One simplification.** Our tree also holds reserved blocks, so its lookups are logarithmic in all
  blocks. Adding a block only when it becomes active would meet the proposed bound exactly.

## Constant: markers at regular addresses

Our bitmap and skipfield hives place a small marker in block memory at every multiple of _M_ bytes,
where _M_ is a power of two. `get_iterator(p)` rounds the address down to a multiple of _M_ and reads
the marker there, which leads to the block.

- **One read.** The lookup takes the same steps for any number of blocks. It still slows on large hives
  as markers fall out of cache.
- **Small cost in space.** The slots that a marker overlaps cannot hold elements. The bitmap hive's
  total memory overhead for 1M 8-byte elements is 6%, markers included.
- **Not fully portable.** Rounding needs a flat address space, so the technique does not suit
  capability hardware such as CHERI.

## Related work

The library also implements the sister proposal, "Block traversal for `std::hive`". The two form a
collection of hive improvements, and each can be adopted without the other.

# Interaction with other proposals

- **[LWG4600](https://cplusplus.github.io/LWG/issue4600)** suggests removing the precondition, so that
  `get_iterator` returns `end()` for a pointer that is not to an element of the hive. This paper does
  not depend on that change. The tree could support it, by comparing `p` with the bounds of the block it
  finds. Markers could not, because reading a marker is valid only if `p` points into a block.
- **[P3933](https://wg21.link/p3933)** proposes a `constexpr` hive for C++29. Pointers into different
  blocks cannot be ordered during constant evaluation, so the logarithmic bound would need library
  support there or should apply only at run time.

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
