// The NexLevel website. The owner decides what it shows in the game: Staff panel > Website (GET /v1/site).
'use strict';
const $ = (id) => document.getElementById(id);
const all = (sel) => document.querySelectorAll(sel);
// The .geode, for the steps by hand; the big button gives the installer.
const DOWNLOAD = 'https://github.com/MrPiatto/NexLevel/releases/latest/download/forg3studios.nexlevel-2.2091.geode';
const INSTALLER = 'https://github.com/MrPiatto/NexLevel/releases/latest/download/NexLevel-Installer.exe';
const make = (tag, text, cls) => {
  const e = document.createElement(tag);
  if (text != null) e.textContent = text;
  if (cls) e.className = cls;
  return e;
};
all('[data-download]').forEach((a) => { a.href = DOWNLOAD; });
all('[data-installer]').forEach((a) => { a.href = INSTALLER; });

/* ---------------- which page: home, or /join with a room code (after # it never reaches the server) */
const path = location.pathname.replace(/\/+$/, '');
const joining = path === '/join' || path.startsWith('/join/');
// Room codes: 10, 13 or 15 letters and numbers, dashes don't count (core/src/session/room_code.cpp).
function cleanCode(raw) {
  const tail = String(raw).trim().replace(/^.*\/join[/#]/i, '').toUpperCase();
  const plain = tail.replace(/[\s-]/g, '');
  return /^[0-9A-TV-Z]+$/.test(plain) && [10, 13, 15].includes(plain.length) ? tail.replace(/\s/g, '') : '';
}
function showJoin() {
  let raw = location.hash.slice(1) || path.slice(6);
  try { raw = decodeURIComponent(raw); } catch { raw = ''; }
  const code = cleanCode(raw);
  $('joinCode').hidden = !code;
  $('joinForm').hidden = !!code;
  if (code) $('code').textContent = code;
  else if (raw) $('codeError').textContent = 'This link has a wrong code. Ask the host to send it again.';
}
if (joining) {
  document.title = 'Join a NexLevel room';
  $('home').hidden = true;
  $('join').hidden = false;
  showJoin();
  addEventListener('hashchange', showJoin);
  $('joinForm').addEventListener('submit', (e) => {
    e.preventDefault();
    const code = cleanCode($('codeInput').value);
    $('codeError').textContent = code ? '' : 'That code is not complete. Check it and try again.';
    if (code) location.hash = code;
  });
  $('copy').addEventListener('click', async () => {
    try {
      await navigator.clipboard.writeText($('code').textContent);
      $('copy').textContent = 'Code copied';
    } catch {
      getSelection().selectAllChildren($('code'));
      $('copy').textContent = 'Press Ctrl+C to copy';
    }
    setTimeout(() => { $('copy').textContent = 'Copy code'; }, 2500);
  });
}

/* ---------------- what the owner set in the Staff panel */
function face(c) {
  const box = make('span', null, 'face');
  const img = make('img');
  img.alt = '';
  img.onerror = () => { box.textContent = (c.name[0] || '?').toUpperCase(); };
  img.src = c.image_id ? `/v1/image/${c.image_id}` : `/img/creator-${encodeURIComponent(c.handle.toLowerCase())}.webp`;
  box.append(img);
  return box;
}
function showCreators(s) {
  if (s.creators_line) $('creatorsLine').textContent = s.creators_line;
  $('creatorsInvite').hidden = !s.creators_invite;
  $('creatorList').replaceChildren(...s.creators.map((c) => {
    const li = make('li'), a = make('a'), who = make('span');
    a.href = `https://www.tiktok.com/@${encodeURIComponent(c.handle)}`;
    a.rel = 'noopener';
    who.append(make('b', c.name), make('span', `@${c.handle} on TikTok`));
    a.append(face(c), who);
    li.append(a);
    return li;
  }));
  $('creators').hidden = !s.creators.length && !s.creators_invite;
}
function showLevels(levels) {
  $('levelList').replaceChildren(...levels.map((w) => {
    const li = make('li'), img = make('img');
    img.src = `/v1/image/${w.image_id}`;
    img.alt = `${w.name} in the editor`;
    img.loading = 'lazy';
    const bits = [`by ${w.author}`];
    if (w.difficulty) bits.push(w.difficulty);
    if (w.level_id) bits.push(`ID ${w.level_id}`);
    li.append(img, make('h3', w.name), make('p', bits.join(', ')), make('p', `${w.likes} ${w.likes === 1 ? 'like' : 'likes'}`));
    return li;
  }));
  all('[data-when=levels]').forEach((e) => { e.hidden = !levels.length; });
}
function showVideo(link) {
  const id = (link.match(/^https:\/\/youtu\.be\/([\w-]{11})$/) || [])[1];
  $('video').hidden = !id;
  if (!id) return;
  $('play').style.backgroundImage = `linear-gradient(#0006,#0006),url(https://i.ytimg.com/vi/${id}/maxresdefault.jpg)`;
  $('play').onclick = () => {  // YouTube is loaded only when someone presses play
    const f = make('iframe');
    f.src = `https://www.youtube-nocookie.com/embed/${id}?autoplay=1`;
    f.title = 'NexLevel video';
    f.allow = 'autoplay; fullscreen; encrypted-media';
    f.allowFullscreen = true;
    $('play').replaceWith(f);
  };
}
function apply(s) {
  if (!s.open) {
    $('home').hidden = $('join').hidden = $('banner').hidden = true;
    $('closed').hidden = false;
    return;
  }
  $('title').textContent = s.title;
  $('line').textContent = s.line;
  $('banner').textContent = s.banner;
  $('banner').hidden = !s.banner;
  if (s.online >= 5) {
    $('online').textContent = `${s.online} people have it open now`;
    $('online').hidden = false;
  }
  if (s.discord) {
    all('[data-discord]').forEach((a) => { a.href = s.discord; });
    all('[data-when=discord]').forEach((e) => { e.hidden = false; });
  }
  showVideo(s.video);
  showLevels(s.levels);
  showCreators(s);
  dispatchEvent(new Event('resize'));
}
showCreators({ creators_line: '', creators_invite: true, creators: [{ name: 'KingZac', handle: 'kingzac6374', image_id: 0 }] });
fetch('/v1/site').then((r) => (r.ok ? r.json() : null)).then((s) => { if (s) apply(s); }).catch(() => {});  // no answer: the page as written

/* ---------------- what's new: the mod's own changelog */
function rich(line) {  // **bold** only, everything else is plain text
  const li = make('li');
  line.split('**').forEach((part, i) => li.append(i % 2 ? make('strong', part) : part));
  return li;
}
if (!joining) {
  fetch('/changelog.md').then((r) => (r.ok ? r.text() : '')).then((t) => {
    const parts = t.split(/^# /m).slice(1, 5);
    if (!parts.length) return;
    const list = parts.map((p, i) => {
      const [head, ...rows] = p.split('\n');
      const d = make('details'), ul = make('ul');
      const points = rows.filter((r) => /^\s*- /.test(r)).map((r) => r.replace(/^\s*- /, ''));
      ul.append(...points.slice(0, 8).map(rich));
      d.open = i === 0;
      d.append(make('summary', head.replace(/^v/, 'Version ').trim()), ul);
      return d;
    });
    const more = make('p', null, 'all'), a = make('a', 'See every version on GitHub');
    a.href = 'https://github.com/MrPiatto/NexLevel/releases';
    a.rel = 'noopener';
    more.append(a);
    $('newsList').replaceChildren(...list, more);
  }).catch(() => {});
}

/* ---------------- the hero: an editor where three players build, and the visitor too */
const stage = $('stage');
if (!joining && stage.getContext) (() => {
  const g = stage.getContext('2d');
  const still = matchMedia('(prefers-reduced-motion: reduce)').matches;
  const players = [
    { name: 'Nova', color: '#2fe6cf' }, { name: 'Kiro', color: '#ff5fb0' }, { name: 'Lumen', color: '#ffc23d' },
  ];
  const me = { name: 'You', color: '#ffffff' };
  // b block, s spike, h half slab, o orb, w saw. Rows go up from the ground; each letter's player: column by column.
  const levels = [[
    '                      o            ',
    '                 bbb        w      ',
    '        o     bbbb b     bbbb      ',
    '     hh      bb    b    b   bb     ',
    '  b     bb  bb     bssssb    bs    ',
    ' bbs sbbbbssbb     bbbbbb    bbb ss',
  ], [
    '           w                       ',
    '     o            bbbb     o       ',
    '         bbb   o  b  b   bb        ',
    '    bb   b b      b  bs bbb   hh   ',
    '   bb  hh  b  bb  b  bbbbbb      b ',
    ' ssb       bssbbssb  b    bss  sbb ',
  ]];
  let W = 0, H = 0, S = 44, ground = 0, cols = 0, which = 0;
  let placed = new Map(), mine = new Map(), jobs = [], clock = 0, last = 0, seen = true, hover = null;

  function plan() {
    const map = levels[which % levels.length];
    const width = map[0].length, from = Math.max(0, cols - width - (cols > width + 4 ? 1 : 0));
    const list = [];
    map.forEach((row, r) => [...row].forEach((k, c) => {
      const x = cols < width ? c - (width - cols) : c + from;
      if (k !== ' ' && x >= 0) list.push({ k, x, y: map.length - 1 - r });
    }));
    jobs = players.map((p, i) => list.filter((o) => Math.floor((o.x - from) / Math.max(1, Math.min(cols, width) / 3)) === i)
      .sort((a, b) => a.x + a.y * .4 - b.x - b.y * .4));
    players.forEach((p, i) => {
      p.i = 0;
      p.wait = i * .35;
      if (p.x == null) { p.x = W * (.35 + i * .25); p.y = H * .55; }
    });
  }
  function size() {
    const r = stage.getBoundingClientRect(), d = Math.min(devicePixelRatio || 1, 2);
    if (!r.width || (r.width === W && r.height === H)) return;
    W = r.width; H = r.height;
    stage.width = W * d; stage.height = H * d;
    g.setTransform(d, 0, 0, d, 0, 0);
    S = Math.round(Math.max(30, Math.min(48, W / 30)));
    ground = H - Math.round(S * 1.3);
    cols = Math.ceil(W / S);
    placed = new Map(); mine = new Map(); clock = 0;
    plan();
    if (still) {
      jobs.forEach((list, i) => list.forEach((o) => placed.set(`${o.x},${o.y}`, { ...o, color: players[i].color, t: -9 })));
      draw(0);
    }
  }
  function shape(o, now) {
    const px = o.x * S, py = ground - (o.y + 1) * S, age = now - o.t, pop = age < .16 ? .6 + age * 2.5 : 1;
    g.save();
    g.translate(px + S / 2, py + S / 2);
    g.scale(pop, pop);
    g.lineWidth = 2.5; g.strokeStyle = '#fff'; g.fillStyle = '#16093f'; g.lineJoin = 'miter';
    const h = S / 2 - 2;
    g.beginPath();
    if (o.k === 's') { g.moveTo(-h, h); g.lineTo(0, -h); g.lineTo(h, h); g.closePath(); }
    else if (o.k === 'h') g.rect(-h, -h, h * 2, h * .8);
    else if (o.k === 'o') { g.fillStyle = o.color; g.arc(0, 0, h * .55, 0, 7); }
    else if (o.k === 'w') {
      g.rotate(now * 1.6);
      for (let i = 0; i < 20; i++) { const a = i / 20 * Math.PI * 2, r = i % 2 ? h * 1.5 : h * 1.1; g.lineTo(Math.cos(a) * r, Math.sin(a) * r); }
      g.closePath();
    } else g.rect(-h, -h, h * 2, h * 2);
    g.fill(); g.stroke();
    if (o.k === 'b') { g.fillStyle = o.color; g.globalAlpha = .9; g.fillRect(-h * .34, -h * .34, h * .68, h * .68); }
    if (o.k === 'o') { g.beginPath(); g.arc(0, 0, h * .85, 0, 7); g.stroke(); }
    if (age < .7) {  // who placed it
      g.globalAlpha = 1 - age / .7;
      g.strokeStyle = o.color; g.lineWidth = 3;
      g.strokeRect(-S / 2 - 2, -S / 2 - 2, S + 4, S + 4);
    }
    g.restore();
  }
  function pointer(p, x, y) {
    g.save();
    g.translate(x, y);
    g.beginPath();
    g.moveTo(0, 0); g.lineTo(5, 21); g.lineTo(10, 13); g.lineTo(19, 12); g.closePath();
    g.fillStyle = p.color; g.strokeStyle = '#16093f'; g.lineWidth = 2.5; g.stroke(); g.fill();
    g.font = '600 15px "Chakra Petch",sans-serif';
    const w = g.measureText(p.name).width + 16;
    if (x + w + 16 > W) g.translate(W - x - w - 16, 0);  // the name stays on the screen
    g.beginPath();
    g.moveTo(20, 18); g.lineTo(14 + w, 18); g.lineTo(14 + w, 36); g.lineTo(8 + w, 42); g.lineTo(14, 42); g.lineTo(14, 24); g.closePath();
    g.fill();
    g.fillStyle = '#16093f';
    g.fillText(p.name, 22, 35);
    g.restore();
  }
  function draw(now) {
    g.clearRect(0, 0, W, H);
    g.lineWidth = 1; g.strokeStyle = 'rgba(255,255,255,.13)';
    g.beginPath();
    for (let x = 0; x <= W; x += S) { g.moveTo(x + .5, 0); g.lineTo(x + .5, H); }
    for (let y = ground; y >= 0; y -= S) { g.moveTo(0, y + .5); g.lineTo(W, y + .5); }
    g.stroke();
    g.fillStyle = '#2f0a8a'; g.fillRect(0, ground, W, H - ground);
    g.fillStyle = '#fff'; g.fillRect(0, ground - 1, W, 2);
    placed.forEach((o) => shape(o, now));
    mine.forEach((o) => shape(o, now));
    if (hover) {
      g.setLineDash([6, 5]); g.lineWidth = 2; g.strokeStyle = '#fff';
      g.strokeRect(hover.x * S + 2, ground - (hover.y + 1) * S + 2, S - 4, S - 4);
      g.setLineDash([]);
    }
    players.forEach((p) => pointer(p, p.x, p.y));
    if (hover) pointer(me, hover.px, hover.py);
  }
  function step(ms) {
    requestAnimationFrame(step);
    const dt = Math.min(.05, (ms - last) / 1000 || 0);
    last = ms;
    if (!seen || document.hidden) return;
    clock += dt;
    let busy = false;
    players.forEach((p, i) => {
      const job = jobs[i][p.i];
      if (!job) { p.y += Math.sin(clock * 1.3 + i * 2) * .12; return; }
      busy = true;
      p.wait -= dt;
      if (p.wait > 0) return;
      const tx = job.x * S + S * .45, ty = ground - (job.y + .55) * S, k = 1 - Math.exp(-dt * 11);
      p.x += (tx - p.x) * k; p.y += (ty - p.y) * k;
      if (Math.hypot(tx - p.x, ty - p.y) < 4) {
        const key = `${job.x},${job.y}`;
        if (!mine.has(key)) placed.set(key, { ...job, color: p.color, t: clock });
        p.i++; p.wait = .1 + (p.i % 5 === 0 ? .5 : 0);
      }
    });
    if (!busy && (step.rest = (step.rest || 0) + dt) > 9) {  // done: another level
      step.rest = 0; which++; placed = new Map(); mine = new Map(); plan();
    }
    draw(clock);
  }
  const cell = (e) => {
    const r = stage.getBoundingClientRect(), px = e.clientX - r.left, py = e.clientY - r.top;
    const y = Math.floor((ground - py) / S);
    return y >= 0 ? { x: Math.floor(px / S), y, px, py } : null;
  };
  stage.addEventListener('pointermove', (e) => { if (e.pointerType === 'mouse') { hover = cell(e); stage.style.cursor = hover ? 'none' : ''; if (still) draw(0); } });
  stage.addEventListener('pointerleave', () => { hover = null; if (still) draw(0); });
  stage.addEventListener('click', (e) => {
    const c = cell(e);
    if (!c) return;
    const key = `${c.x},${c.y}`;
    if (mine.has(key)) mine.delete(key);
    else { placed.delete(key); mine.set(key, { k: 'b', x: c.x, y: c.y, color: me.color, t: still ? -9 : clock }); }
    $('hint').hidden = true;
    if (still) draw(0);
  });
  new IntersectionObserver((e) => { seen = e[0].isIntersecting; }).observe(stage);
  addEventListener('resize', size);
  size();
  document.fonts.ready.then(() => { if (still) draw(0); });
  if (!still) requestAnimationFrame(step);
})();
