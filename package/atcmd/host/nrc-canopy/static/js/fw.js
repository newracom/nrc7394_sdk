/* Firmware view: the image library under data_dir/fw (GET/POST/PUT/DELETE /api/fw). The FOTA chain (chain.js) picks
   its image from here. */
import { $, $$, S, on, emit, api, apiUrl, toast, esc, fmtBytes, fmtDateTime } from './core.js';
import { t, errText } from './i18n.js';
import { ask } from './dialog.js';

export const FW = { files: [], max: 4194304, loaded: false };

export async function loadFw() {
  try {
    const j = await api('/api/fw');
    FW.files = j.files || []; FW.max = j.max_bytes || FW.max; FW.loaded = true;
  } catch (e) { /* server down: keep the last list */ }
  emit('fw', FW.files);
  return FW.files;
}

function otaChips(f) {
  return ['wsio'].map((k) => {
    const o = (f.ota || {})[k] || {};
    return `<span class="pill-mini ${o.fits ? 'good' : 'warn'}" title="${esc(t('fw.ota_title', { n: o.chunks, c: o.chunk }))}">${esc(t('fw.ota_' + k))} ${o.fits ? '✓' : '✗'}</span>`;
  }).join(' ');
}

function render() {
  $('#fwCount').textContent = t('fw.count', { n: FW.files.length });
  $('#fwLimit').textContent = '≤ ' + fmtBytes(FW.max);
  const tb = $('#fwTable tbody');
  tb.innerHTML = FW.files.map((f) => `<tr data-name="${esc(f.name)}">
      <td class="mono">${esc(f.name)}</td>
      <td class="num" title="${f.size} B">${esc(fmtBytes(f.size))}</td>
      <td class="mono">${f.fwid ? esc(f.fwid) : '<span class="muted">—</span>'}</td>
      <td class="mono" title="crc32 ${esc(f.crc32 || '')}">${esc(f.md5 || '')}</td>
      <td>${otaChips(f)}</td>
      <td>${esc(fmtDateTime(f.uploaded))}</td>
      <td class="fw-note"><button type="button" class="linkbtn" data-note="${esc(f.name)}" title="${esc(t('fw.edit_note'))}">${f.note ? esc(f.note) : '<span class="muted">+</span>'}</button></td>
      <td><button type="button" class="btn icon sm danger" data-del="${esc(f.name)}" title="${esc(t('fw.delete'))}" aria-label="${esc(t('fw.delete'))}">&times;</button></td>
    </tr>`).join('') || `<tr class="empty"><td colspan="8" class="muted">${esc(t('fw.empty'))}</td></tr>`;
  $$('#fwTable [data-del]').forEach((b) => { b.onclick = (e) => { e.stopPropagation(); del(b.dataset.del); }; });
  $$('#fwTable [data-note]').forEach((b) => { b.onclick = (e) => { e.stopPropagation(); editNote(b.dataset.note); }; });
}

async function del(name) {
  const v = await ask({ title: t('fw.delete_title'), html: `<pre class="cmdlist">DELETE /api/fw/${esc(name)}</pre>`,
    buttons: [{ label: t('common.cancel'), value: null, autofocus: true }, { label: t('fw.delete'), value: 'ok', kind: 'danger-fill' }] });
  if (v !== 'ok') return;
  try { await api('/api/fw/' + encodeURIComponent(name), undefined, 'DELETE'); toast(t('fw.deleted', { n: name })); }
  catch (e) { toast(errText(e), 5000); }
  await loadFw(); render();
}

async function editNote(name) {
  const f = FW.files.find((x) => x.name === name); if (!f) return;
  const v = await ask({ title: name, html: `<label class="stack"><span>${esc(t('fw.note'))}</span><textarea id="fwNoteIn" class="ctl" rows="3" maxlength="500">${esc(f.note || '')}</textarea></label>`,
    buttons: [{ label: t('common.cancel'), value: null }, { label: t('lbl.save'), value: 'ok', kind: 'primary' }] });
  if (v !== 'ok') return;
  const note = (document.getElementById('fwNoteIn') || {}).value;
  try { await api('/api/fw/' + encodeURIComponent(name), { note: note || '' }); } catch (e) { toast(errText(e), 5000); }
  await loadFw(); render();
}

async function put(file, overwrite) {
  const buf = await file.arrayBuffer();
  const r = await fetch(apiUrl('/api/fw/' + encodeURIComponent(file.name) + (overwrite ? '?overwrite=1' : '')),
    { method: 'PUT', headers: { 'Content-Type': 'application/octet-stream' }, body: buf });
  let j = {}; try { j = await r.json(); } catch (e) { /* empty */ }
  return { status: r.status, j };
}

async function upload(files) {
  for (const f of files) {
    if (!/\.bin$/i.test(f.name)) { toast(t('fw.not_bin', { n: f.name }), 4000); continue; }
    if (f.size > FW.max) { toast(t('code.TOO_LARGE') + ' · ' + f.name, 5000); continue; }
    let { status, j } = await put(f, false);
    if (status === 409 && j.code === 'EXISTS') {
      const v = await ask({ title: t('fw.exists_title'), html: `<pre class="cmdlist">${esc(f.name)}</pre>`,
        buttons: [{ label: t('common.cancel'), value: null, autofocus: true }, { label: t('fw.overwrite'), value: 'ok', kind: 'danger-fill' }] });
      if (v !== 'ok') continue;
      ({ status, j } = await put(f, true));
    }
    if (status === 200) toast(t('fw.uploaded', { n: f.name, id: j.file.fwid || '—' }));
    else toast((j.code ? t('code.' + j.code) : 'HTTP ' + status) + ' · ' + f.name, 5000);
  }
  await loadFw(); render();
}

export function initFw() {
  $('#fwFile').onchange = (e) => { upload(Array.from(e.target.files)); e.target.value = ''; };
  const dz = $('#fwDrop');
  dz.addEventListener('dragover', (e) => { e.preventDefault(); dz.classList.add('over'); });
  dz.addEventListener('dragleave', () => dz.classList.remove('over'));
  dz.addEventListener('drop', (e) => { e.preventDefault(); dz.classList.remove('over'); upload(Array.from(e.dataTransfer.files || [])); });
  dz.addEventListener('click', () => $('#fwFile').click());
  dz.addEventListener('keydown', (e) => { if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); $('#fwFile').click(); } });
  const help = () => { const h = $('#fwHelp'); h.dataset.tip = t('fw.help'); h.setAttribute('aria-label', t('fw.help')); };
  help();
  on('route', async (r) => { if (r === 'control') { await loadFw(); render(); } });
  on('lang', () => { help(); if (S.route === 'control') render(); });
  on('tz', () => { if (S.route === 'control') render(); });
  loadFw().then(render);
}
