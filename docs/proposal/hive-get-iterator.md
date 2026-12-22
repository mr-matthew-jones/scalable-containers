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
to take time linear in the number of active blocks. This paper proposes **logarithmic in the number
of active blocks**, with constant time still permitted. The signature, preconditions and results do
not change.

The bound can be met portably. We have implemented it with a balanced tree of blocks, and have also
implemented a constant-time lookup for platforms with flat addressing.

# Motivation

A hive offers stable addresses and constant-time erasure, so a natural use is to keep pointers to
elements and erase through them:

```cpp
for (T* p : dead) h.erase(h.get_iterator(p));
```

The erasure is cheap, but the lookup may search every block. A hive's blocks have a maximum
capacity, so the number of blocks grows in proportion to the number of elements. Erasing a fixed
fraction of the elements this way is therefore quadratic: ten times the data takes about a hundred
times as long, before cache effects make it worse.

No other operation on a single element is allowed to cost this much on every call. (`erase` may also
take time linear in the blocks, but only when it empties one.) Portable code can avoid the lookup
only by storing an iterator beside each pointer, which costs memory and gives up the benefit of
using the pointer as the handle.

The following times are for that loop, erasing 10% of a hive of 8-byte elements in random order:

| Lookup                                    | 1M elements | 10M elements | 100M elements   |
|-------------------------------------------|------------:|-------------:|----------------:|
| Block search, plf::hive                   | 0.83 s      | 210 s        | 19 h (projected) |
| Block search, our reference hive          | 18 ms       | 3.0 s        | 56 min (projected) |
| **Logarithmic: tree, our reference hive** | 7.2 ms      | 0.13 s       | 3.6 s           |
| **Constant: markers, our bitmap hive**    | 1.1 ms      | 0.039 s      | 0.73 s          |

The second and third rows are the same container before and after the change, so they show the
effect of the lookup alone. The plf::hive row is slower partly because it uses smaller blocks for
elements of this size (at most 255 elements, against about 65,000), and so has more of them to
search.

::: note
Times are medians of 3 to 5 runs (one run for plf::hive at 10M), for lookup and erasure together.
Block search at 10M in our
reference hive varied from 2.0 to 9.1 s. Projected times scale up the first 20,000 erasures (our
reference hive) or 2,000 erasures (plf::hive) of the 10 million. For
details of lookup times alone, see the
[library's benchmarks](https://github.com/mr-matthew-jones/scalable-containers/tree/main/benchmarks).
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

**Why not require constant time?** The constant-time technique we use relies on converting pointers
to integers and back, which is not portable. The logarithmic bound removes the quadratic behaviour
on every platform and leaves implementations free to do better.

**Why not leave it to implementations?** Portable code can rely only on the specified bound, so it
would still need to store iterators.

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
