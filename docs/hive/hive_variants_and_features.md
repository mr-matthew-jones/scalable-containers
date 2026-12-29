# hive variants and features

Dec 11, 2026 · @Matthew Jones

*Markdown copy of the online doc, exported 2026-12-13. Names updated for the merged workspace (mmj::containers; hive\<T, Allocator, Layout>, implemented by detail::hive\_bitmap and detail::hive\_skipfield; hive\_simple); the online doc still uses the old ones.*

Two scalable C++26 std::hive implementations, hive\_bitmap and hive\_skipfield, plus the simple reference hive and plf::hive for comparison. hive\_bitmap is the strongest all-rounder, hive\_skipfield iterates dense hives fastest, and the reference is the one to read first.

## What scalable means

A hive is scalable when every common operation takes constant time, however large the hive grows: insert, erase, ++ and --, and turning a pointer to an element back into an iterator (get\_iterator). The standard already makes all of these constant except get\_iterator, which it allows to take time in proportion to the number of blocks. plf::hive searches its blocks one by one, and the reference hive searches an index of its blocks ordered by address, in O(log B): at 10M 8-byte elements one lookup takes about [](#m:hive.get_iterator.10M_elements.8B.simple)81 ns[](#/m) for the reference and [](#m:hive.get_iterator.10M_elements.8B.plf)290 µs[](#/m) for plf::hive, against [](#m:hive.get_iterator.10M_elements.8B.skipfield,hive.get_iterator.10M_elements.8B.bitmap)14–16 ns[](#/m) for the scalable hives.

Markers make it possible. Every M bytes, a power of two, a slot in block memory holds a marker leading to its block. Rounding an element's address down to a multiple of M lands on a marker, so the block is found from the address alone, with no search. Everything built on get\_iterator gets the same benefit, notably erasing an element through a pointer the program holds.

Operations on many elements at once are not constant time: advance, distance and splice walk the blocks they cross, as the standard allows, and clear, copy and destruction visit every element. The markers cost a dead slot every M bytes, and blocks smaller than about M bytes can need extra allocation padding to contain a marker boundary, which is why small scalable hives take more memory than the reference.

Of the variants below, hive\_skipfield and hive\_bitmap are scalable. They share the markers and differ in how each block indexes its slots.

## The variants

**hive\_simple**, in hive/simple.hpp, namespace mmj::containers. The plain implementation, written to be read. Blocks of elements are linked in iteration order, each with a small header in its own allocation. A 16-bit jump-counting skipfield lets ++ cross a run of erased slots in one step, and each block keeps a linked list of its erased runs for reuse. An iterator is a block pointer and an index. get\_iterator searches an index of the blocks ordered by address (compared with std::less, so it is portable), so its time grows with the logarithm of the number of blocks. It has the fastest single insert and erase, and modest memory for small hives.

**hive\_skipfield**, in hive/detail/skipfield/ (container.hpp, which includes block.hpp and iterator.hpp), namespace mmj::containers::detail; used as hive\<T, Allocator, hive\_layout::skipfield>. The reference's skipfield and free list, reorganised for speed. Counters and slots are mirrored through a point called BASE, so an iterator is just two pointers, the element and its counter, and can still find its block. Markers every M bytes make get\_iterator a single memory read at any hive size. It iterates dense hives fastest by a wide margin. Its weak spots are refilling erased slots (about [](#m:hive.ops.insert_into_erased_slots.8B.skipfield)9.6 ns[](#/m) per insert), memory (about [](#m:hive.memory.1M_elements.8B.skipfield)28%[](#/m) overhead at 1M 8-byte elements) and small hives, which can take twice the memory.

**hive\_bitmap**, in hive/detail/bitmap/, in the same three files, namespace mmj::containers::detail; used as hive\<T> (the default layout). The markers of hive\_skipfield, with the skipfield and free list replaced by two bitmaps per block: one marking live slots, one marking free slots, each with a 64-bit summary word. Blocks hold at most 4,096 slots. Its iterator caches the bitmap word it is stepping through. It refills erased slots about [](#m:hive.ops.insert_into_erased_slots.8B.skipfield/hive.ops.insert_into_erased_slots.8B.bitmap)2.8×[](#/m) faster than hive\_skipfield, uses about [](#m:hive.memory.1M_elements.8B.bitmap)6%[](#/m) overhead at 1M 8-byte elements, and iterates scattered hives as fast as the others. It trails hive\_skipfield on dense iteration and on get\_iterator followed by ++. It is the strongest all-rounder.

**hive** is how code picks between the two. hive.hpp includes both, with the hive\_marker\_spacing they share; hive\_limits and from\_range are in hive/detail/common.hpp, shared with hive\_simple. hive\<T, A> is detail::hive\_bitmap\<T, A>, and hive\<T, A, hive\_layout::skipfield> is detail::hive\_skipfield\<T, A>, so switching is one template argument. The layout comes after the allocator, as std::hive\<T, Allocator> has no layout, and defaults to bitmap; skipfield is chosen on purpose, for code dominated by plain-loop traversal of full hives. Class template argument deduction does not work through the alias in every compiler, so write the element type.

**plf::hive**, plf\_hive.h by Matthew Bentley, used unmodified as an outside reference. For elements of 10 bytes or less it uses a 1-byte skipfield and caps blocks at 255 elements: the least memory for small hives and the fastest building of small hives, but many more blocks in large ones, so its get\_iterator is the slowest by far.

## Features

- **Separate block headers.** Each block's bookkeeping sits in its own small allocation, so walking the block list (advance, distance, splice, clear) touches compact memory instead of one far-apart block each.
- **Jump-counting skipfield.** A 16-bit counter per slot: 0 for a live slot; a run of non-live slots stores its length at both ends, so ++ and -- cross the whole run in one step.
- **Free list of runs.** Each block keeps a doubly linked list of its erased runs, with the links stored inside the erased slots themselves. Doubly linked so a run can be removed from the middle when erasures merge runs.
- **Free bitmap.** One bit per slot marks the slots an insert may reuse, with summary words above it, so the lowest free slot is found with a few bit scans and no links to maintain.
- **Markers (O(1) get\_iterator).** Every M bytes, a power of two, a slot holds a marker pointing to its block. Rounding an element's address down to a multiple of M finds the marker, so turning a pointer into an iterator is one memory read at any hive size.
- **Mirrored layout and BASE recovery.** Slots run up and counters run down from a per-block point, BASE. Slot k and counter k sit the same distance from BASE, so the iterator's two pointers determine BASE with a subtraction and an exact division, and BASE leads to the block header and number.
- **Two block layouts (U and L).** Each block picks counters below slots or slots below counters, whichever wastes less of the memory the allocator actually returned.
- **Compact iterators.** hive\_skipfield's iterator is 16 bytes, the element and its counter, with no block pointer: the block is worked out from the two pointers when needed.
- **Branch-prediction hint.** hive\_skipfield borrows bit 0 of the element pointer to mark sparse blocks. In dense blocks ++ guesses "the next slot is live", which the processor predicts well; in sparse blocks it switches to a branch-free hop, so scattered holes do not cause mispredictions.
- **Fixed end guard.** A permanent nonzero counter after each block's last slot, plus a phantom slot that keeps the unused tail a run, lets ++ detect the end of a block without reading its header.
- **Block numbers in block memory.** Each block's number sits beside its header pointer, so comparing iterators in different blocks needs no header read.
- **The 7/8 rule.** A block's first allocation request has no alignment padding. It is kept if wherever it landed still holds at least 7/8 of the requested capacity; otherwise it is retried with padding.
- **Lazy markers.** Markers are written only when appending reaches them, or when space sealed by splice is reused, so creating a block and splicing cost O(1) per block.
- **Cached-word iterator.** hive\_bitmap's iterator keeps a copy of the bitmap word it is in and steps along it with bit scans. Each step checks the copy against the real word and redoes the step if they differ, so iterators stay valid across inserts and erases. The copy is filled on the first ++, not when the iterator is made.
- **Layout choice (hive\_layout).** The hive alias picks the bitmap or the skipfield hive by one template argument; both share hive\_limits and hive\_marker\_spacing.

## Which variant has what

| Feature | reference | hive\_skipfield | hive\_bitmap |
| --- | --- | --- | --- |
| Separate block headers | yes | yes | yes |
| Iteration structure | skipfield | skipfield | live bitmap |
| Finding a free slot | free list | free list | free bitmap |
| Markers, O(1) get\_iterator | no | yes | yes |
| Mirrored layout, BASE recovery | no | yes | no |
| Two block layouts | no | yes | no |
| Iterator | block + index, 16 bytes | element + counter, 16 bytes | element + block + cached word, 24 bytes |
| Branch-prediction hint | no | yes | no |
| Fixed end guard | no | yes | no |
| Block numbers in block memory | no | yes | no (in header) |
| 7/8 rule | no | yes | yes |
| Lazy markers | no | yes | no |
| Cached-word iterator | no | no | yes |
| Largest block (hard limit, slots) | \~65,000 | \~65,000 | 4,096 |

## Measured at a glance

From bench.cpp on [](#m:meta.hive.date)23 Dec 2026[](#/m) ([](#m:meta.hive.compiler)GCC 13.3[](#/m), -O3, [](#m:meta.hive.machine)4 logical CPUs, Intel Xeon Processor @ 2.10GHz[](#/m); gaps under about 15% are noise; regenerate with tools/bench/run\_benchmarks.py). Iteration and refill use 1M 8-byte elements; lower is better throughout.

[//]: # (gen:hive-measured-md)

| Variant | Dense iteration (ns/element) | Iteration, 75% occupancy (ns/element) | Iteration, 50% occupancy (ns/element) | Insert into erased slots (ns) | Pointer to iterator, 10M elements (ns) | Memory overhead, 1M elements (%) | Memory overhead, 100K elements (%) | Build a 100-element hive (ns/element) | Build a 1M-element hive (ns/element) | Build a 100M-element hive (ns/element) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| reference | 1.64 | 1.69 | 1.73 | 8.3 | 81 | 26 | 33 | 4.7 | 3.0 | 3.6 |
| hive\_skipfield | 0.89 | 2.10 | 2.15 | 9.6 | 14 | 28 | 33 | 4.7 | 2.9 | 3.8 |
| hive\_bitmap | 1.47 | 1.68 | 1.75 | 3.4 | 16 | 6 | 9 | 4.8 | 3.3 | 4.1 |
| plf::hive | 1.66 | 1.68 | 1.72 | 7.6 | 289,717 | 16 | 16 | 2.9 | 3.4 | 5.4 |

[//]: # (/gen:hive-measured-md)

---

Copyright © 2026–2027 Matthew Jones
