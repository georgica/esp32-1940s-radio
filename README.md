# ESP32 1940s Radio

An ESP32-S3 inside a 1940s radio cabinet that plays like a station of the
era: big band and swing, commercials, comedy and wartime news bulletins, all
heard through a model of a tube AM receiver, with hiss, crackle, hum, a
tube warm-up, and a tuning knob that sweeps through static and whistles
between stations.

![The radio's web page: an amber dial showing what's on the air, a magic-eye tube, the volume knob and a speaker grille](docs/images/page-desktop.png)

**Listen:** [tuning-sweep.mp3](docs/media/tuning-sweep.mp3): a 1944 CBS news
broadcast with the tuning knob turned from between stations, through the
whistle, onto the station, off again and back.

## What it does

- **Plays like a 1940s station.** Songs at random, a commercial every 4-5
  songs, a skit every 10-12, news every 9-11, never more than one break in a
  row. Nothing repeats until half its folder has played, and that history
  survives power-offs.
- **Sounds like a 1940s radio.** Every recording goes through a tube AM
  receiver model: narrow bandwidth, cabinet resonance, tube saturation, hiss,
  crackle, 60 Hz hum and slow signal fading. Quiet and loud recordings come
  out at the same level. [More](docs/sound.md)
- **Warms up.** At power-on you hear hum, then static, then the station
  fades in part-way through a song.
- **Tunes.** Turning the tuning knob detunes the station into static, with a
  heterodyne whistle that sweeps down as you find the next one. Landing on a
  station drops you into the middle of a song, a commercial or the news.
- **Dresses up for the holidays.** A Christmas or Halloween mode plays that
  holiday's songs instead of the usual ones, with the same commercials,
  skits and news. [More](docs/programming.md#modes)
- **Has a web page.** A walnut-and-brass page shows what's on the air, adds
  MP3s to any folder without touching the SD card, joins your home WiFi and
  installs firmware. [More](docs/web-page.md)
- **Updates over WiFi**, with the music playing smoothly throughout and
  automatic rollback if a new firmware fails. [More](docs/updates.md)
- **Keeps itself running.** A watchdog restarts it if anything hangs; a
  missing or reseated SD card is picked up without a restart.

![The web page on a phone: the Recordings, WiFi and Firmware panels](docs/images/page-panels.png)

## Parts

| Part | Notes |
|------|-------|
| ESP32-S3 dev board with **16 MB flash and 8 MB octal PSRAM** | Usually sold as "ESP32-S3 N16R8" (DevKitC-1 style) |
| MAX98357A I2S amplifier breakout | 3 W class D |
| Speaker, 4-8 Ω, 3 W or more | The bigger, the more 1940s; an old cabinet's original speaker often works |
| MicroSD module (SPI, 3.3 V) and a microSD card | Card formatted FAT32 |
| 2 × 10k linear potentiometers (B10K) | Volume and tuning; reuse the cabinet's knobs on them |
| 470 µF electrolytic capacitor | Across the amplifier's supply |
| 2 × 100 nF capacitors (optional) | Steady the knob readings |
| 5 V, 2 A power supply | USB-C or barrel to the board's 5V pin |
| A radio cabinet | Gut the original chassis. Don't power old tube electronics |

## Wiring

![Wiring diagram](docs/images/wiring.svg)

| ESP32-S3 | Goes to |
|----------|---------|
| GPIO10, GPIO12, GPIO11 | MAX98357A DIN, BCLK, LRC |
| GPIO5, GPIO13, GPIO15, GPIO16 | SD module CS, SCK, MOSI, MISO |
| GPIO1 | Volume pot wiper |
| GPIO2 | Tuning pot wiper |
| 5V | MAX98357A VIN |
| 3V3 | SD module, both pots |

Leave the MAX98357A's **SD** pin unconnected (it's the shutdown pin). Full
details, power notes and troubleshooting: [docs/wiring.md](docs/wiring.md).

## Build and flash

Needs [ESP-IDF v5.3](https://docs.espressif.com/projects/esp-idf/en/v5.3/esp32s3/get-started/)
(with Python 3.8-3.13; IDF 5.3 doesn't support Python 3.14 yet).

```bash
git clone https://github.com/georgica/esp32-1940s-radio.git
cd esp32-1940s-radio
. ~/esp/v5.3/esp-idf/export.sh
idf.py set-target esp32s3
idf.py build
idf.py -p /dev/ttyACM0 flash monitor     # first time, over USB
```

After the first flash, update over WiFi with `./ota.sh`
([docs/updates.md](docs/updates.md)).

Everything you might want to change (pins, WiFi, intervals, the sound, the
stations on the dial) is in [`main/config.h`](main/config.h).

## First run

1. Put MP3s on the SD card in `Music/`, `Commercials/`, `Skits/` and `News/`
   (and, if you like, `Christmas/` and `Halloween/`;
   [docs/content.md](docs/content.md)).
2. Power on. After the warm-up, the station comes in.
3. Join the radio's WiFi, **`40sRadio`** (password **`radio1940`**), and open
   http://192.168.4.1. Press the WiFi key to put the radio on your home
   network; from then on it's at http://40sradio.local.

Change the hotspot password before building: anyone who can reach the page
can upload files and firmware. Put it in `main/config_local.h` (git ignores
it, so it stays private):

```c
#define WIFI_PASSWORD "something-long-and-yours"
```

## Hearing changes on a PC

The sound model is plain C, so you can render any MP3 through it without
flashing:

```bash
make -C tools/preview
tools/preview/radio_preview song.mp3 out.wav
tools/preview/radio_preview song.mp3 out.wav --tune-sweep
```

## Docs

| | |
|---|---|
| [wiring.md](docs/wiring.md) | Pins, power, troubleshooting |
| [content.md](docs/content.md) | SD card layout, where to find recordings |
| [sound.md](docs/sound.md) | The receiver model, tuning, every sound setting |
| [programming.md](docs/programming.md) | How it picks what to play |
| [web-page.md](docs/web-page.md) | The web page, home WiFi, uploads |
| [updates.md](docs/updates.md) | Over-the-air updates and rollback |
| [CHANGELOG.md](CHANGELOG.md) | Version history |

## Project layout

```
main/
  main.c            Start-up, SD card recovery, tuning in/out
  config.h          Every setting
  audio_player.c    Always-on audio engine: SD reader -> MP3 -> radio DSP -> I2S
  radio_dsp.c       The 1940s receiver model (portable C)
  scheduler.c       Music / commercials / skits / news
  playlist.c        Random picks without near repeats, history in NVS
  tuner.c           Station spots on the dial
  knobs.c           Volume and tuning pots
  wifi.c            Hotspot + home WiFi + 40sradio.local
  http_server.c     Web page API: status, uploads, WiFi, firmware
  ota_update.c      Firmware updates with rollback, restart reasons
  web/index.html    The web page (embedded in the firmware)
components/minimp3  MP3 decoder
tools/preview       Run the sound model on a PC
ota.sh              Build, upload, confirm an update over WiFi
```

## Credits

- [minimp3](https://github.com/lieff/minimp3) by lieff (public domain / CC0)
- [ESP-IDF](https://github.com/espressif/esp-idf) and
  [espressif/mdns](https://components.espressif.com/components/espressif/mdns)
- The sample above uses a 1944 CBS broadcast from the Internet Archive's
  *WWII News* collection

## License

[MIT](LICENSE)
