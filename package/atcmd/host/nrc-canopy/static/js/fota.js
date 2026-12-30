/* Control view, Root FOTA: the ATCMD root's own firmware (canopy/rootfw.py, AT+WSIOFWUP; docs/atcmd_wsio.md "Root
   firmware update"): an image of the firmware library staged over the AT link, verified by the root, applied (its
   reboot, the boot loader installs it), confirmed by the running image's CRC. GET / POST /api/rootfw. */
import { $, S, on, api, toast, esc, has, fmtAge, fmtTime, fmtBytes, caps } from './core.js';
import { t } from './i18n.js';
import { ask } from './dialog.js';

const visible = () => S.route === 'control';

export function initFota() {
  on('route', (r) => { if (r === 'control') rfuRefresh(); });
  on('conn', () => rfuRefresh());
  on('lang', () => { if (R.el) { R.el.remove(); R.el = null; rfuSync(); rfuRender(); } });
  rfuRefresh();
}

const R = { st: null, timer: null, el: null, files: [] };
const RFU_STEPS = ['check', 'begin', 'transfer', 'verify', 'apply', 'confirm', 'done'];
const RFU_ST = { check: 'fota.rfu.st.check', begin: 'fota.rfu.st.begin', transfer: 'fota.rfu.st.transfer',
  verify: 'fota.rfu.st.verify', apply: 'fota.rfu.st.apply', confirm: 'fota.rfu.st.confirm', done: 'fota.rfu.st.done',
  failed: 'fota.rfu.st.failed', aborted: 'fota.rfu.st.aborted' };
const RFU_RES = { installed: 'fota.rfu.res.installed', 'not installed': 'fota.rfu.res.not_installed',
  unconfirmed: 'fota.rfu.res.unconfirmed', verified: 'fota.rfu.res.verified', failed: 'fota.rfu.res.failed',
  'no answer': 'fota.rfu.res.no_answer' };
const rfuSt = (x) => (RFU_ST[x] ? t(RFU_ST[x]) : x);

function rfuPanel() {
  if (R.el) return R.el;
  const host = $('#rfuHost');
  if (!host) return null;
  const el = document.createElement('div');
  el.id = 'rfuPanel';
  el.className = 'fota';
  el.hidden = true;
  el.innerHTML = `<div class="fota-left"><section class="card" aria-labelledby="rfuH1">
      <div class="fota-row"><h2 id="rfuH1" class="eyebrow">${esc(t('fota.rfu.title'))}</h2><span class="spacer"></span><span id="rfuPct" class="bignum">—</span></div>
      <p class="small muted">${esc(t('fota.rfu.intro'))}</p>
      <div class="fota-row">
        <label class="field sm"><span>${esc(t('fota.rfu.image'))}</span><select id="rfuFw" class="ctl sm"></select></label>
        <label class="field sm" title="${esc(t('fota.rfu.force_title'))}"><input id="rfuForce" type="checkbox"> <span>${esc(t('fota.rfu.force'))}</span></label>
        <button type="button" id="rfuStart" class="btn sm primary">${esc(t('fota.rfu.start'))}</button>
        <button type="button" id="rfuAbort" class="btn sm danger">${esc(t('fota.rfu.abort'))}</button>
      </div>
      <div id="rfuImg" class="small muted"></div>
      <div class="progress lg"><div id="rfuBar" class="bar"></div></div>
      <div id="rfuSteps" class="fota-steps"></div>
      <div id="rfuInfo" class="fota-session"></div>
    </section></div>
    <section class="card fota-right" aria-labelledby="rfuH2"><div class="fota-row"><h2 id="rfuH2" class="eyebrow">${esc(t('fota.rfu.log'))}</h2></div><pre id="rfuLog" class="log fota-log"></pre></section>`;
  host.appendChild(el);
  R.el = el;
  $('#rfuFw').onfocus = rfuFiles;
  $('#rfuFw').onchange = rfuImgInfo;
  $('#rfuStart').onclick = rfuStart;
  $('#rfuAbort').onclick = async () => {
    try { await api('/api/rootfw', { op: 'abort' }); } catch (e) { toast(e.message, 5000); }
    rfuRefresh();
  };
  rfuFiles();
  return el;
}

/* the panel on a root that has the update (caps().root_fwup), else the note */
function rfuSync() {
  const at = !!caps().root_fwup;
  const el = at ? rfuPanel() : R.el;
  if (el) el.hidden = !at;
  $('#fotaCaps').hidden = at;
  return at && !!el;
}

async function rfuFiles() {
  try { R.files = (await api('/api/fw')).files || []; } catch (e) { return; }
  const sel = $('#rfuFw'); if (!sel) return;
  const cur = sel.value;
  sel.innerHTML = R.files.length
    ? R.files.map((f) => `<option value="${esc(f.name)}">${esc(f.name)} · ${esc(fmtBytes(f.size))}</option>`).join('')
    : `<option value="">${esc(t('fota.rfu.no_files'))}</option>`;
  if (cur && R.files.some((f) => f.name === cur)) sel.value = cur;
  rfuImgInfo();
}

function rfuImgInfo() {
  const f = R.files.find((x) => x.name === $('#rfuFw').value);
  $('#rfuImg').textContent = f ? `${f.name} · ${f.size} B · crc32 ${f.crc32} · md5 ${f.md5}${f.note ? ' · ' + f.note : ''}` : '';
}

async function rfuStart() {
  const name = $('#rfuFw').value;
  if (!name) { toast(t('fota.rfu.no_files'), 4000); return; }
  const force = $('#rfuForce').checked;
  let plan;
  try { plan = await api('/api/rootfw', { op: 'start', fw: name, force, dry_run: true }); } catch (e) { toast(e.message, 6000); return; }
  if (!plan.ok) { toast((plan.problems || []).join('; ') || plan.error, 8000); return; }
  const warn = (plan.warnings || []).map((w) => `<p class="warn">⚠ ${esc(w)}</p>`).join('');
  const cmds = `AT+WSIOFWUP="BEGIN",${plan.image.size},"${String(plan.image.crc32).toUpperCase()}"\n` +
    `… ${plan.chunks} × AT+WSIOSENDP=65534 …\nAT+WSIOFWUP="VERIFY"\nAT+WSIOFWUP="APPLY"${force ? ',1' : ''}`;
  const v = await ask({ title: t('fota.rfu.confirm_title'),
    html: `<p>${esc(t('fota.rfu.confirm_body', { name, size: plan.image.size, crc: plan.image.crc32 }))}</p>${warn}<pre class="cmdlist">${esc(cmds)}</pre>`,
    buttons: [{ label: t('common.cancel'), value: null, autofocus: true }, { label: t('fota.rfu.start'), value: 'ok', kind: 'danger-fill' }] });
  if (v !== 'ok') return;
  try { await api('/api/rootfw', { op: 'start', fw: name, force }); toast(t('fota.rfu.started')); } catch (e) { toast(e.message, 6000); }
  rfuRefresh();
}

async function rfuRefresh() {
  if (!caps().root_fwup) { rfuSync(); return; }
  try { R.st = await api('/api/rootfw'); } catch (e) { return; }
  rfuSync();
  rfuRender();
  clearTimeout(R.timer);
  if (visible() || R.st.running) R.timer = setTimeout(rfuRefresh, R.st.running ? 1000 : 4000);
}

function rfuRender() {
  const s = R.st; if (!s || !R.el) return;
  const ph = s.phase, run = !!s.running, bad = ph === 'failed' || ph === 'aborted';
  $('#rfuStart').disabled = run;
  $('#rfuAbort').disabled = !run || ph === 'apply' || ph === 'confirm';
  $('#rfuFw').disabled = run;
  const pct = ph === 'done' ? 100 : (s.pct || 0);
  $('#rfuPct').textContent = s.id ? pct + ' %' : '—';
  $('#rfuBar').style.width = (s.id ? pct : 0) + '%';
  $('#rfuBar').className = 'bar ' + (s.result === 'installed' ? 'good' : bad || s.result === 'not installed' ? 'bad' : '');
  const cur = RFU_STEPS.indexOf(ph);
  $('#rfuSteps').innerHTML = s.id
    ? RFU_STEPS.map((x, i) => `<span class="${i < cur ? 'past' : i === cur ? 'cur ' + (ph === 'done' ? 'good' : 'active') : ''}">${esc(rfuSt(x))}</span>`).join('') +
      (bad ? `<span class="cur bad">${esc(rfuSt(ph))}</span>` : '')
    : '';
  const kv = [];
  if (s.id) {
    if (s.image) kv.push(`<span>${esc(s.image.name)} · ${esc(fmtBytes(s.image.size || 0))}</span>`);
    if (ph === 'transfer') kv.push(`<span>${esc(fmtBytes(s.written || 0))} / ${esc(fmtBytes(s.size || 0))}${has(s.rate_bps) ? ' · ' + esc(fmtBytes(s.rate_bps)) + '/s' : ''}${has(s.eta_s) ? ` · ETA <b>${fmtAge(s.eta_s)}</b>` : ''}</span>`);
    if (s.retries) kv.push(`<span class="warn">${esc(t('fota.rfu.retries', { n: s.retries }))}</span>`);
    if (s.ver_before || s.running_before) kv.push(`<span class="muted">${esc(t('fota.rfu.before', { v: s.ver_before || '?', crc: s.running_before || '?' }))}</span>`);
    if (s.ver_after || s.running_after) kv.push(`<span class="muted">${esc(t('fota.rfu.after', { v: s.ver_after || '?', crc: s.running_after || '?' }))}</span>`);
    if (s.result) kv.push(`<span class="${s.result === 'installed' || s.result === 'verified' ? 'good' : 'warn'}"><b>${esc(RFU_RES[s.result] ? t(RFU_RES[s.result]) : s.result)}</b></span>`);
    if (s.error) kv.push(`<span class="warn">${esc(s.error)}</span>`);
    (s.warnings || []).forEach((w) => kv.push(`<span class="warn">⚠ ${esc(w)}</span>`));
    kv.push(`<span class="muted">${esc(t('fota.since', { t: fmtTime(s.started) }))}</span>`);
  }
  $('#rfuInfo').innerHTML = kv.join(' ') || `<span class="muted">${esc(t('fota.rfu.none'))}</span>`;
  $('#rfuLog').textContent = (s.log || []).map((e) => `${fmtTime(e.ts)} ${e.text}`).join('\n');
  $('#rfuLog').scrollTop = $('#rfuLog').scrollHeight;
  const nb = $('#navFotaBadge');
  if (nb && run) { nb.textContent = rfuSt(ph); nb.hidden = false; }
}
