# hive\_skipfield: implementation storage layout

Dec 8, 2026 · @Matthew Jones

## Overview

Every hive\_skipfield block keeps its elements in slots, with one 2-byte skip counter per slot, and markers that let get\_iterator(p) find an element's block with one memory read.

- **Slots** hold elements, one element's worth of memory each, and run upward in memory.
- **Counters** are 2 bytes each, one per slot, and counter k describes slot k. In memory the counters run backwards, mirrored through a point called BASE, as explained below.
- **Markers** sit in slots at regular address boundaries. Each says how far away BASE is, so any element's pointer can find its block's BASE.
- **The block header** is a separate small allocation holding the block's bookkeeping. The block keeps a pointer to it next to BASE.

The introductory diagrams use 10-byte elements and a marker every 100 bytes, so each marker fills exactly one cell. In practice the spacing is a power of two bytes (1024 for 8-byte elements). That lets a pointer find its nearest marker with a single bit mask. A marker then sits in whichever slot covers that boundary. The worked examples at the end show real memory, with markers every 32 bytes.

## The skipfield as run-length gaps

Before the memory layout, here is the idea behind the counters. Read the slots of a block in order and call any slot without an element part of a gap. The skipfield is a run-length encoding of the gaps: every slot with an element gets 0, and every slot in a gap gets the length of its gap.

```text
slot     0         1         2
         01234567890123456789012345
counter  00055555000220000001003330
```

This block has gaps of 5 (slots 3 to 7), 2 (slots 11 and 12), 1 (slot 19) and 3 (slots 22 to 24).

Each gap stores its own length, so the iterator crosses it in one step. To find the element after slot k, ++ reads counter k + 1: 0 means slot k + 1 holds an element; N means a gap starts there, so the next element is N + 1 slots on. From slot 2, counter 3 is 5, so ++ lands on slot 8. -- does the same leftwards: from slot 8 it reads counter 7, which is also 5, and lands on slot 2.

That example also shows that ++ only ever reads the first counter of a gap, and -- only the last. The counters in between are never read, so they need not be kept up to date:

```text
slot     0         1         2
         01234567890123456789012345
counter  0005???5000220000001003?30
```

Here ? means any value. Gaps of 1 or 2 slots have no interior, so 1 and 22 stay as they are. Erasing an element, or putting one back into a gap, then changes only counters at the ends of gaps, never every counter inside one. This form is called a jump-counting skipfield, and it is what hive\_skipfield and hive\_simple store.

The rest of this document fills in the details of the real blocks:

- A gap is any run of slots without an element: erased slots, slots not used yet, and slots that hold a marker.
- The gap at the end of the block, made of slots not used yet, is only ever entered by ++, so it stores just its first counter.
- Extra counters before slot 0 and after the last slot (START and END in the Key) tell -- and ++ where the block stops.
- In memory, the counters are stored in reverse order, as explained in [Why the counters run backwards](#why-the-counters-run-backwards).

## Key

Counter k always describes slot k, including the special slots, which take the numbers just outside the elements. These are the same numbers as the code's slots\[i\] and skip\[i\].

```text
Names:
  slot k     one element's worth of memory
  counter k  2 bytes describing slot k

Counter values:
  0        slot k holds an element
  N        start or end of a gap N slots long
           (erased, not used yet or markers);
           ++ and -- jump the whole gap at once
  START    counter -1: -- stops here
  END      counter n+1: ++ stops here
  ????     never read: counters inside a gap,
           and all but the first counter of
           the gap at the end of the block

Slot contents:
  element       a live element
  erased        free for reuse; the first erased
                slot of a gap holds links in the
                block's list of free gaps, the
                rest hold ????
  not used yet  ????
  marker        says how far away BASE is;
                never holds an element

Special slots (once per block):
  header pointer     points to the block's header
  block number       the block's place in the
                     list, beside the header
                     pointer
  just past the end  slot n: one past the last
                     real slot, so the gap at the
                     end is never empty
                     (U: no memory, counter only)
```

## Slots and counters side by side

Counter k always describes slot k, so the clearest first picture of a block lists them in pairs, one row per slot number. These tables show the same two blocks as the address diagrams below, in slot order rather than address order.

Reading down a table is what ++ does: from an element, look at the next row's counter. 0 means the next slot holds an element; N means jump N rows, over the whole gap.

```text
Layout U

 slot  holds                        counter
 ────  ───────────────────────────  ──────────────────
  -2   marker + block number        ????
  -1   header pointer               START
   0   element                      0
   ⋮
   7   element                      0
   8   marker                       1   gap of one
   9   element                      0
   ⋮
  15   element                      0
  16   erased: free-gap links       3   gap start
  17   erased: ????                 ????
  18   marker                       3   gap end
  19   element                      0
   ⋮
  24   element (last in use)        0
  25   not used yet: ????           4   gap start
  26   not used yet: ????           ????
  27   not used yet: ????           ????
  28   just past the end            ????
       (no memory)
  29   (no slot)                    END
```

```text
Layout L

 slot  holds                        counter
 ────  ───────────────────────────  ──────────────────
  -1   marker                       START
   0   element                      0
   ⋮
   8   element                      0
   9   marker                       1   gap of one
  10   element                      0
   ⋮
  16   element                      0
  17   erased: free-gap links       3   gap start
  18   erased: ????                 ????
  19   marker                       3   gap end
  20   element                      0
   ⋮
  23   element (last in use)        0
  24   not used yet: ????           4   gap start
  25   not used yet: ????           ????
  26   not used yet: ????           ????
  27   just past the end:           ????
       block number
  28   header pointer               END
```

The two layouts hold the same kinds of rows. They differ only in where the block's special slots go: before slot 0 in U, after the last slot in L.

## Why the counters run backwards

In memory the counters are stored backwards: slots run upward and counters run downward, mirrored through one point, BASE. Slot k and counter k sit the same distance from BASE, measured in items not bytes, on opposite sides.

If a slot is e places from BASE (negative in layout L), the slot starts at BASE + e × S and its counter at BASE − 2 − 2e, where S is the slot size in bytes.

The mirror keeps the iterator small. It stores only the slot pointer p and the counter pointer q, not BASE or the block header. Subtracting cancels BASE: p − q − 2 = e × (S + 2), so e, and from it BASE, the block number and the header pointer, can be worked out from the iterator's two pointers when it crosses into another block or is compared with an iterator in another block.

The mirror also makes get\_iterator one memory read: the marker gives BASE, and the element's counter is its slot's mirror image through BASE.

Each block is folded one of two ways, whichever wastes less of the memory the allocator returned. The layouts are named according to whether the slots are in upper or lower memory:

- **Upper Layout**: counters below BASE, slots above it.
- **Lower Layout**: slots below BASE, counters above it.

An iterator is 16 bytes: a pointer to the element's slot and a pointer to its counter. hive\_skipfield borrows the low bit of the slot pointer as a hint that the block is sparse.

## Layout U (upper): counters below BASE, slots above

In layout U, BASE sits on a marker boundary and holds the block's first marker and its block number, followed by the header pointer. The cell just past the end (slot 28) takes no memory; only its counter exists. Low addresses are at the top.

```text
 address
       ┌──────────────────────────────────────┐
       │ ????  spare allocator memory         │
       ├──────────────────────────────────────┤
   936 │ counter 29   END                     │
   938 │ counter 28   ????                    │
   940 │ counter 27   ????                    │
   942 │ counter 26   ????                    │
   944 │ counter 25   4  gap start            │
   946 │ counter 24   0                       │
       │   ⋮                                  │
   956 │ counter 19   0                       │
   958 │ counter 18   3  gap end              │
   960 │ counter 17   ????                    │
   962 │ counter 16   3  gap start            │
   964 │ counter 15   0                       │
       │   ⋮                                  │
   976 │ counter  9   0                       │
   978 │ counter  8   1  gap of one           │
   980 │ counter  7   0                       │
       │   ⋮                                  │
   992 │ counter  1   0                       │
   994 │ counter  0   0                       │
   996 │ counter -1   START                   │
   998 │ counter -2   ????                    │
 ══════╪══ 1000: BASE ════════════════════════╪══
  1000 │ slot -2      marker + block number   │
  1010 │ slot -1      header pointer: 500     │
  1020 │ slot  0      element                 │
  1030 │ slot  1      element                 │
       │   ⋮                                  │
  1080 │ slot  6      element                 │
  1090 │ slot  7      element                 │
 ══════╪══ 1100 ══════════════════════════════╪══
  1100 │ slot  8      marker: BASE 100 back   │
  1110 │ slot  9      element                 │
  1120 │ slot 10      element                 │
       │   ⋮                                  │
  1170 │ slot 15      element                 │
  1180 │ slot 16      erased: free-gap links  │
  1190 │ slot 17      erased: ????            │
 ══════╪══ 1200 ══════════════════════════════╪══
  1200 │ slot 18      marker: BASE 200 back   │
  1210 │ slot 19      element                 │
  1220 │ slot 20      element                 │
       │   ⋮                                  │
  1260 │ slot 24      element (last in use)   │
  1270 │ slot 25      not used yet: ????      │
  1280 │ slot 26      not used yet: ????      │
  1290 │ slot 27      not used yet: ????      │
  1300 │ slot 28      just past the end       │
       │              (no memory)             │
       ├──────────────────────────────────────┤
       │ ????  spare allocator memory         │
       └──────────────────────────────────────┘
```

## Layout L (lower): slots below BASE, counters above

In layout L, the block starts with a marker on a boundary, and BASE sits wherever the slots end. The just-past-the-end slot, which also holds the block number, and the header pointer take real memory just below BASE.

```text
 address
       ┌──────────────────────────────────────┐
       │ ????  spare allocator memory         │
 ══════╪══ 1000 ══════════════════════════════╪══
  1000 │ slot -1      marker: BASE 300 ahead  │
  1010 │ slot  0      element                 │
  1020 │ slot  1      element                 │
       │   ⋮                                  │
  1080 │ slot  7      element                 │
  1090 │ slot  8      element                 │
 ══════╪══ 1100 ══════════════════════════════╪══
  1100 │ slot  9      marker: BASE 200 ahead  │
  1110 │ slot 10      element                 │
  1120 │ slot 11      element                 │
       │   ⋮                                  │
  1170 │ slot 16      element                 │
  1180 │ slot 17      erased: free-gap links  │
  1190 │ slot 18      erased: ????            │
 ══════╪══ 1200 ══════════════════════════════╪══
  1200 │ slot 19      marker: BASE 100 ahead  │
  1210 │ slot 20      element                 │
  1220 │ slot 21      element                 │
       │   ⋮                                  │
  1240 │ slot 23      element (last in use)   │
  1250 │ slot 24      not used yet: ????      │
  1260 │ slot 25      not used yet: ????      │
  1270 │ slot 26      not used yet: ????      │
  1280 │ slot 27      past end: block number  │
  1290 │ slot 28      header pointer: 500     │
 ══════╪══ 1300: BASE ════════════════════════╪══
  1300 │ counter 28   END                     │
  1302 │ counter 27   ????                    │
  1304 │ counter 26   ????                    │
  1306 │ counter 25   ????                    │
  1308 │ counter 24   4  gap start            │
  1310 │ counter 23   0                       │
       │   ⋮                                  │
  1316 │ counter 20   0                       │
  1318 │ counter 19   3  gap end              │
  1320 │ counter 18   ????                    │
  1322 │ counter 17   3  gap start            │
  1324 │ counter 16   0                       │
       │   ⋮                                  │
  1336 │ counter 10   0                       │
  1338 │ counter  9   1  gap of one           │
  1340 │ counter  8   0                       │
       │   ⋮                                  │
  1354 │ counter  1   0                       │
  1356 │ counter  0   0                       │
  1358 │ counter -1   START                   │
       ├──────────────────────────────────────┤
       │ ????  spare allocator memory         │
       └──────────────────────────────────────┘
```

In both layouts END is counter n+1, where n is the number of the just-past-the-end slot: counter 29 in U (n = 28) and counter 28 in L (n = 27). In L, counter n+1 pairs with the header pointer slot.

## Block header

Each block's header is its own small allocation, here at address 500, and the header pointer slot in each diagram points to it. Keeping headers apart from their blocks means walks along the block list (advance, distance, splice, clear) touch compact memory. A trial version that embedded each header in its block's leftover space halved allocation calls but made those walks about twice as slow. These are its values for the two diagrams above.

| Field | U | L | Meaning |
| --- | --- | --- | --- |
| n | 28 | 27 | number of the just-past-the-end slot; real slots are 0 to n-1 |
| capacity | 26 | 25 | slots that can hold elements: n minus the markers |
| size | 21 | 20 | elements alive now |
| last | 25 | 24 | first slot never used |
| free\_head | 16 | 17 | first slot of the first free gap |
| runs | 1 | 1 | free gaps in the list |
| next\_dead | 28 | 27 | next marker slot that appending will reach (n means none) |
| sealed\_from | 28 | 27 | splice bookkeeping (n means nothing sealed) |
| base | 1000 | 1300 | BASE |
| slots | 1020 | 1010 | address of slot 0 |
| skip | 996 | 1358 | address of counter -1 (START) |
| m0 | 1000 | 1000 | first marker boundary |
| org | 20 | 10 | distance from m0 to slot 0 |
| prev, next |  |  | neighbouring blocks in iteration order |
| prev\_erased, next\_erased |  |  | neighbouring blocks that have free gaps |
| number |  |  | the block's place in the list; a copy sits beside the header pointer, so comparing iterators in different blocks needs no header read |
| raw, raw\_units |  |  | the allocation to hand back when the block is freed |

The values check against the diagrams:

- **size**: in U, slots 0 to 24 are in use; taking away the markers (8, 18) and the erased slots (16, 17) leaves 21. L works the same way over slots 0 to 23.
- **free\_head**: slot 16 (U) or 17 (L) holds the free-gap links. They read (none, none), because it is the only listed gap.
- **runs**: only the erased gap counts. A gap that is just one marker is never listed, since there is nothing in it to reuse.
- **next\_dead**: no marker boundary lies inside the rest of either block, so appending can run to the end without stopping to write a marker.

Iteration reads the header only when it crosses into another block. Insert and erase reach it through the header pointer; get\_iterator never needs it.

## Reading the diagrams

Three operations explain the whole layout: stepping forward, stopping at the block's ends, and turning a pointer into an iterator.

**Stepping forward with ++.** Read the next counter. If it is 0, the next slot holds an element; otherwise jump that many slots.

- In U, from slot 15: counter 16 is 3, so jump three slots to slot 19. That skips two erased slots and a marker in one step.
- In L, from slot 16: counter 17 is 3, so the same jump lands on slot 20.

**The ends of a block.** From the last element in use, the next counter is the start of the end gap, so one hop lands on END and the iterator moves to the next block. Stepping back from slot 0 reads START and stops. Neither needs the header.

**Turning a pointer into an iterator.** Take the element at 1150:

1. Round its address down to a multiple of 100: 1100. That slot holds a marker.
2. Read the marker. In U it says BASE is 100 back, at 1000; in L it says BASE is 200 ahead, at 1300.
3. Work out the slot number: slot 13 in U, slot 14 in L.
4. Fold through BASE to its counter: counter 13 at 968 in U, counter 14 at 1328 in L.

That is one memory read, however large the hive is.

**The iterator itself** is those two pointers: the slot and its counter, 16 bytes in all. Because both sit a known distance either side of BASE, the iterator can recover BASE, and so the header pointer, from the pair alone.

## Worked example: layout U in real memory

This block was dumped from the real code: hive\<long, hive\_layout::skipfield> with markers every 32 bytes (set through hive\_marker\_spacing so the example stays small), 10 elements inserted (values 100 to 109), then the fourth and fifth (103, 104) erased. Slots are 8 bytes and counters 2 bytes; addresses are decimal, with BASE at 1024.

In the real code, slots -2 and -1 are 16 bytes holding the BASE marker, the block number and the header pointer. Every other marker is 4 bytes, so the other 4 bytes of its slot hold ????.

```text
 address
       ┌──────────────────────────────────────┐
   944 │ ????  spare allocator memory (40 B)  │
       ├──────────────────────────────────────┤
   984 │ counter 17   END                     │
   986 │ counter 16   ????                    │
   988 │ counter 15   ????                    │
   990 │ counter 14   ????                    │
   992 │ counter 13   4  gap start            │
   994 │ counter 12   0                       │
   996 │ counter 11   0                       │
   998 │ counter 10   1  gap of one           │
  1000 │ counter  9   0  ◄ looked up          │
  1002 │ counter  8   0                       │
  1004 │ counter  7   0  ◄ after ++           │
  1006 │ counter  6   3  gap end              │
  1008 │ counter  5   ????                    │
  1010 │ counter  4   3  gap start            │
  1012 │ counter  3   0  ◄ current            │
  1014 │ counter  2   1  gap of one           │
  1016 │ counter  1   0                       │
  1018 │ counter  0   0                       │
  1020 │ counter -1   START                   │
  1022 │ counter -2   ????                    │
 ══════╪══ 1024: BASE ════════════════════════╪══
  1024 │ slot -2      marker + block number   │
  1032 │ slot -1      header pointer          │
  1040 │ slot  0      100                     │
  1048 │ slot  1      101                     │
 ══════╪══ 1056 ══════════════════════════════╪══
  1056 │ slot  2      marker: BASE 32 back    │
  1064 │ slot  3      102  ◄ current          │
  1072 │ slot  4      erased: free-gap links  │
  1080 │ slot  5      erased: ????            │
 ══════╪══ 1088 ══════════════════════════════╪══
  1088 │ slot  6      marker: BASE 64 back    │
  1096 │ slot  7      105  ◄ after ++         │
  1104 │ slot  8      106                     │
  1112 │ slot  9      107  ◄ looked up        │
 ══════╪══ 1120 ══════════════════════════════╪══
  1120 │ slot 10      marker: BASE 96 back    │
  1128 │ slot 11      108                     │
  1136 │ slot 12      109  (last in use)      │
  1144 │ slot 13      not used yet: ????      │
 ══════╪══ 1152 ══════════════════════════════╪══
  1152 │ slot 14      marker, not written yet │
  1160 │ slot 15      not used yet: ????      │
  1168 │ slot 16      just past the end       │
       │              (no memory)             │
       ├──────────────────────────────────────┤
       │ ????  spare allocator memory (48 B)  │
  1216 └──────────────────────────────────────┘
```

| Header field | Value | Why |
| --- | --- | --- |
| n | 16 | slots 0 to 15, plus just-past-the-end slot 16 |
| capacity | 12 | 16 slots minus 4 markers (2, 6, 10, 14) |
| size | 8 | elements 100, 101, 102, 105 to 109 |
| last | 13 | slot 12 is the last ever used |
| free\_head | 4 | the gap of slots 4 to 6 starts with erased slot 4 |
| runs | 1 | one listed gap |
| next\_dead | 14 | appending will reach marker slot 14 and write it then |
| base, slots, skip | 1024, 1040, 1020 | BASE, slot 0, counter -1 |
| m0, org | 1024, 16 | first boundary; slot 0 is 16 bytes above it |
| raw | 944 | start of the allocation |

**Looking up element 107 from its pointer (1112).** Round down to a multiple of 32: 1088, the marker in slot 6. It says BASE is 64 back, at 1024. The element is slot (1112 - 1040) / 8 = 9, so its counter is counter 9, at 1000.

**++ from 102 (slot 3).** Counter 4 is 3, so jump three slots to slot 7, whose counter is 0: element 105. One hop crosses the two erased slots and the marker in slot 6.

**++ from 109 (slot 12).** Counter 13 is 4, so the hop lands on counter 17, END: move to the next block. **-- from 100 (slot 0)** reads START and stops.

Two details show up only in real memory. Counter 5 inside the gap still holds the 0 it had while 104 was alive, and slot 5 still holds 104's bytes; neither is ever read. Slot 14's marker isn't written yet, because no append has reached it, and no element can need it until one does.

## Worked example: layout L in real memory

The same steps, with layout L forced: 10 elements inserted, 103 and 104 erased. The block's first boundary is at 1024 and BASE lands at 1168. Both blocks hold 12 elements, but this one needs only 15 slots, because only three marker boundaries fall among them.

```text
 address
       ┌──────────────────────────────────────┐
  1008 │ ????  spare allocator memory (16 B)  │
 ══════╪══ 1024 ══════════════════════════════╪══
  1024 │ slot -1      marker: BASE 144 ahead  │
  1032 │ slot  0      100                     │
  1040 │ slot  1      101                     │
  1048 │ slot  2      102  ◄ current          │
 ══════╪══ 1056 ══════════════════════════════╪══
  1056 │ slot  3      marker: BASE 112 ahead  │
  1064 │ slot  4      erased: free-gap links  │
  1072 │ slot  5      erased: ????            │
  1080 │ slot  6      105  ◄ after ++         │
 ══════╪══ 1088 ══════════════════════════════╪══
  1088 │ slot  7      marker: BASE 80 ahead   │
  1096 │ slot  8      106                     │
  1104 │ slot  9      107  ◄ looked up        │
  1112 │ slot 10      108                     │
 ══════╪══ 1120 ══════════════════════════════╪══
  1120 │ slot 11      marker: BASE 48 ahead   │
  1128 │ slot 12      109  (last in use)      │
  1136 │ slot 13      not used yet: ????      │
  1144 │ slot 14      not used yet: ????      │
 ══════╪══ 1152 (no marker needed) ════════════╪══
  1152 │ slot 15      past end: block number  │
  1160 │ slot 16      header pointer          │
 ══════╪══ 1168: BASE ════════════════════════╪══
  1168 │ counter 16   END                     │
  1170 │ counter 15   ????                    │
  1172 │ counter 14   ????                    │
  1174 │ counter 13   3  gap start            │
  1176 │ counter 12   0                       │
  1178 │ counter 11   1  gap of one           │
  1180 │ counter 10   0                       │
  1182 │ counter  9   0  ◄ looked up          │
  1184 │ counter  8   0                       │
  1186 │ counter  7   1  gap of one           │
  1188 │ counter  6   0  ◄ after ++           │
  1190 │ counter  5   3  gap end              │
  1192 │ counter  4   ????                    │
  1194 │ counter  3   3  gap start            │
  1196 │ counter  2   0  ◄ current            │
  1198 │ counter  1   0                       │
  1200 │ counter  0   0                       │
  1202 │ counter -1   START                   │
       ├──────────────────────────────────────┤
       │ ????  spare allocator memory         │
  1280 └──────────────────────────────────────┘
```

| Header field | Value | Why |
| --- | --- | --- |
| n | 15 | slots 0 to 14, plus just-past-the-end slot 15 |
| capacity | 12 | 15 slots minus 3 markers (3, 7, 11) |
| size | 8 | elements 100, 101, 102, 105 to 109 |
| last | 13 | slot 12 is the last ever used |
| free\_head | 4 | the gap of slots 3 to 5 starts with a marker, so its first erased slot, 4, holds the links |
| runs | 1 | one listed gap |
| next\_dead | 15 | no marker boundary left inside the block (n means none) |
| base, slots, skip | 1168, 1032, 1202 | BASE, slot 0, counter -1 |
| m0, org | 1024, 8 | first boundary; slot 0 is 8 bytes above it |
| raw | 1008 | start of the allocation |

**Looking up element 107 from its pointer (1104).** Round down to a multiple of 32: 1088, the marker in slot 7. It says BASE is 80 ahead, at 1168. The element is slot (1104 - 1032) / 8 = 9, so its counter is counter 9, at 1182.

**++ from 102 (slot 2).** Counter 3 is 3, so jump three slots to slot 6: element 105. This gap starts with a marker and continues through the two erased slots.

**++ from 109 (slot 12).** Counter 13 is 3, so the hop lands on counter 16, END. In L that is the counter touching BASE.

The boundary at 1152 falls on the just-past-the-end slot. It needs no marker, because no element can ever sit at or past it. That slot also holds the block number, at 1156.

---

Copyright © 2026–2027 Matthew Jones
