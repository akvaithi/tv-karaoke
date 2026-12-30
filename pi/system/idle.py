"""Is anyone using the box? Runs on the Pi as `pi`. Exit 1 means yes."""
import json, os, subprocess, sys, urllib.request
if os.environ.get("FORCE"): sys.exit(0)
try:
    key = subprocess.run(["sudo", "cat", "/var/lib/karaoke/key"], capture_output=True, text=True).stdout.strip()
    a = json.load(urllib.request.urlopen(urllib.request.Request("http://127.0.0.1/api/state", headers={"X-Key": key}), timeout=5))
except Exception: sys.exit(0)   # not installed yet, or broken: nobody can be singing
s = a["songs"]
why = "a song is on" if s["phase"] != "idle" else "songs are waiting" if s["queue"] and not s.get("resting") else "the mics are on" if a["on"] else "karaoke is on the TV" if a["shown"] else ""
if why: print("The box is in use:", why); sys.exit(1)
