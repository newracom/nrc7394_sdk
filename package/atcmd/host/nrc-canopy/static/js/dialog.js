/* One modal (<dialog>, so focus stays inside and Esc cancels). ask() resolves with the value of the button
   pressed, or null when cancelled. */
import { $, esc } from './core.js';
import { t } from './i18n.js';

let pending = null;

function dlg() { return $('#dlg'); }

export function ask({ title, html, buttons, wide }) {
  const d = dlg();
  if (pending) { pending(null); pending = null; }
  $('#dlgTitle').textContent = title || '';
  $('#dlgBody').innerHTML = html || '';
  d.classList.toggle('wide', !!wide);
  const foot = $('#dlgFoot');
  const bs = buttons || [{ label: t('common.close'), value: 'close', kind: 'primary' }];
  foot.innerHTML = bs.map((b, i) => `<button type="button" class="btn ${b.kind || ''}" data-i="${i}"${b.autofocus ? ' autofocus' : ''}>${esc(b.label)}</button>`).join('');
  return new Promise((resolve) => {
    pending = resolve;
    foot.querySelectorAll('button').forEach((el) => {
      el.onclick = () => { const v = bs[+el.dataset.i].value; close(); resolve(v); };
    });
    if (!d.open) d.showModal();
    const af = foot.querySelector('[autofocus]');
    if (af) af.focus();
  });
}

export function close() {
  const d = dlg();
  pending = null;
  if (d.open) d.close();
}

// the body of an open dialog can be updated in place (e.g. "applying…" -> results)
export function setBody(html) { $('#dlgBody').innerHTML = html; }

export function initDialog() {
  const d = dlg();
  d.addEventListener('cancel', () => { const p = pending; pending = null; if (p) p(null); });
  $('#dlgX').onclick = () => { const p = pending; close(); if (p) p(null); };
}
