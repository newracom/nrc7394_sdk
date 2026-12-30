/* Settings view. Network: the root's own settings - its SoftAP and radio (rootap.js: an AT root's), then the keys of
   the key table the root runs (GET /api/settings/keys: the root's own keys - a node's key is not there, the root
   cannot set it on the nodes), current values (GET /api/settings), pending changes previewed with POST /api/settings
   {changes, dry_run: true} and applied after a confirm; profiles (/api/profiles). A key with available=false is
   shown read-only. Nodes: what is per node (the values a node keeps, the names, the relay address rules). A few keys
   are set where their feature is, in Control (renderKeyCard below): the reliable broadcast switch (Node FOTA), the
   offline rule (Polling). */
import { $, $$, S, on, api, apiUrl, esc, toast, has, fmtBytes } from './core.js';
import { t, tOr, getLang, codeText, errText } from './i18n.js';
import { ask } from './dialog.js';
import { renderAlerts } from './alerts.js';
import { can, renderUsers } from './auth.js';
import { renderAudit } from './audit.js';
import { renderBackup } from './backup.js';
import { renderNodeCfgPane } from './nodecfg.js';
import { renderRootApPane } from './rootap.js';
import { renderApRulePane } from './aprule.js';
import { importCsv } from './labels.js';

const K ={ doc: null, cur: null, group: null, changes: new Map(), errors: {}, preview: null, previewSeq: 0, profiles: [], loading: false };
const INT = new Set(['u8', 'u16', 'u32', 'i8']);
const visible = () => S.route === 'settings';

const meta = (k) => K.doc.keys.find((m) => m.key === k);
// panes that are not key panes: their own markup in #cfgRows, the header's Apply / profiles / command bar hidden
const EXTRA = { alerts: renderAlerts, nodecfg: renderNodePane, admin: renderAdminPane, data: renderDataPane };
// an admin's: one entry, Users / Change log / Backup one under the other
function renderAdminPane(root) {
  root.innerHTML = '<div class="cfg-part" id="cfgUsers"></div><div class="cfg-part" id="cfgAudit"></div><div class="cfg-part" id="cfgBackup"></div>';
  renderUsers($('#cfgUsers')); renderAudit($('#cfgAudit')); renderBackup($('#cfgBackup'));
}
/* Nodes: what is per node, one pane with its own tabs - the values a node keeps (its MCS, its report mode:
   nodecfg.js) with the nodes' firmware keys under them (read only, folded: the root cannot set them; Smart
   Connection's are not listed), the names / places CSV, and - only while the tree has a parent it cannot name (a
   relay's SoftAP MAC not matched to a node) - the relay address rules */
const nodeParts = () => ['values', 'names'].concat(unknownParents() ? ['relaymac'] : []);
function renderNodePane(root) {
  root.innerHTML = '<div class="seg cfg-parts" id="cfgNodeTabs" role="tablist"></div><div id="cfgNodePart"></div>';
  if (!nodeParts().includes(K.nodePart)) K.nodePart = 'values';
  nodeTabs(); nodePart();
}
function nodeTabs() {
  const el = $('#cfgNodeTabs'); if (!el) return;
  el.innerHTML = nodeParts().map((p) => `<button type="button" role="tab" data-p="${p}"${K.nodePart === p ? ' class="on"' : ''} aria-selected="${K.nodePart === p}">${esc(t('cfg.node.' + p))}</button>`).join('');
  $$('[data-p]', el).forEach((b) => { b.onclick = () => { K.nodePart = b.dataset.p; nodeTabs(); nodePart(); }; });
}
function nodePart() {
  const el = $('#cfgNodePart'); if (!el) return;
  if (K.nodePart === 'names') { renderNamesPane(el); return; }
  if (K.nodePart === 'relaymac') { renderApRulePane(el); return; }
  renderNodeCfgPane(el);
}
/* keys not offered on this page (still in the API, a profile, the Planner): the beacon offsets are left at the build's
   values; the CTRL passphrase only means something to a CLI root (the CTRL frames); the samples' root BSS max idle
   is not the ATCMD root's (that one is AT+WBSSMAXIDLE: Root AP above) */
const HIDDEN_KEYS = new Set(['bi_ofs_min_tu', 'bi_ofs_max_tu']);
/* keys set where their feature is, in Control (renderKeyCard), not on this page: the reliable broadcast switch (Node
   FOTA), the offline rule (Polling) */
const MOVED_KEYS = new Set(['rbc', 'period']);
const atRoot = () => ((K.cur && K.cur.dialect) || (S.conn || {}).dialect) === 'at';
const fitsRoot = (m) => !(m.key === 'bss_max_idle_root_s' && atRoot());
const shownKey = (m) => !HIDDEN_KEYS.has(m.key) && !MOVED_KEYS.has(m.key) && fitsRoot(m);
/* What this page sets: the root's own keys (scope root) and the ones the root and the nodes each run (scope both: set
   here on the root only - said so by the row: the nodes keep their firmware's value, there is no tree-wide
   distribution). A node's own key (scope node: the root has none) is not in the page's key table (K.doc.keys)
   and is not shown (the API still returns it as K.doc.node_keys) */
/* a pane of key groups: its own markup first (pane), then the keys of `groups` (`adv`: a folded part of its own;
   `card`: the keys in a card as the pane's own, the rows of both on one grid) */
const PANES = {
  root: { pane: renderRootApPane, groups: ['fc', 'network', 'tree'], adv: ['acked_uplink', 'heartbeat_s'], card: true },
};
const paneOf = (g) => Object.keys(PANES).find((p) => PANES[p].groups.includes(g)) || g;
const groupsOf = (pane) => (PANES[pane] ? PANES[pane].groups : [pane]);
// the root's keys of some key groups
const keysIn = (gs) => K.doc.keys.filter((m) => gs.includes(m.group) && shownKey(m));
const keyGroups = () => Object.keys(K.doc.groups).filter((g) => !(paneOf(g) in PANES) && keysIn([g]).length);
const unknownParents = () => !!(S.state && Object.values(S.state.nodes || {}).some((n) => n.placeholder && !n.is_root));
/* one page, its panes in a flat side list, each one short name (no headings); a key group of the root placed nowhere
   (a newer key table's) comes after Network */
const ENTRIES = ['root', 'nodecfg', 'alerts', 'data', 'admin', 'advanced'];
function groups() {
  const kg = keyGroups().filter((g) => !ENTRIES.includes(g));
  const ok = (g) => g in PANES || (g in EXTRA && g !== 'admin') || g === 'advanced' || (g === 'admin' && can('admin'));
  const list = ENTRIES.filter(ok);
  list.splice(1, 0, ...kg);
  return list;
}
// a pane's pending changes: of the keys with a row in it (one without a row anywhere: renderOther's list)
const paneChanges = (g) => (g === 'advanced' || g in EXTRA ? 0
  : [...K.changes.keys()].map(meta).filter((m) => m && shownKey(m) && groupsOf(g).includes(m.group)).length);
const groupLabel = (g) => tOr('cfg.group.' + g, (K.doc.groups && K.doc.groups[g]) || g);
const keyLabel = (m) => tOr('cfgkey.' + m.key, m.key);
const keyDesc = (m) => (getLang() === 'ko' ? m.desc_ko : m.desc_en) || m.desc_en || m.desc_ko || '';

function curVal(k, cur = K.cur) { const v = cur && cur.values[k]; return v ? v.value : undefined; }
function fmtVal(m, v) {
  if (v === null || v === undefined || v === '') return '—';
  if (m.type === 'bool') return v === true || v === 1 || v === '1' ? 'on' : 'off';
  if (m.enum) { const e = m.enum.find(([x]) => String(x) === String(v)); if (e) return `${e[0]} ${e[1]}`; }
  // a value with a meaning of its own (fc_reap_root_s 0 off, 65535 the build's 240 s): its name beside it
  const sp = (m.special || []).find(([x]) => String(x) === String(v));
  if (sp) return `${sp[0]} (${tOr(`cfg.special.${m.key}.${sp[0]}`, sp[1])})`;
  return String(v);
}
// the value an input holds, typed for POST /api/settings
function readInput(m, el) {
  if (m.type === 'bool') return el.checked;
  if (m.enum) return +el.value;
  if (INT.has(m.type)) return el.value.trim() === '' ? '' : (/^-?\d+$/.test(el.value.trim()) ? +el.value.trim() : el.value.trim());
  return el.value;
}
function sameAsCurrent(m, v, cur = K.cur) {
  const c = curVal(m.key, cur);
  if (m.type === 'bool') return !!v === !!c;
  if (m.type === 'oui') return String(v).toLowerCase() === String(c ?? '').toLowerCase();
  return String(v) === String(c ?? '');
}

async function load(force) {
  if (K.loading) return;
  K.loading = true;
  try {
    if (!K.doc || force) K.doc = await api('/api/settings/keys');
    K.cur = await api('/api/settings');
    if (!K.group) K.group = 'root';
  } catch (e) { toast(t('cfg.load_failed', { e: e.message }), 4000); }
  K.loading = false;
  K.alertsShown = false;
  loadProfiles();
  render();
  if (K.prefill && K.doc && K.cur) applyPrefill();
}

/* the Planner's recommended settings (planner.js) as pending changes, then the dry-run preview as for typed ones; a key
   the root cannot take now (available: false) stays in: the preview shows its commands, Apply needs a root */
export function prefillSettings(values) {
  K.prefill = values;
  if (visible() && K.doc && K.cur) applyPrefill();
}
function applyPrefill() {
  const vals = K.prefill; K.prefill = null;
  let n = 0, same = 0, ro = 0, node = 0, first = null;
  for (const [k, v] of Object.entries(vals || {})) {
    const m = meta(k);
    // a node's key is the nodes' firmware value, not set from here
    if (!m) { if ((K.doc.node_keys || []).some((x) => x.key === k)) node++; continue; }
    if (sameAsCurrent(m, v)) { K.changes.delete(k); same++; continue; }
    K.changes.set(k, v); n++;
    if (K.cur.values[k] && !K.cur.values[k].available) ro++;
    if (!first) first = m.group;
  }
  // the pane of the first change; one without a pane here (a key set in Control): Network, the list over it
  if (first && first in K.doc.groups) K.group = groups().includes(paneOf(first)) ? paneOf(first) : 'root';
  toast(t('cfg.prefilled', { n, same }) + (ro ? ' · ' + t('cfg.prefilled_ro', { n: ro }) : '') +
    (node ? ' · ' + t('cfg.prefilled_node', { n: node }) : ''), 5000);
  render(); preview();
}
async function loadProfiles() {
  try { K.profiles = (await api('/api/profiles')).profiles || []; } catch (e) { K.profiles = []; }
  const sel = $('#profSel'); const keep = sel.value;
  sel.innerHTML = `<option value="">${esc(t('cfg.profile'))}</option>` + K.profiles.map((p) => `<option value="${esc(p.name)}">${esc(p.name)}${p.keys !== undefined ? ' (' + p.keys + ')' : ''}</option>`).join('');
  if (keep && K.profiles.some((p) => p.name === keep)) sel.value = keep;
  profBtns();
}
function profBtns() {
  const has1 = !!$('#profSel').value;
  $('#profLoad').disabled = !has1; $('#profDel').disabled = !has1;
}

function render() {
  if (!K.doc || !K.cur) return;
  // header: count, source
  const n = K.changes.size;
  $('#cfgCount').textContent = t('cfg.changes', { n });
  $('#cfgCount').hidden = !n;
  // which keys (a profile or the Planner may bring one that has no row on this page: a key set in Control)
  $('#cfgCount').title = [...K.changes.keys()].join(', ');
  $('#cfgRevert').disabled = !n;
  $('#cfgApply').disabled = !n;
  const src = K.cur.source === 'device' ? t('cfg.src_device', { a: K.cur.adapter }) : t('cfg.src_defaults');
  $('#cfgSource').textContent = src;
  $('#cfgSource').className = 'pill-mini ' + (K.cur.source === 'device' ? 'good' : 'idle');
  $('#cfgSource').title = K.cur.error ? K.cur.error : (K.cur.read || []).join(' · ');
  $('#cfgError').hidden = !K.cur.error;
  $('#cfgError').textContent = K.cur.error ? codeText(K.cur.code, K.cur, K.cur.error) : '';
  $('#cfgError').title = K.cur.error || '';
  // the pane list: flat, one short name each (the pane shown is one of the list: a pane that went - a key group now
  // set in Control, an unknown parent's rules - falls back to Network before the list is drawn)
  if (!groups().includes(K.group)) K.group = 'root';
  renderOther();
  $('#cfgTabs').innerHTML = groups().map((g) => {
    const cnt = paneChanges(g);
    return `<button type="button" class="tab${K.group === g ? ' on' : ''}" aria-current="${K.group === g}" data-g="${g}">${esc(groupLabel(g))}${cnt ? ` <span class="dotcount">${cnt}</span>` : ''}</button>`;
  }).join('');
  $$('#cfgTabs [data-g]').forEach((b) => { b.onclick = () => { K.group = b.dataset.g; render(); }; });
  // Alerts is not a tree setting: its own pane (alerts.js), the settings' Apply / profiles / command bar hidden
  const P = PANES[K.group];
  // the header's Apply / profiles / command bar: for a pane with keys to set
  const settable = !(K.group in EXTRA) && K.group !== 'advanced' && keysIn(groupsOf(K.group)).length > 0;
  $('[data-view="settings"]').classList.toggle('al-mode', !settable && K.group !== 'advanced');
  // what a section is for, in a line or two (cfg.intro.<group>)
  const intro = tOr('cfg.intro.' + K.group, '');
  $('#cfgIntro').hidden = !intro; $('#cfgIntro').textContent = intro;
  if (P) {
    // its own markup once per visit (a form of its own), the keys under it at every render
    if (K.alertsShown !== K.group) {
      $('#cfgRows').innerHTML = `<div id="cfgPane"></div><div id="cfgKeys"${P.card ? ' class="card bk-card rap"' : ''}></div>`;
      if (P.pane) P.pane($('#cfgPane'));
      K.alertsShown = K.group;
    }
    renderKeys($('#cfgKeys'), P);
    renderPreview();
    return;
  }
  if (EXTRA[K.group]) { if (K.alertsShown !== K.group) EXTRA[K.group]($('#cfgRows')); K.alertsShown = K.group; return; }
  K.alertsShown = false;
  if (K.group === 'advanced') renderAdvanced(); else renderKeys($('#cfgRows'), { groups: [K.group] });
  renderPreview();
}

/* Pending changes whose key has no row on this page (a profile or the Planner brought them): a key set in Control,
   one this root has no use for, one this page leaves alone. Listed over the panes with where each lives and its own
   revert - a pending change is never out of sight, whatever the pane. */
const KEY_HOME = { rbc: 'chain', period: 'poll' };
function renderOther() {
  const el = $('#cfgOther');
  const ks = [...K.changes.keys()].map(meta).filter((m) => m && !shownKey(m));
  el.hidden = !ks.length;
  el.innerHTML = !ks.length ? '' : `<div class="small"><b>${esc(t('cfg.other.title'))}</b> <span class="muted">${esc(t('cfg.other.sub'))}</span></div>` + ks.map((m) => {
    const where = !fitsRoot(m) ? t('cfg.other.unused') : KEY_HOME[m.key] ? t('cfg.other.at', { tab: t('nav.control') + ' > ' + t('ctab.' + KEY_HOME[m.key]) }) : t('cfg.other.hidden');
    return `<div class="cfg-other-row" data-orow="${m.key}"><span><b>${esc(keyLabel(m))}</b> <span class="mono muted small">${esc(m.key)}</span></span>
      <span>${diffHtml(m, K.cur.values[m.key] || {}, K.changes.get(m.key))}</span><span class="muted small">${esc(where)}</span><span class="spacer"></span>
      <button type="button" class="btn sm" data-other="${m.key}">${esc(t('cfg.revert'))}</button></div>`;
  }).join('');
  $$('[data-other]', el).forEach((b) => { b.onclick = () => { K.changes.delete(b.dataset.other); delete K.errors[b.dataset.other]; render(); preview(); }; });
}

function inputHtml(m, v, avail, cur = K.cur) {
  const id = 'cfg-' + m.key, dis = avail ? '' : ' disabled';
  const desc = ` aria-describedby="${id}-d"`;
  if (m.type === 'bool') {
    const on2 = v === true || v === 1 || v === '1';
    return `<label class="switch"><input id="${id}" type="checkbox" data-k="${m.key}"${on2 ? ' checked' : ''}${dis}${desc}><span aria-hidden="true"></span><span class="sw-txt">${on2 ? 'on' : 'off'}</span></label>`;
  }
  if (m.enum) {
    return `<select id="${id}" class="ctl in" data-k="${m.key}"${dis}${desc}>${m.enum.map(([x, l]) => `<option value="${x}"${String(x) === String(v) ? ' selected' : ''}>${x} · ${esc(l)}</option>`).join('')}</select>`;
  }
  if (INT.has(m.type)) {
    const [lo, hi] = m.range || [];
    return `<input id="${id}" class="ctl in mono" type="number" inputmode="numeric" step="1" data-k="${m.key}" value="${esc(v ?? '')}"${has(lo) ? ` min="${lo}"` : ''}${has(hi) ? ` max="${hi}"` : ''}${dis}${desc}>`;
  }
  return `<input id="${id}" class="ctl in mono" type="text" data-k="${m.key}" value="${esc(v ?? '')}"${m.type === 'oui' ? ' pattern="[0-9A-Fa-f]{2}(:[0-9A-Fa-f]{2}){2}" placeholder="xx:xx:xx"' : ''}${dis}${desc}>`;
}

// a key's long help (cfg.h.<key>: what it does, when to change it, the effect, the risk) over the table's one line
function keyTip(m) {
  const range = m.range ? `${m.range[0]}…${m.range[1]}` : '';
  const sp = (m.special || []).map(([x, l]) => `${x} = ${tOr(`cfg.special.${m.key}.${x}`, l)}`).join(', ');
  return [tOr('cfg.h.' + m.key, keyDesc(m)), range && t('cfg.range', { r: range }), sp, t('cfg.default', { v: fmtVal(m, m.default) }),
    m.live ? t('cfg.live') : t('cfg.next_start'), t('cfg.scope.' + m.scope)].filter(Boolean).join('\n');
}
const labelHtml = (m, tip) => `<div class="cfg-label"><label for="cfg-${m.key}">${esc(keyLabel(m))}</label>
        <button type="button" class="help" aria-label="${esc(t('cfg.help', { k: m.key }))}" data-tip="${esc(tip)}">?</button>
        <span class="cfg-key mono">${esc(m.key)}</span>
        <span id="cfg-${m.key}-d" class="sr-only">${esc(tip)}</span></div>`;
/* a pane's key rows: its keys, its `adv` ones folded (the fold's open state kept per pane) */
function renderKeys(box, P) {
  const all = keysIn(P.groups);
  const adv = (P.adv || []).map((k) => all.find((m) => m.key === k)).filter(Boolean);
  const rest = all.filter((m) => !adv.includes(m));
  const open = K.refOpen || {}, g = K.group;
  let html = rest.length ? rowsHtml(rest) : '';
  if (adv.length) {
    html += `<details class="cfg-ref-adv" data-fold="adv"${open[g + ':adv'] ? ' open' : ''}><summary>${esc(t('cfg.sub.adv', { n: adv.length }))}</summary>${rowsHtml(adv)}</details>`;
  }
  if (P.groups.includes('network') && atRoot()) html += `<p class="small muted cfg-hint">${esc(t('cfg.idle_root_at'))}</p>`;
  if (!html) html = `<p class="muted small">${esc(t('common.none'))}</p>`;
  box.innerHTML = html;
  box.querySelectorAll('details[data-fold]').forEach((d) => {
    d.addEventListener('toggle', () => { K.refOpen = Object.assign(K.refOpen || {}, { [g + ':' + d.dataset.fold]: d.open }); });
  });
  wireRows(box);
}
/* a row's note, under / by its input: the error, the pending change ("old -> new") or "read only"; then, for a key
   the nodes run too (scope both), that this sets the root's value only */
function noteHtml(m, e, v, changed, err, avail) {
  return (err ? `<span class="bad">${esc(err)}</span>` : changed ? diffHtml(m, e, v)
    : !avail ? `<span class="pill-mini idle" title="${esc(t('cfg.ro_title'))}">${esc(t('cfg.ro'))}</span>` : '')
    + (m.scope === 'both' ? `<span class="pill-mini warn cfg-root-only" title="${esc(t('cfg.scope.both'))}">${esc(t('cfg.root_only'))}</span>` : '');
}
// c: whose values / pending changes / errors (this page's K, or a key card's)
function rowsHtml(keys, c = K, label = groupLabel(K.group)) {
  return `<div class="cfg-grid" role="group" aria-label="${esc(label)}">` + keys.map((m) => {
    const e = c.cur.values[m.key] || {};
    const changed = c.changes.has(m.key);
    const v = changed ? c.changes.get(m.key) : e.value;
    const avail = !!e.available;
    const err = c.errors[m.key];
    return `<div class="cfg-row${changed ? ' changed' : ''}${err ? ' error' : ''}${avail ? '' : ' ro'}" data-row="${m.key}">
      ${labelHtml(m, keyTip(m))}
      <div class="cfg-input">${inputHtml(m, v, avail, c.cur)}${m.unit ? `<span class="unit">${esc(m.unit)}</span>` : ''}</div>
      <div class="cfg-note">${noteHtml(m, e, v, changed, err, avail)}</div>
    </div>`;
  }).join('') + '</div>';
}
function wireRows(box) {
  $$('[data-k]', box).forEach((el) => {
    const m = meta(el.dataset.k);
    const ev = m.type === 'bool' || m.enum ? 'change' : 'input';
    el.addEventListener(ev, () => {
      const v = readInput(m, el);
      if (sameAsCurrent(m, v)) K.changes.delete(m.key); else K.changes.set(m.key, v);
      delete K.errors[m.key];
      updateRow(m, el);
      schedulePreview();
    });
  });
}
// "old → new", and when the key only acts at the next start, say so next to it
function diffHtml(m, e, v) {
  const from = fmtVal(m, e.value);
  const to = fmtVal(m, v);
  const later = !m.live && m.source !== 'console' ? ` <span class="pill-mini idle">${esc(t('cfg.next_start_short'))}</span>` : '';
  return `<span class="diff">${esc(from)} → ${esc(to)}</span>${later}`;
}
// one row's markers without re-rendering the grid (keeps focus and the caret)
function updateRow(m, el) {
  const row = el.closest('.cfg-row');
  const changed = K.changes.has(m.key);
  row.classList.toggle('changed', changed);
  row.classList.remove('error');
  const e = K.cur.values[m.key] || {};
  const v = changed ? K.changes.get(m.key) : e.value;
  if (m.type === 'bool') row.querySelector('.sw-txt').textContent = el.checked ? 'on' : 'off';
  row.querySelector('.cfg-note').innerHTML = noteHtml(m, e, v, changed, null, true);
  const n = K.changes.size;
  $('#cfgCount').textContent = t('cfg.changes', { n }); $('#cfgCount').hidden = !n;
  $('#cfgRevert').disabled = !n; $('#cfgApply').disabled = !n;
  $$('#cfgTabs [data-g]').forEach((b) => {
    const g = b.dataset.g; if (g === 'advanced' || g in EXTRA) return;
    const cnt = paneChanges(g);
    let dc = b.querySelector('.dotcount');
    if (cnt) { if (!dc) { dc = document.createElement('span'); dc.className = 'dotcount'; b.append(' ', dc); } dc.textContent = cnt; } else if (dc) dc.remove();
  });
}

function renderAdvanced() {
  const c = K.cur;
  const unk = Object.entries(c.unknown_device_keys || {});
  const outside = K.doc.keys.filter((m) => !(m.group in K.doc.groups));
  $('#cfgRows').innerHTML = `
    <div class="kvgrid">
      <span>${esc(t('cfg.adv.adapter'))}</span><span class="mono">${esc(c.adapter)} · ${esc(c.dialect || '—')}</span>
      <span>${esc(t('cfg.adv.source'))}</span><span class="mono">${esc(c.source)}${c.error ? ' · ' + esc(c.error) : ''}</span>
      <span>${esc(t('cfg.adv.read'))}</span><span class="mono">${esc((c.read || []).join(' · ') || '—')}</span>
      <span>${esc(t('cfg.adv.write'))}</span><span class="mono">${esc(c.dialect && K.doc.commands[c.dialect] ? K.doc.commands[c.dialect].write : '—')}</span>
      <span>${esc(t('cfg.adv.table'))}</span><span class="mono">${esc(K.doc.source ? `${K.doc.source.repo} ${K.doc.source.branch} ${K.doc.source.commit} · ${K.doc.generated}` : '—')}</span>
      <span>${esc(t('cfg.adv.unknown'))}</span><span class="mono">${unk.length ? unk.map(([k, v]) => esc(k + '=' + v)).join(' · ') : '—'}</span>
      <span>${esc(t('cfg.adv.missing'))}</span><span class="mono">${(c.missing_on_device || []).length ? esc(c.missing_on_device.join(' · ')) : '—'}</span>
      ${outside.length ? `<span>${esc(t('cfg.adv.other'))}</span><span class="mono">${esc(outside.map((m) => m.key).join(' · '))}</span>` : ''}
    </div>`;
}

// the commands the pending changes would send, refreshed while typing
function schedulePreview() { clearTimeout(K.pt); K.pt = setTimeout(preview, 300); }
async function preview() {
  const seq = ++K.previewSeq;
  if (!K.changes.size) { K.preview = null; renderPreview(); return; }
  let res;
  try { res = await api('/api/settings', { changes: Object.fromEntries(K.changes), dry_run: true }); }
  catch (e) { res = { ok: false, errors: (e.body && e.body.errors) || null, error: e.message, code: e.code, adapter: e.body && e.body.adapter }; }
  if (seq !== K.previewSeq) return;
  K.preview = res;
  K.errors = res.errors || {};
  $$('#cfgRows .cfg-row').forEach((row) => {
    const k = row.dataset.row, err = K.errors[k];
    row.classList.toggle('error', !!err);
    if (err) row.querySelector('.cfg-note').innerHTML = `<span class="bad">${esc(err)}</span>`;
  });
  renderPreview();
}
// the warnings in this language (codes[i] words warnings[i]; an older server without codes: its sentences)
function warnTexts(p) {
  const w = (p && p.warnings) || [], c = (p && p.codes) || [];
  return c.length === w.length ? c.map((x, i) => codeText(x.code, { key: x.key }, w[i])) : w;
}
function previewCmds(p) {
  if (!p) return [];
  const cmds = (p.commands || []).slice();
  if (!cmds.length && p.preview) cmds.push(...(p.preview[S.conn && S.conn.dialect === 'at' ? 'at' : 'cli'] || []));
  (p.plan || []).filter((x) => x.target === 'console').forEach((x) => cmds.push(`console ${x.key} ${x.value}`));
  return cmds;
}
function renderPreview() {
  const el = $('#cfgPreview'), p = K.preview;
  if (!K.changes.size) { el.innerHTML = `<span class="muted">${esc(t('cfg.no_changes'))}</span>`; return; }
  if (!p) { el.innerHTML = '…'; return; }
  if (p.errors) { el.innerHTML = `<span class="bad">${esc(t('cfg.n_errors', { n: Object.keys(p.errors).length }))}</span>`; return; }
  if (p.ok === false) { el.innerHTML = `<span class="bad" title="${esc(p.error || '')}">${esc(p.code ? codeText(p.code, p, p.error) : p.error || '')}</span>`; return; }
  const cmds = previewCmds(p), warns = warnTexts(p);
  el.innerHTML = cmds.map((c) => `<span class="cmd">${esc(c)}</span>`).join('<span class="sep"> · </span>') +
    (warns.length ? ` <span class="warn" title="${esc(warns.join('\n'))}">⚠ ${warns.length}</span>` : '');
}

// the dry run's plan before it is applied: the commands, the warnings -> 'ok' to go on
function confirmPlan(plan, n) {
  const cmds = previewCmds(plan);
  const noRoot = !plan.dialect && (plan.plan || []).some((x) => x.target === 'root');
  return ask({
    title: t('cfg.apply_title', { n }),
    wide: true,
    html: `<div class="dlg-label">${esc(t('dlg.commands'))}</div>
      <pre class="cmdlist">${cmds.length ? cmds.map(esc).join('\n') : esc(t('dlg.no_commands'))}</pre>
      ${noRoot ? `<p class="bad small">${esc(t('cfg.no_root'))}</p>` : ''}
      ${warnTexts(plan).length ? `<div class="dlg-label">${esc(t('dlg.warnings'))}</div><ul class="warnlist">${warnTexts(plan).map((w) => `<li>${esc(w)}</li>`).join('')}</ul>` : ''}`,
    buttons: [{ label: t('common.cancel'), value: null }, { label: t('cfg.apply'), value: 'ok', kind: 'primary', autofocus: true }],
  });
}
async function apply() {
  if (!K.changes.size) return;
  const changes = Object.fromEntries(K.changes);
  let plan;
  try { plan = await api('/api/settings', { changes, dry_run: true }); }
  catch (e) {
    if (e.body && e.body.errors) { K.errors = e.body.errors; render(); }
    toast(e.message, 5000); return;
  }
  if (await confirmPlan(plan, K.changes.size) !== 'ok') return;
  $('#cfgApply').disabled = true;
  let res, failed = null;
  try { res = await api('/api/settings', { changes }); }
  catch (e) { res = e.body || {}; failed = errText(e); }
  const results = res.results || [];
  await ask({
    title: failed ? t('cfg.apply_failed') : t('cfg.applied'),
    wide: true,
    html: `${failed ? `<p class="bad">${esc(failed)}</p>` : ''}
      ${results.length ? `<ul class="reslist">${results.map((r) => `<li class="${r.ok ? 'good' : 'bad'}"><span>${r.ok ? '✓' : '✗'}</span><span class="mono">${esc(r.cmd || 'console ' + r.key)}</span>${r.error ? `<span class="bad">${esc(r.error)}</span>` : ''}${r.reply && r.reply.length ? `<span class="muted mono small">${esc(r.reply.join(' / '))}</span>` : ''}</li>`).join('')}</ul>` : ''}`,
  });
  if (!failed) { K.changes.clear(); K.preview = null; }
  else results.filter((r) => r.ok).forEach((r) => K.changes.delete(r.key));
  await load();
}

async function saveProfile() {
  const v = await ask({
    title: t('cfg.save_profile'),
    html: `<label class="stack">${esc(t('cfg.profile_name'))}<input id="profName" class="ctl" pattern="[A-Za-z0-9_\\-][A-Za-z0-9_.\\-]{0,63}" maxlength="64" autocomplete="off"></label>
      <label class="stack">${esc(t('cfg.profile_note'))}<input id="profNote" class="ctl" maxlength="200" autocomplete="off"></label>`,
    buttons: [{ label: t('common.cancel'), value: null }, { label: t('cfg.save'), value: 'ok', kind: 'primary' }],
  });
  if (v !== 'ok') return;
  const name = $('#profName').value.trim(), note = $('#profNote').value.trim();
  try { await api('/api/profiles/' + encodeURIComponent(name), { action: 'save', note }); toast(t('cfg.profile_saved', { name })); }
  catch (e) { toast(e.message, 5000); return; }
  await loadProfiles();
  $('#profSel').value = name; profBtns();
}
async function loadProfile() {
  const name = $('#profSel').value; if (!name) return;
  let p;
  try { p = await api('/api/profiles/' + encodeURIComponent(name)); } catch (e) { toast(e.message, 5000); return; }
  let n = 0, skipped = 0;
  for (const [k, v] of Object.entries(p.values || {})) {
    const m = meta(k);
    if (!m) { skipped++; continue; }
    const e = K.cur.values[k];
    if (e && !e.available) { skipped++; continue; }
    if (sameAsCurrent(m, v)) K.changes.delete(k); else { K.changes.set(k, v); n++; }
  }
  toast(t('cfg.profile_loaded', { name, n }) + (skipped ? ' · ' + t('cfg.profile_skipped', { n: skipped }) : ''), 4000);
  render(); preview();
}
async function deleteProfile() {
  const name = $('#profSel').value; if (!name) return;
  const v = await ask({ title: t('cfg.delete_profile'), html: `<p class="mono">${esc(name)}</p>`,
    buttons: [{ label: t('common.cancel'), value: null, autofocus: true }, { label: t('cfg.delete'), value: 'ok', kind: 'danger-fill' }] });
  if (v !== 'ok') return;
  try { await api('/api/profiles/' + encodeURIComponent(name), { action: 'delete' }); } catch (e) { toast(e.message); }
  $('#profSel').value = ''; loadProfiles();
}

/* A settings key set where its feature is, in Control (the reliable broadcast switch by the Node FOTA, the offline
   rule by the poll) instead of on this page: the same key table and POST /api/settings - its dry run an operator's
   (shown under the rows while typing, as this page's command bar), its apply an admin's, a root key refused while a
   Root FOTA or a FOTA job holds the root (409 BUSY_FOTA) - as rows of a card with its own Apply. o: { keys, title,
   help } (title / help: i18n keys). A key this root has no use for: no row; none left: no card.
   The values: Canopy's own key (the offline rule) from GET /api/state - the root is not read; a root
   key from GET /api/settings?keys= - the root read for that key, once an entry (read: false redraws what is kept). A
   root key that could not be read (the link held by a FOTA, no root) says so: never the default as its value. */
const CARDS = new Map();
const ownKey = (m) => m.source === 'console';
async function cardValues(c) {
  if (!c.metas.every(ownKey)) return api('/api/settings?keys=' + c.metas.map((m) => m.key).join(','));
  const st = await api('/api/state');
  const val = { period: st.period };
  return { values: Object.fromEntries(c.metas.map((m) => [m.key, { value: val[m.key],
    default: m.default, from: 'console', available: true }])) };
}
export async function renderKeyCard(box, o, read = true) {
  if (!box) return;
  let c = CARDS.get(box);
  if (!c) { c = { changes: new Map(), errors: {}, preview: null, seq: 0 }; CARDS.set(box, c); }
  Object.assign(c, o);
  try { if (!K.doc) K.doc = await api('/api/settings/keys'); } catch (e) { box.hidden = true; return; }
  c.metas = c.keys.map(meta).filter((m) => m && fitsRoot(m));
  box.hidden = !c.metas.length;
  if (!c.metas.length) return;
  if (read || !c.cur) { try { c.cur = await cardValues(c); } catch (e) { c.cur = { values: {}, error: errText(e) }; } }
  // a value that is not the root's own answer: not read - its change (made on a value now gone) dropped
  c.metas.filter((m) => unread(m, c.cur)).forEach((m) => c.changes.delete(m.key));
  drawKeyCard(box, c);
}
const unread = (m, cur) => !ownKey(m) && (cur.values[m.key] || {}).from !== 'device';
function drawKeyCard(box, c) {
  const cur = c.cur, dis = c.changes.size ? '' : ' disabled';
  const busy = cur.code === 'BUSY_FOTA';
  const got = c.metas.filter((m) => !unread(m, cur)), not = c.metas.filter((m) => unread(m, cur));
  box.innerHTML = `<div class="row-gap">${c.title ? `<h2 class="eyebrow">${esc(t(c.title))}</h2>` : ''}
      ${c.help ? `<button type="button" class="help" data-tip="${esc(t(c.help))}" aria-label="${esc(t(c.help))}">?</button>` : ''}<span class="spacer"></span>
      <button type="button" class="btn icon sm" data-kc="reload" title="${esc(t('cfg.reload'))}" aria-label="${esc(t('cfg.reload'))}">&#8635;</button></div>
    ${cur.error && !busy ? `<div class="result bad small" title="${esc(cur.error)}">${esc(cur.code ? codeText(cur.code, cur, cur.error) : cur.error)}</div>` : ''}
    ${got.length ? rowsHtml(got, c, c.title ? t(c.title) : got.map(keyLabel).join(', ')) : ''}
    ${not.length ? '<div class="cfg-grid">' + not.map((m) => `<div class="cfg-row ro" data-row="${m.key}">${labelHtml(m, keyTip(m))}
      <div class="cfg-input"><span class="muted" data-unread title="${esc(cur.error || '')}">${esc(t(busy ? 'cfg.unread_busy' : 'cfg.unread'))}</span></div><div class="cfg-note"></div></div>`).join('') + '</div>' : ''}
    <div class="kc-preview small"><span class="cmdbar-lbl">${esc(t('cfg.on_apply'))}</span> <span class="mono" data-kc="preview"></span></div>
    <div class="row-gap"><span class="spacer"></span>
      <button type="button" class="btn sm" data-kc="revert"${dis}>${esc(t('cfg.revert'))}</button>
      <button type="button" class="btn sm primary" data-kc="apply" data-need="admin"${dis}>${esc(t('cfg.apply'))}</button></div>`;
  const btn = (k) => $(`[data-kc="${k}"]`, box);
  btn('reload').onclick = () => renderKeyCard(box, c);
  btn('revert').onclick = () => { c.changes.clear(); c.errors = {}; c.preview = null; drawKeyCard(box, c); };
  btn('apply').onclick = () => applyCard(box, c);
  $$('[data-k]', box).forEach((el) => {
    const m = meta(el.dataset.k);
    el.addEventListener(m.type === 'bool' || m.enum ? 'change' : 'input', () => {
      const v = readInput(m, el), e = cur.values[m.key] || {};
      if (sameAsCurrent(m, v, cur)) c.changes.delete(m.key); else c.changes.set(m.key, v);
      delete c.errors[m.key];
      const row = el.closest('.cfg-row'), ch = c.changes.has(m.key);
      row.classList.toggle('changed', ch); row.classList.remove('error');
      if (m.type === 'bool') row.querySelector('.sw-txt').textContent = el.checked ? 'on' : 'off';
      row.querySelector('.cfg-note').innerHTML = noteHtml(m, e, v, ch, null, true);
      btn('revert').disabled = btn('apply').disabled = !c.changes.size;
      clearTimeout(c.pt); c.pt = setTimeout(() => previewCard(box, c), 300);
    });
  });
  drawCardPreview(box, c);
}
// the commands the card's pending change would send (the dry run: an operator's), refreshed while typing
async function previewCard(box, c) {
  const seq = ++c.seq;
  if (!c.changes.size) { c.preview = null; drawCardPreview(box, c); return; }
  let res;
  try { res = await api('/api/settings', { changes: Object.fromEntries(c.changes), dry_run: true }); }
  catch (e) { res = { ok: false, errors: (e.body && e.body.errors) || null, error: errText(e) }; }
  if (seq !== c.seq) return;
  c.preview = res;
  Object.entries(res.errors || {}).forEach(([k, msg]) => {
    const row = $(`.cfg-row[data-row="${k}"]`, box);
    if (row) { row.classList.add('error'); row.querySelector('.cfg-note').innerHTML = `<span class="bad">${esc(msg)}</span>`; }
  });
  drawCardPreview(box, c);
}
function drawCardPreview(box, c) {
  const el = $('[data-kc="preview"]', box), p = c.preview;
  if (!el) return;
  if (!c.changes.size) { el.innerHTML = `<span class="muted">${esc(t('cfg.no_changes'))}</span>`; return; }
  if (!p) { el.textContent = '…'; return; }
  if (p.errors) { el.innerHTML = `<span class="bad">${esc(t('cfg.n_errors', { n: Object.keys(p.errors).length }))}</span>`; return; }
  if (p.ok === false) { el.innerHTML = `<span class="bad">${esc(p.error || '')}</span>`; return; }
  const cmds = previewCmds(p), warns = warnTexts(p);
  el.innerHTML = (cmds.length ? cmds.map((x) => `<span class="cmd">${esc(x)}</span>`).join('<span class="sep"> · </span>') : esc(t('dlg.no_commands')))
    + (warns.length ? ` <span class="warn" title="${esc(warns.join('\n'))}">⚠ ${warns.length}</span>` : '');
}
async function applyCard(box, c) {
  if (!c.changes.size) return;
  const changes = Object.fromEntries(c.changes);
  let plan;
  try { plan = await api('/api/settings', { changes, dry_run: true }); }
  catch (e) { c.errors = (e.body && e.body.errors) || {}; drawKeyCard(box, c); toast(errText(e), 6000); return; }
  if (await confirmPlan(plan, c.changes.size) !== 'ok') return;
  try { await api('/api/settings', { changes }); toast(t('cfg.applied'), 3000); c.changes.clear(); c.errors = {}; c.preview = null; }
  catch (e) { toast(errText(e), 6000); }
  renderKeyCard(box, c);
}

/* Node names and places as a CSV (mac,name,room,row,col): the Nodes view edits them one by one */
function renderNamesPane(root) {
  root.innerHTML = `<section class="card bk-card">
    <p class="small">${esc(t('names.sub'))}</p>
    <pre class="code small">mac,name,room,row,col
88:57:1d:f1:e0:f1,Pump A,Room 101,1,3</pre>
    <div class="row-gap">
      <a class="btn" href="${esc(apiUrl('/api/labels/export.csv?cols=names'))}" download="canopy-names.csv">${esc(t('names.export'))}</a>
      <label class="btn primary"><span>${esc(t('names.import'))}</span><input id="nmFile" type="file" accept=".csv,text/csv" class="sr-only"></label>
    </div>
    <p class="muted small">${esc(t('names.note'))}</p></section>`;
  $('#nmFile').onchange = (e) => { const f = e.target.files[0]; if (f) importCsv(f); e.target.value = ''; };
}

/* Data and logs: where Canopy keeps its files, how much they take, how long they are kept (the config file sets it) */
async function renderDataPane(root) {
  root.innerHTML = `<div class="muted small">…</div>`;
  let d;
  try { d = await api('/api/data/usage'); } catch (e) { root.innerHTML = `<div class="result bad">${esc(errText(e))}</div>`; return; }
  if (K.group !== 'data') return;
  const mb = (b) => fmtBytes(b || 0);
  const r = d.record || {}, h = d.history || {}, a = d.audit || {};
  const row = (k, v) => `<span>${esc(k)}</span><span class="mono">${v}</span>`;
  const dir = (name, keep) => {
    const x = d.dirs[name] || {};
    return row(t('data.dir.' + name), `${esc(x.path || '—')} · ${esc(t('data.files', { n: x.files || 0 }))} · ${esc(mb(x.bytes))}${keep ? ' · ' + esc(keep) : ''}`);
  };
  root.innerHTML = `<div class="data-kv">
      ${row(t('data.data_dir'), esc(d.data_dir))}
      ${row(t('data.free'), has(d.free_mb) ? esc(d.free_mb + ' MB') : '—')}
      ${dir('sessions', t('data.keep_rec', { d: r.keep_days ?? '—', mb: r.max_mb ?? '—', free: r.min_free_mb ?? '—' }) + (r.stopped ? ' · ' + t('data.rec_stopped') : ''))}
      ${dir('history', t('data.keep_hist', { d: h.days ?? '—', mb: h.max_bytes ? Math.round(h.max_bytes / 1048576) : '—' }))}
      ${dir('audit', t('data.keep_audit', { m: a.keep_months ?? '—', mb: has(a.max_mb) ? Math.round(a.max_mb) : '—' }))}
      ${dir('snapshots')}${dir('fw')}${dir('floorplan')}
    </div>
    ${d.retention ? retentionHtml(d.retention) : `<p class="muted small">${esc(t('data.conf_note'))}</p>`}`;
  if (d.retention) wireRetention(root, d.retention);
}

/* how long the files are kept: an admin sets it here (POST /api/data/retention, data_dir/retention.json over the
   config file's values), in force at once; empty = the config file's value */
function retentionHtml(ret) {
  const admin = can('admin');
  const sec = (s) => ret.fields.filter((f) => f.key.startsWith(s + '.'));
  const row = (f) => `<label class="ret-row"><span>${esc(t('data.ret.' + f.key))}</span>
      <input class="ctl sm num" type="number" min="${f.min}" max="${f.max}" step="1" data-ret="${esc(f.key)}" value="${f.saved ?? ''}" placeholder="${esc(String(f.conf))}"${admin ? '' : ' disabled'}>
      <span class="unit">${esc(t('data.unit.' + f.unit))}</span>
      <span class="muted small">${esc(t('data.ret_now', { v: f.value, conf: f.conf, min: f.min, max: f.max }))}</span></label>`;
  const head = { record: 'sessions', history: 'history', audit: 'audit' };
  return `<section class="card bk-card ret-card"><h3 class="eyebrow">${esc(t('data.ret_title'))}</h3>
    <p class="small muted">${esc(t('data.ret_help'))}</p>
    ${['record', 'history', 'audit'].map((s) => `<div class="ret-sec"><div class="small"><b>${esc(t('data.dir.' + head[s]))}</b></div>${sec(s).map(row).join('')}</div>`).join('')}
    <div class="row-gap"><button type="button" class="btn primary" id="retSave" data-need="admin"${admin ? '' : ' disabled'}>${esc(t('data.ret_save'))}</button>
      <button type="button" class="btn" id="retReset" data-need="admin"${admin ? '' : ' disabled'}>${esc(t('data.ret_reset'))}</button>
      <span id="retMsg" class="small" aria-live="polite"></span></div>
    <p class="muted small">${esc(admin ? t('data.ret_note', { file: ret.file }) : t('data.ret_admin'))}</p></section>`;
}

function wireRetention(root, ret) {
  const msg = $('#retMsg', root);
  const send = async (values) => {
    $$('[data-ret]', root).forEach((el) => el.classList.remove('error'));
    try {
      await api('/api/data/retention', { values });
      toast(t('data.ret_saved'), 3000);
      renderDataPane(root);
    } catch (e) {
      const errs = (e.body && e.body.errors) || {};
      Object.keys(errs).forEach((k) => { const el = $(`[data-ret="${k}"]`, root); if (el) el.classList.add('error'); });
      msg.className = 'small bad';
      msg.textContent = Object.keys(errs).length ? Object.entries(errs).map(([k, v]) => t('data.ret.' + k) + ': ' + v).join(' · ') : errText(e);
    }
  };
  const isSet = (f) => f.saved !== null && f.saved !== undefined;
  const btn = $('#retSave', root);
  if (btn) btn.onclick = () => {
    const values = {};
    $$('[data-ret]', root).forEach((el) => {
      const f = ret.fields.find((x) => x.key === el.dataset.ret);
      const v = el.value.trim();
      if (v === '' ? isSet(f) : Number(v) !== f.saved) values[el.dataset.ret] = v === '' ? null : Number(v);
    });
    if (!Object.keys(values).length) { msg.className = 'small muted'; msg.textContent = t('data.ret_nochange'); return; }
    send(values);
  };
  const rst = $('#retReset', root);
  if (rst) rst.onclick = () => {
    const values = {};
    ret.fields.forEach((f) => { if (isSet(f)) values[f.key] = null; });
    if (!Object.keys(values).length) { msg.className = 'small muted'; msg.textContent = t('data.ret_nochange'); return; }
    send(values);
  };
}

export function initSettings() {
  $('#cfgRevert').onclick = () => { K.changes.clear(); K.errors = {}; K.preview = null; render(); };
  $('#cfgApply').onclick = apply;
  $('#cfgReload').onclick = () => load(true);
  $('#profSel').onchange = profBtns;
  $('#profLoad').onclick = loadProfile;
  $('#profSave').onclick = saveProfile;
  $('#profDel').onclick = deleteProfile;
  on('route', (r) => { if (r === 'settings') load(); });
  // the Nodes pane's relay address tab comes and goes with the tree's unknown parents
  let lastUp = null;
  on('state', () => {
    const u = unknownParents(); if (u === lastUp) return;
    lastUp = u;
    if (!visible() || K.group !== 'nodecfg') return;
    if (!nodeParts().includes(K.nodePart)) { K.nodePart = 'values'; nodePart(); }
    nodeTabs();
  });
  on('lang', () => { if (K.doc) { K.alertsShown = false; render(); loadProfiles(); } });
  /* the keys set in Control, each by the feature that uses it: the reliable broadcast switch by the Node FOTA, the
     offline rule by the poll */
  const CTAB_KEYS = {
    chain: ['#chRbc', { keys: ['rbc'], title: 'chain.rbc', help: 'chain.rbc_help' }],
    poll: ['#pollKeys', { keys: ['period'], title: 'poll.rule', help: 'poll.rule_help' }],
  };
  // read: the card's values read anew (entering the tab or the view: once an entry); false: redrawn from what it has
  const keyCards = (read) => { const x = S.route === 'control' && CTAB_KEYS[S.ctab]; if (x) renderKeyCard($(x[0]), x[1], read); };
  on('ctab', () => keyCards(true)); on('route', () => keyCards(true)); on('lang', () => keyCards(false));
  let lastAdapter = null, wasBusy = false;
  on('conn', (c) => {
    const a = c && c.adapter + '|' + c.connected;
    if (a !== lastAdapter) { lastAdapter = a; if (visible()) load(true); else K.cur = null; keyCards(true); }
    // the link free again (a FOTA job, a Root FOTA ended): what could not be read then is read now
    const busy = !!(c && (c.busy || c.rootfw_busy));
    if (wasBusy && !busy) keyCards(true);
    wasBusy = busy;
  });
}
