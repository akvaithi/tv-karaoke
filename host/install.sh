#!/bin/bash
# Install or update the song service on this server, and pair it with the Pi: host/install.sh [ssh host] [the Pi's address]
# The address is asked from the Pi the first time and kept in /etc/tv-karaoke.env.
set -euo pipefail
cd "$(dirname "$0")"; H=${1:-karaoke}
id karaoke >/dev/null 2>&1 || sudo useradd --system --home-dir /var/lib/tv-karaoke --shell /usr/sbin/nologin karaoke
sudo install -D -m 644 host.mjs /opt/tv-karaoke/host.mjs
sudo install -d -o karaoke -g karaoke -m 700 /var/lib/tv-karaoke
if ! sudo test -s /var/lib/tv-karaoke/hostkey; then
  openssl rand -hex 24 | sudo install -o karaoke -g karaoke -m 600 /dev/stdin /var/lib/tv-karaoke/hostkey
fi
owner=$(ssh -o LogLevel=ERROR "$H" 'sudo stat -c %U:%G /var/lib/karaoke/key')
sudo cat /var/lib/tv-karaoke/hostkey | ssh -o LogLevel=ERROR "$H" "sudo sh -c 'umask 077; cat > /var/lib/karaoke/hostkey; chown $owner /var/lib/karaoke/hostkey'"
if [ -n "${2:-}" ] || ! [ -s /etc/tv-karaoke.env ]; then
  pi=${2:-$(ssh -o LogLevel=ERROR "$H" "hostname -I | cut -d' ' -f1")}; [ -n "$pi" ] || { echo "The Pi gave no address. Pass it as the second argument."; exit 1; }
  echo "PI=$pi" | sudo install -m 644 /dev/stdin /etc/tv-karaoke.env
fi
sudo install -m 644 tv-karaoke.service /etc/systemd/system/; sudo systemctl daemon-reload
sudo systemctl enable -q tv-karaoke; sudo systemctl restart tv-karaoke; sleep 4; systemctl is-active tv-karaoke
