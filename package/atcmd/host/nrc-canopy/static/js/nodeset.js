/* A node's tree settings in the node panel ("설정"): the values its last CTRL CFG answer gave (sample_wsio_tree's op
   0x1b, EVENT CFG; GET /api/node?mac= cfg {key: {v, res, ts, sub}}, cfg_ts) - beacon-loss detection, the BSS max
   idle, the beacon intervals, Smart Connection's thresholds, the uplink's dead rule, keep-alive, tree-lost, fast
   connect - each with when it was read. Selecting a node shows what is kept, never asks; "Read now" asks the node
   (POST /api/node/<mac>/cfg: every key and status value, ACKed, no jitter) and the answer lands in the node's record.
   A value the node saved for its next start (res "next") says so; a status the node has not (a leaf's own relay
   beacon interval: res "na") says "n/a". Every other value the node answered sits under "all values". Writing them
   is Settings > Nodes > Node values (nodecfg.js). */
import { $, $$, S, api, esc, has, fmtAge, sleep } from './core.js';
import { t, tOr, getLang, errText } from './i18n.js';

const READ_WAIT_S = 8;               // the answer (EVENT CFG) at the latest after this: a node answers at once
const pend = {};                     // mac -> {ts, before, note, done}
let DOC = null;                      // GET /api/settings/keys: the key table (units, ranges, descriptions)

// the block's rows: [label key, value keys (the first one the node answered is shown)]. A start key's saved value
// (beacon loss, the relay's BSS max idle / beacon interval) and what this start runs (the status ids) side by side
export const NODE_SET_ROWS = [
  ['bl', ['beacon_loss_min_ms']], ['bmt', ['st.bmt']], ['bcn_gap', ['st.bcn_max_ms']],
  ['bss_idle', ['st.bss_max_idle']], ['bss_idle_cfg', ['bss_max_idle_relay_s']],
  ['bi_parent', ['st.parent_bi']],
  ['bi_own', ['st.relay_bi']], ['bi_own_cfg', ['relay_beacon_interval_tu']],
  ['sig_min', ['sig_min']], ['sig_margin', ['sig_margin']], ['sig_dead', ['sig_dead']],
  ['parent_select', ['parent_select']], ['acked_dead_n', ['acked_dead_n']],
  ['keep_alive', ['keep_alive_max_s']], ['tree_lost', ['tree_lost_s']], ['fast_connect', ['st.fast_connect']],
  // the uplink's view now (0x87 the BSS max idle its parent gave, 0x88 since the parent's last beacon) and the node's
  // own saved settings for its next boot (0x89 fast connect, 0x8a its relay's children at most; -1 none saved)
  ['parent_idle', ['st.parent_idle']], ['parent_bcn', ['st.parent_bcn_ms']],
  ['fc_saved', ['st.nv_fast_connect']], ['maxsta_saved', ['st.nv_max_num_sta']],
];

export async function cfgDoc() {
  if (DOC) return DOC;
  try { DOC = await api('/api/settings/keys'); } catch (e) { DOC = null; }
  return DOC;
}
// a key's entry by its name ("sig_min", "st.bmt": the status ids as "st.<name>")
export function cfgMeta(k) {
  if (!DOC) return null;
  if (k.startsWith('st.')) { const s = (DOC.status_ids || []).find((x) => 'st.' + x.name === k); return s ? Object.assign({ key: k, status: true }, s) : null; }
  return (DOC.node_keys || []).concat(DOC.keys || []).find((m) => m.key === k) || null;
}
export const cfgDesc = (m) => (!m ? '' : (getLang() === 'ko' ? m.desc_ko : m.desc_en) || m.desc_en || m.desc_ko || '');

// a value as the operator reads it: bool on / off, 0 = off where the key says so, the unit
export function cfgValText(k, v) {
  const m = cfgMeta(k) || {};
  if (!has(v)) return '—';
  if (m.nv && v === -1) return t('ncfg.nv_none');
  if (m.type === 'bool' || k === 'st.fast_connect' || k === 'st.nv_fast_connect') return t(v ? 'ncfg.on' : 'ncfg.off');
  if (k === 'st.parent_idle') return t('ncfg.parent_idle_v', { v, s: Math.round(v * 1.024) });
  if (v === 0 && (k === 'beacon_loss_min_ms' || k === 'acked_dead_n' || k === 'st.bmt' || k === 'tree_lost_s')) return t('ncfg.zero_off');
  if (k === 'parent_select') return tOr('ncfg.ps.' + v, String(v));
  return m.unit ? `${v} ${m.unit}` : String(v);
}
// a result word beside a value: "next" (saved, after the next start), "na", a refusal
export function cfgResText(res) {
  return res === 'live' || !res ? '' : t('ncfg.res.' + res);
}

export function renderNodeSettings(n, det) {
  const el = $('#dCfg');
  if (!el) return;
  if (!n || n.placeholder) { el.innerHTML = ''; el.dataset.mac = ''; return; }
  el.dataset.mac = n.mac;
  if (!DOC) { cfgDoc().then(() => { if (DOC) renderNodeSettings(n, det); }); }
  const cfg = (det && det.cfg) || {}, now = S.state ? S.state.now : Date.now() / 1000, p = pend[n.mac];
  if (p && ((det && has(det.cfg_ts) && det.cfg_ts !== p.before) || (p.done && Date.now() - p.ts > 60000))) delete pend[n.mac];
  const ago = (ts) => (has(ts) ? t('common.ago', { t: fmtAge(Math.max(0, now - ts)) }) : '');
  let head = `<div class="muted">${esc(det && has(det.cfg_ts) ? t('ncfg.as_of', { age: ago(det.cfg_ts) }) : t('ncfg.none_yet'))}</div>`;
  if (pend[n.mac]) head += `<div class="muted" aria-live="polite">${esc(pend[n.mac].note)}</div>`;
  const shown = new Set();
  const row = (label, k, tip) => {
    const e = cfg[k];
    shown.add(k);
    const res = e ? cfgResText(e.res) : '';
    const val = !e ? `<span class="muted">${esc(t('ncfg.not_read'))}</span>`
      : e.res === 'na' ? `<span class="muted">${esc(t('ncfg.res.na'))}</span>`
        : esc(cfgValText(k, e.v)) + (res ? ` <span class="pill-mini${e.res === 'next' ? ' warn' : ''}" title="${esc(t('ncfg.res_tip.' + e.res))}">${esc(res)}</span>` : '');
    return `<tr><td title="${esc(tip || '')}">${esc(label)}</td><td>${val}${e ? `<div class="muted small">${esc(ago(e.ts))}</div>` : ''}</td></tr>`;
  };
  const rows = NODE_SET_ROWS.map(([lk, keys]) => {
    const k = keys.find((x) => cfg[x]) || keys[0];
    keys.forEach((x) => shown.add(x));
    return row(t('ncfg.row.' + lk), k, cfgDesc(cfgMeta(k)));
  }).join('');
  const rest = Object.keys(cfg).filter((k) => !shown.has(k)).sort();
  const more = rest.length ? `<details class="small"><summary>${esc(t('ncfg.all_values', { n: rest.length }))}</summary><table class="kv">`
    + rest.map((k) => row(k, k, cfgDesc(cfgMeta(k)))).join('') + '</table></details>' : '';
  el.innerHTML = head + `<table class="kv">${rows}</table>` + more
    + `<div class="actions"><button type="button" id="dCfgRead" class="btn sm" data-need="operator" title="${esc(t('ncfg.read_tip'))}"`
    + `${pend[n.mac] && !pend[n.mac].done ? ' aria-busy="true" disabled' : ''}>${esc(t('ncfg.read'))}</button></div>`
    + diagHtml(n, det);
  $('#dCfgRead').onclick = () => readNow(n, det);
  $$('[data-nstat]', el).forEach((b) => { b.onclick = () => readDiag(n, det, b.dataset.nstat); });
}

/* The test build's field diagnostics (sample_wsio_tree WSIO_TEST_CMDS; POST /api/node/<mac>/stat): only when asked -
   STAT: the uplink's losses (count, the last one's 802.11 reason and when), its quiet spells, the least free heap;
   SCINFO: the parent selection's score of the parent and the candidates. A node of another build does not answer. */
const dpend = {};                    // mac|kind -> {ts, before, note, done}
function diagHtml(n, det) {
  const ns = (det && det.nstat) || {}, now = S.state ? S.state.now : Date.now() / 1000;
  const ago = (ts) => (has(ts) ? t('common.ago', { t: fmtAge(Math.max(0, now - ts)) }) : '');
  const kb = (b) => (has(b) ? Math.round(b / 1024) + ' KiB' : '—');
  const tr = (l, v) => `<tr><td>${esc(l)}</td><td>${esc(String(v))}</td></tr>`;
  let html = `<h4 class="eyebrow">${esc(t('nstat.title'))}</h4><p class="small muted">${esc(t('nstat.sub'))}</p>`;
  const st = ns.stat;
  if (st) {
    html += `<div class="muted small">${esc(t('nstat.stat_as_of', { age: ago(st.ts) }))}</div><table class="kv">`
      + tr(t('nstat.loss'), st.loss) + tr(t('nstat.silent'), st.silent)
      + tr(t('nstat.last_reason'), has(st.last_loss_s) ? t('nstat.last_reason_v', { r: st.last_reason, up: fmtAge(st.last_loss_s) }) : t('nstat.none'))
      + tr(t('nstat.heap'), `${kb(st.heap_free_b)} · ${(has(st.heap_min_b) ? t('field.heap_min', { v: Math.round(st.heap_min_b / 1024) }) : '—')}`)
      + tr(t('nstat.roam_rc'), `${st.roam} / ${st.rc}`) + '</table>';
  }
  const sc = ns.scinfo;
  if (sc) {
    const score = (v) => (has(v) ? String(v) : '—');
    html += `<div class="muted small">${esc(t('nstat.sc_as_of', { age: ago(sc.ts) }))}</div><table class="kv">`
      + tr(t('nstat.parent'), `${sc.parent || '—'} · ${t('nstat.score')} ${score(sc.score)} · pq ${score(sc.parent_pq)}`)
      + tr(t('nstat.own_pq'), score(sc.own_pq))
      + tr(t('nstat.limits'), `sig_min ${sc.sig_min} · margin ${sc.sig_margin} · hyst ${sc.hyst} · hop cost ${sc.hop_cost}`)
      + tr(t('nstat.flags'), (sc.flags || []).join(', ') || '—')
      + (sc.cand || []).map((c) => tr(t('nstat.cand'), `${c.bssid} · ${c.rssi} dBm · hop ${c.hop} · ${t('nstat.score')} ${score(c.score)}`)).join('')
      + '</table>';
  }
  const btn = (kind) => {
    const p = dpend[n.mac + '|' + kind];
    return `<button type="button" class="btn sm" data-nstat="${kind}" data-need="operator" title="${esc(t('nstat.read_tip.' + kind))}"${p && !p.done ? ' aria-busy="true" disabled' : ''}>${esc(t('nstat.read.' + kind))}</button>`;
  };
  const notes = ['stat', 'scinfo'].map((k) => dpend[n.mac + '|' + k]).filter(Boolean).map((p) => `<div class="muted small" aria-live="polite">${esc(p.note)}</div>`).join('');
  return html + notes + `<div class="actions">${btn('stat')}${btn('scinfo')}</div>`;
}

async function readDiag(n, det, kind) {
  const mac = n.mac, key = mac + '|' + kind;
  const again = (d) => { const el = $('#dCfg'); if (el && el.dataset.mac === mac) renderNodeSettings(n, d); };
  const before = det && det.nstat && det.nstat[kind] ? det.nstat[kind].ts : null;
  const p = dpend[key] = { ts: Date.now(), note: t('ncfg.asking'), done: false };
  again(det);
  let r;
  try { r = await api('/api/node/' + encodeURIComponent(mac) + '/stat', { kind }); } catch (e) { r = { ok: false, error: errText(e) }; }
  if (dpend[key] !== p) return;
  if (!r.ok) { p.note = t('ncfg.failed', { e: r.error || r.reason || '?' }); p.done = true; again(det); return; }
  p.note = t('ncfg.sent');
  again(det);
  for (let i = 0; i < READ_WAIT_S * 2 && dpend[key] === p; i++) {
    await sleep(500);
    let d = null;
    try { d = await api('/api/node?mac=' + encodeURIComponent(mac)); } catch (e) { d = null; }
    const got = d && d.nstat && d.nstat[kind];
    if (got && got.ts !== before) { delete dpend[key]; again(d); return; }
  }
  if (dpend[key] === p) { p.note = t('nstat.no_answer'); p.done = true; again(det); }
}

async function readNow(n, det) {
  const mac = n.mac;
  // the panel may show another node by now: only its own block is drawn again
  const again = (d) => { const el = $('#dCfg'); if (el && el.dataset.mac === mac) renderNodeSettings(n, d); };
  const p = pend[mac] = { ts: Date.now(), before: det ? det.cfg_ts : null, note: t('ncfg.asking'), done: false };
  again(det);
  let r;
  try { r = await api('/api/node/' + encodeURIComponent(mac) + '/cfg', {}); } catch (e) { r = { ok: false, error: errText(e) }; }
  if (pend[mac] !== p) return;
  if (!r.ok) { p.note = t('ncfg.failed', { e: r.error || r.reason || '?' }); p.done = true; again(det); return; }
  p.note = t('ncfg.sent');
  again(det);
  for (let i = 0; i < READ_WAIT_S * 2 && pend[mac] === p; i++) {
    await sleep(500);
    let d = null;
    try { d = await api('/api/node?mac=' + encodeURIComponent(mac)); } catch (e) { d = null; }
    if (d && has(d.cfg_ts) && d.cfg_ts !== p.before) { delete pend[mac]; again(d); return; }
  }
  if (pend[mac] === p) { p.note = t('ncfg.no_answer'); p.done = true; again(det); }
}
