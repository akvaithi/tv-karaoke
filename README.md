# tv-karaoke

Home karaoke with two USB microphones, a Raspberry Pi 3, a soundbar and a TV. Open **Karaoke** on the TV, scan the code with
a phone, pick songs from YouTube, and sing.

| On the TV | On a phone |
|---|---|
| <img src="docs/tv.png" width="560" alt="The TV screen: mic status and a QR code"> | <img src="docs/phone.png" width="190" alt="The phone page: search, queue, mic levels and volume"> |

*Pictures from the simulator, with made-up songs and a code that leads nowhere.*

- **Quick enough to sing with.** About 45 to 50 ms from the mic to the soundbar and back to the mic. The same mics through
  the TV took 150 to 240 ms.
- **Voice processing on the Pi:** automatic level for each mic, a gate that waits for a voice, compressor, reverb, limiter,
  and a filter that catches howling.
- **Nothing to install on phones.** Search, queue, pause, skip and volume are a web page. The TV remote works too.
- **Looks after itself.** It recovers from lost Wi-Fi, stalled mics and a frozen player, and an update that fails its checks
  is rolled back.

To build one, follow **[the setup guide](docs/setup.md)**.

## How it works

```mermaid
flowchart LR
  mics[Two USB mics] --> pi[Raspberry Pi 3]
  pi -->|HDMI| bar[Soundbar, HDMI IN]
  bar -->|eARC: picture| tv[TV]
  phone[Phones] <-->|Wi-Fi| pi
  server[Linux server] -->|where each song is| pi
  yt[YouTube] -->|video and sound| pi
```

TVs delay sound, so the voices never go through the TV or the network. The Pi mixes them with the song and sends the
result straight into the soundbar. The server only searches YouTube and finds the files, which is too slow on a Pi 3; the
Pi then plays them itself. If the server is off, the mics still work but there are no songs.

| Folder | Runs on | Job |
|---|---|---|
| `core/` | the Pi | Voice effects and song levelling |
| `pi/engine/` | the Pi, `karaoke-engine` | Owns the HDMI sound. Mixes both mics with the song, which arrives through an ALSA loopback. Resets a stalled mic |
| `pi/server/` | the Pi, `karaoke-server` | Phone page, queue (`songs.py`), HDMI control and the TV remote (`tv.py`), the idle picture |
| `pi/system/` | the Pi | Services, and the installer's checks. `karaoke-screen` is mpv, full screen, with hardware decoding |
| `host/` | the server, `tv-karaoke` | Searches YouTube and finds the files with yt-dlp. Connects out to the Pi; opens no port |
| `app/` | the TV | A launcher that opens the soundbar's HDMI input. Asks for no permissions |
| `test/` | the server | Sound tests with made-up singers, and a simulator of the whole Pi |

## Use

1. Open **Karaoke** on the TV. It switches to the Pi.
2. Scan the QR code. The phone must be on the same Wi-Fi.
3. Turn the mics on, on the phone or with OK on the TV remote. They always start off.
4. Hold the mic 1 to 2 inches from your mouth.

With the Logitech mics used here, **a mic stays silent until its head is tapped** after the Pi loses power or the mic is
replugged. The TV and the phone say so when it happens.

| TV remote | Does |
|---|---|
| OK | Pauses and resumes a song. With no song playing, turns the mics on or off |
| Up, Down | Voice volume |
| Left, Right | Start over, next song |
| Back | Returns to the TV. Leaving in any way pauses the song and turns the mics off |

## If something is wrong

| What you see | Do this |
|---|---|
| A mic is silent | Tap the top of it firmly, and hold it 1 to 2 inches away. If it says "not plugged in", replug it, then tap it |
| Voices too quiet | Raise the soundbar's volume first, then **Voices** on the phone page |
| Howling | Lower **Voices**, and point the mics away from the soundbar |
| Sound settings are a mess | **Reset sound** on the phone page |
| "Songs are offline" | The mics still work. On the server: `systemctl status tv-karaoke` |
| Every song is skipped | YouTube probably changed. Run `host/install.sh` on the server to update yt-dlp |
| No picture | Open Karaoke on the TV again, or tap **Show on the TV** on the phone page |
| Picture but no sound | Check that the soundbar is on, its volume, and that the TV plays through it |
| The phone page won't open | The phone must be on the same Wi-Fi. Scan the QR code again |
| Nothing helps | Unplug the Pi, wait 10 seconds, plug it in, wait two minutes, tap both mics. Don't make it a habit: a power cut can damage the card |

## Update

On the server, in this folder:

```sh
git pull
pi/install.sh      # the Pi
host/install.sh    # song search, and the newest yt-dlp
```

`pi/install.sh` builds and tests on the server first. It refuses while the box is in use, which includes Karaoke being on
the TV, and puts the last version back if the new one fails its checks. yt-dlp also updates itself daily, and goes back if
the new version can't find a known video.

## Work on it

```sh
BUILD_ONLY=1 pi/install.sh                                        # sound tests and the Pi build; installs nothing
uv run --with aiohttp --with pillow --with qrcode test/sim.py 600 # simulated Pi, then http://127.0.0.1:8199/#simkey for 10 minutes
```

The simulator needs the Inter font (`fonts-inter`). Things that cost time to find out:

- Don't run heavy commands on the Pi during a song. They probably caused the dropouts seen on the first day.
- Kernel messages printed to the console stall the sound, so the installer turns them down.
- The two video layers are swapped on purpose in `karaoke-screen.service`. With the defaults there is sound but no picture.
- mpv leaves a still picture one step behind until it draws again, so `screen()` sends an empty text after each one.
- YouTube refuses a file until its `available_at` time, a few seconds after the lookup. So the top search results and the
  next song in the queue are looked up early.

## Limits

- **YouTube's terms.** Playing its files directly shows no ads and may be against YouTube's terms of service. That is your
  decision. It also breaks when YouTube changes, until yt-dlp catches up.
- **Home network only.** The phone page is plain HTTP. Every request needs the random key in the QR code, but don't expose
  it to the internet.
- **One setup tested:** the hardware in the setup guide. Other TVs, soundbars and mics may need changes.
- **No Spotify.** It was tried with librespot in December 2026, and Spotify refused the keys to every song
  ([librespot issue 1649](https://github.com/librespot-org/librespot/issues/1649)).

## License

[MIT](LICENSE). This project is not connected to YouTube, Google, Sony, Logitech or Raspberry Pi.
