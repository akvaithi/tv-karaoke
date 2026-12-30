#!/usr/bin/python3
"""The karaoke box's phone page and TV screen. The sound itself is the engine's job; this only passes settings to it."""
import asyncio, hmac, json, os, secrets, signal, socket, sys, time
from pathlib import Path
from aiohttp import web
from songs import Songs
from tv import Tv

HERE = Path(__file__).parent
DATA, RUN = Path(os.environ.get("STATE_DIRECTORY", "/tmp/karaoke")), Path(os.environ.get("RUNTIME_DIRECTORY", "/tmp"))
ENGINE = os.environ.get("ENGINE", "/run/karaoke/engine.sock")
PORT = int(os.environ.get("PORT", "80"))
SAVED = ("mic1", "mic2", "reverb", "volume", "song", "gain")
GOOD = {"mic1": 50, "mic2": 50, "reverb": 30, "volume": 60, "song": 30, "gain": 3840}   # what "Reset sound" goes back to
DIM_AFTER = 600
state, settings, engine_lock = {}, dict(GOOD), asyncio.Lock()
conn, used = None, time.monotonic()


def touch():
    """Someone is using the box: keep the idle picture bright."""
    global used
    used = time.monotonic()


def load_key():
    f = DATA / "key"
    if not f.exists():
        f.touch(0o600); f.write_text(secrets.token_urlsafe(12))
    return f.read_text().strip()


async def engine(line="state"):
    """Send one command; the engine answers with its state. A new connection gets the saved settings first."""
    global conn, state
    async with engine_lock:
        try:
            if conn is None:
                conn = await asyncio.wait_for(asyncio.open_unix_connection(ENGINE), 2)
                for k, v in settings.items():
                    conn[1].write(f"{k} {v}\n".encode()); await asyncio.wait_for(conn[0].readline(), 2)
            conn[1].write((line + "\n").encode())
            state = json.loads(await asyncio.wait_for(conn[0].readline(), 2))
        except (OSError, ValueError, asyncio.TimeoutError):
            if conn: conn[1].close()
            conn, state = None, {}
    return state


@web.middleware
async def guard(req, handler):
    if req.path.startswith("/api/") and not hmac.compare_digest(req.headers.get("X-Key", "").encode(), req.app["key"].encode()):
        raise web.HTTPForbidden()
    if req.method == "POST": touch()
    return await handler(req)


def answer():
    if not state: raise web.HTTPServiceUnavailable()
    return web.json_response({**state, "songs": songs.view(), "shown": tv.shown})


async def page(_): return web.FileResponse(HERE / "remote.html", headers={"Cache-Control": "no-cache", "Referrer-Policy": "no-referrer"})
async def get_state(_): await engine(); return answer()
async def test(_): await engine("test 0.4"); return answer()


def then(do):
    async def h(req): await do(req); return answer()
    return h


async def keep(k, n):
    await engine(f"{k} {n:g}")
    if k in SAVED:
        settings[k] = n
        tmp = DATA / "settings.tmp"; tmp.write_text(json.dumps(settings)); tmp.replace(DATA / "settings.json")


async def set_(req):
    for k, v in req.query.items():
        try: n = float(v)
        except ValueError: raise web.HTTPBadRequest()
        if k not in SAVED + ("on",) or not 0 <= n <= 3840: raise web.HTTPBadRequest()
        await keep(k, n)
    return answer()


async def reset(req):
    for k, v in GOOD.items(): await keep(k, v)


def address():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try: s.connect(("192.0.2.1", 9)); return s.getsockname()[0]   # sends nothing; only asks which address would be used
    except OSError: return None
    finally: s.close()


def mic_word(m, i): return f"Mic {i} is not plugged in" if not m["alive"] else f"Tap the top of Mic {i}" if m["silent"] else f"Mic {i} is ready"
def words(s): return tuple(mic_word(m, i + 1) for i, m in enumerate(s["mics"])) if s else ()


def draw(url, s, title, note, dim_it, out):
    import qrcode
    from PIL import Image, ImageDraw, ImageFont
    font = lambda n, w: _font(ImageFont, n, w)
    bg, ink, dim, amber = "#17131f", "#f4efe6", "#b3a9bf", "#ffb84d"
    im = Image.new("RGB", (1920, 1080), bg); d = ImageDraw.Draw(im)
    d.text((140, 130), "Karaoke", font=font(120, "Bold"), fill=ink)
    if url:
        q = qrcode.QRCode(border=3, box_size=1); q.add_data(url); q.make()
        code = q.make_image(fill_color=bg, back_color=ink).convert("RGB").resize((600, 600), Image.NEAREST)
        im.paste(code, (1180, 240)); d.text((1480, 880), "Scan with your phone", font=font(40, "Medium"), fill=ink, anchor="mm")
        d.text((1480, 932), "Same Wi-Fi as the TV", font=font(32, "Regular"), fill=dim, anchor="mm")
        d.text((1480, 978), "TV volume: about 30", font=font(32, "Regular"), fill=dim, anchor="mm")
    else: d.text((1180, 500), "Waiting for Wi-Fi", font=font(48, "Medium"), fill=ink)
    if s:
        if title:
            for i, line in enumerate(wrap(d, title, font(44, "Medium"), 940)): d.text((140, 800 + i * 58), line, font=font(44, "Medium"), fill=ink)
            d.text((140, 750), "Loading", font=font(36, "Regular"), fill=dim)
        d.text((140, 330), "Mics are on. Sing!" if s["on"] else "Mics are off", font=font(56, "Medium"), fill=amber if s["on"] else ink)
        d.text((140, 405), "Press OK on the TV remote to turn them " + ("off" if s["on"] else "on"), font=font(32, "Regular"), fill=dim)
        for i, m in enumerate(s["mics"]):
            y = 500 + i * 130; ok = m["alive"] and not m["silent"]
            d.ellipse((140, y, 172, y + 32), fill=amber if ok else None, outline=amber if ok else dim, width=4)
            d.text((210, y + 16), mic_word(m, i + 1), font=font(48, "Medium"), fill=ink if ok else amber, anchor="lm")
        if note and not title:
            for i, line in enumerate(wrap(d, note, font(36, "Regular"), 940)): d.text((140, 790 + i * 48), line, font=font(36, "Regular"), fill=dim)
    else: d.text((140, 330), "Starting the sound", font=font(56, "Medium"), fill=ink)
    if dim_it: im = im.point(lambda v: v * 2 // 5)
    im.save(out, compress_level=1)


def wrap(d, text, font, width):
    lines = [""]
    for w in text.split():
        t = (lines[-1] + " " + w).strip()
        if d.textlength(t, font=font) <= width or not lines[-1]: lines[-1] = t
        else: lines.append(w)
    return lines[:3]


def _font(F, size, weight):
    return F.truetype(f"/usr/share/fonts/opentype/inter/Inter-{weight}.otf", size)


async def mpv(cmd):
    r, w = await asyncio.wait_for(asyncio.open_unix_connection(str(RUN / "mpv.sock")), 5)
    try:
        w.write((json.dumps({"command": cmd, "request_id": 1}) + "\n").encode()); await w.drain()
        while True:      # mpv also sends events on this line
            m = json.loads(await asyncio.wait_for(r.readline(), 5))
            if m.get("request_id") == 1 and "error" in m: return m.get("data")
    finally: w.close()


def linked():
    """Is anything switched on at the other end of the HDMI cable? If we can't tell, say yes."""
    seen = [f.read_text().strip() for f in Path("/sys/class/drm").glob("card*-HDMI*/status")]
    return not seen or "connected" in seen


def revive():
    """End a player that has stopped answering; systemd starts a new one."""
    for p in Path("/proc").glob("[0-9]*/comm"):
        try:
            if p.read_text().strip() == "mpv": os.kill(int(p.parent.name), signal.SIGKILL); print("screen: restarted the player", file=sys.stderr, flush=True)
        except OSError: pass


async def screen(app):
    """Redraw the TV only when something on it changed; an idle screen should cost nothing."""
    shown, n, told, f, lost = None, 0, (), None, 0
    while True:
        try:
            s = await engine(); ip = address()
            if songs.phase in ("starting", "playing"):
                shown = None; asleep = tuple(w for w, m in zip(words(s), s["mics"]) if m["alive"] and m["silent"]) if s and s["on"] else ()
                if songs.phase == "playing" and asleep != told:
                    told = asleep
                    if asleep: await mpv(["show-text", "\n".join(asleep), 6000, 0])
                await asyncio.sleep(.5); continue
            if not linked():     # each picture sent to a sleeping soundbar costs the player a few open files, until it hangs
                shown = None; await mpv(["get_property", "pid"]); lost = 0; await asyncio.sleep(2); continue
            title = songs.now and songs.now["title"]
            note = songs.tell() or ("The queue is waiting. Tap Carry on, on your phone." if songs.resting else "" if songs.ws is not None else "Songs are offline. The mics still work.")
            dim_it = not title and not (s and s["on"]) and time.monotonic() - used > DIM_AFTER
            now = (ip, bool(s), s and s["on"], words(s), title, note, dim_it)
            if now != shown or await mpv(["get_property", "idle-active"]):   # idle: the player restarted, or the soundbar is off
                if now == shown and f and f.exists():                    # the picture is still right: only show it again
                    await mpv(["loadfile", str(f), "replace"]); await asyncio.sleep(3)
                    await mpv(["show-text", " ", 200, 0]); continue
                n ^= 1; f = RUN / f"screen{n}.png"
                await asyncio.to_thread(draw, f"http://{ip}{'' if PORT == 80 else f':{PORT}'}/#{app['key']}" if ip else None, s, title, note, dim_it, f)
                if songs.phase in ("starting", "playing"): continue
                await mpv(["loadfile", str(f), "replace"]); shown = now
                # mpv leaves a still picture one step behind on the TV until it draws again, so give it something empty to draw
                await asyncio.sleep(.7); await mpv(["show-text", " ", 200, 0])
            lost = 0
        except (OSError, ValueError, asyncio.TimeoutError) as e:
            print("screen:", repr(e), file=sys.stderr, flush=True); lost += 1
            if lost >= 6: lost = 0; revive()
        await asyncio.sleep(1)


def hostkey():
    try: return (DATA / "hostkey").read_text().strip()
    except OSError: return ""


async def say(text): await mpv(["show-text", text, 1500, 0])
async def on_show(): touch(); await songs.hold(False)


async def on_leave():
    """Nobody is watching: rest the song, and never leave open mics behind."""
    await engine("on 0"); await songs.hold(True)


async def on_key(k):
    """The TV remote. While a song plays OK pauses it; otherwise OK turns the mics on and off."""
    playing = songs.phase == "playing"; touch()
    if k == "back": await tv.back()
    elif k == "ok" and not playing or k == "stop":
        s = await engine(); on = not s.get("on") if k == "ok" else False; await engine(f"on {on:d}")
        if playing: await say("Mics are on" if on else "Mics are off")
    elif playing and (k in ("ok", "pause") or k == "play" and songs.at.get("paused")): await songs.do("pause"); await say("Paused" if songs.at.get("paused") else "Playing")
    elif k == "right" and songs.now: await songs.do("skip")
    elif k == "left" and playing: await songs.do("restart")
    elif k in ("up", "down"):
        s = await engine(); v = min(100, max(0, s.get("volume", 50) + (5 if k == "up" else -5))); await keep("volume", v); await say(f"Voices {v:.0f}")


async def key(k):
    try: await on_key(k)
    except (OSError, ValueError, asyncio.TimeoutError) as e: print("key:", repr(e), file=sys.stderr, flush=True)


async def show(req): await tv.show()


async def fresh(): await engine("newsong")


tv = Tv(on_show, on_leave, key, DATA / "shown")
songs = Songs(hostkey, mpv, tv, DATA / "queue.json", fresh)
async def start(app): songs.restore(); tv.open(); app["tasks"] = [asyncio.create_task(screen(app)), asyncio.create_task(songs.run())]


def main():
    DATA.mkdir(exist_ok=True)
    try: settings.update({k: float(v) for k, v in json.loads((DATA / "settings.json").read_text()).items() if k in SAVED})
    except (OSError, ValueError): pass
    app = web.Application(middlewares=[guard]); app["key"] = load_key()
    app.add_routes([web.get("/", page), web.get("/api/state", get_state), web.post("/api/set", set_), web.post("/api/test", test),
        web.get("/host", songs.link), web.get("/api/find", songs.find), web.post("/api/add", then(songs.add)),
        web.post("/api/remove", then(songs.remove)), web.post("/api/first", then(songs.first)), web.post("/api/reset", then(reset)), web.post("/api/control", then(songs.control)), web.post("/api/show", then(show))])
    app.on_startup.append(start); web.run_app(app, port=PORT, access_log=None, print=None)


if __name__ == "__main__": main()
