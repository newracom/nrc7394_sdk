/* Settings -> Audit (admin): GET /api/audit (canopy/audit.py) - who changed what, newest first, with filters (dates,
   user, action), Load more and Export CSV. */
import { $, $$, api, esc, fmtDateTime } from './core.js';
import { t, errText } from './i18n.js';

const A = { root: null, rows: [], next: null, f: { from: '', to: '', user: '', action: '' }, actions: [], info: null };

function query(extra) {
  const p = new URLSearchParams();
  if (A.f.from) p.set('from', String(new Date(A.f.from + 'T00:00:00').getTime() / 1000));
  if (A.f.to) p.set('to', String(new Date(A.f.to + 'T23:59:59').getTime() / 1000));
  if (A.f.user) p.set('user', A.f.user);
  if (A.f.action) p.set('action', A.f.action);
  Object.entries(extra || {}).forEach(([k, v]) => p.set(k, v));
  return p.toString();
}

async function load(more) {
  let j;
  try { j = await api('/api/audit?' + query({ limit: 200, cursor: more ? A.next || 0 : 0 })); }
  catch (e) { $('#auBody', A.root).innerHTML = `<tr><td colspan="7" class="bad">${esc(errText(e))}</td></tr>`; return; }
  A.rows = more ? A.rows.concat(j.records) : j.records;
  A.next = j.next;
  A.info = j;
  if (!A.actions.length && j.actions) {
    A.actions = j.actions;
    $('#auAction', A.root).innerHTML = `<option value="">${esc(t('audit.all'))}</option>` + j.actions.map((a) => `<option value="${esc(a)}"${a === A.f.action ? ' selected' : ''}>${esc(a)}</option>`).join('');
  }
  renderRows();
}

function renderRows() {
  const st = (r) => `<span class="pill-mini ${r.status < 300 ? 'good' : r.status < 500 ? 'warn' : ''}" title="${esc(r.code || '')}">${r.status}${r.code ? ' ' + esc(r.code) : ''}</span>`;
  $('#auBody', A.root).innerHTML = A.rows.length ? A.rows.map((r) => `<tr>
    <td class="mono">${esc(fmtDateTime(r.ts))}</td><td class="mono">${esc(r.user || '—')}</td><td class="mono muted">${esc(r.ip || '')}</td>
    <td class="mono">${esc(r.action)}</td><td class="mono">${esc(r.target || '')}</td><td>${st(r)}</td>
    <td class="mono small au-sum" title="${esc(r.summary || '')}">${esc(r.summary || '')}</td></tr>`).join('')
    : `<tr><td colspan="7" class="muted">${esc(t('audit.none'))}</td></tr>`;
  $('#auMore', A.root).hidden = A.next === null || A.next === undefined;
  $('#auCsv', A.root).href = '/api/audit?' + query({ format: 'csv' });
  const i = A.info || {};
  $('#auInfo', A.root).textContent = t('audit.store', { n: i.files || 0, mb: ((i.bytes || 0) / 1048576).toFixed(2), m: i.keep_months, max: i.max_mb }) + (i.error ? ' · ' + i.error : '');
}

export function renderAudit(root) {
  A.root = root;
  root.innerHTML = `
    <div class="evfilters au-filters">
      <label class="field sm"><span>${esc(t('replay.from'))}</span><input id="auFrom" type="date" class="ctl sm" value="${esc(A.f.from)}"></label>
      <label class="field sm"><span>${esc(t('replay.to'))}</span><input id="auTo" type="date" class="ctl sm" value="${esc(A.f.to)}"></label>
      <label class="field sm"><span>${esc(t('auth.user'))}</span><input id="auUser" class="ctl sm" maxlength="32" value="${esc(A.f.user)}" autocomplete="off"></label>
      <label class="field sm"><span>${esc(t('audit.action'))}</span><select id="auAction" class="ctl sm"><option value="">${esc(t('audit.all'))}</option></select></label>
      <span class="spacer"></span>
      <button type="button" class="help tip-left" data-tip="${esc(t('audit.help'))}" aria-label="${esc(t('audit.help'))}">?</button>
      <a id="auCsv" class="btn sm" href="#" download="canopy-audit.csv">${esc(t('evc.csv'))}</a>
    </div>
    <div class="card flush au-wrap"><table class="data compact au-table"><thead><tr>
      <th>${esc(t('col.time'))}</th><th>${esc(t('auth.user'))}</th><th>IP</th><th>${esc(t('audit.action'))}</th><th>${esc(t('audit.target'))}</th><th>${esc(t('audit.result'))}</th><th>${esc(t('audit.summary'))}</th>
    </tr></thead><tbody id="auBody"></tbody></table></div>
    <div class="row-gap"><span id="auInfo" class="muted small"></span><span class="spacer"></span><button type="button" id="auMore" class="btn sm" hidden>${esc(t('hist.more'))}</button></div>`;
  A.actions = [];
  const set = (k, el) => { A.f[k] = el.value.trim(); load(false); };
  $('#auFrom', root).onchange = (e) => set('from', e.target);
  $('#auTo', root).onchange = (e) => set('to', e.target);
  $('#auAction', root).onchange = (e) => set('action', e.target);
  let tm = null;
  $('#auUser', root).oninput = (e) => { clearTimeout(tm); tm = setTimeout(() => set('user', e.target), 300); };
  $('#auMore', root).onclick = () => load(true);
  $$('th', root).forEach((th) => { th.style.cursor = 'default'; });
  load(false);
}
