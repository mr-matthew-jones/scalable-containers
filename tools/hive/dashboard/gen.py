# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
# Copyright (c) 2026 Matthew Jones
V = [("baseline", "hive_simple"), ("o1h", "hive_skipfield"), ("bits", "hive_bitmap"), ("plf", "plf::hive")]

def card(cid, title, sub, key, unit):
    rows = "\n".join(
        f'        <div class="hb-cardrow"><span class="hb-vname"><span class="hb-swatch" data-variant="{f}"></span>{n}</span>'
        f'<span class="hb-cardval dash-skeleton" data-draw="cardval" data-source="wide" data-field="{f}" data-where="key={key}">—</span></div>'
        for f, n in V)
    return f'''      <section class="hb-card" id="{cid}">
        <h3 class="hb-cardtitle">{title}</h3>
        <p class="hb-cardsub">{sub}</p>
{rows}
        <p class="hb-cardunit">{unit}</p>
      </section>'''

def legend(lid):
    spans = "\n".join(f'      <span><span class="hb-swatch" data-variant="{f}"></span>{n}</span>' for f, n in V)
    return f'    <div class="hb-legend" id="{lid}">\n{spans}\n    </div>'

def table(group, element, indent="        "):
    ths = "".join(f'\n{indent}  <th data-field="{f}" class="num">{n}</th>' for f, n in V)
    return f'''{indent}<table class="hb-table" data-source="wide" data-row-key="key">
{indent}  <thead><tr>
{indent}  <th data-field="metric">Measurement</th>
{indent}  <th data-field="unit">Unit</th>{ths}
{indent}  </tr></thead>
{indent}  <tbody data-draw="rows" data-group="{group}" data-element="{element}"></tbody>
{indent}</table>'''

def tsec(sid, h2, note, group, element):
    return f'''    <section class="hb-section" id="{sid}">
      <h2 class="hb-h2">{h2}</h2>
      <p class="hb-note">{note}</p>
      <div class="hb-tablewrap">
{table(group, element)}
      </div>
    </section>'''

def hl(field):
    return f'<b data-draw="hl" data-source="headline" data-field="{field}" data-row="0">—</b>'

css = open('style.css').read()
script = open('script.js').read()

cards = "\n".join([
    card("card-lookup", "Pointer to iterator", "get_iterator then ++, 10M 8-byte elements", "get_iterator scaling | 8B | get_iterator then ++, 10000000 elements", "ns per lookup; lower is better"),
    card("card-lookup-100m", "Pointer to iterator, 100M", "get_iterator then ++, 100M 8-byte elements", "get_iterator scaling | 8B | get_iterator then ++, 100000000 elements", "ns per lookup; lower is better"),
    card("card-lookup-sparse", "Pointer to iterator, sparse hive", "10M slots, 10% still occupied", "get_iterator occupancy | 8B | get_iterator then ++, 10M slots, 10%25 occupied", "ns per lookup; lower is better"),
    card("card-dense", "Dense iteration", "8-byte elements, 1M, no erasures", "operations (1M elements) | 8B | iterate: dense", "ns per element; lower is better"),
    card("card-scattered", "Iteration, half erased at random", "8-byte elements, 1M, 50% occupancy", "operations (1M elements) | 8B | iterate: 50%25 occupancy (scattered)", "ns per element; lower is better"),
    card("card-refill", "Insert into erased slots", "8-byte elements, refilling the 50% just erased", "operations (1M elements) | 8B | insert into erased slots", "ns per element; lower is better"),
    card("card-pool", "Erase through a held pointer", "pool of 1M objects: get_iterator, erase, insert", "workloads | 32B | handle pool: 1M objects, erase by pointer + insert", "ns per operation; lower is better"),
    card("card-memory-large", "Memory for a large hive", "1M 8-byte elements, mean of 40 heap states", "memory (mean of 40 heap states) | 8B | overhead at 1000000 elements", "% over the elements' own size; lower is better"),
    card("card-memory", "Memory for a small hive", "100 8-byte elements, mean of 40 heap states", "memory (mean of 40 heap states) | 8B | overhead at 100 elements", "% over the elements' own size; lower is better"),
])

lede = (f'hive_bitmap keeps hive_skipfield\'s markers for get_iterator but tracks free and live slots with bitmaps instead of a skipfield. '
        f'That cuts memory overhead for a million 8-byte elements to {hl("bits_mem")}%, against {hl("fast_mem")}% for hive_skipfield and {hl("plf_mem")}% for plf::hive, '
        f'and refills erased slots {hl("refill_speedup")}× faster than hive_skipfield, so it leads the workloads that erase and insert constantly: '
        f'{hl("bits_pool")} ns per operation in a 1M-object pool, against {hl("fast_pool")} for hive_skipfield. '
        f'Its weak spot is iteration through scattered holes: with half the elements erased at random it takes {hl("bits_scat")} ns per element, against {hl("ref_scat")} for the reference. '
        f'hive_skipfield still iterates a dense hive fastest ({hl("fast_dense")} ns per element, against {hl("bits_dense")} for hive_bitmap), '
        f'and plf::hive builds small hives fastest and uses the least memory for small hives of 8-byte elements.')

html = f'''<meta name="dash-one-writer">
<meta name="dash-form" content="freeform">
<style>
{css}</style>

<div class="hb">
  <h1 class="hb-title" id="title">hive benchmarks: reference, hive_skipfield, hive_bitmap and plf::hive</h1>
  <p class="hb-lede" id="summary">{lede}</p>

  <div class="hb-cards" id="cards">
{cards}
  </div>

  <section class="hb-section" id="lookup">
    <h2 class="hb-h2">Pointer to iterator: get_iterator as the hive grows</h2>
    <p class="hb-note">Time to turn a random element's pointer into an iterator and step to its neighbour, for hives of 10k to 100M 8-byte elements. Both axes are logarithmic. The reference and plf::hive search their blocks one by one, so their time grows with the hive (plf::hive uses blocks of at most 255 elements for small types, so it has many more blocks to search). hive_skipfield and hive_bitmap compute the answer from the address through their markers, so their time rises only once the hive no longer fits in cache.</p>
{legend("lookup-legend")}
    <div class="hb-chart" id="lookup-chart" data-draw="lookupchart" data-source="wide"></div>
    <div class="hb-tablewrap" id="lookup-table">
{table("get_iterator scaling", "8B", "      ")}
    </div>
  </section>

  <section class="hb-section" id="lookup-occupancy">
    <h2 class="hb-h2">Pointer to iterator in dense and sparse hives</h2>
    <p class="hb-note">The same lookup in a hive of 10M insertions after erasing at random positions, leaving 100%, 50% or 10% of the slots occupied. The blocks stay the same, so the reference and plf::hive search just as many blocks. For hive_skipfield and hive_bitmap the lookup itself does not change; the step to the neighbour costs more in a sparse hive, because the next live element is further away in memory.</p>
    <div class="hb-tablewrap" id="lookup-occupancy-table">
{table("get_iterator occupancy", "8B", "      ")}
    </div>
  </section>

  <section class="hb-section" id="iteration">
    <h2 class="hb-h2">Iteration time by occupancy</h2>
    <p class="hb-note">Time per live element to visit a 1M-element hive after erasing a share of its elements, scattered at random or in runs of 32. Lower is better. hive_bitmap steps through a block by testing whether the next slot's bit is set; where holes are scattered at random that test is hard for the processor to predict, which is what makes it slow there. A skipfield jumps over each hole without such a guess.</p>
{legend("legend")}
    <h3 class="hb-note" id="iter8-label">8-byte elements</h3>
    <div class="hb-chart" id="iter8" data-draw="iterchart" data-element="8B" data-source="wide"></div>
    <h3 class="hb-note" id="iter64-label">64-byte elements</h3>
    <div class="hb-chart" id="iter64" data-draw="iterchart" data-element="64B" data-source="wide"></div>
  </section>

{tsec("tbl-ops8", "Operations, 8-byte elements", "Each operation on a hive of 1M elements. The best value in each row is highlighted.", "operations (1M elements)", "8B")}
{tsec("tbl-ops64", "Operations, 64-byte elements", "Each operation on a hive of 1M elements.", "operations (1M elements)", "64B")}
{tsec("tbl-work", "Workloads, 32-byte objects", "Entity simulations update every object each frame, then remove a share of them through pointers the program holds and add replacements. The pool removes and replaces objects through held pointers, with no iteration.", "workloads", "32B")}
{tsec("tbl-order", "Sorting iterators", "Sorting 1M iterators taken in shuffled order, with blocks capped at 64, 512 or 8192 elements. hive_skipfield finds each iterator's block from its two pointers; the other three store a block pointer in the iterator. plf::hive caps blocks of 8-byte elements at 255 elements and hive_bitmap at 4,032, so their largest row uses those caps.", "iterator ordering", "8B")}
{tsec("tbl-small", "Building small hives", "Building and destroying a hive of 100 to 10,000 8-byte elements over and over, so block allocation dominates.", "building small hives", "8B")}
{tsec("tbl-large", "Building large hives", "Building and destroying a hive of 1M to 100M 8-byte elements, inserted one at a time without reserve(): the insert path, and memory once the hive outgrows the cache.", "building large hives", "8B")}
{tsec("tbl-mem8", "Memory overhead, 8-byte elements", "Bytes allocated beyond the elements' own size, as a percentage of it. Mean over 40 runs, each with the heap perturbed differently, because block placement depends on the addresses the allocator returns.", "memory (mean of 40 heap states)", "8B")}
{tsec("tbl-mem64", "Memory overhead, 64-byte elements", "As above, for 64-byte elements.", "memory (mean of 40 heap states)", "64B")}

{tsec("tbl-alloc8", "Allocation calls, 8-byte elements", "Calls to the allocator while building the hive, mean of 40 heap states. hive_skipfield and hive_bitmap make one call per block for storage plus one for the block's header, and retry when a first, unpadded request lands badly. hive_bitmap' blocks hold at most 4,096 slots, half of hive_skipfield's 8,192, so large hives need about twice the calls. plf::hive caps blocks of small types at 255 elements, so it makes many more calls for large hives of 8-byte elements.", "allocation calls (mean of 40 heap states)", "8B")}
{tsec("tbl-alloc64", "Allocation calls, 64-byte elements", "As above, for 64-byte elements.", "allocation calls (mean of 40 heap states)", "64B")}

  <details class="hb-details" id="method">
    <summary>How these were measured</summary>
    <ul>
      <li>One run of bench.cpp on 10 Dec 2026 (built with -DWITH_PLF), compiled with GCC 13.3 at -O2, on a shared virtual machine with 2 vCPUs (Intel Xeon, 2.1 GHz). Expect differences of up to 10&ndash;30% between runs on this machine, so treat small gaps as noise.</li>
      <li>Operations: best of 5 runs, with the four implementations interleaved in each run. Workloads, pointer to iterator, sorting: best of 3. Small hives: best of 5. Memory and allocation calls: mean of 40 runs with the heap perturbed differently each time.</li>
      <li>Pointer to iterator: 200,000 element pointers per run (20,000 at 10M elements and 2,000 at 100M), spread evenly over the live elements and looked up in random order.</li>
      <li>In the tables, the lowest value in each row is highlighted; every measurement is better when lower.</li>
      <li>hive_simple is the simple implementation: linear-time get_iterator, iterators holding a block pointer, block headers allocated separately. hive_skipfield adds O(1) get_iterator through markers, 16-byte {{element, skip-entry}} iterators, two mirrored block layouts chosen per allocation, a fixed end-of-block run with a sparse-iteration hint, block numbers kept beside each block's header pointer, and the 7/8 rule for accepting an unpadded first allocation.</li>
      <li>hive_bitmap keeps hive_skipfield's markers (each holding the block's header pointer) and the 7/8 rule, but replaces the skipfield with two bitmaps per block, one of live slots and one of free slots, each with a 64-bit summary word, so blocks hold at most 4,096 slots. Its iterator is {{element, block}}; an insert takes the lowest free slot with two bit scans.</li>
      <li>plf::hive is plf_hive.h by Matthew Bentley, main branch as downloaded on 9 Dec 2026, used unmodified. It chooses its own block sizes: for elements of 10 bytes or less its skipfield is 1 byte per slot and blocks hold at most 255 elements, which keeps its memory overhead low but means many more blocks in large hives.</li>
      <li>Measured on one machine and compiler only.</li>
    </ul>
  </details>
</div>

<script>
{script}</script>
'''
open('index.html', 'w').write(html)
print(len(html))
