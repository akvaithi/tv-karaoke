// Song search for the karaoke box. Runs on the server and connects out to the Pi, which asks two things: what YouTube
// has for a search, and where a video's files are. The Pi then plays those files itself, so no picture or sound passes here.
import {execFile} from 'node:child_process';
import {chmodSync, existsSync, readFileSync, renameSync, writeFileSync} from 'node:fs';
import {promisify} from 'node:util';

const DIR = process.env.STATE_DIRECTORY, PI = process.env.PI, BIN = DIR + '/yt/bin/';
const KEY = readFileSync(DIR + '/hostkey', 'utf8').trim(), exec = promisify(execFile), log = (...a) => console.log(...a);
// The Pi 3 decodes H.264 in hardware, up to 1080p at 30 frames a second
const WANT = 'bv*[vcodec^=avc1][height<=1080][fps<=30]+ba[acodec^=mp4a]/bv*[vcodec^=avc1][height<=720]+ba[acodec^=mp4a]/b[vcodec^=avc1][height<=720]';

const KNOWN = 'jNQXAC9IVRw';   // YouTube's first video: if this can't be looked up, the fault is ours
const status = {box: false, songs: null, checked: null, version: '', problem: ''};
function note(o) {   // for a status page on the server, if there is one: no titles, no addresses
  Object.assign(status, o);
  const f = process.env.RUNTIME_DIRECTORY && process.env.RUNTIME_DIRECTORY + '/status.json'; if (!f) return;
  try { writeFileSync(f + '.tmp', JSON.stringify({...status, at: new Date().toISOString()}), {mode: 0o644}); chmodSync(f + '.tmp', 0o644); renameSync(f + '.tmp', f); } catch (e) { log('status:', e.message); }
}
const pip = pkg => exec(BIN + 'pip', ['install', '-q', '--no-cache-dir', '--disable-pip-version-check', '-U', pkg], {timeout: 300e3});
const version = async () => { try { return (await exec(BIN + 'yt-dlp', ['--version'], {timeout: 30e3})).stdout.trim(); } catch { return ''; } };
const failed = e => String(e.stderr || e.message).trim().slice(-300);
async function works() {
  for (let n = 0; n < 2; n++) try { await look(KNOWN); return true; } catch { await new Promise(r => setTimeout(r, 20e3)); }
  return false;
}
async function check() {
  const ok = await works();
  note({songs: ok, checked: new Date().toISOString(), version: await version(), problem: ok ? '' : 'YouTube lookups are failing'}); return ok;
}
async function update() {   // YouTube changes often, and an old yt-dlp stops working; but a new one can be broken too
  const old = await version();
  try {
    if (!existsSync(BIN + 'pip')) await exec('python3', ['-m', 'venv', DIR + '/yt'], {timeout: 120e3});
    await pip(process.env.YTDLP || 'yt-dlp[default]');
  } catch (e) { log('update:', failed(e)); }
  const now = await version(); log('yt-dlp', now);
  if (await check() || !old || old === now) return;
  log('yt-dlp', now, 'fails; going back to', old);
  try { await pip('yt-dlp[default]==' + old); } catch (e) { log('going back:', failed(e)); }
  if (await check()) note({problem: `yt-dlp ${now} didn’t work, so it stays on ${old}`});
}
async function look(video) {
  if (!/^[\w-]{11}$/.test(video)) throw Error('That isn’t a YouTube video');
  try {
    const {stdout} = await exec(BIN + 'yt-dlp', ['-4', '--ignore-config', '--no-cache-dir', '--js-runtimes', 'node', '--no-playlist', '--no-warnings', '-f', WANT, '-J', '--', video], {timeout: 40e3, maxBuffer: 32 << 20});
    const v = JSON.parse(stdout), f = v.requested_formats || [v];
    // YouTube refuses a file until the time it gives, a few seconds from now
    return {urls: f.map(x => x.url), from: Math.min(Math.max(...f.map(x => (x.available_at || 0) * 1000)) + 500, Date.now() + 15e3)};
  } catch (e) { log('files:', video, String(e.stderr || e.message).trim().slice(-300)); throw Error('YouTube won’t play this one'); }
}
// A lookup takes 3 to 4 seconds, and YouTube holds the file back for about 4 more. So the top results of a search are looked up
// while someone is still choosing. Each is handed out once: if the box asks again, the first answer didn't play.
const early = new Map(), KEEP = 3600e3; let todo = [], busy = false;
async function ahead(videos) {   // one at a time: each takes about 350 MB for a few seconds. A new search replaces what is left of the last
  for (const [v, e] of early) if (Date.now() - e.at > KEEP) early.delete(v);
  todo = videos; if (busy) return; busy = true;
  for (let v; (v = todo.shift());) if (!early.has(v)) {
    const got = look(v); early.set(v, {got, at: Date.now()});
    await got.catch(() => early.delete(v));
  }
  busy = false;
}
async function files(video) {
  const e = early.get(video); early.delete(video); todo = todo.filter(v => v !== video);
  const got = await (e && Date.now() - e.at < KEEP ? e.got : look(video));
  await new Promise(r => setTimeout(r, Math.max(0, got.from - Date.now())));
  return got.urls;
}
async function find(q) {   // now and then YouTube answers with an empty page
  let r = []; try { r = await search(q); } catch {}
  return r.length ? r : search(q);
}
async function search(q) {
  const r = await fetch('https://www.youtube.com/results?hl=en&search_query=' + encodeURIComponent(q.slice(0, 200)), {signal: AbortSignal.timeout(10e3), headers: {'User-Agent': 'Mozilla/5.0 (X11; Linux x86_64) Chrome/140.0', 'Accept-Language': 'en'}});
  const m = (await r.text()).match(/var ytInitialData = (\{.*?\});<\/script>/s); if (!m) throw Error('YouTube search didn’t answer');
  const out = []; (function walk(o) {
    if (!o || typeof o !== 'object' || out.length > 14) return;
    const v = o.videoRenderer;
    if (v) { if (v.lengthText) out.push({video: v.videoId, title: v.title.runs.map(x => x.text).join('').slice(0, 140), by: (v.ownerText?.runs?.[0]?.text || '').slice(0, 60), time: v.lengthText.simpleText}); return; }
    for (const k in o) walk(o[k]);
  })(JSON.parse(m[1])); return out;
}
function connect() {
  const ws = new WebSocket(`ws://${PI}/host`), send = m => ws.readyState === 1 && ws.send(JSON.stringify(m));
  ws.onopen = () => { log('connected to the box'); send({key: KEY}); note({box: true}); };
  ws.onmessage = async e => {
    const m = JSON.parse(e.data);
    try {
      const out = m.do === 'find' ? await find(String(m.q)) : await files(String(m.video));
      send({id: m.id, out}); if (m.do === 'find') ahead(out.slice(0, 3).map(s => s.video));
    } catch (x) { send({id: m.id, error: x.message}); }
  };
  ws.onclose = () => { if (status.box) note({box: false}); setTimeout(connect, 5000); }; ws.onerror = () => {};
}
for (const s of ['SIGTERM', 'SIGINT']) process.on(s, () => process.exit(0));
note({}); connect();
if (!await version() || !await check()) await update();
(function daily() {   // 11:00 UTC is early morning in the US, when nobody is singing
  const t = new Date(); t.setUTCHours(11, 0, 0, 0); if (t <= Date.now()) t.setUTCDate(t.getUTCDate() + 1);
  setTimeout(() => update().finally(daily), t - Date.now());
})();
