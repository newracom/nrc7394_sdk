/* Settings -> Alerts: the alert rules (GET /api/alerts, POST /api/alerts/rules[/<id>], DELETE, POST /api/alerts/test),
   the SMTP settings for e-mail (POST /api/alerts/smtp), the browser's notification permission and the action log
   (webhook / e-mail attempts). */
import { $, $$, api, esc, toast, fmtDateTime } from './core.js';
import { t, errText } from './i18n.js';
import { ask } from './dialog.js';
import { browserNotify } from './events.js';

const A = { doc: null, root: null };

const typeLabel = (ty) => t('alert.type.' + ty);
function paramText(r) {
  const p = r.params || {};
  switch (r.type) {
    case 'node_gone': return t('alert.s.node_gone', { n: p.minutes });
    case 'online_below': return t('alert.s.online_below', { n: p.count });
    case 'reboot_burst': return t('alert.s.reboot_burst', { n: p.count, m: p.minutes });
    case 'rssi_below': return t('alert.s.rssi_below', { n: p.dbm });
    default: return '';
  }
}
function actionsText(a) {
  const out = [];
  if (a.toast) out.push(t('alert.a.toast'));
  if (a.browser) out.push(t('alert.a.browser'));
  if (a.webhook) out.push('webhook');
  if ((a.email || []).length) out.push(t('alert.a.email', { n: a.email.length }));
  return out.join(' · ') || '—';
}

async function load() {
  try { A.doc = await api('/api/alerts'); } catch (e) { A.root.innerHTML = `<div class="result bad">${esc(errText(e))}</div>`; return; }
  render();
}

function notifHtml() {
  if (!browserNotify()) return `<button type="button" class="btn sm" disabled title="${esc(t('alert.notif_na'))}">${esc(t('alert.notif_allow'))}</button>`;
  if (Notification.permission === 'granted') return `<span class="pill-mini good">${esc(t('alert.notif_on'))}</span>`;
  if (Notification.permission === 'denied') return `<span class="pill-mini warn" title="${esc(t('alert.notif_denied_tip'))}">${esc(t('alert.notif_denied'))}</span>`;
  return `<button type="button" id="alNotif" class="btn sm">${esc(t('alert.notif_allow'))}</button>`;
}

function render() {
  const d = A.doc;
  const s = d.smtp || {};
  A.root.innerHTML = `
    <div class="al-head row-gap"><h2 class="eyebrow">${esc(t('alert.rules'))}</h2><button type="button" class="help" data-tip="${esc(t('alert.help'))}" aria-label="${esc(t('alert.help'))}">?</button>
      <span class="spacer"></span>${notifHtml()}<button type="button" id="alAdd" class="btn primary">${esc(t('alert.add'))}</button></div>
    <div class="card flush"><table class="data compact al-rules"><thead><tr><th></th><th>${esc(t('alert.name'))}</th><th>${esc(t('alert.condition'))}</th>
      <th>${esc(t('evc.severity'))}</th><th>${esc(t('alert.actions'))}</th><th></th></tr></thead><tbody>
      ${d.rules.map((r) => `<tr data-id="${esc(r.id)}">
        <td><label class="switch" title="${esc(t('alert.enabled'))}"><input type="checkbox" data-en="${esc(r.id)}"${r.enabled ? ' checked' : ''} aria-label="${esc(t('alert.enabled'))}"><span aria-hidden="true"></span></label></td>
        <td><b>${esc(r.name)}</b> <span class="mono muted small">${esc(r.id)}</span></td>
        <td>${esc(typeLabel(r.type))}${paramText(r) ? ' · ' + esc(paramText(r)) : ''}</td>
        <td><span class="sev ${esc(r.severity)}">${esc(t('evc.sev.' + r.severity))}</span></td>
        <td class="small">${esc(actionsText(r.actions))}</td>
        <td class="al-btns"><button type="button" class="btn xs" data-test="${esc(r.id)}">${esc(t('alert.test'))}</button><button type="button" class="btn xs" data-edit="${esc(r.id)}">${esc(t('alert.edit'))}</button><button type="button" class="btn xs icon danger" data-del="${esc(r.id)}" title="${esc(t('alert.delete'))}" aria-label="${esc(t('alert.delete'))}">&times;</button></td>
      </tr>`).join('') || `<tr><td colspan="6" class="muted">${esc(t('alert.none'))}</td></tr>`}
    </tbody></table></div>
    <details class="adv al-smtp"><summary>${esc(t('alert.smtp'))} <span class="pill-mini ${d.smtp_ready ? 'good' : 'idle'}">${esc(d.smtp_ready ? t('alert.smtp_ready') : t('alert.smtp_off'))}</span></summary>
      <div class="fota-row">
        <label class="field sm"><span>${esc(t('alert.smtp_host'))}</span><input id="smHost" class="ctl sm" value="${esc(s.host || '')}" autocomplete="off"></label>
        <label class="field sm"><span>${esc(t('alert.smtp_port'))}</span><input id="smPort" type="number" class="ctl sm num" min="1" max="65535" value="${esc(s.port || 587)}"></label>
        <label class="field sm"><span>${esc(t('alert.smtp_user'))}</span><input id="smUser" class="ctl sm" value="${esc(s.user || '')}" autocomplete="off"></label>
        <label class="field sm"><span>${esc(t('alert.smtp_pass'))}</span><input id="smPass" type="password" class="ctl sm" value="${esc(s.password || '')}" autocomplete="new-password"></label>
        <label class="field sm"><span>${esc(t('alert.smtp_from'))}</span><input id="smFrom" class="ctl sm" value="${esc(s.from || '')}" autocomplete="off"></label>
        <label class="check small"><input type="checkbox" id="smTls"${s.starttls !== false ? ' checked' : ''}> STARTTLS</label>
        <label class="check small"><input type="checkbox" id="smSsl"${s.ssl ? ' checked' : ''}> SSL</label>
        <span class="spacer"></span><button type="button" id="smSave" class="btn sm">${esc(t('lbl.save'))}</button>
      </div></details>
    <h3>${esc(t('alert.log'))}</h3>
    <ul class="timeline al-log">${(d.log || []).map((l) => `<li class="${l.ok ? 'join' : 'alert'}"><span class="t">${esc(fmtDateTime(l.ts))}</span>${esc(l.action)} ${esc(l.rule)} → <span class="mono">${esc(l.target)}</span> #${l.attempt} ${l.ok ? 'OK' : esc(l.error || 'failed')}</li>`).join('')
      || `<li class="muted">${esc(t('common.none'))}</li>`}</ul>`;
  $('#alAdd').onclick = () => editRule(null);
  const nb = $('#alNotif');
  if (nb) nb.onclick = async () => { try { await Notification.requestPermission(); } catch (e) { /* ignore */ } render(); };
  $$('[data-en]', A.root).forEach((c) => { c.onchange = () => save(c.dataset.en, { enabled: c.checked }); });
  $$('[data-edit]', A.root).forEach((b) => { b.onclick = () => editRule(A.doc.rules.find((r) => r.id === b.dataset.edit)); });
  $$('[data-del]', A.root).forEach((b) => { b.onclick = () => del(b.dataset.del); });
  $$('[data-test]', A.root).forEach((b) => {
    b.onclick = async () => { try { await api('/api/alerts/test', { id: b.dataset.test }); toast(t('alert.tested')); } catch (e) { toast(errText(e), 5000); } setTimeout(load, 1500); };
  });
  $('#smSave').onclick = async () => {
    const body = { host: $('#smHost').value.trim(), port: +$('#smPort').value, user: $('#smUser').value.trim(), password: $('#smPass').value,
      from: $('#smFrom').value.trim(), starttls: $('#smTls').checked, ssl: $('#smSsl').checked };
    try { await api('/api/alerts/smtp', body); toast(t('alert.smtp_saved')); load(); } catch (e) { toast(errText(e), 6000); }
  };
}

async function save(id, body) {
  try { await api('/api/alerts/rules' + (id ? '/' + encodeURIComponent(id) : ''), body); return true; }
  catch (e) { toast(errText(e), 6000); return false; } finally { load(); }
}

function paramFields(type, params) {
  const spec = (A.doc.types[type] || {}).params || {};
  return Object.entries(spec).map(([k, m]) => `<label class="stack">${esc(t('alert.param.' + k))}
      <input class="ctl" type="number" data-p="${k}" min="${m.range[0]}" max="${m.range[1]}" value="${esc(params && params[k] !== undefined ? params[k] : m.default)}"></label>`).join('')
    || `<p class="muted small">${esc(t('alert.no_params'))}</p>`;
}

async function editRule(r, keep) {
  const cur = keep || r || { type: 'node_gone', name: '', enabled: true, severity: 'warning', cooldown_s: 300, params: {}, actions: { toast: true, browser: false, webhook: '', email: [] } };
  const types = Object.keys(A.doc.types);
  const p = ask({
    title: r ? t('alert.edit_title', { name: r.name }) : t('alert.add'),
    wide: true,
    html: `<label class="stack">${esc(t('alert.name'))}<input id="arName" class="ctl" maxlength="64" value="${esc(cur.name)}"></label>
      <div class="row-gap"><label class="stack grow">${esc(t('alert.condition'))}<select id="arType" class="ctl">${types.map((ty) => `<option value="${ty}"${ty === cur.type ? ' selected' : ''}>${esc(typeLabel(ty))}</option>`).join('')}</select></label>
        <button type="button" class="help" id="arTypeHelp">?</button></div>
      <div id="arParams" class="ar-params">${paramFields(cur.type, cur.params)}</div>
      <div class="row-gap"><label class="stack grow">${esc(t('evc.severity'))}<select id="arSev" class="ctl">${A.doc.severities.map((s) => `<option value="${s}"${s === cur.severity ? ' selected' : ''}>${esc(t('evc.sev.' + s))}</option>`).join('')}</select></label>
        <label class="stack grow">${esc(t('alert.cooldown'))}<input id="arCool" class="ctl" type="number" min="0" max="86400" value="${esc(cur.cooldown_s)}"></label></div>
      <div class="dlg-label">${esc(t('alert.actions'))}</div>
      <div class="row-gap"><label class="check"><input type="checkbox" id="arToast"${cur.actions.toast ? ' checked' : ''}> ${esc(t('alert.a.toast'))}</label>
        <label class="check"><input type="checkbox" id="arBrowser"${cur.actions.browser ? ' checked' : ''}> ${esc(t('alert.a.browser'))}</label>
        <label class="check"><input type="checkbox" id="arEnabled"${cur.enabled ? ' checked' : ''}> ${esc(t('alert.enabled'))}</label></div>
      <label class="stack">${esc(t('alert.webhook'))}<input id="arHook" class="ctl mono" placeholder="http://…" value="${esc(cur.actions.webhook || '')}"></label>
      <label class="stack">${esc(t('alert.email'))}<input id="arMail" class="ctl mono" placeholder="ops@example.com, …" value="${esc((cur.actions.email || []).join(', '))}"></label>
      ${A.doc.smtp_ready ? '' : `<p class="muted small">${esc(t('alert.email_needs_smtp'))}</p>`}`,
    buttons: [{ label: t('common.cancel'), value: null }, { label: t('lbl.save'), value: 'ok', kind: 'primary' }],
  });
  const tipType = () => { const h = $('#arTypeHelp'); h.dataset.tip = t('alert.th.' + $('#arType').value); h.setAttribute('aria-label', h.dataset.tip); };
  tipType();
  $('#arType').onchange = () => { $('#arParams').innerHTML = paramFields($('#arType').value, {}); tipType(); };
  if (await p !== 'ok') return;
  const params = {};
  $$('#dlgBody [data-p]').forEach((i) => { params[i.dataset.p] = i.value === '' ? undefined : +i.value; });
  const body = { name: $('#arName') ? $('#arName').value.trim() : cur.name, type: $('#arType') ? $('#arType').value : cur.type, params,
    severity: $('#arSev').value, cooldown_s: +$('#arCool').value, enabled: $('#arEnabled').checked,
    actions: { toast: $('#arToast').checked, browser: $('#arBrowser').checked, webhook: $('#arHook').value.trim(),
      email: $('#arMail').value.split(/[,;\s]+/).filter(Boolean) } };
  try {
    await api('/api/alerts/rules' + (r ? '/' + encodeURIComponent(r.id) : ''), body);
    toast(t('alert.saved', { name: body.name || typeLabel(body.type) }));
    load();
  } catch (e) {
    toast(errText(e) + (e.code === 'INVALID' && e.message ? ' — ' + e.message : ''), 7000);
    editRule(r, Object.assign({}, cur, body));           // keep what was typed
  }
}

async function del(id) {
  const r = A.doc.rules.find((x) => x.id === id);
  const v = await ask({ title: t('alert.delete'), html: `<p><b>${esc(r ? r.name : id)}</b> <span class="mono muted">${esc(id)}</span></p>`,
    buttons: [{ label: t('common.cancel'), value: null, autofocus: true }, { label: t('alert.delete'), value: 'ok', kind: 'danger-fill' }] });
  if (v !== 'ok') return;
  try { await api('/api/alerts/rules/' + encodeURIComponent(id), {}, 'DELETE'); toast(t('alert.deleted')); } catch (e) { toast(errText(e), 5000); }
  load();
}

export function renderAlerts(root) {
  A.root = root;
  if (A.doc) render();
  load();
}
