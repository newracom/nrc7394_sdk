/* The focused nodes' overlay, shared by the topology (map.js) and the floor plan (floor.js): a thin ring and a name card
   per focused node, and their parent candidates (GET /api/state nodes[mac].neighbors) - a line to each one drawn and
   its RSSI on a small chip near the candidate's end, the band colour as the line, the chip's border and dot. A hovered
   node's candidates in a lighter version (no ring, no card). The caller gives a <g> over every node icon and label
   (re-raised after each redraw, no pointer events); everything is sized in screen pixels at the zoom k. The cards and
   the chips take the first of a few places clear of the node icons and of each other, across all focused nodes
   (greedy, no simulation). Keyed joins: a redraw (a state refresh, a zoom, a hover) moves the elements, never adds
   more. */
import { has, band } from './core.js';

const CHIP_H = 17, CHIP_HH = 15;       // a focused node's RSSI chip, a hovered one's
const PAD = 3;                         // the gap kept between a chip / a card and an icon or another chip
const LINES_MAX = 8;                   // above this many focused nodes: candidates of the primary + the 3 latest only
// the width of a text on screen, without a layout read (a CJK character ~ one em, the rest ~ 0.6 em)
const textW = (s, px) => [...String(s || '')].reduce((a, c) => a + (c.codePointAt(0) > 0x2e80 ? px : px * 0.6), 0);

/* g: a d3 selection (the top layer, inside the zoomed group). o: {k, view, obst: [{x, y, rs}], boxes: [{X, Y, w, h}],
   sels: [{id, x, y, rs, text, sub, primary, cands: [{id, x, y, rs, rssi, cur}]}] (the focused nodes, the latest last),
   hover: {id, x, y, rs, cands} | null}. x / y in layout units (screen = x * k), rs: an icon's radius in screen pixels;
   boxes: more to keep clear of (screen pixels, centred: the floor plan's room names); view: the part on screen [x0, y0,
   x1, y1] in the same pixels (k * x), a place outside it taken last. No sels and no hover: the overlay is cleared. */
export function drawOverlay(g, o) {
  if (!g || g.empty()) return;
  if (g.select('g.ov-l').empty()) { for (const c of ['ov-l', 'ov-r', 'ov-p']) g.append('g').attr('class', c); }
  const k = o.k || 1, sels = o.sels || [];
  const hv = o.hover && !sels.some((s) => s.id === o.hover.id) ? o.hover : null;
  // which focused nodes draw their candidates: all, or with many the primary and the three latest
  const many = sels.length > LINES_MAX;
  const withC = new Set(many ? [...sels.filter((s) => s.primary), ...sels.slice(-3)].map((s) => s.id) : sels.map((s) => s.id));
  const pairs = [];
  for (const s of sels) if (withC.has(s.id)) for (const c of s.cands || []) pairs.push(Object.assign({}, c, { pid: s.id + '>' + c.id, s, hov: false }));
  if (hv) for (const c of hv.cands || []) pairs.push(Object.assign({}, c, { pid: 'h>' + hv.id + '>' + c.id, s: hv, hov: true }));
  const rim = (p) => (p.hov ? p.s.rs + 3 : ringR(p.s.rs) + 3);
  // ---- the lines: from the ring's rim to the candidate's (a faint casing under the coloured dash)
  const L = g.select('g.ov-l').selectAll('g.ov-c').data(pairs, (d) => d.pid);
  L.exit().remove();
  const le = L.enter().append('g');
  le.append('line').attr('class', 'ov-case');
  le.append('line').attr('class', 'ov-line');
  le.merge(L).attr('class', (d) => 'ov-c ' + band(d.rssi) + (d.cur ? ' cur' : '') + (d.hov ? ' hov' : '')).each(function (d) {
    const s = d.s, dx = d.x - s.x, dy = d.y - s.y, len = Math.hypot(dx, dy) * k;
    const a = rim(d), b = d.rs + 4;
    const el = d3.select(this);
    if (len <= a + b + 4) { el.attr('display', 'none'); return; }
    const ux = dx * k / len, uy = dy * k / len;
    el.attr('display', null).selectAll('line')
      .attr('x1', s.x + ux * a / k).attr('y1', s.y + uy * a / k).attr('x2', d.x - ux * b / k).attr('y2', d.y - uy * b / k);
  });
  // ---- a ring on each candidate (once however many focused nodes share it), a ring on each focused node
  const cr = new Map();
  for (const p of pairs) { const c = cr.get(p.id); if (!c || (c.hov && !p.hov)) cr.set(p.id, p); }
  const R = g.select('g.ov-r').selectAll('circle.ov-cring').data([...cr.values()], (d) => d.id);
  R.exit().remove();
  R.enter().append('circle').merge(R).attr('class', (d) => 'ov-cring ' + band(d.rssi) + (d.hov ? ' hov' : ''))
    .attr('cx', (d) => d.x).attr('cy', (d) => d.y).attr('r', (d) => (d.rs + 2.5) / k);
  const F = g.select('g.ov-r').selectAll('g.ov-sel').data(sels, (d) => d.id);
  F.exit().remove();
  const fe = F.enter().append('g');
  fe.append('circle').attr('class', 'ov-halo');
  fe.append('circle').attr('class', 'ov-sring');
  fe.merge(F).attr('class', (d) => 'ov-sel' + (d.primary ? ' primary' : ''))
    .attr('transform', (d) => `translate(${d.x},${d.y}) scale(${1 / k})`)
    .each(function (d) {
      const r = ringR(d.rs), el = d3.select(this);
      el.select('.ov-sring').attr('r', r);
      el.select('.ov-halo').attr('r', r + 3);
    });
  // ---- placement (screen pixels): the cards first (the primary's first), then the chips (the focused nodes' - a
  // current parent's and the strongest first -, then the hovered node's)
  const obst = (o.obst || []).map((q) => ({ X: q.x * k, Y: q.y * k, r: q.rs + PAD }));
  const used = (o.boxes || []).slice(), view = o.view || null;
  const own = new Set();                 // the focused nodes' own rings in obst: a card / chip never on them
  for (const s of sels) { own.add(obst.length); obst.push({ X: s.x * k, Y: s.y * k, r: ringR(s.rs) + 8 }); }
  const cards = [];
  for (const s of sels.slice().sort((a, b) => b.primary - a.primary)) {
    const w = Math.max(textW(s.text, 12), s.sub ? textW(s.sub, 10) : 0) + 14, h = s.sub ? 32 : 20, rr = ringR(s.rs) + 8;
    const tries = [[0, rr + h / 2], [0, -(rr + h / 2)], [rr + w / 2, 0], [-(rr + w / 2), 0],
      [rr * 0.8 + w / 2, rr * 0.8 + h / 2], [-(rr * 0.8 + w / 2), rr * 0.8 + h / 2], [rr * 0.8 + w / 2, -(rr * 0.8 + h / 2)],
      [-(rr * 0.8 + w / 2), -(rr * 0.8 + h / 2)]];
    // farther out (many focused nodes close together): two more rings of places
    for (const f of [1.9, 2.9]) for (let i = 0; i < 8; i++) {
      const a = Math.PI / 2 + i * Math.PI / 4;
      tries.push([Math.cos(a) * (rr + w / 2) * f * 0.75, Math.sin(a) * (rr + h / 2) * f]);
    }
    const at = pick(tries.map(([x, y]) => [s.x * k + x, s.y * k + y]), w, h, obst, used, view, own);
    cards.push(Object.assign({ w, h, X: at[0], Y: at[1] }, s));
    used.push({ X: at[0], Y: at[1], w, h });
  }
  const order = pairs.slice().sort((a, b) => (a.hov - b.hov) || (b.s.primary - a.s.primary) || (b.cur - a.cur)
    || ((has(b.rssi) ? b.rssi : -999) - (has(a.rssi) ? a.rssi : -999)));
  for (const d of order) {
    d.ptext = has(d.rssi) ? String(d.rssi).replace('-', '−') : '?';
    const h = d.hov ? CHIP_HH : CHIP_H, w = textW(d.ptext, d.hov ? 10 : 11) + (d.hov ? 18 : 21);
    const s = d.s, C = [d.x * k, d.y * k], dx = s.x * k - C[0], dy = s.y * k - C[1], len = Math.hypot(dx, dy) || 1;
    const ux = dx / len, uy = dy / len, room = len - rim(d) - 10;
    const tries = [];
    for (const step of [12, 24, 38, 54, 72, 94]) {
      const t = d.rs + step + w / 2 * Math.abs(ux) + h / 2 * Math.abs(uy);
      if (t > room && tries.length) break;
      for (const n of [0, 12, -12]) tries.push([C[0] + ux * t - uy * n, C[1] + uy * t + ux * n]);
    }
    for (let i = 0; i < 8; i++) {        // a line too short (or crowded): around the candidate
      const a = Math.atan2(uy, ux) + Math.PI / 4 * (i + 1), t = d.rs + 12 + Math.max(w, h) / 2;
      tries.push([C[0] + Math.cos(a) * t, C[1] + Math.sin(a) * t]);
    }
    const at = pick(tries, w, h, obst, used, view, own);
    d.pw = w; d.ph = h; d.PX = at[0]; d.PY = at[1];
    used.push({ X: at[0], Y: at[1], w, h });
  }
  // ---- the chips and the cards (screen-sized groups at their places)
  const P = g.select('g.ov-p').selectAll('g.ov-pill').data(order, (d) => d.pid);
  P.exit().remove();
  const pe = P.enter().append('g');
  pe.append('rect');
  pe.append('circle').attr('class', 'dot').attr('r', 2.6);
  pe.append('text').attr('dy', '0.35em');
  const pa = pe.merge(P).attr('class', (d) => 'ov-pill ' + band(d.rssi) + (d.cur ? ' cur' : '') + (d.hov ? ' hov' : ''))
    .attr('transform', (d) => `translate(${d.PX / k},${d.PY / k}) scale(${1 / k})`);
  pa.select('rect').attr('width', (d) => d.pw).attr('x', (d) => -d.pw / 2).attr('height', (d) => d.ph).attr('y', (d) => -d.ph / 2)
    .attr('rx', 3);
  pa.select('.dot').attr('cx', (d) => -d.pw / 2 + 7);
  pa.select('text').attr('x', (d) => -d.pw / 2 + 12).text((d) => d.ptext);
  const B = g.select('g.ov-p').selectAll('g.ov-lbl').data(cards, (d) => d.id);
  B.exit().remove();
  const be = B.enter().append('g');
  be.append('rect').attr('rx', 3);
  be.append('text').attr('class', 'l1').attr('text-anchor', 'middle');
  be.append('text').attr('class', 'l2').attr('text-anchor', 'middle');
  const ba = be.merge(B).attr('class', (d) => 'ov-lbl' + (d.primary ? ' primary' : ''))
    .attr('transform', (d) => `translate(${d.X / k},${d.Y / k}) scale(${1 / k})`);
  ba.select('rect').attr('x', (d) => -d.w / 2).attr('y', (d) => -d.h / 2).attr('width', (d) => d.w).attr('height', (d) => d.h);
  ba.select('.l1').attr('y', (d) => (d.sub ? -2.5 : 4)).text((d) => d.text);
  ba.select('.l2').attr('y', 10.5).attr('display', (d) => (d.sub ? null : 'none')).text((d) => d.sub || '');
  g.raise();
}
// the focus ring's radius around an icon of radius rs (screen px): a small gap, never smaller than a finger's tip
const ringR = (rs) => Math.max(rs + 4, 10);
// the first place for a w x h box (centred) on screen that hits no icon and no box placed
function pick(tries, w, h, obst, used, view, own) {
  const inView = ([X, Y]) => !view || (X - w / 2 >= view[0] && Y - h / 2 >= view[1] && X + w / 2 <= view[2] && Y + h / 2 <= view[3]);
  for (const [X, Y] of tries) {
    let bad = !inView([X, Y]);
    if (!bad) for (const u of used) { if (Math.abs(u.X - X) < (u.w + w) / 2 + PAD && Math.abs(u.Y - Y) < (u.h + h) / 2 + PAD) { bad = true; break; } }
    if (bad) continue;
    for (const q of obst) {
      const cx = Math.max(X - w / 2, Math.min(q.X, X + w / 2)), cy = Math.max(Y - h / 2, Math.min(q.Y, Y + h / 2));
      if ((cx - q.X) * (cx - q.X) + (cy - q.Y) * (cy - q.Y) < q.r * q.r) { bad = true; break; }
    }
    if (!bad) return [X, Y];
  }
  // none free: among the tries on screen the one that hurts least - the least overlap with icons and boxes, never a
  // focused node's own ring while another try exists
  const cost = ([X, Y]) => {
    let c = 0;
    obst.forEach((q, i) => {
      const cx = Math.max(X - w / 2, Math.min(q.X, X + w / 2)), cy = Math.max(Y - h / 2, Math.min(q.Y, Y + h / 2));
      const d = Math.hypot(cx - q.X, cy - q.Y);
      if (d < q.r) c += (q.r - d) + (own.has(i) ? 1e6 : 0);
    });
    for (const u of used) if (Math.abs(u.X - X) < (u.w + w) / 2 && Math.abs(u.Y - Y) < (u.h + h) / 2) c += 50;
    return c;
  };
  const pool = tries.filter(inView);
  let best = null, bc = Infinity;
  for (const t of (pool.length ? pool : tries)) { const c = cost(t); if (c < bc) { bc = c; best = t; } }
  return best;
}
// the screen [x0, y0, x1, y1] of an svg zoomed by transform tr, in the overlay's pixels (k * x)
export const viewOf = (svgEl, tr) => [-tr.x, -tr.y, svgEl.clientWidth - tr.x, svgEl.clientHeight - tr.y];
