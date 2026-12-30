/* Floor plan (P5): the tree map's second mode. An uploaded image per floor (/api/floorplans) as the background (or a
   plain frame without one), the nodes pinned on it (x / y as fractions of the floor), drawn with their live status,
   label and the line to their parent when the parent is on the same floor. Rooms: named rectangles on the floor (the
   nodes' room, labels.json); "auto-place by room" lays a room's nodes out inside its rectangle by their row / col.
   Edit positions: drag nodes from the list onto the plan (several at once: tick them, shift / ctrl click), drag placed
   ones to move them (a drag on the empty plan boxes several in, shift / ctrl adds; shift / ctrl click), back onto the
   list (or Delete) to take them off; Ctrl+Z / Ctrl+Y undo / redo (the same POST as the edit). Out of edit mode a
   shift-drag boxes nodes in too (the node table lists the picked ones first). The root is placed by its SoftAP MAC.
   As on the topology: the search / group highlight, the hop-1 and RSSI line switches, "Fit selection", and the
   selected node's overlay (overlay.js: its ring, its label and its parent candidates with their RSSI) over the nodes. */
import { $, $$, S, on, emit, api, apiUrl, toast, esc, has, band, fmtNum } from './core.js';
import { t, errText } from './i18n.js';
import { ask } from './dialog.js';
import { selectNode, selectedMac, focusMacs, toggleFocus, closeNode, neighborsOf, mapText, mapSub, showTip, moveTip, hideTip, isHit, filtering,
  hop1Hidden, edgeRssiOn } from './map.js';
import { isHidden, groupHue } from './labels.js';
import { drawOverlay, viewOf } from './overlay.js';

const F = { mode: 'tree', plans: [], placed: {}, name: null, plan: null, edit: false, k: 1, zoom: null, max: 5242880,
  fitted: false,
  ov: null,                  // the focused nodes' overlay as last drawn: [{from, n, cands, primary}] (again at each zoom step)
  hov: null,                 // the hovered node's key once its candidates preview is drawn (after HOVER_MS)
  fpick: new Set(),          // the picks a focusing modifier click made out of edit mode (dropped on entering it)
  sel: new Set(),            // the nodes picked on the plan, by floor key
  lsel: new Set(),           // the nodes picked in the list
  anchor: null,              // the list's shift-click anchor
  draw: false,               // edit mode: a drag on the plan draws a room
  room: null,                // the picked room's name
  space: false,              // Space held: a drag pans (edit mode: a plain drag boxes)
  busy: false,               // an undo / redo on its way
  pickSig: '',               // the picks last told to the node table
  hist: new Map() };         // floor name -> {undo: [], redo: []} (this browser tab's edits)
const DEF_W = 1000, DEF_H = 700;
const NAME_RE = /^[A-Za-z0-9_-][A-Za-z0-9_.-]{0,63}$/;
const GRID_PX = 34;          // screen pixels between the nodes dropped together
const HIST_MAX = 50;         // undo steps kept per floor
const HOVER_MS = 150;        // the hover intent delay before a node's candidates preview
const ICON_PX = 10;          // a node's icon radius on screen (its body: 9 px, the gap kept)
const LBL_GAP_PX = 30;       // a node closer than this to another on screen: its label only when hovered / picked
const SUB_GAP_PX = 56;       // ... its second line (RSSI / path) only from this far apart
const BOX_MIN_PX = 4;        // a box smaller than this is a click

// a node's key on a floor: its STA MAC; the root (a placeholder) by its SoftAP MAC
const keyOf = (n) => (n.placeholder ? (n.macs && n.macs.ap) || null : n.mac);
function nodeByKey() {
  const m = new Map();
  if (!S.state) return m;
  for (const n of Object.values(S.state.nodes)) { const k = keyOf(n); if (k && (!n.placeholder || n.is_root)) m.set(k, n); }
  return m;
}
const dims = () => [(F.plan && F.plan.w) || DEF_W, (F.plan && F.plan.h) || DEF_H];
const vis = () => S.route === 'map' && F.mode === 'floor';
const roomOf = (n) => String((n && n.room) || '').trim();
const same = (a, b) => a.toLowerCase() === b.toLowerCase();
const byLabel = (a, b) => String(a.label).localeCompare(String(b.label), undefined, { numeric: true });
const rooms = () => (F.plan && F.plan.rooms) || [];
const roomSort = (a, b) => (a === b ? 0 : a === '' ? 1 : b === '' ? -1 : a.localeCompare(b, undefined, { numeric: true }));

// ---------------------------------------------------------------- mode
function setMode(mode, remember) {
  F.mode = mode === 'floor' ? 'floor' : 'tree';
  $('#mapWrap').classList.toggle('floor-mode', F.mode === 'floor');
  $('#floorWrap').hidden = F.mode !== 'floor';
  $$('#mapMode button').forEach((b) => { const o = b.dataset.mm === F.mode; b.classList.toggle('on', o); b.setAttribute('aria-pressed', o); });
  if (remember) { try { localStorage.setItem('canopy-map-mode', F.mode); } catch (e) { /* storage blocked */ } }
  if (F.mode === 'floor') loadPlans(); else { tellPicks([]); drawOverlay(d3.select('#flTopG'), {}); emit('map-shown'); }
}
// the picked nodes (their STA MACs) to the node table under the map
function tellPicks(macs) {
  const sig = macs.join(',');
  if (sig !== F.pickSig) { F.pickSig = sig; emit('floor-picks', macs); }
}

// ---------------------------------------------------------------- data
async function loadPlans(pick) {
  try {
    const j = await api('/api/floorplans');
    F.plans = j.plans; F.placed = j.placed; F.max = j.max_bytes;
  } catch (e) { toast(errText(e), 5000); return; }
  let name = pick || F.name;
  if (!name) { try { name = localStorage.getItem('canopy-floor'); } catch (e) { /* storage blocked */ } }
  if (!F.plans.some((p) => p.name === name)) name = F.plans.length ? F.plans[0].name : null;
  $('#flSel').innerHTML = F.plans.map((p) => `<option value="${esc(p.name)}">${esc(p.title)} (${p.count})</option>`).join('')
    || `<option value="">${esc(t('floor.none'))}</option>`;
  await openPlan(name);
}
async function openPlan(name) {
  if (name !== F.name) { F.fitted = false; F.sel.clear(); F.room = null; }
  F.name = name;
  if (name) { $('#flSel').value = name; try { localStorage.setItem('canopy-floor', name); } catch (e) { /* storage blocked */ } }
  F.plan = null;
  if (name) { try { F.plan = await api('/api/floorplans/' + encodeURIComponent(name)); } catch (e) { toast(errText(e), 5000); } }
  gate();
  render();
}
// a floor's node count in the picker
function setCount(name, n) {
  const p = F.plans.find((x) => x.name === name);
  if (!p) return;
  p.count = Math.max(0, n);
  const o = [...$('#flSel').options].find((x) => x.value === name);
  if (o) o.textContent = `${p.title} (${p.count})`;
}
// the nodes a placement here took off their other floors: {key: floor}
function tookOff(moved) {
  for (const [k, f] of Object.entries(moved || {})) {
    if (F.placed[k] === f) F.placed[k] = F.name;
    const p = F.plans.find((x) => x.name === f);
    if (p) setCount(f, p.count - 1);
  }
}
/* nodes {key: [x, y] | null} (autoKeys: the ones placed by the room auto-placement) and / or the rooms (the whole
   list) on a floor - POST /api/floorplans/<name>, two of them when auto-placed and hand-placed ones mix (an undo of an
   auto-placement over hand-placed nodes). -> {plan, moved} */
async function apply(name, nodes, autoKeys, roomList) {
  const a = {}, b = {};
  for (const [k, v] of Object.entries(nodes || {})) (v && autoKeys.has(k) ? a : b)[k] = v;
  const url = '/api/floorplans/' + encodeURIComponent(name), moved = {};
  let r = null;
  if (Object.keys(a).length) { r = await api(url, { nodes: a, auto: true }); Object.assign(moved, r.moved_from || {}); }
  if (!r || Object.keys(b).length || roomList) {
    r = await api(url, Object.assign({ nodes: b }, roomList ? { rooms: roomList } : {}));
    Object.assign(moved, r.moved_from || {});
  }
  return { plan: r.plan, moved };
}
/* An edit's undo step: what it changes as it was before (the nodes' positions and auto flags here, the rooms, and the
   positions on the other floors a placement here takes them off) and the edit itself (redo) */
async function snapshot(nodes, roomList, auto) {
  const pos = (F.plan && F.plan.nodes) || {}, autos = new Set((F.plan && F.plan.auto) || []);
  const keys = Object.keys(nodes || {});
  const copy = (l) => (l ? l.map((r) => Object.assign({}, r)) : null);
  const inv = { nodes: {}, autoKeys: keys.filter((k) => pos[k] && autos.has(k)), rooms: roomList ? copy(rooms()) : null, others: {} };
  const away = {};
  for (const k of keys) {
    inv.nodes[k] = pos[k] ? pos[k].slice() : null;
    const f = F.placed[k];
    if (nodes[k] && !pos[k] && f && f !== F.name) (away[f] = away[f] || []).push(k);
  }
  for (const [f, ks] of Object.entries(away)) {
    const p = await api('/api/floorplans/' + encodeURIComponent(f));
    const pn = p.nodes || {}, pa = new Set(p.auto || []), there = ks.filter((k) => pn[k]);
    if (there.length) inv.others[f] = { nodes: Object.fromEntries(there.map((k) => [k, pn[k]])), autoKeys: there.filter((k) => pa.has(k)) };
  }
  return { fwd: { nodes: Object.assign({}, nodes || {}), autoKeys: auto ? keys.filter((k) => nodes[k]) : [], rooms: copy(roomList) }, inv };
}
const histOf = (name) => { if (!F.hist.has(name)) F.hist.set(name, { undo: [], redo: [] }); return F.hist.get(name); };
function syncUndo() {
  const h = F.name ? histOf(F.name) : { undo: [], redo: [] };
  const u = $('#flUndo'), r = $('#flRedo');
  if (u) u.disabled = F.busy || !h.undo.length;
  if (r) r.disabled = F.busy || !h.redo.length;
}
// extra: more of the POST body (auto: true for the room auto-placement, rooms: the whole list)
async function save(nodes, msg, extra) {
  if (!F.name) return false;
  extra = extra || {};
  const name = F.name;
  let ok = false, step = null;
  try { step = await snapshot(nodes, extra.rooms, !!extra.auto); } catch (e) { step = null; }    // the edit goes on without one
  try {
    const r = await apply(name, nodes, new Set(extra.auto ? Object.keys(nodes || {}) : []), extra.rooms);
    if (F.name === name) F.plan = r.plan;
    for (const [m, v] of Object.entries(nodes || {})) { if (v) F.placed[m] = name; else delete F.placed[m]; }
    tookOff(r.moved);
    const moved = Object.entries(r.moved);
    if (moved.length) toast(t('floor.moved', { n: moved.length, from: [...new Set(moved.map(([, f]) => f))].join(', ') }), 4000);
    else if (msg) toast(msg);
    setCount(name, Object.keys(r.plan.nodes || {}).length);
    if (step) {
      const h = histOf(name);
      h.undo.push(step);
      if (h.undo.length > HIST_MAX) h.undo.shift();
      h.redo.length = 0;
    }
    ok = true;
  } catch (e) { toast(errText(e), 5000); }
  syncUndo();
  render();
  return ok;
}
const saveRooms = (list, msg) => save({}, msg, { rooms: list });
// Ctrl+Z / Ctrl+Y: the last edit on this floor taken back (or done again) through the same POST as an edit
async function undo(redo) {
  if (!F.plan || !F.edit || F.busy) return;
  const name = F.name, h = histOf(name), from = redo ? h.redo : h.undo;
  const step = from.pop();
  if (!step) { toast(t(redo ? 'floor.redo_none' : 'floor.undo_none')); return; }
  const s = redo ? step.fwd : step.inv;
  F.busy = true; syncUndo();
  try {
    const r = await apply(name, s.nodes, new Set(s.autoKeys), s.rooms);
    if (F.name === name) F.plan = r.plan;
    setCount(name, Object.keys(r.plan.nodes || {}).length);
    for (const [k, v] of Object.entries(s.nodes)) { if (v) F.placed[k] = name; else if (F.placed[k] === name) delete F.placed[k]; }
    tookOff(r.moved);
    for (const [f, o] of Object.entries(s.others || {})) {        // back where an undone placement took them from
      const r2 = await apply(f, o.nodes, new Set(o.autoKeys), null);
      setCount(f, Object.keys(r2.plan.nodes || {}).length);
      for (const k of Object.keys(o.nodes)) F.placed[k] = f;
    }
    (redo ? h.undo : h.redo).push(step);
    toast(t(redo ? 'floor.redone' : 'floor.undone'));
  } catch (e) { from.push(step); toast(errText(e), 5000); }
  F.busy = false;
  if (F.room && !rooms().some((x) => x.name === F.room)) F.room = null;
  syncUndo();
  render();
}

// ---------------------------------------------------------------- render
function gate() {
  const has1 = !!F.plan;
  ['#flEditWrap', '#flFit', '#flMore', '#flImgBtn'].forEach((id) => { const el = $(id); if (el) el.hidden = !has1; });
  $('#flEditTools').hidden = !(has1 && F.edit);
  if (!(has1 && F.edit)) setDraw(false);
  $('#flEmpty').hidden = has1 && (!!F.plan.image || rooms().length > 0 || F.edit);
  $('#flEmpty').innerHTML = !has1 ? esc(t('floor.empty_none')) : esc(t('floor.empty_image2', { mb: Math.round(F.max / 1048576) }));
  $('#flList').hidden = !(has1 && F.edit);
  $('#flCsv').href = has1 ? apiUrl(`/api/floorplans/${encodeURIComponent(F.name)}/export.csv`) : '#';
}
function setDraw(v) {
  F.draw = !!v;
  const b = $('#flRoomDraw');
  if (b) { b.classList.toggle('on', F.draw); b.setAttribute('aria-pressed', F.draw); }
  $('#floorSvg').classList.toggle('drawing', F.draw);
}
function render() {
  if (!vis()) return;
  const [W, H] = dims();
  const img = d3.select('#flImgEl');
  if (F.plan && F.plan.image) img.attr('href', apiUrl(`/api/floorplans/${encodeURIComponent(F.name)}/image?v=${F.plan.image_updated || 0}`)).attr('width', W).attr('height', H).attr('display', null);
  else img.attr('display', 'none');
  d3.select('#flFrame').attr('width', W).attr('height', H).attr('display', F.plan ? null : 'none');
  renderRooms();
  const byKey = nodeByKey();
  const pos = (F.plan && F.plan.nodes) || {};
  const sel = selectedMac(), fset = focusMacs(), fs = new Set(fset);
  const pts = Object.entries(pos).map(([m, [x, y]]) => ({ key: m, x: x * W, y: y * H, n: byKey.get(m) || null }));
  const at = new Map(pts.map((p) => [p.key, p]));
  // the selected node's lines as on the tree map: every one up to the root and the ones to its children, solid and
  // bold in their RSSI colours over the faint rest
  const hl = new Set();
  for (const f of fset) for (let m = f, i = 0; m && S.state.nodes[m] && S.state.nodes[m].parent && i < 64; m = S.state.nodes[m].parent, i++) hl.add(m);
  // the line to the parent when the parent is on this floor (the root: by its SoftAP MAC); the root's lines hidden
  // with the topology's "Hide hop-1 lines" (the selected node's kept)
  const links = [];
  const parentAt = new Map();                // a node's key -> its parent's point on this floor
  for (const p of pts) {
    const n = p.n;
    if (!n || n.placeholder || !n.parent) continue;
    const par = S.state.nodes[n.parent];
    const pk = par ? keyOf(par) : null;
    if (!pk || !at.has(pk)) continue;
    parentAt.set(p.key, at.get(pk));
    const l = { s: at.get(pk), t: p, n, hl: hl.has(n.mac) || fs.has(n.parent) };
    if (hop1Hidden() && !l.hl && (n.hop === 1 || !!par.is_root)) continue;
    links.push(l);
  }
  d3.select('#floorSvg').classed('edge-rssi', edgeRssiOn());
  const ls = d3.select('#flLinksG').selectAll('line').data(links, (d) => d.t.key);
  ls.exit().remove();
  const lall = ls.enter().append('line').merge(ls)
    .attr('class', (d) => 'fl-link ' + band(d.n.rssi) + (d.n.status !== 'online' ? ' dim' : '') + (d.hl ? ' hl' : '')
      + (fset.length && !d.hl ? ' bg' : ''))
    .attr('x1', (d) => d.s.x).attr('y1', (d) => d.s.y).attr('x2', (d) => d.t.x).attr('y2', (d) => d.t.y)
    .attr('stroke-width', linkW);
  lall.filter((d) => d.hl).raise();
  // the focused nodes' candidates on this floor (an owner not placed here: no line), what stays bright while any is
  // focused (their paths, children, candidates) and the labels kept (their paths, their candidates)
  F.at = at; F.byKey = byKey;
  F.ov = [];
  for (const m of fset) {
    const sn = S.state.nodes[m], from = sn && at.get(keyOf(sn));
    if (from) F.ov.push({ from, n: sn, primary: m === sel, cands: candsOf(sn, from, at, byKey) });
  }
  const keep = new Set(), inv = new Set();
  for (const o of F.ov) {
    for (let m = o.n.mac, i = 0; m && S.state.nodes[m] && i < 64; m = S.state.nodes[m].parent, i++) keep.add(m);
    for (const c of o.cands) keep.add(c.mac);
  }
  for (const m of keep) inv.add(m);
  if (F.ov.length) for (const p of pts) if (p.n && fs.has(p.n.parent)) inv.add(p.n.mac);
  d3.select('#floorSvg').classed('sel-on', F.ov.length > 0);
  const q = filtering();
  const ns = d3.select('#flNodesG').selectAll('g.fl-node').data(pts, (d) => d.key);
  ns.exit().remove();
  const ent = ns.enter().append('g').attr('class', 'fl-node').attr('tabindex', 0);
  ent.append('circle').attr('class', 'ring').attr('r', 15);
  ent.append('circle').attr('class', 'body').attr('r', 9);
  ent.append('circle').attr('class', 'rpip').attr('r', 3.2);
  ent.append('circle').attr('class', 'gdot').attr('r', 4).attr('cx', -9).attr('cy', -9);
  ent.append('text').attr('class', 'lbl').attr('text-anchor', 'middle').attr('y', 24);
  ent.append('text').attr('class', 'sub').attr('text-anchor', 'middle').attr('y', 36);
  ent.on('click', (e, d) => { if (e.defaultPrevented) return; e.stopPropagation(); onNodeClick(e, d); })
    .on('mouseenter', function (e, d) { if (!dragged && !box) { d3.select(this).raise(); hoverNode(e, d); } })
    .on('mousemove', (e) => { if (hovMac) moveTip(e); })
    .on('mouseleave', () => hoverNode(null, null))
    .on('keydown', (e, d) => {
      if (e.key === 'Enter' && d.n) selectNode(d.n.mac, false);
      if ((e.key === 'Delete' || e.key === 'Backspace') && F.edit) { e.preventDefault(); removeKeys(F.sel.has(d.key) ? [...F.sel] : [d.key]); }
    })
    .call(d3.drag().filter((e) => F.edit && !F.draw && !F.space && !e.button && !e.shiftKey && !e.ctrlKey && !e.metaKey)
      .on('start', dragStart).on('drag', dragMove).on('end', dragEnd));
  const all = ent.merge(ns);
  all.attr('class', (d) => {
    const n = d.n;
    let c = 'fl-node ' + (n ? (n.placeholder ? 'placeholder' : n.status) : 'unknown');
    if (n && n.is_root) c += ' root';
    if (n && n.monitor_only) c += ' monitor';
    if (n && sel === n.mac) c += ' selected';
    else if (n && fs.has(n.mac)) c += ' focused';
    if (F.sel.has(d.key)) c += ' picked';
    if (q) c += n && isHit(n) ? ' hit' : ' faded';
    if (n && isHidden(n)) c += ' ghide';
    if (n && keep.has(n.mac)) c += ' keep';
    if (n && inv.has(n.mac)) c += ' inv';
    if (F.edit) c += ' editable';
    return c;
  }).attr('transform', (d) => `translate(${d.x},${d.y}) scale(${1 / F.k})`)
    .attr('aria-label', (d) => label(d));
  // the RSSI pip of the tree map: on the rim towards the parent drawn here (straight up without one)
  all.select('.rpip')
    .attr('display', (d) => (!d.n || d.n.placeholder || d.n.is_root || !has(d.n.rssi) ? 'none' : null))
    .attr('class', (d) => 'rpip ' + (d.n ? d.n.band || band(d.n.rssi) : 'unknown'))
    .each(function (d) {
      const p = parentAt.get(d.key);
      const a = p && (p.x !== d.x || p.y !== d.y) ? Math.atan2(p.y - d.y, p.x - d.x) : -Math.PI / 2;
      d3.select(this).attr('cx', Math.cos(a) * 10.5).attr('cy', Math.sin(a) * 10.5);
    });
  // the first group's colour, as on the tree map
  all.select('.gdot').attr('display', (d) => (d.n && (d.n.groups || []).length ? null : 'none'))
    .attr('style', (d) => (d.n && (d.n.groups || []).length ? '--gh:' + groupHue(d.n.groups[0]) : null));
  // the tree map's text: the label or the MAC (its toolbar switch), the RSSI / path under it
  all.select('.lbl').text((d) => (d.n ? mapText(d.n) : d.key));
  all.select('.sub').text((d) => (d.n ? mapSub(d.n) : ''));
  if (hovMac) hoverLinks();
  all.filter((d) => F.sel.has(d.key) || (d.n && fs.has(d.n.mac) && d.n.mac !== sel)).raise();
  all.filter((d) => d.n && d.n.mac === sel).raise();
  if (hovKey) all.filter((d) => d.key === hovKey).raise();      // a hovered node over them all
  if (!F.fitted && F.plan) { F.fitted = true; fit(0); }
  declutter();
  renderRoomLabels();
  drawSel();
  if (F.edit) renderList();
  const picked = pts.filter((p) => F.sel.has(p.key)).length;     // (a pick placed a moment ago may still be on its way)
  $('#flCount').textContent = F.plan ? t('floor.count', { n: pts.length }) + (picked ? ' · ' + t('floor.picked', { n: picked }) : '') : '';
  tellPicks([...F.sel].map((k) => (byKey.get(k) || {}).mac).filter((m) => m && S.state.nodes[m] && !S.state.nodes[m].placeholder));
  syncUndo();
}
const label = (d) => (d.n ? d.n.label : d.key);
/* the hovered node (as on the tree map): its tooltip, and its lines up to the root and to its children bold in their
   RSSI colours - without a click, over whatever is selected */
let hovMac = null, hovKey = null;
function hovSet() {
  const s = new Set();
  for (let m = hovMac, i = 0; m && S.state && S.state.nodes[m] && S.state.nodes[m].parent && i < 64; m = S.state.nodes[m].parent, i++) s.add(m);
  return s;
}
function hoverLinks() {
  const s = hovSet();
  const lines = d3.select('#flLinksG').selectAll('line')
    .each((d) => { d.hov = !!hovMac && (s.has(d.n.mac) || d.n.parent === hovMac); })
    .classed('hov', (d) => d.hov).attr('stroke-width', linkW);
  lines.filter((d) => d.hov).raise();
}
function hoverNode(e, d) {
  hovMac = d && d.n && !d.n.placeholder ? d.n.mac : null;
  hovKey = d ? d.key : null;
  if (d && d.n) showTip(e, d.n); else hideTip();
  hoverLinks();
  // its parent candidates, lighter: after HOVER_MS on it, gone at once on leave (the state's neighbors, no request)
  clearTimeout(F._ht);
  if (F.hov && F.hov !== hovKey) { F.hov = null; drawSel(); }
  if (d && d.n) F._ht = setTimeout(() => { if (hovKey === d.key && !dragged && !box) { F.hov = d.key; drawSel(); } }, HOVER_MS);
}
const linkW = (d) => (d.hl || d.hov ? 3.6 : 1.8) / F.k;
/* clustered nodes (a room's): a node with another closer than LBL_GAP_PX on screen shows its label only when hovered,
   selected, picked or a search hit; its second line from SUB_GAP_PX (the tree map's leaf labels / LOD) */
function declutter() {
  const g = d3.selectAll('#flNodesG g.fl-node'), ds = g.data();
  const gap = new Map();
  for (const a of ds) {
    let m = Infinity;
    for (const b of ds) { if (a !== b) { const v = Math.hypot(a.x - b.x, a.y - b.y); if (v < m) m = v; } }
    gap.set(a.key, m * F.k);
  }
  g.classed('lbl-off', (d) => gap.get(d.key) < LBL_GAP_PX).classed('sub-off', (d) => gap.get(d.key) < SUB_GAP_PX);
}

function onNodeClick(e, d) {
  if (e.shiftKey || e.ctrlKey || e.metaKey) {
    // out of edit mode: the topology's multi-focus too (the node in / out of the focus set; the panel follows), the
    // node's pick (the node table's list) following it
    if (!F.edit && d.n) {
      if (focusMacs().includes(d.n.mac)) { F.sel.delete(d.key); F.fpick.delete(d.key); } else { F.sel.add(d.key); F.fpick.add(d.key); }
      toggleFocus(d.n.mac);
      return;
    }
    if (F.sel.has(d.key)) F.sel.delete(d.key); else F.sel.add(d.key);
    render();
    return;
  }
  if (F.edit) F.sel = new Set([d.key]); else F.sel.clear();
  if (d.n) selectNode(d.n.mac, false); else render();
}

/* the selected node's parent candidates placed on this floor (map.js: GET /api/state's optional `neighbors`): the
   owner by its node key, else by the candidate's BSSID (a relay's SoftAP / the root) */
function candsOf(n, from, at, byKey) {
  const out = [];
  for (const nb of neighborsOf(n)) {
    let k = null;
    if (nb.node && S.state.nodes[nb.node]) k = keyOf(S.state.nodes[nb.node]);
    if (!k && nb.bssid) {
      const b = String(nb.bssid).toLowerCase();
      if (at.has(b)) k = b;
      else for (const [kk, x] of byKey) if (x.macs && x.macs.ap === b) { k = kk; break; }
    }
    const to = k && k !== from.key ? at.get(k) : null;
    if (!to || out.some((c) => c.id === k)) continue;
    out.push({ id: k, mac: to.n ? to.n.mac : k, x: to.x, y: to.y, rs: ICON_PX, rssi: nb.rssi, cur: !!(to.n && to.n.mac === n.parent) });
  }
  return out;
}
// the overlay (overlay.js) in #flTopG over the nodes: again at each zoom step (the chips keep clear of the icons)
function drawSel() {
  const ov = F.ov || [], hp = F.hov && F.at ? F.at.get(F.hov) : null;
  if ((!ov.length && !hp) || !vis()) { drawOverlay(d3.select('#flTopG'), {}); return; }
  drawOverlay(d3.select('#flTopG'), {
    k: F.k, view: viewOf($('#floorSvg'), d3.zoomTransform($('#floorSvg'))),
    sels: ov.map((o) => ({ id: o.from.key, x: o.from.x, y: o.from.y, rs: ICON_PX, text: mapText(o.n), sub: mapSub(o.n),
      primary: o.primary, cands: o.cands })),
    hover: hp && hp.n ? { id: hp.key, x: hp.x, y: hp.y, rs: ICON_PX, cands: candsOf(hp.n, hp, F.at, F.byKey) } : null,
    obst: d3.selectAll('#flNodesG g.fl-node').data().map((p) => ({ x: p.x, y: p.y, rs: ICON_PX })),
    boxes: F.rlb || [],
  });
}
// "Fit selection" on the plan: the selected node, its parent and children and its candidates placed here
function fitSel() {
  const ov = F.ov || [];
  if (!ov.length) { toast(t('floor.sel_unplaced')); return; }
  const pts = d3.selectAll('#flNodesG g.fl-node').data(), set = [];
  for (const o of ov) {
    const n = o.n;
    set.push(o.from, ...o.cands, ...pts.filter((p) => p.n && (p.n.mac === n.parent || p.n.parent === n.mac)));
  }
  const x0 = d3.min(set, (p) => p.x), x1 = d3.max(set, (p) => p.x), y0 = d3.min(set, (p) => p.y), y1 = d3.max(set, (p) => p.y);
  const svg = $('#floorSvg'), w = svg.clientWidth, h = svg.clientHeight;
  if (!w || !h) return;
  // the margin (screen px) for the labels and pills around the outer nodes
  const k = Math.max(0.05, Math.min(3, (w - 240) / Math.max(1, x1 - x0), (h - 200) / Math.max(1, y1 - y0)));
  zoomTo(d3.zoomIdentity.translate(w / 2 - k * (x0 + x1) / 2, h / 2 - k * (y0 + y1) / 2).scale(k), 350);
}
// a node picked from a list (the table, the search, a KPI): centred on the plan when placed here
function centerOn(mac) {
  const n = S.state && S.state.nodes[mac];
  const p = n && d3.selectAll('#flNodesG g.fl-node').data().find((x) => x.key === keyOf(n));
  if (!p) return;
  const svg = $('#floorSvg'), k = F.k;
  zoomTo(d3.zoomIdentity.translate(svg.clientWidth / 2 - k * p.x, svg.clientHeight / 2 - k * p.y).scale(k), 350);
}
function zoomTo(tr, dur) {
  const s = d3.select('#floorSvg');
  if (dur && !S.reduced) s.transition().duration(dur).call(F.zoom.transform, tr); else s.call(F.zoom.transform, tr);
}

// ---------------------------------------------------------------- rooms
function renderRooms() {
  const [W, H] = dims();
  const list = rooms().map((r, i) => ({ i, r, x: r.x * W, y: r.y * H, w: r.w * W, h: r.h * H }));
  const g = d3.select('#flRoomsG').selectAll('g.fl-room').data(list, (d) => d.r.name);
  g.exit().remove();
  const ent = g.enter().append('g').attr('class', 'fl-room');
  ent.append('rect').attr('class', 'rb');
  for (const c of ['nw', 'ne', 'sw', 'se']) ent.append('rect').attr('class', 'rh ' + c).attr('data-c', c);
  ent.append('title');
  const all = ent.merge(g);
  all.attr('class', (d) => 'fl-room' + (F.room === d.r.name ? ' on' : '') + (F.edit ? ' editable' : ''));
  all.select('.rb').attr('x', (d) => d.x).attr('y', (d) => d.y).attr('width', (d) => d.w).attr('height', (d) => d.h)
    .attr('rx', 4 / F.k).attr('stroke-width', (F.room ? 1.6 : 1.2) / F.k);
  all.select('title').text((d) => (F.edit ? t('floor.room_tip', { name: d.r.name }) : d.r.name));
  const hs = 9 / F.k;
  all.selectAll('.rh').attr('width', hs).attr('height', hs)
    .attr('x', function () { const d = d3.select(this.parentNode).datum(); return (this.dataset.c[1] === 'w' ? d.x : d.x + d.w) - hs / 2; })
    .attr('y', function () { const d = d3.select(this.parentNode).datum(); return (this.dataset.c[0] === 'n' ? d.y : d.y + d.h) - hs / 2; });
  all.on('click', (e, d) => {
    if (!F.edit || e.defaultPrevented) return;
    e.stopPropagation();
    if (Date.now() - (F.boxAt || 0) < 300) return;          // the end of a box drag over it
    F.room = d.r.name; F.sel.clear(); render();               // (Delete then acts on the room, not on picked nodes)
  })
    .on('dblclick', (e, d) => { if (!F.edit) return; e.stopPropagation(); editRoom(d.i); });
  // a room moves / resizes once picked (a click): a drag over the others boxes the nodes in it
  all.call(d3.drag().filter((e, d) => F.edit && !F.draw && !F.space && !e.button && !e.shiftKey && F.room === d.r.name)
    .on('start', roomDragStart).on('drag', roomDragMove).on('end', roomDragEnd));
}
let rdrag = null;
function roomDragStart(e, d) {
  const c = e.sourceEvent && e.sourceEvent.target && e.sourceEvent.target.dataset ? e.sourceEvent.target.dataset.c : null;
  rdrag = { d, c: c || null, x0: e.x, y0: e.y, r0: { x: d.x, y: d.y, w: d.w, h: d.h }, moved: false };
  F.room = d.r.name;
}
function roomDragMove(e) {
  if (!rdrag) return;
  const [W, H] = dims();
  const dx = e.x - rdrag.x0, dy = e.y - rdrag.y0, r0 = rdrag.r0, d = rdrag.d, min = 12 / F.k;
  rdrag.moved = rdrag.moved || Math.hypot(dx, dy) * F.k > 3;
  if (!rdrag.c) {
    d.x = Math.max(0, Math.min(W - r0.w, r0.x + dx)); d.y = Math.max(0, Math.min(H - r0.h, r0.y + dy));
  } else {
    let x1 = r0.x, y1 = r0.y, x2 = r0.x + r0.w, y2 = r0.y + r0.h;
    if (rdrag.c[1] === 'w') x1 = Math.max(0, Math.min(x2 - min, x1 + dx)); else x2 = Math.min(W, Math.max(x1 + min, x2 + dx));
    if (rdrag.c[0] === 'n') y1 = Math.max(0, Math.min(y2 - min, y1 + dy)); else y2 = Math.min(H, Math.max(y1 + min, y2 + dy));
    d.x = x1; d.y = y1; d.w = x2 - x1; d.h = y2 - y1;
  }
  const g = d3.select(this);
  g.select('.rb').attr('x', d.x).attr('y', d.y).attr('width', d.w).attr('height', d.h);
  d3.selectAll('#flRoomLblG g.fl-rlbl').filter((x) => !x.implicit && x.name === d.r.name).attr('transform', `translate(${d.x},${d.y}) scale(${1 / F.k})`);
  const hs = 9 / F.k;
  g.selectAll('.rh').attr('x', function () { return (this.dataset.c[1] === 'w' ? d.x : d.x + d.w) - hs / 2; })
    .attr('y', function () { return (this.dataset.c[0] === 'n' ? d.y : d.y + d.h) - hs / 2; });
}
function roomDragEnd() {
  const g = rdrag;
  rdrag = null;
  if (!g) return;
  if (!g.moved) { render(); return; }
  const [W, H] = dims(), d = g.d;
  const list = rooms().map((r) => Object.assign({}, r));
  list[d.i] = { name: d.r.name, x: frac(d.x / W), y: frac(d.y / H), w: frac(d.w / W), h: frac(d.h / H) };
  saveRooms(list);
}
/* The room names, in the topology's by-room style on a pill (readable over the image): a drawn room's on its top edge;
   a room no rectangle is drawn for here (its nodes' labels.json room) over the box of its nodes placed here, dashed */
function renderRoomLabels() {
  const [W, H] = dims(), k = F.k;
  const cnt = new Map();
  for (const n of nodeByKey().values()) { const r = roomOf(n).toLowerCase(); if (r) cnt.set(r, (cnt.get(r) || 0) + 1); }
  const list = rooms().map((r) => ({ name: r.name, x: r.x * W, y: r.y * H, implicit: false }));
  const drawn = new Set(list.map((r) => r.name.toLowerCase()));
  const by = new Map();
  for (const p of F.plan ? d3.selectAll('#flNodesG g.fl-node').data() : []) {
    const r = roomOf(p.n);
    if (!r || drawn.has(r.toLowerCase())) continue;
    if (!by.has(r)) by.set(r, []);
    by.get(r).push(p);
  }
  const PADR = 22;
  for (const [name, ps] of [...by].sort((a, b) => roomSort(a[0], b[0]))) {
    const x0 = d3.min(ps, (p) => p.x), y0 = d3.min(ps, (p) => p.y);
    list.push({ name, x: x0, y: y0, implicit: true, bw: (d3.max(ps, (p) => p.x) - x0) * k + 2 * PADR, bh: (d3.max(ps, (p) => p.y) - y0) * k + 2 * PADR });
  }
  for (const d of list) d.text = `${d.name} · ${cnt.get(d.name.toLowerCase()) || 0}`;
  const g = d3.select('#flRoomLblG').selectAll('g.fl-rlbl').data(list, (d) => (d.implicit ? '~' : '') + d.name);
  g.exit().remove();
  const ent = g.enter().append('g');
  ent.append('rect').attr('class', 'ib');
  ent.append('rect').attr('class', 'pill').attr('height', 20).attr('rx', 5);
  ent.append('text').attr('dy', '0.35em');
  const all = ent.merge(g).attr('class', (d) => 'fl-rlbl' + (d.implicit ? ' implicit' : ''))
    .attr('transform', (d) => `translate(${d.x},${d.y}) scale(${1 / k})`);
  // a drawn room's name on its top edge from its left corner; an undrawn one's at the top left of its nodes' box
  all.select('.ib').attr('display', (d) => (d.implicit ? null : 'none'))
    .attr('x', -PADR).attr('y', -PADR).attr('width', (d) => d.bw || 0).attr('height', (d) => d.bh || 0);
  all.select('text').attr('x', (d) => (d.implicit ? -PADR + 14 : 14)).attr('y', (d) => (d.implicit ? -PADR : 0)).text((d) => d.text);
  // their boxes on screen (centred), for the overlay to keep its pills / card off them
  F.rlb = list.map((d) => { const w = pillW(d.text), x = d.x * k + (d.implicit ? -PADR + 6 : 6), y = d.y * k + (d.implicit ? -PADR : 0); return { X: x + w / 2, Y: y, w, h: 20 }; });
  all.select('.pill').attr('x', (d) => (d.implicit ? -PADR + 6 : 6)).attr('y', (d) => (d.implicit ? -PADR - 10 : -10))
    .attr('width', (d) => pillW(d.text));
}
const pillW = (s) => 16 + [...s].reduce((a, c) => a + (c.codePointAt(0) > 0x2e80 ? 13 : 7.8), 0);
const frac = (v) => Math.max(0, Math.min(1, Math.round(v * 100000) / 100000));
// the names a room may take: the nodes' rooms not drawn on this floor yet first
function roomNames(except) {
  const drawn = new Set(rooms().map((r) => r.name.toLowerCase()));
  const names = [...new Set([...nodeByKey().values()].map(roomOf).filter(Boolean))];
  return names.filter((n) => !drawn.has(n.toLowerCase()) || (except && same(n, except)))
    .sort((a, b) => a.localeCompare(b, undefined, { numeric: true }));
}
async function nameDialog(title, cur, del) {
  const opts = roomNames(cur).map((n) => `<option value="${esc(n)}"></option>`).join('');
  const v = await ask({
    title,
    html: `<label class="stack"><span>${esc(t('floor.room_name'))}</span><input id="flRoomName" class="ctl" maxlength="32" autocomplete="off" list="flRoomNames" value="${esc(cur || '')}"></label>
      <datalist id="flRoomNames">${opts}</datalist><p class="muted small">${esc(t('floor.room_name_tip'))}</p>`,
    buttons: [{ label: t('common.cancel'), value: null }, ...(del ? [{ label: t('floor.room_delete'), value: 'del', kind: 'danger' }] : []),
      { label: t('floor.room_ok'), value: 'ok', kind: 'primary', autofocus: !cur }],
  });
  if (v === 'del') return { del: true };
  if (v !== 'ok') return null;
  return { name: (($('#flRoomName') && $('#flRoomName').value) || '').trim() };
}
async function newRoom(x, y, w, h) {
  const [W, H] = dims();
  const sug = roomNames()[0] || '';
  setTimeout(() => { const i = $('#flRoomName'); if (i) { i.focus(); i.select(); } }, 30);
  const r = await nameDialog(t('floor.room_add'), sug, false);
  if (!r || !r.name) { render(); return; }
  if (rooms().some((x2) => same(x2.name, r.name))) { toast(t('floor.room_exists', { name: r.name }), 4000); render(); return; }
  F.room = r.name;
  saveRooms([...rooms(), { name: r.name, x: frac(x / W), y: frac(y / H), w: frac(w / W), h: frac(h / H) }], t('floor.room_added', { name: r.name }));
}
async function editRoom(i) {
  const cur = rooms()[i];
  if (!cur) return;
  const r = await nameDialog(t('floor.room_edit'), cur.name, true);
  if (!r) return;
  const list = rooms().map((x) => Object.assign({}, x));
  if (r.del) { list.splice(i, 1); F.room = null; saveRooms(list, t('floor.room_deleted', { name: cur.name })); return; }
  if (!r.name || r.name === cur.name) return;
  if (list.some((x, j) => j !== i && same(x.name, r.name))) { toast(t('floor.room_exists', { name: r.name }), 4000); return; }
  list[i].name = r.name; F.room = r.name;
  saveRooms(list);
}

// ---------------------------------------------------------------- auto-place by room
// a row / col: a number, a single letter (A = 1) or any text (ordered after the numbers)
function cellKey(v) {
  v = String(v || '').trim();
  if (!v) return null;
  if (/^[0-9]+$/.test(v)) return +v;
  if (/^[A-Za-z]$/.test(v)) return v.toUpperCase().charCodeAt(0) - 64;
  return v;
}
const keyCmp = (a, b) => (typeof a === 'number' && typeof b === 'number' ? a - b : typeof a === 'number' ? -1 : typeof b === 'number' ? 1 : String(a).localeCompare(String(b), undefined, { numeric: true }));
/* A room's nodes inside its rectangle: one grid cell per distinct row / col they name (rows top down, cols left to
   right); a node without one (or in a taken cell) takes the next free cell in label order. With no row / col at all
   the grid follows the rectangle's shape. -> {key: [x, y]} fractions */
export function roomGrid(room, items, W, H) {
  const out = {};
  if (!items.length) return out;
  const rk = items.map((it) => cellKey(it.row)), ck = items.map((it) => cellKey(it.col));
  const rows = [...new Set(rk.filter((v) => v !== null))].sort(keyCmp);
  const cols = [...new Set(ck.filter((v) => v !== null))].sort(keyCmp);
  let nR, nC;
  if (!rows.length && !cols.length) {
    const asp = (room.w * W) / Math.max(1e-6, room.h * H);
    nC = Math.max(1, Math.round(Math.sqrt(items.length * asp))); nR = Math.ceil(items.length / nC);
  } else {
    nR = Math.max(1, rows.length); nC = Math.max(1, cols.length);
  }
  const taken = new Set(), cell = new Array(items.length).fill(null);
  items.forEach((it, i) => {
    if (rk[i] === null || ck[i] === null) return;
    const c = [rows.indexOf(rk[i]), cols.indexOf(ck[i])];
    if (!taken.has(c.join(','))) { taken.add(c.join(',')); cell[i] = c; }
  });
  const free = (pred) => {
    for (let r = 0; r < nR + items.length; r++) {
      for (let c = 0; c < nC; c++) {
        if (r >= nR && pred) return null;
        if (!taken.has(r + ',' + c) && (!pred || pred(r, c))) { if (r >= nR) nR = r + 1; taken.add(r + ',' + c); return [r, c]; }
      }
    }
    return null;
  };
  items.forEach((it, i) => {                   // a row or a col alone: the first free cell on it
    if (cell[i] || (rk[i] === null && ck[i] === null)) return;
    cell[i] = rk[i] !== null ? free((r) => r === rows.indexOf(rk[i])) : free((r, c) => c === cols.indexOf(ck[i]));
  });
  items.forEach((it, i) => { if (!cell[i]) cell[i] = free(null); });
  const pad = 0.08;
  items.forEach((it, i) => {
    const [r, c] = cell[i];
    out[it.key] = [frac(room.x + room.w * (pad + (1 - 2 * pad) * (c + 0.5) / nC)),
      frac(room.y + room.h * (pad + (1 - 2 * pad) * (r + 0.5) / nR))];
  });
  return out;
}
async function autoPlace() {
  if (!F.plan) return;
  const rs = rooms();
  if (!rs.length) { toast(t('floor.auto_no_rooms'), 5000); return; }
  const [W, H] = dims();
  const byKey = nodeByKey();
  const pos = F.plan.nodes || {}, autos = new Set(F.plan.auto || []);
  const plan = [];                             // [{room, items}]
  const orphan = new Map();                    // a room named by nodes, not drawn here: its node count
  const drawn = new Set(rs.map((r) => r.name.toLowerCase()));
  for (const n of byKey.values()) { const r = roomOf(n); if (r && !drawn.has(r.toLowerCase())) orphan.set(r, (orphan.get(r) || 0) + 1); }
  for (const room of rs) {
    const items = [...byKey.entries()].filter(([, n]) => same(roomOf(n), room.name))
      .map(([key, n]) => ({ key, n, label: n.label, row: n.row, col: n.col })).sort(byLabel);
    if (items.length) plan.push({ room, items });
  }
  const all = plan.flatMap((p) => p.items);
  if (!all.length) { toast(t('floor.auto_none'), 5000); return; }
  // placed by hand: on this floor and not by an earlier auto-placement, or on another floor
  const manual = all.filter((it) => (pos[it.key] && !autos.has(it.key)) || (F.placed[it.key] && F.placed[it.key] !== F.name));
  const orphanTxt = orphan.size ? `<p class="muted small">${esc(t('floor.auto_orphans', { list: [...orphan].map(([r, c]) => `${r} (${c})`).join(', ') }))}</p>` : '';
  const body = `<p>${esc(t('floor.auto_body', { n: all.length, rooms: plan.length }))}</p>`
    + (manual.length ? `<p class="warn">${esc(t('floor.auto_manual', { n: manual.length }))}</p>` : '') + orphanTxt;
  const v = await ask({ title: t('floor.auto_title'), html: body,
    buttons: [{ label: t('common.cancel'), value: null, autofocus: true },
      ...(manual.length ? [{ label: t('floor.auto_keep'), value: 'keep', kind: 'primary' }, { label: t('floor.auto_all'), value: 'all', kind: 'danger' }]
        : [{ label: t('floor.auto_go'), value: 'all', kind: 'primary' }])] });
  if (!v) return;
  const skip = new Set(v === 'keep' ? manual.map((it) => it.key) : []);
  const nodes = {};
  for (const p of plan) {
    // the cells are worked out with every node of the room, so a kept one keeps its cell free of the others
    const g = roomGrid(p.room, p.items, W, H);
    for (const it of p.items) if (!skip.has(it.key)) nodes[it.key] = g[it.key];
  }
  if (!Object.keys(nodes).length) { toast(t('floor.auto_nothing')); return; }
  await save(nodes, t('floor.auto_done', { n: Object.keys(nodes).length }), { auto: true });
}

// ---------------------------------------------------------------- the node list (edit mode)
function listRows() {
  const byKey = nodeByKey();
  const q = ($('#flQ').value || '').trim().toLowerCase();
  const room = $('#flRoom').value, hop = $('#flHop').value, place = $('#flPlace').value || 'out';
  const pos = (F.plan && F.plan.nodes) || {};
  return [...byKey.entries()]
    .filter(([k]) => (place === 'out' ? !pos[k] : place === 'here' ? !!pos[k] : true))
    .filter(([k, n]) => !q || String(n.label).toLowerCase().includes(q) || k.includes(q) || (n.mac || '').includes(q))
    .filter(([, n]) => !room || (room === '-' ? !roomOf(n) : same(roomOf(n), room)))
    .filter(([, n]) => hop === '' || (hop === '4' ? n.hop >= 4 : String(n.hop) === hop) || (hop === '0' && n.is_root))
    .sort((a, b) => (a[1].is_root ? -1 : b[1].is_root ? 1 : 0) || roomSort(roomOf(a[1]), roomOf(b[1]))
      || byLabel(a[1], b[1]));
}
function syncListFilters() {
  const ns = [...nodeByKey().values()];
  const rs = [...new Set(ns.map(roomOf).filter(Boolean))].sort((a, b) => a.localeCompare(b, undefined, { numeric: true }));
  const sel = $('#flRoom'), cur = sel.value;
  const html = `<option value="">${esc(t('floor.f_room_all'))}</option>` + rs.map((r) => `<option value="${esc(r)}">${esc(r)}</option>`).join('')
    + `<option value="-">${esc(t('floor.f_room_none'))}</option>`;
  if (sel.dataset.h !== html) { sel.innerHTML = html; sel.dataset.h = html; sel.value = [...sel.options].some((o) => o.value === cur) ? cur : ''; }
}
function renderList() {
  syncListFilters();
  const rows = listRows();
  const pos = (F.plan && F.plan.nodes) || {};
  const shown = new Set(rows.map(([k]) => k));
  for (const k of [...F.lsel]) if (!shown.has(k)) F.lsel.delete(k);
  $('#flUnplaced').innerHTML = rows.map(([k, n]) => `<li draggable="true" data-key="${esc(k)}" tabindex="0" class="${F.lsel.has(k) ? 'on' : ''}" title="${esc(t('floor.drag_tip2'))}">`
    + `<input type="checkbox" class="fl-ck" tabindex="-1" aria-label="${esc(n.label)}"${F.lsel.has(k) ? ' checked' : ''}>`
    + `<span class="st ${esc(n.placeholder ? 'placeholder' : n.status)}"></span><span class="fl-l">${esc(n.label)}</span>`
    + `<span class="muted small fl-meta">${esc([roomOf(n), n.row || n.col ? `${n.row || '·'}/${n.col || '·'}` : ''].filter(Boolean).join(' '))}</span>`
    + `${pos[k] ? `<span class="pill-mini">${esc(t('floor.here'))}</span>` : F.placed[k] ? `<span class="muted small">${esc(F.placed[k])}</span>` : ''}</li>`).join('')
    || `<li class="muted">${esc(t('floor.list_empty'))}</li>`;
  const allBox = $('#flAll');
  allBox.checked = rows.length > 0 && rows.every(([k]) => F.lsel.has(k));
  allBox.indeterminate = !allBox.checked && rows.some(([k]) => F.lsel.has(k));
  $('#flListCount').textContent = F.lsel.size ? t('floor.n_picked', { n: F.lsel.size, of: rows.length }) : t('floor.n_shown', { n: rows.length });
  const order = rows.map(([k]) => k);
  $$('#flUnplaced li[data-key]').forEach((li) => {
    const k = li.dataset.key;
    li.onclick = (e) => {
      if (e.shiftKey && F.anchor && order.includes(F.anchor)) {
        const [a, b] = [order.indexOf(F.anchor), order.indexOf(k)].sort((x, y) => x - y);
        if (!(e.ctrlKey || e.metaKey)) F.lsel.clear();
        order.slice(a, b + 1).forEach((x) => F.lsel.add(x));
      } else if (e.ctrlKey || e.metaKey || e.target.classList.contains('fl-ck')) {
        if (F.lsel.has(k)) F.lsel.delete(k); else F.lsel.add(k);
        F.anchor = k;
      } else {
        F.lsel = new Set([k]); F.anchor = k;
      }
      renderList();
    };
    li.ondragstart = (e) => {
      const keys = F.lsel.has(k) ? order.filter((x) => F.lsel.has(x)) : [k];
      e.dataTransfer.setData('text/plain', keys.join('\n'));
      e.dataTransfer.effectAllowed = 'move';
    };
    li.onkeydown = (e) => {                     // keyboard: Enter places it (the picked ones) in the middle of what is shown
      if (e.key === ' ') { e.preventDefault(); li.onclick({ ctrlKey: true, target: li }); return; }
      if (e.key !== 'Enter') return;
      const tr = d3.zoomTransform($('#floorSvg'));
      const r = $('#floorSvg').getBoundingClientRect();
      const keys = F.lsel.has(k) ? order.filter((x) => F.lsel.has(x)) : [k];
      placeAt(keys, tr.invert([r.width / 2, r.height / 2]));
    };
  });
}
// several nodes dropped at one point: a small grid around it (GRID_PX apart on screen), in the order given
function placeAt(keys, [x, y]) {
  const [W, H] = dims();
  const cols = Math.ceil(Math.sqrt(keys.length)), rowsN = Math.ceil(keys.length / cols), g = GRID_PX / F.k;
  const nodes = {};
  keys.forEach((k, i) => {
    const c = i % cols, r = Math.floor(i / cols);
    nodes[k] = [frac((x + (c - (cols - 1) / 2) * g) / W), frac((y + (r - (rowsN - 1) / 2) * g) / H)];
  });
  const byKey = nodeByKey();
  const one = keys.length === 1 ? (byKey.get(keys[0]) || {}).label || keys[0] : null;
  F.lsel.clear();
  F.sel = new Set(keys);
  return save(nodes, one ? t('floor.placed', { label: one }) : t('floor.placed_n', { n: keys.length }));
}
function removeKeys(keys) {
  const pos = (F.plan && F.plan.nodes) || {};
  keys = keys.filter((k) => pos[k]);
  if (!keys.length) return;
  const byKey = nodeByKey(), nodes = {};
  keys.forEach((k) => { nodes[k] = null; F.sel.delete(k); });
  save(nodes, keys.length === 1 ? t('floor.removed', { label: (byKey.get(keys[0]) || {}).label || keys[0] }) : t('floor.removed_n', { n: keys.length }));
}

// ---------------------------------------------------------------- drag placed nodes (edit mode; the picked ones together)
let dragged = null;
function dragStart(e, d) {
  hoverNode(null, null);
  const group = F.sel.has(d.key) && F.sel.size > 1
    ? d3.selectAll('#flNodesG g.fl-node').filter((x) => F.sel.has(x.key)).data() : [d];
  dragged = { d, moved: false, group: group.map((p) => ({ p, x0: p.x, y0: p.y })), sx: e.x, sy: e.y };
}
function dragMove(e) {
  if (!dragged) return;
  dragged.moved = true;
  const [W, H] = dims();
  const dx = e.x - dragged.sx, dy = e.y - dragged.sy;
  for (const g of dragged.group) { g.p.x = Math.max(0, Math.min(W, g.x0 + dx)); g.p.y = Math.max(0, Math.min(H, g.y0 + dy)); }
  const keys = new Set(dragged.group.map((g) => g.p.key));
  d3.selectAll('#flNodesG g.fl-node').filter((x) => keys.has(x.key))
    .attr('transform', (x) => `translate(${x.x},${x.y}) scale(${1 / F.k})`).classed('dragging', true);
  const lr = $('#flList').getBoundingClientRect(), se = e.sourceEvent;
  $('#flList').classList.toggle('drop', !!se && se.clientX >= lr.left && se.clientX <= lr.right && se.clientY >= lr.top && se.clientY <= lr.bottom);
}
function dragEnd() {
  const g = dragged;
  dragged = null;
  d3.selectAll('#flNodesG g.fl-node').classed('dragging', false);
  if (!g || !g.moved) return;
  const off = $('#flList').classList.contains('drop');
  $('#flList').classList.remove('drop');
  const [W, H] = dims();
  if (off) { removeKeys(g.group.map((x) => x.p.key)); return; }
  const nodes = {};
  for (const x of g.group) nodes[x.p.key] = [frac(x.p.x / W), frac(x.p.y / H)];
  save(nodes);
}

// ---------------------------------------------------------------- box select / draw a room
/* edit mode: a drag on the empty plan (or over a room not picked) boxes the nodes in (shift / ctrl: added to the
   picked ones); Space + drag or a middle-button drag pans. Out of edit mode a plain drag pans, shift / ctrl + drag
   boxes. Drawing a room: the drag is the room */
let box = null;
function boxStart(e) {
  if (!F.plan || e.button || F.space) return;
  const tgt = e.target, add = e.shiftKey || e.ctrlKey || e.metaKey;
  if (F.draw) {
    if (!F.edit) return;
  } else {
    if (tgt.closest && tgt.closest('.fl-node')) return;                      // a node: its click / drag
    if (F.edit) { if (!add && tgt.closest && tgt.closest('.fl-room.on')) return; }   // the picked room: moved
    else if (!add) return;
  }
  e.preventDefault(); e.stopPropagation();
  const [x, y] = d3.pointer(e, $('#flVp'));
  box = { x0: x, y0: y, x, y, room: F.draw, add };
  d3.select('#flBox').attr('class', 'fl-box' + (F.draw ? ' room' : '')).attr('display', null)
    .attr('x', x).attr('y', y).attr('width', 0).attr('height', 0).attr('stroke-width', 1.5 / F.k);
  window.addEventListener('mousemove', boxMove);
  window.addEventListener('mouseup', boxEnd, { once: true });
}
function boxMove(e) {
  if (!box) return;
  const [W, H] = dims();
  const [x, y] = d3.pointer(e, $('#flVp'));
  box.x = box.room ? Math.max(0, Math.min(W, x)) : x; box.y = box.room ? Math.max(0, Math.min(H, y)) : y;
  d3.select('#flBox').attr('x', Math.min(box.x0, box.x)).attr('y', Math.min(box.y0, box.y))
    .attr('width', Math.abs(box.x - box.x0)).attr('height', Math.abs(box.y - box.y0));
}
function boxEnd() {
  window.removeEventListener('mousemove', boxMove);
  const b = box;
  box = null;
  d3.select('#flBox').attr('display', 'none');
  if (!b) return;
  const x = Math.min(b.x0, b.x), y = Math.min(b.y0, b.y), w = Math.abs(b.x - b.x0), h = Math.abs(b.y - b.y0);
  if (!b.room && w * F.k < BOX_MIN_PX && h * F.k < BOX_MIN_PX) return;     // a click: the plan's / the room's own
  F.boxAt = Date.now();                      // the click that ends the drag is not an empty-plan click
  if (b.room) {
    if (w * F.k < 12 || h * F.k < 12) return;
    setDraw(false);
    newRoom(x, y, w, h);
    return;
  }
  if (!b.add) F.sel.clear();
  F.room = null;
  d3.selectAll('#flNodesG g.fl-node').each((d) => { if (d.x >= x && d.x <= x + w && d.y >= y && d.y <= y + h) F.sel.add(d.key); });
  render();
}

function fit(dur) {
  const svg = $('#floorSvg');
  const w = svg.clientWidth, h = svg.clientHeight;
  if (!w || !h) { F.fitted = false; return; }
  const [W, H] = dims();
  const k = Math.min(w / (W + 40), h / (H + 40));
  const tr = d3.zoomIdentity.translate((w - k * W) / 2, (h - k * H) / 2).scale(k);
  const s = d3.select(svg);
  if (dur && !S.reduced) s.transition().duration(dur).call(F.zoom.transform, tr); else s.call(F.zoom.transform, tr);
}

// ---------------------------------------------------------------- floor actions
async function addFloor() {
  const v = await ask({
    title: t('floor.add_title'),
    html: `<label class="stack"><span>${esc(t('floor.name'))}</span><input id="flNewName" class="ctl" maxlength="64" autocomplete="off" spellcheck="false" placeholder="1F"></label>
      <p class="muted small">${esc(t('floor.name_rule'))}</p>`,
    buttons: [{ label: t('common.cancel'), value: null }, { label: t('floor.add'), value: 'ok', kind: 'primary' }],
  });
  if (v !== 'ok') return;
  const name = ($('#flNewName') ? $('#flNewName').value : '').trim();
  if (!NAME_RE.test(name)) { toast(t('floor.bad_name'), 4000); return; }
  if (F.plans.some((p) => p.name === name)) { toast(t('floor.exists', { name }), 4000); return; }
  try { await api('/api/floorplans/' + encodeURIComponent(name), { title: name }); } catch (e) { toast(errText(e), 5000); return; }
  await loadPlans(name);
  toast(t('floor.added', { name }));
}
async function uploadImage(file) {
  if (!file || !F.name) return;
  if (file.size > F.max) { toast(t('floor.too_large', { mb: Math.round(F.max / 1048576) }), 5000); return; }
  if (F.plan && F.plan.image) {
    const v = await ask({ title: t('floor.replace_title'), html: `<p>${esc(t('floor.replace_body', { name: F.plan.title || F.name }))}</p>`,
      buttons: [{ label: t('common.cancel'), value: null, autofocus: true }, { label: t('floor.replace'), value: 'ok', kind: 'primary' }] });
    if (v !== 'ok') return;
  }
  try {
    const r = await fetch(apiUrl('/api/floorplans/' + encodeURIComponent(F.name) + '/image'), { method: 'PUT', headers: { 'Content-Type': file.type || 'application/octet-stream' }, body: file });
    const j = await r.json();
    if (!r.ok) { const e = new Error(j.error || 'HTTP ' + r.status); e.code = j.code; e.body = j; throw e; }
    F.plan = j.plan; F.fitted = false;
    toast(t('floor.image_ok', { w: Math.round(j.plan.w || 0), h: Math.round(j.plan.h || 0) }));
  } catch (e) { toast(errText(e), 6000); }
  gate(); render();
}
async function deleteFloor() {
  if (!F.plan) return;
  const n = Object.keys(F.plan.nodes || {}).length;
  const v = await ask({ title: t('floor.delete_title'), html: `<p>${esc(t('floor.delete_body', { name: F.plan.title || F.name, n }))}</p>`,
    buttons: [{ label: t('common.cancel'), value: null, autofocus: true }, { label: t('floor.delete'), value: 'ok', kind: 'danger-fill' }] });
  if (v !== 'ok') return;
  try { await api('/api/floorplans/' + encodeURIComponent(F.name), {}, 'DELETE'); } catch (e) { toast(errText(e), 5000); return; }
  toast(t('floor.deleted', { name: F.name }));
  F.hist.clear();                            // its nodes are on no floor now: the other floors' steps may name them
  F.name = null;
  try { localStorage.removeItem('canopy-floor'); } catch (e) { /* storage blocked */ }
  loadPlans();
}
async function importCsv(file) {
  if (!file || !F.name) return;
  const text = await file.text();
  const url = (dry) => apiUrl(`/api/floorplans/${encodeURIComponent(F.name)}/import?mode=merge${dry ? '&dry_run=1' : ''}`);
  let r, j;
  try { r = await fetch(url(true), { method: 'POST', headers: { 'Content-Type': 'text/csv' }, body: text }); j = await r.json(); }
  catch (e) { toast(errText(e), 5000); return; }
  const errs = (j.errors || []).slice(0, 8).map((x) => `<li>${esc(t('floor.csv_line', { line: x.line, mac: x.mac || '', e: x.error }))}</li>`).join('');
  const v = await ask({ title: t('floor.import_title'),
    html: `<p>${esc(t('floor.import_sum', { set: j.set || 0, removed: j.removed || 0, rows: j.rows || 0 }))}</p>${errs ? `<p class="bad">${esc(t('floor.import_errors', { n: j.errors.length }))}</p><ul class="small">${errs}</ul>` : ''}`,
    buttons: r.ok ? [{ label: t('common.cancel'), value: null, autofocus: true }, { label: t('floor.import'), value: 'ok', kind: 'primary' }] : [{ label: t('common.close'), value: null }] });
  if (v !== 'ok') return;
  try { r = await fetch(url(false), { method: 'POST', headers: { 'Content-Type': 'text/csv' }, body: text }); j = await r.json(); }
  catch (e) { toast(errText(e), 5000); return; }
  if (!r.ok) { toast(j.error || 'HTTP ' + r.status, 5000); return; }
  toast(t('floor.imported', { n: j.count }));
  F.hist.clear();                            // positions replaced wholesale (here and on the floors it took nodes from)
  await loadPlans(F.name);
}

export function initFloor() {
  // a box drag (edit mode: any drag on the empty plan; else shift / ctrl) and a room drawn do not pan; Space or the
  // middle button always does
  F.zoom = d3.zoom().scaleExtent([0.05, 8])
    .filter((e) => {
      if (e.type === 'wheel') return true;
      if (e.type === 'mousedown') {
        if (e.button === 1) return true;
        if (e.button || e.ctrlKey) return false;
        if (F.space) return true;
        return !(F.plan && (F.edit || e.shiftKey || e.metaKey));
      }
      return !e.ctrlKey && !e.button;
    })
    .on('zoom', (e) => {
      d3.select('#flVp').attr('transform', e.transform);
      if (F.k !== e.transform.k) {
        F.k = e.transform.k;
        d3.selectAll('#flNodesG g.fl-node').attr('transform', (d) => `translate(${d.x},${d.y}) scale(${1 / F.k})`);
        d3.selectAll('#flLinksG line').attr('stroke-width', linkW);
        if (!F._zraf) F._zraf = requestAnimationFrame(() => { F._zraf = 0; renderRoomLabels(); drawSel(); });
        clearTimeout(F._rz); F._rz = setTimeout(() => { renderRooms(); declutter(); }, 60);
      }
    });
  d3.select('#floorSvg').call(F.zoom).on('dblclick.zoom', null);
  const svg = $('#floorSvg');
  svg.addEventListener('mousedown', (e) => { if (e.button === 1) e.preventDefault(); });   // no autoscroll: it pans
  svg.addEventListener('mousedown', boxStart, true);
  const setSpace = (v) => { F.space = v; svg.classList.toggle('panning', v); };
  const typing = () => $('#dlg').open || /^(INPUT|SELECT|TEXTAREA)$/.test((document.activeElement || {}).tagName || '');
  document.addEventListener('keydown', (e) => {
    if (e.code !== 'Space' || !vis() || typing() || e.repeat) return;
    if ((document.activeElement || {}).tagName === 'BUTTON') return;
    e.preventDefault(); setSpace(true);
  });
  document.addEventListener('keyup', (e) => { if (e.code === 'Space' && F.space) setSpace(false); });
  window.addEventListener('blur', () => { if (F.space) setSpace(false); });
  svg.addEventListener('click', (e) => {               // a click on the empty plan lets go of the picked nodes / room
    if (e.target.closest && (e.target.closest('.fl-node') || e.target.closest('.fl-room'))) return;
    if (Date.now() - (F.boxAt || 0) < 300) return;
    if (F.sel.size || F.room) { F.sel.clear(); F.room = null; render(); }
    if (!F.edit && selectedMac()) closeNode();
  });
  svg.addEventListener('dragover', (e) => { if (F.edit && F.plan) { e.preventDefault(); e.dataTransfer.dropEffect = 'move'; } });
  svg.addEventListener('drop', (e) => {
    const keys = (e.dataTransfer.getData('text/plain') || '').split('\n').map((x) => x.trim()).filter(Boolean);
    if (!F.edit || !F.plan || !keys.length) return;
    e.preventDefault();
    placeAt(keys, d3.pointer(e, $('#flVp')));
  });
  document.addEventListener('keydown', (e) => {
    if (!vis() || typing()) return;
    if (e.key === 'Escape' && (F.draw || F.sel.size)) { setDraw(false); F.sel.clear(); render(); }
    if (!F.edit) return;
    // by the key's place (e.code): Z / Y also under a Korean keyboard layout
    const mod = (e.ctrlKey || e.metaKey) && !e.altKey;
    if (mod && e.code === 'KeyZ') { e.preventDefault(); undo(e.shiftKey); return; }
    if (mod && e.code === 'KeyY') { e.preventDefault(); undo(true); return; }
    if ((e.key === 'Delete' || e.key === 'Backspace') && F.room && !F.sel.size) {
      const i = rooms().findIndex((r) => r.name === F.room);
      if (i >= 0) { e.preventDefault(); editRoom(i); }
    } else if ((e.key === 'Delete' || e.key === 'Backspace') && F.sel.size && !(document.activeElement || {}).closest?.('.fl-node')) {
      e.preventDefault(); removeKeys([...F.sel]);
    }
  });
  $$('#mapMode button').forEach((b) => { b.onclick = () => setMode(b.dataset.mm, true); });
  $('#flSel').onchange = (e) => openPlan(e.target.value || null);
  $('#flAdd').onclick = addFloor;
  $('#flImg').onchange = (e) => { uploadImage(e.target.files[0]); e.target.value = ''; };
  $('#flEdit').checked = false;                // (a reload's restored tick would show edit mode while off)
  $('#flEdit').onchange = (e) => {
    F.edit = e.target.checked;
    if (!F.edit) { F.sel.clear(); F.room = null; }
    // edit mode starts without the picks focusing made (Delete / a drag there act on the picked nodes)
    else { for (const k of F.fpick) F.sel.delete(k); }
    F.fpick.clear();
    gate(); render();
  };
  $('#flRoomDraw').onclick = () => setDraw(!F.draw);
  $('#flAuto').onclick = autoPlace;
  $('#flUndo').onclick = () => undo(false);
  $('#flRedo').onclick = () => undo(true);
  on('map-text', () => render());
  $('#flFit').onclick = () => fit(300);
  $('#flDel').onclick = () => { $('#flMore').open = false; deleteFloor(); };
  $('#flCsvIn').onchange = (e) => { $('#flMore').open = false; importCsv(e.target.files[0]); e.target.value = ''; };
  for (const id of ['#flQ', '#flRoom', '#flHop', '#flPlace']) $(id).addEventListener(id === '#flQ' ? 'input' : 'change', () => renderList());
  $('#flAll').onchange = (e) => {
    const keys = listRows().map(([k]) => k);
    if (e.target.checked) keys.forEach((k) => F.lsel.add(k)); else keys.forEach((k) => F.lsel.delete(k));
    renderList();
  };
  // the topology's search and group highlight (map.js reads the box first)
  $('#search').addEventListener('input', () => setTimeout(render, 0));
  on('groups-filter', () => render());
  on('map-lines', () => render());
  on('floor-fit-sel', () => { if (vis()) fitSel(); });
  on('map-center', (mac) => { if (vis()) centerOn(mac); });
  on('state', () => render());
  on('map-select', () => render());
  on('route', (r) => { if (r === 'map' && F.mode === 'floor') { loadPlans(); setTimeout(() => { if (!F.fitted) render(); }, 40); } });
  on('lang', () => { if (vis()) { gate(); render(); } });
  let m = 'tree';
  try { m = localStorage.getItem('canopy-map-mode') || 'tree'; } catch (e) { /* storage blocked */ }
  setMode(m, false);
}
