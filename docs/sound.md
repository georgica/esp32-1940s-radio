# 1940s Radio Sound

Everything the radio plays — music, commercials, skits, news — goes through
one always-on signal chain (`main/radio_dsp.c`) that models a 1940s AM tube
table radio.

## What you hear

| When | What happens |
|------|--------------|
| Power on, 0–1 s | Silence while the tubes heat |
| ~1 s | Faint power-supply hum |
| 1–4 s | Static rises, muffled at first, brightening as the set warms |
| SD card loaded | The station fades in over the static, part-way into a random item |
| During play | Band-limited, warm sound; faint hiss; occasional crackle |
| Every 10–45 s | A slight, slow signal dip (static rises a touch) |
| Between items | ~0.6 s of dead air on a live carrier (hiss continues) |
| No SD card / no music | The set just hisses, like a radio with no station |

## Signal chain

```
MP3 -> mono -> AGC (station limiter) -> x signal strength
            + hiss & crackle (louder when the signal is weak)
            -> tube saturation -> 140 Hz high-pass -> 1 kHz cabinet bump
            -> 4.5 kHz low-pass -> volume knob -> + hum -> limiter -> I2S
```

- **AGC** evens out quiet commercials and loud music automatically (a file
  14 dB quieter comes out within 0.5 dB).
- **Sample rate** follows each file, so 22/32/48 kHz MP3s play at the
  correct speed.
- **Hum** is added after the volume knob, like a real set's power supply.

## Tuning

All settings are in `main/config.h` under *1940s Radio Sound*:

| Setting | Effect |
|---------|--------|
| `RADIO_LOWPASS_HZ` | Lower = more muffled/distant (3000), higher = clearer (6000) |
| `RADIO_HIGHPASS_HZ` | Higher = thinner, smaller speaker |
| `RADIO_RESONANCE_DB` | Cabinet "honk"; 0 to disable |
| `RADIO_TUBE_DRIVE` | 1.0 subtle, 2.5 gritty |
| `RADIO_HISS_LEVEL` | Constant background hiss |
| `RADIO_CRACKLE_RATE` | Crackles per second (0 to disable) |
| `RADIO_HUM_HZ` | 60 for a US-built set, 50 for a European one |
| `RADIO_HUM_LEVEL` | 0 to disable |
| `RADIO_FADE_DEPTH` | 0 = rock steady signal |
| `RADIO_WARMUP_HEAT_S` / `RADIO_WARMUP_LOCK_S` | Warm-up timing |
| `TRACK_GAP_MS` | Dead air between items |

## Tuning knob

The 10k pot on GPIO2 is the tuning dial. One program plays on the radio, but
the dial has seven station spots (`TUNING_STATIONS`, each `TUNING_CAPTURE`
wide either side):

- **Between stations:** full static and crackle, like the warm-up.
- **Approaching a station:** a heterodyne whistle starts high and sweeps down
  as you close in, while the station slides in thin, muffled and distorted.
- **On the station:** the whistle drops to zero beat and the sound comes in
  clear. The centre of each station (`TUNING_CLEAR` either side) is a clear
  spot, so a knob left slightly off-centre doesn't whistle.
- **Landing:** reaching a station's range lands part-way into something
  random: a song about 60% of the time, otherwise a commercial, news or a skit
  (`TUNE_LAND_*` weights). The station then carries on its normal schedule.
- **Turning away** stops the program; only static until the next station.

The radio always comes on to a station, like a set left tuned in: at power-on
the nearest station spot moves to wherever the knob is pointing. The web page's dial needle follows the knob.

| Setting | Effect |
|---------|--------|
| `TUNING_STATIONS` | Where the stations sit along the knob's travel (0..1) |
| `TUNING_CAPTURE` | How wide each station is; larger = easier to find |
| `TUNING_CLEAR` | The clear spot at each station's centre; raise it if the whistle wanders on a station |
| `RADIO_WHISTLE_LEVEL` | Whistle loudness; 0 disables |
| `RADIO_WHISTLE_MAX_HZ` | Whistle pitch at the edge of a station |
| `TUNING_KNOB_INVERT` | Set to 1 if clockwise tunes down the dial |
| `TUNING_KNOB_ENABLED` | 0 = no tuning pot, always on the station |

## Previewing on your PC

The DSP is plain C, so you can hear changes without flashing:

```bash
make -C tools/preview
tools/preview/radio_preview song.mp3 out.wav              # 3 s warm-up, then song
tools/preview/radio_preview song.mp3 out.wav --clean      # original, for A/B
tools/preview/radio_preview song.mp3 out.wav --no-noise   # tone only
tools/preview/radio_preview song.mp3 out.wav --warmup 0 --volume 0.6
tools/preview/radio_preview song.mp3 out.wav --tune-sweep # turn the tuning knob
```

Edit `main/config.h`, re-run `make -C tools/preview`, and listen again.

## Volume knob

The 10k pot on GPIO1 (see [wiring.md](wiring.md)) sets the volume with an
audio taper; the bottom of its travel is off. If clockwise turns it down, set
`VOLUME_KNOB_INVERT 1`. To run without a pot, set `VOLUME_KNOB_ENABLED 0` and
`DEFAULT_VOLUME_KNOB`.
