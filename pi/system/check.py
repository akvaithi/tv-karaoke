"""Silent self-test after an update: the page, the sound and the picture all answer, and the sound keeps up for 10 seconds."""
import json, socket, sys, time, urllib.request
KEY = open("/var/lib/karaoke/key").read().strip()


def state():
    return json.load(urllib.request.urlopen(urllib.request.Request("http://127.0.0.1/api/state", headers={"X-Key": KEY}), timeout=5))


def need(ok, why):
    if not ok: print("Self-test:", why); sys.exit(1)


try:
    a = state(); time.sleep(10); b = state()
    need(b["output"] or not a["output"], "the sound output stopped")
    need(b["dropouts"] - a["dropouts"] < 5, "the sound drops out")
    need(not b["on"], "the mics came on by themselves")
    need(b"api/" in urllib.request.urlopen("http://127.0.0.1/", timeout=5).read(), "the phone page is empty")
    s = socket.socket(socket.AF_UNIX); s.settimeout(5); s.connect("/run/karaoke-screen/mpv.sock")
    s.sendall(b'{"command":["get_property","path"],"request_id":7}\n'); need(b'"error"' in s.recv(4000), "the player does not answer")
except (OSError, ValueError, KeyError) as e: need(False, repr(e))
if not b["output"]: print("Note: no sound output right now. Is the soundbar on?")
for i, m in enumerate(b["mics"]): print(f"Mic {i + 1}:", "not plugged in" if not m["alive"] else "tap the top of it" if m["silent"] else "ready")
