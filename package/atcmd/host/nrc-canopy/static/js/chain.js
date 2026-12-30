/* Control view, FOTA chain card: image + targets + options -> dry run -> confirm -> the job (GET/POST /api/fota/job):
   step stepper, pass / chunk progress, per-hop medians, counters, ETA, abort / skip, the job log. */
import { $, $$, S, on, api, toast, esc, has, fmtAge, fmtTime, fmtBytes, caps } from './core.js';
import { t, errText } from './i18n.js';
import { ask } from './dialog.js';
import { FW, loadFw } from './fw.js';
import { targetPicker, hopText } from './targets.js';
import { nodeLabel, gateBtn, gated } from './map.js';

const C = { job: null, timer: null, picker: null, lastLog: 0, logJob: 0 };
const visible = () => S.route === 'control' && C.tab === 'chain';

function num(id) { const v = $(id).value.trim(); return v === '' ? undefined : +v; }
function chk(id) { return $(id).checked; }

function options() {
  const o = {};
  Object.assign(o, {
    slots: $('#chSlots .on').dataset.s, bcast_passes: num('#chPasses'), bcast_until_med: num('#chUntil'),
    apply_spread_s: num('#chSpread'), apply_wait_s: num('#chApplyWait'), apply: chk('#chApply'), census: chk('#chCensus'),
    level_w: num('#chLevelW'), level_dup: num('#chLevelDup'), relay_group: chk('#chRelayGroup'), legacy_airtime: chk('#chLegacy'),
    group_mcs: num('#chGroupMcs'), ch_bw: num('#chChBw'), pace: num('#chPace'), erase_wait: num('#chErase'),
    repair_sweeps: num('#chSweeps'), repair_queries: num('#chQueries'), apply_delay_s: num('#chDelay'),
    apply_hop_step_s: num('#chHopStep'), apply_all: chk('#chApplyAll'), restore: chk('#chRestore'),
    mode: $('#chMode').value, force: chk('#chForce'),
  });
  Object.keys(o).forEach((k) => { if (o[k] === undefined || Number.isNaN(o[k])) delete o[k]; });
  return o;
}

function body(dry) {
  return { action: 'start', image: $('#chImage').value, targets: C.picker.spec(), options: options(), dry_run: !!dry };
}

function planHtml(p) {
  const e = p.estimate || {};
  const rows = [
    [t('chain.backend'), `${p.backend} · ${p.adapter}`],
    [t('chain.image'), `${p.image.name} · ${fmtBytes(p.image.size)} · FWID ${p.image.fwid || '—'} · md5 ${p.image.md5}`],
    [t('chain.targets'), `${p.targets.count} · hop ${hopText(p.targets.hops)}${p.targets.offline.length ? ' · ' + t('tgt.offline_n', { n: p.targets.offline.length }) : ''}${(p.targets.skipped || []).length ? ' · ' + t('tgt.monitor_n', { n: p.targets.skipped.length }) : ''}`],
  ];
  if (has(e.pace_ms)) rows.push([t('chain.pace'), `${e.pace_ms} ms${has(e.slots_n) ? ` · slots ${e.slots_n} × ${e.slot_ms} ms` : ''}${has(e.level_w) ? ` · W ${e.level_w} ms` : ''}`]);
  if (has(e.bcast_s)) rows.push([t('chain.est_bcast'), `${fmtAge(e.bcast_s)} (${e.passes} × ${fmtAge(e.pass_s)} + ${t('chain.erase_wait')} ${e.erase_wait_s}s)`]);
  if (has(e.apply_s)) rows.push([t('chain.est_apply'), fmtAge(e.apply_s)]);
  if (e.air_model) rows.push(['air', e.air_model]);
  return `<table class="kv">${rows.map(([k, v]) => `<tr><td>${esc(k)}</td><td>${esc(v)}</td></tr>`).join('')}</table>
    ${(p.warnings || []).length ? `<ul class="warnlist">${p.warnings.map((w) => `<li>${esc(w)}</li>`).join('')}</ul>` : ''}
    <div class="dlg-label">${esc(t('chain.commands'))}</div><pre class="cmdlist">${esc((p.commands || []).join('\n'))}</pre>
    ${p.commands_at ? `<div class="dlg-label">AT</div><pre class="cmdlist">${esc(p.commands_at.join('\n'))}</pre>` : ''}`;
}

async function preview(thenStart) {
  if (!$('#chImage').value) { toast(t('chain.pick_image'), 4000); return; }
  let p;
  try { p = await api('/api/fota/job', body(true)); } catch (e) { toast(errText(e), 6000); return; }
  const btns = thenStart
    ? [{ label: t('common.cancel'), value: null, autofocus: true }, { label: t('chain.start'), value: 'go', kind: 'danger-fill' }]
    : [{ label: t('common.close'), value: null, kind: 'primary' }];
  const v = await ask({ title: thenStart ? t('chain.confirm_title') : t('chain.preview'), html: planHtml(p), buttons: btns, wide: true });
  if (v !== 'go') return;
  try { await api('/api/fota/job', body(false)); toast(t('chain.started')); } catch (e) { toast(errText(e), 6000); }
  refresh();
}

async function act(action) {
  const j = C.job || {};
  const v = await ask({ title: t(action === 'abort' ? 'chain.abort_title' : 'chain.skip_title'),
    html: `<p>${esc(t(action === 'abort' ? 'chain.abort_body' : 'chain.skip_body', { step: j.step ? t('chain.step.' + j.step) : '—' }))}</p>`,
    buttons: [{ label: t('common.cancel'), value: null, autofocus: true }, { label: t(action === 'abort' ? 'chain.abort' : 'chain.skip'), value: 'ok', kind: 'danger-fill' }] });
  if (v !== 'ok') return;
  try { await api('/api/fota/job', { action }); } catch (e) { toast(errText(e), 5000); }
  refresh();
}

function renderImages() {
  const sel = $('#chImage'); const cur = sel.value;
  sel.innerHTML = `<option value="">—</option>` + FW.files.map((f) => `<option value="${esc(f.name)}">${esc(f.name)}${f.fwid ? ' · ' + esc(f.fwid) : ''} · ${esc(fmtBytes(f.size))}</option>`).join('');
  if (cur && FW.files.some((f) => f.name === cur)) sel.value = cur;
  else if (!cur && FW.files.length) sel.value = FW.files[0].name;       // the newest upload
  const f = FW.files.find((x) => x.name === sel.value);
  $('#chImageInfo').textContent = f ? `md5 ${f.md5} · crc32 ${f.crc32}${f.note ? ' · ' + f.note : ''}` : '';
  if (C.picker) C.picker.rerender();
}

function renderForm() {
  // the Canopy FOTA session's options: shown with a root that has the chain's link (an AT dialect), not without a link or
  // in a replay
  $('#chWsio').hidden = (S.conn || {}).dialect !== 'at';
  const s = $('#chSlots .on') ? $('#chSlots .on').dataset.s : 'relay';
  $('#chLevelWrap').hidden = s !== 'level';
  const ok = !!caps().fota_chain;
  $('#chCaps').hidden = ok;
  gateBtn($('#chStart'), ok, 'caps.unsupported');
  gateBtn($('#chPreview'), ok, 'caps.unsupported');
}

const STEP_CLS = { done: 'past', running: 'cur active', skipped: 'past skip', failed: 'cur bad', aborted: 'cur bad', pending: '' };

function renderJob() {
  const j = C.job; if (!j) return;
  const run = j.running;
  $('#chSetup').classList.toggle('dim', run);
  $$('#chSetup input, #chSetup select, #chSetup .seg button, #chSetup .tpick button').forEach((el) => { el.disabled = run; });
  $('#chStart').disabled = run; $('#chPreview').disabled = run;
  $('#chAbort').disabled = !run; $('#chSkip').disabled = !run || ['targets', 'prepare', 'restore', 'load'].includes(j.step);
  const stCls = j.state === 'done' ? 'good' : j.state === 'failed' || j.state === 'aborted' ? 'bad' : run ? 'active' : 'idle';
  $('#chState').className = 'st ' + stCls;
  $('#chState').textContent = t('chain.state.' + (j.state || 'idle'));
  $('#chJobId').textContent = j.id ? `#${j.id}${j.image ? ' · ' + j.image.name : ''}${j.backend ? ' · ' + j.backend : ''}${j.session ? ' · sess ' + j.session : ''}` : '';
  $('#chSteps').innerHTML = (j.steps || []).map((s) => `<span class="${STEP_CLS[s.status] || ''}" title="${esc(s.status + (s.note ? ' · ' + s.note : '') + (s.t0 ? ' · ' + fmtTime(s.t0) : ''))}">${esc(t('chain.step.' + s.name))}${s.status === 'skipped' ? ' ⤼' : ''}</span>`).join('');
  // the bar follows the running step: chunks of the pass (bcast, load), nodes (repair, apply), then the wait
  let c = j.chunk || null;
  const w = j.wait || null;
  const waitProg = () => (w && has(w.total_s) && w.total_s > 0 ? { pos: Math.round(w.total_s - w.left_s), size: Math.round(w.total_s), wait: true } : null);
  if (j.step === 'repair' && j.repair) c = { pos: j.repair.pos, size: j.repair.size };
  else if (j.step === 'apply' && j.apply && has(j.apply.size) && j.apply.pos + 1 < j.apply.size) c = { pos: j.apply.pos + 1, size: j.apply.size };
  else if ((j.step === 'apply' || j.step === 'census') && w) c = waitProg() || c;
  const pct = j.state === 'done' ? 100 : c && c.size ? Math.min(100, Math.round(100 * c.pos / c.size)) : 0;
  $('#chBar').style.width = pct + '%';
  $('#chBar').className = 'bar ' + (j.state === 'done' ? 'good' : stCls === 'bad' ? 'bad' : '');
  const p = j.pass || {};
  const label = j.step === 'bcast'
    ? (p.full ? t('chain.pass_n', { i: p.full, n: p.passes }) : p.union ? t('chain.union', { n: p.union }) : (j.pass_label || ''))
    : j.step === 'repair' && j.repair ? t('chain.repair_n', { i: j.repair.sweep, n: j.repair.sweeps, pos: j.repair.pos, size: j.repair.size })
      : j.step === 'load' ? t('chain.loading') : j.step === 'apply' && c && c.wait ? t('chain.apply_wait')
        : j.step ? t('chain.step.' + j.step) : '';
  $('#chPass').textContent = label;
  $('#chChunk').textContent = c ? (c.wait ? `${fmtAge(c.pos)} / ${fmtAge(c.size)}` : `${c.pos} / ${c.size}`) : '—';
  $('#chPct').textContent = j.state && j.state !== 'idle' ? pct + ' %' : '—';
  const cn = j.counters || {};
  const tg = j.targets || {};
  const kv = [
    [t('chain.complete'), `${j.complete ?? 0} / ${tg.count ?? '—'}`],
    ['ETA', has(j.eta_s) ? fmtAge(j.eta_s) : '—'],
    [t('chain.pace'), has(j.pace_ms) ? j.pace_ms + ' ms' : '—'],
    ['tx err', has(cn.tx_err) ? cn.tx_err : '—', cn.tx_err > 0 ? 'warn' : ''],
    ['NACK', has(cn.nacks) ? cn.nacks : '—'],
    [t('chain.round'), j.round || '—'],
  ];
  $('#chKv').innerHTML = kv.map(([k, v, cls]) => `<span class="${cls || ''}">${esc(k)} <b>${esc(v)}</b></span>`).join('');
  const hops = j.hops || {};
  const hk = Object.keys(hops).sort((a, b) => (a === '?') - (b === '?') || +a - +b);
  $('#chHops tbody').innerHTML = hk.map((h) => { const r = hops[h]; return `<tr><td class="num">${esc(h)}</td><td class="num">${r.targets ?? '—'}</td><td class="num">${r.answered ?? '—'}</td>
    <td class="num">${has(r.med) ? r.med + ' %' : '—'}</td><td class="num">${has(r.p25) ? r.p25 + ' %' : '—'}</td><td class="num">${has(r.p75) ? r.p75 + ' %' : '—'}</td><td class="num">${r.complete ?? '—'}</td></tr>`; }).join('')
    || `<tr><td colspan="7" class="muted">—</td></tr>`;
  // results: who did not make it (incomplete, apply refused, census other / silent)
  const res = [];
  const fails = new Set();
  (j.incomplete || []).forEach((m) => fails.add(m));
  if (j.apply && has(j.apply.accepted)) {
    res.push(`${t('chain.apply')}: ${t('chain.accepted', { n: j.apply.accepted ?? 0, m: j.apply.sent ?? 0 })}${(j.apply.rebooted || []).length ? ' · ' + t('chain.rebooted', { n: j.apply.rebooted.length }) : ''}`);
    (j.apply.refused || []).forEach((m) => fails.add(m));
  }
  if (j.census) {
    res.push(`${t('chain.census')}: ${t('chain.running_id', { n: j.census.running, m: j.census.targets, id: j.census.ident })} · ${t('chain.other', { n: Object.keys(j.census.other || {}).length })} · ${t('chain.silent', { n: (j.census.silent || []).length })}`);
    Object.keys(j.census.other || {}).forEach((m) => fails.add(m));
    (j.census.silent || []).forEach((m) => fails.add(m));
  }
  if (j.error) res.push(`<span class="bad">${esc(j.error)}</span>`);
  $('#chResult').innerHTML = res.map((x) => `<div>${x.startsWith('<span') ? x : esc(x)}</div>`).join('');
  C.fails = [...fails];
  $('#chFails').hidden = !C.fails.length || run;
  $('#chFails').textContent = t('chain.fails_to_targets', { n: C.fails.length });
  $('#chFailList').innerHTML = C.fails.slice(0, 60).map((m) => `<span class="chip" title="${esc(m)}">${esc(nodeLabel(m))}</span>`).join('') + (C.fails.length > 60 ? ` <span class="muted">+${C.fails.length - 60}</span>` : '');
  // log
  const el = $('#chLog');
  if (C.logJob !== j.id) { el.innerHTML = ''; C.lastLog = 0; C.logJob = j.id; }
  const log = j.log || [];
  const fresh = log.filter((e) => e.ts > C.lastLog);
  fresh.forEach((e) => { const d = document.createElement('div'); d.className = /WARNING|fail|refused|abort|no answer/i.test(e.text) ? 'tx' : /DONE|done|result|running /.test(e.text) ? 'ack' : ''; d.innerHTML = `<span class="ts">${fmtTime(e.ts)}</span> ${esc(e.text)}`; el.appendChild(d); });
  if (fresh.length) { C.lastLog = fresh[fresh.length - 1].ts; el.scrollTop = el.scrollHeight; }
  while (el.childElementCount > 400) el.removeChild(el.firstChild);
  const nb = $('#navFotaBadge');
  if (nb && run) { nb.textContent = t('chain.step.' + (j.step || 'targets')); nb.hidden = false; }
}

export async function refresh() {
  try { C.job = await api('/api/fota/job'); } catch (e) { return; }
  renderJob();
  clearTimeout(C.timer);
  if (C.job.running || visible()) C.timer = setTimeout(refresh, C.job.running ? 1000 : 3000);
}

export function initChain() {
  // the version column marks the nodes whose FWID differs from the image picked (a "differs" quick pick takes them)
  C.picker = targetPicker($('#chTargets'), { fota: true, target: () => { const f = FW.files.find((x) => x.name === $('#chImage').value); return f ? f.fwid : ''; } });
  $$('#chSlots button').forEach((b) => { b.onclick = () => { $$('#chSlots button').forEach((x) => { x.classList.toggle('on', x === b); x.setAttribute('aria-pressed', x === b); }); renderForm(); }; });
  $('#chImage').onchange = renderImages;
  $('#chPreview').onclick = (e) => { if (!gated(e.currentTarget)) preview(false); };
  $('#chStart').onclick = (e) => { if (!gated(e.currentTarget)) preview(true); };
  $('#chAbort').onclick = () => act('abort');
  $('#chSkip').onclick = () => act('skip_step');
  $('#chFails').onclick = () => { C.picker.setMacs(C.fails || []); toast(t('chain.fails_set', { n: (C.fails || []).length })); };
  on('fw', renderImages);
  on('conn', renderForm);
  on('ctab', (tab) => { C.tab = tab; if (tab === 'chain') { loadFw(); renderForm(); refresh(); } });
  on('target-node', (d) => { if (d.tab === 'chain' && !(C.job && C.job.running)) C.picker.setMacs([d.mac]); });
  on('route', (r) => { if (r === 'control' && C.tab === 'chain') { loadFw(); refresh(); } });
  on('lang', () => { renderForm(); if (C.job) { C.lastLog = 0; $('#chLog').innerHTML = ''; renderJob(); } });
  on('tz', () => { if (C.job) { C.lastLog = 0; $('#chLog').innerHTML = ''; renderJob(); } });
  renderImages(); renderForm(); refresh();
}
