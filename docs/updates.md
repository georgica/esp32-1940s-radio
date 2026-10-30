# OTA (Over-The-Air) Updates

Update the radio's firmware over WiFi, without opening the cabinet.

## Quick start

1. Either have the radio on your home WiFi (set up from its web page, see
   [web-page.md](web-page.md)), or connect your computer to the
   radio's own WiFi: **`40sRadio`**, password **`radio1940`** (your computer is
   offline while connected).
2. From the project folder:
   ```bash
   ./ota.sh              # build, upload, wait for reboot, confirm
   ./ota.sh --no-build   # upload the existing build/40s_radio.bin
   ```
   It finds the radio at `40sradio.local` first, then at 192.168.4.1.
3. If you used the hotspot, reconnect to your normal WiFi.

A successful run ends with:
```
✓ Update complete and confirmed: 1.1.0 (5d6009f3)
```

Over the hotspot, `ota.sh` rejoins it automatically if the computer hops back
to another network while the radio reboots.

You can also install `build/40s_radio.bin` from the web page (Firmware key,
then "Install firmware file"), or with curl:
```bash
curl --data-binary @build/40s_radio.bin -H "Content-Type: application/octet-stream" -H "X-Radio: 1" http://40sradio.local/ota
```

## Music during an update

The radio keeps playing smoothly while an update installs. Each 4 KB written
to flash freezes the processor for up to ~130 ms; the audio output plays on
from a ~280 ms buffer, and the update waits for that buffer to refill before
each write. A typical update takes 30-45 s.

To check this after changing audio or flash settings, run a test that writes
the image to the spare slot without installing it:
```bash
curl --data-binary @build/40s_radio.bin -H "Content-Type: application/octet-stream" -H "X-Radio: 1" \
     "http://40sradio.local/ota?test=1"
# {"seconds":46.1,"audio_gaps_ms":0,"min_buffer_ms":95,"max_write_ms":110,...}
```
`audio_gaps_ms` should be 0. `?test=2` only receives the image (no flash
writes), to tell network effects apart from flash effects.

## Safety: automatic rollback

| Situation | What happens |
|-----------|--------------|
| Wrong file uploaded (not firmware) | Rejected immediately; nothing changes |
| Upload interrupted or corrupt | Image fails verification; old firmware keeps running |
| New firmware crashes, hangs, or loses power within 30 s of first boot | Bootloader returns to the previous firmware |
| New firmware runs 30 s with WiFi up | Confirmed and kept |

The 30 s is `OTA_CONFIRM_DELAY_MS` in `main/config.h`. Avoid switching the
radio off during the first 30 s after an update, or it will roll back
(harmless, just re-run `./ota.sh`).

WiFi and the web server start **before** the SD card, so an update is
possible even if the card is missing or failing.

## Version

`http://40sradio.local/info` (or `http://192.168.4.1/info`) reports the running firmware:
```json
{"version":"1.1.0 (5d6009f3)","state":"valid","partition":"Running: app0 | Next: app1"}
```
- `1.1.0` is `PROJECT_VER` in the top-level `CMakeLists.txt` (bump it for releases)
- `5d6009f3` identifies the exact build
- `state` is `pending` while a new firmware is on trial

## Partition layout (16 MB flash)

| Partition | Offset | Size |
|-----------|--------|------|
| nvs | 0x9000 | 20 KB |
| otadata | 0xE000 | 8 KB |
| app0 | 0x10000 | 3 MB |
| app1 | 0x310000 | 3 MB |
| spiffs | 0x610000 | 2 MB |
| fatfs | 0x810000 | ~8 MB |

Updates alternate between app0 and app1.

## Limits

- The **bootloader** can't be updated over the air. Changing bootloader
  settings (like enabling rollback) needs one USB flash: `./flash.sh`.
- Anyone on your home network, or who knows the hotspot password, can upload
  firmware. Set your own `WIFI_PASSWORD` in `main/config_local.h` (see the README).
