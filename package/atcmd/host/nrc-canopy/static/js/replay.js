/* Replay (P5): a past stretch of the tree, read only, next to the live source (which keeps running). The server folds
   the history (or a session recording) into a base state plus frames (GET /api/replay); the page plays them: a time
   slider, play / pause / step, 1x / 10x / 60x, the tree, the KPIs and the events up to the time shown. */
import { $, $$, S, on, emit, api, apiUrl, esc, has, band, fmtDateTime, fmtBytes, sleep } from './core.js';
import { t, errText } from './i18n.js';
import { makeTreeView, nodesFromState, legendHtml } from './treeview.js';
import { dailySvg, wireDaily, stText } from './history.js';

const R = { sources: null, src: 'history', data: null, pos: 0, state: {}, playing: false, speed: 10, cur: 0,
  timer: null, view: null, day: null, loading: false, lastPaint: 0 };
const FRAME_S = 5;              // the finest frame asked for; a longer range is downsampled by the server
const FEED_N = 80;

const pad = (n) => String(n).padStart(2, '0');
export function toInput(ts) {
  if (!has(ts)) return '';
  const d = new Date(ts * 1000);
  return `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())}T${pad(d.getHours())}:${pad(d.getMinutes())}`;
}
export function fromInput(v) { const ms = new Date(v).getTime(); return Number.isFinite(ms) ? ms / 1000 : null; }
const fmtSpan = (s) => (s >= 86400 ? (s / 86400).toFixed(1) + ' d' : s >= 3600 ? (s / 3600).toFixed(1) + ' h' : s >= 60 ? Math.round(s / 60) + ' min' : Math.round(s) + ' s');

// ---------------------------------------------------------------- sources, the daily chart
async function loadSources() {
  try { R.sources = await api('/api/replay/sources'); } catch (e) { R.sources = null; return; }
  const sel = $('#rpSource'), keep = sel.value || R.src;
  const h = R.sources.history;
  const opts = [`<option value="history">${esc(t('replay.src_history'))}${h.from ? ' · ' + esc(fmtDateTime(h.from).slice(0, 10)) + ' – ' + esc(fmtDateTime(h.to).slice(0, 10)) : ' · ' + esc(t('hist.no_days'))}</option>`];
  for (const s of R.sources.sessions) {
    opts.push(`<option value="session:${esc(s.name)}">${esc(t('replay.src_session'))} ${esc(s.name)} · ${esc(fmtBytes(s.bytes))}${s.from && s.to ? ' · ' + esc(fmtSpan(s.to - s.from)) : ''}${s.current ? ' · ' + esc(t('replay.recording')) : ''}</option>`);
  }
  sel.innerHTML = opts.join('');
  sel.value = [...sel.options].some((o) => o.value === keep) ? keep : 'history';
  R.src = sel.value;
  try {
    const d = await api('/api/history/daily?days=14');
    $('#rpDaily').innerHTML = dailySvg(d.days, null, R.day);
    wireDaily($('#rpDaily'), pickDay);
    const st = d.store;
    $('#rpStore').textContent = t('replay.store', { n: st.files, size: fmtBytes(st.bytes), max: fmtBytes(st.max_bytes), days: st.days })
      + (st.suspended ? ' · ' + t('hist.suspended') : '') + (st.enabled ? '' : ' · ' + t('hist.off'));
  } catch (e) { $('#rpDaily').innerHTML = `<div class="bad small">${esc(errText(e))}</div>`; }
}
function span() {
  if (R.src === 'history') { const h = R.sources && R.sources.history; return h && h.from ? [h.from, h.to] : null; }
  const s = R.sources && R.sources.sessions.find((x) => 'session:' + x.name === R.src);
  return s && s.from ? [s.from, s.to] : null;
}
function setRange(a, b) { $('#rpFrom').value = toInput(a); $('#rpTo').value = toInput(b); }
function pickDay(day) {
  R.day = day;
  const a = new Date(+day.slice(0, 4), +day.slice(4, 6) - 1, +day.slice(6, 8)).getTime() / 1000;
  $('#rpSource').value = 'history'; R.src = 'history';
  setRange(a, Math.min(a + 86400, Date.now() / 1000));
  $$('#rpDaily .hs-day').forEach((g) => g.classList.toggle('on', g.dataset.day === day));
  load();
}
function preset(p) {
  // the last hour / day of the source (a recording: of its own end), never before its first record
  const sp = span(), now = Date.now() / 1000;
  const end = sp && R.src !== 'history' ? sp[1] : now;
  const lo = sp ? sp[0] : -Infinity;
  if (p === 'all' && sp) setRange(sp[0], R.src === 'history' ? Math.max(sp[1], now) : sp[1]);
  else if (p === 'h1') setRange(Math.max(lo, end - 3600), end);
  else if (p === 'd1') setRange(Math.max(lo, end - 86400), end);
}

// ---------------------------------------------------------------- load and fold
async function load() {
  if (R.loading) return;
  let a = fromInput($('#rpFrom').value), b = fromInput($('#rpTo').value);
  if (!has(a) || !has(b) || a >= b) { $('#rpMsg').textContent = t('replay.bad_range'); return; }
  stop();
  R.loading = true;
  $('#rpLoad').disabled = true;
  const n = Math.max(2, Math.min((R.sources && R.sources.frames_max) || 3000, Math.ceil((b - a) / FRAME_S)));
  const url = `/api/replay?source=${encodeURIComponent(R.src)}&from=${a}&to=${b}&frames=${n}`;
  try {
    for (let i = 0; i < 600; i++) {
      const r = await fetch(apiUrl(url));
      const j = await r.json();
      if (r.status === 202) { $('#rpMsg').textContent = t('replay.building', { p: Math.round(100 * (j.progress || 0)), n: j.lines || 0 }); await sleep(800); continue; }
      if (!r.ok) { const e = new Error(j.error || 'HTTP ' + r.status); e.code = j.code; e.body = j; throw e; }
      R.data = j;
      break;
    }
  } catch (e) { $('#rpMsg').textContent = errText(e); R.loading = false; $('#rpLoad').disabled = false; return; }
  R.loading = false; $('#rpLoad').disabled = false;
  const d = R.data;
  if (!d) return;
  $('#rpMsg').textContent = t('replay.loaded', { n: d.frames.length, step: fmtSpan(d.step), ev: d.events.length }) + (d.events_truncated ? ' · ' + t('replay.ev_truncated') : '');
  $('#rpSlider').max = d.frames.length;
  R.view.refit();
  R.pos = 0;
  seek(0);
  if (R.src !== 'history') loadSources();
}
function timeAt(p) { const d = R.data; return p <= 0 ? d.from : d.frames[Math.min(p, d.frames.length) - 1].ts; }
function apply(f) {
  for (const [m, v] of Object.entries(f.set)) R.state[m] = v;
  for (const m of f.del || []) delete R.state[m];
}
function seek(p, fromPlay) {
  const d = R.data;
  if (!d) return;
  p = Math.max(0, Math.min(d.frames.length, p | 0));
  if (p < R.pos || p === 0) {
    R.state = {};
    for (const [m, v] of Object.entries(d.base)) R.state[m] = v.slice();
    for (let i = 0; i < p; i++) apply(d.frames[i]);
  } else for (let i = R.pos; i < p; i++) apply(d.frames[i]);
  R.pos = p;
  if (!fromPlay) R.cur = timeAt(p);
  paint();
}

// ---------------------------------------------------------------- play
function stop() { R.playing = false; clearInterval(R.timer); R.timer = null; syncPlay(); }
function play() {
  if (!R.data) return;
  if (R.pos >= R.data.frames.length) seek(0);
  R.playing = true; syncPlay();
  let last = performance.now();
  R.timer = setInterval(() => {
    const now = performance.now();
    R.cur += R.speed * (now - last) / 1000;
    last = now;
    const fr = R.data.frames;
    let p = R.pos;
    while (p < fr.length && fr[p].ts <= R.cur) p++;
    if (p !== R.pos) seek(p, true); else paintTime();
    if (p >= fr.length) stop();
  }, 200);
}
function syncPlay() {
  const b = $('#rpPlay');
  b.textContent = R.playing ? '❚❚' : '▶';
  b.setAttribute('aria-label', t(R.playing ? 'replay.pause' : 'replay.play'));
  b.title = t(R.playing ? 'replay.pause' : 'replay.play');
}

// ---------------------------------------------------------------- paint
function paintTime() {
  if (!R.data) return;
  $('#rpTime').textContent = fmtDateTime(R.playing ? R.cur : timeAt(R.pos));
  if (document.activeElement !== $('#rpSlider')) $('#rpSlider').value = R.pos;
}
function feedText(e) {
  if (e.kind === 'parent') return t('hist.r.parent', { from: e.from_label || e.from || '—', to: e.to_label || e.to || '—' });
  if (e.kind === 'status') return t('hist.r.status', { from: stText(e.from), to: stText(e.to) });
  return `${t('evc.k.' + e.kind)} · ${e.text || ''}`;
}
function paint() {
  const d = R.data;
  if (!d) return;
  paintTime();
  const nodes = nodesFromState(R.state, d.labels, d.roots);
  R.view.render(nodes);
  const cnt = { online: 0, stale: 0, gone: 0, left: 0, unreported: 0 };
  let worst = null, maxHop = null, total = 0;
  for (const n of Object.values(nodes)) {
    if (n.placeholder) continue;
    total++;
    if (n.status in cnt) cnt[n.status]++;
    if (n.status === 'online' && has(n.rssi) && (!worst || n.rssi < worst.rssi)) worst = n;
    if (has(n.hop) && n.hop >= 0 && (maxHop === null || n.hop > maxHop)) maxHop = n.hop;
  }
  let moves = 0;
  for (let i = 0; i < R.pos; i++) moves += d.series[i][6];
  const tiles = [
    [t('kpi.online'), cnt.online, 'online'], [t('kpi.stale'), cnt.stale, 'stale'], [t('hist.st.gone'), cnt.gone, 'disc'],
    [t('hist.st.left'), cnt.left, 'left'], [t('replay.total'), total, ''],
    [t('kpi.worst'), worst ? worst.rssi + ' dBm' : '—', worst ? band(worst.rssi) : '', worst ? worst.label : ''],
    [t('replay.max_hop'), has(maxHop) ? maxHop : '—', ''], [t('replay.moves'), moves, '', t('replay.moves_sub')],
  ];
  $('#rpKpis').innerHTML = tiles.map(([l, v, c, sub]) => `<div class="kpi"><div class="label">${esc(l)}</div><div class="value ${c}">${esc(v)}</div>${sub ? `<div class="sub">${esc(sub)}</div>` : ''}</div>`).join('');
  // the events up to the time shown, newest first; those of the last frame marked new
  const tNow = timeAt(R.pos), tPrev = timeAt(R.pos - 1);
  let hi = d.events.length;
  while (hi > 0 && d.events[hi - 1].ts > tNow) hi--;
  const evs = d.events.slice(Math.max(0, hi - FEED_N), hi).reverse();
  $('#rpFeed').innerHTML = evs.map((e) => {
    const cls = e.kind === 'status' ? (e.to === 'gone' || e.to === 'left' ? 'alert' : e.to === 'online' ? 'join' : 'roam') : e.kind === 'parent' ? 'roam' : (e.sev && e.sev !== 'info' ? 'reboot' : 'join');
    return `<li class="${cls}${R.pos > 0 && e.ts > tPrev ? ' fresh' : ''}"><span class="t" title="${esc(fmtDateTime(e.ts))}">${esc(fmtDateTime(e.ts).slice(11, 19))}</span><b>${esc(e.mac ? (d.labels[e.mac] || e.mac) : t('replay.tree'))}</b> ${esc(feedText(e))}</li>`;
  }).join('') || `<li class="muted">${esc(t('replay.no_events'))}</li>`;
}

export function initReplay() {
  R.view = makeTreeView($('#rpTree'), { onPick: (mac) => { if (S.state && S.state.nodes[mac]) emit('select-node', mac); } });
  $('#rpLegend').innerHTML = legendHtml();
  $('#rpSource').onchange = (e) => { R.src = e.target.value; const sp = span(); if (sp && R.src !== 'history') setRange(sp[0], sp[1]); };
  $$('#rpPresets button').forEach((b) => { b.onclick = () => preset(b.dataset.p); });
  $('#rpLoad').onclick = load;
  $('#rpPlay').onclick = () => (R.playing ? stop() : play());
  $('#rpBack').onclick = () => { stop(); seek(R.pos - 1); };
  $('#rpFwd').onclick = () => { stop(); seek(R.pos + 1); };
  $('#rpSlider').oninput = (e) => { stop(); seek(+e.target.value); };
  $('#rpFit').onclick = () => R.view.fit(250);
  $$('#rpSpeed button').forEach((b) => {
    b.onclick = () => {
      R.speed = +b.dataset.x;
      $$('#rpSpeed button').forEach((x) => { x.classList.toggle('on', x === b); x.setAttribute('aria-pressed', x === b); });
    };
  });
  document.addEventListener('keydown', (e) => {
    if (S.route !== 'replay' || R.tab !== 'replay' || !R.data || /INPUT|SELECT|TEXTAREA/.test(document.activeElement.tagName) && document.activeElement.type !== 'range') return;
    if (e.key === ' ') { e.preventDefault(); if (R.playing) stop(); else play(); }
    else if (e.key === 'ArrowLeft') { e.preventDefault(); stop(); seek(R.pos - 1); }
    else if (e.key === 'ArrowRight') { e.preventDefault(); stop(); seek(R.pos + 1); }
  });
  on('route', (r) => {
    if (r !== 'replay') { stop(); return; }
    loadSources().then(() => { if (!$('#rpFrom').value) preset('h1'); });
    if (R.data) setTimeout(() => R.view.fit(0), 30);
  });
  on('replay-tab', (tab) => { R.tab = tab; if (tab !== 'replay') stop(); else if (R.data) setTimeout(() => R.view.fit(0), 30); });
  on('lang', () => { syncPlay(); $('#rpLegend').innerHTML = legendHtml(); if (S.route === 'replay') { loadSources(); paint(); } });
  on('tz', () => { if (S.route === 'replay') { loadSources(); paint(); } });
  let tab0 = 'replay';
  try { tab0 = localStorage.getItem('canopy-rtab') === 'diff' ? 'diff' : 'replay'; } catch (e) { /* storage blocked */ }
  $$('#rpTabs [data-rtab]').forEach((b) => { b.onclick = () => setRtab(b.dataset.rtab, true); });
  on('rtab-set', (tab) => setRtab(tab, true));
  setRtab(tab0, false);
  syncPlay();
}
function setRtab(tab, remember) {
  tab = tab === 'diff' ? 'diff' : 'replay';
  $$('#rpTabs [data-rtab]').forEach((b) => { const o = b.dataset.rtab === tab; b.classList.toggle('on', o); b.setAttribute('aria-selected', o); });
  const k = tab === 'diff' ? 'replay.tab_diff' : 'replay.tab_replay';
  $('#rpTitle').dataset.i18n = k; $('#rpTitle').textContent = t(k);
  $$('[data-rpane]').forEach((p) => { p.hidden = p.dataset.rpane !== tab; });
  if (remember) { try { localStorage.setItem('canopy-rtab', tab); } catch (e) { /* storage blocked */ } }
  emit('replay-tab', tab);
}
