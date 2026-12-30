# Setup

About an hour, most of it waiting. These steps were written from a working box. They have not yet been repeated from a blank
card, so if one is wrong, please open an issue.

## 1. What you need

| Part | Used here | Notes |
|---|---|---|
| Raspberry Pi 3 | Pi 3 Model B | The build targets its processor. Other models are untested |
| Power supply | the official 5.1 V, 2.5 A one | Phone chargers often sag under load |
| microSD card | 16 GB or larger | |
| Two USB mics | Logitech, USB ID `046d:0a03` | Any USB sound card that can record is picked up, in USB port order. See [Other mics](#other-mics) |
| Soundbar with a free **HDMI IN** | Sony HT-G700 | This is what makes it fast. Connected to the TV by eARC or ARC |
| Android TV or Google TV | Sony X900H | HDMI control (CEC) must be on. Sony calls it Bravia Sync |
| A Linux server that is always on | x86, Ubuntu | Any small computer on the same network. It builds the Pi's program and finds the songs |

The server needs Git, `g++`, Docker (usable without `sudo`), Python 3 with `venv`, Node 22 or newer at `/usr/bin/node`, and
`openssl`. The installers use `sudo` on the server and the Pi.

## 2. Connect it

1. Pi's HDMI port to the soundbar's **HDMI IN**.
2. Soundbar's eARC/ARC port to the TV's eARC/ARC port.
3. Both mics into the Pi.

Leave the Pi unplugged until the card is ready.

## 3. Prepare the card

In [Raspberry Pi Imager](https://www.raspberrypi.com/software/), choose **Raspberry Pi OS Lite (64-bit)**, Debian 13
"trixie", and set:

- **Hostname:** `karaoke`
- **Username:** `pi`. The services expect this name.
- **Wi-Fi:** your network and country
- **SSH:** on, with the server's public key only

Put the card in the Pi, power it, and give the first start a few minutes. Then, in your router, **reserve the Pi's address**
so it never changes.

On the server, add the Pi to `~/.ssh/config`, with its address:

```
Host karaoke
  HostName 192.168.1.50
  User pi
```

Check that this prints nothing and asks for nothing:

```sh
ssh karaoke sudo -n true
```

If it asks for a password, run `sudo visudo -f /etc/sudoers.d/010_pi` on the Pi and add `pi ALL=(ALL) NOPASSWD: ALL`.

## 4. Install the Pi

Turn on the TV and the soundbar, then on the server:

```sh
git clone https://github.com/akvaithi/tv-karaoke.git
cd tv-karaoke
pi/install.sh
```

It runs the sound tests, builds the program, installs the packages and services on the Pi, and checks them. It should end
with `Installed and checked.` and a line for each mic. If a mic says "tap the top of it", do that. On the first install,
restart the Pi once afterwards: `ssh karaoke sudo reboot`.

## 5. Install the song search

Do this after step 4, because it needs files the Pi made:

```sh
host/install.sh
```

It should print `active`. It asks the Pi for its address and keeps it in `/etc/tv-karaoke.env`. If the address ever changes,
run `host/install.sh karaoke NEW-ADDRESS`.

## 6. Set up the TV

1. Turn on HDMI control (CEC) on the TV and the soundbar.
2. Digital audio out: **PCM**. This gives up Dolby surround from the TV.
3. A/V sync: off. On the soundbar, turn off surround effects (Sony: Immersive AE).
4. Picture mode for that input: **Game**, if the lyrics lag behind the music.

These are the settings the delay was measured with. Set the soundbar to a normal listening volume. The TV screen suggests
"about 30", which suits the Sony soundbar; change it in `pi/server/server.py` if yours differs.

### The Karaoke button on the TV

Optional. Without it, choose the soundbar's HDMI input yourself, or tap **Show on the TV** on the phone page.

1. On the server, install `adb`, and put these in `~/.local/share/android` (or set `ANDROID_TOOLS` to another folder):
   - JDK 17 in `jdk17`
   - the Android SDK in `sdk`, with `build-tools;34.0.0` and `platforms;android-34`
2. On the TV, turn on Developer options and **USB debugging**.
3. Run this with the TV's address, and accept the question on the TV. If the install fails while the question is up, run it again:

   ```sh
   ./build.sh install 192.168.1.60:5555
   ```

4. Turn USB debugging off again.

The app opens the HDMI input named **Karaoke**, so rename the soundbar's input to that. Without that name it guesses.

The first build makes a signing key, `karaoke.keystore`, in the same folder. Keep it: updates to the app need the same key.

## 7. Try it

1. Open Karaoke on the TV. You should see a QR code and both mics.
2. Scan it, search for a song and add it.
3. Turn the mics on and sing. Adjust **Voices** and **Song** on the phone page.

If something isn't right, see [If something is wrong](../README.md#if-something-is-wrong).

## Other mics

Other USB mics should be found without changes, but one thing is tied to the Logitech ID: permission to reset a mic whose
USB connection stalls. Find your mic's ID with `lsusb`, then change `046d` and `0a03` in `pi/system/90-karaoke-mics.rules`
and `0a03` in `pi/system/update.sh`.

## Power cuts

The Pi's card is written to while it runs, so pulling the plug can damage it. Before unplugging it on purpose, run
`ssh karaoke sudo poweroff`. Nothing on it is hard to replace: a new card and steps 3 to 5 bring everything back except your
queue and volume settings. The QR code will change.
