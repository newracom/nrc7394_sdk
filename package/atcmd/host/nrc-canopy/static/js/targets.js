/* Target picker (Control: FOTA chain, Send; Settings > Node settings): every node or the nodes picked in one table.
   Its spec is what the server's targets take (canopy/targets.py): {kind: all|macs, macs, include_offline,
   include_monitor_only} (kind groups: still resolved here, no longer built by the picker). The count
   and the hop split are worked out here the same way (online / stale / unreported; offline only when asked). */
import { $, S, on, api, esc } from './core.js';
import { t } from './i18n.js';

const REACHABLE = new Set(['online', 'stale', 'unreported']);
let GROUPS = { groups: {}, members: {} };
let groupsTs = 0;

async function loadGroups() {
  if (Date.now() - groupsTs < 5000) return GROUPS;
  try { GROUPS = await api('/api/groups?members=1'); groupsTs = Date.now(); } catch (e) { /* keep the last */ }
  return GROUPS;
}

const realNodes = () => Object.values((S.state && S.state.nodes) || {}).filter((n) => !n.placeholder);

export function resolveLocal(spec) {
  const nodes = {}; realNodes().forEach((n) => { nodes[n.mac] = n; });
  let want = [];
  if (spec.kind === 'all') want = Object.keys(nodes);
  else if (spec.kind === 'groups') { const s = new Set(); (spec.groups || []).forEach((g) => (GROUPS.members[g] || []).forEach((m) => s.add(m))); want = [...s]; }
  else want = spec.macs || [];
  const macs = [], offline = [], skipped = [];
  want.forEach((m) => {
    const n = nodes[m];
    if (n && n.monitor_only && !spec.include_monitor_only) skipped.push(m);
    else if (!n || REACHABLE.has(n.status) || spec.include_offline) macs.push(m);
    else offline.push(m);
  });
  const hops = {};
  macs.forEach((m) => { const h = nodes[m] && Number.isInteger(nodes[m].hop) && nodes[m].hop >= 0 ? String(nodes[m].hop) : '?'; hops[h] = (hops[h] || 0) + 1; });
  return { macs, offline, skipped, hops };
}

export function hopText(hops) {
  return Object.keys(hops).sort((a, b) => (a === '?') - (b === '?') || +a - +b).map((h) => `${h}:${hops[h]}`).join(' · ') || '—';
}

/* One node table for every target pick (C7-C9): quick picks above it - All (kind all: every node when the send runs,
   one joined later too), a group / room / hop added, the nodes whose firmware differs from the image (FOTA), none -
   and the nodes as a sortable table (name, room, hop, status, version) to tick one by one. opts.fota: the version
   column marks a node whose FWID differs from opts.target() (the image picked). */
const roomOf = (n) => String((n && n.room) || '').trim();
const cellCmp = (a, b) => {
  a = String(a ?? '').trim(); b = String(b ?? '').trim();
  return a === b ? 0 : a === '' ? 1 : b === '' ? -1 : a.localeCompare(b, undefined, { numeric: true, sensitivity: 'base' });
};
const STATUS_ORDER = { online: 0, stale: 1, unreported: 2, disconnected: 3, unseen: 4 };
const SORTS = {
  label: (a, b) => cellCmp(a.label, b.label),
  room: (a, b) => cellCmp(roomOf(a), roomOf(b)) || cellCmp(a.row, b.row) || cellCmp(a.col, b.col),
  hop: (a, b) => (Number.isInteger(a.hop) ? a.hop : 99) - (Number.isInteger(b.hop) ? b.hop : 99),
  status: (a, b) => (STATUS_ORDER[a.status] ?? 9) - (STATUS_ORDER[b.status] ?? 9),
  ver: (a, b) => cellCmp(a.ver, b.ver),
};
const ROW_MAX = 600;

export function targetPicker(root, opts) {
  opts = opts || {};
  const st = { kind: opts.kind === 'macs' ? 'macs' : 'all', macs: new Set(), offline: false, mo: false, q: '',
    sort: { k: opts.fota ? 'ver' : 'room', d: 1 } };
  const listeners = [];
  const id = root.id;
  const target = () => (opts.target ? opts.target() || '' : '');
  root.classList.add('tpick');
  root.innerHTML = `
    <div class="tp-head">
      <button type="button" class="btn sm tp-all" aria-pressed="false"></button>
      <select class="ctl sm tp-add" data-add="group"></select>
      <select class="ctl sm tp-add" data-add="room"></select>
      <select class="ctl sm tp-add" data-add="hop"></select>
      ${opts.fota ? '<button type="button" class="btn sm tp-diff"></button>' : ''}
      <button type="button" class="btn sm tp-clear"></button>
      <label class="check small"><input type="checkbox" class="tp-off"> <span class="tp-off-l"></span></label>
      <label class="check small"><input type="checkbox" class="tp-mo"> <span class="tp-mo-l"></span></label>
      <span class="spacer"></span>
      <span class="tp-sum mono small"></span>
    </div>
    <div class="tp-search"><input type="search" class="ctl sm tp-q"><span class="muted small tp-n"></span></div>
    <div class="tp-tablewrap"><table class="data compact tp-table"><thead><tr>
      <th class="ck"><input type="checkbox" class="tp-allck"></th><th data-k="label"></th><th data-k="room"></th><th data-k="hop" class="num"></th>
      <th data-k="status"></th><th data-k="ver"></th></tr></thead><tbody></tbody></table></div>`;
  const $r = (s) => root.querySelector(s);

  const nodesNow = () => realNodes();
  const reachable = (n) => (REACHABLE.has(n.status) || st.offline) && !(n.monitor_only && !st.mo);
  function spec() {
    const s = { kind: st.kind, include_offline: st.offline, include_monitor_only: st.mo };
    if (st.kind === 'macs') s.macs = [...st.macs];
    return s;
  }
  function changed() { renderSum(); listeners.forEach((fn) => fn(spec())); }
  function renderSum() {
    const r = resolveLocal(spec());
    $r('.tp-sum').textContent = t('tgt.summary', { n: r.macs.length, hops: hopText(r.hops) }) + (r.offline.length ? ' · ' + t('tgt.offline_n', { n: r.offline.length }) : '')
      + (r.skipped.length ? ' · ' + t('tgt.monitor_n', { n: r.skipped.length }) : '');
    $r('.tp-sum').title = r.offline.concat(r.skipped.map((m) => m + ' (' + t('canopy.no_short') + ')')).join('\n');
  }
  const picked = (m) => (st.kind === 'all' ? true : st.macs.has(m));
  // from All to a pick: every node the send would take now, then the change
  function toMacs() {
    if (st.kind !== 'all') return;
    st.kind = 'macs';
    st.macs = new Set(nodesNow().filter(reachable).map((n) => n.mac));
  }
  function addMacs(macs) {
    if (st.kind === 'all') { st.kind = 'macs'; st.macs = new Set(); }
    macs.forEach((m) => st.macs.add(m));
    render(); changed();
  }
  function shownNodes() {
    const q = st.q.toLowerCase();
    const f = SORTS[st.sort.k] || SORTS.label;
    return nodesNow().filter((n) => !q || [n.mac, n.label, roomOf(n), (n.groups || []).join(' '), n.note || '', n.ver || ''].join(' ').toLowerCase().includes(q))
      .sort((a, b) => (f(a, b) * st.sort.d) || cellCmp(a.label, b.label));
  }
  function renderHead() {
    $r('.tp-all').textContent = t('tgt.all');
    $r('.tp-all').title = t('tgt.all_tip');
    $r('.tp-all').classList.toggle('on', st.kind === 'all');
    $r('.tp-all').setAttribute('aria-pressed', st.kind === 'all');
    $r('.tp-clear').textContent = t('tgt.clear_sel');
    $r('.tp-off-l').textContent = t('tgt.include_offline');
    $r('.tp-mo-l').textContent = t('tgt.include_monitor_only');
    $r('.tp-q').placeholder = t('tgt.search'); $r('.tp-q').setAttribute('aria-label', t('tgt.search'));
    const ns = nodesNow();
    const groups = Object.keys(GROUPS.members || {}).sort((a, b) => cellCmp(a, b));
    const rooms = [...new Set(ns.map(roomOf).filter(Boolean))].sort(cellCmp);
    const hops = [...new Set(ns.map((n) => n.hop).filter((h) => Number.isInteger(h) && h > 0))].sort((a, b) => a - b);
    const opt = (v, l) => `<option value="${esc(v)}">${esc(l)}</option>`;
    $r('[data-add="group"]').innerHTML = opt('', t('tgt.add_group')) + groups.map((g) => opt(g, `${g} (${(GROUPS.members[g] || []).length})`)).join('');
    $r('[data-add="room"]').innerHTML = opt('', t('tgt.add_room')) + rooms.map((r) => opt(r, `${r} (${ns.filter((n) => roomOf(n) === r).length})`)).join('')
      + (ns.some((n) => !roomOf(n)) ? opt('-', t('tgt.no_room')) : '');
    $r('[data-add="hop"]').innerHTML = opt('', t('tgt.add_hop')) + hops.map((h) => opt(h, `hop ${h} (${ns.filter((n) => n.hop === h).length})`)).join('');
    $r('[data-add="group"]').hidden = !groups.length;
    $r('[data-add="room"]').hidden = !rooms.length;
    const d = $r('.tp-diff');
    if (d) {
      const fw = target();
      d.textContent = t('tgt.ver_diff');
      d.title = fw ? t('tgt.ver_diff_tip', { f: fw }) : t('tgt.ver_no_image');
      d.disabled = !fw;
    }
    const heads = { label: t('col.label'), room: t('col.room'), hop: t('col.hop'), status: t('col.status'), ver: t('col.ver') };
    root.querySelectorAll('.tp-table th[data-k]').forEach((th) => {
      th.textContent = heads[th.dataset.k];
      th.classList.toggle('sorted', th.dataset.k === st.sort.k);
      th.classList.toggle('desc', th.dataset.k === st.sort.k && st.sort.d < 0);
      th.setAttribute('aria-sort', th.dataset.k === st.sort.k ? (st.sort.d < 0 ? 'descending' : 'ascending') : 'none');
    });
    root.querySelector('.tp-table th[data-k="ver"]').hidden = !opts.fota && !nodesNow().some((n) => n.ver);
  }
  function renderRows() {
    const rows = shownNodes(), fw = target();
    const verCol = !root.querySelector('.tp-table th[data-k="ver"]').hidden;
    const shown = rows.slice(0, ROW_MAX);
    $r('.tp-table tbody').innerHTML = shown.map((n) => {
      const diff = opts.fota && fw && n.ver && n.ver !== fw;
      const rc = n.row || n.col ? ` ${n.row || '·'}/${n.col || '·'}` : '';
      return `<tr class="${reachable(n) ? '' : 'off'}${picked(n.mac) ? ' on' : ''}${diff ? ' ver-diff' : ''}" data-m="${n.mac}"${n.monitor_only ? ` title="${esc(t('canopy.none_tip'))}"` : ''}>
        <td class="ck"><input type="checkbox" data-m="${n.mac}"${picked(n.mac) ? ' checked' : ''} aria-label="${esc(n.label)}"></td>
        <td><b>${esc(n.label)}</b>${n.monitor_only ? ` <span class="pill-mini idle">${esc(t('canopy.no_short'))}</span>` : ''} <span class="mono muted small">${esc(n.mac.slice(-8))}</span></td>
        <td>${esc(roomOf(n) + rc)}</td><td class="num">${esc(n.hop ?? '?')}</td>
        <td><span class="st ${esc(n.status)}">${esc(t('status.' + n.status))}</span></td>
        ${verCol ? `<td class="mono small ver">${esc(n.ver || '—')}${diff ? ` <span class="pill-mini warn">${esc(t('tgt.ver_other'))}</span>` : ''}</td>` : ''}</tr>`;
    }).join('') + (rows.length > shown.length ? `<tr><td colspan="6" class="muted small">+${rows.length - shown.length}</td></tr>` : '');
    const n = st.kind === 'all' ? null : st.macs.size;
    $r('.tp-n').textContent = n === null ? t('tgt.all_note') : t('tgt.selected', { n });
    const all = $r('.tp-allck');
    const onShown = shown.filter((x) => picked(x.mac)).length;
    all.checked = shown.length > 0 && onShown === shown.length;
    all.indeterminate = onShown > 0 && onShown < shown.length;
    const tip = t(st.q ? 'tgt.select_hits' : 'tgt.select_shown');
    all.title = tip; all.setAttribute('aria-label', tip);
    root.querySelectorAll('.tp-table tbody input[data-m]').forEach((c) => {
      c.onchange = () => { toMacs(); if (c.checked) st.macs.add(c.dataset.m); else st.macs.delete(c.dataset.m); render(); changed(); };
    });
  }
  function render() { renderHead(); renderRows(); }

  $r('.tp-all').onclick = () => { st.kind = 'all'; st.macs = new Set(); render(); changed(); };
  $r('.tp-clear').onclick = () => { st.kind = 'macs'; st.macs = new Set(); render(); changed(); };
  root.querySelectorAll('.tp-add').forEach((s) => {
    s.onchange = () => {
      const v = s.value, k = s.dataset.add;
      s.value = '';
      if (!v) return;
      const ns = nodesNow();
      if (k === 'group') addMacs(GROUPS.members[v] || []);
      else if (k === 'room') addMacs(ns.filter((n) => (v === '-' ? !roomOf(n) : roomOf(n) === v)).map((n) => n.mac));
      else addMacs(ns.filter((n) => String(n.hop) === v).map((n) => n.mac));
    };
  });
  const diffBtn = $r('.tp-diff');
  if (diffBtn) diffBtn.onclick = () => { const fw = target(); if (fw) addMacs(nodesNow().filter((n) => n.ver && n.ver !== fw).map((n) => n.mac)); };
  $r('.tp-allck').onchange = (e) => {
    const shown = shownNodes().slice(0, ROW_MAX).map((n) => n.mac);
    toMacs();
    shown.forEach((m) => { if (e.target.checked) st.macs.add(m); else st.macs.delete(m); });
    render(); changed();
  };
  $r('.tp-q').oninput = (e) => { st.q = e.target.value; renderRows(); };
  root.querySelectorAll('.tp-table th[data-k]').forEach((th) => {
    th.tabIndex = 0;
    const sort = () => { if (st.sort.k === th.dataset.k) st.sort.d = -st.sort.d; else st.sort = { k: th.dataset.k, d: 1 }; render(); };
    th.onclick = sort;
    th.onkeydown = (e) => { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); sort(); } };
  });
  $r('.tp-off').onchange = (e) => { st.offline = e.target.checked; renderRows(); changed(); };
  $r('.tp-mo').onchange = (e) => { st.mo = e.target.checked; renderRows(); changed(); };
  let sig = '';
  on('state', () => {
    if (!root.offsetParent) return;
    renderSum();
    // the rows again only when the node set changed (not under the operator's pointer at every refresh)
    const s2 = nodesNow().map((n) => n.mac + n.status + (n.ver || '') + n.hop).join(',');
    if (s2 !== sig) { sig = s2; render(); }
  });
  on('lang', () => { render(); renderSum(); });
  loadGroups().then(() => { render(); renderSum(); });
  render();
  return {
    spec,
    onChange(fn) { listeners.push(fn); },
    setMacs(macs) { st.kind = 'macs'; st.macs = new Set(macs); st.q = ''; $r('.tp-q').value = ''; render(); changed(); },
    refresh() { groupsTs = 0; loadGroups().then(() => { render(); renderSum(); }); },
    rerender() { render(); },
    id,
  };
}
