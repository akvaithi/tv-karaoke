"""The song queue and player. A server looks songs up for us (it connects to us, never the reverse); mpv here plays them."""
import asyncio, hmac, json, re, sys, time
from urllib.parse import urlsplit
from aiohttp import web, WSMsgType

VIDEO = re.compile(r"[\w-]{11}", re.A)


class Failed(Exception): pass
class Offline(Failed): pass


def safe(urls):
    """Only YouTube's own file servers may be handed to the player."""
    ok = lambda u: isinstance(u, str) and urlsplit(u).scheme == "https" and (urlsplit(u).hostname or "").endswith(".googlevideo.com")
    return isinstance(urls, list) and 1 <= len(urls) <= 2 and all(map(ok, urls))


class Songs:
    def __init__(self, hostkey, mpv, tv, file=None, fresh=None):
        self.hostkey, self.mpv, self.tv, self.held = hostkey, mpv, tv, False
        self.file, self.fresh = file, fresh      # where the queue is kept; what to call as a new song starts
        self.ws, self.queue, self.now, self.phase, self.at, self.note = None, [], None, "idle", {}, ""
        self.noted, self.resting, self.last = 0, False, 0   # resting: the box restarted, and waits for someone before playing
        self.asked, self.files, self.skip, self.wake = {}, {}, asyncio.Event(), asyncio.Event()

    def view(self):
        return {"host": self.ws is not None, "phase": self.phase, "now": self.now, "at": self.at, "queue": self.queue,
                "note": self.tell(), "resting": self.resting}

    def tell(self, text=None):
        """The last problem, for the phone and the TV. It is old news after a minute."""
        if text is not None: self.note, self.noted = text, time.monotonic()
        return self.note if time.monotonic() - self.noted < 60 else ""

    def new_id(self): self.last += 1; return self.last

    def save(self):
        if self.file is None: return
        try:
            tmp = self.file.with_suffix(".tmp"); tmp.write_text(json.dumps(([self.now] if self.now else []) + self.queue)); tmp.replace(self.file)
        except OSError as e: print("queue:", repr(e), file=sys.stderr, flush=True)

    def restore(self):
        """After a restart the queue is back, but nothing plays, and the TV stays as it is, until someone asks."""
        try: old = json.loads(self.file.read_text())
        except (OSError, ValueError, AttributeError): return
        if not isinstance(old, list): return
        for s in old[:51]:
            if isinstance(s, dict) and VIDEO.fullmatch(str(s.get("video", ""))):
                self.queue.append({**{k: str(s.get(k, ""))[:140] for k in ("video", "title", "by", "time")}, "id": self.new_id()})
        self.resting = bool(self.queue)

    async def ask(self, **m):
        if self.ws is None: raise Offline("Song search is offline")
        n, f = self.new_id(), asyncio.get_running_loop().create_future(); self.asked[n] = f
        try:
            await self.ws.send_json({**m, "id": n}); r = await asyncio.wait_for(f, 50)
        except (ConnectionError, asyncio.TimeoutError): raise Offline("Song search is offline")
        finally: self.asked.pop(n, None)
        if r is None: raise Offline("Song search is offline")
        if r.get("error"): raise Failed(str(r["error"])[:120])
        return r.get("out")

    async def link(self, req):
        ws = web.WebSocketResponse(heartbeat=15, max_msg_size=1 << 18); await ws.prepare(req)
        try: first = await ws.receive_json(timeout=5)
        except (ValueError, TypeError, asyncio.TimeoutError): first = {}
        given, want = str(first.get("key", "")) if isinstance(first, dict) else "", self.hostkey()
        if not want or not hmac.compare_digest(given.encode(), want.encode()):
            await ws.close(); return ws
        old, self.ws = self.ws, ws; self.wake.set()
        if old is not None: await old.close()
        try:
            async for m in ws:
                if m.type != WSMsgType.TEXT: continue
                r = json.loads(m.data)
                if (f := self.asked.get(r.get("id"))) and not f.done(): f.set_result(r)
        finally:
            if self.ws is ws:
                self.ws = None
                for f in self.asked.values():
                    if not f.done(): f.set_result(None)
        return ws

    async def look_up(self, song, fresh=False):
        """The song's file addresses. They last about six hours, so a long queue asks again."""
        got = self.files.get(song["id"])
        if fresh or not got or time.monotonic() - got[1] > 4 * 3600:
            urls = await self.ask(do="files", video=song["video"])
            if not safe(urls): raise Failed("YouTube won’t play this one")
            got = self.files[song["id"]] = (urls, time.monotonic())
        return got[0]

    async def unless_skipped(self, work):
        t, s = asyncio.ensure_future(work), asyncio.ensure_future(self.skip.wait())
        try:
            await asyncio.wait({t, s}, return_when=asyncio.FIRST_COMPLETED)
            return await t if t.done() else None
        finally: t.cancel(); s.cancel()

    async def begin(self, song, fresh):
        urls = await self.unless_skipped(self.look_up(song, fresh))
        if urls is None: return False
        self.phase = "starting"
        if self.fresh: await self.fresh()
        if not self.tv.shown: await self.tv.show()
        await self.mpv(["set_property", "pause", False])
        await self.mpv(["loadfile", urls[0], "replace", -1, {"audio-file": urls[1]} if len(urls) > 1 else {}])
        for _ in range(100):
            if self.skip.is_set() or await self.mpv(["get_property", "time-pos"]) is not None: return True
            await asyncio.sleep(.2)
            if _ > 5 and await self.mpv(["get_property", "idle-active"]): break
        return False

    async def perform(self, song):
        if not await self.begin(song, False) and not self.skip.is_set():
            if not await self.begin(song, True) and not self.skip.is_set(): raise Failed("The video didn’t start")
        self.phase, early = "playing", None
        try:
            while not self.skip.is_set() and not await self.mpv(["get_property", "idle-active"]):
                at, of, paused = [await self.mpv(["get_property", p]) for p in ("time-pos", "duration", "pause")]
                self.at = {"at": int(at or 0), "of": int(of or 0), "paused": bool(paused)}
                if self.queue and self.ws is not None and early != self.queue[0]["id"]: early = self.queue[0]["id"]; soon = asyncio.create_task(self.look_up(self.queue[0])); soon.add_done_callback(lambda t: t.cancelled() or t.exception())
                try: await asyncio.wait_for(self.skip.wait(), .5)
                except asyncio.TimeoutError: pass
        finally: await self.mpv(["set_property", "pause", False])

    async def run(self):
        while True:
            self.now, self.phase, self.at = None, "idle", {}
            self.save()
            if self.resting or not self.queue or (self.ws is None and self.queue[0]["id"] not in self.files):
                self.wake.clear(); await self.wake.wait(); continue
            song = self.now = self.queue.pop(0); self.phase = "loading"; self.skip.clear(); self.save()
            try: await self.perform(song)
            except Offline: self.queue.insert(0, song); await asyncio.sleep(2); continue
            except Failed as e: self.tell(f"{e}. Skipped {song['title'][:60]}")
            except (OSError, ValueError, asyncio.TimeoutError) as e:
                print("songs:", repr(e), file=sys.stderr, flush=True); self.tell("The player restarted"); await asyncio.sleep(2)
            self.files.pop(song["id"], None)

    async def find(self, req):
        q = req.query.get("q", "").strip()[:150]
        if not q: raise web.HTTPBadRequest()
        try: return web.json_response({"results": await self.ask(do="find", q=q if "karaoke" in q.lower() else q + " karaoke")})
        except Failed as e: return web.json_response({"results": [], "error": str(e)})

    async def add(self, req):
        try: b = await req.json(); song = {k: str(b.get(k, ""))[:140] for k in ("video", "title", "by", "time")}
        except (ValueError, AttributeError): raise web.HTTPBadRequest()
        if not VIDEO.fullmatch(song["video"]) or len(self.queue) >= 50: raise web.HTTPBadRequest()
        song["id"] = self.new_id(); self.queue.append(song); self.carry_on()

    async def remove(self, req):
        self.queue = [s for s in self.queue if str(s["id"]) != req.query.get("id")]
        self.files = {k: v for k, v in self.files.items() if k in {s["id"] for s in self.queue + [self.now or {"id": 0}]}}
        self.resting = self.resting and bool(self.queue); self.save()

    async def first(self, req):
        """Move a waiting song to the front."""
        self.queue.sort(key=lambda s: str(s["id"]) != req.query.get("id")); self.save()

    def carry_on(self): self.resting = False; self.save(); self.wake.set()

    async def hold(self, on):
        """Rest the song while the TV shows something else, and carry on after."""
        if on and self.phase == "playing" and not self.at.get("paused"): self.held = True; await self.mpv(["set_property", "pause", True])
        elif not on and self.held: self.held = False; await self.mpv(["set_property", "pause", False])

    async def control(self, req): await self.do(req.query.get("do"))

    async def do(self, do):
        if do == "carry-on": self.carry_on()
        elif do == "skip": self.skip.set()
        elif self.phase != "playing": return
        elif do == "pause": self.held = False; self.at["paused"] = not self.at.get("paused"); await self.mpv(["set_property", "pause", self.at["paused"]])
        elif do == "restart": await self.mpv(["seek", 0, "absolute"])
        else: raise web.HTTPBadRequest()
