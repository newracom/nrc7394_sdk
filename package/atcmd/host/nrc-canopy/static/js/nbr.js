// A node's neighbors in the node panel ("주변 부모 후보"): the strongest parents it heard in Smart Connection's last
// listen, as Canopy keeps them (GET /api/state nodes[mac].neighbors / neighbors_ts: the node poll's SDK info, a
// periodic LINKSTAT). Selecting a node shows the list kept, never asks; the refresh button asks the node now
// (POST /api/node/<mac>/neighbors) and the answer lands in the state.
import { $, S, api, esc, has, band, fmtAge, sleep } from './core.js';
import { t, errText } from './i18n.js';
import { refreshNow } from './map.js';

const NBR_WAIT_S = 8;              // the refresh's answer (an EVENT NBR) at the latest after this
const pend = {};                   // mac -> {ts: when asked, before: neighbors_ts then, note: what the panel says}

// the table's own look over .kv (a 2-column key / value table): kept here, the module self-contained
const CSS = '.kv.nbr td:first-child{color:inherit;width:auto}.kv.nbr td:last-child{font-family:inherit}'
  + '.kv.nbr th{text-align:left;font-weight:500;color:var(--text-3);padding:3px 4px;border-bottom:1px solid var(--border)}'
  + '.kv.nbr tr.selected td{background:var(--sel,rgba(127,127,127,.12))}';
function addCss() {
  if (document.getElementById('nbrCss')) return;
  const s = document.createElement('style');
  s.id = 'nbrCss'; s.textContent = CSS;
  document.head.appendChild(s);
}

// the node whose SoftAP a candidate's BSSID is (the server's match: its macs.ap, the root's SoftAP, the relay address
// rule), and how many children it has now: its own count, else the ones seen under it (the root: its hop-1 nodes)
const ownerOf = (e) => (e.node && S.state && S.state.nodes[e.node]) || null;
const kidsOf = (o) => (!o ? null : has(o.kids) ? o.kids : has(o.ch_seen) ? o.ch_seen : null);

export function renderNeighbors(n) {
  const el = $('#dNbr');
  if (!el) return;
  if (!n || n.placeholder) { el.innerHTML = ''; return; }
  addCss();
  const list = n.neighbors, now = S.state.now, p = pend[n.mac];
  if (p && ((has(n.neighbors_ts) && n.neighbors_ts !== p.before) || (p.done && Date.now() - p.ts > 60000))) delete pend[n.mac];
  const age = has(n.neighbors_ts) ? t('common.ago', { t: fmtAge(now - n.neighbors_ts) }) : '';
  const v = n.neighbors_via;
  const via = !v ? '' : v === 'sdk' ? t('nbr.via_sdk') : v === 'app' ? t('nbr.via_app') : t('nbr.via_report');
  let head = `<div class="muted">${esc(age ? t('nbr.as_of', { age }) + (via ? ' · ' + via : '') : t('nbr.none_yet'))}</div>`;
  if (pend[n.mac]) head += `<div class="muted" aria-live="polite">${esc(pend[n.mac].note)}</div>`;
  const rows = (list || []).map((e) => {
    const o = ownerOf(e), kids = kidsOf(o), cur = e.bssid === n.bssid;
    return `<tr${cur ? ' class="selected"' : ''}><td>${o ? esc(o.label) : `<span class="muted" title="${esc(t('nbr.unknown_tip'))}">${esc(t('nbr.unknown'))}</span>`}${cur ? ' <span class="pill-mini">' + esc(t('nbr.parent')) + '</span>' : ''}`
      + `<div class="mono muted">${esc(e.bssid)}</div></td>`
      + `<td class="num rssi ${band(e.rssi)}">${has(e.rssi) ? e.rssi : '—'}</td><td class="num">${has(e.hop) ? e.hop : '—'}</td>`
      + `<td class="num">${has(kids) ? kids : '—'}</td><td class="num">${has(e.score) ? e.score : '—'}</td><td class="num">${esc(age ? fmtAge(now - n.neighbors_ts) : '—')}</td></tr>`;
  }).join('');
  const table = list && list.length
    ? `<table class="kv nbr"><thead><tr><th>${esc(t('nbr.col_node'))}</th><th>RSSI</th><th>${esc(t('nbr.col_hop'))}</th>`
      + `<th title="${esc(t('nbr.col_kids_tip'))}">${esc(t('nbr.col_kids'))}</th><th>${esc(t('nbr.col_score'))}</th><th>${esc(t('nbr.col_age'))}</th></tr></thead><tbody>${rows}</tbody></table>`
    : (list ? `<div class="muted">${esc(t('nbr.empty'))}</div>` : '');
  el.innerHTML = head + table
    + `<div class="actions"><button type="button" id="dNbrRefresh" class="btn sm" title="${esc(t('nbr.refresh_tip'))}"`
    + `${pend[n.mac] && !pend[n.mac].done ? ' aria-busy="true" disabled' : ''}>${esc(t('nbr.refresh'))}</button></div>`;
  $('#dNbrRefresh').onclick = () => refreshNeighbors(n.mac);
}

async function refreshNeighbors(mac) {
  const n = S.state && S.state.nodes[mac];
  const p = pend[mac] = { ts: Date.now(), before: n ? n.neighbors_ts : null, note: t('nbr.asking'), done: false };
  renderNeighbors(n);
  let r;
  try { r = await api('/api/node/' + encodeURIComponent(mac) + '/neighbors', {}); } catch (e) { r = { ok: false, error: errText(e) }; }
  if (pend[mac] !== p) return;
  if (!r.ok) { p.note = t('nbr.failed', { e: r.error || r.reason || '?' }); p.done = true; refreshNow(); return; }
  if (r.via === 'info') { refreshNow(); return; }
  // CTRL NBR went: its EVENT NBR comes back on its own; an older node never answers
  p.note = t('nbr.sent_app');
  refreshNow();
  for (let i = 0; i < NBR_WAIT_S * 2 && pend[mac] === p; i++) {
    await sleep(500);
    refreshNow();
  }
  if (pend[mac] === p) { p.note = t('nbr.no_answer'); p.done = true; refreshNow(); }
}
