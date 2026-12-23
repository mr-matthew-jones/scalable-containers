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

`std::hive::get_iterator(p)` turns a pointer to an element back into an iterator. C++26 allows it
to take time linear in the number of active blocks. This is a gap in the
performance guarantees of hive, and it makes erasing by pointer too slow in a large hive. This
paper proposes **logarithmic in the number
of active blocks**, with constant time still permitted. The signature, preconditions and results do
not change.

The bound can be met portably. We have implemented it with a balanced tree of blocks, and have also
implemented a constant-time lookup for platforms with flat addressing.

# Motivation

A hive balances fast insertion, erasure and iteration with compact memory and stable addresses. Many
programs choose it for that balance and never need to turn a pointer back into an iterator. This paper
does not claim otherwise. It addresses one gap in the performance guarantees of `std::hive`, and
closing that gap makes hive competitive for more use cases.

The gap affects programs that rely on stable addresses. A common use case at scale is an application
that inserts, iterates and erases frequently, in some balance, while other data structures hold
pointers or handles to the elements. Some of these programs leave finished
elements in place and mark them as dead. Others erase them to reuse the memory. When erasing a
large subset of the elements, such a program may have only their pointers:

```cpp
std::hive<T> hive = /* ... */;
std::vector<T*> finished = /* ... */;   // pointers to elements of hive

for (T* p : finished) {
    auto it = hive.get_iterator(p);
    hive.erase(it);
}
```

Examples are entities destroyed by handle, graph nodes
unlinked by their neighbours, and mesh triangles removed during refinement.

**The current bound makes this quadratic.** The erasure takes constant time, but
the lookup before it may search every block. A hive's blocks have a maximum capacity, so the number of
blocks grows in proportion to the number of elements. Erasing a fixed fraction of the elements this
way therefore takes quadratic time in the size of the hive. A hive ten times the size has ten times
as many elements to erase, and each lookup may search ten times as many blocks, so the loop takes about
a hundred times as long. At scale, this rules out `std::hive` for programs that erase by pointer.

**The workaround gives up compact memory.** Portable code can avoid the lookup only by storing an
iterator beside each pointer, or in place of it. An iterator is often two or three times the size of a
pointer, and a separate table of iterators must be kept in step with the hive.

No other operation on a single element is allowed to cost this much on every call. (`erase` may also
take time linear in the blocks, but only when it empties one, so that cost is normally amortised over
the elements that the block held.)

**A logarithmic bound removes the problem.** Consider 2^32^ elements in blocks of 2^16^, which makes
65,536 blocks. A search of the blocks may take up to 65,536 steps for each lookup, but a balanced tree
takes about 16. Ten times the elements adds only three or four more. Plain pointers can then serve as
handles in hives of any size.

**The bound is a ceiling, not a target.** Implementations are free to do better, and our bitmap and
skipfield hives look up any element in constant time.

The following times are per erasure in that loop, with a tenth of the elements in random order as
`finished`:

| Lookup                                    | Element  | 1M elements | 10M elements | 100M elements |
|-------------------------------------------|----------|------------:|-------------:|--------------:|
| Block search, plf::hive                   | 8 bytes  | 6.2 µs      | 153 µs       | 2,440 µs      |
| Block search, plf::hive                   | 16 bytes | 0.098 µs    | 1.0 µs       | 94 µs         |
| **Logarithmic: tree, our reference hive** | 8 bytes  | 0.044 µs    | 0.076 µs     | 0.22 µs       |
| **Logarithmic: tree, our reference hive** | 16 bytes | 0.044 µs    | 0.075 µs     | 0.20 µs       |
| **Constant: markers, our bitmap hive**    | 8 bytes  | 0.008 µs    | 0.014 µs     | 0.040 µs      |
| **Constant: markers, our bitmap hive**    | 16 bytes | 0.009 µs    | 0.016 µs     | 0.044 µs      |

At these rates, erasing 10 million of 100 million 8-byte elements takes nearly 7 hours with the
block search and about 2 seconds with the tree. The block search depends heavily on the block size:
plf::hive's blocks hold at most 255 elements of 8 bytes, but 8,192 of 16 bytes. Larger blocks delay
the problem but do not remove it.

::: note
Each time is the best of 5 repetitions and covers lookup and erasure together. Block searches are
timed over the first 10,000 erasures, or 1,000 at 100M elements. For details, see the
[library's benchmarks](https://github.com/mr-matthew-jones/scalable-containers/blob/main/benchmarks/results/platforms.md), which cover x86-64 and ARM.
:::

# Proposal

Change the complexity of `get_iterator` from linear to logarithmic in the number of active blocks.

**The precondition stays.** As today, `p` must point to an element of `*this`, and the behaviour is
undefined otherwise. The bound covers finding the element, not checking that `p` belongs to the
hive.

**Insertion and erasure keep their bounds.** An index of blocks changes only when a block becomes
active, stops being active or moves between hives, not on each insertion or erasure. Container
complexity is stated in operations on the contained objects (\[container.requirements.pre\]), and
updating the index performs none.

**Updating the index costs little.** Adding or removing a block is an infrequent path, and its cost is
normally amortised over all the elements that the block holds. For example, inserting 2^32^ elements in
blocks of 2^16^ adds 65,536 blocks at about 16 steps each. That is about one million steps for four
billion insertions.

**Why not require constant time?** The constant-time technique we use relies on converting pointers
to integers and back, which is not portable. A radix tree keyed by block address would also give
constant time, but it needs more memory and code. The logarithmic bound removes the quadratic behaviour
on every platform and leaves implementations free to do better.

**Why not leave it to implementations?** Portable code can rely only on the specified bound.
It would have to store iterators, at the expense of memory, or accept slow erasure on some platforms,
or use another container.

**ABI.** An implementation that searches its blocks today would need to add an index, changing the
layout of the hive or its blocks. The change is cheapest before implementations commit to an ABI.

# Implementation experience

Both techniques are implemented and tested in the Scalable Containers library
([github.com/mr-matthew-jones/scalable-containers](https://github.com/mr-matthew-jones/scalable-containers)).

## Logarithmic: a tree of blocks

Our reference hive, `hive_simple`, keeps its blocks in a binary search tree ordered by address.
`get_iterator(p)` finds the last block that starts at or before `p`.

- **Portable.** Addresses are compared with `std::less`, which gives a strict total order over
  pointers, so nothing is assumed about how pointers convert to integers.
- **Small.** The tree is intrusive: each block header gains two links, and the tree allocates
  nothing. We use a scapegoat tree because it stores no balancing data in the blocks. Any balanced
  tree would do.
- **Cheap to maintain.** Adding or removing a block is amortised logarithmic in the number of
  blocks. `splice` merges the two trees in time linear in their blocks, which its current bound
  allows.
- **One simplification.** Our tree also holds reserved blocks, so its lookups are logarithmic in all
  blocks. Adding a block only when it becomes active would meet the proposed bound exactly.

## Constant: markers at regular addresses

Our bitmap and skipfield hives place a small marker in block memory at every multiple of _M_ bytes,
where _M_ is a power of two. Each marker leads to its block. `get_iterator(p)` rounds the address
down to a multiple of _M_ and reads the marker there.

- **One read.** The lookup takes the same steps for any number of blocks. It still slows on large
  hives as markers fall out of cache.
- **Small cost in space.** The slots that a marker overlaps cannot hold elements. The bitmap hive's
  total memory overhead for 1M 8-byte elements is 6%, markers included.
- **Not fully portable.** Rounding needs a flat address space, so the technique does not suit
  capability hardware such as CHERI.

## Related work

The library provides this proposal together with its sister proposal, on block traversal (`blocks()`
and a member `for_each`), as one collection of hive improvements. The two papers are independent, and
either can be adopted without the other.

# Interaction with other proposals

- **[LWG4600](https://cplusplus.github.io/LWG/issue4600)** suggests removing the
  precondition, so that `get_iterator` returns `end()` for a pointer that is not to an element of the
  hive. This paper does not depend on that change. The tree supports this, because
  it compares `p` with the bounds of the block it finds. Markers do not, because `p` must point into
  a block for the marker read to be valid. Adopting that change would rule out markers, but not the
  bound proposed here.
- **[P3933](https://wg21.link/p3933)** proposes a `constexpr` hive for C++29. Pointers into
  different blocks have no order that can be tested during constant evaluation, so the
  logarithmic bound would need library support there or should apply only at run time.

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
