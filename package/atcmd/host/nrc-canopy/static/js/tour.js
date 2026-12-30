/* Guided tour: six anchored cards over a dimmed page, no library. Shown once (localStorage), restarted from
   the nav's "? Tour". */
import { $, S } from './core.js';
import { t } from './i18n.js';

const STEPS = [
  { route: 'iface', target: '#navIface', key: 'iface' },
  { route: 'iface', target: '#ifConnectRow', key: 'connect' },
  { route: 'map', target: '#mapWrap', key: 'map' },
  { route: 'map', target: '#side', key: 'node' },
  { route: 'settings', target: '#nav [data-route="settings"]', key: 'settings' },
  { route: 'control', target: '#nav [data-route="control"]', key: 'control' },
];
const FLAG = 'canopy-tour-done';
let idx = -1, prevFocus = null;

function done() {
  try { localStorage.setItem(FLAG, '1'); } catch (e) { /* storage blocked */ }
  idx = -1;
  $('#tour').hidden = true;
  document.removeEventListener('keydown', onKey, true);
  window.removeEventListener('resize', place);
  if (prevFocus && prevFocus.focus) prevFocus.focus();
}

function onKey(e) {
  if (idx < 0) return;
  if (e.key === 'Escape') { e.preventDefault(); e.stopPropagation(); done(); }
  else if (e.key === 'ArrowRight') { e.preventDefault(); go(idx + 1); }
  else if (e.key === 'ArrowLeft') { e.preventDefault(); go(idx - 1); }
}

function place() {
  if (idx < 0) return;
  const st = STEPS[idx];
  const el = document.querySelector(st.target);
  const spot = $('#tourSpot'), card = $('#tourCard');
  if (!el || !el.getBoundingClientRect().width) { spot.hidden = true; card.style.left = '50%'; card.style.top = '30%'; card.style.transform = 'translateX(-50%)'; return; }
  const r = el.getBoundingClientRect(), pad = 6;
  spot.hidden = false;
  Object.assign(spot.style, { left: (r.left - pad) + 'px', top: (r.top - pad) + 'px', width: (r.width + 2 * pad) + 'px', height: (r.height + 2 * pad) + 'px' });
  card.style.transform = '';
  const cw = card.offsetWidth, ch = card.offsetHeight, vw = window.innerWidth, vh = window.innerHeight, gap = 14;
  let x, y;
  if (r.right + gap + cw < vw - 8) { x = r.right + gap; y = r.top; }                  // right of it
  else if (r.bottom + gap + ch < vh - 8) { x = r.left; y = r.bottom + gap; }          // below
  else if (r.left - gap - cw > 8) { x = r.left - gap - cw; y = r.top; }                // left
  else { x = r.left + 16; y = r.top + 16; }                                            // inside (a big panel)
  x = Math.max(8, Math.min(vw - cw - 8, x)); y = Math.max(8, Math.min(vh - ch - 8, y));
  card.style.left = x + 'px'; card.style.top = y + 'px';
}

function go(i) {
  if (i < 0) return;
  if (i >= STEPS.length) { done(); return; }
  idx = i;
  const st = STEPS[i];
  if (S.route !== st.route) location.hash = '#/' + st.route;
  $('#tourStep').textContent = `${i + 1} / ${STEPS.length}`;
  $('#tourTitle').textContent = t('tour.' + st.key + '.title');
  $('#tourBody').textContent = t('tour.' + st.key + '.body');
  $('#tourPrev').disabled = i === 0;
  $('#tourNext').textContent = i === STEPS.length - 1 ? t('tour.finish') : t('tour.next');
  $('#tour').hidden = false;
  // the view renders on the route change: place once it has a size
  requestAnimationFrame(() => { place(); setTimeout(place, 180); });
  $('#tourNext').focus();
}

export function startTour() {
  prevFocus = document.activeElement;
  document.addEventListener('keydown', onKey, true);
  window.addEventListener('resize', place);
  go(0);
}

export function initTour() {
  $('#tourSkip').onclick = done;
  $('#tourNext').onclick = () => go(idx + 1);
  $('#tourPrev').onclick = () => go(idx - 1);
  $('#tourBtn').onclick = startTour;
  let seen = false;
  try { seen = localStorage.getItem(FLAG) === '1'; } catch (e) { seen = true; }
  if (!seen) setTimeout(startTour, 600);
}
export function relabelTour() { if (idx >= 0) go(idx); }
