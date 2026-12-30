/* Settings -> Backup (admin): GET /api/backup (a zip: labels, profiles, alert rules, floor plans, snapshots, users,
   sites, whitelist, the config as it is) and POST /api/restore (the zip read as a dry run first: its items against
   what is here, the ones to write ticked; then a confirm, an automatic backup of the current state, the write). */
import { $, $$, esc, toast, fmtDateTime, fmtBytes } from './core.js';
import { t, errText, codeText } from './i18n.js';
import { ask } from './dialog.js';

const B = { root: null, file: null, plan: null };

function dlHref() {
  const p = new URLSearchParams({ mask: $('#bkMask', B.root).checked ? '1' : '0', images: $('#bkImg', B.root).checked ? '1' : '0' });
  return '/api/backup?' + p.toString();
}

async function upload(dry, select) {
  const q = new URLSearchParams();
  if (dry) q.set('dry_run', '1');
  if (select) q.set('select', select.join(','));
  const r = await fetch('/api/restore?' + q.toString(), { method: 'POST', headers: { 'Content-Type': 'application/zip', 'X-Canopy-UI': '1' }, body: B.file });
  let j = {};
  try { j = await r.json(); } catch (e) { /* empty */ }
  if (!r.ok) { const e = new Error(j.error || 'HTTP ' + r.status); e.code = j.code; e.body = j; throw e; }
  return j;
}

function renderPlan() {
  const p = B.plan, el = $('#bkPlan', B.root);
  if (!p) { el.innerHTML = ''; $('#bkRestore', B.root).disabled = true; return; }
  const m = p.manifest || {};
  el.innerHTML = `<div class="small muted bk-man">${esc(t('bk.from', { host: m.host || '?', at: fmtDateTime(m.created), v: m.canopy || '?' }))}${m.masked ? ' · ' + esc(t('bk.masked_note')) : ''}</div>
    <table class="data compact bk-table"><thead><tr><th></th><th>${esc(t('bk.item'))}</th><th class="num">${esc(t('bk.files'))}</th><th class="num">${esc(t('fw.size'))}</th><th>${esc(t('bk.vs_here'))}</th></tr></thead><tbody>
    ${p.items.map((e) => {
      const st = e.state === 'read_only' ? `<span class="pill-mini idle">${esc(t('bk.st.read_only'))}</span>`
        : e.errors.length ? `<span class="pill-mini warn" title="${esc(e.errors.join('\n'))}">${esc(t('bk.st.bad', { n: e.errors.length }))}</span>`
          : `<span class="pill-mini ${e.state === 'same' ? 'idle' : 'warn'}">${esc(t('bk.st.' + e.state))}</span> <span class="muted small">${esc(t('bk.counts', { n: e.new, d: e.differs, s: e.same }))}</span>`;
      const on2 = e.restorable && e.state !== 'same';
      return `<tr><td><input type="checkbox" data-item="${esc(e.item)}"${on2 ? ' checked' : ''}${e.restorable ? '' : ' disabled'} aria-label="${esc(t('bk.i.' + e.item))}"></td>
        <td>${esc(t('bk.i.' + e.item))}</td><td class="num">${e.files}</td><td class="num">${esc(fmtBytes(e.bytes))}</td><td>${st}</td></tr>`;
    }).join('')}</tbody></table>
    ${p.skipped && p.skipped.length ? `<div class="small warn">${esc(t('bk.skipped', { n: p.skipped.length }))}: <span class="mono">${esc(p.skipped.slice(0, 5).join(', '))}</span></div>` : ''}`;
  const sync = () => { $('#bkRestore', B.root).disabled = !$$('[data-item]:checked', el).length; };
  $$('[data-item]', el).forEach((c) => { c.onchange = sync; });
  sync();
}

async function pick(file) {
  B.file = file; B.plan = null; renderPlan();
  if (!file) return;
  $('#bkFileInfo', B.root).textContent = `${file.name} · ${fmtBytes(file.size)}`;
  try { B.plan = await upload(true); } catch (e) { toast(e.code ? codeText(e.code, e.body, e.message) : e.message, 6000); B.file = null; }
  renderPlan();
}

async function restore() {
  const sel = $$('#bkPlan [data-item]:checked', B.root).map((c) => c.dataset.item);
  if (!sel.length || !B.file) return;
  const v = await ask({
    title: t('bk.confirm_title', { n: sel.length }),
    html: `<p>${esc(t('bk.confirm_body'))}</p><ul class="warnlist">${sel.map((i) => `<li>${esc(t('bk.i.' + i))}</li>`).join('')}</ul>`,
    buttons: [{ label: t('common.cancel'), value: null, autofocus: true }, { label: t('bk.restore'), value: 'ok', kind: 'danger-fill' }],
  });
  if (v !== 'ok') return;
  try {
    const j = await upload(false, sel);
    const auto = j.auto_backup ? `<p class="small muted mono">${esc(t('bk.auto', { f: j.auto_backup }))}</p>` : '';
    const note = j.auto_backup_note ? `<p class="small warn">${esc(t('bk.note.' + j.auto_backup_note))}</p>` : '';
    await ask({ title: t('bk.done'), html: `<p>${esc(t('bk.done_body', { n: j.files, items: j.restored.map((i) => t('bk.i.' + i)).join(', ') }))}</p>${auto}${note}` });
    B.plan = await upload(true);
    renderPlan();
  } catch (e) { toast(e.code ? codeText(e.code, e.body, e.message) : errText(e), 6000); }
}

export function renderBackup(root) {
  B.root = root;
  root.innerHTML = `
    <section class="card bk-card">
      <div class="row-gap"><h2 class="eyebrow">${esc(t('bk.download_h'))}</h2><span class="spacer"></span><button type="button" class="help tip-left" data-tip="${esc(t('bk.help'))}" aria-label="${esc(t('bk.help'))}">?</button></div>
      <p class="small muted">${esc(t('bk.download_sub'))}</p>
      <div class="fota-row">
        <label class="check"><input type="checkbox" id="bkMask" checked> <span>${esc(t('bk.mask'))}</span></label><button type="button" class="help" data-tip="${esc(t('bk.mask_help'))}" aria-label="${esc(t('bk.mask_help'))}">?</button>
        <label class="check"><input type="checkbox" id="bkImg" checked> <span>${esc(t('bk.images'))}</span></label>
        <span class="spacer"></span>
        <a id="bkDl" class="btn primary" href="/api/backup" download>${esc(t('bk.download'))}</a>
      </div>
    </section>
    <section class="card bk-card">
      <h2 class="eyebrow">${esc(t('bk.restore_h'))}</h2>
      <p class="small muted">${esc(t('bk.restore_sub'))}</p>
      <div class="fota-row"><label class="btn"><span>${esc(t('bk.choose'))}</span><input id="bkFile" type="file" accept=".zip,application/zip" class="sr-only"></label><span id="bkFileInfo" class="small muted"></span></div>
      <div id="bkPlan"></div>
      <div class="fota-row"><span class="spacer"></span><button type="button" id="bkRestore" class="btn danger" disabled>${esc(t('bk.restore_sel'))}</button></div>
    </section>`;
  const upd = () => { $('#bkDl', root).href = dlHref(); };
  $('#bkMask', root).onchange = upd; $('#bkImg', root).onchange = upd; upd();
  $('#bkFile', root).onchange = (e) => pick(e.target.files[0] || null);
  $('#bkRestore', root).onclick = restore;
  if (B.plan) renderPlan();
}
