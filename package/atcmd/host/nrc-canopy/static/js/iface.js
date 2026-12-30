/* Interface view: pick an adapter and connect (GET /api/interfaces, POST /api/connect, /api/disconnect; the link
   comes up in the background, followed through GET /api/connection), the root AP (start / stop / restart), install. */
import { runtimeHtml } from './runtime.js';
import { $, $$, S, on, emit, api, esc, toast, fmtAge, fmtDateTime, caps } from './core.js';
import { t, errText } from './i18n.js';
import { gateBtn } from './map.js';
import { R, rootStatus, wireRootButtons } from './rootctl.js';

const I = { ifs: null, sel: null, sessions: [], rootConf: null, rootConfKey: '' };
const MAIN = ['cli', 'at_uart', 'at_spi'];
const VIRTUAL = ['sim', 'replay'];   // no UI card (tests and --sim / --replay); kept selected when running
const visible = () => S.route === 'iface';

function adapter(name) { return I.ifs && I.ifs.adapters.find((a) => a.name === name); }

async function loadInterfaces() {
  try { I.ifs = await api('/api/interfaces'); } catch (e) { toast(t('iface.load_failed', { e: e.message })); return; }
  if (!I.sel) {
    const cur = S.conn && S.conn.adapter;
    I.sel = MAIN.concat(VIRTUAL).includes(cur) ? cur : 'cli';
  }
  let ss = null;
  try { ss = await api('/api/sessions'); I.sessions = ss.sessions || []; } catch (e) { I.sessions = []; }
  renderCards(); renderForm(); renderRec(ss && ss.record);
}

// the session recording and its caps (canopy/recorder.py)
function renderRec(r) {
  const el = $('#ifRec');
  if (!r) { el.textContent = ''; return; }
  const mb = (b) => (b / 1048576).toFixed(1);
  el.className = 'muted small' + (r.stopped ? ' warn' : '');
  el.textContent = !r.enabled ? t('iface.rec_off')
    : (r.stopped ? t('iface.rec_stopped', { free: Math.round(r.stopped.free_mb), min: r.min_free_mb }) : t('iface.rec_on', { f: r.current || '—' }))
      + ' · ' + t('iface.rec_caps', { n: r.files, mb: mb(r.bytes), max: r.max_mb, d: r.keep_days });
}

function renderCards() {
  const cur = S.conn && S.conn.adapter;
  const card = (name, big) => {
    const a = adapter(name) || { available: false };
    const on2 = I.sel === name;
    return `<label class="${big ? 'ifcard' : 'ifchip'}${on2 ? ' on' : ''}${a.available ? '' : ' na'}">
      <input type="radio" name="ifsel" value="${name}"${on2 ? ' checked' : ''}>
      <span class="ifc-title">${esc(t('iface.' + name))}${cur === name ? ` <span class="pill-mini good">${esc(t('iface.current'))}</span>` : ''}</span>
      ${big ? `<span class="ifc-sub">${esc(t('iface.' + name + '_sub'))}</span>` : ''}
      ${a.available ? '' : `<span class="ifc-na">${esc(t('iface.unavailable'))}</span>`}
    </label>`;
  };
  $('#ifCards').innerHTML = MAIN.map((n) => card(n, true)).join('');
  $$('input[name=ifsel]').forEach((r) => { r.onchange = () => { I.sel = r.value; renderCards(); renderForm(); }; });
}

// the port fields take any path (a pty, a by-id link) and suggest the ports the server lists
function portOptions() {
  const ports = (I.ifs && I.ifs.serial_ports) || [];
  $('#ifPortList').innerHTML = ports.map((p) => `<option value="${esc(p.device)}">${p.description && p.description !== 'n/a' ? esc(p.description) : ''}</option>`).join('');
}

function renderForm() {
  const name = I.sel, a = adapter(name) || {};
  const uart = name === 'cli' || name === 'at_uart';
  $('#ifPortWrap').hidden = !uart;
  $('#ifBaudWrap').hidden = !uart;
  $('#ifLogWrap').hidden = name !== 'at_uart' && name !== 'at_spi';
  $('#ifSpiWrap').hidden = name !== 'at_spi';
  $('#ifSimWrap').hidden = name !== 'sim';
  $('#ifReplayWrap').hidden = name !== 'replay';
  if (uart) portOptions();
  // the header's port/baud follow the live source once per new source
  const cfg = (S.conn && S.conn.config) || {};
  const key = (S.conn && S.conn.adapter) + '|' + (cfg.port || '') + '|' + (cfg.baud || '');
  if (S.conn && S.conn.adapter === name && key !== I.prefillKey) {
    I.prefillKey = key;
    if (cfg.port) $('#ifPort').value = cfg.port;
    if (cfg.log_port) $('#ifLogPort').value = cfg.log_port;
    if (cfg.baud) {
      const b = $('#ifBaud'), v = String(cfg.baud);
      if (![...b.options].some((o) => o.value === v)) b.insertAdjacentHTML('beforeend', `<option value="${esc(v)}">${esc(v)}</option>`);
      b.value = v;
    }
  }
  if (name === 'at_spi') {
    const spi = (I.ifs && I.ifs.spi) || {};
    const sel = $('#ifSpi'); const keep = sel.value;
    sel.innerHTML = `<option value="">${esc(t('iface.auto'))}</option>` + (spi.devices || []).map((d) => `<option>${esc(d)}</option>`).join('');
    if (keep) sel.value = keep;
  }
  if (name === 'replay') {
    const sel = $('#ifReplay'); const keep = sel.value;
    sel.innerHTML = I.sessions.slice().reverse().map((f) => `<option>${esc(f)}</option>`).join('') || `<option value="">${esc(t('iface.no_sessions'))}</option>`;
    if (keep) sel.value = keep;
  }
  const btn = $('#ifConnect');
  gateBtn(btn, !!a.available, name === 'at_spi' ? 'iface.spi_na' : 'iface.unavailable_title');
}

function renderStatus() {
  const c = S.conn;
  const el = $('#ifStatus');
  if (!c) { el.innerHTML = ''; return; }
  const cfg = c.config || {}, src = c.source || {};
  const where = cfg.port || src.port || (c.adapter === 'replay' ? src.file : '') || '';
  const cls = c.connected ? 'good' : c.adapter === 'none' ? 'idle' : 'weak';
  const txt = c.adapter === 'none' ? t('iface.disconnected') : c.connected ? t('iface.connected') : t('iface.connecting');
  const since = c.connected && c.since ? `<span class="muted" title="${esc(fmtDateTime(c.since))}">${esc(fmtAge(Date.now() / 1000 - c.since))}</span>` : '';
  el.innerHTML = `<span class="dot ${cls}" aria-hidden="true"></span><b>${esc(txt)}</b>${since}
    ${c.adapter !== 'none' ? `<span class="mono">${esc(t('iface.' + c.adapter))}${where ? ' · ' + esc(where) : ''}${cfg.baud ? ' @ ' + esc(cfg.baud) : ''}</span>` : ''}
    ${c.detail && !c.connected && c.detail !== 'disconnected' ? `<span class="warn mono">${esc(c.detail)}</span>` : ''}`;
  gateBtn($('#ifDisconnect'), c.adapter !== 'none', 'iface.nothing_connected');
}

// SSID / frequency: what the last start used (connection.root_conf, kept on the server); before any start, what a
// start would use (the dry run lists the AT+WSOFTAP command; nothing is sent)
async function loadRootConf() {
  const c = S.conn;
  const key = c ? c.adapter + '|' + c.connected + '|' + (c.root_conf ? c.root_conf.ts : '') : '';
  if (key === I.rootConfKey) return;
  I.rootConfKey = key; I.rootConf = null;
  if (!c || !caps().root_control) { renderRoot(); return; }
  if (c.root_conf && c.root_conf.ssid) { I.rootConf = c.root_conf; renderRoot(); return; }
  try {
    const j = await api('/api/root/start', { dry_run: true });
    const cmd = (j.commands || []).find((x) => x.startsWith('AT+WSOFTAP='));
    const m = cmd && cmd.match(/^AT\+WSOFTAP=([^,]+),"([^"]*)"/);
    if (m) I.rootConf = { freq: m[1], ssid: m[2] };
  } catch (e) { /* 501 or no root: nothing to show */ }
  renderRoot();
}

function renderRoot() {
  const st = rootStatus(), r = S.conn && S.conn.root;
  $('#rootState').textContent = t('root.st_' + st.key);
  $('#rootDot').className = 'dot big ' + st.cls;
  $('#rootUp').textContent = r && r.ts && st.key === 'running' ? fmtAge(Date.now() / 1000 - r.ts) : '';
  const parts = [];
  const rc = I.rootConf;
  if (rc) parts.push(rc.ssid, String(rc.freq || '').replace('@', ' MHz @') + 'M', ...[rc.security, rc.country].filter(Boolean));
  $('#rootInfo').title = rc && rc.ts ? t('root.conf_last', { t: fmtDateTime(rc.ts) }) : '';
  if (r && r.mac) parts.push(r.mac);
  if (r && r.stations !== undefined && r.stations !== null) parts.push(t('root.stations', { n: r.stations }));
  // AT+WSIOSTAT? (the root stat poll, adapters/at_common.py poll_root_stat): its heap now / at the least, the L2
  // forwarding counters in the tip
  const sy = r && r.stat && r.stat.sys, l2 = r && r.stat && r.stat.l2;
  if (sy && sy.heap_free !== undefined) {
    parts.push(t('root.heap', { f: Math.round(sy.heap_free / 1024), m: Math.round(sy.heap_min / 1024) }));
    if (l2) $('#rootInfo').title += ($('#rootInfo').title ? '\n' : '') + t('root.stat_tip', { u: l2.fwd_up, d: l2.fwd_down, x: l2.fwd_drop, a: fmtAge(Math.max(0, Date.now() / 1000 - r.stat.ts)) });
  }
  const ok = !!caps().root_control;
  $('#rootInfo').textContent = parts.join(' · ') || (ok ? '—' : t('root.no_cap'));
  $('#rootRuntime').innerHTML = runtimeHtml(S.conn && S.conn.runtime);
  $$('#rootBtns [data-root-action]').forEach((b) => gateBtn(b, ok, 'root.no_cap'));
  const last = R.last;
  const el = $('#rootResult');
  el.hidden = !last;
  if (last) {
    el.className = 'result ' + (last.ok ? 'good' : last.unsupported ? 'weak' : 'bad');
    el.textContent = last.ok ? last.text : last.reason;
    el.title = last.ok ? '' : (last.detail || '');
  }
}

async function connect() {
  const btn = $('#ifConnect');
  if (btn.getAttribute('aria-disabled') === 'true') return;
  const name = I.sel, b = { adapter: name };
  if (name === 'cli' || name === 'at_uart') {
    b.port = $('#ifPort').value.trim(); b.baud = +$('#ifBaud').value;
    if (!b.port) { toast(t('iface.pick_port')); $('#ifPort').focus(); return; }
    if (name === 'at_uart' && $('#ifLogPort').value.trim()) b.log_port = $('#ifLogPort').value.trim();
  } else if (name === 'at_spi') {
    if ($('#ifSpi').value) b.port = $('#ifSpi').value;
    // the root's debug UART (USB serial of the Pi): its log, and its CLI in the Log view
    if ($('#ifLogPort').value.trim()) b.log_port = $('#ifLogPort').value.trim();
  } else if (name === 'sim') {
    b.sim_nodes = +$('#ifSimN').value || 30;
  } else if (name === 'replay') {
    b.file = $('#ifReplay').value;
    if (!b.file) { toast(t('iface.no_sessions')); return; }
  }
  btn.disabled = true;
  try {
    await api('/api/connect', b);
    toast(t('iface.connecting_to', { name: t('iface.' + name) }));
    emit('conn-poll', { fast: true });
  } catch (e) { toast(t('iface.connect_failed', { e: errText(e) }), 5000); }
  btn.disabled = false;
}

export function initIface() {
  $('#ifConnect').onclick = connect;
  $('#ifDisconnect').onclick = async (e) => {
    if (e.currentTarget.getAttribute('aria-disabled') === 'true') return;
    try { await api('/api/disconnect', {}); toast(t('iface.disconnected')); emit('conn-poll', { fast: true }); } catch (err) { toast(errText(err)); }
  };
  $('#ifRefresh').onclick = loadInterfaces;
  $$('input[name=stopMode]').forEach((r) => { r.onchange = () => { R.stopMode = r.value; }; });
  $$('input[name=restartMode]').forEach((r) => { r.onchange = () => { R.restartMode = r.value; }; });
  wireRootButtons($('#rootBtns'));
  on('route', (r) => { if (r === 'iface') { loadInterfaces(); renderStatus(); renderRoot(); } });
  on('conn', () => {
    if (!visible()) return;
    renderStatus(); renderRoot(); loadRootConf();
    const cur = S.conn && S.conn.adapter;
    if (I.ifs && cur !== I.lastCur) { I.lastCur = cur; renderCards(); renderForm(); }
  });
  on('rootctl', () => renderRoot());
  on('lang', () => { if (I.ifs) { renderCards(); renderForm(); renderStatus(); renderRoot(); } });
}
