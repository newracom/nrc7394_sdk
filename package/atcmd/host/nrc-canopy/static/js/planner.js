/* Planner (#/calc): the settings calculator around recovery time. Inputs (slider + number) -> POST /api/planner
   (canopy/planner.py holds the models) -> one card a scenario (first join, power back, root restart, relays restart,
   tree lost: the total and the step that takes longest), each scenario's steps on a time bar with the settings that
   drive them and what was measured, the warnings, and the recommended settings, which "Settings preview" hands to the
   Settings view as pending changes (previewed there with dry_run, applied from there). The older figures (report
   slots, FOTA, rekey, the timing facts) sit in the "other" fold. */
import { $, $$, S, on, api, esc, toast } from './core.js';
import { t, tOr, codeText } from './i18n.js';
import { prefillSettings } from './settings.js';

const P = { desc: null, keys: null, inputs: {}, res: null, seq: 0, timer: null, open: null };
// shown first (the rest folded): the inputs a tree gives, the three cases that matter most, the FOTA estimate and the
// recommended settings
const BASIC = ['nodes', 'max_hop', 'relays', 'image_bytes'];
const MAIN_SC = ['join', 'power', 'root'];
// the inputs remembered in the browser; a new key with the recalibrated model (sae_s 40 -> 3, the SAE queues): a
// value kept from before would carry the old estimate on
const STORE = 'canopy-plan2';
const fmt = (v, d) => (v === null || v === undefined ? '—' : Number(v).toLocaleString('en-US', { maximumFractionDigits: d === undefined ? 1 : d }));
const fmtS = (s) => (s >= 3600 ? fmt(s / 3600, 2) + ' h' : s >= 120 ? fmt(s / 60, 1) + ' min' : fmt(s, 1) + ' s');

function saved() { try { return JSON.parse(localStorage.getItem(STORE) || '{}') || {}; } catch (e) { return {}; } }
function remember() { try { localStorage.setItem(STORE, JSON.stringify(P.inputs)); } catch (e) { /* storage blocked */ } }

async function load() {
  if (P.desc) { compute(); return; }
  try { P.desc = await api('/api/planner'); } catch (e) { $('#plCards').innerHTML = `<div class="result bad">${esc(e.message)}</div>`; return; }
  const s = saved();
  P.desc.inputs.forEach((i) => { P.inputs[i.key] = Number.isInteger(s[i.key]) && s[i.key] >= i.min && s[i.key] <= i.max ? s[i.key] : i.default; });
  try { P.keys = await api('/api/settings/keys'); } catch (e) { P.keys = null; }
  renderInputs();
  compute();
}

// an input's row; a node's setting says it is the nodes' build / NVS value (the root cannot set it), an estimate so
function inputRow(i) {
  const id = 'pl-' + i.key, v = P.inputs[i.key];
  const help = t('plan.inh.' + i.key, { min: i.min, max: i.max, def: i.default });
  const tag = i.scope === 'node' ? ` <span class="pill-mini idle" title="${esc(t('plan.node_in_tip'))}">${esc(t('plan.node_key'))}</span>`
    : i.estimate ? ` <span class="pill-mini idle" title="${esc(t('plan.est_tip'))}">${esc(t('plan.est'))}</span>` : '';
  const lbl = `<div class="plan-lbl"><label for="${id}">${esc(t('plan.in.' + i.key))}</label>${tag}<button type="button" class="help" data-tip="${esc(help)}" aria-label="${esc(help)}">?</button></div>`;
  if (i.kind === 'bool') {
    return `<div class="plan-row plan-row-bool">${lbl}<label class="plan-chk"><input id="${id}" type="checkbox" data-k="${i.key}"${v ? ' checked' : ''}> <span>${esc(t(v ? 'plan.on' : 'plan.off'))}</span></label></div>`;
  }
  return `<div class="plan-row">${lbl}
      <input type="range" class="plan-range" min="${i.min}" max="${i.max}" step="1" value="${v}" data-k="${i.key}" aria-label="${esc(t('plan.in.' + i.key))}">
      <span class="plan-num"><input id="${id}" type="number" class="ctl sm num" min="${i.min}" max="${i.max}" step="1" value="${v}" data-k="${i.key}" inputmode="numeric">${i.unit ? `<span class="unit">${esc(i.unit)}</span>` : ''}</span>
    </div>`;
}

function renderInputs() {
  const groups = P.desc.groups || ['tree'];
  const block = (g) => {
    const ins = P.desc.inputs.filter((i) => (i.group || 'tree') === g && !BASIC.includes(i.key));
    if (!ins.length) return '';
    return `<h3 class="eyebrow plan-g">${esc(t('plan.g.' + g))}</h3>${g === 'node' ? `<p class="small muted">${esc(t('plan.g_node_note'))}</p>` : ''}${ins.map(inputRow).join('')}`;
  };
  // the four a tree gives first, every other input (estimates, timings, FOTA's) folded
  const basic = BASIC.map((k) => P.desc.inputs.find((i) => i.key === k)).filter(Boolean);
  const open = $('#plInputs .plan-in-misc') && $('#plInputs .plan-in-misc').open;
  $('#plInputs').innerHTML = basic.map(inputRow).join('') +
    `<details class="adv plan-in-misc"${open ? ' open' : ''}><summary>${esc(t('plan.more_inputs'))}</summary><div class="plan-inputs">${groups.map(block).join('')}</div></details>`;
  $$('#plInputs [data-k]').forEach((el) => {
    el.addEventListener(el.type === 'checkbox' ? 'change' : 'input', () => {
      const k = el.dataset.k;
      if (el.type === 'checkbox') {
        P.inputs[k] = el.checked ? 1 : 0; remember();
        const sp = el.parentElement.querySelector('span'); if (sp) sp.textContent = t(el.checked ? 'plan.on' : 'plan.off');
      } else {
        const n = Number(el.value);
        $$(`#plInputs [data-k="${k}"]`).forEach((o) => { if (o !== el) o.value = el.value; });
        if (el.value.trim() !== '' && Number.isFinite(n)) { P.inputs[k] = n; remember(); }
      }
      clearTimeout(P.timer); P.timer = setTimeout(compute, 150);
    });
  });
}

async function compute() {
  const seq = ++P.seq;
  let r;
  try { r = await api('/api/planner', { inputs: P.inputs }); }
  catch (e) {
    if (seq !== P.seq) return;
    const errs = (e.body && e.body.errors) || {};
    $$('#plInputs .plan-row').forEach((row) => { const k = row.querySelector('[data-k]').dataset.k; row.classList.toggle('error', !!errs[k]); });
    $('#plWarn').innerHTML = `<div class="result bad">${esc(Object.keys(errs).length ? Object.entries(errs).map(([k, v]) => t('plan.in.' + k) + ': ' + v).join(' · ') : e.message)}</div>`;
    return;
  }
  if (seq !== P.seq) return;
  P.res = r;
  $$('#plInputs .plan-row').forEach((row) => row.classList.remove('error'));
  render();
}

const setName = (k) => t('plan.in.' + k);
const stepName = (st) => t('plan.st.' + st.key, st.params || {});

// a scenario's summary card: its total, after the power came back when the time off is part of it, the longest step
function scCard(sc) {
  const dom = sc.steps.find((s) => s.key === sc.dominant);
  // the range of the random waits, when it is worth showing (a few % of the total or more)
  const range = sc.hi_s - sc.lo_s > 0.03 * sc.total_s ? `<span class="muted small"> (${esc(fmtS(sc.lo_s))}–${esc(fmtS(sc.hi_s))})</span>` : '';
  const after = sc.off_s ? `<div class="plan-sub small">${esc(t('plan.after_back', { s: fmtS(sc.after_back_s) }))}</div>` : '';
  // the tree back (before the reports) and every node reported (the total)
  const tree = sc.cond !== 'off' && sc.tree_s < sc.total_s ? `<div class="plan-sub small">${esc(t('plan.tree_back', { s: fmtS(sc.tree_s), all: fmtS(sc.total_s) }))}</div>` : '';
  const cond = sc.cond ? `<div class="plan-sub small muted">${esc(t('plan.scc.' + sc.key + '.' + sc.cond))}</div>` : '';
  return `<section class="card plan-card plan-sc-card" data-sc="${esc(sc.key)}" tabindex="0" role="button" aria-label="${esc(t('plan.sc.' + sc.key))}">
    <div class="row-gap"><span class="plan-k">${esc(t('plan.sc.' + sc.key))}</span><span class="spacer"></span><button type="button" class="help tip-left" data-tip="${esc(t('plan.scd.' + sc.key))}" aria-label="${esc(t('plan.scd.' + sc.key))}">?</button></div>
    <div class="plan-v">${sc.cond === 'off' ? '—' : esc(fmtS(sc.total_s))}${range}</div>${tree}${after}${cond}
    ${dom ? `<div class="plan-sub small muted">${esc(t('plan.dom_short', { step: stepName(dom), pct: fmt(sc.dominant_pct, 0) }))}</div>` : ''}
  </section>`;
}

// a scenario's steps: one row a step, its bar on the scenario's own time axis
function scDetail(sc, measured) {
  const total = Math.max(sc.hi_s || 0, sc.total_s || 0, 1);
  const pct = (v) => Math.max(0, Math.min(100, 100 * v / total));
  const rows = sc.steps.map((st) => {
    const cls = 'plan-bar' + (st.est ? ' est' : '') + (st.side ? ' side' : '') + (st.cause ? ' cause' : '') + (st.key === sc.dominant ? ' dom' : '');
    const w = Math.max(0.6, pct(st.dur));
    const rng = st.lo !== undefined && st.hi !== st.lo ? `<span class="plan-bar-rng" style="left:${pct(st.start + st.lo)}%;width:${Math.max(0.6, pct(st.hi - st.lo))}%"></span>` : '';
    const drv = st.cause ? t('plan.drv_cause') : st.drivers.length ? st.drivers.map(setName).join(', ') : t('plan.drv_none');
    const dur = `${st.est ? '~' : ''}${fmtS(st.dur)}${st.lo !== undefined && st.hi !== st.lo ? ` (${fmtS(st.lo)}–${fmtS(st.hi)})` : ''}`;
    const sub = t('plan.sd.' + st.key, st.params || {});
    return `<tr class="${st.key === sc.dominant ? 'dom' : ''}">
      <td class="plan-step-name">${esc(stepName(st))}${st.side ? ` <span class="pill-mini idle" title="${esc(t('plan.side_tip'))}">${esc(t('plan.side'))}</span>` : ''}${sub ? `<div class="small muted">${esc(sub)}</div>` : ''}<div class="small plan-drv"><span class="muted">${esc(t('plan.col_drivers'))}:</span> ${esc(drv)}</div></td>
      <td class="plan-bar-cell"><div class="plan-bar-track">${rng}<span class="${cls}" style="left:${pct(st.start)}%;width:${w}%"></span></div></td>
      <td class="num mono">${esc(fmtS(st.start))} → ${esc(fmtS(st.end))}</td>
      <td class="num mono">${esc(dur)}</td></tr>`;
  }).join('');
  const dom = sc.steps.find((s) => s.key === sc.dominant);
  const domLine = dom ? t('plan.dom', { step: stepName(dom), pct: fmt(sc.dominant_pct, 0), settings: dom.drivers.length ? dom.drivers.map(setName).join(', ') : t('plan.drv_none') }) : '';
  const meas = (sc.measured || []).filter((k) => measured && measured[k]).map((k) => {
    const m = measured[k];
    return `<li>${esc(t('plan.m.' + k, { lo: fmt(m.lo), hi: fmt(m.hi), n: m.nodes || '', off: m.off_s ? fmtS(m.off_s) : '' }))} <span class="muted">— ${esc(m.src)}</span></li>`;
  }).join('');
  const notes = [sc.cond ? t('plan.scc.' + sc.key + '.' + sc.cond) : '', sc.note ? t('plan.note.' + sc.note) : ''].filter(Boolean);
  return `<section class="card plan-sc" id="plSc-${esc(sc.key)}" aria-label="${esc(t('plan.sc.' + sc.key))}">
    <div class="row-gap"><h2 class="eyebrow">${esc(t('plan.sc.' + sc.key))}</h2><span class="plan-sc-total mono">${sc.cond === 'off' ? '—' : esc(fmtS(sc.total_s))}</span>${sc.cond !== 'off' && sc.tree_s < sc.total_s ? `<span class="small muted">${esc(t('plan.tree_back', { s: fmtS(sc.tree_s), all: fmtS(sc.total_s) }))}</span>` : ''}${sc.off_s ? `<span class="small muted">${esc(t('plan.after_back', { s: fmtS(sc.after_back_s) }))}</span>` : ''}<span class="spacer"></span><button type="button" class="help tip-left" data-tip="${esc(t('plan.scd.' + sc.key))}" aria-label="${esc(t('plan.scd.' + sc.key))}">?</button></div>
    <p class="small muted plan-sc-desc">${esc(t('plan.scd.' + sc.key))}</p>
    ${notes.map((n) => `<p class="small plan-sc-note">${esc(n)}</p>`).join('')}
    ${sc.steps.length ? `<div class="plan-sc-wrap"><table class="data compact plan-steps"><thead><tr><th>${esc(t('plan.col_step'))}</th><th class="plan-bar-cell">${esc(t('plan.col_when'))}</th><th class="num">${esc(t('plan.col_from_to'))}</th><th class="num">${esc(t('plan.col_takes'))}</th></tr></thead><tbody>${rows}</tbody></table></div>` : ''}
    ${domLine ? `<p class="small plan-dom"><b>${esc(domLine)}</b></p>` : ''}
    ${meas ? `<div class="small"><span class="muted">${esc(t('plan.measured'))}</span><ul class="plan-meas">${meas}</ul></div>` : ''}
  </section>`;
}

function card(key, value, sub, tip, cls) {
  return `<section class="card plan-card${cls ? ' ' + cls : ''}">
    <div class="row-gap"><span class="plan-k">${esc(t('plan.c.' + key))}</span><span class="spacer"></span><button type="button" class="help tip-left" data-tip="${esc(tip)}" aria-label="${esc(tip)}">?</button></div>
    <div class="plan-v">${value}</div><div class="plan-sub small muted">${sub}</div></section>`;
}

// the older figures: report slots, keep-alive / idle, FOTA, rekey, the timing facts
function miscHtml(r) {
  const o = r.outputs, i = r.inputs, d = r.timing && r.timing.derived;
  const facts = d ? [
    t('plan.tl.bl', { n: d.beacon_loss.beacons, s: fmtS(d.beacon_loss_s) }),
    t('plan.tl.ka', { r: d.keepalive_root_s === null ? '—' : fmtS(d.keepalive_root_s), l: d.keepalive_relay_s === null ? '—' : fmtS(d.keepalive_relay_s) }),
    t('plan.tl.expire', { r: d.expire_root_s === null ? t('plan.tl.never') : fmtS(d.expire_root_s), l: d.expire_relay_s === null ? t('plan.tl.never') : fmtS(d.expire_relay_s), a: fmtS(d.table_age_s) }),
    d.dead_s ? t('plan.tl.dead', { s: fmtS(d.dead_s[0]), lo: fmtS(d.dead_s[1]), hi: fmtS(d.dead_s[2]) }) : t('plan.tl.no_dead'),
  ] : [];
  return `<div class="plan-cards">
    ${card('latency', `${fmt(o.report_latency_ms, 0)} <span class="u">ms</span>`, esc(t('plan.s.latency', { h: i.max_hop, w: i.slot_ms })), t('plan.t.latency'))}
    ${card('occupancy', `${fmt(o.report_slots.occupancy_pct, 1)} <span class="u">%</span>`,
      esc(t('plan.s.occupancy', { n: i.nodes, w: i.slot_ms, s: fmt(o.report_slots.slot_total_ms / 1000, 1), p: i.report_s, sp: fmt(o.report_slots.spread_ms / 1000, 0) })),
      t('plan.t.occupancy'), o.report_slots.occupancy_pct > 50 ? 'warn' : '')}
    ${card('idle', `${fmt(o.bss_max_idle_s, 0)} <span class="u">s</span>`, esc(t('plan.s.idle', { k: o.keepalive_s })), t('plan.t.idle'))}
    ${card('rekey', `${fmtS(o.rekey_s)}`, esc(t('plan.s.rekey', { n: i.nodes })), t('plan.t.rekey'))}</div>
    ${facts.length ? `<ul class="small plan-tl-facts">${facts.map((x) => `<li>${esc(x)}</li>`).join('')}</ul>` : ''}`;
}
// the FOTA estimate (level slots / relay slots), shown with the main figures
function fotaHtml(r) {
  const o = r.outputs, i = r.inputs, ref = r.references;
  const f = o.fota, best = o.fota_best;
  const fotaRow = (k) => `<div class="plan-fota-row${k === best ? ' best' : ''}"><span class="plan-fk">${esc(t('plan.slots.' + k))}${k === best ? ` <span class="pill-mini good">${esc(t('plan.faster'))}</span>` : ''}</span>
    <span class="mono">${fmt(f[k].ms_per_chunk)} ms</span><span class="mono">${fmtS(f[k].pass_s)}</span><span class="mono">${fmtS(f[k].total_s)}</span></div>`;
  return `<section class="card plan-card plan-fota">
      <div class="row-gap"><span class="plan-k">${esc(t('plan.c.fota'))}</span><span class="muted small">${esc(t('plan.s.chunks', { c: o.chunks, p: o.chunk_payload }))}</span><span class="spacer"></span><button type="button" class="help tip-left" data-tip="${esc(t('plan.t.fota'))}" aria-label="${esc(t('plan.t.fota'))}">?</button></div>
      <div class="plan-fota-row head small muted"><span></span><span>${esc(t('plan.per_chunk'))}</span><span>${esc(t('plan.one_pass'))}</span><span>${esc(t('plan.n_passes', { n: i.passes }))}</span></div>
      ${fotaRow('level')}${fotaRow('relay')}
      <div class="small muted plan-ref">${esc(t('plan.ref', { lc: ref.level.chunks, ls: ref.level.pass_s, lm: ref.level.ms_per_chunk, rr: ref.relay.relays, rm: ref.relay.ms_per_chunk }))}</div>
    </section>`;
}

function render() {
  const r = P.res; if (!r) return;
  $('#plWarn').innerHTML = r.warnings.length ? `<div class="result weak"><ul class="warnlist">${r.warnings.map((w) => `<li>${esc(codeText(w.code, w, w.code))}</li>`).join('')}</ul></div>` : '';
  const scs = r.scenarios || [];
  const main = scs.filter((sc) => MAIN_SC.includes(sc.key)), more = scs.filter((sc) => !MAIN_SC.includes(sc.key));
  const fold = (id, label, html) => (html ? `<details class="plan-more" data-fold="${id}"${(P.open || {})[id] ? ' open' : ''}><summary>${esc(label)}</summary>${html}</details>` : '');
  $('#plCards').innerHTML = main.map(scCard).join('');
  $('#plCardsMore').innerHTML = fold('cards', t('plan.more_sc', { n: more.length }), more.length ? `<div class="plan-cards">${more.map(scCard).join('')}</div>` : '');
  $('#plFota').innerHTML = fotaHtml(r);
  $$('#plCards [data-sc]').forEach((el) => {
    const go = (e) => { if (e.target.closest('.help')) return; const d = $('#plSc-' + el.dataset.sc); if (d) d.scrollIntoView({ behavior: 'smooth', block: 'start' }); };
    el.onclick = go; el.onkeydown = (e) => { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); go(e); } };
  });
  $('#plTimeline').innerHTML = `<p class="small muted">${esc(t('plan.est_note'))}</p>` + main.map((sc) => scDetail(sc, r.measured)).join('')
    + fold('detail', t('plan.more_sc', { n: more.length }), more.map((sc) => scDetail(sc, r.measured)).join(''));
  $$('details.plan-more').forEach((d) => d.addEventListener('toggle', () => { P.open = Object.assign(P.open || {}, { [d.dataset.fold]: d.open }); }));
  $$('#plCardsMore [data-sc]').forEach((el) => { el.onclick = (e) => { if (e.target.closest('.help')) return; const d = $('#plSc-' + el.dataset.sc); if (d) { const f = d.closest('details'); if (f) f.open = true; d.scrollIntoView({ behavior: 'smooth', block: 'start' }); } }; });
  const misc = $('#plMisc');
  if (misc) misc.innerHTML = miscHtml(r);
  // a node's key (not in Settings: the root cannot set it on the nodes) comes from node_keys, marked as such
  const node = (k) => (P.keys && (P.keys.node_keys || []).find((m) => m.key === k)) || null;
  const meta = (k) => (P.keys && P.keys.keys.find((m) => m.key === k)) || node(k);
  $('#plRec tbody').innerHTML = Object.entries(r.recommend).map(([k, v]) => {
    const m = meta(k);
    const nk = node(k) ? ` <span class="pill-mini idle" title="${esc(t('plan.node_key_tip'))}">${esc(t('plan.node_key'))}</span>` : '';
    return `<tr><td>${esc(tOr('cfgkey.' + k, k))}${nk}</td><td class="mono">${esc(k)}</td><td class="num mono">${esc(String(v))}</td><td class="muted">${esc((m && m.unit) || '')}</td><td class="muted small">${esc(t('plan.why.' + k))}</td></tr>`;
  }).join('');
}

function fromTree() {
  const st = S.state;
  if (!st || !st.nodes) { toast(t('plan.no_tree')); return; }
  const live = Object.values(st.nodes).filter((n) => !n.placeholder && n.status !== 'unseen');
  if (!live.length) { toast(t('plan.no_tree')); return; }
  const hops = live.map((n) => n.hop).filter((h) => Number.isInteger(h) && h > 0);
  const set = { nodes: live.length, relays: live.filter((n) => n.macs && n.macs.ap).length };
  if (hops.length) set.max_hop = Math.min(8, Math.max(...hops));
  // the SAE queues: the root's own children, the most children one relay has
  set.root_kids = Math.max(1, live.filter((n) => n.hop === 1).length);
  set.relay_kids_max = Math.max(0, ...live.map((n) => n.ch_seen || 0));
  if (st.period) set.report_s = Math.round(st.period);
  P.desc.inputs.forEach((i) => { if (i.key in set) P.inputs[i.key] = Math.min(i.max, Math.max(i.min, set[i.key])); });
  remember(); renderInputs(); compute();
  toast(t('plan.filled', { n: set.nodes, r: set.relays, h: set.max_hop || '—' }) + ' · ' + t('plan.filled_kids', { k: set.root_kids, m: set.relay_kids_max }));
}

export function initPlanner() {
  $('#plFill').onclick = fromTree;
  $('#plReset').onclick = () => { P.desc.inputs.forEach((i) => { P.inputs[i.key] = i.default; }); remember(); renderInputs(); compute(); };
  $('#plSend').onclick = () => {
    if (!P.res) return;
    prefillSettings(P.res.recommend);
    location.hash = '#/settings';
  };
  on('route', (r) => { if (r === 'calc') load(); });
  on('lang', () => { if (P.desc && S.route === 'calc') { renderInputs(); render(); } });
}
