# Changelog

All notable changes to 40s Radio will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.0.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [1.6.5] - 2026-12-25

### Fixed
- `buffer_ms` in `/status` read about 0 after a song with a different sample
  rate, which also made updates slower
- Confirming an update overran its task's stack (2124 of 2048 bytes), which
  could crash the radio right after an update

### Added
- `/info` reports where the last crash happened (`last_crash`) and the timer
  task's spare stack (`timer_stack_free`)

## [1.6.4] - 2026-12-25

### Fixed
- Files picked one after another now wait their turn in one queue, instead of
  all uploading at once
- Browsers could keep showing the old page after an update

## [1.6.3] - 2026-12-25

### Fixed
- Songs with `?`, `:`, `"` and similar in their names were refused; the page now
  turns the name into one an SD card can store

## [1.6.2] - 2026-12-25

### Fixed
- Slow uploads and a sluggish web page: WiFi power saving is off, and the
  radio accepts more data before each acknowledgement

## [1.6.1] - 2026-12-25

### Changed
- The MP3 decoder and the sound model are compiled for speed (`-O2`); they
  were built for debugging. `/status` shows the share of CPU time they take
  (`audio_load`)
- The web page only polls the radio while it's visible, and no longer makes
  screen readers repeat the title
- Internal tidying: one table of folders, simpler SD card code, dead code gone

### Fixed
- Pulling the SD card during an upload could crash the radio
- A phone dropping out while changing the WiFi or mode could hold up the web
  page for good
- With a missing or faulty tuning knob the radio stayed on static; it now
  stays on the station
- `ota.sh` reported a failed update when only the radio's last reply was lost

## [1.6.0] - 2026-12-25

### Added
- Christmas and Halloween modes, switched on the web page and remembered
  across power cuts: the songs come from the `Christmas` or `Halloween`
  folder, with the usual commercials, skits and news in between. Songs are
  added under Recordings; a holiday with none yet plays the normal music

### Fixed
- A card with no music that was taken out, filled on a computer and put back
  was never looked at again until a restart
- Home networks with a 32-character name couldn't be joined (the last
  character was cut off)
- Network names and passwords with many symbols: a long password was silently
  saved as empty, and a long name was refused

## [1.5.5] - 2026-10-30

### Changed
- Less background static: hiss another 3 dB quieter (`RADIO_HISS_LEVEL`
  0.0018), and shallower signal fades (`RADIO_FADE_DEPTH` 0.10), so the
  static swells less during a dip

## [1.5.4] - 2026-10-30

### Changed
- Background hiss 4 dB quieter (`RADIO_HISS_LEVEL` 0.004 -> 0.0025)

## [1.5.3] - 2026-10-30

### Fixed
- A whistle wandering up and down while sitting on a station: the knob's
  reading drifts by a fraction of a percent, and any offset from a station's
  exact centre counted as slightly detuned. Each station now has a clear spot
  (`TUNING_CLEAR`)

## [1.5.2] - 2026-10-30

### Added
- Tuning knob (10k pot on GPIO2): static between stations, a heterodyne
  whistle sweeping down as a station comes in muffled and distorted, then
  clear; landing on a station starts part-way into a random song,
  commercial, news bulletin or skit. The radio always comes on to a station
  (the nearest spot moves to the knob). The web page's dial needle follows it
- Watchdog: a hang restarts the radio instead of leaving it silent; low
  internal memory restarts it before WiFi fails. The Firmware panel shows why
  it last started, and which task was stuck if the watchdog fired
- 54 public-domain 1939-1945 news broadcasts (Internet Archive "WWII News"
  collections) for the News folder
- Preview tool: --tune-sweep

### Security
- Uploads, WiFi changes and firmware updates are refused unless they carry an
  X-Radio header and are addressed to the radio itself, so other websites
  open in a browser can't make changes (CSRF, DNS rebinding)
- Private settings such as the hotspot password go in main/config_local.h,
  which git ignores

### Fixed
- Music dropped out while files were being uploaded: the SD card is now read
  by its own task into a 128 KB read-ahead, so a busy card can't stall the
  audio
- SD reads and flash writes (updates, play history) could jam each other and
  freeze the radio; they now never overlap
- Updates froze the radio while it was playing: the watchdog took the audio
  core catching up after flash writes for a hang (it no longer watches that
  core's idle task; the audio engine itself is still watched)
- Opening the web page at a panel link (e.g. #recordings) scrolled the
  cabinet out of view

## [1.4.0] - 2026-10-29

### Changed
- Web page: piano-key buttons on the cabinet (On the air, Recordings, WiFi,
  Firmware) open each panel in a recessed bay under the dial, instead of one
  long scrolling page; a lamp marks the chosen upload folder
- Web page: full cabinet with bookmatched walnut, brass escutcheon and speaker
  fretwork; opening the page warms up the dial lamp and sweeps the needle to
  the station
- Smarter randomness: each pick is random among recordings that haven't
  played in the last half of their folder, and the history survives power-offs
- At most one break (news, commercial or skit) between songs
- News every 9-11 songs instead of exactly 10
- CPU at 240 MHz; networking and the web server stay off the audio core

### Fixed
- Music broke up while a firmware update was being written. The DMA interrupt
  that recycles audio buffers now runs while flash is busy, the output buffer
  is ~280 ms, and updates wait for enough buffered audio before each 4 KB write
- Internal RAM nearly ran out (playlist paths now live in PSRAM)
- /status reports audio gaps (output underruns); /ota?test=1 and ?test=2
  measure an update's effect on the audio without installing anything

## [1.2.0] - 2026-10-29

### Added
- New web page styled as a 1940s radio: lit dial shows what's on the air,
  a magic-eye tube shows the home WiFi signal, the knob follows the real one
- Home WiFi: join from the web page; the radio is then at http://40sradio.local
  (the 40sRadio hotspot stays on as a fallback)
- ota.sh finds the radio on the home network, no need to switch WiFi
- Upload several MP3s at once, with progress; they join the rotation at once
- SD card recovery: a missing or reseated card is picked up without a restart,
  and an empty card starts playing once music is added from the web page

### Fixed
- MP3 uploads: files were saved with form data in them, field values were
  parsed unreliably, and names weren't checked (could write outside the folder)

### Removed
- "Shows" folder option (it was never played)

## [1.1.1] - 2026-10-29

### Fixed
- Volume knob turned the wrong way
- Power-on often tuned in to a commercial; it now always starts on a song

## [1.1.0] - 2026-10-29

### Added
- 1940s radio sound: always-on receiver model (AM band-limit, cabinet tone,
  tube warmth, hiss, crackle, hum, slow fading) - see docs/sound.md
- Tube warm-up on power-on; station fades in over the static
- Automatic leveling (replaces per-folder volume guesses)
- Volume knob on GPIO1 (ESP-IDF)
- Tune-in starts part-way through the first item
- PC preview tool: tools/preview
- OTA rollback: new firmware must run 30 s or the previous one comes back
- ota.sh: build, upload, wait for reboot, confirm
- /info reports the exact build and trial state

### Fixed
- MP3s that aren't 44.1 kHz played at the wrong speed
- MP3 reading re-read 8 KB per frame from the SD card
- OTA upload could truncate the image or write form data into it
- Flash size set to 16 MB to match the partition table
- WiFi/OTA now start even if the SD card fails

## [1.0.0] - 2025-10-13

### Added
- Initial release of 40s Radio
- ESP32-S3 MP3 player with MAX98357A I2S audio output
- SD card support for MP3 file storage
- WiFi Access Point (SSID: 40sRadio)
- Web interface for MP3 file uploads
- **OTA (Over-The-Air) firmware updates** via web interface
- Fisher-Yates shuffle algorithm for truly random playback
- Radio scheduling system:
  - Commercials every 4-5 songs
  - Skits every 10-12 songs
  - News every 10 songs
- Random "tune-in" experience on boot
- Dual partition support for safe OTA updates
- ESP-IDF version (production firmware)
- Mono audio output with stereo-to-mono mixing
- PSRAM buffer allocation for efficient memory use
- Comprehensive documentation

### Technical Details
- ESP-IDF v5.3 support
- minimp3 decoder integration
- I2S stereo output @ 44.1kHz
- 8MB flash with OTA partitions
- Web server with file upload and OTA endpoints
- Hardware RNG seeding for randomization

## Version History

**1.0.0** (2025-10-13) - Initial release with OTA support  
**0.9.0** (2025-10-12) - ESP-IDF conversion complete  
**0.8.0** (2025-10-11) - Arduino version stable  
**0.1.0** (2025-10-10) - Initial prototype  

