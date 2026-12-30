/* Canopy WebUI entry: i18n, the left navigation, the hash router, the state / connection / event loops. */
import { runtimeHtml, runtimeStrip } from './runtime.js';
import { $, $$, S, on, emit, api, sleep, fmtAge } from './core.js';
import { initI18n, applyI18n, setLang, getLang, t } from './i18n.js';
import { initDialog } from './dialog.js';
import { initMap, mapFailed, renderMapView, setRefresher, gateBtn } from './map.js';
import { initLog, eventsLoop } from './log.js';
import { initFota } from './fota.js';
import { initFw } from './fw.js';
import { initChain } from './chain.js';
import { initSend } from './send.js';
import { initIface } from './iface.js';
import { initSettings } from './settings.js';
import { initLabels } from './labels.js';
import { initPalette } from './palette.js';
import { initTour, relabelTour } from './tour.js';
import { rootStatus, wireRootButtons } from './rootctl.js';
import { initEvents } from './events.js';
import { initDiag } from './diag.js';
import { initHistory } from './history.js';
import { initReplay } from './replay.js';
import { initFloor } from './floor.js';
import { initDiff } from './diff.js';
import { initPlanner } from './planner.js';
import { initAuth } from './auth.js';
import { initSites } from './sites.js';
import { initMobile } from './mobile.js';

const ROUTES = ['map', 'nodes', 'iface', 'settings', 'control', 'fw', 'calc', 'events', 'replay', 'log', 'sites'];
/* six main tabs; the other views are sub pages of one of them (a sub nav row on top), their old #/ links still work.
   The firmware library lives in Control > Node FOTA: #/fw opens that. */
export const PARENT = { log: 'events', iface: 'settings', sites: 'settings', calc: 'settings' };
const SUBS = { events: ['events', 'log'], settings: ['settings', 'iface', 'sites', 'calc'] };
const SUB_KEY = { events: 'nav.sub_events', log: 'nav.log', settings: 'nav.sub_settings', iface: 'nav.iface', sites: 'nav.sites', calc: 'nav.calc' };

// ---------------------------------------------------------------- preferences
function applyTheme(th, remember) {
  th = th === 'light' ? 'light' : 'dark';
  document.documentElement.dataset.theme = th;
  $('#themeToggle').setAttribute('aria-pressed', th === 'light');
  if (remember) { try { localStorage.setItem('canopy-theme', th); } catch (e) { /* storage blocked */ } }
}
function setTz(tz, remember) {
  S.tz = tz === 'kst' ? 'kst' : 'local';
  $$('#tzSeg button').forEach((b) => { const on2 = b.dataset.tz === S.tz; b.classList.toggle('on', on2); b.setAttribute('aria-pressed', on2); });
  $('#tzCompact').textContent = S.tz === 'kst' ? 'KST' : 'LOC';
  if (remember) { try { localStorage.setItem('canopy-tz', S.tz); } catch (e) { /* storage blocked */ } emit('tz', S.tz); }
}
function syncLangSeg() {
  $$('#langSeg button').forEach((b) => { const on2 = b.dataset.lang === getLang(); b.classList.toggle('on', on2); b.setAttribute('aria-pressed', on2); });
  $('#langCompact').textContent = getLang() === 'ko' ? 'KO' : 'EN';
}

// ---------------------------------------------------------------- router
function route() {
  const r = (location.hash.match(/^#\/(\w+)/) || [])[1];
  if (r === 'fw') { setCtab('chain', true); location.replace('#/control'); return; }
  const name = ROUTES.includes(r) ? r : 'map';
  const top = PARENT[name] || name;
  S.route = name;
  $$('[data-view]').forEach((v) => { v.hidden = v.dataset.view !== name; });
  $$('#nav [data-route]').forEach((a) => {
    if (a.dataset.route === top) a.setAttribute('aria-current', 'page'); else a.removeAttribute('aria-current');
  });
  renderSubnav(name, top);
  document.title = t('nav.' + name) + ' · Canopy';
  emit('route', name);
}

function renderSubnav(name, top) {
  const el = $('#subnav'), subs = SUBS[top];
  el.hidden = !subs;
  el.innerHTML = subs ? subs.map((r) => `<a href="#/${r}"${r === name ? ' aria-current="page"' : ''}>${t(SUB_KEY[r])}</a>`).join('') : '';
}

/* "?" help bubbles: open on the side with room and no wider than that room (a bubble never runs off the screen) */
function placeTip(e) {
  const b = e.target && e.target.closest && e.target.closest('.help');
  if (!b) return;
  const r = b.getBoundingClientRect(), vw = window.innerWidth, vh = window.innerHeight;
  const right = vw - r.right, left = r.left;
  const useLeft = right < 440 && left > right;
  b.classList.toggle('tip-left', useLeft);
  b.classList.toggle('tip-up', r.top > vh * 0.6);
  b.style.setProperty('--tipw', Math.max(160, Math.min(420, (useLeft ? left : right) - 36)) + 'px');
}

// ---------------------------------------------------------------- Control: Send | Node FOTA | Root FOTA | Polling
const CTABS = ['send', 'chain', 'canopy', 'poll'];
const rootFota = () => !!(S.conn && S.conn.capabilities && S.conn.capabilities.root_fwup);
function setCtab(tab, remember) {
  if (!CTABS.includes(tab) || (tab === 'canopy' && S.conn && !rootFota())) tab = 'send';
  S.ctab = tab;
  $$('#ctabs [data-ctab]').forEach((b) => { const o = b.dataset.ctab === tab; b.classList.toggle('on', o); b.setAttribute('aria-selected', o); });
  // the title under the tab bar: the tab shown (as a sub-navigated view's title is the page shown)
  $('#ctabTitle').dataset.i18n = 'ctab.' + tab; $('#ctabTitle').textContent = t('ctab.' + tab);
  $$('[data-cpane]').forEach((p) => { p.hidden = p.dataset.cpane !== tab; });
  if (remember) { try { localStorage.setItem('canopy-ctab', tab); } catch (e) { /* storage blocked */ } }
  emit('ctab', tab);
}

// ---------------------------------------------------------------- nav: interface chip, root block
function renderNav() {
  const c = S.conn;
  const chip = $('#navIface');
  const dot = $('#navIfaceDot'), txt = $('#navIfaceText');
  if (!c || c.adapter === 'none') {
    dot.className = 'dot idle'; txt.textContent = t('nav.not_connected');
  } else {
    const cfg = c.config || {}, src = c.source || {};
    const where = (cfg.port || src.port || src.file || '').replace(/^\/dev\//, '');
    dot.className = 'dot ' + (c.connected ? 'good' : 'weak');
    txt.textContent = t('iface.short.' + c.adapter) + (where ? ' · ' + where : '');
  }
  chip.title = c ? (c.detail || t('iface.' + c.adapter)) + (c.connected && c.since ? ' · ' + t('nav.connected_for', { t: fmtAge(Date.now() / 1000 - c.since) }) : '') : '';
  const st = rootStatus();
  $('#navRootState').textContent = t('root.st_' + st.key);
  $('#navRootState').className = 'nav-root-st ' + st.cls;
  $$('#navRoot [data-root-action]').forEach((b) => gateBtn(b, !!(c && c.capabilities && c.capabilities.root_control), 'root.no_cap'));
}

// ---------------------------------------------------------------- loops
let fastUntil = 0;
let lastTreeRead = null;
async function pollConn() {
  try { S.conn = await api('/api/connection'); } catch (e) { S.conn = null; }
  renderNav();
  const rf = rootFota();
  $('#ctabCanopy').hidden = !rf;
  if (!rf && S.ctab === 'canopy') setCtab('send', false);
  const rt = S.conn && S.conn.runtime;
  const sr = $('#sumRuntime');
  if (sr) sr.innerHTML = runtimeHtml(rt);
  const rs = $('#rtStrip');
  if (rs) rs.innerHTML = runtimeStrip(rt);
  rootFotaBanner(!!(S.conn && S.conn.rootfw_busy));
  // a new table from the root: the tree view now, not at the next state round
  if (rt && rt.tree_read && rt.tree_read !== lastTreeRead) { if (lastTreeRead !== null) refreshSoon(); lastTreeRead = rt.tree_read; }
  emit('conn', S.conn);
}
/* A Root FOTA locks every other action on the root (the server answers 409 BUSY_FOTA): a banner says so, and
 * <body data-root-busy> lets a view dim its controls. */
function rootFotaBanner(on) {
  let b = document.getElementById('rootFotaBusy');
  if (on && !b) {
    b = document.createElement('div');
    b.id = 'rootFotaBusy';
    b.setAttribute('role', 'status');
    b.style.cssText = 'position:sticky;top:0;z-index:70;padding:6px 12px;text-align:center;font-weight:600;' +
      'background:var(--warn-bg,#fff3cd);color:var(--warn-fg,#664d03);border-bottom:1px solid currentColor';
    b.style.cursor = 'pointer';
    b.onclick = () => { setCtab('canopy', true); location.hash = '#/control'; };
    document.body.prepend(b);
  }
  if (b) {
    b.hidden = !on;
    if (on) b.textContent = t('fota.rfu.busy_banner');
  }
  if (on) document.body.dataset.rootBusy = '1';
  else delete document.body.dataset.rootBusy;
}
async function connLoop() {
  for (;;) {
    await pollConn();
    await sleep(Date.now() < fastUntil ? 1000 : 3000);
  }
}
async function refreshState() {
  try { S.state = await api('/api/state'); emit('state', S.state); renderMapView(); }
  catch (e) { $('#navIfaceText').textContent = t(e.netDown ? 'net.down_short' : 'nav.server_down'); $('#navIfaceDot').className = 'dot bad'; }
}
let refreshTimer = null;
function refreshSoon() { clearTimeout(refreshTimer); refreshTimer = setTimeout(refreshState, 250); }
async function stateLoop() { for (;;) { await refreshState(); await sleep(2000); } }

// ---------------------------------------------------------------- boot
async function boot() {
  await initI18n();
  applyI18n(document);
  syncLangSeg();
  applyTheme(document.documentElement.dataset.theme, false);
  let tz = 'local';
  try { tz = localStorage.getItem('canopy-tz') || 'local'; } catch (e) { /* storage blocked */ }
  setTz(tz, false);

  $$('#langSeg button').forEach((b) => { b.onclick = () => setLang(b.dataset.lang); });
  $('#langCompact').onclick = () => setLang(getLang() === 'ko' ? 'en' : 'ko');
  $$('#tzSeg button').forEach((b) => { b.onclick = () => setTz(b.dataset.tz, true); });
  $('#tzCompact').onclick = () => setTz(S.tz === 'kst' ? 'local' : 'kst', true);
  $('#themeToggle').onclick = () => applyTheme(document.documentElement.dataset.theme === 'dark' ? 'light' : 'dark', true);
  $('#navIface').onclick = () => { location.hash = '#/iface'; };
  wireRootButtons($('#navRoot'));
  document.addEventListener('mouseover', placeTip);
  document.addEventListener('focusin', placeTip);
  on('lang', () => { syncLangSeg(); renderNav(); renderSubnav(S.route, PARENT[S.route] || S.route); document.title = t('nav.' + S.route) + ' · Canopy'; relabelTour(); });
  on('conn-poll', (d) => { if (d && d.fast) fastUntil = Date.now() + 15000; pollConn(); refreshSoon(); });

  initDialog();
  await initAuth();               // [auth] mode = basic: the login form first (resolves once logged in)
  await initSites();              // the site picked (S.site): every view below talks to it
  setRefresher(refreshSoon);
  // one view failing to start (the map without d3, ...) must not take the others down
  try { initMap(); } catch (e) { console.error('map', e); mapFailed(e); }
  const views = { labels: initLabels, log: initLog, fota: initFota, fw: initFw, chain: initChain, send: initSend,
    iface: initIface, settings: initSettings, palette: initPalette, events: initEvents, diag: initDiag,
    history: initHistory, replay: initReplay, floor: initFloor, diff: initDiff, planner: initPlanner, mobile: initMobile };
  Object.keys(views).forEach((k) => { try { views[k](); } catch (e) { console.error(k, e); } });
  $$('#ctabs [data-ctab]').forEach((b) => { b.onclick = () => setCtab(b.dataset.ctab, true); });
  on('ctab-set', (tab) => setCtab(tab, true));
  let ct = 'send';
  try { ct = localStorage.getItem('canopy-ctab') || 'send'; } catch (e) { /* storage blocked */ }
  setCtab(ct, false);
  window.addEventListener('hashchange', route);
  await pollConn();
  route();
  connLoop();
  stateLoop();
  eventsLoop(refreshSoon);
  initTour();
}
boot();
