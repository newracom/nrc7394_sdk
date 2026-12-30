/* Settings > Nodes > Node values: the values a node keeps in its own NVS - its MCS (the SDK node control op 3, an ATCMD
   root's), its report mode / period (sample_wsio_tree's CTRL RCFG) and its tree settings (sample_wsio_tree's CTRL CFG,
   op 0x1b: connection keeping, roaming) - set on the nodes picked. "Apply to the nodes" runs the same send as
   Control > Send did (POST /api/send: one node at a time, its answer awaited, the result per node), here because they
   are settings that stay, not one-off actions. The nodes' firmware keys listed under this card (settings.js, read
   only) are build defaults: what a node runs is set here.

   Tree settings ("cfg"): write (SET) the values typed - an empty field is left as the node has it - or read (GET)
   every value back. Grouped in plain words (connection keeping, roaming), the whole writable list under "Advanced".
   The server checks every value against the key table's range and refuses the keys a node does not take remotely
   before anything goes. To every node: one node at a time (each answers, a result per key: applied now / after the
   next start / refused) or one broadcast per 6 values (no node answers: "in the broadcast" - read them back after,
   unicast, with "Read back"). A read to every node is always one node at a time (no broadcast read: ~200 answers in
   the node's 20 s jitter would crowd the root). Two warnings stay next to their fields: beacon_loss_min_ms 0 turns
   beacon-loss detection off (from the node's next start), acked_dead_n 0 the acked uplink's dead rule (at once:
   a live key) - with both off a node stays on a dead parent until the parent's BSS max idle drops it or it reboots. */
import { on, api, esc, has, toast } from './core.js';
import { t, tOr, errText } from './i18n.js';
import { ask } from './dialog.js';
import { targetPicker } from './targets.js';
import { mcsOptions, mcsChoiceText } from './mcs.js';
import { nodeLabel } from './map.js';
import { rowDetail, ST_CLS } from './send.js';
import { cfgDoc, cfgDesc } from './nodeset.js';

export const NODE_CFG_ACTIONS = ['mcs', 'report', 'cfg'];
const POLL_MS = 800;
const N = { root: null, picker: null, job: null, timer: null, actions: [], keys: [] };
const q = (s) => N.root.querySelector(s);
// the tree settings in plain-language groups; every other key a node takes remotely: "Advanced"
const CFG_GROUPS = [
  ['keep', ['beacon_loss_min_ms', 'acked_dead_n', 'tree_lost_s', 'keep_alive_max_s']],
  ['roam', ['sig_min', 'sig_margin', 'sig_dead', 'parent_select']],
  ['nv', ['st.nv_fast_connect', 'st.nv_max_num_sta']],
];
const OFF_WARN = ['beacon_loss_min_ms', 'acked_dead_n'];

// to every node in one tree-wide broadcast (AT+WSIOBC, no node answers - its reports / a read-back tell): offered when
// the server says so (GET /api/send actions[].broadcast), All picked, a report other than a query, a settings write
function bcAllowed() {
  const a = q('#ncAction').value;
  const info = N.actions.find((x) => x.name === a) || {};
  const okA = a === 'report' ? q('#ncRptMode').value !== 'query' : a === 'cfg' ? q('#ncCfgOp').value === 'set' : false;
  return !!info.broadcast && N.picker.spec().kind === 'all' && okA;
}
// the values typed (an empty field: not changed) -> {key: value}
function cfgValues() {
  const out = {};
  N.root.querySelectorAll('[data-ck]').forEach((el) => { const v = el.value.trim(); if (v !== '') out[el.dataset.ck] = el.tagName === 'SELECT' ? +v : v; });
  return out;
}
function body(dry) {
  const a = q('#ncAction').value;
  const bc = (a === 'report' || a === 'cfg') && q('#ncBc').checked && bcAllowed();
  const b = { action: a, mode: bc ? 'broadcast' : 'unicast', targets: N.picker.spec(), dry_run: !!dry };
  if (a === 'mcs') { b.mcs = q('#ncMcs').value; b.gap_s = +q('#ncGap').value; }
  if (a === 'report') {
    b.report_mode = q('#ncRptMode').value;
    const pv = q('#ncRptPeriod').value.trim();
    if (pv !== '' && b.report_mode !== 'query') b.report_period_s = +pv;
  }
  if (a === 'cfg') {
    b.cfg_op = q('#ncCfgOp').value;
    if (b.cfg_op === 'set') b.values = cfgValues();
  }
  return b;
}
// the warnings next to beacon_loss_min_ms / acked_dead_n set to 0, and the one for both
function cfgWarn() {
  const v = cfgValues();
  OFF_WARN.forEach((k) => { const w = N.root.querySelector(`[data-cw="${k}"]`); if (w) w.hidden = String(v[k]) !== '0'; });
  const both = q('#ncCfgBoth');
  if (both) both.hidden = !(String(v.beacon_loss_min_ms) === '0' && String(v.acked_dead_n) === '0');
}
function form() {
  const a = q('#ncAction').value;
  q('#ncMcsWrap').hidden = a !== 'mcs';
  q('#ncRptWrap').hidden = a !== 'report';
  q('#ncCfgWrap').hidden = a !== 'cfg';
  q('#ncCfgOpWrap').hidden = a !== 'cfg';
  q('#ncRptPeriod').disabled = q('#ncRptMode').value === 'query';
  const set = q('#ncCfgOp').value === 'set';
  q('#ncCfgKeys').hidden = !set;
  const info = N.actions.find((x) => x.name === a) || {};
  q('#ncBcWrap').hidden = a !== 'report' && a !== 'cfg';
  q('#ncBc').disabled = !bcAllowed();
  if (q('#ncBc').disabled) q('#ncBc').checked = false;
  const help = a === 'cfg' ? t(set ? 'nc.cfg_bc_help' : 'nc.cfg_get_no_bc') : t('nc.broadcast_help');
  q('#ncBcWrap').title = info.broadcast ? help : (info.broadcast_not || t('send.no_broadcast'));
  const ok = info.unicast === true;
  q('#ncApply').disabled = q('#ncPreview').disabled = !ok || !!(N.job && N.job.running);
  q('#ncNa').hidden = ok;
  q('#ncNa').textContent = ok ? '' : (info.reason || t('caps.unsupported'));
  q('#ncNote').textContent = t(a === 'mcs' ? 'send.mcs_nvs_note' : a === 'cfg' ? (set ? 'nc.cfg_note_set' : 'nc.cfg_note_get') : 'nc.rpt_note');
  q('#ncApply').textContent = t(a === 'cfg' && !set ? 'nc.cfg_read' : 'nc.apply');
  cfgWarn();
}
// one key's field: its plain name, the input (range / on-off), the unit, when it applies; the description as tip
function keyField(m) {
  const lbl = m.nv ? tOr('ncfg.nvk.' + m.key.slice(3), m.key) : tOr('cfgkey.' + m.key, m.key);
  const r = m.range || [];
  const input = m.type === 'bool'
    ? `<select class="ctl sm" data-ck="${m.key}"><option value="">${esc(t('nc.cfg_keep'))}</option><option value="1">${esc(t('ncfg.on'))}</option><option value="0">${esc(t('ncfg.off'))}</option></select>`
    : `<input type="number" class="ctl sm num" data-ck="${m.key}" placeholder="${esc(t('nc.cfg_keep'))}"${has(r[0]) ? ` min="${r[0]}"` : ''}${has(r[1]) ? ` max="${r[1]}"` : ''}>`;
  const when = m.live ? t('nc.cfg_now') : m.nv ? t('nc.cfg_next_boot') : t('nc.cfg_next');
  const rng = has(r[0]) && has(r[1]) ? `${r[0]}..${r[1]}` : '';
  const warn = OFF_WARN.includes(m.key) ? `<div class="small warn" data-cw="${m.key}" hidden>${esc(t('nc.cfg_warn.' + m.key))}</div>` : '';
  return `<label class="field sm nc-key" title="${esc(cfgDesc(m))}"><span>${esc(lbl)} <span class="muted mono">${esc(m.key)}</span></span>${input}`
    + `<span class="unit">${esc(m.unit || '')}</span><span class="pill-mini${m.live ? '' : ' warn'}">${esc(when)}</span>`
    + `<span class="muted small">${esc(rng)}</span></label>${warn}`;
}
async function loadKeys() {
  const doc = await cfgDoc();
  if (!N.root || !N.root.isConnected) return;
  // a node's keys the CTRL CFG writes: an id, a node's scope (node / both), not one a node refuses remotely
  N.keys = doc ? (doc.node_keys || []).concat(doc.keys || []).filter((m) => has(m.id) && (m.scope === 'node' || m.scope === 'both') && !m.remote_ro) : [];
  // the node's own saved settings outside the key table (status ids with "nv": 0x89 fast connect, 0x8a its relay's
  // children at most): written too, for the node's next boot; -1 erases the saved one (the build's again)
  if (doc) {
    N.keys = N.keys.concat((doc.status_ids || []).filter((s) => s.nv && !s.remote_ro).map((s) => ({
      key: 'st.' + s.name, id: s.id, type: 'i32', range: [-1, (s.range || [0, 255])[1]], scope: 'node', live: false,
      unit: s.unit, desc_en: s.desc_en, desc_ko: s.desc_ko, nv: true })));
  }
  const by = (k) => N.keys.find((m) => m.key === k);
  const grouped = new Set(CFG_GROUPS.flatMap(([, ks]) => ks));
  const adv = N.keys.filter((m) => !grouped.has(m.key)).sort((a, b) => a.key.localeCompare(b.key));
  q('#ncCfgKeys').innerHTML = CFG_GROUPS.map(([g, ks]) => `<fieldset class="nc-grp"><legend>${esc(t('nc.cfg_grp.' + g))}</legend>`
    + `<p class="small muted">${esc(t('nc.cfg_grp_help.' + g))}</p>${ks.map(by).filter(Boolean).map(keyField).join('')}</fieldset>`).join('')
    + `<p id="ncCfgBoth" class="small warn" hidden>${esc(t('nc.cfg_warn_both'))}</p>`
    + `<details class="nc-adv"><summary>${esc(t('nc.cfg_adv', { n: adv.length }))}</summary>${adv.map(keyField).join('')}</details>`
    + (N.keys.length ? '' : `<p class="small warn">${esc(t('nc.cfg_no_keys'))}</p>`);
  N.root.querySelectorAll('[data-ck]').forEach((el) => { el.oninput = el.onchange = () => { q('#ncPlan').hidden = true; cfgWarn(); }; });
  form();
}
async function preview() {
  let p;
  try { p = await api('/api/send', body(true)); } catch (e) { toast(errText(e), 6000); return null; }
  q('#ncPlan').hidden = false;
  const head = p.cfg && p.mode === 'broadcast' ? t('nc.cfg_plan_bc', { n: p.commands.length }) + '\n'
    : p.cfg ? t('nc.cfg_plan_uni', { f: p.cfg.frames, n: p.targets.count }) + '\n' : '';
  q('#ncPlan').textContent = head + p.commands.slice(0, 40).join('\n') + (p.commands.length > 40 ? `\n… +${p.commands.length - 40}` : '');
  return p;
}
function what(p) {
  if (p.action === 'mcs') return mcsChoiceText(p.mcs);
  if (p.action === 'cfg') {
    if (p.cfg.op === 'get') return t('nc.cfg_what_get');
    return Object.entries(p.cfg.values || {}).map(([k, v]) => `${k}=${v}`).join(', ');
  }
  return t('send.rpt_mode.' + ((p.report || {}).mode || 'query'));
}
async function apply() {
  if (q('#ncAction').value === 'cfg' && q('#ncCfgOp').value === 'set' && !Object.keys(cfgValues()).length) { toast(t('nc.cfg_nothing'), 4000); return; }
  const p = await preview();
  if (!p) return;
  const cfgGet = p.action === 'cfg' && p.cfg.op === 'get';
  const v = await ask({
    title: t('nc.confirm', { what: what(p), n: p.targets.count }),
    html: `${has(p.eta_max_s) ? `<p class="small">${esc(t('nc.eta', { m: Math.max(1, Math.ceil(p.eta_max_s / 60)) }))}</p>` : ''}
      ${p.action === 'cfg' && p.mode === 'broadcast' ? `<p class="small">${esc(t('nc.cfg_bc_confirm'))}</p>` : ''}
      ${p.action === 'cfg' && !cfgGet && !q('#ncCfgBoth').hidden ? `<p class="small warn">${esc(t('nc.cfg_warn_both'))}</p>` : ''}
      <pre class="cmdlist">${esc(p.commands.slice(0, 20).join('\n'))}${p.commands.length > 20 ? '\n… +' + (p.commands.length - 20) : ''}</pre>`,
    buttons: [{ label: t('common.cancel'), value: null, autofocus: true }, { label: t(cfgGet ? 'nc.cfg_read' : 'nc.apply'), value: 'ok', kind: 'primary' }],
  });
  if (v !== 'ok') return;
  try { await api('/api/send', body(false)); } catch (e) { toast(errText(e), 6000); return; }
  track();
}
// after a broadcast write: the same keys read back from the same nodes, one at a time (each answers)
async function verify() {
  const j = N.job;
  if (!j || !j.cfg) return;
  try {
    await api('/api/send', { action: 'cfg', cfg_op: 'get', keys: j.cfg.keys, targets: N.picker.spec(), mode: 'unicast' });
  } catch (e) { toast(errText(e), 6000); return; }
  track();
}
function jobWhat(j) {
  if (j.action === 'mcs' && has(j.mcs)) return mcsChoiceText(j.mcs);
  if (j.action === 'cfg' && j.cfg) {
    const n = (j.cfg.keys || []).length;
    return t(j.cfg.op === 'get' ? 'nc.cfg_job_get' : 'nc.cfg_job_set', { n: n || t('nc.cfg_all') });
  }
  return t('nc.a.' + j.action);
}
function renderJob() {
  if (!N.root || !N.root.isConnected) return;
  const j = N.job, mine = j && NODE_CFG_ACTIONS.includes(j.action);
  q('#ncStop').hidden = !(mine && j.running);
  q('#ncVerify').hidden = !(mine && !j.running && j.action === 'cfg' && j.mode === 'broadcast' && j.cfg && j.cfg.op === 'set');
  form();
  if (!mine) { q('#ncState').textContent = ''; q('#ncRows tbody').innerHTML = ''; return; }
  const c = j.counts || {};
  q('#ncState').className = 'st ' + (j.running ? 'active' : j.state === 'done' ? 'good' : 'idle');
  q('#ncState').textContent = `#${j.id} ${jobWhat(j)} ·${t('chain.state.' + j.state)} · `
    + Object.keys(c).sort().map((k) => `${t('send.st.' + k)} ${c[k]}`).join(' · ');
  const rows = (j.rows || []).slice().sort((a, b) => (a.status === 'ok') - (b.status === 'ok') || (b.hop ?? -1) - (a.hop ?? -1));
  q('#ncRows tbody').innerHTML = rows.slice(0, 300).map((r) => `<tr><td class="mono">${r.mac}</td><td>${esc(nodeLabel(r.mac))}</td><td class="num">${r.hop ?? '—'}</td>
    <td><span class="st ${ST_CLS[r.status] || 'idle'}">${esc(t('send.st.' + r.status))}</span></td><td class="mono small">${esc(rowDetail(r))}</td></tr>`).join('');
}
async function track() {
  clearTimeout(N.timer);
  try { N.job = (await api('/api/send')).job; } catch (e) { return; }
  renderJob();
  if (N.job && N.job.running && N.root && N.root.isConnected) N.timer = setTimeout(track, POLL_MS);
}
async function loadActions() {
  try { N.actions = (await api('/api/send')).actions || []; } catch (e) { N.actions = []; }
  form();
}

export function renderNodeCfgPane(root) {
  N.root = root;
  root.innerHTML = `
    <section class="card bk-card">
      <p class="small muted">${esc(t('nc.sub'))}</p>
      <div class="fota-row">
        <label class="field sm"><span>${esc(t('nc.what'))}</span><select id="ncAction" class="ctl sm">
          ${NODE_CFG_ACTIONS.map((a) => `<option value="${a}">${esc(t('nc.a.' + a))}</option>`).join('')}</select></label>
        <span id="ncMcsWrap" class="inline"><label class="field sm"><span>MCS</span><select id="ncMcs" class="ctl sm">${mcsOptions(0)}</select></label>
          <label class="field sm"><span>${esc(t('send.mcs_gap'))}</span><input id="ncGap" type="number" class="ctl sm num" min="0" max="10" step="0.5" value="1.5"><span class="unit">s</span></label></span>
        <span id="ncRptWrap" class="inline" hidden><label class="field sm"><span>${esc(t('send.rpt_mode'))}</span><select id="ncRptMode" class="ctl sm">
          ${['periodic', 'poll', 'query'].map((m) => `<option value="${m}">${esc(t('send.rpt_mode.' + m))}</option>`).join('')}</select></label>
          <label class="field sm"><span>${esc(t('send.rpt_period'))}</span><input id="ncRptPeriod" type="number" class="ctl sm num" min="30" max="3600" step="10" value="60"><span class="unit">s</span></label></span>
        <span id="ncCfgOpWrap" class="inline" hidden><label class="field sm"><span>${esc(t('nc.cfg_op'))}</span><select id="ncCfgOp" class="ctl sm">
          <option value="set">${esc(t('nc.cfg_op_set'))}</option><option value="get">${esc(t('nc.cfg_op_get'))}</option></select></label></span>
        <label id="ncBcWrap" class="field sm" hidden><input id="ncBc" type="checkbox"><span>${esc(t('nc.broadcast'))}</span><button type="button" class="help" data-tip="${esc(t('nc.broadcast_help'))}" aria-label="${esc(t('nc.broadcast_help'))}">?</button></label>
      </div>
      <p id="ncNote" class="small muted"></p>
      <div id="ncCfgWrap" hidden><div id="ncCfgKeys"></div></div>
      <div class="stack"><span>${esc(t('chain.targets'))}</span><div id="ncTargets"></div></div>
      <div class="fota-row"><span id="ncNa" class="small warn" hidden></span><span class="spacer"></span>
        <button type="button" id="ncStop" class="btn" data-need="operator" hidden>${esc(t('send.mcs_stop'))}</button>
        <button type="button" id="ncVerify" class="btn sm" data-need="operator" hidden title="${esc(t('nc.cfg_verify_tip'))}">${esc(t('nc.cfg_verify'))}</button>
        <button type="button" id="ncPreview" class="btn sm" data-need="operator">${esc(t('chain.preview'))}</button>
        <button type="button" id="ncApply" class="btn primary" data-need="operator">${esc(t('nc.apply'))}</button></div>
      <pre id="ncPlan" class="cmdlist" hidden></pre>
      <div id="ncState" class="small"></div>
      <div class="scroll nc-rows"><table id="ncRows" class="data compact"><tbody></tbody></table></div>
      <p class="small muted">${esc(t('send.mcs_root_note'))}</p>
    </section>`;
  N.picker = targetPicker(q('#ncTargets'));
  N.picker.onChange(() => { q('#ncPlan').hidden = true; form(); });
  q('#ncBc').onchange = () => { q('#ncPlan').hidden = true; };
  q('#ncAction').onchange = () => { q('#ncPlan').hidden = true; form(); };
  q('#ncRptMode').onchange = () => { q('#ncPlan').hidden = true; form(); };
  q('#ncCfgOp').onchange = () => { q('#ncPlan').hidden = true; form(); };
  q('#ncPreview').onclick = () => preview();
  q('#ncApply').onclick = () => apply();
  q('#ncVerify').onclick = () => verify();
  q('#ncStop').onclick = async () => { try { await api('/api/send', { cancel: true }); } catch (e) { toast(errText(e), 5000); } track(); };
  loadKeys();
  loadActions();
  track();
}
on('lang', () => { if (N.root && N.root.isConnected) renderNodeCfgPane(N.root); });
