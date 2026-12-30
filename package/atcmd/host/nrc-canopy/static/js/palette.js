/* Search palette (Ctrl+K / Cmd+K, or "/" outside a text field): nodes (MAC, label, group, hop, parent), groups,
   views and commands in one list; ↑ / ↓ move, Enter runs, Esc closes. The last picks come first while the field is
   empty (remembered in the browser). */
import { $, $$, S, emit, esc, toast, caps } from './core.js';
import { t, getLang, setLang } from './i18n.js';
import { selectNode } from './map.js';
import { G, groupHue } from './labels.js';
import { rootAction } from './rootctl.js';

const ROUTES = ['map', 'nodes', 'iface', 'settings', 'control', 'fw', 'calc', 'events', 'replay', 'sites', 'log'];
const RECENT_KEY = 'canopy-pal-recent';
const RECENT_MAX = 8;
const LIMIT = 60;
const P = { items: [], shown: [], active: 0, back: null };

function recent() { try { return JSON.parse(localStorage.getItem(RECENT_KEY) || '[]'); } catch (e) { return []; } }
function remember(id) {
  const r = [id].concat(recent().filter((x) => x !== id)).slice(0, RECENT_MAX);
  try { localStorage.setItem(RECENT_KEY, JSON.stringify(r)); } catch (e) { /* storage blocked */ }
}

const sleep = (ms) => new Promise((res) => setTimeout(res, ms));
async function goto(route) { if (S.route !== route) { location.hash = '#/' + route; await sleep(120); } }
const click = (sel) => { const el = $(sel); if (el && el.getAttribute('aria-disabled') !== 'true' && !el.disabled) { el.click(); return true; } return false; };

// ---------------------------------------------------------------- the items
function nodeItems() {
  if (!S.state) return [];
  return Object.values(S.state.nodes).filter((n) => !n.placeholder || n.is_root).map((n) => {
    const mac = n.placeholder ? (n.macs.ap || '') : n.mac;
    return {
      id: 'node:' + n.mac, kind: 'node', title: n.label, mac, st: n.status, groups: n.groups || [],
      sub: [mac, n.hop !== null && n.hop !== undefined ? 'hop ' + n.hop : '', n.parent_label ? '← ' + n.parent_label : ''].filter(Boolean).join(' · '),
      hay: { mac: [mac, n.macs && n.macs.ap, n.macs && n.macs.br].filter(Boolean).join(' ').toLowerCase(),
        label: [n.label, n.user_label, n.location].filter(Boolean).join(' ').toLowerCase(),
        group: (n.groups || []).join(' ').toLowerCase(), hop: n.hop,
        parent: [n.parent_label, n.parent && n.parent.replace(/^ph:/, '')].filter(Boolean).join(' ').toLowerCase(),
        note: (n.note || '').toLowerCase(), ip: (n.ip || '').toLowerCase() },
      run: async () => { await goto('map'); selectNode(n.mac, true); },
    };
  });
}
function groupItems() {
  const c = new Map();
  if (S.state) for (const n of Object.values(S.state.nodes)) for (const g of n.groups || []) c.set(g, (c.get(g) || 0) + 1);
  return [...c.entries()].map(([g, n]) => ({
    id: 'group:' + g, kind: 'group', title: g, sub: t('pal.group_hl') + ' · ' + n, group: g,
    hay: { group: g.toLowerCase() },
    run: async () => { G.hl.clear(); G.hl.add(g); G.hidden.delete(g); emit('groups-filter'); await goto('map'); },
  }));
}
function viewItems() {
  return ROUTES.map((r) => ({ id: 'view:' + r, kind: 'view', title: t('nav.' + r), sub: '#/' + r, hay: { label: (t('nav.' + r) + ' ' + r).toLowerCase() }, run: () => goto(r) }));
}
function commandItems() {
  const rc = !!caps().root_control;
  // the id (English) is searchable too, so "theme" or "restart" finds the command in either language
  const cmd = (id, title, run, ok, reason) => ({ id: 'cmd:' + id, kind: 'cmd', title, sub: ok === false ? reason : '', disabled: ok === false, hay: { label: (title + ' ' + id.replace(/-/g, ' ')).toLowerCase() }, run });
  const other = getLang() === 'ko' ? 'en' : 'ko';
  return [
    cmd('root-start', t('pal.cmd_root', { a: t('root.start') }), () => rootAction('start'), rc, t('root.no_cap')),
    cmd('root-stop', t('pal.cmd_root', { a: t('root.stop') }), () => rootAction('stop'), rc, t('root.no_cap')),
    cmd('root-restart', t('pal.cmd_root', { a: t('root.restart') }), () => rootAction('restart'), rc, t('root.no_cap')),
    cmd('settings-preview', t('pal.cmd_preview'), async () => { await goto('settings'); await sleep(250); if (!click('#cfgApply')) toast(t('pal.no_changes')); }),
    cmd('language-korean-english', t('pal.cmd_lang', { l: other === 'ko' ? '한국어' : 'English' }), () => setLang(other)),
    cmd('theme-dark-light', t('nav.theme'), () => click('#themeToggle')),
    cmd('timezone-kst-local', t('pal.cmd_tz', { z: S.tz === 'kst' ? 'Local' : 'KST' }), () => click('#tzCompact')),
    cmd('fit', t('map.fit'), async () => { await goto('map'); click('#fit'); }),
    cmd('reset-view', t('map.reset_view'), async () => { await goto('map'); click('#resetView'); }),
    cmd('labels-export', t('nodes.export'), () => click('#nlExport')),
    cmd('tour', t('nav.tour'), () => click('#tourBtn')),
  ];
}

// ---------------------------------------------------------------- matching
// terms are ANDed; "hop:2", "g:east" / "group:east", "p:N03" / "parent:N03" ask one field
function score(it, terms) {
  let s = 0;
  for (const raw of terms) {
    const m = raw.match(/^(hop|h|group|g|parent|p|mac|m):(.*)$/);
    const h = it.hay;
    if (m) {
      const f = { h: 'hop', g: 'group', p: 'parent', m: 'mac' }[m[1]] || m[1], v = m[2];
      if (f === 'hop') { if (h.hop === undefined || String(h.hop) !== v) return -1; s += 5; continue; }
      if (!h[f] || !h[f].includes(v)) return -1;
      s += 5; continue;
    }
    const vals = [h.label, h.mac, h.group, h.parent, h.note, h.ip, h.mac && h.mac.replace(/:/g, '')].filter(Boolean);
    let best = -1;
    for (const v of vals) {
      const i = v.indexOf(raw);
      if (i < 0) continue;
      best = Math.max(best, i === 0 ? 10 : (/[\s:·.-]/.test(v[i - 1]) ? 7 : 3));
    }
    if (best < 0) return -1;
    s += best;
  }
  return s;
}
function search(q) {
  const terms = q.trim().toLowerCase().split(/\s+/).filter(Boolean);
  const rec = recent();
  if (!terms.length) {
    const byId = new Map(P.items.map((it) => [it.id, it]));
    const rs = rec.map((id) => byId.get(id)).filter(Boolean).map((it) => Object.assign({}, it, { section: 'recent' }));
    const seen = new Set(rs.map((x) => x.id));
    return rs.concat(P.items.filter((it) => (it.kind === 'view' || it.kind === 'cmd') && !seen.has(it.id)));
  }
  const kindRank = { node: 0, group: 1, view: 2, cmd: 3 };
  return P.items.map((it) => { const s = score(it, terms); return { it, s: s < 0 ? s : s + (rec.includes(it.id) ? 2 : 0) }; }).filter((x) => x.s >= 0)
    .sort((a, b) => kindRank[a.it.kind] - kindRank[b.it.kind] || b.s - a.s || String(a.it.title).localeCompare(String(b.it.title), undefined, { numeric: true }))
    .slice(0, LIMIT).map((x) => x.it);
}

// ---------------------------------------------------------------- render
const SECTION = { recent: 'pal.recent', node: 'pal.nodes', group: 'pal.groups', view: 'pal.views', cmd: 'pal.commands' };
function render() {
  const list = $('#palList');
  P.shown = search($('#palIn').value);
  if (P.active >= P.shown.length) P.active = Math.max(0, P.shown.length - 1);
  let last = null, html = '';
  P.shown.forEach((it, i) => {
    const sec = it.section || it.kind;
    if (sec !== last) { html += `<li class="pal-sec" role="presentation">${esc(t(SECTION[sec]))}</li>`; last = sec; }
    const chips = (it.groups || []).map((g) => `<span class="gchip sm" style="--gh:${groupHue(g)}">${esc(g)}</span>`).join('');
    html += `<li id="pal-${i}" role="option" class="pal-it ${it.kind}${i === P.active ? ' on' : ''}${it.disabled ? ' dis' : ''}" aria-selected="${i === P.active}" aria-disabled="${!!it.disabled}" data-i="${i}">
      <span class="pal-k">${it.kind === 'node' ? `<span class="st ${esc(it.st)}"></span>` : it.kind === 'group' ? `<span class="gchip sm" style="--gh:${groupHue(it.group)}"></span>` : it.kind === 'view' ? '#' : '›'}</span>
      <span class="pal-t">${esc(it.title)}</span>${chips}<span class="pal-s mono">${esc(it.sub || '')}</span></li>`;
  });
  list.innerHTML = html || `<li class="pal-none" role="presentation">${esc(t('pal.none'))}</li>`;
  $('#palIn').setAttribute('aria-activedescendant', P.shown.length ? 'pal-' + P.active : '');
  $$('#palList .pal-it').forEach((li) => {
    li.onmousemove = () => { if (P.active !== +li.dataset.i) { P.active = +li.dataset.i; mark(); } };
    li.onclick = () => { P.active = +li.dataset.i; run(); };
  });
}
function mark() {
  $$('#palList .pal-it').forEach((li) => { const on2 = +li.dataset.i === P.active; li.classList.toggle('on', on2); li.setAttribute('aria-selected', on2); });
  $('#palIn').setAttribute('aria-activedescendant', 'pal-' + P.active);
  const el = $('#pal-' + P.active); if (el) el.scrollIntoView({ block: 'nearest' });
}
async function run() {
  const it = P.shown[P.active];
  if (!it) return;
  if (it.disabled) { toast(it.sub || t('caps.unsupported')); return; }
  remember(it.id);
  close(false);
  try { await it.run(); } catch (e) { toast(e.message); }
}

// ---------------------------------------------------------------- open / close
export function openPalette() {
  if ($('#dlg').open) return;
  const pal = $('#pal');
  if (!pal.hidden) { $('#palIn').select(); return; }
  P.back = document.activeElement;
  P.items = nodeItems().concat(groupItems(), viewItems(), commandItems());
  P.active = 0;
  pal.hidden = false;
  $('#palIn').value = '';
  $('#palIn').setAttribute('aria-expanded', 'true');
  render();
  $('#palIn').focus();
}
function close(restore) {
  $('#pal').hidden = true;
  $('#palIn').setAttribute('aria-expanded', 'false');
  if (restore !== false && P.back && P.back.focus) P.back.focus();
}

const typing = (el) => el && (el.isContentEditable || /^(INPUT|TEXTAREA|SELECT)$/.test(el.tagName));
export function initPalette() {
  document.addEventListener('keydown', (e) => {
    if ((e.ctrlKey || e.metaKey) && !e.altKey && !e.shiftKey && (e.key === 'k' || e.key === 'K')) { e.preventDefault(); openPalette(); return; }
    if (e.key === '/' && !e.ctrlKey && !e.metaKey && !e.altKey && !typing(e.target) && $('#pal').hidden && !$('#dlg').open && $('#tour').hidden) { e.preventDefault(); openPalette(); }
  });
  $('#palIn').addEventListener('input', () => { P.active = 0; render(); });
  $('#palIn').addEventListener('keydown', (e) => {
    if (e.key === 'ArrowDown') { e.preventDefault(); if (P.shown.length) { P.active = (P.active + 1) % P.shown.length; mark(); } }
    else if (e.key === 'ArrowUp') { e.preventDefault(); if (P.shown.length) { P.active = (P.active - 1 + P.shown.length) % P.shown.length; mark(); } }
    else if (e.key === 'PageDown') { e.preventDefault(); P.active = Math.min(P.shown.length - 1, P.active + 8); mark(); }
    else if (e.key === 'PageUp') { e.preventDefault(); P.active = Math.max(0, P.active - 8); mark(); }
    else if (e.key === 'Enter') { e.preventDefault(); run(); }
    else if (e.key === 'Escape') { e.preventDefault(); e.stopPropagation(); close(); }
    else if (e.key === 'Tab') e.preventDefault();
  });
  $('#pal').addEventListener('mousedown', (e) => { if (e.target === $('#pal')) close(); });
  $('#palBtn').onclick = openPalette;
}
