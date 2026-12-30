/* Event center (GET /api/events/center, POST /api/events/center/read): the view with its filters, search and CSV, the
   bell badge in the navigation (GET /api/state events_center: unread, last_id, top severity), and the alert rules'
   notifications: a rule event whose "notify" asks for it becomes a toast and / or a browser notification. */
import { $, $$, S, on, emit, api, apiUrl, esc, toast, fmtDateTime, fmtAge, band, has } from './core.js';
import { t } from './i18n.js';
import { apOwnerLabel } from './map.js';

const SEVS = ['info', 'warning', 'error', 'critical'];
const JOIN_KEYS = { 0: 'unknown', 1: 'boot', 2: 'beacon_loss', 3: 'deauth', 4: 'roam' };
const E = { sev: new Set(), kind: '', q: '', mac: '', unread: false, kinds: [], seen: null, loading: false, timer: null };
const visible = () => S.route === 'events';

function query(extra) {
  const p = new URLSearchParams();
  if (E.sev.size) p.set('severity', [...E.sev].join(','));
  if (E.kind) p.set('kind', E.kind);
  if (E.q.trim()) p.set('q', E.q.trim());
  if (E.mac) p.set('mac', E.mac);
  if (E.unread) p.set('unread', '1');
  Object.entries(extra || {}).forEach(([k, v]) => p.set(k, v));
  return p.toString();
}

// an event in this language, from its kind and params (the server's English text is the tooltip)
export function evText(e) {
  const p = e.params || {};
  switch (e.kind) {
    case 'join': return t('ev.join', { reason: JOIN_KEYS[p.reason] ? t('join.' + JOIN_KEYS[p.reason]) : 'reason ' + p.reason });
    case 'left': return t('evc.t.left');
    case 'gone': return t('evc.t.gone', { t: fmtAge(p.age_s) });
    case 'quiet': return t(p.in_table === false ? 'evc.t.quiet_table' : 'evc.t.quiet', { t: fmtAge(p.age_s) });
    case 'back': return t('evc.t.back');
    case 'alert': return p.code === 1 ? t('ev.alert_parent') + (has(p.val) ? ', ' + t('ev.outage', { s: p.val }) : '') : t('ev.alert', { code: p.code });
    case 'roam': return t(p.derived ? 'ev.roam_derived' : 'ev.roam') + `: ${apOwnerLabel(p.pbssid)} → ${apOwnerLabel(p.bssid)}`;
    case 'reboot': return t('ev.reboot', { reason: p.reason ?? '?' }) + (has(p.pup) ? ', ' + t('ev.prev_up', { t: fmtAge(p.pup) }) : '');
    case 'fota': return t('evc.t.fota_job', { job: p.job, res: t('chain.state.' + (p.result || 'failed')) });
    case 'root_up': return t('evc.t.root_up');
    case 'root_down': return t('evc.t.root_down');
    case 'ping': return p.received ? t('evc.t.ping', { r: p.received, s: p.sent, avg: p.avg_ms }) : t('evc.t.ping_none');
    case 'root_wsio':
      // the root's +WSIOEVENT RX_DROP (a running total) / TREE_FAIL (canopy/evcenter.py)
      return p.ev === 'rx_drop' ? t('evc.t.rx_drop', { n: p.total }) : t('evc.t.tree_fail');
    case 'root_settings': {
      // a channel switch, the root's tree settings saved / loaded / reset (canopy/api.py root_csa / root_wsiocfg)
      if (p.csa) return t('evc.t.root_csa', { from: p.from || '?', to: p.freq, n: p.count });
      if (p.wsiocfg) return t('evc.t.root_wsiocfg', { op: t('root.ap.nvs.' + p.wsiocfg), n: p.keys ?? '?' });
      // the saved Root AP settings sent again after the root came up by itself (canopy/api.py _on_root_ready)
      if (p.skipped) return t('evc.t.root_set_skipped', { why: p.skipped });
      let s = t('evc.t.root_set', { n: (p.sent || []).length });
      if ((p.failed || []).length) s += ' · ' + t('evc.t.root_set_failed', { c: p.failed.join(', ') });
      if ((p.mismatch || []).length) s += ' · ' + t('evc.t.root_set_mismatch', { f: p.mismatch.map((m) => m.field).join(', ') });
      return s;
    }
    case 'root_auto': {
      // the root up without its SoftAP (canopy/rootauto.py); unknown result: the server's text
      const r = p.result === 'failed' && p.tries >= p.tries_max ? 'failed_last' : p.result;
      const k = 'evc.t.root_auto_' + r;
      const s = t(k, { ssid: (p.conf || {}).ssid || '?', n: p.tries || 0, max: p.tries_max || 0, err: p.error || '' });
      return s === k ? e.text : s;
    }
    case 'link_up': return t('evc.t.link_up', { a: p.adapter || '?' });
    case 'link_down': return t('evc.t.link_down', { d: p.detail || '?' });
    case 'storage': return t(p.state === 'stopped' ? 'evc.t.rec_stopped' : 'evc.t.rec_resumed', { free: Math.round(p.free_mb || 0), min: p.min_mb });
    case 'rule': {
      if (p.test) return `${p.rule} · ${t('alert.test_event')}`;
      // a storm of one tick is one event; a rule over its rate per minute names what it held back
      const more = p.suppressed ? ' ' + t('alert.suppressed', { n: p.suppressed }) : '';
      if (p.count > 1) return `${p.rule} · ${t('alert.group', { n: p.count, list: p.shown || '' })}${more}`;
      const d = Object.assign({}, p.detail || {}, { subject: p.subject });
      if (has(d.age_s)) d.age = fmtAge(d.age_s);
      const k = 'alert.d.' + p.type;
      const s = t(k, d);
      return s === k || /\{\w+\}/.test(s) ? e.text : `${p.rule} · ${s}${more}`;
    }
    default: return e.text;
  }
}

function render(j) {
  $('#evTotal').textContent = t('evc.total', { n: j.total });
  $('#evUnread').hidden = !j.unread;
  $('#evUnread').textContent = t('evc.unread', { n: j.unread });
  $('#evCsv').href = apiUrl('/api/events/center?' + query({ format: 'csv' }));
  if (!E.kinds.length && j.kinds) {
    E.kinds = j.kinds;
    $('#evKind').innerHTML = `<option value="">${esc(t('evc.all_kinds'))}</option>` + j.kinds.map((k) => `<option value="${k}">${esc(t('evc.k.' + k))}</option>`).join('');
    $('#evKind').value = E.kind;
  }
  $('#evMacChip').hidden = !E.mac;
  $('#evMacTxt').textContent = E.mac;
  const nodes = (S.state && S.state.nodes) || {};
  $('#evTable tbody').innerHTML = j.events.map((e) => {
    const lbl = e.mac ? ((nodes[e.mac] || {}).label || e.label || e.mac) : '—';
    return `<tr data-id="${e.id}"${e.mac ? ` data-mac="${esc(e.mac)}"` : ''} tabindex="0" class="${e.read ? 'read' : 'unread'}">
      <td class="mono">${esc(fmtDateTime(e.ts))}</td>
      <td><span class="sev ${esc(e.severity)}">${esc(t('evc.sev.' + e.severity))}</span></td>
      <td>${esc(t('evc.k.' + e.kind))}</td>
      <td>${esc(lbl)}${e.mac ? ` <span class="mono muted">${esc(e.mac.slice(-8))}</span>` : ''}</td>
      <td class="ev-what" title="${esc(e.text)}">${esc(evText(e))}</td>
      <td>${e.parent ? esc(apOwnerLabel(e.parent)) : '—'}</td>
      <td class="num rssi ${band(e.rssi)}">${has(e.rssi) ? e.rssi : '—'}</td></tr>`;
  }).join('') || `<tr><td colspan="7" class="muted">${esc(t('evc.none'))}</td></tr>`;
  $$('#evTable tbody tr[data-id]').forEach((tr) => {
    const open = async () => {
      if (tr.classList.contains('unread')) {
        tr.classList.replace('unread', 'read');
        try { await api('/api/events/center/read', { ids: [+tr.dataset.id] }); } catch (e) { /* the next poll shows it */ }
      }
      if (tr.dataset.mac && nodes[tr.dataset.mac]) emit('select-node', tr.dataset.mac);
    };
    tr.onclick = open; tr.onkeydown = (ev) => { if (ev.key === 'Enter') open(); };
  });
}

async function load() {
  if (!visible() || E.loading) return;
  E.loading = true;
  try { render(await api('/api/events/center?' + query({ limit: 500 }))); } catch (e) { /* server down: keep */ }
  E.loading = false;
}
function loadSoon() { clearTimeout(E.timer); E.timer = setTimeout(load, 200); }

function renderSev() {
  $('#evSev').innerHTML = SEVS.map((s) => `<button type="button" data-sev="${s}" class="${E.sev.has(s) ? 'on' : ''}" aria-pressed="${E.sev.has(s)}"><span class="sev ${s}">${esc(t('evc.sev.' + s))}</span></button>`).join('');
  $$('#evSev [data-sev]').forEach((b) => { b.onclick = () => { const s = b.dataset.sev; if (E.sev.has(s)) E.sev.delete(s); else E.sev.add(s); renderSev(); loadSoon(); }; });
}

// ---------------------------------------------------------------- bell + notifications
function badge(ec) {
  const b = $('#bellBadge'), nb = $('#navEvBadge');
  const n = ec ? ec.unread : 0;
  b.hidden = nb.hidden = !n;
  b.textContent = nb.textContent = n > 99 ? '99+' : String(n);
  b.className = 'bell-badge ' + ((ec && ec.top) || '');
  $('#bellBtn').title = t('evc.bell') + (n ? ' · ' + t('evc.unread', { n }) : '');
}
export const browserNotify = () => ('Notification' in window) && window.isSecureContext;
async function notify(ec) {
  if (E.seen === null) { E.seen = ec.last_id; return; }      // what was there before this page opened is not new
  if (ec.last_id <= E.seen) { if (ec.last_id < E.seen) E.seen = ec.last_id; return; }  // the server restarted
  const since = E.seen;
  E.seen = ec.last_id;
  let j;
  try { j = await api('/api/events/center?since=' + since + '&kind=rule&limit=20'); } catch (e) { return; }
  j.events.slice().reverse().forEach((e) => {
    const text = evText(e);
    if ((e.notify || []).includes('toast')) toast(`${t('evc.sev.' + e.severity)} · ${text}`, 6000);
    if ((e.notify || []).includes('browser') && browserNotify() && Notification.permission === 'granted') {
      try { new Notification('Canopy · ' + t('evc.sev.' + e.severity), { body: text, tag: 'canopy-' + e.id }); } catch (err) { /* blocked */ }
    }
  });
}

export function initEvents() {
  renderSev();
  $('#evKind').onchange = (e) => { E.kind = e.target.value; loadSoon(); };
  $('#evQ').oninput = (e) => { E.q = e.target.value; loadSoon(); };
  $('#evUnreadOnly').onchange = (e) => { E.unread = e.target.checked; loadSoon(); };
  $('#evMacX').onclick = () => { E.mac = ''; if (location.hash.includes('?')) history.replaceState(null, '', '#/events'); loadSoon(); };
  $('#evReadAll').onclick = async () => { try { await api('/api/events/center/read', { all: true }); } catch (e) { toast(e.message); } load(); };
  $('#bellBtn').onclick = () => { location.hash = '#/events'; };
  on('route', (r) => {
    if (r !== 'events') return;
    const m = (location.hash.match(/[?&]mac=([0-9a-fA-F:]{17})/) || [])[1];
    if (m) E.mac = m.toLowerCase();
    load();
  });
  on('state', (st) => {
    const ec = st && st.events_center;
    if (!ec) return;
    badge(ec);
    notify(ec);
    if (visible() && ec.last_id !== E.lastShown) { E.lastShown = ec.last_id; load(); }
  });
  on('lang', () => { renderSev(); E.kinds = []; if (visible()) load(); });
  on('tz', () => { if (visible()) load(); });
}
