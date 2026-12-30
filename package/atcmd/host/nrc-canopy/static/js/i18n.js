/* UI strings: static/i18n/{ko,en}.json, flat "area.name" keys, "{var}" placeholders.
   Markup: data-i18n (text), data-i18n-title, data-i18n-placeholder, data-i18n-aria (aria-label).
   Data (log lines, commands, MACs, versions) is never translated. */
import { emit } from './core.js';

const LANGS = ['ko', 'en'];
const dicts = {};
let lang = 'en';

function initialLang() {
  try {
    const saved = localStorage.getItem('canopy-lang');
    if (LANGS.includes(saved)) return saved;
  } catch (e) { /* storage blocked */ }
  return (navigator.language || '').toLowerCase().startsWith('ko') ? 'ko' : 'en';
}

async function load(l) {
  if (dicts[l]) return dicts[l];
  const r = await fetch('i18n/' + l + '.json', { cache: 'no-cache' });
  dicts[l] = await r.json();
  return dicts[l];
}

export async function initI18n() {
  lang = initialLang();
  await Promise.all([load(lang), load(lang === 'ko' ? 'en' : 'ko')]);
  document.documentElement.lang = lang;
}

export const getLang = () => lang;

export function t(key, vars) {
  let s = (dicts[lang] && dicts[lang][key]);
  if (s === undefined) s = (dicts.en && dicts.en[key]);
  if (s === undefined) return key;
  if (vars) s = s.replace(/\{(\w+)\}/g, (m, k) => (vars[k] !== undefined && vars[k] !== null ? String(vars[k]) : m));
  return s;
}
// a translation when the key exists, else the fallback (labels taken from server data)
export function tOr(key, fallback) {
  const s = (dicts[lang] && dicts[lang][key]) ?? (dicts.en && dicts.en[key]);
  return s === undefined ? fallback : s;
}

// a server code (docs/api.md "Codes") in this language: code.<CODE> with the answer's fields as {vars}; else the
// server's sentence
export function codeText(code, vars, fallback) {
  const k = 'code.' + code;
  const known = code && ((dicts[lang] && dicts[lang][k]) ?? (dicts.en && dicts.en[k]));
  return known ? t(k, vars) : (fallback || code || '');
}
// a control refused because the root runs without the Canopy module (gap root_no_canopy): that reason, not the code's
// generic text
export const errText = (e) => (e && e.code && e.body && e.body.gap === 'root_no_canopy' ? t('root.no_canopy')
  : e && e.code ? codeText(e.code, e.body, e.message) : (e && e.message) || '');

export function applyI18n(root) {
  const r = root || document;
  r.querySelectorAll('[data-i18n]').forEach((el) => { el.textContent = t(el.dataset.i18n); });
  r.querySelectorAll('[data-i18n-title]').forEach((el) => { el.title = t(el.dataset.i18nTitle); });
  r.querySelectorAll('[data-i18n-placeholder]').forEach((el) => { el.placeholder = t(el.dataset.i18nPlaceholder); });
  r.querySelectorAll('[data-i18n-aria]').forEach((el) => { el.setAttribute('aria-label', t(el.dataset.i18nAria)); });
  // a `?` help button: its tooltip (CSS ::after from data-tip) and its accessible name
  r.querySelectorAll('[data-i18n-tip]').forEach((el) => { el.dataset.tip = t(el.dataset.i18nTip); el.setAttribute('aria-label', el.dataset.tip); });
}

export async function setLang(l) {
  if (!LANGS.includes(l) || l === lang) return;
  await load(l);
  lang = l;
  try { localStorage.setItem('canopy-lang', l); } catch (e) { /* storage blocked */ }
  document.documentElement.lang = l;
  applyI18n(document);
  emit('lang', l);
}
