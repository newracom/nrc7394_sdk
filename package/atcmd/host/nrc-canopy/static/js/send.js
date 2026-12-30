/* Control view, Send card: an action to every node, label groups or picked nodes (POST /api/send), the commands
   previewed (dry run), a result per node, the failed ones sent again; and Control > Polling: the node poll (GET/POST
   /api/poll; the offline rule under it is a settings key set there: settings.js renderKeyCard). */
import { $, $$, S, on, api, toast, esc, has, fmtTime, fmtPeriod, caps } from './core.js';
import { t, tOr, errText } from './i18n.js';
import { ask } from './dialog.js';
import { targetPicker } from './targets.js';
import { nodeLabel, gateBtn, gated } from './map.js';
import { mcsOptions } from './mcs.js';
import { can as canRole } from './auth.js';

const D = { job: null, timer: null, picker: null, actions: [], dialect: null, poll: null };
const NODE_CFG = ['mcs', 'report', 'cfg'];   // nodecfg.js NODE_CFG_ACTIONS
const DESTRUCTIVE = new Set(['reboot', 'clean', 'clean_noreboot', 'mcs', 'raw']);
// a broadcast's rows (bcast*): what the root said of its copies - no node answers a broadcast, never "ok"
export const ST_CLS = { ok: 'good', no_ack: 'weak', verifying: 'active', refused: 'bad', send_failed: 'bad', queued: 'active', sent: 'active', pending: 'idle', skipped: 'idle',
  bcast: 'good', bcast_partial: 'weak', bcast_unknown: 'idle' };
export const BC_STATUSES = ['bcast', 'bcast_partial', 'bcast_unknown'];

/* one Reboot action, three kinds (SDK op 1 / op 2 / op 2 no reboot): the plain reboot, the tree memory (the parent kept,
   the fast connect record) dropped then a reboot, or the tree memory dropped alone */
const REBOOT_KINDS = ['reboot', 'clean', 'clean_noreboot'];
const actionOf = () => ($('#sdAction').value === 'reboot' ? $('#sdRebootKind').value || 'reboot' : $('#sdAction').value);
function req(dry, extra) {
  const a = actionOf();
  const b = Object.assign({ action: a, targets: D.picker.spec(), dry_run: !!dry }, extra || {});
  const m = $('#sdMode .on'); if (m) b.mode = m.dataset.m;
  // a broadcast's copies from the root (AT+WSIOBC <copies> 1..4; empty: the root's default)
  const cp = $('#sdCopies').value.trim(); if (b.mode === 'broadcast' && cp !== '') b.copies = +cp;
  // resend rounds for the nodes left without an ACK (the server: 0..5; an action it never resends says so)
  const rs = $('#sdResend').value.trim(); if (rs !== '') b.resend = +rs;
  if (a === 'raw') b.hex = $('#sdHex').value.trim();
  if (a === 'mcs') { b.mcs = $('#sdMcs').value; b.gap_s = +$('#sdMcsGap').value; }   // one node at a time, gap_s apart
  if (a === 'report') {   // the app CTRL RCFG: poll / periodic (period: empty = the node keeps its own) / query
    b.report_mode = $('#sdRptMode').value;
    const pv = $('#sdRptPeriod').value.trim();
    if (pv !== '' && b.report_mode !== 'query') b.report_period_s = +pv;
  }
  return b;
}

function renderForm() {
  const a = actionOf();
  const info = D.actions.find((x) => x.name === a) || {};
  $('#sdRebootWrap').hidden = $('#sdAction').value !== 'reboot';
  $('#sdHexWrap').hidden = a !== 'raw';
  $('#sdMcsWrap').hidden = a !== 'mcs';
  $('#sdRptWrap').hidden = a !== 'report';
  $('#sdRptPeriod').disabled = $('#sdRptMode').value === 'query';
  const bc = $('#sdMode [data-m="broadcast"]');
  const bcOk = !!info.broadcast && !!caps().send_broadcast && D.picker.spec().kind === 'all';
  // aria-disabled, not disabled: the reason stays readable as its tooltip
  bc.disabled = false;
  bc.setAttribute('aria-disabled', String(!bcOk));
  // why not: the root (no AT+WSIOBC), the targets, or the action (the server's broadcast_not: every node would answer)
  bc.title = !caps().send_broadcast ? t('send.no_broadcast') : D.picker.spec().kind !== 'all' ? t('send.broadcast_all_only')
    : info.broadcast ? '' : t('send.no_broadcast_action') + (info.broadcast_not ? ' - ' + info.broadcast_not : '');
  if (!bcOk && bc.classList.contains('on')) setMode('unicast');
  // an action (or a broadcast) never resent by itself: "once", the reason as its tooltip
  const bcOn = !!$('#sdMode [data-m="broadcast"].on');
  $('#sdCopiesWrap').hidden = !bcOn;
  const once = bcOn ? t('send.no_resend_broadcast') : info.resend_not || '';
  $('#sdResendNa').hidden = !once;
  $('#sdResendNa').title = once;
  const ok = !!caps().send_unicast && info.unicast !== false;
  gateBtn($('#sdSend'), ok, info.reason ? 'send.action_na' : 'caps.unsupported');
  gateBtn($('#sdPreview'), ok, info.reason ? 'send.action_na' : 'caps.unsupported');
  $('#sdActionNa').hidden = !info.reason;
  $('#sdActionNa').title = info.reason || '';
  const pok = !!caps().poll;
  ['#pollApply', '#pollNow'].forEach((id) => gateBtn($(id), pok));
  $('#sdCaps').hidden = !!caps().send_unicast;
}

// an AT root's ping is the SDK node info query: "Read info" there (its answer is the node's info)
const infoPing = (name) => name === 'ping' && D.dialect === 'at';
const actLabel = (name) => t(infoPing(name) ? 'send.a.info' : 'send.a.' + name);
const actHelp = (name) => t(infoPing(name) ? 'send.ah.info' : 'send.ah.' + name);
function setMode(m) { $$('#sdMode button').forEach((x) => { x.classList.toggle('on', x.dataset.m === m); x.setAttribute('aria-pressed', x.dataset.m === m); }); }

async function loadActions() {
  try {
    const j = await api('/api/send');
    D.actions = j.actions || []; D.dialect = j.dialect; D.job = j.job;
    // the resend count starts at the config's ([app] send_resend); the operator's own value is kept after that
    if (!D.resendSet && has(j.resend_default)) { $('#sdResend').value = j.resend_default; D.resendSet = true; }
    if (j.resend_range) { $('#sdResend').min = j.resend_range[0]; $('#sdResend').max = j.resend_range[1]; }
  } catch (e) { return; }
  const sel = $('#sdAction'); const cur = sel.value || 'ping';
  // only what this root can do (an AT root: no MON_CFG, no light without the app's feature, ...); none at all (no
  // root): every action, disabled, so the form still says what there is
  // one-off actions only: a node's MCS and report settings stay in its NVS - Settings > Node settings
  // Raw hex (a frame built by hand): an admin's only
  const keep = (x) => !NODE_CFG.includes(x.name) && (x.name !== 'raw' || canRole('admin'));
  const can = D.actions.filter((x) => x.unicast && keep(x));
  const list = can.length ? can : D.actions.filter(keep);
  // the reboot kinds this root has, under one "Reboot" entry (its place: the first of them)
  const kinds = list.filter((x) => REBOOT_KINDS.includes(x.name));
  const rk = $('#sdRebootKind'), rkCur = rk.value;
  rk.innerHTML = kinds.map((x) => `<option value="${x.name}"${x.unicast ? '' : ' disabled'}>${esc(t('send.rk.' + x.name))}</option>`).join('');
  if (kinds.some((x) => x.name === rkCur)) rk.value = rkCur;
  const shown = list.filter((x, i) => !REBOOT_KINDS.includes(x.name) || list.findIndex((y) => REBOOT_KINDS.includes(y.name)) === i);
  sel.innerHTML = shown.map((x) => {
    const r = REBOOT_KINDS.includes(x.name);
    return `<option value="${r ? 'reboot' : x.name}"${(r ? kinds.some((k) => k.unicast) : x.unicast) ? '' : ' disabled'}>${esc(r ? t('send.a.reboot') : actLabel(x.name))}</option>`;
  }).join('');
  const curOk = REBOOT_KINDS.includes(cur) ? kinds.some((k) => k.unicast) : D.actions.some((x) => x.name === cur && x.unicast);
  sel.value = curOk ? (REBOOT_KINDS.includes(cur) ? 'reboot' : cur) : (sel.querySelector('option:not([disabled])') || {}).value || cur;
  renderForm(); renderJob();
  const ah = $('#sdActHelp');
  if (ah) { const tx = actHelp(actionOf() || 'ping'); ah.dataset.tip = tx; ah.setAttribute('aria-label', tx); }
}

async function preview() {
  try {
    const p = await api('/api/send', req(true));
    $('#sdPlan').hidden = false;
    $('#sdPlan').textContent = p.commands.slice(0, 200).join('\n') + (p.commands.length > 200 ? `\n… +${p.commands.length - 200}` : '');
    $('#sdPlanHead').textContent = t('send.plan_head', { n: p.targets.count, mode: t('send.mode.' + p.mode), a: actLabel(p.action) })
      + (has(p.node_poll_s) ? ' · ' + t('send.rpt_node_poll', { v: p.node_poll_s ? fmtPeriod(p.node_poll_s) : t('send.rpt_off') }) : '')
      + (p.resend && p.resend_not ? ' · ' + t('send.resend_not_plan', { why: p.resend_not }) : p.resend ? ' · ' + t('send.resend_plan', { n: p.resend }) : '')
      + (p.broadcast && !p.broadcast.bc_done ? ' · ' + t('send.bc_no_done') : '')
      // a light SET to every node goes with its no-ACK flag: a node of an older firmware ignores it and ACKs
      + (p.broadcast && (p.action === 'light_on' || p.action === 'light_off') ? ' · ' + t('send.bc_light_note') : '');
    return p;
  } catch (e) {
    $('#sdPlan').hidden = true; $('#sdPlanHead').textContent = '';
    // a broadcast reaches the monitor-only nodes too: the refusal says how many and what to tick
    if (e && e.code === 'MONITOR_ONLY' && e.body && (e.body.skipped || []).length > 0 && /broadcast/.test(e.body.error || '')) toast(t('send.bc_monitor_only', { n: e.body.skipped.length }), 8000);
    else toast(errText(e) + (e.body && e.body.gap ? ' (' + e.body.gap + ')' : ''), 6000);
    return null;
  }
}

async function send(extra) {
  const p = await (extra && extra.retry_failed ? api('/api/send', req(true, extra)).catch((e) => { toast(errText(e), 5000); return null; }) : preview());
  if (!p) return;
  if (DESTRUCTIVE.has(p.action) || p.mode === 'broadcast' || p.targets.count > 20) {
    const v = await ask({ title: t('send.confirm_title', { a: actLabel(p.action), n: p.targets.count }),
      html: `<pre class="cmdlist">${esc(p.commands.slice(0, 40).join('\n'))}${p.commands.length > 40 ? '\n… +' + (p.commands.length - 40) : ''}</pre>`,
      buttons: [{ label: t('common.cancel'), value: null, autofocus: true }, { label: t('send.send'), value: 'ok', kind: DESTRUCTIVE.has(p.action) ? 'danger-fill' : 'primary' }] });
    if (v !== 'ok') return;
  }
  try { await api('/api/send', req(false, extra)); } catch (e) { toast(errText(e), 6000); return; }
  refresh();
}

// a report send's answer in the operator's words: a query says what the node runs now, a change what it took
function rptText(r) {
  const m = r.report_mode ? tOr('send.rpt_short.' + r.report_mode, r.report_mode) : '?';
  return r.report_period ? `${m} ${r.report_period} s` : `${m} (${t('send.rpt_kept')})`;
}
export function rowDetail(r) {
  // the root's TX_RESULT of the row's frame (AT+WSIOTXRES=1; control.py _on_stream): its next hop's result
  const tx = r.tx ? ` [${t('send.tx_label')}: ${tOr('send.tx.' + r.tx, r.tx)}]` : '';
  return rowText(r) + tx;
}
function rowText(r) {
  // a tree settings row (CTRL CFG): each key's result in the node's answer - applied now, after its next start, or
  // refused (range, read only ...) - and the value it runs / keeps
  if (r.cfg && Object.keys(r.cfg).length) {
    return Object.entries(r.cfg).map(([k, x]) => `${k}=${has(x.v) ? x.v : '—'}`
      + (x.res === 'live' ? '' : ` (${tOr('ncfg.res.' + x.res, x.res)})`)).join(' · ')
      + (r.status !== 'ok' && r.detail ? ' — ' + r.detail : '');
  }
  if (r.status === 'ok' && r.report_res !== undefined && r.report_res !== null) {
    if (r.report_query) return t('send.rpt_now', { v: rptText(r) });
    return t(r.report_res === 'not_saved' ? 'send.rpt_not_saved' : 'send.rpt_taken', { v: rptText(r) });
  }
  return r.detail || '';
}

function renderJob() {
  const j = D.job; if (!j) return;
  const run = j.running;
  $('#sdSend').disabled = run;
  const counts = j.counts || {};
  $('#sdState').className = 'st ' + (run ? 'active' : j.state === 'done' ? 'good' : j.state === 'failed' ? 'bad' : 'idle');
  // a send with resend rounds: which one runs (1 the first send)
  const rnd = run && j.rounds > 1 && j.round ? ` · ${t('send.round', { k: j.round, n: j.rounds })}` : '';
  // a broadcast's end: the root's word on its copies (its BC_DONE), the one result there is
  const bcr = j.broadcast && j.broadcast.result ? ' · ' + t('send.bc.' + j.broadcast.result, { id: j.broadcast.id ?? '?' }) : '';
  $('#sdState').textContent = j.id ? `#${j.id} ${actLabel(j.action)} · ${t('send.mode.' + j.mode)} · ${t('chain.state.' + j.state)}${rnd}${bcr}` : t('chain.state.idle');
  $('#sdCounts').innerHTML = Object.keys(counts).sort().map((k) => `<span class="st ${ST_CLS[k] || 'idle'}">${esc(t('send.st.' + k))} ${counts[k]}</span>`).join(' ');
  const rows = (j.rows || []).slice().sort((a, b) => (a.status === 'ok') - (b.status === 'ok') || (b.hop ?? -1) - (a.hop ?? -1));
  $('#sdRows tbody').innerHTML = rows.map((r) => `<tr><td class="mono">${r.mac}</td><td>${esc(nodeLabel(r.mac))}</td><td class="num">${r.hop ?? '—'}</td>
    <td><span class="st ${ST_CLS[r.status] || 'idle'}">${esc(t('send.st.' + r.status))}</span></td><td class="num">${r.tries || '—'}</td><td class="mono small">${esc(r.detail === 'monitor_only' ? t('canopy.no_short') : rowDetail(r))}${has(r.seq) ? ' seq ' + r.seq : ''}${has(r.ack_try) && r.ack_try !== r.tries ? ' · ' + esc(t('send.ack_try', { k: r.ack_try })) : ''}${has(r.rtt_ms) ? ' · ' + r.rtt_ms + ' ms' : ''}</td></tr>`).join('')
    || `<tr><td colspan="6" class="muted">—</td></tr>`;
  // a broadcast's rows are not failed ones (nothing tells which node missed it): only send_failed goes again
  const failed = (j.rows || []).filter((r) => !['ok', 'queued', 'pending', 'sent', 'skipped', ...BC_STATUSES].includes(r.status)).length;
  $('#sdRetry').disabled = run || !failed;
  $('#sdRetry').textContent = t('send.retry', { n: failed });
}

async function refresh() {
  try { D.job = (await api('/api/send')).job; } catch (e) { return; }
  renderJob();
  clearTimeout(D.timer);
  if (D.job.running) D.timer = setTimeout(refresh, 800);
}

// -- poll ------------------------------------------------------------------------------------------------------
async function loadPoll() {
  try { D.poll = await api('/api/poll'); } catch (e) { return; }
  const p = D.poll;
  const put = (id, v) => { if (document.activeElement !== $(id)) $(id).value = has(v) ? Math.round(v) : ''; };
  put('#pollIv', p.interval_s);
  // an AT root: the table read (the root's memory) and the node info poll (air) on their own periods
  const at = has(p.node_interval_s);
  $$('.poll-at').forEach((el) => { el.hidden = !at; });
  if (at) {
    put('#pollNodeIv', p.node_interval_s); put('#pollNodeDelay', p.node_delay_s);
    // one round per period: every listed node asked once, one at a time, no retry (a silent one: the next round)
    $('#pollNodeNote').textContent = p.node_interval_s ? t('send.node_iv_note', { s: Math.round(p.node_interval_s) }) : t('send.node_iv_off');
  }
  // an AT root: its counters (AT+WSIOSTAT?) and its stations' signal (AT+WSTAINFO), each on its own period (0 off)
  const stat = has(p.root_stat_s);
  $$('.poll-stat').forEach((el) => { el.hidden = !stat; });
  if (stat) {
    put('#pollRootStat', p.root_stat_s); put('#pollStaInfo', p.sta_info_s);
    const last = (x, cmd, n) => (x ? `${fmtTime(x.ts)} · ${x.ok ? 'OK' : 'ERROR'}${n ? ' · ' + n(x) : ''}` : '—') + ` · ${cmd || ''}`;
    $('#pollRootStatLast').textContent = last(p.last_root_stat, p.stat_command);
    $('#pollStaInfoLast').textContent = last(p.last_sta_info, p.sta_command, (x) => t('send.poll_rows', { n: x.rows ?? 0 }));
  }
  $('#pollCmd').textContent = p.command || '—';
  $('#pollLast').textContent = p.last ? `${fmtTime(p.last.ts)} · ${p.last.ok ? 'OK' : 'ERROR'} · ${t('send.poll_rows', { n: p.last.rows })}` : '—';
  if (at) {
    $('#pollNodeCmd').textContent = p.node_command || '—';
    const ln = p.last_nodes, pr = p.node_progress;
    let txt = ln ? `${fmtTime(ln.ts)} · ${t('send.poll_answered', { a: ln.answered ?? '—', n: ln.asked })}` : '—';
    if (pr) txt += ' · ' + t('rt.node_running', { a: pr.asked, n: pr.of });
    else if (p.node_hold_until) txt += ' · ' + t('send.node_held', { t: fmtTime(p.node_hold_until) });
    $('#pollNodeLast').textContent = txt;
  }
}
async function pollSet(now) {
  const iv = $('#pollIv').value.trim();
  const b = now ? { now: true } : { interval_s: iv === '' ? 0 : +iv };
  if (!now && D.poll && has(D.poll.node_interval_s)) {
    const nv = $('#pollNodeIv').value.trim(), dv = $('#pollNodeDelay').value.trim();
    b.node_interval_s = nv === '' ? 0 : +nv;
    if (dv !== '') b.node_delay_s = +dv;
  }
  if (!now && D.poll && has(D.poll.root_stat_s)) {
    const rv = $('#pollRootStat').value.trim(), sv = $('#pollStaInfo').value.trim();
    if (rv !== '') b.root_stat_s = +rv;
    if (sv !== '') b.sta_info_s = +sv;
  }
  try { await api('/api/poll', b); toast(now ? t('send.poll_started') : t('send.poll_set')); } catch (e) { toast(errText(e), 5000); }
  setTimeout(loadPoll, now ? 1500 : 200);
}

export function initSend() {
  D.picker = targetPicker($('#sdTargets'));
  D.picker.onChange(() => { renderForm(); $('#sdPlan').hidden = true; $('#sdPlanHead').textContent = ''; });
  $('#sdAction').onchange = () => { renderForm(); $('#sdPlan').hidden = true; };
  $('#sdRebootKind').onchange = () => { renderForm(); actTip(); $('#sdPlan').hidden = true; };
  $('#sdRptMode').onchange = () => { renderForm(); $('#sdPlan').hidden = true; };
  $$('#sdMode button').forEach((b) => { b.onclick = () => { if (b.getAttribute('aria-disabled') !== 'true') { setMode(b.dataset.m); renderForm(); } }; });
  $('#sdPreview').onclick = (e) => { if (!gated(e.currentTarget)) preview(); };
  $('#sdSend').onclick = (e) => { if (!gated(e.currentTarget)) send(); };
  $('#sdRetry').onclick = () => send({ retry_failed: true });
  $('#pollApply').onclick = (e) => { if (!gated(e.currentTarget)) pollSet(false); };
  $('#pollNow').onclick = (e) => { if (!gated(e.currentTarget)) pollSet(true); };
  const mcsSel = () => { const v = $('#sdMcs').value; $('#sdMcs').innerHTML = mcsOptions(v === 'rc' ? 255 : (v === '' ? 0 : +v)); };
  mcsSel(); on('lang', mcsSel);
  // the action's own help (send.ah.<action>: what the node does, when to use it, the risk)
  const actTip = () => { const tx = actHelp(actionOf() || 'ping'); $('#sdActHelp').dataset.tip = tx; $('#sdActHelp').setAttribute('aria-label', tx); };
  $('#sdAction').addEventListener('change', actTip);
  const help = () => { actTip(); $('#sdHelp').dataset.tip = t('send.help'); $('#sdHelp').setAttribute('aria-label', t('send.help'));
    $('#pollHelp').dataset.tip = t('send.poll_help'); $('#pollHelp').setAttribute('aria-label', t('send.poll_help')); };
  help();
  on('conn', () => { if (D.dialect !== (S.conn || {}).dialect) loadActions(); else renderForm(); });
  on('ctab', (tab) => { if (tab === 'send') { loadActions(); refresh(); } if (tab === 'poll') loadPoll(); });
  on('target-node', (d) => { if (d.tab === 'send') { D.picker.setMacs([d.mac]); $('#sdPlan').hidden = true; } });
  on('lang', () => { help(); loadActions(); });
  on('tz', () => { renderJob(); loadPoll(); });
  loadActions(); loadPoll();
  // back in Control with the Polling tab kept: the periods as they are now (another session may have set them; Set
  // sends all three)
  on('route', (r) => { if (r === 'control' && S.ctab === 'poll') loadPoll(); });
}
