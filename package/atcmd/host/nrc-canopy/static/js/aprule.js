/* Settings -> Relay MAC (GET / POST /api/aprule, canopy/aprule.py): how a relay's SoftAP MAC (the parent its
   children report) relates to its STA MAC (the node), so a child hangs under the relay instead of an unknown
   "? cd:cf:74" placeholder. The rule in force, a form, and before saving a preview of what it places. */
import { $, api, esc, toast, emit } from './core.js';
import { t, errText } from './i18n.js';
import { ask } from './dialog.js';

const A = { root: null, d: null, preview: null };
const KIND = { offset: 'aprule.k.offset', xor: 'aprule.k.xor', la: 'aprule.k.la', none: 'aprule.k.none' };

function valueText(r) {
  if (!r) return '';
  if (r.kind === 'offset') return (r.value > 0 ? '+' : '') + r.value;
  if (r.kind === 'xor') return '0x' + Number(r.value).toString(16).padStart(2, '0');
  return '';
}
function ruleText(r) {
  if (!r || r.kind === 'none') return t('aprule.k.none');
  if (r.kind === 'offset') return t('aprule.t.offset', { n: valueText(r) });
  if (r.kind === 'xor') return t('aprule.t.xor', { x: valueText(r) });
  return t('aprule.t.la');
}

function matchesHtml(p) {
  if (!p) return '';
  const rows = (p.merged || []).map((m) => `<tr><td class="mono">${esc(m.ap)}</td><td>→</td><td class="mono">${esc(m.sta)}</td><td>${esc(m.label)}</td><td class="num">${m.children}</td><td class="good">${esc(t('aprule.merged'))}</td></tr>`)
    .concat((p.unknown || []).map((m) => `<tr><td class="mono">${esc(m.ap)}</td><td>→</td><td class="mono muted">${esc(m.sta || '—')}</td><td class="muted">${esc(m.label)}</td><td class="num">${m.children}</td><td class="muted">${esc(t('aprule.unknown'))}</td></tr>`));
  if (!rows.length) return `<p class="small muted">${esc(t('aprule.no_parents'))}</p>`;
  return `<table class="data compact"><thead><tr><th>${esc(t('aprule.col.ap'))}</th><th></th><th>${esc(t('aprule.col.sta'))}</th><th>${esc(t('aprule.col.node'))}</th><th class="num">${esc(t('aprule.col.children'))}</th><th></th></tr></thead><tbody>${rows.join('')}</tbody></table>
    <p class="small muted">${esc(t('aprule.summary', { m: (p.merged || []).length, u: (p.unknown || []).length }))}</p>`;
}

function formRule() {
  const kind = $('#arKind', A.root).value;
  const raw = $('#arValue', A.root).value.trim();
  return kind === 'offset' || kind === 'xor' ? { kind, value: raw } : { kind };
}

function render() {
  const root = A.root; if (!root || !root.isConnected || !A.d) return;
  const d = A.d, r = d.rule || {};
  const f = (A.preview && A.preview.rule) || r;          // the form: the rule previewed, else the one in force
  root.innerHTML = `
    <section class="card bk-card">
      <div class="row-gap"><h2 class="eyebrow">${esc(t('aprule.title'))}</h2>
        <span class="pill-mini ${d.saved ? 'good' : 'idle'}">${esc(t('aprule.active', { r: ruleText(r) }))}${d.saved ? '' : ' · ' + esc(t('aprule.default'))}</span>
        <span class="spacer"></span>
        <button type="button" class="help tip-left" data-tip="${esc(t('aprule.help'))}" aria-label="${esc(t('aprule.help'))}">?</button></div>
      <p class="small muted">${esc(t('aprule.sub'))}</p>
      <div class="fota-row">
        <label class="field sm"><span>${esc(t('aprule.kind'))}</span><select id="arKind" class="ctl sm">${Object.keys(KIND).map((k) => `<option value="${k}"${k === f.kind ? ' selected' : ''}>${esc(t(KIND[k]))}</option>`).join('')}</select></label>
        <label class="field sm"><span>${esc(t('aprule.value'))}</span><input id="arValue" class="ctl sm mono" size="6" value="${esc(valueText(f))}"></label>
        <span class="spacer"></span>
        <button type="button" id="arPreview" class="btn" data-need="operator">${esc(t('aprule.preview'))}</button>
        <button type="button" id="arReset" class="btn" data-need="admin"${d.saved ? '' : ' disabled'}>${esc(t('aprule.reset'))}</button>
        <button type="button" id="arSave" class="btn primary" data-need="admin">${esc(t('aprule.save'))}</button>
      </div>
      <div id="arErr" class="small bad"></div>
      <h3 class="eyebrow">${esc(A.preview ? t('aprule.h_preview', { r: ruleText(A.preview.rule) }) : t('aprule.h_now'))}</h3>
      <div id="arMatches">${matchesHtml(A.preview || d)}</div>
    </section>`;
  const sync = () => { const k = $('#arKind', root).value; $('#arValue', root).disabled = !(k === 'offset' || k === 'xor'); };
  sync();
  $('#arKind', root).onchange = () => {
    const k = $('#arKind', root).value;
    if (k === 'offset' && !/^[+-]?\d+$/.test($('#arValue', root).value.trim())) $('#arValue', root).value = '+1';
    if (k === 'xor' && !/^(0x)?[0-9a-f]+$/i.test($('#arValue', root).value.trim())) $('#arValue', root).value = '0x01';
    sync();
  };
  $('#arPreview', root).onclick = preview;
  $('#arSave', root).onclick = save;
  $('#arReset', root).onclick = reset;
}

async function preview() {
  $('#arErr', A.root).textContent = '';
  try { A.preview = await api('/api/aprule', { rule: formRule(), dry_run: true }); }
  catch (e) { $('#arErr', A.root).textContent = errText(e); return; }
  render();
}
async function save() {
  let p;
  try { p = await api('/api/aprule', { rule: formRule(), dry_run: true }); }
  catch (e) { $('#arErr', A.root).textContent = errText(e); return; }
  const v = await ask({
    title: t('aprule.save_title', { r: ruleText(p.rule) }), wide: true, html: matchesHtml(p),
    buttons: [{ label: t('common.cancel'), value: null }, { label: t('aprule.save'), value: 'ok', kind: 'primary', autofocus: true }],
  });
  if (v !== 'ok') return;
  try { await api('/api/aprule', { rule: p.rule }); toast(t('aprule.saved', { r: ruleText(p.rule), n: (p.merged || []).length })); }
  catch (e) { toast(errText(e), 5000); return; }
  A.preview = null;
  emit('conn-poll');
  load();
}
async function reset() {
  try { await api('/api/aprule', { reset: true }); } catch (e) { toast(errText(e), 5000); return; }
  A.preview = null;
  load();
}
async function load() {
  try { A.d = await api('/api/aprule'); } catch (e) { if (A.root) A.root.innerHTML = `<div class="result bad">${esc(errText(e))}</div>`; return; }
  render();
}

export function renderApRulePane(root) {
  A.root = root; A.preview = null;
  root.innerHTML = '…';
  load();
}
