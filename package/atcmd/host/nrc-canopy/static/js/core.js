/* Shared helpers and state for the Canopy WebUI modules. */
import { t } from './i18n.js';
export const $ = (s, root) => (root || document).querySelector(s);
export const $$ = (s, root) => Array.from((root || document).querySelectorAll(s));

// one state object for every view; views keep their own private state next to their code
export const S = {
  state: null,            // GET /api/state
  conn: null,             // GET /api/connection
  route: 'map',
  tz: 'local',            // 'local' | 'kst'
  since: 0,
  reduced: window.matchMedia('(prefers-reduced-motion: reduce)').matches,
  site: '',               // '' = this Canopy; else a site's name (sites.js): the views talk to it through the proxy
};
try { S.site = localStorage.getItem('canopy-site') || ''; } catch (e) { /* storage blocked */ }

/* apiUrl(): the path a view's request goes to. With a site picked, /api/... becomes /api/sites/<site>/api/... (passed
   on to that root's Canopy, canopy/sites.py) - but for what belongs to this Canopy itself: its login, users, audit,
   backup, the site list, the Planner. */
const LOCAL_ONLY = /^\/api\/(auth|users|audit|backup|restore|sites|planner)(\/|\?|$)/;
export function apiUrl(path) {
  return S.site && path.startsWith('/api/') && !LOCAL_ONLY.test(path) ? '/api/sites/' + encodeURIComponent(S.site) + path : path;
}

// a tiny event bus: 'state', 'conn', 'route', 'lang', 'tz'
const bus = new EventTarget();
export const on = (name, fn) => bus.addEventListener(name, (e) => fn(e.detail));
export const emit = (name, detail) => bus.dispatchEvent(new CustomEvent(name, { detail }));

/* api(): JSON in, JSON out. A non-2xx answer throws an Error carrying .status, .body and .code (the server's machine
   code, docs/api.md "Codes"; i18n.js errText() words it), so a caller can tell 501 (this root's firmware has no
   command: do not retry) from a real failure. */
export async function api(path, body, method) {
  // X-Canopy-UI: a 401 comes back without WWW-Authenticate (the page's own login form, not the browser's).
  // Every write is JSON, an empty one too: the server refuses another Content-Type (415 CONTENT_TYPE; CSRF)
  const m = method || (body !== undefined ? 'POST' : 'GET');
  const opt = m !== 'GET'
    ? { method: m, headers: { 'Content-Type': 'application/json', 'X-Canopy-UI': '1' }, body: JSON.stringify(body === undefined ? {} : body) }
    : { method: m, headers: { 'X-Canopy-UI': '1' } };
  let r;
  // no answer at all (the service restarting, the network gone): say that, not the browser's "Failed to fetch"
  try { r = await fetch(apiUrl(path), opt); } catch (e) {
    const err = new Error(t('net.down')); err.status = 0; err.body = {}; err.code = null; err.netDown = true;
    throw err;
  }
  let j = {};
  try { j = await r.json(); } catch (e) { /* empty */ }
  // a 401 of this Canopy (not a site's answer passed through: that is the site's token, not this login)
  if (r.status === 401 && !/^\/api\/auth\//.test(path) && apiUrl(path) === path) emit('auth-401', path);
  if (!r.ok) {
    const err = new Error(j.reason || j.error || (j.errors ? Object.entries(j.errors).map(([k, v]) => k + ': ' + v).join('; ') : 'HTTP ' + r.status));
    err.status = r.status; err.body = j; err.code = j.code || null;
    throw err;
  }
  return j;
}
export const sleep = (ms) => new Promise((res) => setTimeout(res, ms));
// the browsers' own words for "no answer" (an upload's or import's plain fetch) -> what it means here
const NET_ERR = /Failed to fetch|NetworkError when attempting to fetch resource\.?|Load failed/g;
export function toast(msg, ms) {
  const el = $('#toast');
  el.textContent = String(msg ?? '').replace(NET_ERR, () => t('net.down')); el.classList.add('show');
  clearTimeout(el._h); el._h = setTimeout(() => el.classList.remove('show'), ms || 2800);
}
export const esc = (s) => String(s ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
export const has = (v) => v !== null && v !== undefined;
export function band(r) { if (!has(r)) return 'unknown'; return r >= -60 ? 'good' : r >= -70 ? 'ok' : r >= -80 ? 'weak' : 'bad'; }
export function trunc(s, n) { s = String(s ?? ''); return s.length > n ? s.slice(0, n - 1) + '…' : s; }
export function fmtNum(v) { return (v === null || v === undefined) ? '—' : String(v); }
export function fmtAge(sec) {
  if (sec === null || sec === undefined) return '—';
  sec = Math.max(0, Math.round(sec));
  if (sec < 60) return sec + 's';
  if (sec < 3600) return Math.floor(sec / 60) + 'm ' + (sec % 60) + 's';
  if (sec < 86400) return Math.floor(sec / 3600) + 'h ' + Math.floor((sec % 3600) / 60) + 'm';
  return Math.floor(sec / 86400) + 'd ' + Math.floor((sec % 86400) / 3600) + 'h';
}
export function fmtUptime(s) {
  if (s === null || s === undefined) return '—';
  const d = Math.floor(s / 86400), h = Math.floor((s % 86400) / 3600), m = Math.floor((s % 3600) / 60);
  return d ? `${d}d ${h}h` : h ? `${h}h ${m}m` : `${m}m`;
}
export function fmtPeriod(s) { return s < 60 ? s + ' s' : s < 3600 ? (s / 60) + ' min' : (s / 3600) + ' h'; }
export function fmtBytes(b) { return b >= 1048576 ? (b / 1048576).toFixed(2) + ' MiB' : b >= 1024 ? (b / 1024).toFixed(1) + ' KiB' : b + ' B'; }

// times: the browser's zone or KST (the bench / field is in Korea while the PC may not be)
const tzOpt = () => (S.tz === 'kst' ? { timeZone: 'Asia/Seoul' } : {});
export function fmtTime(ts) { return ts ? new Date(ts * 1000).toLocaleTimeString('en-GB', Object.assign({ hour12: false }, tzOpt())) : '—'; }
export function fmtDateTime(ts) {
  if (!ts) return '—';
  return new Date(ts * 1000).toLocaleString('sv-SE', Object.assign({ hour12: false }, tzOpt())) + (S.tz === 'kst' ? ' KST' : '');
}
export const caps = () => (S.conn && S.conn.capabilities) || {};
