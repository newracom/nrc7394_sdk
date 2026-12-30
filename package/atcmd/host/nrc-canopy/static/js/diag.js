/* Diagnose (the node panel's second tab: GET /api/node/<mac>/diag) and Health (the side panel's third tab:
   GET /api/health). The ping is a series of POST /api/send {action: ping, targets: [mac]}, one at a time, each
   row's rtt_ms collected. */
import { $, $$, S, on, api, esc, has, band, fmtAge, fmtTime, caps, sleep } from './core.js';
import { t, errText } from './i18n.js';
import { selectNode, gateBtn, gated, nodeTabDiag, stLabel } from './map.js';

const D = { mac: null, minutes: 60, data: null, ts: 0, ping: null, pinging: false, health: null, hts: 0 };
const PING_MAX = 20;
const RTT_BUCKETS = [100, 250, 500, 1000, Infinity];

// ---------------------------------------------------------------- Diagnose
export async function renderDiag(mac, force) {
  if (!mac) return;
  if (mac !== D.mac) { D.mac = mac; D.data = null; D.ping = null; D.pinging = false; force = true; renderPing(); }
  if (!force && Date.now() - D.ts < 4000) { gate(); return; }     // the state refresh comes every 2 s
  D.ts = Date.now();
  let d = null;
  try { d = await api(`/api/node/${encodeURIComponent(mac)}/diag?minutes=${D.minutes}`); } catch (e) { d = { error: errText(e) }; }
  if (D.mac !== mac) return;
  D.data = d;
  paint();
}

function node() { return S.state && D.mac ? S.state.nodes[D.mac] : null; }

function gate() {
  const n = node();
  const mo = !!(n && n.monitor_only);
  gateBtn($('#dgPing'), !!caps().send_unicast && !mo && !D.pinging, mo ? 'canopy.none_tip' : D.pinging ? 'diag.running' : 'caps.unsupported');
}

function paint() {
  gate();
  const d = D.data;
  if (!d || d.error) {
    ['#dgPath', '#dgWhy'].forEach((id) => { $(id).innerHTML = `<li class="muted">${esc(d && d.error ? d.error : '—')}</li>`; });
    $('#dgLink').innerHTML = '';
    return;
  }
  // the path, the node first, then each parent up to the root
  $('#dgPath').innerHTML = d.path.map((h, i) => `<li data-mac="${esc(h.mac)}" tabindex="0" class="${h.placeholder ? 'ph' : ''}">
      <span class="st ${esc(h.status)}" title="${esc(stLabel(h.status))}"></span>
      <span class="dp-lbl">${esc(h.label)}${h.monitor_only ? ` <span class="pill-mini idle">${esc(t('canopy.no_short'))}</span>` : ''}</span>
      <span class="muted small">${h.is_root ? esc(t('map.root')) : 'hop ' + (has(h.hop) ? h.hop : '?')}</span>
      <span class="spacer"></span>
      ${i < d.path.length - 1 ? `<span class="rssi ${band(h.rssi)}" title="${esc(t('diag.link_to_parent'))}">${has(h.rssi) ? h.rssi + ' dBm' : '—'}</span>` : ''}
      <span class="muted small" title="${esc(t('diag.last_heard'))}">${h.placeholder ? '' : has(h.age) ? esc(t('common.ago', { t: fmtAge(h.age) })) : esc(t('common.never'))}</span>
    </li>`).join('');
  $$('#dgPath [data-mac]').forEach((li) => {
    const go = () => { if (!li.classList.contains('ph') && li.dataset.mac !== D.mac) selectNode(li.dataset.mac, true); };
    li.onclick = go; li.onkeydown = (e) => { if (e.key === 'Enter') go(); };
  });
  // link quality
  const L = d.link;
  const st = (s, u) => (s ? `${s.min} / ${s.avg} / ${s.max}${u}` : '—');
  $('#dgLink').innerHTML = `${sparkSvg(L.samples)}
    <div class="kvgrid small">
      <span>RSSI ${esc(t('diag.mmm'))}</span><span class="mono">${esc(st(L.rssi, ' dBm'))}</span>
      <span>SNR ${esc(t('diag.mmm'))}</span><span class="mono">${esc(st(L.snr, ' dB'))}</span>
      <span>${esc(t('diag.samples'))}</span><span class="mono">${L.samples.length} · ${esc(t('diag.last_min', { n: L.minutes }))}</span>
      ${L.parents.length > 1 ? `<span>${esc(t('diag.parents'))}</span><span class="mono">${L.parents.length}</span>` : ''}
    </div>`;
  // why it dropped
  $('#dgWhy').innerHTML = d.why.map((e) => `<li class="${esc(e.kind === 'gone' || e.kind === 'left' ? 'alert' : e.kind)}">
      <span class="t">${fmtTime(e.ts)}</span>${esc(t('evc.k.' + e.kind))} · ${esc(e.text)}
      <div class="muted small">${esc(t('diag.at_time'))}: ${esc(e.parent_label || e.parent || '—')}${has(e.rssi) ? ` · <span class="rssi ${band(e.rssi)}">${e.rssi} dBm</span>` : ''}</div></li>`).join('')
    || `<li class="muted">${esc(t('diag.no_drops'))}</li>`;
}

// RSSI (accent) and SNR (muted) over the window; values over the y range, time over x
function sparkSvg(samples) {
  if (!samples || samples.length < 2) return `<div class="muted small">${esc(t('diag.few_samples'))}</div>`;
  const W = 300, H = 64, P = 4;
  const t0 = samples[0][0], t1 = samples[samples.length - 1][0] || t0 + 1;
  const vals = samples.flatMap((s) => [s[1], s[2]]).filter((v) => typeof v === 'number');
  const lo = Math.min(...vals), hi = Math.max(...vals) === lo ? lo + 1 : Math.max(...vals);
  const x = (ts) => P + (W - 2 * P) * ((ts - t0) / ((t1 - t0) || 1));
  const y = (v) => H - P - (H - 2 * P) * ((v - lo) / (hi - lo));
  const line = (i) => samples.filter((s) => typeof s[i] === 'number').map((s, k) => `${k ? 'L' : 'M'}${x(s[0]).toFixed(1)},${y(s[i]).toFixed(1)}`).join('');
  return `<svg class="dspark" viewBox="0 0 ${W} ${H}" role="img" aria-label="${esc(t('diag.link'))}">
    <path class="snr" d="${line(2)}"></path><path class="rssi" d="${line(1)}"></path>
    <text x="${W - P}" y="11" text-anchor="end">${hi}</text><text x="${W - P}" y="${H - 6}" text-anchor="end">${lo}</text></svg>
    <div class="dspark-leg small"><span class="k rssi">RSSI</span><span class="k snr">SNR</span><span class="spacer"></span><span class="muted">${fmtTime(t0)} – ${fmtTime(t1)}</span></div>`;
}

function renderPing() {
  const el = $('#dgPingRes');
  if (!el) return;
  const p = D.ping;
  gate();
  if (!p) { el.innerHTML = ''; return; }
  const ok = p.tries.filter((x) => x.ok), rtts = ok.map((x) => x.rtt).filter((v) => typeof v === 'number').sort((a, b) => a - b);
  const loss = p.tries.length ? Math.round(100 * (p.tries.length - ok.length) / p.tries.length) : 0;
  const med = rtts.length ? rtts[Math.floor(rtts.length / 2)] : null;
  const avg = rtts.length ? Math.round(rtts.reduce((a, b) => a + b, 0) / rtts.length) : null;
  const counts = RTT_BUCKETS.map(() => 0);
  rtts.forEach((v) => { counts[RTT_BUCKETS.findIndex((b) => v < b)]++; });
  const top = Math.max(1, ...counts);
  const bl = ['<100', '<250', '<500', '<1000', '≥1000'];
  el.innerHTML = `<div class="ping-sum">
      <span><span class="bignum">${loss}%</span> <span class="muted small">${esc(t('diag.loss'))}</span></span>
      <span class="mono small">${esc(t('diag.sent_ok', { n: p.tries.length, m: p.n, ok: ok.length }))}</span>
      <span class="mono small">RTT ${rtts.length ? `${rtts[0]} / ${med} / ${avg} / ${rtts[rtts.length - 1]} ms` : '—'}</span>
      <button type="button" class="help" data-tip="${esc(t('diag.rtt_help'))}" aria-label="${esc(t('diag.rtt_help'))}">?</button></div>
    <div class="ping-dots">${p.tries.map((x, i) => `<span class="pd ${x.ok ? 'ok' : 'bad'}" title="#${i + 1} ${esc(t('send.st.' + x.status))}${has(x.rtt) ? ' · ' + x.rtt + ' ms' : ''}"></span>`).join('')}${D.pinging ? '<span class="pd run"></span>' : ''}</div>
    ${rtts.length ? `<div class="ping-hist">${counts.map((c, i) => `<span class="ph-col" title="${bl[i]} ms: ${c}"><i style="height:${Math.round(100 * c / top)}%"></i><b>${bl[i]}</b></span>`).join('')}</div>` : ''}
    ${p.error ? `<div class="bad small">${esc(p.error)}</div>` : ''}`;
}

async function runPing() {
  const mac = D.mac;
  if (!mac || D.pinging) return;
  const n = Math.max(1, Math.min(PING_MAX, Math.round(+$('#dgCount').value || 5)));
  D.pinging = true;
  D.ping = { mac, n, tries: [], error: null };
  renderPing();
  for (let i = 0; i < n && D.pinging && D.mac === mac; i++) {
    let r;
    try {
      // resend 0 whatever [app] send_resend says: each ping one try, the loss counted as it is
      r = await api('/api/send', { action: 'ping', targets: { kind: 'macs', macs: [mac], include_offline: true }, mode: 'unicast', ack_wait_s: 3, resend: 0 });
    } catch (e) { D.ping.error = errText(e); break; }
    let j = null;
    for (let k = 0; k < 60; k++) {
      await sleep(250);
      try { j = (await api('/api/send')).job; } catch (e) { continue; }
      if (j && j.id === r.job && !j.running) break;
    }
    const row = j && j.id === r.job ? (j.rows || []).find((x) => x.mac === mac) : null;
    if (D.mac !== mac) break;
    D.ping.tries.push({ ok: !!row && row.status === 'ok', rtt: row ? row.rtt_ms : null, status: row ? row.status : 'pending' });
    renderPing();
  }
  D.pinging = false;
  renderPing();
}

// ---------------------------------------------------------------- Health
export async function renderHealth(force) {
  if (!force && Date.now() - D.hts < 10000) return;
  D.hts = Date.now();
  try { D.health = await api('/api/health'); } catch (e) { return; }
  const h = D.health;
  const none = `<li class="static muted">${esc(t('common.none'))}</li>`;
  $('#hlWindow').textContent = t('health.window', { h: Math.round(h.window_s / 3600) }) + (h.since ? ' · ' + t('health.since', { t: fmtTime(h.since) }) : '');
  $('#hlDrops').innerHTML = h.disconnects.map((r) => `<li data-mac="${esc(r.mac)}" tabindex="0"><span>${esc(r.label)} <span class="st ${esc(r.status || '')}"></span></span><span class="v">${esc(t('health.times', { n: r.count }))}</span></li>`).join('') || none;
  $('#hlWeak').innerHTML = h.weak_links.map((r) => `<li data-mac="${esc(r.mac)}" tabindex="0"><span>${esc(r.label)} <span class="muted">← ${esc(r.parent_label || '?')}</span></span><span class="v rssi ${band(r.rssi)}">${r.rssi} dBm</span></li>`).join('') || none;
  $('#hlReboots').innerHTML = h.reboots.map((r) => `<li data-mac="${esc(r.mac)}" tabindex="0"><span>${esc(r.label)}</span><span class="v">${esc(t('health.times', { n: r.count }))}</span></li>`).join('') || none;
  $$('#sideHealth [data-mac]').forEach((li) => {
    li.onclick = () => selectNode(li.dataset.mac, true);
    li.onkeydown = (e) => { if (e.key === 'Enter') selectNode(li.dataset.mac, true); };
  });
}

export function initDiag() {
  $('#dgPing').onclick = (e) => { if (!gated(e.currentTarget)) runPing(); };
  $$('#dgMin button').forEach((b) => {
    b.onclick = () => {
      D.minutes = +b.dataset.min;
      $$('#dgMin button').forEach((x) => { x.classList.toggle('on', x === b); x.setAttribute('aria-pressed', x === b); });
      if (D.mac) renderDiag(D.mac, true);
    };
  });
  on('conn', () => { if (nodeTabDiag()) gate(); });
  on('lang', () => { if (nodeTabDiag()) { paint(); renderPing(); } D.hts = 0; });
  on('tz', () => { if (nodeTabDiag()) paint(); });
}
