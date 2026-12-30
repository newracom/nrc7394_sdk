/* Compare (P5, the Replay view's second tab): two states of the tree - now, N minutes ago, a time, or a saved
   snapshot - and what changed between them (GET /api/snapshot/diff): new and gone nodes, parent / hop / status
   changes, RSSI moves over a threshold; the tree of B with the changes marked (the gone ones as ghosts under their old
   parent), the table, CSV. Saved snapshots: POST / GET / DELETE /api/snapshots. */
import { $, $$, S, on, emit, api, apiUrl, toast, esc, has, fmtDateTime } from './core.js';
import { t, errText } from './i18n.js';
import { ask } from './dialog.js';
import { makeTreeView, nodesFromState, legendHtml } from './treeview.js';
import { stText } from './history.js';
import { toInput, fromInput } from './replay.js';
import { setDiffMarks } from './map.js';

const KINDS = ['added', 'removed', 'parent', 'hop', 'status', 'rssi'];
const MARK = { added: 'add', removed: 'gone', parent: 'parent', hop: 'hop', status: 'status', rssi: 'rssi' };
const D = { snaps: [], data: null, view: null, filter: null };
const NAME_RE = /^[A-Za-z0-9_-][A-Za-z0-9_.-]{0,63}$/;

// ---------------------------------------------------------------- the two sides
function sideHtml(side, kind, ago) {
  return `<span class="df-lbl">${side}</span>
    <select class="ctl sm" data-k="kind" aria-label="${esc(t('diff.side', { s: side }))}">
      ${['now', 'ago', 't', 'snap'].map((k) => `<option value="${k}"${k === kind ? ' selected' : ''}>${esc(t('diff.k_' + k))}</option>`).join('')}
    </select>
    <span class="inline" data-for="ago"><input type="number" class="ctl sm num" data-k="ago" min="1" max="527040" value="${ago}"><span class="unit">${esc(t('diff.min_ago'))}</span></span>
    <input type="datetime-local" class="ctl sm" data-k="t" data-for="t">
    <select class="ctl sm df-snapsel" data-k="snap" data-for="snap"></select>`;
}
function syncSide(el) {
  const k = $('[data-k="kind"]', el).value;
  $$('[data-for]', el).forEach((x) => { x.hidden = x.dataset.for !== k; });
}
function ref(el) {
  const k = $('[data-k="kind"]', el).value;
  if (k === 'now') return 'now';
  if (k === 'ago') return 'ago:' + Math.max(1, +$('[data-k="ago"]', el).value || 60);
  if (k === 't') { const ts = fromInput($('[data-k="t"]', el).value); return has(ts) ? 't:' + ts : null; }
  const s = $('[data-k="snap"]', el).value;
  return s ? 'snap:' + s : null;
}
function fillSnapSelects() {
  $$('.df-snapsel').forEach((sel) => {
    const keep = sel.value;
    sel.innerHTML = D.snaps.map((s) => `<option value="${esc(s.name)}">${esc(s.name)} · ${esc(fmtDateTime(s.ts))}</option>`).join('')
      || `<option value="">${esc(t('diff.no_snaps'))}</option>`;
    if ([...sel.options].some((o) => o.value === keep)) sel.value = keep;
  });
}

// ---------------------------------------------------------------- saved snapshots
async function loadSnaps() {
  try { D.snaps = (await api('/api/snapshots')).snapshots; } catch (e) { D.snaps = []; }
  fillSnapSelects();
  $('#dfSnaps tbody').innerHTML = D.snaps.map((s) => `<tr>
      <td class="mono">${esc(s.name)}</td><td>${esc(fmtDateTime(s.ts))}</td><td class="num">${s.count}</td>
      <td class="small muted">${esc(s.source === 'history' ? t('diff.from_history') : t('diff.from_live'))}</td><td class="small">${esc(s.note || '')}</td>
      <td class="df-btns"><button type="button" class="btn sm" data-use="A" data-name="${esc(s.name)}">${esc(t('diff.as_a'))}</button><button type="button" class="btn sm" data-use="B" data-name="${esc(s.name)}">${esc(t('diff.as_b'))}</button><button type="button" class="btn icon sm danger" data-del="${esc(s.name)}" title="${esc(t('diff.delete'))}" aria-label="${esc(t('diff.delete'))} ${esc(s.name)}">&times;</button></td></tr>`).join('')
    || `<tr><td colspan="6" class="muted">${esc(t('diff.no_snaps'))}</td></tr>`;
  $$('#dfSnaps [data-use]').forEach((b) => {
    b.onclick = () => {
      const el = $(b.dataset.use === 'A' ? '#dfA' : '#dfB');
      $('[data-k="kind"]', el).value = 'snap'; syncSide(el); $('[data-k="snap"]', el).value = b.dataset.name;
    };
  });
  $$('#dfSnaps [data-del]').forEach((b) => {
    b.onclick = async () => {
      const v = await ask({ title: t('diff.delete_title'), html: `<p>${esc(t('diff.delete_body', { name: b.dataset.del }))}</p>`,
        buttons: [{ label: t('common.cancel'), value: null, autofocus: true }, { label: t('diff.delete'), value: 'ok', kind: 'danger-fill' }] });
      if (v !== 'ok') return;
      try { await api('/api/snapshots/' + encodeURIComponent(b.dataset.del), {}, 'DELETE'); toast(t('diff.deleted', { name: b.dataset.del })); }
      catch (e) { toast(errText(e), 5000); }
      loadSnaps();
    };
  });
}
async function saveSnap() {
  const name = $('#dfName').value.trim();
  if (!NAME_RE.test(name)) { toast(t('floor.bad_name'), 4000); $('#dfName').focus(); return; }
  if (D.snaps.some((s) => s.name === name)) {
    const v = await ask({ title: t('diff.overwrite_title'), html: `<p>${esc(t('diff.overwrite_body', { name }))}</p>`,
      buttons: [{ label: t('common.cancel'), value: null, autofocus: true }, { label: t('diff.overwrite'), value: 'ok', kind: 'primary' }] });
    if (v !== 'ok') return;
  }
  try {
    const r = await api('/api/snapshots', { name, note: $('#dfNote').value.trim() });
    toast(t('diff.saved', { name, n: r.count }));
    $('#dfName').value = ''; $('#dfNote').value = '';
  } catch (e) { toast(errText(e), 5000); }
  loadSnaps();
}

// ---------------------------------------------------------------- compare
function query() {
  const a = ref($('#dfA')), b = ref($('#dfB'));
  if (!a || !b) { toast(t('diff.pick'), 4000); return null; }
  return `a=${encodeURIComponent(a)}&b=${encodeURIComponent(b)}&rssi_db=${Math.max(1, Math.min(60, +$('#dfRssi').value || 10))}`;
}
async function compare() {
  const q = query();
  if (!q) return;
  $('#dfRun').disabled = true;
  try { D.data = await api('/api/snapshot/diff?' + q); } catch (e) { toast(errText(e), 6000); D.data = null; }
  $('#dfRun').disabled = false;
  $('#dfCsv').href = apiUrl('/api/snapshot/diff?' + q + '&format=csv');
  D.filter = null;
  D.view.refit();
  paint();
}
function sideText(m) {
  if (!m) return '';
  const when = fmtDateTime(m.ts);
  if (m.kind === 'live') return t('diff.k_now') + ' · ' + when;
  if (m.kind === 'snapshot') return `${m.name} · ${when}`;
  return when + (m.partial ? ' · ' + t('diff.partial') : '');
}
function rowsOf(d) {
  const L = (k, lab) => lab || (d.labels && d.labels[k]) || k || '—';
  const out = [];
  for (const r of d.added) out.push({ k: 'added', mac: r.mac, label: r.label, before: '—', after: `${stText(r.status)} · ${L(r.parent, r.parent_label)} · hop ${has(r.hop) ? r.hop : '?'}` });
  for (const r of d.removed) out.push({ k: 'removed', mac: r.mac, label: r.label, before: `${stText(r.status)} · ${L(r.parent, r.parent_label)} · hop ${has(r.hop) ? r.hop : '?'}`, after: '—' });
  for (const r of d.parent) out.push({ k: 'parent', mac: r.mac, label: r.label, before: L(r.from, r.from_label), after: L(r.to, r.to_label) });
  for (const r of d.hop) out.push({ k: 'hop', mac: r.mac, label: r.label, before: r.from, after: r.to, delta: (r.delta > 0 ? '+' : '') + r.delta });
  for (const r of d.status) out.push({ k: 'status', mac: r.mac, label: r.label, before: stText(r.from), after: stText(r.to) });
  for (const r of d.rssi) out.push({ k: 'rssi', mac: r.mac, label: r.label, before: r.from + ' dBm', after: r.to + ' dBm', delta: (r.delta > 0 ? '+' : '') + r.delta });
  return out;
}
function marks(d) {
  const m = new Map(), txt = new Map();
  for (const r of rowsOf(d)) {
    if (!m.has(r.mac)) m.set(r.mac, MARK[r.k]);
    txt.set(r.mac, (txt.has(r.mac) ? txt.get(r.mac) + '\n' : '') + `${t('diff.kind.' + r.k)}: ${r.before} → ${r.after}`);
  }
  return { m, txt };
}
function paint() {
  const d = D.data;
  $('#dfOut').hidden = !d;
  if (!d) return;
  $('#dfHead').textContent = `A ${sideText(d.a)}  →  B ${sideText(d.b)}  ·  ${t('diff.rssi_over', { n: d.rssi_db })}`;
  const total = KINDS.reduce((a, k) => a + d.counts[k], 0);
  $('#dfChips').innerHTML = `<button type="button" class="chip${D.filter ? '' : ' on'}" data-f="">${esc(t('diff.all'))} <b>${total}</b></button>`
    + KINDS.map((k) => `<button type="button" class="chip df-c-${k}${D.filter === k ? ' on' : ''}" data-f="${k}"${d.counts[k] ? '' : ' disabled'}>${esc(t('diff.kind.' + k))} <b>${d.counts[k]}</b></button>`).join('');
  $$('#dfChips [data-f]').forEach((b) => { b.onclick = () => { D.filter = b.dataset.f || null; paint(); }; });
  const rows = rowsOf(d).filter((r) => !D.filter || r.k === D.filter);
  $('#dfTable tbody').innerHTML = rows.map((r) => `<tr data-mac="${esc(r.mac)}" tabindex="0">
      <td><span class="pill-mini df-p-${r.k}">${esc(t('diff.kind.' + r.k))}</span></td><td>${esc(r.label || r.mac)} <span class="mono muted small">${esc(r.mac.slice(-8))}</span></td>
      <td>${esc(r.before)}</td><td>${esc(r.after)}</td><td class="num">${esc(r.delta || '')}</td></tr>`).join('')
    || `<tr><td colspan="5" class="muted">${esc(t('diff.none'))}</td></tr>`;
  $$('#dfTable tbody tr[data-mac]').forEach((tr) => {
    const go = () => { if (S.state && S.state.nodes[tr.dataset.mac]) emit('select-node', tr.dataset.mac); else toast(t('diff.not_live')); };
    tr.onclick = go; tr.onkeydown = (e) => { if (e.key === 'Enter') go(); };
  });
  // the tree of B, the changes marked; the gone nodes as ghosts under their parent in A
  const { m, txt } = marks(d);
  const nodes = nodesFromState(d.states.b, d.labels, d.roots);
  for (const [mac, v] of Object.entries(d.states.a)) {
    if (d.states.b[mac]) continue;
    nodes[mac] = { mac, status: v[0], parent: nodes[v[1]] ? v[1] : null, hop: v[2], rssi: v[3], label: d.labels[mac] || mac.slice(-8), placeholder: false };
  }
  for (const [mac, mk] of m) if (nodes[mac]) { nodes[mac].mark = mk; nodes[mac].markText = txt.get(mac); }
  D.view.render(nodes);
  $('#dfMapBtn').hidden = !(d.b && d.b.kind === 'live');
}
function toMap() {
  const d = D.data;
  if (!d) return;
  setDiffMarks(marks(d).m, `${sideText(d.a)} → ${t('diff.k_now')}`);
  location.hash = '#/map';
}

export function initDiff() {
  $('#dfA').innerHTML = sideHtml('A', 'ago', 60);
  $('#dfB').innerHTML = sideHtml('B', 'now', 10);
  ['#dfA', '#dfB'].forEach((id) => {
    const el = $(id);
    $('[data-k="kind"]', el).onchange = () => { syncSide(el); if ($('[data-k="kind"]', el).value === 't' && !$('[data-k="t"]', el).value) $('[data-k="t"]', el).value = toInput(Date.now() / 1000 - 3600); };
    syncSide(el);
  });
  D.view = makeTreeView($('#dfTree'), { onPick: (mac) => { if (S.state && S.state.nodes[mac]) emit('select-node', mac); } });
  $('#dfLegend').innerHTML = legendHtml(['add', 'gone', 'parent', 'status', 'rssi']);
  $('#dfRun').onclick = compare;
  $('#dfSave').onclick = saveSnap;
  $('#dfName').onkeydown = (e) => { if (e.key === 'Enter') saveSnap(); };
  $('#dfFit').onclick = () => D.view.fit(250);
  $('#dfMapBtn').onclick = toMap;
  on('replay-tab', (tab) => { if (tab === 'diff' && S.route === 'replay') { loadSnaps(); if (D.data) setTimeout(() => D.view.fit(0), 30); } });
  on('route', (r) => { if (r === 'replay') loadSnaps(); });
  on('lang', () => {
    $$('.df-side [data-k="kind"] option').forEach((o) => { o.textContent = t('diff.k_' + o.value); });
    $$('.df-side .unit').forEach((u) => { u.textContent = t('diff.min_ago'); });
    $('#dfLegend').innerHTML = legendHtml(['add', 'gone', 'parent', 'status', 'rssi']);
    if (S.route === 'replay') { loadSnaps(); paint(); }
  });
  on('tz', () => { if (S.route === 'replay') { loadSnaps(); paint(); } });
}
