#!/bin/bash
# Runs on the Pi as root, from pi/install.sh: puts the new version in place, checks it, and goes back if it fails.
# /opt/karaoke.old always holds the last version that passed, whole.
set -uo pipefail; cd "$(dirname "$0")/../.." || exit 1; umask 022
UNITS="karaoke-cpu karaoke-engine karaoke-screen karaoke-server"
need=(mpv python3-aiohttp python3-pil python3-qrcode fonts-inter v4l-utils libasound2t64)
dpkg -s "${need[@]}" >/dev/null 2>&1 || { apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends "${need[@]}" >/dev/null || exit 1; }

files() {   # files FOLDER: its programs, and its system files
  install -d /opt/karaoke && install -m 755 "$1/engine" /opt/karaoke/engine.new && mv /opt/karaoke/engine.new /opt/karaoke/engine &&
  install -m 644 "$1"/server/*.py "$1/server/remote.html" /opt/karaoke/ &&
  install -m 644 "$1"/system/*.rules /etc/udev/rules.d/ && install -m 644 "$1"/system/*.service /etc/systemd/system/ &&
  install -D -m 644 "$1/system/cores.conf" /etc/systemd/system.conf.d/karaoke.conf || return 1
  # Printing a kernel warning (low voltage) to the console stalls the Pi long enough to break the sound
  echo 'kernel.printk = 1 4 1 7' > /etc/sysctl.d/90-karaoke.conf; sysctl -q -p /etc/sysctl.d/90-karaoke.conf
  echo snd-aloop > /etc/modules-load.d/karaoke.conf; echo 'options snd-aloop id=Loopback pcm_substreams=1' > /etc/modprobe.d/karaoke.conf; modprobe snd-aloop
}
start() {
  udevadm control --reload; udevadm trigger --action=add --subsystem-match=usb --attr-match=idProduct=0a03
  systemctl daemon-reexec; systemctl daemon-reload; systemctl enable -q $UNITS; systemctl restart $UNITS
  for p in $(ps -eo pid=,comm= | awk '$2!="engine"{print $1}'); do taskset -apc 0-2 "$p" >/dev/null 2>&1; done   # what was already running
}
check() { sleep 6; for u in karaoke-engine karaoke-screen karaoke-server; do systemctl is-active -q $u || { echo "$u is not running"; return 1; }; done; python3 pi/system/check.py; }

rm -rf /opt/karaoke.last
if [ -x /opt/karaoke/engine ]; then
  mkdir -p /opt/karaoke.last/{server,system}; cp /opt/karaoke/engine /opt/karaoke.last/; cp /opt/karaoke/*.py /opt/karaoke/remote.html /opt/karaoke.last/server/
  cp /etc/udev/rules.d/90-karaoke-mics.rules /etc/systemd/system/karaoke-*.service /opt/karaoke.last/system/; cp /etc/systemd/system.conf.d/karaoke.conf /opt/karaoke.last/system/cores.conf
fi
mv engine pi/; files pi && start && check; ok=$?
if [ $ok = 0 ]; then
  if [ -d /opt/karaoke.last ]; then rm -rf /opt/karaoke.old; mv /opt/karaoke.last /opt/karaoke.old; fi
  sync; echo "Installed and checked."; exit 0
fi
journalctl -u 'karaoke-*' --since -1min -p warning -n 15 --no-pager -o cat | cut -c1-200
[ -d /opt/karaoke.last ] || { echo "It failed its checks, and there is no earlier version to go back to."; exit 1; }
echo "It failed its checks, so the last version goes back."; files /opt/karaoke.last; start
if check; then echo "The last version is running again."; else echo "The last version fails too: look at the box."; fi
exit 1
