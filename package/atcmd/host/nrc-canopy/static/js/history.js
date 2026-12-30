/* Link history (P5): the node panel's History tab (GET /api/history/series + GET /api/history for one MAC) and the
   tree's topology changes per day (GET /api/history/daily, drawn in the Replay view). */
import { $, $$, S, on, api, esc, has, fmtTime, fmtDateTime } from './core.js';
import { t, errText } from './i18n.js';

const H = { mac: null, days: 1, series: null, recs: [], cursor: null, kind: '', ts: 0, err: null };
export const HIST_ST = ['online', 'stale', 'gone', 'left', 'unreported'];
export const stText = (s) => (s ? t('hist.st.' + s) : '—');

// one change record (GET /api/history) in words
export function recText(r) {
  if (r.kinds && r.kinds[0] === 'event') return `${t('evc.k.' + r.kind)} · ${r.text || ''}`;
  if (r.new) return t('hist.r.new', { to: r.par_label || r.par || '—', st: stText(r.st) });
  const out = [];
  if ('par' in r) out.push(t('hist.r.parent', { from: r.prev_par_label || r.prev_par || '—', to: r.par_label || r.par || '—' }));
  if ('st' in r) out.push(t('hist.r.status', { from: stText(r.prev_st), to: stText(r.st) }));
  if ('hop' in r) out.push(t('hist.r.hop', { from: has(r.prev_hop) ? r.prev_hop : '—', to: has(r.hop) ? r.hop : '—' }));
  if ('rssi' in r) out.push(t('hist.r.rssi', { from: has(r.prev_rssi) ? r.prev_rssi : '—', to: has(r.rssi) ? r.rssi : '—' }));
  return out.join(' · ');
}
function recClass(r) {
  const k = r.kinds || [];
  if (k[0] === 'event') return r.severity === 'info' ? 'join' : 'reboot';
  if ('st' in r && (r.st === 'gone' || r.st === 'left')) return 'alert';
  if (k.includes('parent')) return 'roam';
  if ('st' in r && r.st === 'online') return 'join';
  return '';
}
const fmtDay = (ts) => fmtDateTime(ts).slice(5, 10);

// ---------------------------------------------------------------- node History tab
export async function renderHist(mac, force) {
  if (!mac) return;
  if (mac !== H.mac) { H.mac = mac; H.series = null; H.recs = []; H.cursor = null; force = true; }
  if (!force && Date.now() - H.ts < 15000) return;
  H.ts = Date.now();
  const to = Date.now() / 1000, from = to - H.days * 86400;
  try {
    const [s, p] = await Promise.all([
      api(`/api/history/series?mac=${encodeURIComponent(mac)}&from=${from}&to=${to}`),
      api(`/api/history?mac=${encodeURIComponent(mac)}&from=${from}&to=${to}&limit=100${H.kind ? '&kind=' + H.kind : ''}`),
    ]);
    if (H.mac !== mac) return;
    H.series = s; H.recs = p.records; H.cursor = p.next_cursor; H.err = null; H.store = p.store;
  } catch (e) { H.err = errText(e); }
  paint();
}

async function more() {
  if (!H.cursor || !H.mac) return;
  const to = Date.now() / 1000, from = to - H.days * 86400;
  try {
    const p = await api(`/api/history?mac=${encodeURIComponent(H.mac)}&from=${from}&to=${to}&limit=100&cursor=${encodeURIComponent(H.cursor)}${H.kind ? '&kind=' + H.kind : ''}`);
    H.recs = H.recs.concat(p.records); H.cursor = p.next_cursor;
  } catch (e) { H.err = errText(e); }
  paintList();
}

function paint() {
  if (H.err) { $('#hsChart').innerHTML = `<div class="bad small">${esc(H.err)}</div>`; $('#hsList').innerHTML = ''; return; }
  $('#hsChart').innerHTML = chartSvg(H.series);
  const st = H.store;
  $('#hsStore').textContent = st && !st.enabled ? t('hist.off') : st && st.suspended ? t('hist.suspended') : '';
  paintList();
}
function paintList() {
  $('#hsList').innerHTML = H.recs.map((r) => `<li class="${recClass(r)}"><span class="t" title="${esc(fmtDateTime(r.ts))}">${H.days > 1 ? esc(fmtDay(r.ts)) + ' ' : ''}${fmtTime(r.ts)}</span>${esc(recText(r))}</li>`).join('')
    || `<li class="muted">${esc(t('hist.none'))}</li>`;
  $('#hsMore').hidden = !H.cursor;
}

// status lane, parent marks and the RSSI band (min..max, avg) over the range
function chartSvg(s) {
  if (!s) return '';
  const W = 320, H2 = 150, L = 30, R = 6, top = 26, bot = 130;
  const t0 = s.from, t1 = s.to;
  const x = (ts) => L + (W - L - R) * ((ts - t0) / ((t1 - t0) || 1));
  const rows = s.rssi || [];
  const vals = rows.flatMap((r) => [r[1], r[3]]);
  const lo = vals.length ? Math.min(...vals) - 2 : -90, hi = vals.length ? Math.max(...vals) + 2 : -40;
  const y = (v) => bot - (bot - top) * ((v - lo) / ((hi - lo) || 1));
  const bw = Math.max(1.5, (W - L - R) * (s.bucket_s / ((t1 - t0) || 1)) * 0.8);
  // status lane: the first change's "from" (or the node's status now) before it
  const sts = (s.marks || []).filter((m) => m.kind === 'status' || (m.kind === 'parent' && m.new));
  const node = S.state && S.state.nodes[s.mac];
  let cur = sts.length ? (sts[0].new ? null : sts[0].from) : (node ? ({ disconnected: 'gone' }[node.status] || node.status) : null);
  let tc = t0, lane = '';
  const seg = (a, b, st) => { if (st && HIST_ST.includes(st) && b > a) lane += `<rect class="hs-st ${st}" x="${x(a).toFixed(1)}" y="14" width="${Math.max(1, x(b) - x(a)).toFixed(1)}" height="7"><title>${esc(stText(st))} ${esc(fmtDateTime(a))} – ${esc(fmtDateTime(b))}</title></rect>`; };
  for (const m of (s.marks || []).filter((k) => k.kind === 'status')) { seg(tc, m.ts, cur); cur = m.to; tc = m.ts; }
  seg(tc, t1, cur);
  const pm = (s.marks || []).filter((m) => m.kind === 'parent' && !m.new).map((m) => `<path class="hs-par" d="M${x(m.ts).toFixed(1)},11l-3.5,-7h7z"><title>${esc(fmtDateTime(m.ts))} · ${esc(t('hist.r.parent', { from: m.from_label || m.from || '—', to: m.to_label || m.to || '—' }))}</title></path>`).join('');
  const band = rows.map((r) => `<rect class="hs-band" x="${x(r[0]).toFixed(1)}" y="${y(r[3]).toFixed(1)}" width="${bw.toFixed(1)}" height="${Math.max(1, y(r[1]) - y(r[3])).toFixed(1)}"><title>${esc(fmtDateTime(r[0]))} · RSSI ${r[1]} / ${r[2]} / ${r[3]} dBm · n ${r[4]}</title></rect>`).join('');
  const avg = rows.map((r, i) => `${i ? 'L' : 'M'}${(x(r[0]) + bw / 2).toFixed(1)},${y(r[2]).toFixed(1)}`).join('');
  const ticks = [];
  const day = 86400, n = Math.round((t1 - t0) / day);
  if (n <= 1) for (let k = 0; k <= 4; k++) ticks.push(t0 + (t1 - t0) * k / 4);
  else for (let k = 0; k <= n; k += n > 7 ? 2 : 1) ticks.push(t0 + k * day);
  const xl = ticks.map((ts) => `<text x="${x(ts).toFixed(1)}" y="${H2 - 6}" text-anchor="middle">${esc(n <= 1 ? fmtTime(ts).slice(0, 5) : fmtDay(ts))}</text>`).join('');
  const yl = [hi - 2, Math.round((hi + lo) / 2), lo + 2].map((v) => `<text x="${L - 4}" y="${(y(v) + 3).toFixed(1)}" text-anchor="end">${Math.round(v)}</text>`).join('');
  return `<svg class="hs-chart" viewBox="0 0 ${W} ${H2}" role="img" aria-label="${esc(t('hist.trend'))}">
    <line class="hs-axis" x1="${L}" x2="${W - R}" y1="${bot}" y2="${bot}"></line>
    ${lane}${pm}${band}${rows.length > 1 ? `<path class="hs-avg" d="${avg}"></path>` : ''}${xl}${yl}
    ${rows.length ? '' : `<text x="${(W + L) / 2}" y="${(top + bot) / 2}" text-anchor="middle" class="hs-empty">${esc(t('hist.no_rssi'))}</text>`}
  </svg>
  <div class="dspark-leg small"><span class="k rssi">${esc(t('hist.leg_rssi'))}</span><span class="hs-k par">▼ ${esc(t('hist.leg_parent'))}</span><span class="spacer"></span><span id="hsStore" class="muted"></span></div>`;
}

// ---------------------------------------------------------------- the tree's changes per day
export function dailySvg(days, onPick, pickedDay) {
  if (!days || !days.length) return `<div class="muted small">${esc(t('hist.no_days'))}</div>`;
  const W = 640, Hh = 90, L = 28, R = 8, top = 8, bot = 66;
  const max = Math.max(1, ...days.map((d) => Math.max(d.parent, d.gone + d.left)));
  const bw = Math.min(48, (W - L - R) / days.length);      // one day: a bar, not the whole width
  const y = (v) => bot - (bot - top) * (v / max);
  const bars = days.map((d, i) => {
    const x0 = L + i * bw;
    const tip = t('hist.day_tip', { d: d.date, p: d.parent, s: d.status, g: d.gone, l: d.left, n: d.nodes, kb: Math.round(d.bytes / 1024) });
    return `<g class="hs-day${d.day === pickedDay ? ' on' : ''}" data-day="${d.day}" tabindex="0" role="button" aria-label="${esc(tip)}">
      <rect class="hit" x="${x0.toFixed(1)}" y="0" width="${bw.toFixed(1)}" height="${Hh}"></rect>
      <rect class="bar" x="${(x0 + bw * 0.18).toFixed(1)}" y="${y(d.parent).toFixed(1)}" width="${(bw * 0.4).toFixed(1)}" height="${(bot - y(d.parent)).toFixed(1)}"></rect>
      <rect class="bar2" x="${(x0 + bw * 0.6).toFixed(1)}" y="${y(d.gone + d.left).toFixed(1)}" width="${(bw * 0.22).toFixed(1)}" height="${(bot - y(d.gone + d.left)).toFixed(1)}"></rect>
      <text x="${(x0 + bw / 2).toFixed(1)}" y="${Hh - 10}" text-anchor="middle">${esc(d.date.slice(5))}</text>
      <title>${esc(tip)}</title></g>`;
  }).join('');
  return `<svg class="hs-daily" viewBox="0 0 ${W} ${Hh}" role="group" aria-label="${esc(t('hist.daily'))}">
    <line class="hs-axis" x1="${L}" x2="${W - R}" y1="${bot}" y2="${bot}"></line>
    <text x="${L - 4}" y="${top + 6}" text-anchor="end">${max}</text><text x="${L - 4}" y="${bot}" text-anchor="end">0</text>${bars}</svg>
    <div class="dspark-leg small"><span class="hs-k bar">${esc(t('hist.leg_topo'))}</span><span class="hs-k bar2">${esc(t('hist.leg_drops'))}</span></div>`;
}
export function wireDaily(root, onPick) {
  $$('.hs-day', root).forEach((g) => {
    g.onclick = () => onPick(g.dataset.day);
    g.onkeydown = (e) => { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); onPick(g.dataset.day); } };
  });
}

export function initHistory() {
  $$('#hsDays button').forEach((b) => {
    b.onclick = () => {
      H.days = +b.dataset.days;
      $$('#hsDays button').forEach((x) => { x.classList.toggle('on', x === b); x.setAttribute('aria-pressed', x === b); });
      if (H.mac) renderHist(H.mac, true);
    };
  });
  $('#hsKind').onchange = (e) => { H.kind = e.target.value; if (H.mac) renderHist(H.mac, true); };
  $('#hsMore').onclick = more;
  on('lang', () => { if (H.series) paint(); });
  on('tz', () => { if (H.series) paint(); });
}
