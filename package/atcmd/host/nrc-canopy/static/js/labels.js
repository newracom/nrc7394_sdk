/* Node labels and groups (GET/POST/DELETE /api/labels, GET /api/groups, CSV import / export): the group colours and
   the map's group filter (highlight / hide), the side panel's label editor, and the Nodes view (the label table). */
import { $, $$, S, on, emit, api, apiUrl, esc, toast, has, fmtDateTime } from './core.js';
import { t, errText } from './i18n.js';
import { ask } from './dialog.js';
import { selectNode, stLabel, refreshNow } from './map.js';

// the map's group filter: highlighted groups (any of them = a hit) and hidden ones (faded out, rows hidden)
export const G = { hl: new Set(), hidden: new Set() };
const L = { labels: {}, editKey: null, sort: { k: 'label', d: 1 }, search: '', group: '', editor: null };
const visible = () => S.route === 'nodes';

// ---------------------------------------------------------------- groups
export function groupHue(name) {
  let h = 0;
  for (const c of String(name)) h = (h * 31 + c.codePointAt(0)) >>> 0;
  return (h * 137) % 360;
}
export const nodeGroups = (n) => (n && n.groups) || [];
export const inHighlight = (n) => nodeGroups(n).some((g) => G.hl.has(g));
export const isHidden = (n) => nodeGroups(n).some((g) => G.hidden.has(g));
// the label key of a node: its STA MAC; the root (a placeholder) is labelled by its SoftAP MAC
export const labelKey = (n) => (n ? (n.placeholder ? (n.macs && n.macs.ap) || null : n.mac) : null);

function groupCounts() {
  const c = new Map();
  if (S.state) for (const n of Object.values(S.state.nodes)) for (const g of nodeGroups(n)) c.set(g, (c.get(g) || 0) + 1);
  for (const r of Object.values(L.labels)) for (const g of r.groups) if (!c.has(g)) c.set(g, 0);
  return [...c.entries()].sort((a, b) => a[0].localeCompare(b[0], undefined, { numeric: true }));
}
const chipStyle = (g) => `style="--gh:${groupHue(g)}"`;

// the group chips over the map: click = highlight, the eye = hide
export function renderGroupBar() {
  const bar = $('#grpBar');
  const groups = groupCounts();
  for (const g of [...G.hl]) if (!groups.some(([x]) => x === g)) G.hl.delete(g);
  for (const g of [...G.hidden]) if (!groups.some(([x]) => x === g)) G.hidden.delete(g);
  // the state refreshes every 2 s: rebuild only on a change (keeps focus and a pending click)
  const sig = JSON.stringify([groups, [...G.hl], [...G.hidden], t('grp.title')]);
  if (sig === L.barSig) return;
  L.barSig = sig;
  bar.hidden = !groups.length;
  $('#grpList').innerHTML = groups.map(([g]) => `<option value="${esc(g)}"></option>`).join('');
  if (!groups.length) return;
  bar.innerHTML = `<span class="grp-lbl">${esc(t('grp.title'))}</span>` + groups.map(([g, n]) => {
    const hl = G.hl.has(g), hid = G.hidden.has(g);
    return `<span class="gchip${hl ? ' on' : ''}${hid ? ' off' : ''}" ${chipStyle(g)}>
      <button type="button" class="g-hl" data-g="${esc(g)}" aria-pressed="${hl}" title="${esc(t('grp.highlight', { g }))}">${esc(g)} <span class="count">${n}</span></button>
      <button type="button" class="g-eye" data-g="${esc(g)}" aria-pressed="${hid}" title="${esc(t(hid ? 'grp.show' : 'grp.hide', { g }))}" aria-label="${esc(t(hid ? 'grp.show' : 'grp.hide', { g }))}">${hid ? '&#9675;' : '&#9679;'}</button></span>`;
  }).join('') + (G.hl.size || G.hidden.size ? `<button type="button" id="grpReset" class="btn xs ghost">${esc(t('grp.reset'))}</button>` : '');
  $$('#grpBar .g-hl').forEach((b) => { b.onclick = () => { toggle(G.hl, b.dataset.g); }; });
  $$('#grpBar .g-eye').forEach((b) => { b.onclick = () => { toggle(G.hidden, b.dataset.g); }; });
  const r = $('#grpReset'); if (r) r.onclick = () => { G.hl.clear(); G.hidden.clear(); emit('groups-filter'); };
}
function toggle(set, g) { if (set.has(g)) set.delete(g); else set.add(g); emit('groups-filter'); }

// ---------------------------------------------------------------- chip input (groups of one node)
export function chipInput(el, initial) {
  let groups = (initial || []).slice();
  function add(raw) {
    String(raw).split(/[;,]/).map((s) => s.trim()).filter(Boolean).forEach((g) => { if (!groups.includes(g)) groups.push(g.slice(0, 32)); });
  }
  function render(focus) {
    el.innerHTML = groups.map((g, i) => `<span class="gchip on sm" ${chipStyle(g)}><span>${esc(g)}</span><button type="button" class="chip-x" data-i="${i}" aria-label="${esc(t('lbl.remove_group', { g }))}">&times;</button></span>`).join('')
      + `<input class="ci-in" list="grpList" autocomplete="off" spellcheck="false" maxlength="32" placeholder="${esc(t('lbl.add_group'))}" aria-label="${esc(t('lbl.add_group'))}">`;
    const inp = el.querySelector('.ci-in');
    el.querySelectorAll('.chip-x').forEach((b) => { b.onclick = () => { groups.splice(+b.dataset.i, 1); render(true); }; });
    inp.onkeydown = (e) => {
      if (e.key === 'Enter' || e.key === ',' || e.key === ';') { e.preventDefault(); if (inp.value.trim()) { add(inp.value); render(true); } }
      else if (e.key === 'Backspace' && !inp.value && groups.length) { groups.pop(); render(true); }
    };
    // a pick from the suggestions, or text left in the field on blur
    inp.onchange = () => { if (inp.value.trim()) { const f = document.activeElement === inp; add(inp.value); render(f); } };
    if (focus) inp.focus();
  }
  el.onclick = (e) => { if (e.target === el) el.querySelector('.ci-in').focus(); };
  render(false);
  return {
    get() { const inp = el.querySelector('.ci-in'); if (inp && inp.value.trim()) add(inp.value); return groups.slice(); },
    set(gs) { groups = (gs || []).slice(); render(false); },
  };
}

// ---------------------------------------------------------------- save / delete
export async function saveLabel(key, rec) {
  try {
    const j = await api('/api/labels/' + encodeURIComponent(key), rec);
    toast(t(j.result === 'removed' ? 'lbl.removed' : 'lbl.saved', { mac: key }));
    afterChange();
    return true;
  } catch (e) { toast(t('lbl.save_failed', { e: errText(e) }), 5000); return false; }
}
async function deleteLabel(key) {
  try { await api('/api/labels/' + encodeURIComponent(key), {}, 'DELETE'); toast(t('lbl.removed', { mac: key })); afterChange(); return true; }
  catch (e) { toast(t('lbl.save_failed', { e: errText(e) }), 5000); return false; }
}
function afterChange() { loadLabels(); refreshNow(); }
export async function loadLabels() {
  try { L.labels = (await api('/api/labels')).labels || {}; } catch (e) { /* keep the last */ }
  emit('labels', L.labels);
}

// ---------------------------------------------------------------- side panel editor
export function syncNodeEditor(n) {
  const key = labelKey(n);
  const box = $('#dLbl');
  box.hidden = !n;
  if (!n) return;
  $('#dGroups').innerHTML = nodeGroups(n).map((g) => `<span class="gchip sm" ${chipStyle(g)}>${esc(g)}</span>`).join('');
  $('#dNote').textContent = n.note || '';
  $('#dNote').hidden = !n.note;
  const editing = box.open && L.editKey === key;
  if (editing) return;                         // the user is typing: leave the fields alone
  L.editKey = key;
  $('#dLblName').value = n.user_label || '';
  $('#dLblRoom').value = n.room || ''; $('#dLblRow').value = n.row || ''; $('#dLblCol').value = n.col || '';
  $('#dLblNote').value = n.note || '';
  $('#dLblNoCanopy').checked = n.canopy_override === false;
  $('#dLblNoCanopy').closest('.row-gap').hidden = !!n.placeholder;
  if (!L.editor) L.editor = chipInput($('#dLblGroups'), nodeGroups(n)); else L.editor.set(nodeGroups(n));
  [$('#dLblName'), $('#dLblRoom'), $('#dLblRow'), $('#dLblCol'), $('#dLblNote'), $('#dLblSave'), $('#dLblClear'), $('#dLblNoCanopy')].forEach((el) => { el.disabled = !key; });
  $('#dLblSum').title = key ? key : t('lbl.no_key');
}
async function saveEditor(clear) {
  const key = L.editKey;
  if (!key) { toast(t('lbl.no_key')); return; }
  const rec = clear ? { label: '', groups: [], note: '', canopy_override: null, room: '', row: '', col: '' }
    : { label: $('#dLblName').value.trim(), groups: L.editor.get(), note: $('#dLblNote').value.trim(),
      canopy_override: $('#dLblNoCanopy').checked ? false : null,
      room: $('#dLblRoom').value.trim(), row: $('#dLblRow').value.trim(), col: $('#dLblCol').value.trim() };
  if (await saveLabel(key, rec)) { $('#dLbl').open = false; L.editKey = null; }
}

// ---------------------------------------------------------------- Nodes view
function rows() {
  const out = new Map();
  if (S.state) {
    for (const n of Object.values(S.state.nodes)) {
      const key = labelKey(n);
      if (!key || (n.placeholder && !n.is_root)) continue;
      out.set(key, { key, mac: key, label: n.user_label || '', shown: n.label, groups: nodeGroups(n), note: n.note || '', status: n.status, hop: n.hop, node: n.mac, root: !!n.is_root,
        canopy: n.placeholder ? undefined : n.canopy, override: n.canopy_override, room: n.room || '', row: n.row || '', col: n.col || '' });
    }
  }
  for (const [m, r] of Object.entries(L.labels)) {
    const x = out.get(m) || { key: m, mac: m, status: null, hop: null, node: null, shown: r.label };
    Object.assign(x, { label: r.label, groups: r.groups, note: r.note, updated: r.updated, override: r.canopy_override,
      room: r.room || '', row: r.row || '', col: r.col || '' });
    out.set(m, x);
  }
  return [...out.values()];
}
function rowMatches(r) {
  if (L.group && !r.groups.includes(L.group)) return false;
  const q = L.search.trim().toLowerCase();
  if (!q) return true;
  return [r.mac, r.label, r.shown, r.note, r.room, ...r.groups].some((v) => v && String(v).toLowerCase().includes(q));
}
function renderNodes() {
  if (!visible()) return;
  const all = rows();
  const k = L.sort.k, d = L.sort.d;
  const val = (r) => (k === 'groups' ? r.groups.join(';') : k === 'rowcol' ? [r.row, r.col].filter(Boolean).join('-') : r[k]);
  const list = all.filter(rowMatches).sort((a, b) => {
    const va = val(a), vb = val(b), na = !has(va) || va === '', nb = !has(vb) || vb === '';
    if (na && nb) return a.mac.localeCompare(b.mac); if (na) return 1; if (nb) return -1;
    const r = typeof va === 'number' && typeof vb === 'number' ? va - vb : String(va).localeCompare(String(vb), undefined, { numeric: true });
    return r * d || a.mac.localeCompare(b.mac);
  });
  const labeled = all.filter((r) => r.label || r.groups.length || r.note || r.room).length;
  $('#nlCount').textContent = t('nodes.count', { n: labeled, total: all.length });
  const groups = groupCounts();
  if (L.group && !groups.some(([g]) => g === L.group)) L.group = '';
  const gsig = JSON.stringify([groups, L.group]);
  if (gsig !== L.gSig) {
    L.gSig = gsig;
    $('#nlGroups').innerHTML = groups.map(([g, n]) => `<button type="button" class="gchip${L.group === g ? ' on' : ''}" ${chipStyle(g)} data-g="${esc(g)}" aria-pressed="${L.group === g}">${esc(g)} <span class="count">${n}</span></button>`).join('');
    $$('#nlGroups [data-g]').forEach((b) => { b.onclick = () => { L.group = L.group === b.dataset.g ? '' : b.dataset.g; renderNodes(); }; });
  }
  const focused = document.activeElement && document.activeElement.closest && document.activeElement.closest('#nlTable tr[data-key]');
  const fkey = focused && focused.dataset.key;
  $('#nlTable tbody').innerHTML = list.map((r) => `
    <tr data-key="${esc(r.key)}" tabindex="0"${r.status ? ` class="${esc(r.status)}"` : ''}>
      <td class="mac">${esc(r.mac)}${r.root ? ` <span class="pill-mini idle">${esc(t('map.root'))}</span>` : ''}</td>
      <td>${r.label ? esc(r.label) : `<span class="muted">${esc(r.shown || '')}</span>`}</td>
      <td>${esc(r.room || '')}</td>
      <td class="mono">${esc([r.row, r.col].filter(Boolean).join(' / '))}</td>
      <td>${r.groups.map((g) => `<span class="gchip sm" ${chipStyle(g)}>${esc(g)}</span>`).join(' ')}</td>
      <td class="note" title="${esc(r.note)}">${esc(r.note)}</td>
      <td>${r.status ? `<span class="st ${esc(r.status)}">${esc(stLabel(r.status))}</span>` : '—'}</td>
      <td title="${esc(r.override === false ? t('canopy.from_override') : '')}">${r.canopy === false ? `<span class="pill-mini idle">${esc(t('canopy.no_short'))}</span>` : r.canopy === true ? '✓' : r.canopy === null ? '?' : '—'}</td>
      <td class="num">${has(r.hop) ? r.hop : '—'}</td>
      <td class="mono">${r.updated ? esc(fmtDateTime(r.updated)) : '—'}</td>
    </tr>`).join('') || `<tr><td colspan="10" class="muted">${esc(t('nodes.none'))}</td></tr>`;
  $$('#nlTable tbody tr[data-key]').forEach((tr) => {
    tr.onclick = () => editDialog(tr.dataset.key);
    tr.onkeydown = (e) => { if (e.key === 'Enter') editDialog(tr.dataset.key); };
    if (fkey && tr.dataset.key === fkey) tr.focus({ preventScroll: true });
  });
  $$('#nlTable th').forEach((th) => {
    th.classList.toggle('sorted', th.dataset.k === L.sort.k);
    th.classList.toggle('desc', th.dataset.k === L.sort.k && L.sort.d < 0);
    th.setAttribute('aria-sort', th.dataset.k === L.sort.k ? (L.sort.d < 0 ? 'descending' : 'ascending') : 'none');
  });
}
export async function editDialog(key) {
  const r = rows().find((x) => x.key === key) || { key, mac: key, label: '', groups: [], note: '' };
  const exists = !!L.labels[key];
  const p = ask({
    title: t('nodes.edit_title', { mac: key }),
    html: `<label class="stack">${esc(t('lbl.label'))}<input id="nlDlgName" class="ctl" maxlength="64" autocomplete="off" value="${esc(r.label)}" placeholder="${esc(r.shown || '')}"></label>
      <div class="row-gap loc-row"><label class="stack grow">${esc(t('lbl.room'))}<input id="nlDlgRoom" class="ctl" maxlength="32" autocomplete="off" value="${esc(r.room || '')}"></label>
        <label class="stack">${esc(t('lbl.row'))}<input id="nlDlgRow" class="ctl loc-in" maxlength="8" autocomplete="off" value="${esc(r.row || '')}"></label>
        <label class="stack">${esc(t('lbl.col'))}<input id="nlDlgCol" class="ctl loc-in" maxlength="8" autocomplete="off" value="${esc(r.col || '')}"></label></div>
      <div class="stack"><span>${esc(t('lbl.groups'))}</span><div id="nlDlgGroups" class="chipinput"></div></div>
      <label class="stack">${esc(t('lbl.note'))}<textarea id="nlDlgNote" class="ctl" rows="3" maxlength="500">${esc(r.note)}</textarea></label>
      ${r.root ? '' : `<div class="row-gap"><label class="check"><input type="checkbox" id="nlDlgNoCanopy"${r.override === false ? ' checked' : ''}> ${esc(t('canopy.none_toggle'))}</label>
        <button type="button" class="help" data-tip="${esc(t('canopy.help'))}" aria-label="${esc(t('canopy.help'))}">?</button></div>`}`,
    buttons: [{ label: t('common.cancel'), value: null },
      ...(exists ? [{ label: t('nodes.delete'), value: 'del', kind: 'danger' }] : []),
      ...(r.node ? [{ label: t('nodes.show_map'), value: 'map' }] : []),
      { label: t('lbl.save'), value: 'ok', kind: 'primary' }],
  });
  const ci = chipInput($('#nlDlgGroups'), r.groups);
  $('#nlDlgName').focus();
  const v = await p;
  if (v === 'ok') {
    const rec = { label: $('#nlDlgName').value.trim(), groups: ci.get(), note: $('#nlDlgNote').value.trim(),
      room: $('#nlDlgRoom').value.trim(), row: $('#nlDlgRow').value.trim(), col: $('#nlDlgCol').value.trim() };
    if ($('#nlDlgNoCanopy')) rec.canopy_override = $('#nlDlgNoCanopy').checked ? false : null;
    await saveLabel(key, rec);
  }
  else if (v === 'del') await deleteLabel(key);
  else if (v === 'map') selectNode(r.node, true);
}

export async function importCsv(file) {
  let text;
  try { text = await file.text(); } catch (e) { toast(e.message); return; }
  const send = (mode, dry) => fetch(apiUrl(`/api/labels/import?mode=${mode}&dry_run=${dry ? 1 : 0}`), { method: 'POST', headers: { 'Content-Type': 'text/csv' }, body: text })
    .then((r) => r.json());
  let s;
  try { s = await send('merge', true); } catch (e) { toast(t('nodes.import_failed', { e: e.message }), 5000); return; }
  const summary = (x) => `<div class="kvgrid">
      <span>${esc(t('nodes.imp_rows'))}</span><span class="mono">${x.rows ?? 0}</span>
      <span>${esc(t('nodes.imp_added'))}</span><span class="mono">${x.added ?? 0}</span>
      <span>${esc(t('nodes.imp_updated'))}</span><span class="mono">${x.updated ?? 0}</span>
      <span>${esc(t('nodes.imp_unchanged'))}</span><span class="mono">${x.unchanged ?? 0}</span>
      <span>${esc(t('nodes.imp_removed'))}</span><span class="mono">${x.removed ?? 0}</span>
      <span>${esc(t('nodes.imp_errors'))}</span><span class="mono${(x.errors || []).length ? ' bad' : ''}">${(x.errors || []).length}</span>
    </div>${(x.errors || []).length ? `<ul class="warnlist">${x.errors.slice(0, 20).map((er) => `<li>${esc(t('nodes.imp_line', { n: er.line }))} · <span class="mono">${esc(er.mac)}</span> · ${esc(er.error)}</li>`).join('')}</ul>` : ''}`;
  const html = (x) => `<p class="mono small">${esc(file.name)}</p>
    <div class="seg" role="group" id="nlMode"><button type="button" data-mode="merge" class="on" aria-pressed="true">${esc(t('nodes.mode_merge'))}</button><button type="button" data-mode="replace" aria-pressed="false">${esc(t('nodes.mode_replace'))}</button></div>
    <div id="nlSummary">${summary(x)}</div>`;
  let mode = 'merge';
  const p = ask({
    title: t('nodes.import_title'), wide: true, html: html(s),
    buttons: [{ label: t('common.cancel'), value: null }, { label: t('nodes.import_apply'), value: 'ok', kind: 'primary' }],
  });
  const okBtn = () => $$('#dlgFoot button').find((b) => b.classList.contains('primary'));
  const gate = (x) => { const b = okBtn(); if (b) b.disabled = !!(x.errors && x.errors.length); };
  gate(s);
  $$('#nlMode button').forEach((b) => {
    b.onclick = async () => {
      mode = b.dataset.mode;
      $$('#nlMode button').forEach((x) => { x.classList.toggle('on', x === b); x.setAttribute('aria-pressed', x === b); });
      try { s = await send(mode, true); $('#nlSummary').innerHTML = summary(s); gate(s); } catch (e) { /* keep */ }
    };
  });
  if (await p !== 'ok') return;
  try {
    const j = await send(mode, false);
    if (!j.applied) throw new Error(j.error || (j.errors && j.errors.length ? t('nodes.imp_errors') + ' ' + j.errors.length : 'not applied'));
    toast(t('nodes.imported', { n: j.count }));
    afterChange();
  } catch (e) { toast(t('nodes.import_failed', { e: e.message }), 5000); }
}

export function initLabels() {
  $('#dLblSave').onclick = () => saveEditor(false);
  $('#dLblClear').onclick = () => saveEditor(true);
  $('#dLblName').onkeydown = (e) => { if (e.key === 'Enter') { e.preventDefault(); saveEditor(false); } };
  $('#nlSearch').oninput = (e) => { L.search = e.target.value; renderNodes(); };
  $('#nlFile').onchange = (e) => { const f = e.target.files[0]; if (f) importCsv(f); e.target.value = ''; };
  $$('#nlTable th').forEach((th) => {
    th.tabIndex = 0;
    const sort = () => { if (L.sort.k === th.dataset.k) L.sort.d = -L.sort.d; else L.sort = { k: th.dataset.k, d: 1 }; renderNodes(); };
    th.onclick = sort;
    th.onkeydown = (e) => { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); sort(); } };
  });
  const help = () => { const h = $('#nlHelp'); h.dataset.tip = t('nodes.csv_help'); h.setAttribute('aria-label', t('nodes.csv_help')); };
  help();
  on('route', (r) => { if (r === 'nodes') { loadLabels(); renderNodes(); } });
  on('state', () => { renderGroupBar(); renderNodes(); });
  on('labels', () => { renderGroupBar(); renderNodes(); });
  on('lang', () => { help(); renderGroupBar(); renderNodes(); });
  on('tz', renderNodes);
  loadLabels();
}
