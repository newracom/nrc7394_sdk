/* Node MCS (the SDK node control op 3, ATCMD root: AT+CANOPYNCTRL="<mac>",3,<mcs>): what a node's MCS is, the control
   of one node (node detail) and of the nodes picked (Settings > Nodes, nodecfg.js). Both go through POST /api/send {action: "mcs"}
   - the same path, role and audit as the other sends -, one node at a time with a host-side gap (never a group
   frame: 200 answers at once would choke the root). */
import { $, S, api, esc, has, toast, caps, sleep } from './core.js';
import { t, errText } from './i18n.js';
import { ask } from './dialog.js';

export const MCS_RC = 255;                              // rate control (the op-3 arg / answer)
export const MCS_CHOICES = [0, 1, 2, 3, 4, 5, 6, 7, 10, MCS_RC];
const POLL_MS = 700;

// the node's last TX MCS (a plain node info answer; 255 / none = unknown) -> "3" or "-"
export const mcsTx = (n) => { const v = n && n.ext ? n.ext.mcs : null; return has(v) && v !== MCS_RC ? String(v) : '-'; };
// the setting it last took (an op-3 answer): "RC" / "3" / null when not known
export const mcsCfg = (n) => { const v = n && n.ext ? n.ext.mcs_cfg : null; return !has(v) ? null : v === MCS_RC ? 'RC' : String(v); };
export const mcsChoiceText = (v) => (+v === MCS_RC ? t('send.mcs_rc') : 'MCS ' + v);
export const mcsOptions = (sel) => MCS_CHOICES.map((v) => `<option value="${v === MCS_RC ? 'rc' : v}"${v === sel ? ' selected' : ''}>${esc(mcsChoiceText(v))}</option>`).join('');
// a root found without the Canopy module (its node info's 13 fields: GET /api/connection gaps.root_no_canopy): no node
// control (reboot / clean / MCS) and no parent control through it
export const noCanopy = () => !!(S.conn && S.conn.gaps && S.conn.gaps.root_no_canopy);
// the node MCS control needs an ATCMD root (op 3 is the AT root's) with node control
export const mcsAvailable = () => !!caps().send_unicast && (S.conn || {}).dialect === 'at' && !noCanopy();
// GET /api/send's routes (actions[]: name, unicast, reason), kept 10 s: on a root without the Canopy module a node's
// reboot still goes as the application's CTRL when the [app] controls have it (actions.reboot.unicast)
const ROUTES = { at: 0, acts: null };
export async function sendActions() {
  if (!ROUTES.acts || Date.now() - ROUTES.at > 10000) {
    try { ROUTES.acts = (await api('/api/send')).actions || []; ROUTES.at = Date.now(); } catch (e) { return ROUTES.acts || []; }
  }
  return ROUTES.acts;
}

// one send (an MCS, a node detail's reboot); resolves to the finished job (or null when it could not start)
export async function runSendJob(body, onProgress) {
  let r;
  try { r = await api('/api/send', body); } catch (e) { toast(errText(e), 6000); return null; }
  for (;;) {
    await sleep(POLL_MS);
    let j;
    try { j = (await api('/api/send')).job; } catch (e) { continue; }
    if (!j || j.id !== r.job) return null;                // another send took over
    if (onProgress) onProgress(j);
    if (!j.running) return j;
  }
}

/* node detail: one node's MCS. The row's status is the node's acknowledgement: ok (taken), refused, no_ack */
export async function setNodeMcs(mac, value, label, out) {
  const show = (txt, cls) => { if (out) { out.textContent = txt; out.className = 'small ' + (cls || 'muted'); } };
  const body = { action: 'mcs', mcs: value, targets: { kind: 'macs', macs: [mac], include_offline: true }, mode: 'unicast' };
  let plan;
  try { plan = await api('/api/send', Object.assign({ dry_run: true }, body)); } catch (e) { show(errText(e), 'bad'); return; }
  const v = await ask({
    title: t('send.mcs_confirm_one', { mcs: mcsChoiceText(plan.mcs), node: label || mac }),
    html: `<pre class="cmdlist">${esc(plan.commands.join('\n'))}</pre><p class="small muted">${esc(t('send.mcs_nvs_note'))}</p>`,
    buttons: [{ label: t('common.cancel'), value: null, autofocus: true }, { label: t('send.a.mcs'), value: 'ok', kind: 'primary' }],
  });
  if (v !== 'ok') return;
  show(t('send.mcs_waiting'));
  const j = await runSendJob(body);
  const row = j && (j.rows || []).find((x) => x.mac === mac);
  if (!row) { show(t('send.mcs_no_job'), 'bad'); return; }
  const cls = row.status === 'ok' ? 'good' : row.status === 'no_ack' ? 'weak' : 'bad';
  show(`${t('send.st.' + row.status)}${row.detail ? ' · ' + row.detail : ''}${has(row.rtt_ms) ? ' · ' + row.rtt_ms + ' ms' : ''}`, cls);
}
