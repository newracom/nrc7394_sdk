/* Settings -> Root AP: the AT root's own SoftAP and radio settings (GET / POST /api/root/settings, canopy/rootap.py).
   SoftAP fields (SSID, security, password, country, frequency) are saved in Canopy and used by the next Start /
   Restart; the run-time ones go to the root at once (its AT command) and are sent again around each start. The
   password is write-only: the server never answers it, an empty field leaves it as it is. */
import { $, $$, api, esc, toast, has, fmtDateTime } from './core.js';
import { t, errText, codeText } from './i18n.js';
import { ask } from './dialog.js';
import { R, rootAction } from './rootctl.js';

const P = { root: null, d: null, init: null, loading: false, plan: null };
const LABEL = {
  ssid: 'root.ap.f.ssid', security: 'root.ap.f.security', password: 'root.ap.f.password', country: 'root.ap.f.country',
  freq: 'root.ap.f.freq', max_num_sta: 'root.ap.f.max_num_sta', auth_ctrl: 'root.ap.f.auth_ctrl',
  mcs: 'root.ap.f.mcs', tx_power: 'root.ap.f.tx_power', bss_max_idle: 'root.ap.f.bss_max_idle',
  group_mcs: 'root.ap.f.group_mcs', bcmc: 'root.ap.f.bcmc', presp: 'root.ap.f.presp', grp_rekey: 'root.ap.f.grp_rekey',
};
const HELP = {
  ssid: 'root.ap.ssid_help', security: 'root.ap.ssid_help', password: 'root.ap.pw_hint', country: 'root.ap.country_help',
  freq: 'root.ap.freq_help', max_num_sta: 'root.ap.maxsta_help', auth_ctrl: 'root.ap.auth_help', mcs: 'root.ap.mcs_help',
  tx_power: 'root.ap.txp_help', bss_max_idle: 'root.ap.idle_help', group_mcs: 'root.ap.group_mcs_help',
  bcmc: 'root.ap.bcmc_help', presp: 'root.ap.presp_help', grp_rekey: 'root.ap.rekey_help',
};
const APPLIES = {
  start: 'root.ap.applies.start', live: 'root.ap.applies.live', live_reset: 'root.ap.applies.live_reset',
  live_boot: 'root.ap.applies.live_boot',
};
const SEC = { open: 'root.ap.sec.open', wpa2: 'root.ap.sec.wpa2', 'wpa3-sae': 'root.ap.sec.wpa3' };
const TXP = { auto: 'root.ap.txp.auto', fixed: 'root.ap.txp.fixed', limit: 'root.ap.txp.limit' };
const SOFTAP = ['ssid', 'security', 'password', 'country', 'freq'];
const RUN = ['max_num_sta', 'auth_ctrl', 'mcs', 'tx_power', 'bss_max_idle', 'group_mcs', 'bcmc', 'presp', 'grp_rekey'];
// AT+WPRESP's modes the AT command sets (a read may say "directed": set elsewhere, shown, not offered)
const PRESP = ['legacy', 'always', 'prob'];
const REKEY_MIN = 60, REKEY_MAX = 4294967295;
const CSA_MIN = 1, CSA_MAX = 255;
const MCS = [0, 1, 2, 3, 4, 5, 6, 7, 10];
// AT+WBCMCMCS: -1 the robust default (MCS 10 at 1 MHz), 0..7 at the channel's width, 10
const GROUP_MCS = [-1, 0, 1, 2, 3, 4, 5, 6, 7, 10];

// a value as one line of text (the notes, the confirm dialog)
function show(f, v) {
  if (!has(v)) return '—';
  if (f === 'security') return SEC[v] ? t(SEC[v]) : String(v);
  if (f === 'mcs') return v === 'rc' ? t('root.ap.mcs_rc') : 'MCS ' + v;
  if (f === 'group_mcs') return v === -1 ? t('root.ap.group_mcs_default') : 'MCS ' + v;
  if (f === 'auth_ctrl') return v.enable ? `${t('root.ap.on')} · ${v.slot} TU · TI ${v.ti_min}..${v.ti_max} ×${v.scale}` : t('root.ap.off');
  if (f === 'tx_power') return v.type === 'auto' ? t(TXP.auto) : `${t(TXP[v.type] || v.type)} ${v.power} dBm`;
  if (f === 'bss_max_idle') return v.period ? `${v.period} s × ${v.retry}` : t('root.ap.idle_never');
  if (f === 'bcmc') return t('root.ap.bcmc.' + v);
  if (f === 'presp') return t('root.ap.presp.' + v.mode) + (v.mode === 'prob' ? ` · k ${v.k} · n ${v.n}` : '');
  if (f === 'grp_rekey') return `${v} s`;
  return String(v);
}
const same = (a, b) => JSON.stringify(a ?? null) === JSON.stringify(b ?? null);

// what the form starts from: the next start's value for a SoftAP field, the root's for a run-time one (else saved)
function initial(f) {
  const e = P.d.fields[f] || {};
  if (f === 'password') return '';
  if (SOFTAP.includes(f)) return has(e.next) ? e.next : e.device;
  return has(e.device) ? e.device : e.saved;
}

function freqParts(v) { const m = /^([\d.]+)@(\d)$/.exec(v || ''); return m ? [m[1], m[2]] : ['', '4']; }

/* the channel plan (GET /api/root/channels: the firmware's per-country S1G tables, tools/gen_channels.py): the country
   is a list, the frequency a list of that country's channels; a value outside the plan (a device or saved value
   from elsewhere) stays as "custom" with a manual entry */
const planCountry = (cc) => {
  const pl = P.plan || { countries: [] };
  const c = (pl.aliases || {})[cc] || cc;
  return pl.countries.find((x) => x.cc === c) || null;
};
const chanLabel = (c) => `ch ${c.ch} · ${c.mhz.toFixed(1)} MHz · ${c.bw} MHz${c.ext ? ' · ' + t('root.ap.ch_ext', { op: c.op }) : ''}`;
function countryHtml(v, d) {
  const list = (P.plan || { countries: [] }).countries;
  const known = !v || planCountry(v);
  const opts = list.map((c) => `<option value="${c.cc}"${planCountry(v) === c ? ' selected' : ''}>${esc(c.cc)} · ${esc(c.name)}</option>`);
  if (!known) opts.unshift(`<option value="${esc(v)}" selected>${esc(v)} · ${esc(t('root.ap.custom'))}</option>`);
  if (!v) opts.unshift(`<option value="" selected>—</option>`);
  return `<select id="rap-country" class="ctl in" data-f="country"${d}>${opts.join('')}</select>`;
}
function freqOptions(cc, v) {
  const pc = planCountry(cc);
  if (!pc) return { html: '', custom: true };
  const inPlan = pc.channels.some((c) => c.freq === v);
  let html = '';
  if (v && !inPlan) html += `<option value="custom" selected>${esc(t('root.ap.custom'))}: ${esc(v)}</option>`;
  if (!v) html += `<option value="" selected>${esc(t('root.ap.pick_channel'))}</option>`;
  for (const bw of [1, 2, 4]) {
    const cs = pc.channels.filter((c) => c.bw === bw);
    if (cs.length) html += `<optgroup label="${bw} MHz">${cs.map((c) => `<option value="${c.freq}"${c.freq === v ? ' selected' : ''}>${esc(chanLabel(c))}</option>`).join('')}</optgroup>`;
  }
  return { html, custom: !!v && !inPlan };
}
function freqHtml(cc, v, d) {
  const o = freqOptions(cc, v);
  const [mhz, bw] = freqParts(v);
  // manual entry: only for a value not in the plan (or a country the plan does not know)
  const manual = `<span class="rap-manual"${o.custom ? '' : ' hidden'}><input class="ctl in mono sm" type="number" step="0.5" min="750" max="950" data-f="freq" data-p="mhz" value="${esc(mhz)}"${d}><span class="unit">MHz @</span>
      <select class="ctl in sm" data-f="freq" data-p="bw" aria-label="${esc(t('root.ap.f.bw'))}"${d}>${[1, 2, 4].map((b) => `<option value="${b}"${String(b) === String(bw) ? ' selected' : ''}>${b}</option>`).join('')}</select><span class="unit">MHz</span></span>`;
  const sel = o.html ? `<select id="rap-freq" class="ctl in" data-f="freq" data-p="ch"${d}>${o.html}</select>` : '';
  return sel + manual;
}
// the country changed: its channels; the frequency kept when it is one of them
function refillFreq() {
  const cc = $('#rap-country', P.root).value;
  let cur = readField('freq');
  const pc = planCountry(cc);
  if (pc && !pc.channels.some((c) => c.freq === cur)) cur = '';    // not a channel there: pick one
  const cell = $('[data-row="freq"] .cfg-input', P.root);
  cell.innerHTML = freqHtml(cc, cur, P.d && !P.d.supported ? ' disabled' : '');
  $$('[data-f="freq"]', cell).forEach((el) => el.addEventListener(el.tagName === 'SELECT' ? 'change' : 'input', () => onEdit(el)));
}

function inputHtml(f, v, dis) {
  const d = dis ? ' disabled' : '';
  const id = 'rap-' + f;
  if (f === 'security') {
    return `<select id="${id}" class="ctl in" data-f="${f}"${d}>${Object.keys(SEC).map((s) => `<option value="${s}"${s === v ? ' selected' : ''}>${esc(t(SEC[s]))}</option>`).join('')}</select>`;
  }
  if (f === 'password') {
    const e = P.d.fields.password || {};
    const ph = e.saved ? t('root.ap.pw_saved') : e.config ? t('root.ap.pw_config') : t('root.ap.pw_none');
    return `<input id="${id}" class="ctl in mono" type="password" autocomplete="new-password" data-f="${f}" maxlength="64" placeholder="${esc(ph)}"${d}>`;
  }
  if (f === 'freq') return freqHtml(initial('country'), v, d);
  if (f === 'country') return countryHtml(v, d);
  if (f === 'max_num_sta') {
    return `<input id="${id}" class="ctl in mono sm" type="number" min="1" max="255" step="1" data-f="${f}" value="${esc(v ?? '')}"${d}>`;
  }
  if (f === 'mcs') {
    const opts = [['rc', t('root.ap.mcs_rc')]].concat(MCS.map((m) => [String(m), 'MCS ' + m]));
    return `<select id="${id}" class="ctl in" data-f="${f}"${d}>${opts.map(([x, l]) => `<option value="${x}"${String(v) === x ? ' selected' : ''}>${esc(l)}</option>`).join('')}</select>`;
  }
  if (f === 'group_mcs') {
    const opts = GROUP_MCS.map((m) => [String(m), show(f, m)]);
    return `<select id="${id}" class="ctl in" data-f="${f}"${d}>${opts.map(([x, l]) => `<option value="${x}"${String(v) === x ? ' selected' : ''}>${esc(l)}</option>`).join('')}</select>`;
  }
  if (f === 'bcmc') {
    return `<select id="${id}" class="ctl in" data-f="${f}"${d}>${[0, 1].map((x) => `<option value="${x}"${String(v) === String(x) ? ' selected' : ''}>${esc(show(f, x))}</option>`).join('')}</select>`;
  }
  if (f === 'grp_rekey') {
    return `<input id="${id}" class="ctl in mono sm" type="number" min="${REKEY_MIN}" max="${REKEY_MAX}" step="1" data-f="${f}" value="${esc(v ?? '')}"${d}><span class="unit">s</span>`;
  }
  if (f === 'presp') {
    const pr = v || { mode: 'always' };
    const modes = PRESP.includes(pr.mode) ? PRESP : PRESP.concat([pr.mode]);
    const off = pr.mode === 'prob' ? d : ' disabled';
    return `<select id="${id}" class="ctl in sm" data-f="${f}" data-p="mode"${d}>${modes.map((x) => `<option value="${x}"${x === pr.mode ? ' selected' : ''}${PRESP.includes(x) ? '' : ' disabled'}>${esc(t('root.ap.presp.' + x))}</option>`).join('')}</select>
      <label class="field sm"><span>k</span><input class="ctl in mono sm" type="number" min="0" max="255" step="1" data-f="${f}" data-p="k" value="${esc(pr.k ?? 1)}"${off}></label>
      <label class="field sm"><span>n</span><input class="ctl in mono sm" type="number" min="0" max="65535" step="1" data-f="${f}" data-p="n" value="${esc(pr.n ?? 0)}"${off}></label>`;
  }
  if (f === 'tx_power') {
    const tp = v || { type: 'auto' };
    return `<select id="${id}" class="ctl in sm" data-f="${f}" data-p="type"${d}>${Object.keys(TXP).map((x) => `<option value="${x}"${x === tp.type ? ' selected' : ''}>${esc(t(TXP[x]))}</option>`).join('')}</select>
      <input class="ctl in mono sm" type="number" min="1" max="30" step="1" data-f="${f}" data-p="power" aria-label="dBm" value="${esc(tp.power ?? '')}"${tp.type === 'auto' ? ' disabled' : d}><span class="unit">dBm</span>`;
  }
  if (f === 'bss_max_idle') {
    const b = v || { period: 0 };
    return `<input id="${id}" class="ctl in mono sm" type="number" min="0" max="65535" step="1" data-f="${f}" data-p="period" aria-label="${esc(t('root.ap.f.period'))}" value="${esc(b.period ?? '')}"${d}><span class="unit">s ×</span>
      <input class="ctl in mono sm" type="number" min="1" max="100" step="1" data-f="${f}" data-p="retry" aria-label="${esc(t('root.ap.f.retry'))}" value="${esc(b.retry ?? 3)}"${b.period ? d : ' disabled'}>`;
  }
  if (f === 'auth_ctrl') {
    const a = v || { enable: false };
    const off = a.enable ? d : ' disabled';
    const num = (p, lo, hi, val, lbl) => `<label class="field sm"><span>${esc(t(lbl))}</span><input class="ctl in mono sm" type="number" min="${lo}" max="${hi}" step="1" data-f="${f}" data-p="${p}" value="${esc(val ?? '')}"${off}></label>`;
    return `<label class="switch"><input id="${id}" type="checkbox" data-f="${f}" data-p="enable"${a.enable ? ' checked' : ''}${d}><span aria-hidden="true"></span><span class="sw-txt">${esc(a.enable ? t('root.ap.on') : t('root.ap.off'))}</span></label>
      ${num('slot', 1, 127, a.slot ?? 100, 'root.ap.f.slot')}<span class="unit">TU</span>
      ${num('ti_min', 1, 127, a.ti_min ?? 8, 'root.ap.f.ti_min')}${num('ti_max', 1, 255, a.ti_max ?? 12, 'root.ap.f.ti_max')}
      <label class="field sm"><span>${esc(t('root.ap.f.scale'))}</span><select class="ctl in sm" data-f="${f}" data-p="scale"${off}>${[1, 10].map((s) => `<option value="${s}"${s === (a.scale ?? 1) ? ' selected' : ''}>×${s}</option>`).join('')}</select></label>`;
  }
  return `<input id="${id}" class="ctl in mono" type="text" data-f="${f}" value="${esc(v ?? '')}"${f === 'country' ? ' maxlength="2" style="text-transform:uppercase"' : ' maxlength="32"'}${d}>`;
}

// the form's value of one field, typed as the API takes it
function readField(f) {
  const el = (p) => $(`[data-f="${f}"]${p ? `[data-p="${p}"]` : ''}`, P.root);
  const num = (p) => { const s = el(p).value.trim(); return /^\d+$/.test(s) ? +s : s; };
  if (f === 'freq') {
    const ch = el('ch');
    if (ch && ch.value !== 'custom') return ch.value;            // a channel of the plan, or '' (none picked)
    const m = el('mhz').value.trim();
    return m ? `${(+m).toFixed(1)}@${el('bw').value}` : '';
  }
  if (f === 'max_num_sta') return num();
  if (f === 'mcs') { const v = el().value; return v === 'rc' ? 'rc' : +v; }
  if (f === 'group_mcs' || f === 'bcmc') return +el().value;
  if (f === 'grp_rekey') return num();
  if (f === 'presp') { const m = el('mode').value; return m === 'prob' ? { mode: m, k: num('k'), n: num('n') } : { mode: m }; }
  if (f === 'tx_power') { const ty = el('type').value; return ty === 'auto' ? { type: 'auto' } : { type: ty, power: num('power') }; }
  if (f === 'bss_max_idle') { const p = num('period'); return p === 0 ? { period: 0 } : { period: p, retry: num('retry') }; }
  if (f === 'auth_ctrl') {
    if (!el('enable').checked) return { enable: false };
    return { enable: true, slot: num('slot'), ti_min: num('ti_min'), ti_max: num('ti_max'), scale: +el('scale').value };
  }
  if (f === 'country') return el().value.trim().toUpperCase();
  return el().value;
}

function changes() {
  const out = {};
  for (const f of SOFTAP.concat(RUN)) {
    if (!$(`[data-f="${f}"]`, P.root)) continue;
    const v = readField(f);
    if (f === 'password') { if (v !== '') out[f] = v; continue; }
    if (!same(v, P.init[f]) && !(v === '' && !has(P.init[f]))) out[f] = v;
  }
  return out;
}

function noteHtml(f) {
  const e = P.d.fields[f] || {};
  const bits = [];
  if (f !== 'password' && SOFTAP.includes(f)) {
    if (P.d.supported && P.d.softap === false) bits.push(`<span class="muted">${esc(t('root.ap.not_running'))}</span>`);
    else if (has(e.device) && !same(e.device, initial(f))) bits.push(`<span class="muted">${esc(t('root.ap.on_root', { v: show(f, e.device) }))}</span>`);
  } else if (f !== 'password' && has(e.saved) && has(e.device) && !same(e.saved, e.device)) {
    bits.push(`<span class="muted">${esc(t('root.ap.saved_is', { v: show(f, e.saved) }))}</span>`);
  }
  if (f === 'presp' && P.d.presp_more) {
    const x = P.d.presp_more;
    bits.push(`<span class="muted small">${esc(t('root.ap.presp_more', { g: x.growth, t: x.t_full, r: x.rate_cap, s: x.ssid_filter ? t('root.ap.on') : t('root.ap.off') }))}</span>`);
  }
  if (f === 'tx_power' && has(P.d.tx_power_now)) bits.push(`<span class="muted">${esc(t('root.ap.tx_now', { p: P.d.tx_power_now }))}</span>`);
  if (f === 'password' ? e.saved : has(e.saved)) bits.push(`<span class="pill-mini good" title="${esc(t('root.ap.saved_tip'))}">${esc(t('root.ap.saved'))}</span>`);
  else if (SOFTAP.includes(f) && (f === 'password' ? e.config : has(e.config))) bits.push(`<span class="pill-mini idle" title="${esc(t('root.ap.config_tip'))}">${esc(t('root.ap.from_config'))}</span>`);
  if (e.applies === 'start') bits.push(`<span class="pill-mini idle">${esc(t('cfg.next_start_short'))}</span>`);
  return bits.join(' ');
}

function rowHtml(f, dis) {
  const e = P.d.fields[f] || {};
  const tip = [t(HELP[f]), t(APPLIES[e.applies] || APPLIES.live)].join('\n');
  return `<div class="cfg-row" data-row="${f}">
    <div class="cfg-label"><label for="rap-${f}">${esc(t(LABEL[f]))}</label>
      <button type="button" class="help" aria-label="${esc(t('cfg.help', { k: f }))}" data-tip="${esc(tip)}">?</button>
      <span class="cfg-key mono">${esc(f)}</span></div>
    <div class="cfg-input">${inputHtml(f, initial(f), dis)}</div>
    <div class="cfg-note">${noteHtml(f)}</div>
  </div>`;
}

function naText(d) {
  if (d.adapter === 'cli') return t('root.ap.na_cli');
  if (d.code === 'NO_SOURCE') return t('root.ap.na_none');
  return t('root.ap.na_other', { a: d.adapter });
}

// the saved SoftAP fields the running SoftAP does not have (it came up with others): only a SoftAP restart brings
// them, never started by Canopy on its own
function mismatchHtml(d) {
  const m = d.start_mismatch || [];
  if (!m.length) return '';
  const list = m.map((x) => `${t(LABEL[x.field])}: ${show(x.field, x.running)} → ${show(x.field, x.saved)}`).join(' · ');
  return `<div class="result weak row-gap"><span>${esc(t('root.ap.mismatch', { list }))}</span><span class="spacer"></span>
    <button type="button" id="rapRestart" class="btn danger" data-need="admin">${esc(t('root.ap.restart_now'))}</button></div>`;
}
// the last time the saved settings went to the root after it came up by itself (canopy/api.py _on_root_ready)
function reapplyHtml(d) {
  const r = d.last_reapply;
  if (!r) return '';
  const why = r.why === 'link' ? t('root.ap.why_link') : r.restored ? t('root.ap.why_restored') : t('root.ap.why_up');
  const txt = r.skipped ? t('root.ap.reapply_skipped', { t: fmtDateTime(r.ts), why, e: r.skipped })
    : t('root.ap.reapplied', { t: fmtDateTime(r.ts), why, n: (r.sent || []).length });
  const bad = (r.failed || []).length ? ` · <span class="bad">${esc(t('root.ap.settings_failed', { c: r.failed.join(', ') }))}</span>` : '';
  return `<p class="small muted" title="${esc((r.sent || []).join('\n'))}">${esc(txt)}${bad}</p>`;
}

// the auto-start (canopy/rootauto.py): a root up without its SoftAP gets it back when the last intent was "started"
function autoHtml(d) {
  const a = d.auto_start;
  if (!a) return '';
  const des = a.desired;
  const desTxt = !des ? t('root.ap.auto_desired_none')
    : t(des.state === 'stopped' ? 'root.ap.auto_desired_stopped' : 'root.ap.auto_desired_started', { t: fmtDateTime(des.ts) });
  const l = a.last;
  const cls = !l ? 'muted' : l.result === 'started' ? 'good' : ['failed', 'no_settings'].includes(l.result) ? 'bad' : 'muted';
  const last = l ? `<span class="${cls}" title="${esc(l.text || '')}">${esc(t('root.ap.auto_last', { t: fmtDateTime(l.ts), r: t('root.ap.auto_r.' + l.result) }))}</span>` : esc(t('root.ap.auto_never'));
  const src = a.override === null || a.override === undefined ? t('root.ap.auto_from_config') : t('root.ap.auto_from_ui');
  return `<div class="row-gap rap-auto">
      <label class="switch" title="${esc(t('root.ap.auto_help', { s: Math.round(a.after_s), n: a.tries_max }))}"><input id="rapAuto" type="checkbox" data-need="admin"${a.enabled ? ' checked' : ''}><span aria-hidden="true"></span>
        <span class="sw-txt">${esc(t('root.ap.auto_label'))}: ${esc(a.enabled ? t('root.ap.on') : t('root.ap.off'))}</span></label>
      <span class="muted small">${esc(src)} · ${esc(desTxt)} · ${last}</span></div>`;
}

async function setAuto(on) {
  try {
    await api('/api/root/settings', { auto_start: on });
    toast(t(on ? 'root.ap.auto_on' : 'root.ap.auto_off'));
  } catch (e) { toast(errText(e), 5000); }
  load();
}

function render() {
  const root = P.root; if (!root || !root.isConnected || !P.d) return;
  const d = P.d, dis = !d.supported;
  P.init = {};
  SOFTAP.concat(RUN).forEach((f) => { P.init[f] = initial(f); });
  const st = !d.supported ? `<span class="pill-mini idle">${esc(t('root.ap.na'))}</span>`
    : d.softap ? `<span class="pill-mini good">${esc(t('root.st_running'))}</span>` : `<span class="pill-mini warn">${esc(t('root.ap.not_running'))}</span>`;
  const savedN = Object.entries(d.fields).filter(([f, e]) => (f === 'password' ? e.saved : has(e.saved))).length;
  root.innerHTML = `
    <section class="card bk-card rap">
      <div class="row-gap"><h2 class="eyebrow">${esc(t('root.ap.title'))}</h2><button type="button" class="help" data-tip="${esc(t('root.ap.sub_help'))}" aria-label="${esc(t('root.ap.sub_help'))}">?</button>${st}
        <span class="muted small mono">${esc(d.adapter)}${d.saved_ts ? ' · ' + esc(t('root.ap.saved_at', { t: fmtDateTime(d.saved_ts) })) : ''}</span>
        <span class="spacer"></span>
        <button type="button" id="rapReload" class="btn icon" title="${esc(t('root.ap.reload'))}" aria-label="${esc(t('root.ap.reload'))}">&#8635;</button></div>
      <p class="small muted">${esc(t('root.ap.sub'))}</p>
      ${dis ? `<div class="result weak">${esc(naText(d))}${d.reason ? `<div class="muted small mono">${esc(d.reason)}</div>` : ''}</div>` : ''}
      ${autoHtml(d)}${mismatchHtml(d)}${reapplyHtml(d)}
      ${d.error ? `<div class="result bad" title="${esc(d.error)}">${esc(d.error_code === 'BUSY_FOTA' ? codeText('BUSY_FOTA', d, d.error) : t('root.ap.read_err', { e: d.error }))}</div>` : ''}
      <h3 class="eyebrow">${esc(t('root.ap.h_softap'))}</h3>
      <div class="cfg-grid">${SOFTAP.map((f) => rowHtml(f, dis)).join('')}</div>
      <div id="rapCsa" class="result weak row-gap" hidden></div>
      <h3 class="eyebrow">${esc(t('root.ap.h_run'))}</h3>
      <div class="cfg-grid">${RUN.map((f) => rowHtml(f, dis)).join('')}</div>
      <div class="row-gap">
        <span id="rapCount" class="pill-mini warn" hidden></span>
        <span id="rapErr" class="small bad"></span>
        <span class="spacer"></span>
        <button type="button" id="rapForget" class="btn" data-need="admin"${savedN ? '' : ' disabled'} title="${esc(t('root.ap.forget_confirm'))}">${esc(t('root.ap.forget'))}</button>
        <button type="button" id="rapRevert" class="btn" disabled>${esc(t('cfg.revert'))}</button>
        <button type="button" id="rapApply" class="btn primary" data-need="admin" disabled>${esc(t('cfg.apply'))}</button>
      </div>
      <h3 class="eyebrow">${esc(t('root.ap.h_nvs'))}</h3>
      <p class="small muted">${esc(t('root.ap.nvs_sub'))}</p>
      <div class="row-gap">
        <button type="button" class="btn" data-cfgop="save" data-need="admin"${dis ? ' disabled' : ''} title="${esc(t('root.ap.nvs_tip.save'))}">${esc(t('root.ap.nvs.save'))}</button>
        <button type="button" class="btn" data-cfgop="load" data-need="admin"${dis ? ' disabled' : ''} title="${esc(t('root.ap.nvs_tip.load'))}">${esc(t('root.ap.nvs.load'))}</button>
        <button type="button" class="btn danger" data-cfgop="reset" data-need="admin"${dis ? ' disabled' : ''} title="${esc(t('root.ap.nvs_tip.reset'))}">${esc(t('root.ap.nvs.reset'))}</button>
      </div>
    </section>`;
  $('#rapReload', root).onclick = () => load();
  $('#rapRevert', root).onclick = () => render();
  $('#rapApply', root).onclick = apply;
  $('#rapForget', root).onclick = forget;
  const au = $('#rapAuto', root);
  if (au) au.onchange = () => setAuto(au.checked);
  $$('[data-cfgop]', root).forEach((b) => { b.onclick = () => cfgOp(b.dataset.cfgop); });
  csaOffer();
  const rs = $('#rapRestart', root);
  if (rs) rs.onclick = async () => { R.restartMode = 'softap'; await rootAction('restart'); load(); };
  $$('[data-f]', root).forEach((el) => {
    el.addEventListener(el.tagName === 'SELECT' || el.type === 'checkbox' ? 'change' : 'input', () => onEdit(el));
  });
}

function onEdit(el) {
  const f = el.dataset.f, p = el.dataset.p;
  const q = (x) => $(`[data-f="${f}"][data-p="${x}"]`, P.root);
  if (f === 'auth_ctrl' && p === 'enable') {
    ['slot', 'ti_min', 'ti_max', 'scale'].forEach((x) => { q(x).disabled = !el.checked; });
    el.closest('.switch').querySelector('.sw-txt').textContent = el.checked ? t('root.ap.on') : t('root.ap.off');
  }
  if (f === 'tx_power' && p === 'type') q('power').disabled = el.value === 'auto';
  if (f === 'bss_max_idle' && p === 'period') q('retry').disabled = !(+el.value > 0);
  if (f === 'presp' && p === 'mode') ['k', 'n'].forEach((x) => { q(x).disabled = el.value !== 'prob'; });
  if (f === 'country') refillFreq();
  if (f === 'freq' && p === 'ch') { const mm = $('.rap-manual', P.root); if (mm) mm.hidden = el.value !== 'custom'; }
  const ch = changes();
  const n = Object.keys(ch).length;
  $$('.cfg-row', P.root).forEach((row) => { row.classList.toggle('changed', row.dataset.row in ch); row.classList.remove('error'); });
  $('#rapCount', P.root).textContent = t('cfg.changes', { n });
  $('#rapCount', P.root).hidden = !n;
  $('#rapRevert', P.root).disabled = !n;
  $('#rapApply', P.root).disabled = !n || !P.d.supported;
  $('#rapErr', P.root).textContent = '';
  csaOffer();
}

/* the channel switch (POST /api/root/csa): with the SoftAP running, a frequency picked that the plan gives a switch
   number to - the root moves with its tree, associated, instead of a restart that drops every node */
function csaChan(freq) {
  const pc = planCountry((P.d.fields.country || {}).device);
  const c = pc && pc.channels.find((x) => x.freq === freq);
  return c && c.csa ? c : null;
}
function csaOffer() {
  const el = $('#rapCsa', P.root);
  if (!el) return;
  const cur = (P.d.fields.freq || {}).device;
  const f = $('[data-f="freq"]', P.root) ? readField('freq') : '';
  const c = P.d.supported && P.d.softap && f && f !== cur ? csaChan(f) : null;
  el.hidden = !c;
  if (!c) { el.innerHTML = ''; return; }
  el.innerHTML = `<span>${esc(t('root.ap.csa_offer', { from: cur, to: f }))}</span><span class="spacer"></span>
    <button type="button" id="rapCsaBtn" class="btn" data-need="admin">${esc(t('root.ap.csa_btn'))}</button>`;
  $('#rapCsaBtn', el).onclick = () => csa(f);
}
async function csa(freq) {
  let plan;
  try { plan = await api('/api/root/csa', { freq, dry_run: true }); } catch (e) { toast(errText(e), 6000); return; }
  let count = plan.count;
  const pr = ask({
    title: t('root.ap.csa_title', { from: plan.from, to: freq }),
    wide: true,
    html: `<p>${esc(t('root.ap.csa_body', { d: plan.depth }))}</p>
      <label class="field"><span>${esc(t('root.ap.csa_count'))}</span><input id="csaCount" class="ctl in mono sm" type="number" min="${CSA_MIN}" max="${CSA_MAX}" step="1" value="${plan.count}"></label>
      <p class="small muted">${esc(t('root.ap.csa_count_help'))}</p>
      ${(plan.warnings || []).map((w) => `<p class="small warn">${esc(w)}</p>`).join('')}
      <pre class="cmdlist">${esc(plan.command)}</pre>
      <p class="small warn">${esc(t('root.ap.csa_warn'))}</p>`,
    buttons: [{ label: t('common.cancel'), value: null, autofocus: true }, { label: t('root.ap.csa_btn'), value: 'ok', kind: 'danger-fill' }],
  });
  // the dialog's body is in place once ask() returns: the count typed is the one sent
  const cel = $('#csaCount');
  if (cel) cel.oninput = () => { count = +cel.value; };
  const v = await pr;
  if (v !== 'ok') return;
  try {
    const r = await api('/api/root/csa', { freq, count });
    toast(t('root.ap.csa_done', { to: freq, n: r.count }), 6000);
  } catch (e) { toast(errText(e), 6000); }
  load();
}

// the root's tree settings in its flash (POST /api/root/wsiocfg): save / load / reset - reset erases a node's saved
// ones on this module too, asked with that said
async function cfgOp(op) {
  const v = await ask({
    title: t('root.ap.nvs.' + op),
    html: `<p>${esc(t('root.ap.nvs_tip.' + op))}</p>${op === 'reset' ? `<p class="warn">${esc(t('root.ap.nvs_reset_warn'))}</p>` : ''}<pre class="cmdlist">AT+WSIOCFG="${op}"</pre>`,
    buttons: [{ label: t('common.cancel'), value: null, autofocus: true }, { label: t('root.ap.nvs.' + op), value: 'ok', kind: op === 'reset' ? 'danger-fill' : 'primary' }],
  });
  if (v !== 'ok') return;
  try {
    const r = await api('/api/root/wsiocfg', { op });
    toast(t('root.ap.nvs_done', { op: t('root.ap.nvs.' + op), n: r.keys ?? '?' }), 5000);
  } catch (e) { toast(errText(e), 6000); }
  load();
}

function markErrors(errs) {
  Object.entries(errs || {}).forEach(([f, msg]) => {
    const row = $(`.cfg-row[data-row="${f}"]`, P.root);
    if (row) { row.classList.add('error'); row.querySelector('.cfg-note').innerHTML = `<span class="bad">${esc(msg)}</span>`; }
  });
  $('#rapErr', P.root).textContent = errs && Object.keys(errs).length ? t('cfg.n_errors', { n: Object.keys(errs).length }) : '';
}

async function apply() {
  const ch = changes();
  if (!Object.keys(ch).length) return;
  let plan;
  try { plan = await api('/api/root/settings', { changes: ch, dry_run: true }); }
  catch (e) { if (e.body && e.body.errors) markErrors(e.body.errors); else toast(errText(e), 5000); return; }
  const now = plan.plan.filter((p) => p.commands.length);
  const later = plan.plan.filter((p) => !p.commands.length);
  const v = await ask({
    title: t('root.ap.apply_title', { n: plan.plan.length }),
    wide: true,
    html: `${now.length ? `<div class="dlg-label">${esc(t('root.ap.send_now'))}</div><pre class="cmdlist">${esc(now.map((p) => p.commands.join('\n')).join('\n'))}</pre>` : ''}
      ${later.length ? `<div class="dlg-label">${esc(t('root.ap.saved_only'))}</div><ul class="warnlist">${later.map((p) => `<li><span class="mono">${esc(p.field)}</span> = ${esc(p.field === 'password' ? '••••' : show(p.field, p.value))}</li>`).join('')}</ul>` : ''}
      ${plan.ap_up === false ? `<p class="small warn">${esc(t('root.ap.deferred_note'))}</p>` : ''}`,
    buttons: [{ label: t('common.cancel'), value: null }, { label: t('cfg.apply'), value: 'ok', kind: 'primary', autofocus: true }],
  });
  if (v !== 'ok') return;
  $('#rapApply', P.root).disabled = true;
  let res, failed = null;
  try { res = await api('/api/root/settings', { changes: ch }); } catch (e) { res = e.body || {}; failed = errText(e); }
  const results = res.results || [];
  const restart = !!res.restart_needed && (res.saved || []).length && P.d.supported;
  const btns = restart
    ? [{ label: t('root.ap.later'), value: null }, { label: t('root.ap.restart_now'), value: 'restart', kind: 'danger-fill' }]
    : [{ label: t('common.close'), value: null, autofocus: true }];
  const r = await ask({
    title: failed ? t('root.ap.apply_failed') : t('root.ap.applied'),
    wide: true,
    html: `${failed ? `<p class="bad">${esc(failed)}</p>` : ''}
      ${results.length ? `<ul class="reslist">${results.map((x) => `<li class="${x.ok ? 'good' : 'bad'}"><span>${x.ok ? '✓' : '✗'}</span><span class="mono">${esc(x.cmd)}</span>${x.error ? `<span class="bad">${esc(x.error)}</span>` : ''}</li>`).join('')}</ul>` : ''}
      ${(res.saved || []).length ? `<p class="small">${esc(t('root.ap.saved_list', { f: res.saved.join(', ') }))}</p>` : ''}
      ${restart ? `<p class="small warn">${esc(t('root.ap.restart_q'))}</p>` : ''}`,
    buttons: btns,
  });
  await load();
  if (r === 'restart') { R.restartMode = 'softap'; await rootAction('restart'); load(); }
}

async function forget() {
  const v = await ask({
    title: t('root.ap.forget'),
    html: `<p>${esc(t('root.ap.forget_confirm'))}</p>`,
    buttons: [{ label: t('common.cancel'), value: null, autofocus: true }, { label: t('root.ap.forget'), value: 'ok', kind: 'danger-fill' }],
  });
  if (v !== 'ok') return;
  try { const j = await api('/api/root/settings', { forget: 'all' }); toast(t('root.ap.forgot', { n: (j.forgot || []).length })); }
  catch (e) { toast(errText(e), 5000); }
  load();
}

async function load() {
  if (P.loading) return;
  P.loading = true;
  if (!P.plan) { try { P.plan = await api('/api/root/channels'); } catch (e) { P.plan = { countries: [] }; } }
  try { P.d = await api('/api/root/settings'); } catch (e) { P.d = null; if (P.root) P.root.innerHTML = `<div class="result bad">${esc(errText(e))}</div>`; }
  P.loading = false;
  render();
}

export function renderRootApPane(root) {
  P.root = root;
  root.innerHTML = `<p class="muted">${esc(t('root.ap.reading'))}</p>`;
  load();
}
