/* How long things have been up and how fresh the tree is (GET /api/connection "runtime"): Canopy's own uptime, the
   root link's, the root's (its ROOT_UP as Canopy saw it; unknown when the root was up before Canopy), the last table
   read and the last node poll. Shown on the Interface view's root card and the map's summary. */
import { esc, fmtAge, fmtDateTime, has } from './core.js';
import { t } from './i18n.js';

const age = (rt, ts) => fmtAge(Math.max(0, rt.now - ts));
// the root's start: seen by this run (its ROOT_UP), or an earlier run's (root_up_from "history": the root has been up at
// most that long - a reset while Canopy was off is not known), or unknown
const rootAge = (rt) => (!rt.root_up ? null : rt.root_up_from === 'history'
  ? t('rt.ago_hist', { t: age(rt, rt.root_up) }) : t('rt.ago', { t: age(rt, rt.root_up) }));
const rootTip = (rt) => (!rt.root_up ? t('rt.unknown_tip') : fmtDateTime(rt.root_up) + (rt.root_up_from === 'history' ? '\n' + t('rt.hist_tip') : ''));
function row(label, value, title) {
  return `<span>${esc(label)}</span><span class="mono"${title ? ` title="${esc(title)}"` : ''}>${value}</span>`;
}

/* the map's one-line strip: Canopy up, the root's start (unknown when it was up before Canopy), the link, the last
   tree read */
export function runtimeStrip(rt) {
  if (!rt) return '';
  const it = (k, v, title) => `<span${title ? ` title="${esc(title)}"` : ''}>${esc(t(k))} <b>${v}</b></span>`;
  const root = rt.root_up ? esc(rootAge(rt)) : esc(t('rt.unknown'));
  const tr = rt.tree_read ? esc(t('rt.ago', { t: age(rt, rt.tree_read) })) + (rt.tree_read_ok === false ? ` <span class="bad">${esc(t('rt.failed'))}</span>` : '') : '—';
  return [it('rt.s_canopy', esc(age(rt, rt.canopy_started)), fmtDateTime(rt.canopy_started)),
    it('rt.s_root', root, rootTip(rt)),
    it('rt.s_link', rt.link_since ? esc(age(rt, rt.link_since)) : esc(t('rt.not_connected')), rt.link_since ? fmtDateTime(rt.link_since) : ''),
    it('rt.s_tree', tr, rt.tree_read ? fmtDateTime(rt.tree_read) : '')].join('');
}

export function runtimeHtml(rt) {
  if (!rt) return '';
  const rows = [row(t('rt.canopy'), esc(age(rt, rt.canopy_started)), fmtDateTime(rt.canopy_started))];
  rows.push(row(t('rt.link'), rt.link_since ? esc(age(rt, rt.link_since)) : esc(t('rt.not_connected')),
    rt.link_since ? fmtDateTime(rt.link_since) : ''));
  rows.push(row(t('rt.root'), rt.root_up ? esc(rt.root_up_from === 'history' ? rootAge(rt) : age(rt, rt.root_up))
    + (rt.root_up_restored ? ' · ' + esc(t('rt.restored')) : '')
    : `<span class="muted">${esc(t('rt.unknown'))}</span>`, rootTip(rt)));
  if (has(rt.tree_read) || rt.link_since) {
    const tr = rt.tree_read ? esc(t('rt.ago', { t: age(rt, rt.tree_read) })) + (rt.tree_read_ok === false ? ` <span class="bad">${esc(t('rt.failed'))}</span>`
      : has(rt.tree_rows) ? ' · ' + esc(t('rt.rows', { n: rt.tree_rows })) : '') : '—';
    rows.push(row(t('rt.tree_read'), tr, rt.tree_read ? fmtDateTime(rt.tree_read) : ''));
    const p = rt.node_poll_progress;
    let np = rt.node_poll ? esc(t('rt.ago', { t: age(rt, rt.node_poll) })) : '—';
    if (p) np += ' · ' + esc(t('rt.node_running', { a: p.asked, n: p.of }));
    else if (rt.node_hold_until && rt.node_hold_until > rt.now) np += ' · ' + esc(t('rt.node_hold', { t: fmtAge(rt.node_hold_until - rt.now) }));
    rows.push(row(t('rt.node_poll'), np, rt.node_poll ? fmtDateTime(rt.node_poll) : ''));
  }
  return `<div class="kvgrid rt">${rows.join('')}</div>`;
}
