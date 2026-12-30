/* A read-only tree (P5): the Replay and Compare views draw a past state with it. Nodes {mac: {mac, status, parent,
   hop, rssi, label, placeholder, is_root, mark}}; mark = a diff class (add / gone / parent / hop / rssi / status). */
import { esc, has, band, trunc } from './core.js';
import { t } from './i18n.js';
import { stText } from './history.js';

export function nodesFromState(state, labels, roots) {
  const out = {};
  const rootSet = new Set(roots || []);
  for (const [mac, v] of Object.entries(state || {})) {
    out[mac] = { mac, status: v[0], parent: v[1], hop: v[2], rssi: v[3], label: (labels && labels[mac]) || mac.slice(-8), placeholder: false };
  }
  for (const n of Object.values(out)) {
    const p = n.parent;
    if (p && !out[p]) {
      const isRoot = rootSet.has(p) || n.hop === 1;
      out[p] = { mac: p, status: 'placeholder', parent: null, hop: isRoot ? 0 : null, rssi: null, placeholder: true, is_root: isRoot,
        label: (labels && labels[p]) || (isRoot ? t('map.root') : '? ' + p.slice(-8)) };
    } else if (p && out[p] && out[p].placeholder && n.hop === 1) { out[p].is_root = true; out[p].hop = 0; }
  }
  return out;
}

function hierarchy(nodes) {
  const kids = new Map();
  for (const n of Object.values(nodes)) {
    const p = n.parent && nodes[n.parent] ? n.parent : '__root__';
    if (!kids.has(p)) kids.set(p, []);
    kids.get(p).push(n.mac);
  }
  for (const v of kids.values()) v.sort((a, b) => String(nodes[a].label).localeCompare(String(nodes[b].label), undefined, { numeric: true }));
  const seen = new Set();
  const build = (mac) => { seen.add(mac); return { mac, children: (kids.get(mac) || []).filter((c) => !seen.has(c)).map(build) }; };
  const top = { mac: '__root__', children: (kids.get('__root__') || []).map(build) };
  for (const m of Object.keys(nodes)) if (!seen.has(m)) top.children.push(build(m));       // a parent cycle
  return top.children.length === 1 ? top.children[0] : top;
}

export function makeTreeView(svgEl, opts) {
  const o = Object.assign({ onPick: null }, opts || {});
  // fit(): also called before the first render had a size (a hidden view) - the next render fits then
  const svg = d3.select(svgEl);
  svg.selectAll('*').remove();
  const vp = svg.append('g');
  const gL = vp.append('g'), gN = vp.append('g');
  let k = 1, fitted = false, fitN = 0, last = [];
  const zoom = d3.zoom().scaleExtent([0.15, 3]).on('zoom', (e) => { vp.attr('transform', e.transform); if (e.transform.k !== k) { k = e.transform.k; svg.classed('tv-small', k < 0.7); } });
  svg.call(zoom).on('dblclick.zoom', null);

  function fit(dur) {
    if (!last.length) return;
    const w = svgEl.clientWidth, h = svgEl.clientHeight;
    if (!w || !h) { fitted = false; return; }
    let x0 = Infinity, x1 = -Infinity, y0 = Infinity, y1 = -Infinity;
    for (const d of last) { x0 = Math.min(x0, d.x - 40); x1 = Math.max(x1, d.x + 40); y0 = Math.min(y0, d.y - 16); y1 = Math.max(y1, d.y + 36); }
    const s = Math.max(0.15, Math.min(1.4, Math.min(w / (x1 - x0), h / (y1 - y0))));
    const tr = d3.zoomIdentity.translate(w / 2 - s * (x0 + x1) / 2, h / 2 - s * (y0 + y1) / 2).scale(s);
    if (dur) svg.transition().duration(dur).call(zoom.transform, tr); else svg.call(zoom.transform, tr);
  }

  function render(nodes) {
    const data = hierarchy(nodes);
    const root = d3.hierarchy(data, (d) => (d.children && d.children.length ? d.children : null));
    const n = root.descendants().length;
    d3.tree().nodeSize([n > 120 ? 30 : 46, 92]).separation((a, b) => (a.parent === b.parent ? 1 : 1.3))(root);
    const ds = root.descendants().filter((d) => d.data.mac !== '__root__');
    const ls = root.links().filter((l) => l.source.data.mac !== '__root__');
    for (const d of ds) d.n = nodes[d.data.mac];
    const lsel = gL.selectAll('path').data(ls, (d) => d.target.data.mac);
    lsel.exit().remove();
    lsel.enter().append('path').merge(lsel)
      .attr('class', (d) => 'tv-link ' + band(d.target.n.rssi) + (d.target.n.status !== 'online' ? ' dim' : '') + (d.target.n.mark ? ' m-' + d.target.n.mark : ''))
      .attr('d', (d) => `M${d.source.x},${d.source.y}C${d.source.x},${(d.source.y + d.target.y) / 2} ${d.target.x},${(d.source.y + d.target.y) / 2} ${d.target.x},${d.target.y}`);
    const sel = gN.selectAll('g.tv-node').data(ds, (d) => d.data.mac);
    sel.exit().remove();
    const ent = sel.enter().append('g').attr('class', 'tv-node');
    ent.append('circle').attr('class', 'ring');
    ent.append('circle').attr('class', 'body');
    ent.append('text').attr('class', 'lbl').attr('text-anchor', 'middle');
    ent.append('title');
    ent.on('click', (e, d) => { if (o.onPick && !d.n.placeholder) o.onPick(d.data.mac); });
    const all = ent.merge(sel);
    all.attr('class', (d) => `tv-node ${d.n.placeholder ? 'placeholder' : d.n.status}${d.n.is_root ? ' root' : ''}${d.n.mark ? ' m-' + d.n.mark : ''}`)
      .attr('transform', (d) => `translate(${d.x},${d.y})`);
    const r = (d) => (d.n.placeholder ? 10 : d.children ? 8 : 6);
    all.select('.ring').attr('r', (d) => r(d) + 5);
    all.select('.body').attr('r', r);
    all.select('.lbl').attr('y', (d) => r(d) + 13).text((d) => trunc(d.n.label, 14));
    all.select('title').text((d) => {
      const x = d.n;
      if (x.placeholder) return x.label;
      return `${x.label} · ${x.mac}\n${stText(x.status)} · hop ${has(x.hop) ? x.hop : '?'} · ${has(x.rssi) ? x.rssi + ' dBm' : '—'}` + (x.markText ? '\n' + x.markText : '');
    });
    last = ds;
    // fit the first render, and again when the tree grew by a quarter (a replay that started nearly empty);
    // otherwise the view stays where the user put it (Fit button)
    if ((!fitted || ds.length > fitN * 1.25 + 2) && ds.length) { fitted = true; fitN = ds.length; fit(fitN > 3 ? 200 : 0); }
  }
  return { render, fit, svg, refit: () => { fitted = false; fitN = 0; } };
}

export function legendHtml(marks) {
  const st = ['online', 'stale', 'gone', 'left'].map((s) => `<span class="tv-k ${s}">${esc(stText(s))}</span>`).join('');
  const mk = (marks || []).map((m) => `<span class="tv-k m-${m}">${esc(t('diff.mark.' + m))}</span>`).join('');
  return st + mk;
}
