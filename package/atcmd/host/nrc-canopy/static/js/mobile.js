/* Phones (<= 768 px, style.css "P6: mobile"): the top bar (view name, search, bell, more), the navigation as the bottom
   tab bar and, behind "more", a sheet with the rest of it (language, time zone, theme, site, interface, root, tour,
   user); data tables as cards (each cell labelled with its column, data-label); the map's side panel starts closed
   (it opens as a bottom sheet when a node is picked). */
import { $, $$, S, on } from './core.js';
import { t } from './i18n.js';

const MQ = window.matchMedia('(max-width: 768px)');

function sheet(open) {
  document.body.classList.toggle('msheet', open);
  $('#mshade').hidden = !open;
  $('#mbMore').setAttribute('aria-expanded', String(open));
}

// every data table's cells get their column's name (the card layout shows it before the value)
let pending = 0;
function label() {
  pending = 0;
  if (!MQ.matches) return;
  $$('table.data').forEach((tb) => {
    const heads = $$('thead th', tb).map((th) => th.textContent.trim());
    if (!heads.length) return;
    $$('tbody tr', tb).forEach((tr) => {
      Array.from(tr.children).forEach((td, i) => { const h = heads[i] || ''; if (td.dataset.label !== h) td.dataset.label = h; });
    });
  });
}
const relabel = () => { if (!pending) pending = setTimeout(label, 200); };

function title() { $('#mbarTitle').textContent = t('nav.' + S.route) + (S.site ? ' · ' + S.site : ''); }

export function initMobile() {
  $('#mbMore').onclick = () => sheet(!document.body.classList.contains('msheet'));
  $('#mshade').onclick = () => sheet(false);
  $('#mbSearch').onclick = () => $('#palBtn').click();
  $('#mbBell').onclick = () => $('#bellBtn').click();
  document.addEventListener('keydown', (e) => { if (e.key === 'Escape' && document.body.classList.contains('msheet')) sheet(false); });
  $$('#nav a, #nav button').forEach((el) => el.addEventListener('click', () => { if (MQ.matches && el.id !== 'langCompact' && el.id !== 'tzCompact' && el.id !== 'themeToggle') sheet(false); }));
  // the bell's badge, mirrored
  const badge = $('#bellBadge'), mb = $('#mbBellBadge');
  const sync = () => { mb.hidden = badge.hidden; mb.textContent = badge.textContent; mb.className = badge.className; };
  new MutationObserver(sync).observe(badge, { attributes: true, childList: true, characterData: true, subtree: true });
  sync();
  new MutationObserver(relabel).observe($('#main'), { childList: true, subtree: true });
  // the side panel is a bottom sheet here: closing the node closes the sheet too
  const closeSide = () => { if (MQ.matches && !$('#workspace').classList.contains('side-collapsed')) $('#toggleRight').click(); };
  $('#dClose').addEventListener('click', closeSide);
  on('route', () => { title(); sheet(false); relabel(); });
  on('lang', () => { title(); relabel(); });
  const start = () => {
    document.body.classList.toggle('mobile', MQ.matches);
    if (MQ.matches && !$('#workspace').classList.contains('side-collapsed')) $('#toggleRight').click();
    if (!MQ.matches) sheet(false);
    relabel();
  };
  if (MQ.addEventListener) MQ.addEventListener('change', start); else MQ.addListener(start);
  start();
  title();
}
