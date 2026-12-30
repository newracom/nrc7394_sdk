/* Log view: the console stream (long-poll of /api/events), saved as a file (GET /api/log/export) or a whole recorded
   session (GET /api/sessions/<file>); one raw line to the root (POST /api/console: its reply and the URCs after it,
   a confirmation for a line that resets / reconfigures) or to its debug UART (POST /api/logport). */
import { $, $$, S, on, api, apiUrl, esc, fmtTime, fmtDateTime, sleep, caps } from './core.js';
import { gateBtn, gated } from './map.js';
import { t, errText } from './i18n.js';
import { ask } from './dialog.js';

let logEl;
const history = [];   // console lines typed here, newest last
let hIdx = 0;

function appendLog(e) {
  if ($('#logPause').checked) return;
  if ($('#logOnlyC').checked && e.kind === 'log') return;
  const div = document.createElement('div');
  div.className = e.kind === 'log' ? (e.raw.startsWith('[console] tx') ? 'tx' : '') : (e.kind === 'rep' ? 'c' : e.kind === 'ack' ? 'ack' : 'ev');
  div.dataset.ts = e.ts;
  div.innerHTML = `<span class="ts">${fmtTime(e.ts)}</span> ${esc(e.raw)}`;
  const stick = logEl.scrollTop + logEl.clientHeight >= logEl.scrollHeight - 30;
  logEl.appendChild(div);
  while (logEl.childElementCount > 1500) logEl.removeChild(logEl.firstChild);
  if (stick) logEl.scrollTop = logEl.scrollHeight;
}
function note(text, cls) {
  const div = document.createElement('div');
  div.className = cls || 'tx';
  div.innerHTML = `<span class="ts">${fmtTime(Date.now() / 1000)}</span> ${esc(text)}`;
  logEl.appendChild(div);
  logEl.scrollTop = logEl.scrollHeight;
}

export async function eventsLoop(onParsed) {
  for (;;) {
    try {
      const j = await api(`/api/events?since=${S.since}&wait=20`);
      S.since = j.next;
      let parsed = false;
      for (const e of j.events) { appendLog(e); if (e.kind !== 'log') parsed = true; }
      if (parsed) onParsed();
    } catch (e) { await sleep(2000); }
  }
}

function retime() {
  logEl.querySelectorAll('div[data-ts]').forEach((d) => { const s = d.querySelector('.ts'); if (s) s.textContent = fmtTime(+d.dataset.ts); });
}

// the console's target: the root's command link (its dialect: AT or the root's CLI) or the root's debug UART (the
// connection's log port: the root's CLI, POST /api/logport)
let target = 'root';
const hasUart = () => !!(S.conn && S.conn.config && S.conn.config.log_port);

function gate() {
  if (target === 'uart' && !hasUart()) setTarget('root');
  const ok = target === 'uart' ? hasUart() : !!caps().raw_console;
  gateBtn($('#consoleSend'), ok);
  $('#consoleLine').disabled = !ok;
  $('#consoleTarget [data-t="uart"]').disabled = !hasUart();
  // what an operator types there: a sample root's console takes its CLI (console_dialect), an ATCMD root AT
  const cd = S.conn && (S.conn.console_dialect || S.conn.dialect);
  $('#consoleDialect').textContent = target === 'uart' ? 'CLI' : cd ? cd.toUpperCase() : '—';
  // the placeholder names what this target takes (an AT root: AT commands, not the CLI's)
  const d = target === 'uart' ? 'cli' : cd;
  $('#consoleLine').placeholder = t(d === 'at' ? 'log.console_ph_at' : d === 'cli' ? 'log.console_ph_cli' : 'log.console_ph');
  $('#consoleUrc').disabled = target === 'uart';
}

function setTarget(tg) {
  target = tg;
  $$('#consoleTarget button').forEach((b) => { const on = b.dataset.t === tg; b.classList.toggle('on', on); b.setAttribute('aria-pressed', on); });
  gate();
}

async function post(line, confirm) {
  if (target === 'uart') return api('/api/logport', { line, timeout: 5, confirm });
  return api('/api/console', { line, timeout: 5, urc_s: $('#consoleUrc').checked ? 3 : 0, confirm });
}

async function sendLine() {
  const inp = $('#consoleLine'), btn = $('#consoleSend');
  const line = inp.value.trim();
  if (!line || gated(btn)) return;
  history.push(line); hIdx = history.length;
  inp.value = ''; btn.disabled = true;
  note((target === 'uart' ? 'uart> ' : '> ') + line, 'c');
  try {
    let j;
    try { j = await post(line, false); } catch (e) {
      // a line that resets / reconfigures the root or controls a node: the server asks for a confirmation
      if (!(e.body && e.body.code === 'CONFIRM_REQUIRED')) throw e;
      const go = await ask({ title: t('log.confirm_title'), html: `<p class="mono">${esc(line)}</p><p>${esc(t('log.confirm_body', { why: e.body.reason || '' }))}</p>`,
        buttons: [{ label: t('common.cancel'), value: null, autofocus: true }, { label: t('log.send'), value: 'ok', kind: 'danger-fill' }] });
      if (go !== 'ok') { note('[' + t('log.not_sent') + ']', 'tx'); btn.disabled = false; inp.focus(); return; }
      j = await post(line, true);
    }
    for (const l of j.lines || []) note('< ' + l, 'ack');
    for (const u of j.urcs || []) note('~ ' + u.line, 'ev');
    note(`[${j.end}${j.error ? ': ' + j.error : ''} · ${(j.elapsed ?? 0).toFixed(2)} s${j.urcs ? ' · ' + t('log.urcs', { n: j.urcs.length }) : ''}]`, j.ok ? 'muted-line' : 'tx');
  } catch (e) {
    note('[' + errText(e) + ']', 'tx');
  }
  btn.disabled = false; inp.focus();
}

/* help / ? typed in the console (not sent): the commands Canopy itself uses on this target, a click puts one in the
   line. <mac> / <n> are left for the operator to fill */
const HELP = {
  at: [['AT+WSIO?', 'wsio'], ['AT+WSIOTREE?', 'tree'], ['AT+WSIOTREE="<mac>"', 'node'], ['AT+WSIOCFG?', 'cfg'],
    ['AT+WSOFTAP?', 'softap'], ['AT+WBSSMAXIDLE?', 'idle'], ['AT+WMAXSTA?', 'maxsta'], ['AT+WMCS?', 'mcs'], ['AT+WTXPOWER?', 'txpower']],
  cli: [['wsio tree', 'tree_cli'], ['wsio cfg', 'cfg_cli'], ['wsio info <mac>', 'node_cli'], ['wsio rbc', 'rbc'], ['wsio acked', 'acked']],
};
const helpDialect = () => (target === 'uart' ? 'cli' : (S.conn && (S.conn.console_dialect || S.conn.dialect)) || 'at');
function showHelp(on2) {
  const box = $('#consoleHelp');
  if (on2 === undefined) on2 = box.hidden;
  box.hidden = !on2;
  if (!on2) return;
  const list = HELP[helpDialect()] || HELP.at;
  box.innerHTML = `<div class="small muted">${esc(t('log.help_head', { d: helpDialect().toUpperCase() }))}</div>`
    + list.map(([c, k]) => `<button type="button" class="ch-item" data-c="${esc(c)}"><span class="mono">${esc(c)}</span><span class="muted small">${esc(t('log.h.' + k))}</span></button>`).join('');
  $$('#consoleHelp [data-c]').forEach((b) => {
    b.onclick = () => {
      const inp = $('#consoleLine');
      inp.value = b.dataset.c; showHelp(false); inp.focus();
      const i = inp.value.indexOf('<');                  // the first <...> selected, to type over
      if (i >= 0) inp.setSelectionRange(i, inp.value.indexOf('>', i) + 1);
    };
  });
}

// the recordings (data_dir/sessions/*.jsonl: every line of a session, kept [record] keep_days): read in place a stretch
// at a time (GET /api/sessions/<name>?view=lines: a time range, a text, pages) or downloaded whole
const PAST = { name: null, next: null, n: 0 };
async function loadRecordings() {
  const sel = $('#logRec');
  let j;
  try { j = await api('/api/sessions'); } catch (e) { sel.hidden = true; return; }
  const files = (j.sessions || []).slice().reverse();
  sel.hidden = !files.length;
  sel.innerHTML = `<option value="">${esc(t('log.recordings'))}</option>` + files.map((f) => `<option value="${esc(f)}">${esc(f)}${f === j.current ? ' *' : ''}</option>`).join('');
}
const localInput = (ts) => { const d = new Date(ts * 1000 - new Date(ts * 1000).getTimezoneOffset() * 60000); return d.toISOString().slice(0, 19); };
async function pastRead(more) {
  if (!PAST.name) return;
  const qs = new URLSearchParams({ view: 'lines', limit: '500' });
  const f = $('#lpFrom').value, to = $('#lpTo').value, q = $('#lpQ').value.trim();
  if (f) qs.set('from', String(new Date(f).getTime() / 1000));
  if (to) qs.set('to', String(new Date(to).getTime() / 1000));
  if (q) qs.set('q', q);
  if (more && PAST.next !== null) qs.set('after', String(PAST.next));
  const body = $('#lpBody');
  if (!more) { body.innerHTML = ''; PAST.n = 0; }
  $('#lpState').textContent = t('log.past_loading');
  let j;
  try { j = await api('/api/sessions/' + encodeURIComponent(PAST.name) + '?' + qs.toString()); }
  catch (e) { $('#lpState').textContent = errText(e); return; }
  if (!more && j.first_ts) {
    $('#lpRange').textContent = t('log.past_range', { a: fmtDateTime(j.first_ts), b: j.last_ts ? fmtDateTime(j.last_ts) : '…' });
    if (!f) $('#lpFrom').placeholder = localInput(j.first_ts);
  }
  const frag = document.createDocumentFragment();
  for (const [ts, raw] of j.lines) {
    const div = document.createElement('div');
    div.innerHTML = `<span class="ts">${fmtDateTime(ts)}</span> ${esc(raw)}`;
    frag.appendChild(div);
  }
  body.appendChild(frag);
  PAST.n += j.lines.length; PAST.next = j.next;
  $('#lpMore').hidden = j.next === null || j.next === undefined;
  $('#lpState').textContent = t('log.past_n', { n: PAST.n }) + (j.next !== null && j.next !== undefined ? ' · ' + t('log.past_more') : '');
}
function openPast(name) {
  PAST.name = name; PAST.next = null;
  $('#logPast').hidden = false;
  $('#lpName').textContent = name;
  $('#lpDl').href = apiUrl('/api/sessions/' + encodeURIComponent(name)); $('#lpDl').download = name;
  $('#lpFrom').value = ''; $('#lpTo').value = ''; $('#lpQ').value = '';
  pastRead(false);
}

export function initLog() {
  logEl = $('#log');
  $('#logClear').onclick = () => { logEl.innerHTML = ''; };
  $('#logSave').onclick = () => { $('#logSave').href = apiUrl('/api/log/export'); };
  $('#logRec').onchange = () => {
    const f = $('#logRec').value;
    if (f) openPast(f);
    $('#logRec').value = '';
  };
  $('#lpGo').onclick = () => pastRead(false);
  $('#lpMore').onclick = () => pastRead(true);
  $('#lpQ').onkeydown = (e) => { if (e.key === 'Enter') { e.preventDefault(); pastRead(false); } };
  $('#lpClose').onclick = () => { $('#logPast').hidden = true; PAST.name = null; $('#lpBody').innerHTML = ''; };
  $$('#consoleTarget button').forEach((b) => { b.onclick = () => { setTarget(b.dataset.t); if (!$('#consoleHelp').hidden) showHelp(true); }; });
  $('#consoleSend').onclick = sendLine;
  $('#consoleHelpBtn').onclick = () => showHelp();
  $('#consoleLine').onkeydown = (e) => {
    // help / ? : the command list here, nothing sent
    if (e.key === 'Enter' && /^(help|\?)$/i.test(e.target.value.trim())) { e.preventDefault(); e.target.value = ''; showHelp(true); return; }
    if (e.key === 'Escape' && !$('#consoleHelp').hidden) { showHelp(false); return; }
    if (e.key === 'Enter') { e.preventDefault(); sendLine(); }
    else if (e.key === 'ArrowUp' && history.length) { hIdx = Math.max(0, hIdx - 1); e.target.value = history[hIdx]; e.preventDefault(); }
    else if (e.key === 'ArrowDown' && history.length) { hIdx = Math.min(history.length, hIdx + 1); e.target.value = history[hIdx] || ''; e.preventDefault(); }
  };
  on('conn', gate);
  on('lang', gate);
  on('tz', retime);
  on('route', (r) => { if (r === 'log') { logEl.scrollTop = logEl.scrollHeight; gate(); loadRecordings(); } });
  gate();
}
