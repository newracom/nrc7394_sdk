/* Login and roles (GET /api/auth, POST /api/auth/{login,logout,setup,password}; canopy/auth.py). [auth] mode = none:
   nothing shows, every control works. basic: the login form (the first run: the admin password) before anything
   else, the user chip in the navigation (password, log out), controls the role may not use marked data-need and
   refused here (the server refuses them anyway, 403 FORBIDDEN), and Settings -> Users for an admin. */
import { $, $$, S, on, api, esc, toast, fmtDateTime } from './core.js';
import { t, getLang, setLang, errText } from './i18n.js';
import { ask } from './dialog.js';

export const AUTH = { mode: 'none', user: null, role: 'admin', setup: false, setup_token: false, password_min: 8 };
const RANK = { viewer: 0, operator: 1, admin: 2 };
export const can = (need) => (RANK[AUTH.role] === undefined ? -1 : RANK[AUTH.role]) >= RANK[need];

// what each control needs (the rest: viewer); file inputs are disabled, their label buttons marked
const NEED = {
  admin: ['#cfgApply', '#profSave', '#profDel', '[data-root-action]', '#ifConnect', '#ifDisconnect', '#ifSpi', '#chStart',
    '#chAbort', '#chSkip', '#fwFile', '#fwDrop', '#fwTable [data-del]', '#nlFile', '#wlFile', '#consoleSend', '#consoleLine',
    '#alAdd', '#smSave', '[data-edit]', '#cfgRows [data-del]', '[data-site-edit]', '#stAdd'],
  operator: ['[data-cmd]', '#sdSend', '#sdPreview', '#sdRetry', '#pollApply', '#pollNow', '#dLblSave', '#dLblClear',
    '#dfSave', '#dfSnaps [data-del]', '#flAdd', '#flImg', '#flEdit', '#flDel', '#flCsvIn', '#evReadAll', '#plSend',
    '#dgPing', '[data-test]', '#dToSend', '#dToFota', '#dMcsSet', '#mcsAllApply', '#mcsAllStop'],
};

function tag() {
  Object.entries(NEED).forEach(([need, sels]) => sels.forEach((sel) => $$(sel).forEach((el) => {
    if (!el.dataset.need) el.dataset.need = need;
    if (el.type === 'file') { const l = el.closest('label'); if (l && !l.dataset.need) l.dataset.need = need; }
  })));
}
function lock() {
  $$('[data-need]').forEach((el) => {
    const ok = can(el.dataset.need);
    el.classList.toggle('role-locked', !ok);
    if (el.type === 'file') el.disabled = !ok;
    if (!ok) {
      if (!('roleTitle' in el.dataset)) el.dataset.roleTitle = el.title || '';
      el.title = t('auth.need_' + el.dataset.need);
    } else if ('roleTitle' in el.dataset) { el.title = el.dataset.roleTitle; delete el.dataset.roleTitle; }
  });
}
let pending = 0;
function relock() {
  if (pending || AUTH.mode === 'none') return;
  pending = setTimeout(() => { pending = 0; tag(); lock(); }, 120);
}
export function applyRole() {
  document.body.dataset.role = AUTH.role || 'viewer';
  document.body.dataset.auth = AUTH.mode;
  tag(); lock();
  renderUserChip();
}

// ---------------------------------------------------------------- the login form
function showLogin(kind) {
  const setup = kind === 'setup';
  $('#login').hidden = false;
  $('#loginTitle').textContent = t(setup ? 'auth.setup_title' : 'auth.login_title');
  $('#loginSub').textContent = setup ? t('auth.setup_sub', { n: AUTH.password_min }) : kind === 'expired' ? t('auth.expired') : t('auth.login_sub');
  $('#loginPw2Wrap').hidden = !setup;
  // the first admin from another computer: the one-time token of the service's journal (canopy/auth.py)
  $('#loginTokWrap').hidden = !(setup && AUTH.setup_token);
  $('#loginUser').value = setup ? 'admin' : ($('#loginUser').value || '');
  $('#loginUser').readOnly = setup;
  $('#loginPw').autocomplete = setup ? 'new-password' : 'current-password';
  $('#loginBtn').textContent = t(setup ? 'auth.setup_btn' : 'auth.login_btn');
  $('#loginErr').hidden = true;
  $('#loginLang').textContent = getLang() === 'ko' ? 'ENG' : 'KOR';
  setTimeout(() => (setup || $('#loginUser').value ? $('#loginPw') : $('#loginUser')).focus(), 30);
}
function loginOnce(kind) {
  showLogin(kind);
  return new Promise((resolve) => {
    $('#loginForm').onsubmit = async (e) => {
      e.preventDefault();
      const setup = !$('#loginPw2Wrap').hidden;
      const user = $('#loginUser').value.trim(), pw = $('#loginPw').value;
      const err = (m) => { $('#loginErr').hidden = false; $('#loginErr').textContent = m; };
      if (setup && pw !== $('#loginPw2').value) { err(t('auth.mismatch')); return; }
      $('#loginBtn').disabled = true;
      try {
        const body = { user, password: pw };
        if (setup && !$('#loginTokWrap').hidden) body.token = $('#loginTok').value.trim();
        const j = await api(setup ? '/api/auth/setup' : '/api/auth/login', body);
        Object.assign(AUTH, j);
        $('#login').hidden = true; $('#loginPw').value = ''; $('#loginPw2').value = ''; $('#loginTok').value = '';
        resolve();
      } catch (ex) { err(ex.code === 'UNAUTHORIZED' ? t('auth.wrong') : errText(ex)); }
      $('#loginBtn').disabled = false;
    };
  });
}

// ---------------------------------------------------------------- the user chip (navigation)
function renderUserChip() {
  const on2 = AUTH.mode !== 'none' && !!AUTH.user;
  $('#navUser').hidden = !on2;
  if (!on2) return;
  $('#navUserName').textContent = AUTH.user;
  $('#navUserRole').textContent = t('auth.role.' + AUTH.role);
  $('#navUser').title = t('auth.chip_title', { u: AUTH.user, r: t('auth.role.' + AUTH.role) });
}
async function userMenu() {
  const v = await ask({
    title: AUTH.user,
    html: `<div class="kvgrid"><span>${esc(t('auth.role_lbl'))}</span><span>${esc(t('auth.role.' + AUTH.role))}</span>
      <span>${esc(t('auth.until'))}</span><span class="mono">${esc(fmtDateTime(AUTH.expires))}</span></div>
      <div class="dlg-label">${esc(t('auth.change_pw'))}</div>
      <label class="stack">${esc(t('auth.old_pw'))}<input id="upOld" type="password" class="ctl" autocomplete="current-password"></label>
      <label class="stack">${esc(t('auth.new_pw', { n: AUTH.password_min }))}<input id="upNew" type="password" class="ctl" autocomplete="new-password" minlength="${AUTH.password_min}"></label>`,
    buttons: [{ label: t('common.cancel'), value: null }, { label: t('auth.change_pw'), value: 'pw' }, { label: t('auth.logout'), value: 'out', kind: 'primary' }],
  });
  if (v === 'pw') {
    try { await api('/api/auth/password', { old: $('#upOld').value, new: $('#upNew').value }); toast(t('auth.pw_changed')); }
    catch (e) { toast(e.code === 'UNAUTHORIZED' ? t('auth.wrong_old') : errText(e), 5000); }
  } else if (v === 'out') {
    try { await api('/api/auth/logout', {}); } catch (e) { /* gone anyway */ }
    location.reload();
  }
}

// ---------------------------------------------------------------- Settings -> Users (admin)
const U = { root: null, doc: null };
export async function renderUsers(root) {
  U.root = root || U.root;
  try { U.doc = await api('/api/users'); } catch (e) { U.root.innerHTML = `<div class="result bad">${esc(errText(e))}</div>`; return; }
  const d = U.doc;
  const roleSel = (cur, id) => `<select class="ctl sm" ${id ? `id="${id}"` : ''} data-role-of="${esc(cur.name || '')}">${d.roles.map((r) => `<option value="${r}"${r === cur.role ? ' selected' : ''}>${esc(t('auth.role.' + r))}</option>`).join('')}</select>`;
  U.root.innerHTML = `
    ${d.mode === 'none' ? `<div class="result weak">${esc(t('auth.mode_none'))}</div>` : ''}
    <div class="row-gap al-head"><span class="muted small">${esc(t('auth.users_sub', { f: d.file }))}</span><span class="spacer"></span><button type="button" class="help tip-left" data-tip="${esc(t('auth.roles_help'))}" aria-label="${esc(t('auth.roles_help'))}">?</button></div>
    <div class="card flush"><table class="data compact us-table"><thead><tr><th>${esc(t('auth.user'))}</th><th>${esc(t('auth.role_lbl'))}</th><th>${esc(t('auth.tokens'))}</th><th>${esc(t('col.updated'))}</th><th></th></tr></thead><tbody>
    ${d.users.map((u) => `<tr data-u="${esc(u.name)}"><td class="mono">${esc(u.name)}${u.name === AUTH.user ? ` <span class="pill-mini idle">${esc(t('auth.you'))}</span>` : ''}</td>
      <td>${roleSel(u)}</td>
      <td>${u.tokens.map((k) => `<span class="chip" title="${esc(k.note || '')} · ${esc(fmtDateTime(k.created))}">${esc(k.id)} <button type="button" class="chip-x" data-revoke="${esc(k.id)}" aria-label="${esc(t('auth.revoke'))}">&times;</button></span>`).join(' ')}</td>
      <td class="muted small">${esc(fmtDateTime(u.updated))}</td>
      <td class="al-btns"><button type="button" class="btn xs" data-pw>${esc(t('auth.set_pw'))}</button><button type="button" class="btn xs" data-tok>${esc(t('auth.new_token'))}</button><button type="button" class="btn xs icon danger" data-rm aria-label="${esc(t('auth.remove'))}" title="${esc(t('auth.remove'))}"${u.name === AUTH.user ? ' disabled' : ''}>&times;</button></td></tr>`).join('')}
    </tbody></table></div>
    <form id="usAddForm" class="card fota-row us-add">
      <span class="eyebrow">${esc(t('auth.add_user'))}</span>
      <label class="field sm"><span>${esc(t('auth.user'))}</span><input id="usName" class="ctl sm" maxlength="32" pattern="[A-Za-z0-9_.\\-]{1,32}" autocomplete="off" required></label>
      <label class="field sm"><span>${esc(t('auth.role_lbl'))}</span>${roleSel({ role: 'viewer' }, 'usRole')}</label>
      <label class="field sm"><span>${esc(t('auth.password'))}</span><input id="usPw" type="password" class="ctl sm" minlength="${d.password_min}" autocomplete="new-password" required></label>
      <span class="spacer"></span><button type="submit" class="btn primary sm">${esc(t('auth.add'))}</button>
    </form>`;
  const row = (el) => el.closest('tr').dataset.u;
  $$('[data-role-of]', U.root).forEach((s) => {
    if (!s.dataset.roleOf) return;
    s.onchange = () => save(s.dataset.roleOf, { role: s.value }, t('auth.role_changed', { u: s.dataset.roleOf }));
  });
  $$('[data-pw]', U.root).forEach((b) => { b.onclick = async () => {
    const u = row(b);
    const v = await ask({ title: t('auth.set_pw_for', { u }), html: `<label class="stack">${esc(t('auth.new_pw', { n: d.password_min }))}<input id="usSetPw" type="password" class="ctl" autocomplete="new-password"></label>`,
      buttons: [{ label: t('common.cancel'), value: null }, { label: t('auth.set_pw'), value: 'ok', kind: 'primary' }] });
    if (v === 'ok') save(u, { password: $('#usSetPw').value }, t('auth.pw_changed'));
  }; });
  $$('[data-tok]', U.root).forEach((b) => { b.onclick = async () => {
    const u = row(b);
    const v = await ask({ title: t('auth.new_token_for', { u }), html: `<p class="small muted">${esc(t('auth.token_help'))}</p><label class="stack">${esc(t('auth.token_note'))}<input id="usTokNote" class="ctl" maxlength="100"></label>`,
      buttons: [{ label: t('common.cancel'), value: null }, { label: t('auth.new_token'), value: 'ok', kind: 'primary' }] });
    if (v !== 'ok') return;
    try {
      const j = await api('/api/users/' + encodeURIComponent(u), { token: 'new', note: $('#usTokNote').value });
      await ask({ title: t('auth.token_once'), html: `<p class="small">${esc(t('auth.token_copy'))}</p><pre class="cmdlist" id="usTok">${esc(j.token)}</pre>` });
    } catch (e) { toast(errText(e), 5000); }
    renderUsers();
  }; });
  $$('[data-revoke]', U.root).forEach((b) => { b.onclick = async () => {
    const u = row(b), id = b.dataset.revoke;
    const v = await ask({ title: t('auth.revoke_q', { id, u }), buttons: [{ label: t('common.cancel'), value: null, autofocus: true }, { label: t('auth.revoke'), value: 'ok', kind: 'danger-fill' }] });
    if (v === 'ok') save(u, { revoke: id }, t('auth.revoked'));
  }; });
  $$('[data-rm]', U.root).forEach((b) => { b.onclick = async () => {
    const u = row(b);
    const v = await ask({ title: t('auth.remove_q', { u }), buttons: [{ label: t('common.cancel'), value: null, autofocus: true }, { label: t('auth.remove'), value: 'ok', kind: 'danger-fill' }] });
    if (v !== 'ok') return;
    try { await api('/api/users/' + encodeURIComponent(u), undefined, 'DELETE'); toast(t('auth.removed', { u })); } catch (e) { toast(errText(e), 5000); }
    renderUsers();
  }; });
  $('#usAddForm').onsubmit = (e) => {
    e.preventDefault();
    const u = $('#usName').value.trim();
    save(u, { role: $('#usRole').value, password: $('#usPw').value }, t('auth.added', { u }));
  };
}
async function save(u, body, okMsg) {
  try { await api('/api/users/' + encodeURIComponent(u), body); toast(okMsg); } catch (e) { toast(errText(e), 5000); }
  renderUsers();
}

// ---------------------------------------------------------------- boot
export async function initAuth() {
  // a refused control: say why instead of acting (capture: before the control's own handler)
  document.addEventListener('click', (e) => {
    const el = e.target && e.target.closest && e.target.closest('[data-need]');
    if (el && !can(el.dataset.need)) { e.preventDefault(); e.stopImmediatePropagation(); toast(t('auth.need_' + el.dataset.need)); }
  }, true);
  $('#navUser').onclick = userMenu;
  $('#loginLang').onclick = () => { setLang(getLang() === 'ko' ? 'en' : 'ko').then(() => showLogin($('#loginPw2Wrap').hidden ? 'login' : 'setup')); };
  try { Object.assign(AUTH, await api('/api/auth')); } catch (e) { /* an old server: no login */ }
  if (AUTH.canopy) $('.nav-brand').title = 'Canopy ' + AUTH.canopy.version + (AUTH.canopy.build ? ' · ' + AUTH.canopy.build : '');
  if (AUTH.mode === 'basic' && !AUTH.user) await loginOnce(AUTH.setup ? 'setup' : 'login');
  applyRole();
  new MutationObserver(relock).observe(document.body, { childList: true, subtree: true });
  on('lang', () => { lock(); renderUserChip(); });
  // the session ran out (or the user was removed): log in again, then start over with the new role
  let asking = false;
  on('auth-401', async () => {
    if (asking || AUTH.mode !== 'basic') return;
    asking = true;
    await loginOnce('expired');
    location.reload();
  });
  S.auth = AUTH;
}
