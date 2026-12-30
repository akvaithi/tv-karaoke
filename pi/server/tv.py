"""HDMI control (CEC): knows when the TV is showing the box, brings the TV over, and hears the TV remote's keys."""
import asyncio, fcntl, os, struct, sys, time

MSG = struct.Struct("=QQIIII16sBBBBBBB1x")
def io(way, n, size): return way << 30 | size << 16 | ord("a") << 8 | n
PHYS, MINE, SEND, RECV, MODE = io(2, 1, 2), io(2, 3, 92), io(3, 5, MSG.size), io(3, 6, MSG.size), io(1, 9, 4)
KEYS = {0x00: "ok", 0x2B: "ok", 0x01: "up", 0x02: "down", 0x03: "left", 0x04: "right", 0x0D: "back",
        0x44: "play", 0x46: "pause", 0x61: "pause", 0x45: "stop", 0x4B: "right", 0x4C: "left"}
TV, SOUNDBAR, ALL = 0, 5, 15


class Tv:
    def __init__(self, on_show, on_leave, on_key, file=None):
        self.on_show, self.on_leave, self.on_key = on_show, on_leave, on_key
        self.fd, self.out, self.shown, self.jobs, self.last = None, None, False, set(), (0, 0)
        self.tv_on, self.source = False, None
        self.file = file                                              # exists while karaoke is on screen, so a restart knows

    def open(self):
        try:
            self.out = os.open("/dev/cec0", os.O_RDWR)                 # sending here waits for the answer; run it in a thread
            self.fd = os.open("/dev/cec0", os.O_RDWR | os.O_NONBLOCK)
            fcntl.ioctl(self.fd, MODE, struct.pack("=I", 0x11))        # may send, and answers what others ask
            asyncio.get_running_loop().add_reader(self.fd, self.read)
            self.shown = bool(self.file and self.file.exists())
            self.job(self.watch())
        except OSError as e: print("tv:", repr(e), file=sys.stderr, flush=True)

    def ask(self): self.send(ALL, 0x85); self.send(TV, 0x8F)           # who is on screen now? is the TV on?

    async def watch(self):
        """A soundbar that was off brings our HDMI link up only after the TV has said what it is showing, so then ask."""
        up = False
        while True:
            was, up = up, self.where() != 0xFFFF
            if up and not was:
                await asyncio.sleep(5); self.tv_on, self.source = False, None
                await asyncio.to_thread(self.ask); await asyncio.sleep(3)
                if self.tv_on and self.source is None and not self.shown:      # the TV is on, and nobody else says "it's me"
                    if await asyncio.to_thread(self.claim): await self.arrived()
            await asyncio.sleep(2)

    def note(self, on):
        self.shown = on
        try:
            if self.file: self.file.touch() if on else self.file.unlink(missing_ok=True)
        except OSError as e: print("tv:", repr(e), file=sys.stderr, flush=True)

    def job(self, co):
        t = asyncio.ensure_future(co); self.jobs.add(t); t.add_done_callback(self.jobs.discard)

    def where(self): return struct.unpack("=H", fcntl.ioctl(self.fd, PHYS, b"\0\0"))[0]

    def send(self, to, *b):
        try:
            me = fcntl.ioctl(self.out, MINE, bytes(92))[0]
            if me > 14: return False
            m = bytes([me << 4 | to, *b])
            r = MSG.unpack(fcntl.ioctl(self.out, SEND, MSG.pack(0, 0, len(m), 0, 0, 0, m, 0, 0, 0, 0, 0, 0, 0)))
            return bool(r[9] & 1)
        except (OSError, TypeError): return False

    def claim(self): return self.send(ALL, 0x82, *self.where().to_bytes(2, "big"))

    async def show(self):
        """Wake the TV and the soundbar, and put the box on screen."""
        if self.fd is None: return
        def go():
            self.send(TV, 0x04); self.send(SOUNDBAR, 0x70, *self.where().to_bytes(2, "big")); return self.claim()
        try: ok = await asyncio.to_thread(go)
        except OSError: ok = False
        if ok: await self.arrived()

    async def back(self):
        if self.fd is None: return
        def go(): self.send(TV, 0x9D, *self.where().to_bytes(2, "big"))
        await self.left()
        try: await asyncio.to_thread(go)
        except OSError: pass

    async def arrived(self):
        if not self.shown: self.note(True); await self.on_show()

    async def left(self):
        if self.shown: self.note(False); await self.on_leave()

    def read(self):
        try: r = MSG.unpack(fcntl.ioctl(self.fd, RECV, MSG.pack(*[0] * 6, b"", *[0] * 7)))
        except OSError as e:
            if e.errno == 19: asyncio.get_running_loop().remove_reader(self.fd)
            return
        self.job(self.heard(r[6][:r[2]]))

    async def heard(self, m):
        if len(m) < 2: return
        who, op, rest = m[0] >> 4, m[1], m[2:]
        send = lambda *a: asyncio.to_thread(self.send, *a)
        if op == 0x82: self.source = rest
        if op == 0x90 and who == TV: self.tv_on = rest[:1] == b"\0"
        if op == 0x8F: await send(who, 0x90, 0)                         # "are you on?" Yes.
        elif op == 0x85 and self.shown: await asyncio.to_thread(self.claim)
        elif op == 0x36 or op == 0x90 and who == TV and rest[:1] == b"\x01": await self.left()   # going to standby, or in it
        elif op == 0x44 and rest and rest[0] in KEYS:
            k, now, old = KEYS[rest[0]], time.monotonic(), self.last; self.last = k, now
            if k in ("up", "down") or k != old[0] or now - old[1] > .6: await self.on_key(k)   # a held key repeats; only volume should
        elif op == 0x45: self.last = (0, 0)
        elif op in (0x86, 0x81, 0x80, 0x82) and len(rest) >= 2:
            to, mine = int.from_bytes(rest[-2:], "big"), self.where()
            if to == mine:
                if op != 0x82: await asyncio.to_thread(self.claim)
                await self.arrived()
            elif op == 0x82 or not inside(mine, to): await self.left()


def inside(a, b):
    """Whether HDMI address a is plugged in behind b: 3.1.0.0 is inside 3.0.0.0."""
    a, b = f"{a:04x}", f"{b:04x}".rstrip("0")
    return b != "" and a.startswith(b)
