/* Tree map view: KPI strip, d3 map, side panel (summary / node), bottom tabs (nodes, unconnected, commands). */
import { $, $$, S, on, emit, api, apiUrl, toast, esc, has, band, trunc, fmtNum, fmtAge, fmtUptime, fmtTime, fmtDateTime, caps, sleep } from './core.js';
import { t, errText, codeText } from './i18n.js';
import { ask } from './dialog.js';
import { G, inHighlight, isHidden, groupHue, renderGroupBar, syncNodeEditor } from './labels.js';
import { renderDiag, renderHealth } from './diag.js';
import { renderHist } from './history.js';
import { mcsTx, mcsCfg, mcsOptions, mcsAvailable, noCanopy, sendActions, setNodeMcs, runSendJob } from './mcs.js';
import { renderNeighbors } from './nbr.js';
import { renderNodeSettings } from './nodeset.js';
import { drawOverlay, viewOf } from './overlay.js';

let lblMode = 'label';          // what a node shows under it on the map: 'label' | 'mac' (remembered in the browser)
try { if (localStorage.getItem('canopy-map-text') === 'mac') lblMode = 'mac'; } catch (e) { /* storage blocked */ }
/* the root <-> hop-1 lines can be hidden (every node of a flat tree hangs off the root); off by default. A new storage
   key: the first version of this switch was on by default */
let hideHop1 = false;
try { if (localStorage.getItem('canopy-map-hop1v2') === 'hide') hideHop1 = true; } catch (e) { /* storage blocked */ }
const isHop1Edge = (l) => !!(l.source.n && l.source.n.is_root) || (l.target.n && l.target.n.hop === 1);
export const hop1Hidden = () => hideHop1;
/* the lines are faint neutral dashes; a node's RSSI to its parent is the coloured pip on its rim towards the parent
   (and the line's colour while the node is hovered). The RSSI-coloured lines of before: a switch, off by default */
let edgeRssi = false;
try { if (localStorage.getItem('canopy-map-edge-rssi') === 'on') edgeRssi = true; } catch (e) { /* storage blocked */ }
export const edgeRssiOn = () => edgeRssi;
/* "by room" (the topology's checkbox, on unless turned off): the nodes grouped by room (labels.json room) whenever
   some node has one - the radial layout one sector a room, the tree layout one column a room */
let roomView = true;
try { if (localStorage.getItem('canopy-map-room-split') === 'off') roomView = false; } catch (e) { /* storage blocked */ }
const roomOf = (n) => String((n && n.room) || '').trim();
const roomCmp = (a, b) => (a === '' ? 1 : b === '' ? -1 : a.localeCompare(b, undefined, { numeric: true, sensitivity: 'base' }));
// a node's room as the tables say it: "101 2/3" (the row / col when set); the whitelist's location without a room
export function roomText(n) {
  const r = roomOf(n), rc = n && (n.row || n.col) ? `${n.row || '·'}/${n.col || '·'}` : '';
  return r ? (rc ? `${r} ${rc}` : r) : (n && n.location) || '';
}
// the table's room order: the room (none last, whatever the direction), then its row and col (numbers in order)
const cellCmp = (a, b) => {
  a = String(a || '').trim(); b = String(b || '').trim();
  return a === b ? 0 : a === '' ? 1 : b === '' ? -1 : a.localeCompare(b, undefined, { numeric: true, sensitivity: 'base' });
};
function byRoom(a, b, d) {
  const ra = roomOf(a), rb = roomOf(b);
  if (!ra !== !rb) return ra ? -1 : 1;
  if (!ra) return cellCmp(a.location, b.location) * d;          // no room: the whitelist's location shown instead
  return (roomCmp(ra, rb) * d) || cellCmp(a.row, b.row) * d || cellCmp(a.col, b.col) * d;
}
/* the floor plan's picked nodes (floor.js emits them): listed first in the node table with the selected one */
let floorPicks = new Set();
/* the focused nodes' lines, by their target's MAC: every edge up to the root and the edges to their direct children;
   drawn solid over the faint dashed rest */
function selEdges(byMac) {
  const set = new Set();
  for (const m of M.fset) {
    const s = byMac.get(m);
    if (!s) continue;
    for (const a of s.ancestors()) if (a.parent && !a.parent.data.virtual) set.add(a.data.mac);
    for (const c of s.children || []) set.add(c.data.mac);
  }
  return set.size ? set : null;
}
/* radial layout: a node's place inside its hop's band by its RSSI to its parent (weaker = farther out), 0..1; a node
   without an RSSI in the middle */
function rssiFrac(n) {
  if (!n || !has(n.rssi) || n.placeholder) return 0.5;
  return Math.max(0, Math.min(1, (-n.rssi - 40) / 50));
}
/* radial: the corridor kept free of nodes at 9 o'clock (radians, centred on COR_MID): the hop labels sit there, in
   their bands, read along the radius */
const COR = 0.3, COR_MID = 3 * Math.PI / 2;

/* the topology's layout: radial, unless this browser kept "tree" (the one picked last is remembered) */
let layout0 = 'radial';
try { if (localStorage.getItem('canopy-map-layout') === 'tree') layout0 = 'tree'; } catch (e) { /* storage blocked */ }
const M = {
  macMode: 'sta', selected: null, search: '', sort: { k: 'hop', d: 1 },
  layout: layout0, collapsed: new Set(), expanded: new Set(), viewInit: false, focus: null, glyph: 1,
  fset: [],                    // the focused nodes (map clicks: Ctrl / Cmd / Shift + click adds), the latest last; selected = the primary
  hopBands: null,              // the radial hop bands {depth, r0, r1} of the last layout (drawHops)
  lod: 'high', fitMin: 0.55, userZoomAt: 0, topoSig: '', sideTab: 'summary', bottomTab: 'nodes', _fitNext: false, nodeTab: 'info',
};
// a node's Canopy app: true / false (monitor-only) / null (unknown); words for the panel, the tooltip and the table
export function canopyText(n) {
  if (!n || n.placeholder) return '—';
  const v = n.canopy === true ? t('canopy.yes') : n.canopy === false ? t('canopy.no') : t('canopy.unknown');
  return n.canopy_from ? `${v} (${t('canopy.from_' + n.canopy_from)})` : v;
}
// an ACK (adapters: the app CTRL's "app_ctrl" with its seq, the SDK node control's "sdk_ctrl" with its op; a RCFG
// one with the report settings the node took)
const ackText = (a) => `${a.cmd}${has(a.aseq) ? ' aseq=' + a.aseq : ''}${has(a.op) ? ' op=' + a.op : ''} res=${a.res}`
  + (a.rcfg ? ' rcfg=' + a.rcfg : '') + (has(a.mcs) ? ' mcs=' + a.mcs : '');
const BIG_TREE = 60;            // above this many nodes the resting view hides leaves behind badges
const visible = () => S.route === 'map';
let refreshSoon = () => {};
export function setRefresher(fn) { refreshSoon = fn; }
export function refreshNow() { refreshSoon(); }

export const stLabel = (s) => (s ? t('status.' + s) : '');
function macOf(n) { return (n.macs && n.macs[M.macMode]) || n.mac; }
function matches(n) {
  const q = M.search.trim().toLowerCase();
  if (!q || !n) return false;
  return [n.label, n.mac, n.location, n.room, n.group, n.ip, n.macs && n.macs.ap, n.macs && n.macs.br, n.ver, n.path, n.note, ...(n.groups || [])]
    .some((v) => v && String(v).toLowerCase().includes(q));
}
// the search and the highlighted groups narrow the map together: a hit matches the search or a highlighted group
export const filtering = () => !!(M.search.trim() || G.hl.size);
export const isHit = (n) => !!n && ((M.search.trim() && matches(n)) || inHighlight(n));
// the text under a node (the map and the floor plan): its label or its MAC (the toolbar's switch)
export function mapText(n) {
  if (lblMode === 'mac') return n.placeholder ? (n.macs.ap || n.label) : macOf(n);
  return trunc(n.label, 18);
}
// the second line under it: the RSSI to its parent and its path (or its MAC's tail)
export function mapSub(n) {
  if (n.placeholder) return n.macs.ap || t('map.aid_root');
  if (n.detached) return t('map.detached');
  return `${has(n.rssi) ? n.rssi + ' dBm' : '—'}${n.path ? ' · p ' + n.path : ' · ' + n.mac.slice(-8)}`;
}
export function apOwnerLabel(bssid) {
  if (!bssid || !S.state) return '—';
  for (const n of Object.values(S.state.nodes)) if (n.macs && n.macs.ap === bssid) return n.label;
  return bssid.slice(-8) + '?';
}
export function nodeLabel(mac) { const n = S.state && S.state.nodes[mac]; return n ? n.label : (mac === 'ff:ff:ff:ff:ff:ff' ? t('map.all') : apOwnerLabel(mac)); }

// ---------------------------------------------------------------- KPI strip
function sparkline(values, w = 56, h = 22) {
  if (!values || values.length < 2) return '';
  const x = d3.scaleLinear().domain([0, values.length - 1]).range([1, w - 1]);
  const lo = Math.min(...values), hi = Math.max(...values);
  const y = d3.scaleLinear().domain([lo, hi === lo ? lo + 1 : hi]).range([h - 2, 2]);
  const line = d3.line().x((v, i) => x(i)).y((v) => y(v)).curve(d3.curveMonotoneX);
  const area = d3.area().x((v, i) => x(i)).y0(h).y1((v) => y(v)).curve(d3.curveMonotoneX);
  return `<svg class="spark" viewBox="0 0 ${w} ${h}" aria-hidden="true"><path class="area" d="${area(values)}"></path><path d="${line(values)}"></path></svg>`;
}
function renderKpis() {
  const sm = S.state.summary, c = sm.counts, hist = sm.history || [];
  const worst = sm.worst_links[0];
  const tiles = [
    { label: t('kpi.online'), value: c.online || 0, cls: 'online', sub: t('kpi.online_sub', { n: c.total }), spark: hist.map((h) => h[1]) },
    { label: t('kpi.stale'), value: c.stale || 0, cls: 'stale', sub: t('kpi.stale_sub', { t: fmtAge(S.state.stale_after) }), spark: hist.map((h) => h[2]) },
    { label: t('kpi.disc'), value: c.disconnected || 0, cls: 'disc', sub: '> ' + fmtAge(S.state.disc_after), spark: hist.map((h) => h[3]) },
    { label: t('kpi.unseen'), value: c.unseen || 0, cls: 'unseen', sub: t('kpi.unseen_sub') + (c.unreported ? ' · ' + t('kpi.unreported_sub', { n: c.unreported }) : '') },
    { label: t('kpi.worst'), value: worst ? worst.rssi : '—', unit: worst ? 'dBm' : '', cls: worst ? band(worst.rssi) : '', sub: worst ? `${worst.label} ← ${worst.parent_label || '?'}` : t('kpi.no_links'), mac: worst && worst.mac },
    { label: t('kpi.roamers'), value: sm.top_roamers.reduce((a, r) => a + r.roams_1h, 0), sub: sm.top_roamers.length ? t('kpi.roamers_sub', { n: sm.top_roamers.length, top: sm.top_roamers[0].label }) : t('common.none'), mac: sm.top_roamers[0] && sm.top_roamers[0].mac },
    { label: t('kpi.reports'), value: sm.reports_per_min ?? 0, sub: t('kpi.lines_s', { n: S.state.source.lines_per_s ?? 0 }), spark: hist.map((h) => h[4]) },
    { label: t('kpi.seq_loss'), value: sm.seq_available ? sm.seq_loss_total : '—', sub: sm.seq_available ? t('kpi.seq_loss_sub') : t('kpi.no_seq'), spark: sm.seq_available ? hist.map((h) => h[5]) : null },
  ];
  $('#kpis').innerHTML = tiles.map((x) => `
    <div class="kpi${x.spark && x.spark.length > 1 ? ' sparked' : ''}"${x.mac ? ` data-mac="${x.mac}" role="button" tabindex="0" title="${esc(x.sub)}"` : ''}>
      <div class="label">${esc(x.label)}</div>
      <div class="value ${x.cls || ''}">${esc(x.value)}${x.unit ? `<span class="u">${esc(x.unit)}</span>` : ''}</div>
      ${x.spark && x.spark.length > 1 ? sparkline(x.spark) : ''}
      <div class="sub">${esc(x.sub)}</div>
    </div>`).join('');
  $$('#kpis [data-mac]').forEach((el) => {
    el.onclick = () => selectNode(el.dataset.mac, true);
    el.onkeydown = (e) => { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); selectNode(el.dataset.mac, true); } };
  });
}

// ---------------------------------------------------------------- map
// Glyphs are sized in SCREEN pixels: every node group carries scale(gs/k), so a leaf is >= 14 px and a relay 16-28 px
// on screen from k = 0.6 to 1.3. Below that (a fit of a large tree) they shrink with the map down to 0.35 of their
// size, above it they grow (labels too) up to 1.6: a semantic zoom. Layout units are "screen pixels at k = 1".
let svg, gLinks, gNodes, gRooms, gHops, gHopLbl, gTop, zoom;
const K_MIN = 0.1, K_MAX = 1.35, K_AUTO = 0.55;
let curK = 1, lodTimer = null, placeRaf = 0;
let mapCache = { nodes: [], byMac: new Map(), root: null };
const glyphScale = (k) => (k < 0.6 ? Math.max(0.35, k / 0.6) : k > 1.3 ? Math.min(1.6, Math.sqrt(k / 1.3)) : 1);

function placeNodes() {
  const s = glyphScale(curK) / curK;
  gNodes.selectAll('g.node').attr('transform', (d) => `translate(${d.px},${d.py}) scale(${s})`);
  gRooms.selectAll('g.room-lbl').attr('transform', (d) => `translate(${d.lx},${d.ly}) scale(${Math.max(1, glyphScale(curK)) / curK})`);
  drawHops();
  drawSel();
}
function applyLod(k) {
  const lod = k < 0.42 ? 'min' : k < 0.72 ? 'low' : k < 1.0 ? 'mid' : 'high';
  if (lod !== M.lod) { svg.classed('lod-' + M.lod, false); M.lod = lod; svg.classed('lod-' + lod, true); }
  // a leaf's label only where the leaves are far enough apart on screen (the selected path, a hit and a hovered node
  // keep theirs: .keep / :hover)
  svg.classed('leaf-lbl-off', (M.leafGap || 99) * k < (M.layout === 'radial' && !M.rooms ? 15 : 38) * glyphScale(k));
  const zr = $('#zoomRange'); if (document.activeElement !== zr) zr.value = Math.log(k);
}
function findSubtree(tr, mac) {
  if (tr.mac === mac) return tr;
  for (const c of tr.children) { const r = findSubtree(c, mac); if (r) return r; }
  return null;
}
function liveCount() { return Object.values(S.state.nodes).filter((n) => !n.placeholder && n.status !== 'unseen').length; }
function initView() {
  M.expanded.clear(); M.collapsed.clear();
  if (liveCount() <= BIG_TREE) (function w(x) { for (const c of x.children) { if (c.children.length) M.expanded.add(c.mac); w(c); } })(S.state.tree);
  M.viewInit = true;
}
function buildHierarchy() {
  const nodes = S.state.nodes;
  if (!M.viewInit) initView();
  let treeData = S.state.tree;
  if (treeData.children.length === 1) treeData = treeData.children[0];
  if (M.focus) { const sub = findSubtree(S.state.tree, M.focus); if (sub) treeData = sub; else M.focus = null; }
  const desc = new Map(), leaves = new Map();
  (function count(x) {
    let d = 0, l = 0;
    for (const c of x.children) { const r = count(c); d += 1 + r.d; if (!c.children.length) l++; }
    desc.set(x.mac, d); leaves.set(x.mac, l); return { d, l };
  })(treeData);
  const total = liveCount();
  M.glyph = total <= 12 ? 1.9 : total <= 40 ? 1.35 : 1;
  const q = filtering();
  // by room: every leaf is drawn (the rooms spread them out; a count badge says nothing about where they are)
  const showLeaves = (mac) => !!M.focus || M.expanded.has(mac) || total <= BIG_TREE || roomsOn();
  const root = d3.hierarchy(treeData, (d) => {
    if (M.collapsed.has(d.mac)) return null;
    const kids = d.children.filter((c) => c.children.length || showLeaves(d.mac) || c.mac === M.selected || (q && isHit(nodes[c.mac])));
    return kids.length ? kids : null;
  });
  const g = M.glyph;
  root.each((d) => {
    const n = nodes[d.data.mac] || {};
    d.n = n;
    d.desc = desc.get(d.data.mac) || 0;
    d.leafKids = leaves.get(d.data.mac) || 0;
    d.hasKids = !!(d.data.children && d.data.children.length);
    const shownLeaves = d.children ? d.children.filter((c) => !(c.data.children && c.data.children.length)).length : 0;
    d.hiddenLeaves = d.hasKids && !M.collapsed.has(d.data.mac) ? Math.max(0, d.leafKids - shownLeaves) : 0;
    d.collapsedN = M.collapsed.has(d.data.mac) && d.hasKids ? d.desc : 0;
    d.r = n.placeholder ? 14 * g : d.hasKids ? (Math.max(8, Math.min(14, 7 + 1.8 * Math.sqrt(d.desc))) + (d.depth === 1 ? 2 : 0)) * g : 7 * g;
  });
  return root;
}
const roomsOn = () => roomView && !M.focus && !!S.state
  && Object.values(S.state.nodes).some((n) => roomOf(n));
const LEAF_GAP = 24;            // radial: the arc between two leaves at the outer ring (a leaf's label runs outwards)
function layoutTree(root) {
  const g = M.glyph, labelW = 62 * g;
  M.rooms = null; M.hopBands = null;
  if (roomsOn()) { (M.layout === 'radial' ? layoutRooms : layoutRoomCols)(root); return; }
  if (M.layout === 'radial') {
    const n = root.descendants().length, leaves = root.leaves().length;
    // the outer ring long enough for every leaf: the rings spread with the leaf count, not only the depth
    const R = Math.max(180 * g, 95 * g * (root.height || 1) + 22 * Math.sqrt(n) * g, leaves * LEAF_GAP * g / (2 * Math.PI));
    // the angles around the circle but the label corridor at 9 o'clock
    d3.tree().size([2 * Math.PI - COR, R]).separation((a, b) => (a.parent === b.parent ? 1 : 1.6) / Math.max(1, a.depth))(root);
    /* one annular band per hop, hop N wholly outside hop N - 1: equal widths (the outer ring's radius R over the
       hops), the root in the middle half a band wide; a node inside its band by its RSSI, its icon (at its largest
       on screen, a far fit: 1.8 x its radius) clear of both edges */
    const H = Math.max(1, root.height), w = Math.max(R / H, 76 * g), b0 = 0.55 * w;
    root.each((d) => {
      d.x += COR_MID + COR / 2;
      if (!d.depth) { d.y = 0; return; }
      const r0 = b0 + (d.depth - 1) * w, pad = Math.min(w / 2 - 2, d.r * 1.8 + 4 * g);
      d.y = r0 + pad + rssiFrac(d.n) * (w - 2 * pad);
    });
    M.hopBands = d3.range(1, H + 1).map((dp) => ({ depth: dp, r0: b0 + (dp - 1) * w, r1: b0 + dp * w }));
    root.each((d) => { const a = d.x - Math.PI / 2; d.px = Math.cos(a) * d.y; d.py = Math.sin(a) * d.y; });
    M.leafGap = leaves ? 2 * Math.PI * d3.mean(root.leaves(), (d) => d.y) / leaves : 99;
  } else {
    d3.tree().nodeSize([1, 118 * g]).separation((a, b) => a.r + b.r + labelW * (a.parent === b.parent ? 1 : 1.35))(root);
    root.each((d) => { d.px = d.x; d.py = d.y; });
    // the closest two leaves of one row (a leaf's label sits under it, side by side with its row's)
    let gap = 999;
    for (const row of d3.group(root.leaves(), (d) => d.depth).values()) {
      const xs = row.map((d) => d.px).sort((a, b) => a - b);
      for (let i = 1; i < xs.length; i++) gap = Math.min(gap, xs[i] - xs[i - 1]);
    }
    M.leafGap = gap;
  }
}
/* radial by room: one sector per room (labels.json room; "" = not set, the last sector), its angle by its node count,
   in the rooms' name order. A node stays in its hop's band inside its room's sector, on the band's ring for its RSSI
   (weaker = farther out), ordered on the ring by its parent's angle (fewer crossings). The lines still join each
   node to its parent across the sectors. M.rooms: the sectors for drawRooms() */
function layoutRooms(root) {
  const g = M.glyph, gap = LEAF_GAP * 1.5 * g, step = 105 * g, rowStep = 34 * g;
  const all = root.descendants().filter((d) => d.depth > 0);
  const by = d3.group(all, (d) => roomOf(d.n));
  const names = [...by.keys()].sort(roomCmp);
  const total = d3.sum(names, (k) => by.get(k).length + 1.5);
  let a = COR_MID + COR / 2;                 // the sectors around the circle but the hop labels' corridor at 9 o'clock
  const sec = names.map((k) => {
    const span = (2 * Math.PI - COR) * (by.get(k).length + 1.5) / total;
    const s = { name: k, a0: a, a1: a + span, n: by.get(k).length };
    a += span;
    return s;
  });
  root.x = 0; root.y = 0; root.px = 0; root.py = 0;
  // inside a hop's band the distance is the RSSI to the parent: RSSI_BANDS rings of ~12 dB (-40 .. -90 dBm, weaker =
  // farther); a ring too short for its nodes passes the weakest of them to the next ring out
  const RSSI_BANDS = 4;
  const band = (n) => (!n || n.placeholder || !has(n.rssi) ? 1
    : Math.min(RSSI_BANDS - 1, Math.floor(Math.max(0, Math.min(0.999, (-n.rssi - 40) / 50)) * RSSI_BANDS)));
  const strong = (p, q) => ((has(q.n.rssi) ? q.n.rssi : -70) - (has(p.n.rssi) ? p.n.rssi : -70))
    || String(p.n.label).localeCompare(String(q.n.label), undefined, { numeric: true });
  const around = (p, q) => ((p.parent.x || 0) - (q.parent.x || 0)) || String(p.n.label).localeCompare(String(q.n.label), undefined, { numeric: true });
  let r = step * 1.15, maxR = r;
  const bands = [];
  for (let depth = 1; depth <= root.height; depth++) {
    let rings = RSSI_BANDS;
    for (const s of sec) {
      const ds = by.get(s.name).filter((d) => d.depth === depth).sort(strong);
      const span = (s.a1 - s.a0) * 0.86, mid = (s.a0 + s.a1) / 2;
      const cap = (k) => Math.max(1, Math.floor(span * (r + k * rowStep) / gap));
      const ring = [];
      for (const d of ds) {
        let k = band(d.n);
        while ((ring[k] || []).length >= cap(k)) k++;
        (ring[k] = ring[k] || []).push(d);
      }
      ring.forEach((row, k) => {
        if (!row) return;
        row.sort(around);
        row.forEach((d, j) => { d.x = mid - span / 2 + span * (j + 0.5) / row.length; d.y = r + k * rowStep; });
      });
      rings = Math.max(rings, ring.length);
    }
    maxR = r + (rings - 1) * rowStep;
    // the hop's band: half the gap to the hop inside / outside around its rings
    bands.push({ depth, r0: r - step / 2, r1: maxR + step / 2 });
    r = maxR + step;
  }
  M.hopBands = bands;
  root.each((d) => { if (d.depth) { const aa = d.x - Math.PI / 2; d.px = Math.cos(aa) * d.y; d.py = Math.sin(aa) * d.y; } });
  M.rooms = { sec, R: maxR + rowStep };
  M.leafGap = gap;
}
/* tree by room: the radial's sectors as columns - one column per room in the rooms' name order ("" = not set, the
   last), as wide as its fullest hop needs; a hop is one band across every column, a node sits in its room's column
   in its hop's band (rows of the column's width, ordered by its parent's place: fewer crossings, then the stronger
   RSSI first). The lines still join each node to its parent across the columns. M.rooms: the columns for
   drawRooms() */
function layoutRoomCols(root) {
  const g = M.glyph, cw = 78 * g, rh = 56 * g, pad = 28 * g, bandGap = 62 * g;
  const all = root.descendants().filter((d) => d.depth > 0);
  const by = d3.group(all, (d) => roomOf(d.n));
  let x = 0;
  const sec = [...by.keys()].sort(roomCmp).map((k) => {
    const most = d3.max(d3.rollup(by.get(k), (v) => v.length, (d) => d.depth).values());
    const per = Math.max(1, Math.min(10, Math.ceil(Math.sqrt(most * 1.2))));
    const s = { name: k, n: by.get(k).length, per, x0: x, x1: x + per * cw + pad };
    x = s.x1;
    return s;
  });
  root.px = x / 2; root.py = 0;
  // the root alone (its subtree collapsed, nothing joined yet): no column to draw (M.rooms stays null)
  if (!sec.length) { root.x = root.y = 0; M.leafGap = cw; return; }
  const y0 = 104 * g;
  const order = (p, q) => (p.parent.px - q.parent.px) || ((has(q.n.rssi) ? q.n.rssi : -70) - (has(p.n.rssi) ? p.n.rssi : -70))
    || String(p.n.label).localeCompare(String(q.n.label), undefined, { numeric: true });
  let y = y0 + rh * 0.55;
  for (let depth = 1; depth <= root.height; depth++) {
    let rows = 1;
    for (const s of sec) {
      const ds = by.get(s.name).filter((d) => d.depth === depth).sort(order);
      ds.forEach((d, j) => {
        const row = Math.floor(j / s.per), inRow = Math.min(s.per, ds.length - row * s.per);
        d.px = (s.x0 + s.x1) / 2 + ((j % s.per) - (inRow - 1) / 2) * cw; d.py = y + row * rh;
      });
      rows = Math.max(rows, Math.ceil(ds.length / s.per));
    }
    y += rows * rh + bandGap;
  }
  root.each((d) => { d.x = d.px; d.y = d.py; });
  M.rooms = { sec, cols: true, y0, y1: y - bandGap };
  M.leafGap = cw;
}
function drawRooms() {
  const rm = M.rooms;
  const sec = rm ? rm.sec : [];
  if (rm && rm.cols) {
    // a column per room, its name over it (at two heights by turns: the names of narrow columns side by side)
    sec.forEach((s, i) => {
      s.d = `M${s.x0},${rm.y0}H${s.x1}V${rm.y1}H${s.x0}Z`; s.edge = [s.x0, rm.y0, s.x0, rm.y1];
      s.lx = (s.x0 + s.x1) / 2; s.ly = rm.y0; s.left = s.right = false; s.dy = i % 2 ? '-2em' : '-0.7em';
    });
  } else if (rm) {
    const R = rm.R + 24 * M.glyph, arc = d3.arc().innerRadius(0).outerRadius(R);
    for (const s of sec) {
      const m = (s.a0 + s.a1) / 2 - Math.PI / 2, e = s.a0 - Math.PI / 2;
      s.d = arc({ startAngle: s.a0, endAngle: s.a1 }); s.edge = [0, 0, Math.cos(e) * R, Math.sin(e) * R];
      s.lx = Math.cos(m) * (R + 18); s.ly = Math.sin(m) * (R + 18); s.left = Math.cos(m) < -0.2; s.right = Math.cos(m) > 0.2; s.dy = '0.35em';
    }
  }
  const ws = gRooms.selectAll('path.room-sec').data(sec, (s) => s.name);
  ws.exit().remove();
  ws.enter().append('path').merge(ws)
    .attr('class', (s, i) => 'room-sec' + (i % 2 ? ' alt' : '') + (s.name ? '' : ' none'))
    .attr('d', (s) => s.d);
  // the lines between the rooms (the columns: none before the first)
  const bs = gRooms.selectAll('line.room-edge').data(sec.length > 1 ? (rm.cols ? sec.slice(1) : sec) : [], (s) => s.name);
  bs.exit().remove();
  bs.enter().append('line').attr('class', 'room-edge').merge(bs)
    .attr('x1', (s) => s.edge[0]).attr('y1', (s) => s.edge[1]).attr('x2', (s) => s.edge[2]).attr('y2', (s) => s.edge[3]);
  const ls = gRooms.selectAll('g.room-lbl').data(sec, (s) => s.name);
  ls.exit().remove();
  const le = ls.enter().append('g').attr('class', 'room-lbl');
  le.append('text');
  le.merge(ls).select('text')
    .attr('text-anchor', (s) => (s.left ? 'end' : s.right ? 'start' : 'middle'))
    .attr('dy', (s) => s.dy)
    .text((s) => `${s.name || t('map.room_none')} · ${s.n}`);
}
/* Hop guides (the topology only: on the floor plan distance is physical): a band per hop with dashed boundaries, its
   nodes wholly inside, "hop N" inside the band where no node is. Radial (also by room: its sectors share the centre):
   the layout's bands (M.hopBands), the labels in the corridor at 9 o'clock. Tree (also by room: the bands are the
   column rows): the bands from the rows drawn, boundaries half way between two rows, the labels in a gutter left of
   the nodes (kept in the fit: bboxOf). A level without a node drawn (collapsed, focused away) gets none. The labels
   over the nodes on a chip (they are where no node is; the chip keeps them readable over a line) */
function drawHops() {
  const ns = mapCache.nodes, root = mapCache.root;
  if (!root || !gHops) return;
  // the hop of a depth: the view root's own (a focused subtree), -1 under the virtual top (several trees: depth 1 = hop 0)
  const off = root.data.virtual ? -1 : has(root.n.hop) && root.n.hop >= 0 ? root.n.hop : 0;
  const ls = Math.max(1, glyphScale(curK)) / curK;          // a label's scale: screen pixels
  const drawn = new Set(ns.filter((d) => d.depth > 0).map((d) => d.depth));
  let rings = [], bands = [], lv = [];
  M.hopX = null; M.hopOuter = null;
  if (M.layout === 'radial' && M.hopBands) {
    const bs = M.hopBands.filter((b) => drawn.has(b.depth));
    bands = bs.map((b, i) => ({ depth: b.depth, alt: i % 2, d: d3.arc()({ innerRadius: b.r0, outerRadius: b.r1, startAngle: 0, endAngle: 2 * Math.PI }) }));
    rings = bs.map((b) => ({ id: 'i' + b.depth, r: b.r0 }));
    if (bs.length) rings.push({ id: 'o', r: bs[bs.length - 1].r1 });
    lv = bs.map((b) => ({ depth: b.depth, hop: b.depth + off, lx: -(b.r0 + b.r1) / 2, ly: 0, anchor: 'middle', dx: 0, r0: b.r0, r1: b.r1 }));
    if (bs.length) M.hopOuter = bs[bs.length - 1].r1;
  } else if (M.layout !== 'radial') {
    const rows = [...d3.group(ns.filter((d) => d.depth > 0), (d) => d.depth)].sort((a, b) => a[0] - b[0])
      .map(([depth, ds]) => ({ depth, y0: d3.min(ds, (d) => d.py), y1: d3.max(ds, (d) => d.py) }));
    if (rows.length) {
      const cols = M.rooms && M.rooms.cols;
      const left = cols ? M.rooms.sec[0].x0 : d3.min(ns, (d) => d.px) - 30 * M.glyph;
      const right = cols ? M.rooms.sec[M.rooms.sec.length - 1].x1 : d3.max(ns, (d) => d.px) + 40 * M.glyph;
      const x0 = left - HOP_GUTTER * ls;
      M.hopX = left;
      rows.forEach((v, i) => {
        const prev = i ? rows[i - 1].y1 : root.data.virtual ? v.y0 - 118 * M.glyph : root.py;
        const top = (prev + v.y0) / 2;
        const next = i + 1 < rows.length ? rows[i + 1].y0 : v.y1 + (v.y0 - top) * 2;
        const bot = i + 1 < rows.length ? (v.y1 + next) / 2 : v.y1 + (v.y0 - top);
        bands.push({ depth: v.depth, alt: i % 2, x: x0, y: top, w: right - x0, h: Math.max(0, bot - top) });
        lv.push({ depth: v.depth, hop: v.depth + off, lx: left, ly: (v.y0 + v.y1) / 2, anchor: 'end', dx: -8, top, bot });
      });
      rings = bands.map((b) => ({ id: 'i' + b.depth, x1: b.x, x2: b.x + b.w, y: b.y }));
      const lb = bands[bands.length - 1];
      rings.push({ id: 'o', x1: lb.x, x2: lb.x + lb.w, y: lb.y + lb.h });
    }
  }
  const radial = M.layout === 'radial';
  const bsel = gHops.selectAll('.hop-band').data(bands, (d) => (radial ? 'r' : 't') + d.depth);
  bsel.exit().remove();
  bsel.enter().append(radial ? 'path' : 'rect').merge(bsel).attr('class', (d) => 'hop-band' + (d.alt ? ' alt' : ''))
    .attr('d', (d) => d.d || null).attr('x', (d) => (radial ? null : d.x)).attr('y', (d) => (radial ? null : d.y))
    .attr('width', (d) => (radial ? null : d.w)).attr('height', (d) => (radial ? null : d.h));
  const cs = gHops.selectAll('circle.hop-ring').data(radial ? rings : [], (d) => d.id);
  cs.exit().remove();
  cs.enter().append('circle').attr('class', 'hop-ring').merge(cs).attr('r', (d) => d.r);
  const ss = gHops.selectAll('line.hop-sep').data(radial ? [] : rings, (d) => d.id);
  ss.exit().remove();
  ss.enter().append('line').attr('class', 'hop-sep').merge(ss)
    .attr('x1', (d) => d.x1).attr('x2', (d) => d.x2).attr('y1', (d) => d.y).attr('y2', (d) => d.y);
  /* the chips: the first of a few places inside the band that covers no node icon, no node name shown and no chip
     placed; none (a band thinner than the chip on screen at a far zoom, a crowded spot): that hop's chip hidden */
  const obst = hopObstacles(ns), placed = [], k = curK;
  for (const d of lv) {
    d.hide = true;
    for (const txt of [`hop ${d.hop}`, String(d.hop)]) {      // the short form when the long one does not fit
      d.txt = txt; d.w = 7 * txt.length + 8;
      const hw = d.w / 2 * ls, hh = 8 * ls, m = 3 / k;
      let tries = [];
      if (radial) {
        const room = (d.r1 - d.r0) / 2 - hw - m;           // the centre's play along the radius, inside the band
        if (room >= 0) tries = [0, 0.5, -0.5, 1, -1].map((f) => [-((d.r0 + d.r1) / 2 + f * room), 0]);
      } else {
        const room = (d.bot - d.top) / 2 - hh - m, cx = d.lx + (d.dx - d.w / 2) * ls;
        if (room >= 0) tries = [0, -0.6, 0.6, -1, 1].map((f) => [cx, (d.top + d.bot) / 2 + f * room]);
      }
      for (const [cx, cy] of tries) {
        const bx = { x: cx - hw - m, X: cx + hw + m, y: cy - hh - m, Y: cy + hh + m };
        if (obst.some((o) => o.x < bx.X && o.X > bx.x && o.y < bx.Y && o.Y > bx.y)) continue;
        if (placed.some((o) => o.x < bx.X && o.X > bx.x && o.y < bx.Y && o.Y > bx.y)) continue;
        d.hide = false; d.cx = cx; d.cy = cy; placed.push(bx);
        break;
      }
      if (!d.hide) break;
    }
  }
  M.hopLv = lv;
  const L = gHopLbl.selectAll('g.hop-lbl').data(lv, (d) => d.depth);
  L.exit().remove();
  const le = L.enter().append('g').attr('class', 'hop-lbl');
  le.append('rect').attr('height', 16).attr('y', -8).attr('rx', 3);
  le.append('text').attr('dy', '0.35em');
  const la = le.merge(L).attr('display', (d) => (d.hide ? 'none' : null))
    .attr('transform', (d) => (d.hide ? null : `translate(${d.cx},${d.cy}) scale(${ls})`));
  M.hopBoxes = [];                 // the chips shown on screen (the overlay's pixels, centred): its chips keep off them
  const sc = Math.max(1, glyphScale(curK));
  la.each(function (d) {
    const el = d3.select(this);
    el.select('rect').attr('x', -d.w / 2).attr('width', d.w);
    el.select('text').attr('x', -d.w / 2 + 4).text(d.txt);
    if (!d.hide) M.hopBoxes.push({ X: d.cx * curK, Y: d.cy * curK, w: d.w * sc, h: 16 * sc });
  });
}
/* what a hop chip must not cover (layout units, boxes): every node icon, and every node name shown at this zoom (the
   rules of applyLod and the CSS: a far zoom hides the deeper / leaf names unless kept; a focused node's name is on
   its card) */
function hopObstacles(ns) {
  const k = curK, gs = glyphScale(k), s = gs / k;
  const lod = k < 0.42 ? 'min' : k < 0.72 ? 'low' : k < 1.0 ? 'mid' : 'high';
  const leafOff = (M.leafGap || 99) * k < (M.layout === 'radial' && !M.rooms ? 15 : 38) * gs;
  const out = [];
  for (const d of ns) {
    const r = (d.r + 2) * s;
    out.push({ x: d.px - r, X: d.px + r, y: d.py - r, Y: d.py + r });
    const keep = keepSet.has(d.data.mac), near = d.depth <= 2 || d.n.placeholder;
    if (isHidden(d.n) || M.fset.includes(d.data.mac) || (lod === 'min' && !near && !keep) || (leafOff && !d.hasKids && !keep)) continue;
    const tw = [...String(mapText(d.n) || '')].reduce((a, c) => a + (c.codePointAt(0) > 0x2e80 ? 12 : 7.2), 0) * s;
    if (d.radLeaf) {                      // along its spoke, outwards
      const a = d.x - Math.PI / 2, ux = Math.cos(a), uy = Math.sin(a), r0 = (d.r + 6) * s, h = 7 * s;
      const x1 = d.px + ux * r0, y1 = d.py + uy * r0, x2 = d.px + ux * (r0 + tw), y2 = d.py + uy * (r0 + tw);
      out.push({ x: Math.min(x1, x2) - h, X: Math.max(x1, x2) + h, y: Math.min(y1, y2) - h, Y: Math.max(y1, y2) + h });
    } else {
      const cy = d.py + (d.lblUp ? -(d.r + 21) : d.r + 9) * s;
      out.push({ x: d.px - tw / 2, X: d.px + tw / 2, y: cy - 8 * s, Y: cy + 8 * s });
    }
  }
  return out;
}
const HOP_GUTTER = 70;            // tree: the screen pixels left of the nodes kept for the hop labels
function linkPath(d) {
  if (M.layout === 'radial') {
    // the root sits at the centre: its lines leave towards each child (a curve bent at the root's own angle would
    // send every line out of one side first)
    const src = d.source.y > 0.5 ? d.source : { x: d.target.x, y: 0 };
    return d3.linkRadial().angle((p) => p.x).radius((p) => p.y)({ source: src, target: d.target });
  }
  const sy = d.source.py, ty = d.target.py, my = (sy + ty) / 2;
  return `M${d.source.px},${sy}C${d.source.px},${my} ${d.target.px},${my} ${d.target.px},${ty}`;
}
function nodeClass(d) {
  const n = d.n;
  let c = 'node ' + (n.status || '');
  c += d.hasKids ? ' relay' : ' leaf';
  if (d.depth <= 2 || n.placeholder) c += ' near';
  if (n.placeholder) c += ' placeholder';
  if (n.is_root) c += ' root';
  if (M.selected === n.mac) c += ' selected';
  else if (M.fset.includes(n.mac)) c += ' focused';
  if (keepSet.has(d.data.mac)) c += ' keep';
  if (invSet.has(d.data.mac)) c += ' inv';
  if (d.radLeaf) c += ' radleaf';
  if (filtering()) c += isHit(n) ? ' match' : ' faded';
  if (isHidden(n)) c += ' ghide';
  if (d.hiddenLeaves || d.collapsedN) c += ' expandable';
  if (n.monitor_only) c += ' monitor';
  if (diffMarks && diffMarks.has(n.mac)) c += ' df-' + diffMarks.get(n.mac);
  if (drag && drag.active) c += drag.valid.has(n.mac) ? ' drop-ok' : n.mac === drag.mac ? ' drag-src' : ' drop-no';
  return c;
}
// the nodes whose labels show at any zoom: the selected one and its path up to the root, the search / group hits
let keepSet = new Set();
// while a node is selected: the nodes of its lines and its candidates (not dimmed)
let invSet = new Set();
// Compare (diff.js) "Show on map": the nodes that changed between a past state and now, marked until cleared
let diffMarks = null;
export function setDiffMarks(marks, label) {
  diffMarks = marks && marks.size ? marks : null;
  $('#diffChip').hidden = !diffMarks;
  if (diffMarks) $('#diffLabel').textContent = t('diff.map_chip', { n: diffMarks.size, what: label || '' });
  if (gNodes) gNodes.selectAll('g.node').attr('class', nodeClass);
}
function renderMap() {
  if (!visible() || !S.state) return;
  if (drag && drag.active) return;       // no re-layout under the pointer while a node is dragged
  const root = buildHierarchy();
  layoutTree(root);
  drawRooms();
  svg.classed('rooms', !!M.rooms);
  const ns = root.descendants().filter((d) => !d.data.virtual);
  const byMac0 = new Map(ns.map((d) => [d.data.mac, d]));
  const hl = selEdges(byMac0) || new Set();
  const links = root.links().filter((l) => !l.source.data.virtual && !(hideHop1 && isHop1Edge(l) && !hl.has(l.target.data.mac)));
  const dur = (S.reduced || ns.length > 120) ? 0 : 250;
  const q = filtering();
  keepSet = new Set();
  // the focused nodes (a node gone from the state drops out; one hidden by a collapse stays in the set, not drawn)
  if (M.fset.length > 1 && M.fset.some((m) => !S.state.nodes[m])) {
    M.fset = M.fset.filter((m) => S.state.nodes[m]);
    if (!M.fset.includes(M.selected)) {
      const next = M.fset[M.fset.length - 1] || null;
      M.selected = next;
      queueMicrotask(() => { if (next && M.selected === next) setPrimary(next); else if (!M.fset.length) closeNode(); });
    }
  }
  M.fset = M.fset.filter((m) => m === M.selected || S.state.nodes[m]);   // (one selected node: kept as before)
  const fds = M.fset.map((m) => byMac0.get(m)).filter(Boolean);
  for (const sd of fds) for (const a of sd.ancestors()) keepSet.add(a.data.mac);
  if (q) for (const d of ns) if (isHit(d.n)) keepSet.add(d.data.mac);
  // the focused nodes' candidates (their labels kept), and what stays bright while any is focused
  invSet = new Set();
  const candSet = new Set();
  for (const sd of fds) {
    for (const nb of neighborsOf(sd.n)) { const x = nbrTarget(nb, byMac0); if (x && x !== sd) candSet.add(x.data.mac); }
    for (const c of sd.children || []) invSet.add(c.data.mac);
  }
  for (const m of [...keepSet, ...candSet]) { keepSet.add(m); invSet.add(m); }
  svg.classed('sel-on', fds.length > 0);
  // a radial leaf's label runs outwards along its spoke (readable however many leaves share the ring)
  for (const d of ns) d.radLeaf = M.layout === 'radial' && !M.rooms && !d.children && d.depth > 0 && !d.n.placeholder;
  // radial: a node just above the hop labels' corridor (clockwise past it) names itself above its icon, not into it
  for (const d of ns) { const a = d.x - (COR_MID + COR / 2); d.lblUp = M.layout === 'radial' && !d.radLeaf && d.depth > 0 && a >= 0 && a < 0.35; }

  const lsel = gLinks.selectAll('path.link').data(links, (d) => d.target.data.mac);
  lsel.exit().remove();
  const lent = lsel.enter().append('path').attr('d', linkPath);
  lent.append('title');
  const lall = lent.merge(lsel);
  lall.attr('class', (d) => {
    const n = d.target.n;
    return 'link ' + (n.band || 'unknown') + (n.status !== 'online' ? ' dim' : '') + (d.target.hasKids ? '' : ' leaf-edge')
      + ((q && !(isHit(n) || isHit(d.source.n))) || isHidden(n) ? ' faded' : '') + (hl.has(d.target.data.mac) ? ' hl' : '') + (hovSet.has(d.target.data.mac) ? ' hov' : '');
  }).style('--lw', (d) => (1.2 + Math.sqrt(Math.min(d.target.n.ch_seen || 0, 24)) * 0.8) * M.glyph);
  if (hl.size) lall.filter('.hl').raise();
  (dur ? lall.transition().duration(dur) : lall).attr('d', linkPath);
  lall.select('title').text((d) => `${d.target.n.label} ← ${d.source.n.label}\nRSSI ${fmtNum(d.target.n.rssi)} dBm · SNR ${fmtNum(d.target.n.snr)}`);

  const sel = gNodes.selectAll('g.node').data(ns, (d) => d.data.mac);
  sel.exit().remove();
  const ent = sel.enter().append('g').attr('class', 'node')
    .call(dragBehavior())
    .on('click', (e, d) => { e.stopPropagation(); onNodeClick(d, e); })
    .on('dblclick', (e, d) => { e.stopPropagation(); if (d.hasKids) collapseSubtree(d.data.mac); })
    .on('mouseenter', function (e, d) { d3.select(this).raise(); showTip(e, d.n); hoverPath(d); }).on('mousemove', (e) => moveTip(e))
    .on('mouseleave', () => { hideTip(); hoverPath(null); });
  // (a hovered node's candidates: hoverPath starts the intent delay, a leave clears them at once)
  ent.append('circle').attr('class', 'hit');
  ent.append('circle').attr('class', 'ring');
  ent.append('circle').attr('class', 'body');
  ent.append('circle').attr('class', 'core');
  ent.append('circle').attr('class', 'rpip').attr('r', 3.2);
  ent.append('circle').attr('class', 'gdot').attr('r', 4);
  ent.append('text').attr('class', 'lbl').attr('text-anchor', 'middle');
  ent.append('text').attr('class', 'sub').attr('text-anchor', 'middle');
  const bd = ent.append('g').attr('class', 'badge').on('click', (e, d) => { e.stopPropagation(); onBadgeClick(d); });
  bd.append('circle').attr('class', 'bhit').attr('r', 14);
  bd.append('rect').attr('height', 16).attr('y', -8);
  bd.append('text').attr('y', 3.5).attr('text-anchor', 'middle');

  const all = ent.merge(sel);
  all.attr('class', nodeClass);
  all.select('.hit').attr('r', (d) => Math.max(14, d.r + 5));
  all.select('.ring').attr('r', (d) => d.r + 4);
  all.select('.body').attr('r', (d) => d.r);
  all.select('.core').attr('r', (d) => Math.max(3, d.r * 0.32));
  // the RSSI pip: on the rim towards the parent drawn (straight up without one), the colour of the node's RSSI band
  all.select('.rpip')
    .attr('display', (d) => (d.n.placeholder || d.n.is_root || !has(d.n.rssi) ? 'none' : null))
    .attr('class', (d) => 'rpip ' + (d.n.band || band(d.n.rssi)))
    .each(function (d) {
      const p = d.parent && !d.parent.data.virtual ? d.parent : null;
      const a = p ? Math.atan2(p.py - d.py, p.px - d.px) : -Math.PI / 2;
      d3.select(this).attr('cx', Math.cos(a) * (d.r + 1.5)).attr('cy', Math.sin(a) * (d.r + 1.5));
    });
  // the first group's colour as a dot at the top left (the tooltip lists them all)
  all.select('.gdot')
    .attr('display', (d) => ((d.n.groups || []).length ? null : 'none'))
    .attr('cx', (d) => -d.r * 0.75 - 2).attr('cy', (d) => -d.r * 0.75 - 2)
    .attr('style', (d) => ((d.n.groups || []).length ? '--gh:' + groupHue(d.n.groups[0]) : null));
  all.select('text.lbl').each(function (d) {
    const el = d3.select(this);
    if (!d.radLeaf) { el.attr('transform', null).attr('x', 0).attr('y', d.lblUp ? -(d.r + 17) : d.r + 13).attr('dy', null).attr('text-anchor', 'middle'); return; }
    const deg = (d.x - Math.PI / 2) * 180 / Math.PI, flip = Math.cos(d.x - Math.PI / 2) < 0;
    el.attr('transform', `rotate(${flip ? deg + 180 : deg})`).attr('x', flip ? -(d.r + 6) : d.r + 6).attr('y', 0)
      .attr('dy', '0.35em').attr('text-anchor', flip ? 'end' : 'start');
  }).text((d) => mapText(d.n));
  all.select('text.sub').attr('y', (d) => (d.lblUp ? -(d.r + 5) : d.r + 25)).text((d) => mapSub(d.n));
  const btxt = (d) => d.collapsedN ? `+${d.collapsedN}` : `${d.hiddenLeaves}`;
  all.select('.badge')
    .attr('class', (d) => 'badge' + (d.collapsedN ? ' collapsed' : d.hiddenLeaves ? ' leafcount' : ''))
    .attr('display', (d) => (d.collapsedN || d.hiddenLeaves) ? null : 'none')
    .attr('transform', (d) => `translate(${d.r * 0.75 + 4},${-d.r * 0.75 - 4})`);
  all.select('.badge text').text(btxt);
  all.select('.badge rect').attr('width', (d) => 10 + 6.5 * btxt(d).length).attr('x', (d) => -(10 + 6.5 * btxt(d).length) / 2);
  // the focused nodes over the rest (the primary last), a hovered one over that (its label too)
  all.filter((d) => M.fset.includes(d.data.mac) && d.data.mac !== M.selected).raise();
  all.filter((d) => d.data.mac === M.selected).raise();
  if (hovMac) all.filter((d) => d.data.mac === hovMac).raise();
  mapCache = { nodes: ns, byMac: byMac0, root };
  placeNodes();
  applyLod(curK);
  $('#cntNodes').textContent = Object.values(S.state.nodes).filter((n) => !n.placeholder).length;
  const fchip = $('#focusChip');
  if (M.focus && S.state.nodes[M.focus]) { fchip.hidden = false; $('#focusLabel').textContent = S.state.nodes[M.focus].label; } else fchip.hidden = true;

  if (!ns.length) return;
  const sig = M.layout + (roomsOn() ? 'R' : '') + '|' + (M.focus || '') + '|' + ns.map((d) => d.data.mac + '>' + (d.parent ? d.parent.data.mac : '')).sort().join(',');
  if (sig !== M.topoSig) {
    const first = !M.topoSig;
    M.topoSig = sig;
    if (first) fitMap(null, 0, null, 0, roomsOn() ? K_MIN : M.fitMin);
    else if (M._fitNext || Date.now() - M.userZoomAt > 30000) { M._fitNext = false; setTimeout(() => fitMap(null, 300, null, 0, roomsOn() ? K_MIN : M.fitMin), dur + 20); }
  }
}
function bboxOf(arr, k, whole) {
  const b = { x: Infinity, y: Infinity, X: -Infinity, Y: -Infinity };
  const s = glyphScale(k) / k;
  for (const d of arr) {
    const r = (d.r + 6) * s, lab = 34 * s, lw = (d.radLeaf ? 20 : 40 * M.glyph) * s;
    b.x = Math.min(b.x, d.px - Math.max(r, lw)); b.X = Math.max(b.X, d.px + Math.max(r, lw));
    b.y = Math.min(b.y, d.py - r - 10 * s); b.Y = Math.max(b.Y, d.py + r + (d.radLeaf ? 10 * s : lab));
  }
  if (whole && M.hopLv && M.hopLv.length) {     // the hop labels (drawHops): their places, at this zoom's chip size
    const ls = Math.max(1, glyphScale(k)) / k;
    if (M.layout === 'radial' && M.hopOuter) {           // the corridor at 9 o'clock out to the outer ring (and its
      // mirror: the rings stay centred on the root, a one-sided tree is not cut on the other side)
      b.x = Math.min(b.x, -M.hopOuter - 4 / k); b.X = Math.max(b.X, M.hopOuter + 4 / k);
      b.y = Math.min(b.y, -10 * ls); b.Y = Math.max(b.Y, 10 * ls);
    } else if (M.hopX !== null && M.hopX !== undefined) {
      b.x = Math.min(b.x, M.hopX - (HOP_GUTTER + 4) * ls);
    }
  }
  if (whole && M.rooms && M.rooms.cols && M.rooms.sec.length) {       // the columns, the room names over them
    const sec = M.rooms.sec, lab = 46 * Math.max(1, glyphScale(k)) / k;
    b.x = Math.min(b.x, sec[0].x0); b.X = Math.max(b.X, sec[sec.length - 1].x1);
    b.y = Math.min(b.y, M.rooms.y0 - lab); b.Y = Math.max(b.Y, M.rooms.y1);
  } else if (whole && M.rooms) {        // the room names around the sectors
    const R = M.rooms.R + 24 * M.glyph + 18 + 90 * Math.max(1, glyphScale(k)) / k;
    b.x = Math.min(b.x, -R); b.X = Math.max(b.X, R); b.y = Math.min(b.y, -R * 0.8); b.Y = Math.max(b.Y, R * 0.8);
  }
  return b;
}
// kMin: the Fit button may zoom out until the whole tree shows (K_MIN); an automatic fit stops at K_AUTO
function fitMap(macs, dur, kCap, tries, kMin) {
  if (!visible()) return;
  const arr = mapCache.nodes.filter((d) => !macs || macs.has(d.data.mac));
  const sw = svg.node().clientWidth, sh = svg.node().clientHeight;
  if (!arr.length) return;
  if (!sw || !sh) { if ((tries || 0) < 20) setTimeout(() => fitMap(macs, dur, kCap, (tries || 0) + 1, kMin), 250); return; }
  let k = 1;
  for (let i = 0; i < 3; i++) {
    const b = bboxOf(arr, k, !macs);
    k = Math.min(sw / (b.X - b.x + 24), sh / (b.Y - b.y + 24));
    k = Math.max(kMin || (roomsOn() ? K_MIN : M.fitMin), Math.min(kCap || K_MAX, k));
  }
  const b = bboxOf(arr, k, !macs);
  const bw = b.X - b.x, bh = b.Y - b.y;
  let tx = sw / 2 - k * (b.x + bw / 2);
  if (bw * k > sw) {
    const anchor = arr.find((d) => d.depth === 0) || arr[0];
    tx = sw / 2 - k * anchor.px;
  }
  let ty = sh / 2 - k * (b.y + bh / 2);
  if (bh * k > sh) ty = 16 - k * b.y;
  const tr = d3.zoomIdentity.translate(tx, ty).scale(k);
  if (dur && !S.reduced) svg.transition().duration(dur).call(zoom.transform, tr); else svg.call(zoom.transform, tr);
}
function centerOn(mac, minK) {
  const d = mapCache.byMac.get(mac);
  if (!d) return;
  const k = Math.max(d3.zoomTransform(svg.node()).k, minK || 1);
  const sw = svg.node().clientWidth, sh = svg.node().clientHeight;
  const tr = d3.zoomIdentity.translate(sw / 2 - k * d.px, sh / 2 - k * d.py).scale(k);
  if (S.reduced) svg.call(zoom.transform, tr); else svg.transition().duration(350).call(zoom.transform, tr);
}
function subtreeSet(mac) {
  const sub = findSubtree(S.state.tree, mac); const set = new Set();
  if (sub) (function w(x) { set.add(x.mac); for (const c of x.children) w(c); })(sub);
  return set;
}
function expandRelay(mac, fit) {
  M.collapsed.delete(mac); M.expanded.add(mac);
  renderMap();
  if (fit) {
    const set = subtreeSet(mac); const d = mapCache.byMac.get(mac);
    if (d && d.parent) set.add(d.parent.data.mac);
    fitMap(set, 300, 1.2); M.userZoomAt = Date.now();
  }
}
function collapseSubtree(mac) {
  if (M.collapsed.has(mac)) { M.collapsed.delete(mac); M.expanded.add(mac); } else { M.collapsed.add(mac); M.expanded.delete(mac); }
  M._fitNext = true; renderMap();
}
function onNodeClick(d, e) {
  const mac = d.data.mac;
  if (e && (e.ctrlKey || e.metaKey || e.shiftKey)) { toggleFocus(mac); return; }
  if (d.hasKids && (d.collapsedN || d.hiddenLeaves)) { M.selected = mac; expandRelay(mac, true); selectNode(mac, false); return; }
  selectNode(mac, false);
}
function onBadgeClick(d) {
  if (d.collapsedN || d.hiddenLeaves) expandRelay(d.data.mac, true); else collapseSubtree(d.data.mac);
}
function focusOn(mac) {
  const n = S.state.nodes[mac];
  if (!n) return;
  let sub = findSubtree(S.state.tree, mac);
  if (!sub || !sub.children.length) {
    // a node without children: its parent's subtree (the node and its siblings), the parent's own when it has one
    const par = n.parent && S.state.nodes[n.parent];
    sub = par ? findSubtree(S.state.tree, n.parent) : null;
    if (!sub || !sub.children.length) { toast(t('map.no_subtree', { label: n.label })); return; }
    toast(t('map.focus_parent', { label: n.label, parent: par.label }));
    mac = n.parent;
  }
  M.focus = mac; M._fitNext = true; M.userZoomAt = 0; renderMap();
}
export function showTip(e, n) {
  const tip = $('#tooltip');
  tip.innerHTML = `<b>${esc(n.label)}</b> <span class="st ${n.status}">${esc(stLabel(n.status))}</span>
    <div class="kvs">
      <span>MAC</span><span class="mono">${esc(n.mac.startsWith('ph:') ? (n.macs.ap || 'root') : n.mac)}</span>
      <span>${esc(t('tip.hop_path'))}</span><span>${fmtNum(n.hop)}${n.path ? ' · ' + esc(n.path) : n.path === '' ? ' · root' : ''}</span>
      ${has(n.rssi) ? `<span>${has(n.snr) ? 'RSSI / SNR' : 'RSSI'}</span><span>${n.rssi}${has(n.snr) ? ' / ' + n.snr : ' dBm'}</span>` : ''}
      <span>${esc(t('tip.kids'))}</span><span>${esc(has(n.kids) ? t('tip.kids_val', { r: n.kids, s: n.ch_seen }) : t('field.seen', { n: n.ch_seen }))}</span>
      ${n.ver ? `<span>${esc(t('tip.version'))}</span><span>${esc(n.ver)}</span>` : ''}
      ${n.placeholder ? '' : `<span>Canopy</span><span>${esc(canopyText(n))}</span>`}
      <span>${esc(t('tip.last_seen'))}</span><span>${has(n.age) ? esc(t('common.ago', { t: fmtAge(n.age) })) : esc(t('common.never'))}</span>
      ${roomText(n) ? `<span>${esc(t(roomOf(n) ? 'lbl.room' : 'tip.location'))}</span><span>${esc(roomText(n))}</span>` : ''}
      ${(n.groups || []).length ? `<span>${esc(t('lbl.groups'))}</span><span>${esc(n.groups.join(', '))}</span>` : ''}
    </div>`;
  tip.hidden = false; moveTip(e);
}
export function moveTip(e) {
  const tip = $('#tooltip'), wrap = $('#mapWrap').getBoundingClientRect();
  let x = e.clientX - wrap.left + 14, y = e.clientY - wrap.top + 14;
  if (x + tip.offsetWidth > wrap.width - 8) x = e.clientX - wrap.left - tip.offsetWidth - 14;
  if (y + tip.offsetHeight > wrap.height - 8) y = e.clientY - wrap.top - tip.offsetHeight - 14;
  tip.style.left = x + 'px'; tip.style.top = y + 'px';
}
export function hideTip() { $('#tooltip').hidden = true; }
// a hovered node: its lines up to the root in their RSSI colours (the faint dashes say nothing of the link)
let hovSet = new Set(), hovMac = null;    // (kept across a re-render while the pointer stays on the node)
/* a hovered node's parent candidates, lighter than a focused node's: after HOVER_MS on it (a sweep across the map
   draws nothing), gone at once on leave; from the state's neighbors (no request) */
let hovPrev = null, hovTimer = 0;
const HOVER_MS = 150;
function hoverPath(d) {
  hovSet = new Set();
  hovMac = d ? d.data.mac : null;
  clearTimeout(hovTimer);
  if (hovPrev && hovPrev !== hovMac) { hovPrev = null; drawSel(); }
  if (d && !(drag && drag.active)) hovTimer = setTimeout(() => { if (hovMac === d.data.mac) { hovPrev = hovMac; drawSel(); } }, HOVER_MS);
  if (d) for (const a of d.ancestors()) if (a.parent) hovSet.add(a.data.mac);
  gLinks.selectAll('path.link').classed('hov', (l) => hovSet.has(l.target.data.mac));
}

// ---------------------------------------------------------------- neighbours
// GET /api/state may give a node `neighbors` [{bssid, node, rssi, hop, score}] (the APs its last scan heard; node: the
// node key of that relay / root when known) and `neighbors_ts`. The selected node's: a coloured line with its RSSI to each
// one on the map, apart from the tree's lines; nothing without the field.
export const neighborsOf = (n) => (n && Array.isArray(n.neighbors) ? n.neighbors : []);
function nbrTarget(nb, byMac) {
  byMac = byMac || mapCache.byMac;
  if (nb.node && byMac.has(nb.node)) return byMac.get(nb.node);
  const b = String(nb.bssid || '').toLowerCase();
  if (!b) return null;
  for (const d of byMac.values()) if (d.n.macs && d.n.macs.ap === b) return d;
  return null;
}
/* the focused nodes' overlay (overlay.js, in the top layer gTop): a ring and a card each, a line to each candidate drawn
   (a candidate in a collapsed subtree or behind a leaf badge: none) with its RSSI on a chip; the hovered node's
   candidates lighter. Again at each zoom step: the chips keep clear of the icons at their size on screen */
function candsFor(s, gs) {
  const out = [];
  for (const nb of neighborsOf(s.n)) {
    const d = nbrTarget(nb);
    if (!d || d === s || out.some((c) => c.id === d.data.mac)) continue;
    out.push({ id: d.data.mac, x: d.px, y: d.py, rs: d.r * gs, rssi: nb.rssi, cur: s.parent === d });
  }
  return out;
}
function drawSel() {
  if (!gTop) return;
  const fds = M.fset.map((m) => mapCache.byMac.get(m)).filter(Boolean);
  const hd = hovPrev && mapCache.byMac.get(hovPrev);
  if (!fds.length && !hd) { drawOverlay(gTop, {}); return; }
  if (!svg.node().clientWidth) return;      // hidden (the floor plan is shown): no placement against an empty viewport
  const gs = glyphScale(curK);
  drawOverlay(gTop, {
    k: curK, view: viewOf(svg.node(), d3.zoomTransform(svg.node())),
    sels: fds.map((s) => ({ id: s.data.mac, x: s.px, y: s.py, rs: s.r * gs, text: mapText(s.n), sub: mapSub(s.n),
      primary: s.data.mac === M.selected, cands: candsFor(s, gs) })),
    hover: hd ? { id: hd.data.mac, x: hd.px, y: hd.py, rs: hd.r * gs, cands: candsFor(hd, gs) } : null,
    obst: mapCache.nodes.map((d) => ({ x: d.px, y: d.py, rs: d.r * gs })),
    boxes: M.hopBoxes || [],
  });
}

// ---------------------------------------------------------------- drag a node onto a new parent
// Drop targets: a relay or the root (a node with a SoftAP MAC), not the node's own subtree, not its parent now. The
// server plans the move (POST /api/node/<mac>/parent dry_run) and answers 501 where the root's firmware has no command
// (AT+CANOPYPARENT: an ATCMD root) or the node's no parent control (its node info's caps bit 2).
let drag = null;        // {mac, x0, y0, active, valid: Set, target, cancel, ghost}
const DRAG_START_PX = 6;
const canHost = (n) => !!n && (!!n.is_root || !!(n.macs && n.macs.ap));
function dragBehavior() {
  return d3.drag()
    // a touch pans / pinches the map (d3.zoom) instead: no drag to a new parent on a phone
    .filter((e) => !e.button && !e.ctrlKey && !e.metaKey && e.type !== 'touchstart')
    .clickDistance(DRAG_START_PX)
    .subject((e, d) => ({ x: d.px, y: d.py }))
    .on('start', (e, d) => { drag = { mac: d.data.mac, x0: d.px, y0: d.py, active: false, valid: new Set(), target: null, cancel: false }; })
    .on('drag', (e, d) => onDragMove(e, d))
    .on('end', () => onDragEnd());
}
function beginDrag(d) {
  const n = d.n;
  if (n.placeholder || n.is_root || n.status === 'unseen') { drag.cancel = true; return; }
  if (n.monitor_only) { drag.cancel = true; toast(t('drag.monitor_only', { label: n.label }), 4000); return; }
  const sub = subtreeSet(n.mac);
  for (const x of mapCache.nodes) {
    const m = x.data.mac;
    if (!sub.has(m) && m !== n.parent && canHost(x.n)) drag.valid.add(m);
  }
  drag.active = true;
  hideTip(); clearTimeout(hovTimer); if (hovPrev) { hovPrev = null; drawSel(); }
  svg.classed('dragging', true);
  const k = 1 / curK;
  drag.ghost = d3.select('#viewport').append('g').attr('class', 'drag-ghost').attr('pointer-events', 'none');
  drag.line = drag.ghost.append('path').attr('class', 'drag-line');
  drag.dot = drag.ghost.append('g');
  drag.dot.append('circle').attr('r', d.r * k);
  drag.dot.append('text').attr('y', (d.r + 14) * k).attr('text-anchor', 'middle').style('font-size', (12 * k) + 'px').text(trunc(n.label, 18));
  gNodes.selectAll('g.node').attr('class', nodeClass);
  $('#mapHint').dataset.prev = $('#mapHint').textContent;
  $('#mapHint').textContent = t('drag.hint');
}
function onDragMove(e, d) {
  if (!drag || drag.cancel) return;
  if (!drag.active) {
    if (Math.hypot(e.x - drag.x0, e.y - drag.y0) * curK < DRAG_START_PX) return;
    beginDrag(d);
    if (!drag.active) return;
  }
  drag.dot.attr('transform', `translate(${e.x},${e.y})`);
  drag.line.attr('d', `M${drag.x0},${drag.y0}L${e.x},${e.y}`);
  let best = null, bestD = Infinity;
  for (const x of mapCache.nodes) {
    if (!drag.valid.has(x.data.mac)) continue;
    const dist = Math.hypot(x.px - e.x, x.py - e.y), reach = (x.r + 12) * glyphScale(curK) / curK;
    if (dist < reach && dist < bestD) { best = x.data.mac; bestD = dist; }
  }
  if (best !== drag.target) {
    drag.target = best;
    gNodes.selectAll('g.node').classed('drop-hover', (x) => x.data.mac === best);
    drag.ghost.classed('over', !!best);
  }
}
function endDragVisuals() {
  if (!drag) return;
  if (drag.ghost) drag.ghost.remove();
  svg.classed('dragging', false);
  const was = drag.active;
  drag.active = false;
  gNodes.selectAll('g.node').classed('drop-hover', false).attr('class', nodeClass);
  if (was && $('#mapHint').dataset.prev !== undefined) { $('#mapHint').textContent = $('#mapHint').dataset.prev; delete $('#mapHint').dataset.prev; }
}
function cancelDrag() { if (drag) { drag.cancel = true; endDragVisuals(); toast(t('drag.cancelled')); } }
function onDragEnd() {
  if (!drag) return;
  const go = drag.active && !drag.cancel && drag.target ? { mac: drag.mac, to: drag.target } : null;
  endDragVisuals();
  drag = null;
  if (go) confirmMove(go.mac, go.to);
}
function moveHtml(p, mode) {
  const pl = p.plan, hc = pl.hop_change;
  const hop = `${has(pl.hop_before) ? pl.hop_before : '?'} → ${has(pl.hop_after) ? pl.hop_after : '?'}${has(hc) && hc !== 0 ? ` (${hc > 0 ? '+' : ''}${hc})` : ''}`;
  return `<table class="kv">
      <tr><td>${esc(t('drag.node'))}</td><td>${esc(pl.label)} · ${esc(pl.mac)}</td></tr>
      <tr><td>${esc(t('drag.from_to'))}</td><td>${esc(pl.from.label || pl.from.bssid || '?')} → <b>${esc(pl.to.label)}</b> <span class="muted">${esc(pl.to.bssid)}</span></td></tr>
      <tr><td>${esc(t('drag.hop'))}</td><td>${esc(hop)}</td></tr>
      <tr><td>${esc(t('drag.children'))}</td><td>${pl.children}</td></tr>
      ${pl.pinned ? `<tr><td>${esc(t('node.pin_now'))}</td><td>${esc(apOwnerLabel(pl.pinned))} <span class="muted">${esc(pl.pinned)}</span></td></tr>` : ''}
    </table>
    ${(pl.warnings || []).includes('too_deep') ? `<div class="result weak small">${esc(t('drag.too_deep', { depth: pl.depth_after, max: pl.hop_max }))}</div>` : ''}
    <div class="row-gap drag-mode"><span class="muted small">${esc(t('drag.mode'))}</span>
      <span class="seg" id="mvMode" role="group" aria-label="${esc(t('drag.mode'))}"><button type="button" data-mode="once" class="${mode === 'once' ? 'on' : ''}" aria-pressed="${mode === 'once'}">${esc(t('drag.once'))}</button><button type="button" data-mode="pin" class="${mode === 'pin' ? 'on' : ''}" aria-pressed="${mode === 'pin'}">${esc(t('drag.pin'))}</button></span>
      <button type="button" class="help" data-tip="${esc(t('drag.mode_help'))}" aria-label="${esc(t('drag.mode_help'))}">?</button></div>
    <div id="mvNote" class="result weak small"${p.supported ? ' hidden' : ''}>${esc(p.supported ? '' : moveWhy(p))}</div>
    <div class="dlg-label">${esc(t('dlg.commands'))}</div><pre class="cmdlist">${esc(pl.command)}</pre>`;
}
// why a move cannot be sent: the root's firmware has no command for it (only an ATCMD root has AT+CANOPYPARENT; the
// simulator does it), or the node's firmware no parent control / no node info yet
const moveWhy = (p) => (p.code !== 'NOT_SUPPORTED_BY_DIALECT' ? codeText(p.code, p, p.reason)
  : p.why === 'node' ? t('drag.node_no_fw') : p.why === 'node_unknown' ? t('drag.node_unknown')
    : p.why === 'root_no_canopy' ? t('root.no_canopy') : t('drag.no_fw'));
// a node's parent control state (its node info: ext.pin {pinned, once, bssid})
const pinOf = (n) => ((n && n.ext) || {}).pin || null;
// the node's answer to a move / an unpin (taken / refused / unknown parent / none)
function moveResultText(r, label) {
  const res = r && r.result && r.result.res;
  if (r && r.code === 'NODE_JUST_JOINED') return codeText(r.code, { label }, r.error);
  if (res === 'unknown') return t('drag.unknown', { label });
  if (res === 'refused') return t('drag.refused', { label });
  return (r && r.result && r.result.error) || (r && r.error) || '?';
}

// a node's ping through an AT root: the tree service's echo (POST /api/node/<mac>/ping), the answer in the panel
async function treePing(mac, btn) {
  const out = $('#dResult');
  btn.setAttribute('aria-busy', 'true');
  out.textContent = t('node.pinging', { n: 3 });
  let r;
  try { r = await api('/api/node/' + encodeURIComponent(mac) + '/ping', { count: 3 }); } catch (e) { r = e.body || { error: errText(e) }; }
  btn.removeAttribute('aria-busy');
  if (M.selected !== mac) return;
  out.textContent = r.received ? t('node.ping_result', { r: r.received, s: r.sent, avg: r.avg_ms, max: r.max_ms })
    : t('node.ping_fail', { e: r.error || '?' });
  out.className = 'small mono ' + (r.received ? 'good' : 'bad');
}

async function confirmMove(mac, to) {
  // a pinned node takes a once only after an unpin: its move is a new pin by default
  const pin0 = pinOf(S.state && S.state.nodes[mac]);
  let mode = pin0 && pin0.pinned ? 'pin' : 'once', p;
  try { p = await api('/api/node/' + encodeURIComponent(mac) + '/parent', { bssid: to, mode, dry_run: true }); }
  catch (e) { toast(errText(e), 5000); return; }
  const dlgP = ask({ title: t('drag.title'), html: moveHtml(p, mode),
    buttons: [{ label: t('common.cancel'), value: null, autofocus: true }, { label: t('drag.move'), value: 'ok', kind: 'primary' }] });
  const gate = () => {
    const b = $$('#dlgFoot button').find((x) => x.classList.contains('primary'));
    if (b) { b.disabled = !p.supported; b.title = p.supported ? '' : moveWhy(p); }
  };
  const wire = () => {
    $$('#mvMode button').forEach((b) => {
      b.onclick = async () => {
        mode = b.dataset.mode;
        try { p = await api('/api/node/' + encodeURIComponent(mac) + '/parent', { bssid: to, mode, dry_run: true }); } catch (e) { return; }
        $('#dlgBody').innerHTML = moveHtml(p, mode); wire(); gate();
      };
    });
  };
  wire(); gate();
  if (await dlgP !== 'ok') return;
  try { await api('/api/node/' + encodeURIComponent(mac) + '/parent', { bssid: to, mode }); }
  catch (e) { toast(e.body && e.body.result ? moveResultText(e.body, p.plan.label) : errText(e), 6000); return; }
  toast(t('drag.sent', { label: p.plan.label, to: p.plan.to.label }), 4000);
  for (let i = 0; i < 20; i++) {
    await sleep(1000);
    refreshSoon();
    const n = S.state && S.state.nodes[mac];
    if (n && n.parent === to) { toast(t('drag.moved', { label: n.label, to: p.plan.to.label }), 4000); return; }
  }
  toast(t('drag.not_seen', { label: p.plan.label }), 5000);
}

// the node's pin dropped (POST /api/node/<mac>/parent mode unpin); no confirmation: it moves nothing
async function unpinNode(mac) {
  const n = mac && S.state && S.state.nodes[mac];
  if (!n) return;
  let r;
  try { r = await api('/api/node/' + encodeURIComponent(mac) + '/parent', { mode: 'unpin' }); }
  catch (e) { toast(e.body && e.body.result ? moveResultText(e.body, n.label) : errText(e), 6000); return; }
  toast(t('node.pin_unpinned', { label: n.label }), 4000);
  refreshSoon();
}

// ---------------------------------------------------------------- side panel
function setSideTab(tab) {
  M.sideTab = tab;
  $$('[data-side]').forEach((b) => { const on2 = b.dataset.side === tab; b.classList.toggle('on', on2); b.setAttribute('aria-selected', on2); });
  $('#sideSummary').hidden = tab !== 'summary';
  $('#sideNode').hidden = tab !== 'node';
  $('#sideHealth').hidden = tab !== 'health';
  if (tab === 'node') renderNode();
  if (tab === 'health') renderHealth(true);
}
export const sideTab = () => M.sideTab;
export const selectedMac = () => M.selected;
export const focusMacs = () => M.fset.slice();
/* Ctrl / Cmd / Shift + click (the map, the floor plan out of its edit mode): the node in or out of the focus set; the
   panel follows the latest one added (the primary); the set's last one gone: nothing selected */
export async function toggleFocus(mac) {
  const i = M.fset.indexOf(mac);
  if (i >= 0) {
    M.fset.splice(i, 1);
    if (!M.fset.length) { closeNode(); return; }
    if (M.selected !== mac) { renderMap(); renderTable(); emit('map-select', M.selected); return; }
    mac = M.fset[M.fset.length - 1];
  } else {
    if (!M.selected) M.fset = [];
    M.fset.push(mac);
  }
  await setPrimary(mac);
}
async function setPrimary(mac) {
  M.selected = mac;
  setSideTab('node');
  if ($('#workspace').classList.contains('side-collapsed')) $('#toggleRight').click();
  renderMap(); renderTable(); emit('map-select', mac);
  await renderNode();
}
function setNodeTab(tab) {
  M.nodeTab = ['diag', 'hist'].includes(tab) ? tab : 'info';
  $$('#dTabs [data-ntab]').forEach((b) => { const o = b.dataset.ntab === M.nodeTab; b.classList.toggle('on', o); b.setAttribute('aria-selected', o); });
  $('#dInfo').hidden = M.nodeTab !== 'info';
  $('#dDiag').hidden = M.nodeTab !== 'diag';
  $('#dHist').hidden = M.nodeTab !== 'hist';
  if (M.nodeTab === 'diag' && M.selected) renderDiag(M.selected, true);
  if (M.nodeTab === 'hist' && M.selected) renderHist(M.selected, true);
}
export const nodeTabDiag = () => M.sideTab === 'node' && M.nodeTab === 'diag' && visible();
function renderSummary() {
  const sm = S.state.summary;
  const none = `<li class="static muted">${esc(t('common.none'))}</li>`;
  $('#worst').innerHTML = sm.worst_links.map((w) =>
    `<li data-mac="${w.mac}" tabindex="0"><span>${esc(w.label)} <span class="muted">← ${esc(w.parent_label || '?')}</span></span><span class="v rssi ${band(w.rssi)}">${w.rssi} dBm</span></li>`).join('') || none;
  $('#roamers').innerHTML = sm.top_roamers.map((r) =>
    `<li data-mac="${r.mac}" tabindex="0"><span>${esc(r.label)}</span><span class="v">${esc(has(r.roam) ? t('sum.roam_val', { n: r.roams_1h, total: r.roam }) : t('sum.roam_n', { n: r.roams_1h }))}</span></li>`).join('') || none;
  $('#longest').innerHTML = sm.longest_path.length
    ? sm.longest_path.map((p, i) => `${i ? '<span class="arrow">▸</span>' : ''}<span class="hopn" data-mac="${p.mac}" tabindex="0" title="${has(p.rssi) ? p.rssi + ' dBm' : ''}">${esc(p.label)}</span>`).join('') + ` <span class="muted small">${esc(t('sum.hops', { n: sm.max_hop }))}</span>`
    : '<span class="muted">—</span>';
  $('#versions').innerHTML = (sm.versions.map(([v, n]) => `<span class="chip">${esc(v)} × ${n}</span>`).join('')
    + (sm.versions_unknown ? `<span class="chip idle" title="${esc(t(atRoot() ? 'field.pend_info' : 'field.pend_report'))}">${esc(t('field.pending'))} × ${sm.versions_unknown}</span>` : ''))
    || `<span class="muted">${esc(t('common.none'))}</span>`;
  $$('#sideSummary [data-mac]').forEach((el) => {
    el.onclick = () => selectNode(el.dataset.mac, true);
    el.onkeydown = (e) => { if (e.key === 'Enter') selectNode(el.dataset.mac, true); };
  });
}
// a control the current adapter cannot do: aria-disabled (keeps the tooltip and focus) + the reason as title
const GAP_OF = { 'root.no_cap': 'root_control' };
export function gateBtn(el, ok, reasonKey) {
  if (!el) return;
  // the title before gating is kept (also an empty one), so a reason never outlives the gate
  if (ok) { el.removeAttribute('aria-disabled'); if ('gateTitle' in el.dataset) { el.title = el.dataset.gateTitle; delete el.dataset.gateTitle; } return; }
  if (!el.hasAttribute('aria-disabled')) el.dataset.gateTitle = el.title || '';
  el.setAttribute('aria-disabled', 'true');
  // the adapter's own reason when it gives one (GET /api/connection gaps: a sample root's console)
  const gap = S.conn && S.conn.gaps && S.conn.gaps[GAP_OF[reasonKey]];
  el.title = gap || t(reasonKey || 'caps.unsupported');
}
export const gated = (el) => el.getAttribute('aria-disabled') === 'true';

export async function selectNode(mac, center) {
  if (S.route !== 'map') location.hash = '#/map';
  M.selected = mac; M.fset = [mac];
  setSideTab('node');
  if ($('#workspace').classList.contains('side-collapsed')) $('#toggleRight').click();
  if (S.state && !mapCache.byMac.has(mac)) {
    const nodes = S.state.nodes; let p = nodes[mac] && nodes[mac].parent;
    while (p && nodes[p]) { M.collapsed.delete(p); M.expanded.add(p); p = nodes[p].parent; }
  }
  renderMap(); renderTable(); emit('map-select', mac);
  if (center) { centerOn(mac); emit('map-center', mac); }
  await renderNode();
}
export function closeNode() { M.selected = null; M.fset = []; setSideTab('summary'); renderMap(); renderTable(); emit('map-select', null); }

const JOIN_REASON_KEYS = { 0: 'unknown', 1: 'boot', 2: 'beacon_loss', 3: 'deauth', 4: 'roam' };
/* the node info's FOTA dict (canopy/protocol.py SDK_FOTA_STATES / _RES / _REASONS: the words the FOTA job's log uses)
   as a line of the node panel - null when there is nothing to tell: idle, its last session without a failure */
const SDK_FOTA_ST = ['idle', 'receiving', 'complete', 'applied', 'failed', 'same'];
const SDK_FOTA_REASON = ['none', 'crc', 'erase', 'write', 'timeout', 'abort', 'memory', 'install'];
function fotaText(fo) {
  if (!fo) return null;
  const failed = fo.st === 4 || fo.res === 2;
  if (!fo.st && !failed) return null;
  return `${SDK_FOTA_ST[fo.st] || fo.st}${fo.st && has(fo.pct) ? ' ' + fo.pct + '%' : ''}${fo.sess ? ' · sess ' + fo.sess : ''}`
    + (failed ? ' · ' + (fo.reason ? t('field.fota_failed', { reason: SDK_FOTA_REASON[fo.reason] || fo.reason }) : t('field.fota_failed0')) : '');
}
// a report's keys the node panel's rows show (the rest: folded under them)
const ROW_KEYS = new Set(['mac', 'hop', 'bssid', 'rssi', 'snr', 'ch', 'path', 'kids', 'roam', 'up', 'heap', 'ver', 'macs', 'ip', 'seq',
  'boots', 'rst', 'fw', 'heap_free', 'mcs', 'mcs_cfg', 'fota', 'fota_rx', 'canopy', 'src', 'parent_ctl', 'pin', 'rmode', 'report_mode', 'report_period']);
function moreFields(more) {
  let box = $('#dFieldsMore');
  if (!box) { box = document.createElement('details'); box.id = 'dFieldsMore'; box.className = 'small node-more'; $('#dFields').after(box); }
  box.hidden = !more.length;
  box.innerHTML = more.length ? `<summary>${esc(t('field.more', { n: more.length }))}</summary><table class="kv">${more.map(([k, v]) =>
    `<tr><td>${esc(k)}</td><td>${esc(typeof v === 'object' ? JSON.stringify(v) : String(v))}</td></tr>`).join('')}</table>` : '';
}
// the root's side of a hop-1 node's link (AT+WSTAINFO: rssi, snr, its TX / RX MCS), as one line
function rootLinkText(r) {
  if (!r) return '';
  const bits = [has(r.rssi) ? r.rssi + ' dBm' : null, has(r.snr) ? 'SNR ' + r.snr + ' dB' : null,
    has(r.tx_mcs) ? `MCS ${r.tx_mcs}/${has(r.rx_mcs) ? r.rx_mcs : '-'}` : null].filter(Boolean);
  return bits.join(' · ') + (has(r.ts) && S.state ? ' · ' + t('common.ago', { t: fmtAge(Math.max(0, S.state.now - r.ts)) }) : '');
}

async function renderNode() {
  if (!S.state) return;
  const n = M.selected && S.state.nodes[M.selected];
  $('#sideNodeLabel').textContent = n ? n.label : '';
  syncNodeEditor(n || null);
  renderNeighbors(n || null);
  if (!n) renderNodeSettings(null, null);
  if (!n) { $('#dLabel').textContent = t('node.none'); $('#dMac').textContent = ''; $('#dFields').innerHTML = ''; moreFields([]); $('#dEvents').innerHTML = ''; return; }
  const cpill = n.placeholder ? '' : n.monitor_only ? `<span class="pill-mini idle cnone" title="${esc(t('canopy.none_tip'))}">${esc(t('canopy.no_short'))}</span>`
    : n.canopy === null ? `<span class="pill-mini warn" title="${esc(t(noCanopy() ? 'canopy.root_none_tip' : 'canopy.unknown_tip'))}">${esc(t('canopy.unknown_short'))}</span>` : '';
  $('#dLabel').innerHTML = `${esc(n.label)} <span class="st ${n.status}">${esc(stLabel(n.status))}</span>${cpill}`;
  $('#dMac').textContent = (n.placeholder ? (n.macs.ap || 'root placeholder') : n.mac) + (roomText(n) ? '  ·  ' + roomText(n) : '');
  const mo = !!n.monitor_only, sdkPing = !!caps().node_ping;
  const why = mo ? 'canopy.none_tip' : undefined;
  // Ping is the tree echo (AT+WSIOPING / the sample root's `wsio ping`, any node application), Reset the SDK node
  // control's reboot (the Control page's route, any node application)
  const info = atRoot() && !!caps().send_unicast;
  $('#dInfoRead').hidden = !info;
  $('#dInfoRead').disabled = !!n.placeholder;
  // a root without the Canopy module: Reset only when the reboot goes as the application's CTRL (GET /api/send
  // actions.reboot.unicast), not as the SDK node control the root does not have
  const rebootOff = noCanopy() && sdkReboot() && !((await sendActions()).find((a) => a.name === 'reboot') || {}).unicast;
  $$('#sideNode .actions button[data-cmd]').forEach((b) => {
    const cmd = b.dataset.cmd;
    b.disabled = !!n.placeholder;
    if (cmd === '3' && sdkPing) { gateBtn(b, true); b.title = t('node.ping_tree_tip'); return; }
    if (cmd === '2' && sdkReboot()) {
      gateBtn(b, !rebootOff, 'root.no_canopy');
      if (!rebootOff) b.title = t('node.reset_sdk_tip');
      return;
    }
    gateBtn(b, false, 'caps.unsupported');
  });
  gateBtn($('#dToSend'), !!caps().send_unicast && !mo, why);
  // the firmware has the Canopy module but its application did not start the FOTA receiver (caps bit 1)
  const noRx = !mo && (n.ext || {}).fota_rx === false;
  gateBtn($('#dToFota'), !!caps().fota_chain && !mo && !noRx, noRx ? 'canopy.no_fota_rx_tip' : why);
  // a pinned node: its pin ends here (the move itself is the map's drag)
  const pin = pinOf(n);
  $('#dUnpin').hidden = !(pin && pin.pinned) || !!n.placeholder;
  // (a sample root's console never has a parent command, Canopy or not: its own reason stays)
  const parentRoot = (S.conn || {}).dialect === 'at' && (S.conn || {}).console_dialect !== 'cli';
  gateBtn($('#dUnpin'), !!caps().set_parent_pin && !mo, mo ? why : noCanopy() && parentRoot ? 'root.no_canopy' : why);
  // the node's MCS (SDK node control op 3): an ATCMD root's, built with the Canopy module
  gateBtn($('#dMcsSet'), mcsAvailable() && !mo, mo ? why : noCanopy() ? 'root.no_canopy' : 'send.mcs_na');
  $('#dMcsSet').disabled = $('#dMcs').disabled = !!n.placeholder;
  if ($('#dMcsResult').dataset.mac !== n.mac) { $('#dMcsResult').textContent = ''; $('#dMcsResult').dataset.mac = n.mac; }
  $('#dToSend').disabled = $('#dToFota').disabled = !!n.placeholder;
  $('#dTabs').hidden = !!n.placeholder;
  if (n.placeholder && M.nodeTab !== 'info') setNodeTab('info');
  if (M.nodeTab === 'diag') renderDiag(n.mac);
  if (M.nodeTab === 'hist') renderHist(n.mac);
  // Focus draws the node's subtree alone; a node without children: its parent's (it and its siblings)
  gateBtn($('#dFocus'), n.ch_seen > 0 || !!n.parent, 'node.focus_leaf');
  if (!gated($('#dFocus'))) $('#dFocus').title = t(n.ch_seen > 0 ? 'node.focus_title' : 'node.focus_leaf_tip');
  let det = null;
  if (!n.placeholder) { try { det = await api('/api/node?mac=' + encodeURIComponent(n.mac)); } catch (e) { det = null; } }
  const rep = det ? det.report : {};
  const L = (k) => t('field.' + k);
  const ext = n.ext || {}, ph = !!n.placeholder, at = atRoot();
  /* A row without a value. What this node can report here decides: a Canopy REPORT (a Canopy root's node with the
     Canopy module: SNR, channel, roam count, seq) and / or the node info (an ATCMD root's node poll and "Read info",
     a report on a Canopy root: path, uptime, heap, MCS, version). A value none of its reports carries: the row is
     left out. One a report not received yet carries: "not collected", the reason by it. A node never heard (unseen)
     and a placeholder (the root, a parent not matched to a node): only what is known. */
  const live = !ph && n.status !== 'unseen', canRep = live && !at && !mo;
  // the node info read and the value not in it (an older firmware: no identity, no MCS, no path): "not sent", not
  // something a read will bring
  const infoGap = ext.src === 'sdk' ? { pend: t('field.info_none'), word: t('field.not_sent') } : { pend: t('field.pend_info') };
  const need = (v, src) => (has(v) && v !== '' ? v
    : src === 'rep' ? (canRep ? { pend: t('field.pend_report') } : null)
      : src === 'info' ? (live && at ? infoGap : canRep ? { pend: t('field.pend_report') } : null) : null);
  // the heap: the free heap now (the node info's), else a report's (a LINKSTAT's is the least it ever was)
  const heap = has(ext.heap_free) ? ext.heap_free + ' KiB' + (has(rep.heap) && rep.heap !== ext.heap_free ? ' · ' + t('field.heap_min', { v: rep.heap }) : '')
    : has(n.heap) ? n.heap + ' KiB' : null;
  const mcs = mcsTx(n) === '-' ? null : mcsTx(n) + (mcsCfg(n) ? ' · ' + t('send.mcs_setting', { v: mcsCfg(n) }) : '');
  const fields = [
    [L('status'), stLabel(n.status)], [L('hop'), n.hop], [L('path'), n.path === '' ? '(root)' : need(n.path, 'info')],
    [L('parent'), n.parent_label || n.bssid ? (n.parent_label ? `${n.parent_label} (${n.bssid || 'path'})` : n.bssid) + (n.parent_from ? ` — ${n.parent_from}` : '') : null],
    ['RSSI', need(has(n.rssi) ? n.rssi + ' dBm' : null, 'info')], ['SNR', need(has(n.snr) ? n.snr + ' dB' : null, 'rep')],
    [L('root_link'), n.root_link ? rootLinkText(n.root_link) : null],
    [L('chan'), need(n.chan, 'rep')],
    [L('kids'), ph ? t('field.seen', { n: n.ch_seen }) : `${has(n.kids) ? t('field.kids_softap', { n: n.kids }) : t('field.leaf')} / ${t('field.seen', { n: n.ch_seen })}`],
    [L('roam'), need(n.roam, 'rep')], [L('roams_1h'), ph ? null : n.roams_1h],
    [L('uptime'), need(has(n.up) ? fmtUptime(n.up) : null, 'info')],
    [L('boots'), has(ext.boots) ? ext.boots + (has(ext.rst) ? ' · ' + t('field.rst', { v: ext.rst }) : '') : null],
    [L('heap'), need(heap, 'info')], [L('mcs'), need(mcs, at ? 'info' : '')],
    ...(ext.report_mode ? [[t('node.report'), t('send.rpt_mode.' + ext.report_mode)
      + (ext.report_mode === 'periodic' && has(ext.report_period) ? ' · ' + ext.report_period + ' s' : '')]] : []),
    ...(pin ? [[t('node.pin_now'), (pin.pinned ? `${apOwnerLabel(pin.bssid) || ''} ${pin.bssid || ''}`.trim() : t('node.pin_none'))
      + (pin.once ? ' · ' + t('node.pin_once_pending') : '') + (pin.refused ? ' · ' + t('node.pin_refused') : '')]] : []),
    [L('version'), need(n.ver ? n.ver + (ext.fw && ext.fw !== n.ver ? ' · ' + ext.fw : '') : null, 'info')],
    ['Canopy', ph ? null : canopyText(n)],
    ['FOTA', fotaText(ext.fota)],
    ['ip', n.ip], ['STA mac', n.macs.sta],
    ['AP mac', n.macs.ap ? n.macs.ap + (n.ap_from === 'rule' ? ' (' + t('aprule.by_rule') + ')' : '') : (ph || n.status === 'unreported' || !live ? null : t('field.none_leaf'))],
    ['BR mac', n.macs.br], [L('group'), n.group],
    [L('first_seen'), ph ? null : det && det.first_seen ? fmtDateTime(det.first_seen) : t('common.never')],
    [L('last_seen'), ph ? null : n.last_seen ? `${fmtTime(n.last_seen)} (${t('common.ago', { t: fmtAge(n.age) })})` : t('common.never')],
    ...(n.tree_seen ? [[L('in_tree'), `${n.tree_src} · ${fmtTime(n.tree_seen)} (${t('common.ago', { t: fmtAge(n.tree_age) })})`]] : []),
    // the root's word of it: the age of its row in the root's latest table read (when the root last heard it)
    ...(n.in_table !== null && n.in_table !== undefined ? [[L('root_heard'), has(n.root_age_s)
      ? `${fmtTime(S.state.now - n.root_age_s)} (${t('common.ago', { t: fmtAge(n.root_age_s) })})`
      : t('field.not_in_table') + (n.heard_ts ? ` · ${t('field.last_heard', { t: fmtTime(n.heard_ts) })}` : '')]] : []),
    [L('frames'), ph ? null : n.reports], [L('seq_missed'), det && rep.seq !== undefined ? `${rep.seq} / ${det.seq_loss}` : null],
    [L('last_ack'), n.last_ack ? `${ackText(n.last_ack)} @ ${fmtTime(n.last_ack.ts)}` : null],
  ];
  const cell = (v) => (v && v.pend ? `<span class="muted" title="${esc(v.pend)}">${esc(v.word || t('field.pending'))}</span> <button type="button" class="help" data-tip="${esc(v.pend)}" aria-label="${esc(v.pend)}">?</button>` : esc(String(v)));
  $('#dFields').innerHTML = fields.filter(([, v]) => has(v) && v !== '').map(([k, v]) => `<tr><td>${esc(k)}</td><td>${cell(v)}</td></tr>`).join('');
  // what the reports carry beyond the rows above (an application's extras, a newer firmware's fields): folded
  const more = Object.keys(rep).filter((k) => !ROW_KEYS.has(k)).map((k) => [k, rep[k]])
    .concat(Object.entries(ext).filter(([k]) => !ROW_KEYS.has(k) && !(k in rep)).map(([k, v]) => ['ext.' + k, v]));
  moreFields(more);
  // a section (its heading and its body) the node has nothing for: a placeholder has no neighbor list or events of
  // its own
  const sec = (id, show) => { const el = $(id), h = el.previousElementSibling; el.hidden = !show; if (h && h.tagName === 'H3') h.hidden = !show; };
  sec('#dNbr', !ph); sec('#dCfg', !ph); sec('#dEvents', !ph);
  // the node's tree settings as its last CTRL CFG answer gave them (nodeset.js), its "Read now"
  renderNodeSettings(n, det);
  const evs = det ? det.events.slice().reverse() : [];
  $('#dEvents').innerHTML = evs.map((e) => {
    const kind = e.ev || e.t; let txt;
    if (e.t === 'ack') txt = 'ack ' + ackText(e);
    else if (e.ev === 'roam') txt = t(e.derived ? 'ev.roam_derived' : 'ev.roam') + `: ${apOwnerLabel(e.pbssid)} → ${apOwnerLabel(e.bssid)}${has(e.prssi) ? ', ' + t('ev.prev', { r: e.prssi }) : ''}${has(e.rssi) ? ', ' + t('ev.now', { r: e.rssi }) : ''}`;
    else if (e.ev === 'join') txt = t('ev.join', { reason: JOIN_REASON_KEYS[e.reason] ? t('join.' + JOIN_REASON_KEYS[e.reason]) : 'reason ' + e.reason }) + `${e.bssid ? ' → ' + apOwnerLabel(e.bssid) : ''}${has(e.rssi) ? ' ' + e.rssi + ' dBm' : ''}`;
    else if (e.ev === 'reboot') txt = t('ev.reboot', { reason: e.reason ?? '?' }) + (has(e.pup) ? ', ' + t('ev.prev_up', { t: fmtUptime(e.pup) }) : '');
    else if (e.ev === 'alert') txt = (e.code === 1 ? t('ev.alert_parent') : t('ev.alert', { code: e.code })) + (has(e.val) ? (e.code === 1 ? ', ' + t('ev.outage', { s: e.val }) : ' val=' + e.val) : '');
    else txt = `${e.ev}${has(e.reason) ? ' reason=' + e.reason : ''}`;
    return `<li class="${esc(kind)}"><span class="t">${fmtTime(e.ts)}</span>${esc(txt)}</li>`;
  }).join('') || `<li class="muted">${esc(t('node.no_events'))}</li>`;
}
// an ATCMD root: a node's reboot is the SDK node control (POST /api/send, as the Control page sends it)
const atRoot = () => (S.conn || {}).dialect === 'at';
const sdkReboot = () => atRoot() && !!caps().send_unicast;
// an AT root's "read info": the SDK node info of one node now (POST /api/send action ping - on an AT root
// AT+WSIOTREE="<mac>", its answer the node's info), as a node poll does for every node in turn
async function readInfo(mac, btn) {
  const out = $('#dResult');
  const show = (txt, cls) => { if (M.selected === mac) { out.textContent = txt; out.className = 'small mono ' + (cls || ''); } };
  btn.setAttribute('aria-busy', 'true');
  show(t('node.info_reading'));
  const j = await runSendJob({ action: 'ping', mode: 'unicast',
    targets: { kind: 'macs', macs: [mac], include_offline: true, include_monitor_only: true } });
  btn.removeAttribute('aria-busy');
  const row = j && (j.rows || []).find((x) => x.mac === mac);
  if (!row) { show(t('send.mcs_no_job'), 'bad'); return; }
  show(`${t('send.a.info')}: ${t('send.st.' + row.status)}${row.detail ? ' · ' + row.detail : ''}${has(row.rtt_ms) ? ' · ' + row.rtt_ms + ' ms' : ''}`,
    row.status === 'ok' ? 'good' : row.status === 'no_ack' ? 'weak' : 'bad');
  refreshSoon();
}
async function rebootSdk(mac, btn) {
  const n = S.state && S.state.nodes[mac];
  if (!n) return;
  const out = $('#dResult');
  const show = (txt, cls) => { if (M.selected === mac) { out.textContent = txt; out.className = 'small mono ' + (cls || ''); } };
  const body = { action: 'reboot', mode: 'unicast',
    targets: { kind: 'macs', macs: [mac], include_offline: true, include_monitor_only: true } };
  let p;
  try { p = await api('/api/send', Object.assign({ dry_run: true }, body)); } catch (e) { show(errText(e), 'bad'); return; }
  const v = await ask({
    title: t('node.reset_title'),
    html: `<p class="mono">${esc(n.label)} · ${esc(mac)}</p><pre class="cmdlist">${esc(p.commands.join('\n'))}</pre>
      <p class="small muted">${esc(t('node.reset_sdk_note'))}</p>`,
    buttons: [{ label: t('common.cancel'), value: null, autofocus: true }, { label: t('node.reset'), value: 'ok', kind: 'danger-fill' }],
  });
  if (v !== 'ok') return;
  btn.setAttribute('aria-busy', 'true');
  show(t('node.reset_sending'));
  const j = await runSendJob(body, (jj) => {
    const r = (jj.rows || []).find((x) => x.mac === mac);
    if (r) show(`${t('send.a.reboot')}: ${t('send.st.' + r.status)}${r.detail ? ' · ' + r.detail : ''}`);
  });
  btn.removeAttribute('aria-busy');
  const row = j && (j.rows || []).find((x) => x.mac === mac);
  if (!row) { show(t('send.mcs_no_job'), 'bad'); return; }
  show(`${t('send.a.reboot')}: ${t('send.st.' + row.status)}${row.detail ? ' · ' + row.detail : ''}`,
    row.status === 'ok' ? 'good' : row.status === 'no_ack' ? 'weak' : 'bad');
  refreshSoon();
}

// ---------------------------------------------------------------- bottom panel
function setBottomTab(tab) {
  M.bottomTab = tab;
  $$('[data-bottom]').forEach((b) => { const on2 = b.dataset.bottom === tab; b.classList.toggle('on', on2); b.setAttribute('aria-selected', on2); });
  for (const [id, x] of [['paneNodes', 'nodes'], ['paneUnconn', 'unconn']]) $('#' + id).hidden = x !== tab;
  $('#toolsNodes').hidden = tab !== 'nodes'; $('#toolsUnconn').hidden = tab !== 'unconn';
  renderBottom();
}
function renderBottom() {
  if (!S.state) return;
  if (M.bottomTab === 'nodes') renderTable();
  else if (M.bottomTab === 'unconn') renderUnconnected();
}
function tableRows() {
  const rows = Object.values(S.state.nodes).filter((n) => !n.placeholder);
  const k = M.sort.k, d = M.sort.d;
  const val = (n) => (k === 'mac' ? macOf(n) : k === 'age' ? n.age : k === 'mcs' ? (n.ext || {}).mcs
    : k === 'root_rssi' ? (n.root_link || {}).rssi : n[k]);
  const byLbl = (a, b) => String(a.label).localeCompare(String(b.label), undefined, { numeric: true });
  rows.sort((a, b) => {
    if (k === 'room') return byRoom(a, b, d) || byLbl(a, b);
    const va = val(a), vb = val(b);
    const na = !has(va) || va === '', nb = !has(vb) || vb === '';
    if (na && nb) return 0; if (na) return 1; if (nb) return -1;
    let r = typeof va === 'number' && typeof vb === 'number' ? va - vb : String(va).localeCompare(String(vb), undefined, { numeric: true });
    r *= d;
    if (r === 0 && k !== 'label') r = byLbl(a, b);
    return r;
  });
  // the selected node and the floor plan's picked ones first (in the sort order)
  const top = (n) => n.mac === M.selected || floorPicks.has(n.mac);
  return rows.filter(top).concat(rows.filter((n) => !top(n)));
}
let tableTop = '';
function renderTable() {
  if (M.bottomTab !== 'nodes' || !S.state || !visible()) return;
  const rows = tableRows(); const q = filtering();
  const off = new Set(['snr', 'chan', 'roam'].filter((k) => !rows.some((n) => has(n[k]))));
  // the root's side of a hop-1 node's link (AT+WSTAINFO, the root stat poll): a column only when one has it
  if (!rows.some((n) => n.root_link && has(n.root_link.rssi))) off.add('root_rssi');
  const col = (k, td) => (off.has(k) ? '' : td);
  $$('#nodes th').forEach((th) => { th.hidden = off.has(th.dataset.k); });
  $('#nodes tbody').innerHTML = rows.map((n) => `
    <tr data-mac="${n.mac}" tabindex="0" class="${n.status}${M.selected === n.mac ? ' selected' : ''}${floorPicks.has(n.mac) ? ' picked' : ''}${(q && !isHit(n)) || isHidden(n) ? ' hidden' : ''}">
      <td class="mac">${esc(macOf(n))}</td><td>${esc(n.label)}</td><td>${(n.groups || []).map((g) => `<span class="gchip sm" style="--gh:${groupHue(g)}">${esc(g)}</span>`).join(' ')}</td><td${roomOf(n) ? '' : ' class="muted"'}>${esc(roomText(n))}</td>
      <td class="num">${fmtNum(n.hop)}</td><td class="mono" title="${n.parent_from ? esc(n.parent_from) : ''}">${esc(n.path === '' ? '(root)' : (n.path || '—'))}</td><td>${esc(n.parent_label || (n.bssid ? n.bssid.slice(-8) + '?' : '—'))}${(pinOf(n) || {}).pinned ? ` <span class="pill-mini" title="${esc(t('node.pin_tip', { to: apOwnerLabel(pinOf(n).bssid) || pinOf(n).bssid }))}">${esc(t('node.pin_short'))}</span>` : ''}</td>
      <td class="num rssi ${band(n.rssi)}">${fmtNum(n.rssi)}</td>${col('snr', `<td class="num">${fmtNum(n.snr)}</td>`)}
      ${col('root_rssi', `<td class="num rssi ${band((n.root_link || {}).rssi)}" title="${esc(rootLinkText(n.root_link))}">${fmtNum((n.root_link || {}).rssi)}</td>`)}
      ${col('chan', `<td class="num">${fmtNum(n.chan)}</td>`)}<td class="num" title="${n.ch_seen}">${has(n.kids) ? n.kids + (n.kids !== n.ch_seen ? '/' + n.ch_seen : '') : (n.ch_seen ? '?/' + n.ch_seen : '—')}</td>
      ${col('roam', `<td class="num">${fmtNum(n.roam)}</td>`)}<td class="num">${fmtUptime(n.up)}</td><td class="num">${has(n.heap) ? n.heap + 'K' : '—'}</td><td class="num" title="${mcsCfg(n) ? esc(t('send.mcs_setting', { v: mcsCfg(n) })) : ''}">${esc(mcsTx(n))}${mcsCfg(n) ? '<sup>' + esc(mcsCfg(n)) + '</sup>' : ''}</td>
      <td class="mono">${esc(n.ver || '—')}</td><td class="num" title="${n.last_seen ? esc(fmtDateTime(n.last_seen)) : ''}">${has(n.age) ? esc(t('common.ago', { t: fmtAge(n.age) })) : '—'}</td>
      <td><span class="st ${n.status}">${esc(stLabel(n.status))}</span></td>
    </tr>`).join('');
  // a new selection / pick: the list from its top, where it now is
  const topSig = (M.selected || '') + '|' + [...floorPicks].join(',');
  if (topSig !== tableTop) { tableTop = topSig; if (M.selected || floorPicks.size) $('#paneNodes').scrollTop = 0; }
  $$('#nodes tbody tr').forEach((tr) => {
    tr.onclick = () => selectNode(tr.dataset.mac, true);
    tr.onkeydown = (e) => { if (e.key === 'Enter') selectNode(tr.dataset.mac, true); };
  });
  $$('#nodes th').forEach((th) => {
    th.classList.toggle('sorted', th.dataset.k === M.sort.k);
    th.classList.toggle('desc', th.dataset.k === M.sort.k && M.sort.d < 0);
    th.setAttribute('aria-sort', th.dataset.k === M.sort.k ? (M.sort.d < 0 ? 'descending' : 'ascending') : 'none');
  });
}
// offline: a whitelisted node not online, or one the root's latest node table read no longer lists (in_table false:
// not drawn in the tree map)
const isOffline = (n) => !n.placeholder && ((n.whitelisted && n.status !== 'online') || n.in_table === false);
function renderUnconnected() {
  const rank = { stale: 0, disconnected: 1, unseen: 2 };
  const rows = Object.values(S.state.nodes).filter(isOffline)
    .sort((a, b) => ((rank[a.status] ?? -1) - (rank[b.status] ?? -1)) || a.label.localeCompare(b.label, undefined, { numeric: true }));
  $('#unconn tbody').innerHTML = rows.map((n) => `
    <tr data-mac="${n.mac}">
      <td>${esc(n.label)}</td><td class="mac">${esc(n.mac)}</td><td>${esc(roomText(n))}</td>
      <td><span class="st ${n.status}">${esc(stLabel(n.status))}</span>${n.in_table === false ? ' <span class="muted">' + esc(t('unconn.not_in_table')) + '</span>' : ''}</td>
      <td>${has(n.age) ? esc(t('common.ago', { t: fmtAge(n.age) })) : esc(t('common.never'))}</td>
      <td>${n.last_parent ? esc(apOwnerLabel(n.last_parent)) + ' <span class="mono muted">' + esc(n.last_parent) + '</span>' : '—'}</td>
    </tr>`).join('') || `<tr><td colspan="6" class="muted">${esc(t('unconn.all_online'))}</td></tr>`;
  $$('#unconn tbody tr[data-mac]').forEach((tr) => { tr.onclick = (e) => { if (e.target.tagName !== 'BUTTON') selectNode(tr.dataset.mac, true); }; });
}

// ---------------------------------------------------------------- splitter
function splitter() {
  const sp = $('#splitter'), ws = $('#workspace');
  let dragging = false;
  const setH = (px) => {
    const max = window.innerHeight - 260, h = Math.max(240, Math.min(max, px));
    document.documentElement.style.setProperty('--map-h', h + 'px');
    try { localStorage.setItem('canopy-map-h', String(h)); } catch (e) { /* ignore */ }
  };
  sp.addEventListener('pointerdown', (e) => { dragging = true; sp.setPointerCapture(e.pointerId); e.preventDefault(); });
  sp.addEventListener('pointermove', (e) => { if (dragging) setH(e.clientY - ws.getBoundingClientRect().top - 8); });
  sp.addEventListener('pointerup', () => { dragging = false; setTimeout(() => fitMap(null, 0), 30); });
  sp.addEventListener('keydown', (e) => {
    const cur = $('#mapWrap').getBoundingClientRect().height;
    if (e.key === 'ArrowUp') setH(cur - 24); else if (e.key === 'ArrowDown') setH(cur + 24);
  });
}


// initMap() failed (d3 did not load, ...): the map view shows why and stays off; the other views are not affected
let broken = null;
function showBroken() {
  const h = $('#mapHint');
  h.removeAttribute('data-i18n');
  h.classList.add('error');
  h.setAttribute('role', 'alert');
  h.textContent = t('map.init_failed', { e: (broken && broken.message) || String(broken) });
}
export function mapFailed(err) {
  if (broken === null) on('lang', showBroken);
  broken = err || new Error('?');
  showBroken();
}

export function renderMapView() {
  if (!S.state || !visible() || broken) return;
  renderKpis(); renderMap(); renderSummary(); renderBottom();
  $('#cntUnconn').textContent = Object.values(S.state.nodes).filter(isOffline).length;
  if (M.sideTab === 'node') renderNode();
  if (M.sideTab === 'health') renderHealth();
}

export function initMap() {
  svg = d3.select('#map'); gLinks = d3.select('#links'); gNodes = d3.select('#gNodes');
  gRooms = d3.select('#viewport').insert('g', '#links').attr('id', 'gRooms');
  gHops = d3.select('#viewport').insert('g', '#links').attr('id', 'gHops');       // hop guides: over the rooms, under the lines
  gHopLbl = d3.select('#viewport').append('g').attr('id', 'gHopLbl');  // the hop labels: in the free spots, over the nodes
  gTop = d3.select('#viewport').append('g').attr('id', 'gTop');      // the selected node's overlay: over every node
  svg.classed('edge-rssi', edgeRssi);
  zoom = d3.zoom().scaleExtent([0.05, 8]).on('zoom', (e) => {
    d3.select('#viewport').attr('transform', e.transform);
    if (curK !== e.transform.k) {
      curK = e.transform.k;
      if (!placeRaf) placeRaf = requestAnimationFrame(() => { placeRaf = 0; placeNodes(); });
      clearTimeout(lodTimer); lodTimer = setTimeout(() => applyLod(curK), 90);
    }
    if (e.sourceEvent) M.userZoomAt = Date.now();
  });
  svg.call(zoom).on('dblclick.zoom', null);
  // a click (or tap) on the empty map lets go of the selected node (a node's own click stops here; a pan eats its click)
  svg.on('click.desel', () => { if (M.selected) closeNode(); });
  $('#zoomRange').oninput = (e) => { svg.call(zoom.scaleTo, Math.exp(+e.target.value)); M.userZoomAt = Date.now(); };
  $('#expandAll').onclick = () => {
    M.collapsed.clear();
    (function w(x) { for (const c of x.children) { if (c.children.length) M.expanded.add(c.mac); w(c); } })(S.state.tree);
    $('#collapseHop').value = ''; M._fitNext = true; renderMap();
  };
  $('#resetView').onclick = () => { M.fitMin = K_AUTO; M.focus = null; M.viewInit = false; $('#collapseHop').value = ''; M._fitNext = true; M.userZoomAt = 0; renderMap(); };
  $('#collapseHop').onchange = (e) => {
    const hop = +e.target.value;
    M.collapsed.clear();
    if (hop) {
      const nodes = S.state.nodes;
      (function walk(x, depth) {
        for (const c of x.children) {
          const n = nodes[c.mac];
          const h = has(n.hop) && n.hop >= 0 ? n.hop : depth;
          if (c.children.length && h >= hop) { M.collapsed.add(c.mac); M.expanded.delete(c.mac); } else walk(c, depth + 1);
        }
      })(S.state.tree, 0);
    }
    M._fitNext = true; renderMap();
  };
  $('#hideHop1').checked = hideHop1;
  $('#hideHop1').onchange = (e) => {
    hideHop1 = e.target.checked;
    try { localStorage.setItem('canopy-map-hop1v2', hideHop1 ? 'hide' : 'show'); } catch (err) { /* storage blocked */ }
    renderMap(); emit('map-lines');
  };
  $('#edgeRssi').checked = edgeRssi;
  $('#edgeRssi').onchange = (e) => {
    edgeRssi = e.target.checked; svg.classed('edge-rssi', edgeRssi);
    try { localStorage.setItem('canopy-map-edge-rssi', edgeRssi ? 'on' : 'off'); } catch (err) { /* storage blocked */ }
    emit('map-lines');
  };
  // by room (the checkbox, on by default) whenever the nodes have rooms: the radial's sectors, the tree's columns
  $('#roomSplit').checked = roomView;
  $('#roomSplit').onchange = (e) => {
    roomView = e.target.checked;
    try { localStorage.setItem('canopy-map-room-split', roomView ? 'on' : 'off'); } catch (err) { /* storage blocked */ }
    if (roomView && S.state && !Object.values(S.state.nodes).some((n) => roomOf(n))) toast(t('map.rooms_none'), 5000);
    M._fitNext = true; renderMap();
  };
  const layoutBtns = () => $$('[data-layout]').forEach((x) => { const o = x.dataset.layout === M.layout; x.classList.toggle('on', o); x.setAttribute('aria-pressed', o); });
  layoutBtns();
  $$('[data-layout]').forEach((b) => {
    b.onclick = () => {
      M.layout = b.dataset.layout;
      try { localStorage.setItem('canopy-map-layout', M.layout); } catch (err) { /* storage blocked */ }
      layoutBtns();
      M._fitNext = true; renderMap();
    };
  });
  $('#fit').onclick = () => { M.userZoomAt = 0; M.fitMin = K_MIN; fitMap(null, 350, null, 0, K_MIN); };
  $('#fitSel').onclick = () => {
    if (!M.selected) { toast(t('map.select_first')); return; }
    if ($('#mapWrap').classList.contains('floor-mode')) { emit('floor-fit-sel', M.selected); return; }
    const ds = M.fset.map((m) => mapCache.byMac.get(m)).filter(Boolean);
    if (!ds.length) { toast(t('map.sel_hidden')); return; }
    const set = new Set();
    for (const d of ds) {
      for (const x of d.descendants()) set.add(x.data.mac);
      if (d.parent) set.add(d.parent.data.mac);
    }
    fitMap(set, 350, 1.2);
  };
  $('#focusExit').onclick = () => { M.focus = null; M._fitNext = true; renderMap(); };
  $('#diffExit').onclick = () => setDiffMarks(null);
  $$('[data-side]').forEach((b) => { b.onclick = () => setSideTab(b.dataset.side); });
  $('#toggleRight').onclick = () => {
    const ws = $('#workspace'); ws.classList.toggle('side-collapsed');
    const col = ws.classList.contains('side-collapsed');
    $('#toggleRight').innerHTML = col ? '&#9664;' : '&#9654;';
    $('#toggleRight').setAttribute('aria-expanded', !col);
    setTimeout(() => fitMap(null, 0), 50);
  };
  $('#dClose').onclick = closeNode;
  document.addEventListener('keydown', (e) => {
    if (e.key !== 'Escape') return;
    if (drag && drag.active) { e.preventDefault(); cancelDrag(); return; }
    if (M.selected && visible() && !$('#dlg').open) closeNode();
  });
  $$('#dTabs [data-ntab]').forEach((b) => { b.onclick = () => setNodeTab(b.dataset.ntab); });
  const toControl = (tab) => (e) => {
    if (gated(e.currentTarget) || !M.selected) return;
    location.hash = '#/control';
    emit('ctab-set', tab);
    emit('target-node', { tab, mac: M.selected });
  };
  $('#dToSend').onclick = toControl('send');
  $('#dToFota').onclick = toControl('chain');
  $('#dUnpin').onclick = () => unpinNode(M.selected);
  const mcsSel = () => { const v = $('#dMcs').value; $('#dMcs').innerHTML = mcsOptions(v === 'rc' ? 255 : (v === '' ? 0 : +v)); };
  mcsSel(); on('lang', mcsSel);
  $('#dMcsSet').onclick = (e) => {
    if (gated(e.currentTarget) || !M.selected) return;
    const n = S.state.nodes[M.selected];
    setNodeMcs(M.selected, $('#dMcs').value, n ? n.label : M.selected, $('#dMcsResult')).then(() => refreshSoon());
  };
  $$('#sideNode .actions button[data-cmd]').forEach((b) => {
    b.onclick = async () => {
      if (gated(b)) return;
      const cmd = +b.dataset.cmd, mac = M.selected;
      if (cmd === 3 && caps().node_ping) treePing(mac, b);
      else if (cmd === 2 && sdkReboot()) rebootSdk(mac, b);
    };
  });
  $('#dInfoRead').onclick = (e) => { if (M.selected && !e.currentTarget.disabled) readInfo(M.selected, e.currentTarget); };
  $('#dFocus').onclick = (e) => { if (M.selected && !gated(e.currentTarget)) focusOn(M.selected); };
  // the topology shown again after the floor plan (it was laid out while hidden, 0 wide): render once now it has a size
  on('map-shown', () => requestAnimationFrame(() => { if (svg && svg.node().clientWidth) renderMap(); }));
  on('floor-picks', (macs) => { floorPicks = new Set(macs || []); renderTable(); });
  $$('[data-bottom]').forEach((b) => { b.onclick = () => setBottomTab(b.dataset.bottom); });
  $$('#nodes th').forEach((th) => {
    th.tabIndex = 0;
    const sort = () => { if (M.sort.k === th.dataset.k) M.sort.d = -M.sort.d; else M.sort = { k: th.dataset.k, d: 1 }; renderTable(); };
    th.onclick = sort;
    th.onkeydown = (e) => { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); sort(); } };
  });
  $$('#macMode button').forEach((b) => {
    b.onclick = () => { M.macMode = b.dataset.mode; $$('#macMode button').forEach((x) => { x.classList.toggle('on', x === b); x.setAttribute('aria-pressed', x === b); }); renderTable(); emit('map-text', lblMode); };
  });
  $('#exportCsv').onclick = () => {
    const cols = ['mac', 'sta_mac', 'ap_mac', 'br_mac', 'label', 'groups', 'note', 'room', 'row', 'col', 'location', 'group', 'hop', 'path', 'parent', 'bssid', 'rssi', 'snr', 'chan', 'kids', 'kids_seen', 'roam', 'uptime_s', 'heap_kib', 'ver', 'ip', 'seq_loss', 'last_seen', 'status'];
    const rows = tableRows().map((n) => [macOf(n), n.macs.sta, n.macs.ap, n.macs.br, n.label, (n.groups || []).join(';'), n.note, n.room, n.row, n.col, n.location, n.group, n.hop, n.path, n.parent_label, n.bssid,
      n.rssi, n.snr, n.chan, n.kids, n.ch_seen, n.roam, n.up, n.heap, n.ver, n.ip, n.seq_loss, n.last_seen ? new Date(n.last_seen * 1000).toISOString() : '', n.status]);
    const csv = [cols].concat(rows).map((r) => r.map((v) => { v = has(v) ? String(v) : ''; return /[",\n]/.test(v) ? '"' + v.replace(/"/g, '""') + '"' : v; }).join(',')).join('\n');
    const a = document.createElement('a');
    a.href = URL.createObjectURL(new Blob([csv], { type: 'text/csv' }));
    a.download = 'canopy-nodes-' + new Date().toISOString().replace(/[:.]/g, '-').slice(0, 19) + '.csv';
    a.click(); URL.revokeObjectURL(a.href);
  };
  $('#wlFile').onchange = async (e) => {
    const f = e.target.files[0]; if (!f) return;
    try {
      const text = await f.text();
      const r = await fetch(apiUrl('/api/whitelist'), { method: 'POST', headers: { 'Content-Type': 'text/csv' }, body: text });
      const j = await r.json(); if (!r.ok) throw new Error(j.error);
      toast(t('unconn.wl_loaded', { n: j.count })); refreshSoon();
    } catch (err) { toast(t('unconn.wl_failed', { e: err.message })); }
    e.target.value = '';
  };
  $('#search').oninput = (e) => { M.search = e.target.value; if (S.state) { renderMap(); renderTable(); } };
  on('select-node', (mac) => selectNode(mac, true));
  $('#search').onkeydown = (e) => {
    if (e.key !== 'Enter' || !S.state) return;
    const hit = Object.values(S.state.nodes).find((n) => matches(n) && !n.placeholder);
    if (hit) selectNode(hit.mac, true); else toast(t('map.no_match'));
  };
  const syncLblMode = () => $$('#lblMode button').forEach((x) => { const on2 = x.dataset.text === lblMode; x.classList.toggle('on', on2); x.setAttribute('aria-pressed', on2); });
  $$('#lblMode button').forEach((b) => {
    b.onclick = () => {
      lblMode = b.dataset.text; syncLblMode();
      try { localStorage.setItem('canopy-map-text', lblMode); } catch (e) { /* storage blocked */ }
      renderMap(); emit('map-text', lblMode);
    };
  });
  syncLblMode();
  on('groups-filter', () => { renderGroupBar(); if (S.state) { renderMap(); renderTable(); } });
  splitter();
  window.addEventListener('resize', () => { clearTimeout(M._rs); M._rs = setTimeout(() => fitMap(null, 0), 200); });
  if (window.ResizeObserver) {
    new ResizeObserver(() => {
      if (visible() && Date.now() - M.userZoomAt > 30000) { clearTimeout(M._ro); M._ro = setTimeout(() => fitMap(null, 0), 120); }
    }).observe($('#map'));
  }
  on('route', (r) => { if (r === 'map') { renderMapView(); setTimeout(() => fitMap(null, 0), 30); } });
  on('lang', () => renderMapView());
  on('tz', () => renderMapView());
  on('conn', () => { if (visible() && S.state) { renderSummary(); if (M.sideTab === 'node') renderNode(); if (M.bottomTab === 'unconn') renderUnconnected(); } });
  setBottomTab('nodes');
}
