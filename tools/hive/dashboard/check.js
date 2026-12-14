// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
const fs = require('fs');
// Usage: node check.js [results.csv], run from the folder holding the generated index.html.
function parse(text) {
  const lines = text.trim().split('\n'); const rows = [];
  const split = (l) => { const out = []; let cur = '', q = false; for (const c of l) { if (c === '"') q = !q; else if (c === ',' && !q) { out.push(cur); cur = ''; } else cur += c; } out.push(cur); return out; };
  const head = split(lines[0]);
  for (const l of lines.slice(1)) { const v = split(l); const o = {}; head.forEach((h, i) => o[h] = v[i]); rows.push(o); }
  return rows;
}
const results = parse(fs.readFileSync(process.argv[2] || '../../../benchmarks/hive/results.csv', 'utf8'));
const html = fs.readFileSync('index.html', 'utf8');
const calcs = {};
new Function('dash', html.slice(html.indexOf('dash.calc('), html.indexOf('// Series colors')))({ calc: (id, s) => { calcs[id] = s; } });
const wide = calcs.wide.fn(results);
console.log('rows', wide.length, 'all four:', wide.every(r => ['baseline','o1h','bits','plf'].every(k => Number.isFinite(r[k]))));
console.log(JSON.stringify(calcs.headline.fn(wide)[0]));
// every card key exists
const keys = [...html.matchAll(/data-where="key=([^"]+)"/g)].map(m => decodeURIComponent(m[1]));
console.log('card keys missing:', [...new Set(keys)].filter(k => !wide.find(r => r.key === k)));
const groups = [...html.matchAll(/data-group="([^"]+)" data-element="([^"]+)"/g)].map(m => m[1] + '|' + m[2]);
console.log('empty tables:', groups.filter(g => !wide.some(r => r.group + '|' + r.element === g)));
