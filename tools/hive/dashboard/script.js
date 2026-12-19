// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
  dash.calc('wide', {
    inputs: ['results'],
    title: 'Results by measurement',
    description: 'One row per measurement with the four implementations side by side, rounded for display.',
    fn: (results) => {
      const round = (v) => { const a = Math.abs(v); return +v.toFixed(a >= 100 ? 0 : a >= 10 ? 1 : 2); };
      const field = { 'hive_simple': 'baseline', 'hive_skipfield': 'o1h', 'hive_bitmap': 'bits', 'plf::hive': 'plf' };
      const byKey = new Map();
      for (const r of results) {
        const key = r.group + ' | ' + r.element + ' | ' + r.metric;
        if (!byKey.has(key)) byKey.set(key, { key, group: r.group, element: r.element, metric: r.metric, unit: r.unit });
        byKey.get(key)[field[r.variant]] = round(Number(r.value));
      }
      return [...byKey.values()];
    },
  });

  dash.calc('headline', {
    inputs: ['wide'],
    title: 'Summary comparisons',
    description: 'The figures quoted in the summary sentence: values from the results, and one ratio of two of them.',
    fn: (wide) => {
      const find = (group, element, metric) => wide.find((r) => r.group === group && r.element === element && r.metric === metric);
      const dense = find('operations (1M elements)', '8B', 'iterate: dense');
      const scattered = find('operations (1M elements)', '8B', 'iterate: 50% occupancy (scattered)');
      const refill = find('operations (1M elements)', '8B', 'insert into erased slots');
      const pool = find('workloads', '32B', 'handle pool: 1M objects, erase by pointer + insert');
      const mem = find('memory (mean of 40 heap states)', '8B', 'overhead at 1000000 elements');
      if (!dense || !scattered || !refill || !pool || !mem) return [];
      return [{
        bits_mem: +mem.bits.toFixed(1),
        fast_mem: Math.round(mem.o1h),
        plf_mem: Math.round(mem.plf),
        refill_speedup: +(refill.o1h / refill.bits).toFixed(1),
        bits_pool: Math.round(pool.bits),
        fast_pool: Math.round(pool.o1h),
        bits_scat: +scattered.bits.toFixed(1),
        ref_scat: +scattered.baseline.toFixed(1),
        fast_dense: +dense.o1h.toFixed(2),
        bits_dense: +dense.bits.toFixed(2),
      }];
    },
  });

  // Series colors, in a fixed order: reference, hive_skipfield, plf::hive, then hive_bitmap (added later).
  window.hbColor = { baseline: dash.colors[0], o1h: dash.colors[1], plf: dash.colors[2], bits: dash.colors[3] };
  window.hbKeys = ['baseline', 'o1h', 'bits', 'plf'];
  window.hbNames = { baseline: 'hive_simple', o1h: 'hive_skipfield', bits: 'hive_bitmap', plf: 'plf::hive' };
  window.hbFmt = (v) => { if (!Number.isFinite(v)) return '—'; const a = Math.abs(v); return v.toFixed(a >= 100 ? 0 : a >= 10 ? 1 : 2); };
  window.hbDecode = (s) => decodeURIComponent(s);

  dash.onData(() => {
    document.querySelectorAll('.hb-swatch').forEach((el) => { el.style.backgroundColor = window.hbColor[el.dataset.variant] || ''; });
  });

  // Numbers in the summary sentence.
  dash.draw('hl', (el) => {
    const h = dash.data('headline');
    el.classList.remove('dash-skeleton');
    el.textContent = h.status === 'ok' && h.data && h.data[0] ? String(h.data[0][el.dataset.field]) : '—';
  });

  // Card values: the row is named by the element's data-where.
  dash.draw('cardval', (el) => {
    const w = dash.data('wide');
    if (w.status === 'loading') { el.textContent = '—'; return; }
    el.classList.remove('dash-skeleton');
    const key = window.hbDecode((el.dataset.where || '').replace(/^key=/, ''));
    const row = w.status === 'ok' ? (w.data || []).find((r) => r.key === key) : null;
    el.textContent = row ? window.hbFmt(row[el.dataset.field]) : (w.status === 'error' ? 'failed' : '—');
  });

  // Result tables, one per group and element size; the lowest value in each row is highlighted.
  dash.draw('rows', (tbody) => {
    const w = dash.data('wide');
    tbody.replaceChildren();
    if (w.status !== 'ok') {
      const tr = tbody.insertRow(); const td = tr.insertCell(); td.colSpan = 6;
      td.textContent = w.status === 'error' ? 'The results could not be loaded.' : '—';
      return;
    }
    const rows = (w.data || []).filter((r) => r.group === tbody.dataset.group && r.element === tbody.dataset.element);
    for (const r of rows) {
      const tr = tbody.insertRow();
      tr.dataset.key = encodeURIComponent(r.key);
      const cell = (text, cls) => { const td = tr.insertCell(); td.textContent = text; if (cls) td.className = cls; return td; };
      cell(r.metric); cell(r.unit);
      const best = d3.min(window.hbKeys, (k) => r[k]);
      for (const k of window.hbKeys) cell(window.hbFmt(r[k]), 'num' + (r[k] === best ? ' hb-best' : ''));
    }
  });

  // Lookup time against hive size, log-log, one line per implementation.
  dash.draw('lookupchart', (el) => {
    const w = dash.data('wide');
    el.replaceChildren();
    if (w.status !== 'ok') { el.textContent = w.status === 'error' ? 'The results could not be loaded.' : '—'; return; }
    const rows = (w.data || []).filter((r) => r.group === 'get_iterator scaling')
      .map((r) => ({ r, n: Number((r.metric.match(/(\d+) elements/) || [])[1]) }))
      .filter((d) => d.n > 0).sort((a, b) => a.n - b.n);
    if (!rows.length) { el.textContent = '—'; return; }
    const keys = window.hbKeys, names = window.hbNames;
    const width = Math.max(260, el.clientWidth), height = 260;
    const m = { top: 12, right: 64, bottom: 28, left: 48 };
    const sizeFmt = (n) => n >= 1e6 ? n / 1e6 + 'M' : n / 1e3 + 'k';
    const all = rows.flatMap((d) => keys.map((k) => d.r[k])).filter(Number.isFinite);
    const x = d3.scaleLog().domain(d3.extent(rows, (d) => d.n)).range([m.left, width - m.right]);
    const y = d3.scaleLog().domain([d3.min(all) / 1.5, d3.max(all) * 1.5]).range([height - m.bottom, m.top]);
    const svg = d3.select(el).append('svg').attr('viewBox', `0 0 ${width} ${height}`).attr('height', height)
      .attr('role', 'img').attr('aria-label', 'Nanoseconds per get_iterator lookup against hive size, by implementation, both axes logarithmic');
    svg.append('g').attr('transform', `translate(0,${height - m.bottom})`)
      .call(d3.axisBottom(x).tickValues(rows.map((d) => d.n)).tickFormat(sizeFmt).tickSizeOuter(0))
      .call((g) => g.selectAll('line,path').style('stroke', 'var(--cds-chart-axis)'));
    svg.append('g').attr('transform', `translate(${m.left},0)`)
      .call(d3.axisLeft(y).ticks(4, '~s').tickSizeOuter(0))
      .call((g) => g.selectAll('line,path').style('stroke', 'var(--cds-chart-axis)'));
    svg.append('text').attr('x', m.left).attr('y', m.top - 2).attr('dy', '-0.2em').text('ns per lookup');
    const tip = d3.select(el).append('div').attr('class', 'hb-tip').style('display', 'none');
    for (const k of keys) {
      const pts = rows.map((d) => ({ n: d.n, v: d.r[k] })).filter((p) => Number.isFinite(p.v));
      if (!pts.length) continue;
      svg.append('path').datum(pts).attr('fill', 'none').style('stroke', window.hbColor[k]).attr('stroke-width', 2)
        .attr('d', d3.line().x((p) => x(p.n)).y((p) => y(p.v)));
      svg.append('g').selectAll('circle').data(pts).join('circle')
        .attr('cx', (p) => x(p.n)).attr('cy', (p) => y(p.v)).attr('r', 4).style('fill', window.hbColor[k])
        .on('pointerenter pointermove', (ev, p) => {
          const [px, py] = d3.pointer(ev, el);
          tip.style('display', null).text(`${names[k]}: ${window.hbFmt(p.v)} ns at ${sizeFmt(p.n)} elements`);
          const tw = tip.node().offsetWidth;
          tip.style('left', Math.min(Math.max(0, px + 12), el.clientWidth - tw) + 'px').style('top', (py - 34) + 'px');
        })
        .on('pointerleave', () => tip.style('display', 'none'));
    }
    // End labels for the slowest and fastest lines only: the two marker-based lines finish close together.
    const end = rows[rows.length - 1];
    const vals = keys.map((k) => ({ k, v: end.r[k] })).filter((d) => Number.isFinite(d.v)).sort((a, b) => a.v - b.v);
    for (const d of [vals[0], vals[vals.length - 1]]) {
      svg.append('text').attr('class', 'hb-vlabel').attr('x', x(end.n) + 8).attr('y', y(d.v)).attr('dy', '0.35em')
        .text(window.hbFmt(d.v));
    }
  });

  // Grouped horizontal bars: iteration time per occupancy pattern, all four implementations.
  dash.draw('iterchart', (el) => {
    const w = dash.data('wide');
    el.replaceChildren();
    if (w.status !== 'ok') { el.textContent = w.status === 'error' ? 'The results could not be loaded.' : '—'; return; }
    const label = (m) => m.replace('iterate: ', '').replace(' occupancy (scattered)', ' occupancy, scattered').replace(' occupancy (clustered runs of 32)', ' occupancy, clustered');
    const rows = (w.data || []).filter((r) => r.group === 'operations (1M elements)' && r.element === el.dataset.element && r.metric.startsWith('iterate'));
    if (!rows.length) { el.textContent = '—'; return; }
    const keys = window.hbKeys, names = window.hbNames;
    const width = Math.max(260, el.clientWidth);
    const band = keys.length * 16 + 14;
    const height = rows.length * band + 24;
    const svg = d3.select(el).append('svg').attr('viewBox', `0 0 ${width} ${height}`).attr('height', height)
      .attr('role', 'img').attr('aria-label', 'Nanoseconds per live element for each occupancy pattern, by implementation, ' + el.dataset.element + ' elements');
    // left margin from the widest label as drawn
    const probe = svg.append('g');
    rows.forEach((r) => probe.append('text').text(label(r.metric)));
    const left = Math.ceil(d3.max(probe.selectAll('text').nodes(), (n) => n.getComputedTextLength()) || 80) + 12;
    probe.remove();
    const max = d3.max(rows, (r) => d3.max(keys, (k) => r[k]));
    const right = 44;
    const x = d3.scaleLinear().domain([0, max * 1.05]).range([left, width - right]);
    const y = d3.scaleBand().domain(rows.map((r) => r.metric)).range([0, height - 24]).paddingInner(0.25);
    const inner = d3.scaleBand().domain(keys).range([0, y.bandwidth()]).padding(0.12);
    svg.append('g').attr('transform', `translate(0,${height - 22})`).call(d3.axisBottom(x).ticks(Math.max(2, Math.floor((width - left) / 80))).tickSizeOuter(0))
      .call((g) => { g.selectAll('line,path').style('stroke', 'var(--cds-chart-axis)'); });
    svg.append('g').selectAll('text').data(rows).join('text')
      .attr('x', left - 8).attr('y', (r) => y(r.metric) + y.bandwidth() / 2).attr('dy', '0.35em').attr('text-anchor', 'end')
      .text((r) => label(r.metric));
    const tip = d3.select(el).append('div').attr('class', 'hb-tip').style('display', 'none');
    const g = svg.append('g').selectAll('g').data(rows).join('g').attr('transform', (r) => `translate(0,${y(r.metric)})`);
    const cells = (r) => keys.map((k) => ({ r, k, v: r[k] })).filter((d) => Number.isFinite(d.v));
    g.selectAll('rect').data(cells).join('rect')
      .attr('x', left).attr('y', (d) => inner(d.k)).attr('height', inner.bandwidth())
      .attr('width', (d) => Math.max(1, x(d.v) - left)).style('fill', (d) => window.hbColor[d.k])
      .on('pointerenter pointermove', (ev, d) => {
        const [px, py] = d3.pointer(ev, el);
        tip.style('display', null).text(`${names[d.k]}: ${window.hbFmt(d.v)} ns per element (${label(d.r.metric)})`);
        const tw = tip.node().offsetWidth;
        tip.style('left', Math.min(Math.max(0, px + 12), el.clientWidth - tw) + 'px').style('top', (py - 34) + 'px');
      })
      .on('pointerleave', () => tip.style('display', 'none'));
    g.selectAll('text.hb-vlabel').data(cells).join('text').attr('class', 'hb-vlabel')
      .attr('x', (d) => x(d.v) + 4).attr('y', (d) => inner(d.k) + inner.bandwidth() / 2).attr('dy', '0.35em')
      .text((d) => window.hbFmt(d.v));
  });
