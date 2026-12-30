/* Root control (POST /api/root/{start|stop|restart}): destructive for the whole tree, so every action goes
   dry_run -> a confirm dialog listing the commands -> the real request. 501 = this root's firmware has no
   such command: show the reason, never retry. */
import { S, emit, api, esc, toast, caps, fmtDateTime } from './core.js';
import { t, errText } from './i18n.js';
import { ask } from './dialog.js';

export const R = {
  stopMode: 'softap_only',      // softap_only | deauth_all
  restartMode: 'softap',        // softap | reset
  last: null,                   // {action, ok, text, reason}
};

function body(action, dry) {
  const b = { dry_run: !!dry };
  if (action === 'stop') b.mode = R.stopMode;
  if (action === 'restart') b.mode = R.restartMode;
  return b;
}
const modeLabel = (action) => (action === 'stop' ? t('root.stop_' + R.stopMode) : action === 'restart' ? t('root.restart_' + R.restartMode) : '');

function setLast(x) { R.last = x; emit('rootctl', x); }

export async function rootAction(action) {
  if (!caps().root_control) {
    setLast({ action, ok: false, reason: t('root.no_cap') });
    toast(t('root.no_cap'), 4000);
    return;
  }
  let plan;
  try {
    plan = await api('/api/root/' + action, body(action, true));
  } catch (e) {
    const reason = errText(e);
    setLast({ action, ok: false, reason, detail: e.message, unsupported: e.status === 501 });
    toast(reason, 6000);
    return;
  }
  const cmds = plan.commands || [];
  // deauth_all: the stations come from the list as last read (a dry run does not re-read it); the real request
  // reads the root's table again first
  const asOf = 'list_as_of' in plan
    ? `<p class="muted small">${esc(plan.list_as_of ? t('root.list_as_of', { t: fmtDateTime(plan.list_as_of) }) : t('root.list_never'))}</p>` : '';
  const fcp = plan.fast_connect;
  const fcText = fcp
    ? t('root.fc_note', { v: fcp.want ? 'on' : 'off', q: fcp.query, s: fcp.set }) : '';
  const fcNote = fcText ? `<p class="muted small">${esc(fcText)}</p>` : '';
  const v = await ask({
    title: t('root.confirm_' + action),
    html: `${modeLabel(action) ? `<p><b>${esc(modeLabel(action))}</b></p>` : ''}
      <p class="muted small">${esc(t('root.confirm_note'))}</p>
      <div class="dlg-label">${esc(t('dlg.commands'))}</div>
      <pre class="cmdlist">${cmds.length ? cmds.map(esc).join('\n') : esc(t('dlg.no_commands'))}</pre>${asOf}
      ${fcNote}`,
    buttons: [{ label: t('common.cancel'), value: null, autofocus: true }, { label: t('root.' + action), value: 'ok', kind: 'danger-fill' }],
  });
  if (v !== 'ok') return;
  try {
    const j = await api('/api/root/' + action, body(action, false));
    const n = (j.results || []).length;
    // a saved Root AP setting the root refused at the start (Settings -> Root AP) does not fail the start
    const sf = (j.settings_failed || []).length ? ' · ' + t('root.ap.settings_failed', { c: j.settings_failed.join(', ') }) : '';
    const text = t('root.done', { action: t('root.' + action), n }) + (j.stop_failed ? ' · ' + t('root.stop_failed') : '') + sf;
    // the root's fast connect not made as Canopy's setting (an older root, a build without
    // it): the start went on
    const fcr = j.fast_connect && j.fast_connect.result;
    const fr = ['refused', 'not_supported', 'unknown'].includes(fcr)
      ? ' · ' + t('root.fc_failed', { r: fcr }) : '';
    setLast({ action, ok: true, text: text + fr });
    toast(text + fr, j.stop_failed || sf || fr ? 6000 : undefined);
  } catch (e) {
    const fail = e.body && e.body.results ? e.body.results.filter((r) => !r.ok).map((r) => `${r.cmd}: ${r.error || r.end}`).join('; ') : '';
    const reason = errText(e) + (fail ? ' · ' + fail : '');
    setLast({ action, ok: false, reason, detail: e.message, unsupported: e.status === 501 });
    toast(reason, 6000);
  }
  emit('conn-poll');
}

// buttons wired anywhere: [data-root-action]
export function wireRootButtons(root) {
  (root || document).querySelectorAll('[data-root-action]').forEach((b) => {
    b.onclick = () => { if (b.getAttribute('aria-disabled') !== 'true') rootAction(b.dataset.rootAction); };
  });
}

// what the root reports: running / stopped / unknown, from connection.root (AT adapters)
export function rootStatus() {
  const r = S.conn && S.conn.root;
  if (!r) return { key: 'unknown', cls: 'idle' };
  if (r.state === 'fail') return { key: 'fail', cls: 'bad' };
  if (r.ap_up === false || r.state === 'down') return { key: 'stopped', cls: 'weak' };
  if (r.state === 'up' || r.ap_up) return { key: 'running', cls: 'good' };
  return { key: 'unknown', cls: 'idle' };
}
