/* Sites (#/sites) and the site picker in the navigation: other roots' Canopy listed by this one (GET /api/sites; the
   config's [sites] and the ones added here), a card each with its numbers (GET /api/sites/<name>/summary, kept 30 s
   there), and Open: every view then talks to that site through /api/sites/<name>/api/... (core.js apiUrl; the
   choice is kept in this browser and the page starts over on it). */
import { $, $$, S, on, api, apiUrl, esc, toast, fmtAge } from './core.js';
import { t, errText } from './i18n.js';
import { ask } from './dialog.js';
import { can } from './auth.js';

const ST = { list: [], sums: {}, timer: null };

export function setSite(name) {
  try { localStorage.setItem('canopy-site', name || ''); } catch (e) { /* storage blocked: this page only */ }
  location.hash = '#/map';
  location.reload();
}

function renderPicker() {
  const sel = $('#siteSel');
  const others = ST.list.filter((s) => s.name !== 'local');
  $('#navSite').hidden = !others.length && !S.site;
  sel.innerHTML = ST.list.map((s) => `<option value="${s.name === 'local' ? '' : esc(s.name)}"${(s.name === 'local' ? '' : s.name) === S.site ? ' selected' : ''}>${esc(s.name === 'local' ? t('site.local') : s.name)}</option>`).join('');
  sel.onchange = () => setSite(sel.value);
  document.body.dataset.site = S.site || '';
  $('#navSite').title = S.site ? t('site.viewing', { s: S.site }) : t('site.label');
}

async function loadList() {
  try { ST.list = (await api('/api/sites')).sites || []; } catch (e) { ST.list = [{ name: 'local', from: 'local' }]; }
}

// ---------------------------------------------------------------- the view
function kpi(label, value, cls) { return `<div class="st-kpi"><span class="st-kl">${esc(label)}</span><span class="st-kv ${cls || ''}">${value}</span></div>`; }
function card(s) {
  const m = ST.sums[s.name];
  const cur = (s.name === 'local' ? '' : s.name) === (S.site || '');
  let body;
  if (!m) body = `<div class="muted small">…</div>`;
  else if (!m.ok) body = `<div class="st-status"><span class="dot bad" aria-hidden="true"></span><span class="bad">${esc(t('site.down'))}</span> <span class="muted small mono" title="${esc(m.error || '')}">${esc(m.error || m.code || '')}</span></div>`;
  else {
    const f = m.fota;
    body = `<div class="st-status"><span class="dot ${m.connected ? 'good' : 'weak'}" aria-hidden="true"></span><span>${esc(m.connected ? t('site.root_up', { a: m.adapter || '?' }) : t('site.root_down', { a: m.adapter || '—' }))}</span>
        <span class="spacer"></span><span class="muted small" title="${esc(t('site.age_title'))}">${s.name === 'local' ? '' : esc(t('site.age', { ms: m.ms, a: fmtAge(m.age_s) }))}</span></div>
      <div class="st-kpis">
        ${kpi(t('site.k.online'), `${m.online}<span class="u">/ ${m.total === null || m.total === undefined ? '—' : m.total}</span>`, 'online')}
        ${kpi(t('site.k.stale'), m.stale, m.stale ? 'stale' : '')}
        ${kpi(t('site.k.gone'), m.gone, m.gone ? 'disc' : '')}
        ${kpi(t('site.k.fota'), f ? esc(t('chain.state.' + (f.state || 'idle'))) + (f.state === 'running' && f.step ? `<span class="u">${esc(f.step)}</span>` : '') : '—', f && f.state === 'running' ? 'active' : f && f.state === 'failed' ? 'disc' : '')}
        ${kpi(t('site.k.unread'), m.unread === null || m.unread === undefined ? '—' : m.unread, m.unread ? (m.top === 'error' || m.top === 'critical' ? 'disc' : m.top === 'warning' ? 'stale' : 'accent') : '')}
      </div>`;
  }
  const admin = can('admin') && s.from === 'ui';
  return `<section class="card st-card${cur ? ' cur' : ''}" data-site="${esc(s.name)}">
    <div class="row-gap"><h2 class="st-name">${esc(s.name === 'local' ? t('site.local') : s.name)}</h2>
      <span class="pill-mini idle">${esc(t('site.from.' + s.from))}</span>${cur ? `<span class="pill-mini good">${esc(t('site.current'))}</span>` : ''}
      <span class="spacer"></span>
      ${admin ? `<button type="button" class="btn xs" data-site-edit="${esc(s.name)}">${esc(t('site.edit'))}</button><button type="button" class="btn xs icon danger" data-site-edit="${esc(s.name)}" data-rm="1" aria-label="${esc(t('site.remove'))}" title="${esc(t('site.remove'))}">&times;</button>` : ''}</div>
    <div class="mono muted small st-url">${esc(s.url || location.host)}${s.note ? ' · ' + esc(s.note) : ''}</div>
    ${body}
    <div class="row-gap"><span class="spacer"></span><button type="button" class="btn sm" data-open="${esc(s.name === 'local' ? '' : s.name)}"${cur ? ' disabled' : ''}>${esc(cur ? t('site.current') : t('site.open'))}</button></div>
  </section>`;
}
function renderView() {
  $('#stCards').innerHTML = ST.list.map(card).join('');
  $('#stNow').textContent = S.site ? t('site.viewing', { s: S.site }) : t('site.viewing_local');
  $$('#stCards [data-open]').forEach((b) => { b.onclick = () => setSite(b.dataset.open); });
  $$('#stCards [data-site-edit]').forEach((b) => { b.onclick = () => (b.dataset.rm ? remove(b.dataset.siteEdit) : edit(ST.list.find((s) => s.name === b.dataset.siteEdit))); });
  $('#stAdd').hidden = !can('admin');
}
async function loadSums(refresh) {
  await Promise.all(ST.list.map(async (s) => {
    try { ST.sums[s.name] = await api(`/api/sites/${encodeURIComponent(s.name)}/summary${refresh ? '?refresh=1' : ''}`); }
    catch (e) { ST.sums[s.name] = { ok: false, error: errText(e) }; }
    if (S.route === 'sites') renderView();
  }));
}
async function loadView(refresh) {
  await loadList();
  renderPicker(); renderView();
  await loadSums(refresh);
  clearTimeout(ST.timer);
  ST.timer = setTimeout(() => { if (S.route === 'sites') loadView(false); }, 30000);
}

async function edit(s) {
  const isNew = !s;
  const v = await ask({
    title: isNew ? t('site.add') : t('site.edit_title', { s: s.name }),
    html: `<label class="stack">${esc(t('site.f.name'))}<input id="sfName" class="ctl" maxlength="32" pattern="[A-Za-z0-9_][A-Za-z0-9_.\\-]{0,31}" value="${esc(s ? s.name : '')}"${isNew ? '' : ' readonly'} autocomplete="off"></label>
      <label class="stack">${esc(t('site.f.url'))}<input id="sfUrl" class="ctl mono" placeholder="http://192.168.1.50:8090" value="${esc(s ? s.url : '')}" autocomplete="off" spellcheck="false"></label>
      <label class="stack">${esc(t('site.f.token'))}<input id="sfTok" class="ctl mono" type="password" autocomplete="off" placeholder="${esc(s && s.token_set ? t('site.token_kept') : t('site.token_none'))}"></label>
      <p class="small muted">${esc(t('site.token_help'))}</p>
      <label class="stack">${esc(t('site.f.note'))}<input id="sfNote" class="ctl" maxlength="200" value="${esc(s ? s.note || '' : '')}"></label>`,
    buttons: [{ label: t('common.cancel'), value: null }, { label: t('cfg.save'), value: 'ok', kind: 'primary' }],
  });
  if (v !== 'ok') return;
  const name = $('#sfName').value.trim(), tok = $('#sfTok').value;
  const body = { url: $('#sfUrl').value.trim(), note: $('#sfNote').value };
  if (tok || isNew) body.token = tok;
  try { await api('/api/sites/' + encodeURIComponent(name), body); toast(t('site.saved', { s: name })); } catch (e) { toast(errText(e), 5000); }
  loadView(true);
}
async function remove(name) {
  const v = await ask({ title: t('site.remove_q', { s: name }), buttons: [{ label: t('common.cancel'), value: null, autofocus: true }, { label: t('site.remove'), value: 'ok', kind: 'danger-fill' }] });
  if (v !== 'ok') return;
  try { await api('/api/sites/' + encodeURIComponent(name), undefined, 'DELETE'); toast(t('site.removed', { s: name })); } catch (e) { toast(errText(e), 5000); }
  if (S.site === name) { setSite(''); return; }
  loadView(false);
}

export async function initSites() {
  await loadList();
  if (S.site && !ST.list.some((s) => s.name === S.site)) { toast(t('site.gone', { s: S.site })); setSite(''); return; }
  renderPicker();
  // the page's own download links follow the site too
  $$('a[href^="/api/"]').forEach((a) => { a.setAttribute('href', apiUrl(a.getAttribute('href'))); });
  $('#stRefresh').onclick = () => loadView(true);
  $('#stAdd').onclick = () => edit(null);
  on('route', (r) => { if (r === 'sites') loadView(false); });
  on('lang', () => { renderPicker(); if (S.route === 'sites') renderView(); });
}
