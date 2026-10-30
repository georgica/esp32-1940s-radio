# Wiring

![Wiring diagram](images/wiring.svg)

Wire pin to pin by name; your board's physical pin order will differ from the
diagram. All grounds are common.

## Amplifier (MAX98357A)

| ESP32-S3 | MAX98357A | |
|----------|-----------|---|
| 5V | VIN | 5 V is louder than 3.3 V |
| GND | GND | |
| GPIO10 | DIN | I2S data |
| GPIO12 | BCLK | I2S bit clock |
| GPIO11 | LRC | I2S word select |
| | SD | **Leave unconnected.** It's the shutdown pin: tied to GND the amp stays silent |
| | GAIN | Leave unconnected (9 dB) |

The speaker goes on the amplifier's **+** and **−** outputs. Neither output is
ground, so never connect either one to GND.

Put a **470 µF** electrolytic capacitor across VIN and GND, close to the
amplifier. Loud bass draws current in bursts; without it the ESP32 can reset
(brownout) or the sound can break up.

## MicroSD card (SPI)

| ESP32-S3 | MicroSD module |
|----------|----------------|
| 3V3 | 3V3 / VCC |
| GND | GND |
| GPIO5 | CS |
| GPIO13 | SCK |
| GPIO15 | MOSI (DI) |
| GPIO16 | MISO (DO) |

Use a module made for 3.3 V. The card must be FAT32.

## Knobs

Two 10k linear pots (sold as "B10K"):

| Pot | Wiper (middle leg) | Outer legs |
|-----|--------------------|------------|
| Volume | GPIO1 | one to 3V3, the other to GND |
| Tuning | GPIO2 | one to 3V3, the other to GND |

Either outer leg can go to 3V3. If a knob turns the wrong way, swap its outer
legs or set `VOLUME_KNOB_INVERT` / `TUNING_KNOB_INVERT` to 1 in
`main/config.h`. A 100 nF capacitor from a wiper to GND steadies the reading.

The pots must be on GPIO1–10: those pins are ADC1, and ADC2 can't be used
while WiFi is on.

## Power

A 5 V supply of at least 2 A, into the board's USB port or its 5V pin. The
amplifier takes its 5 V from the same rail.

## When something's wrong

| Symptom | Likely cause |
|---------|--------------|
| SD card fails to mount, and the volume knob tops out well below 100% | A loose 3.3 V connection. Both share the 3V3 rail; reseat or resolder it |
| No sound at all | Amplifier SD pin tied to GND, or volume knob at zero |
| Resets when it gets loud | Missing 470 µF capacitor, or a weak supply |
| Knob jumps around | Missing ground on the pot; add the 100 nF capacitor |

The radio's web page (Firmware key) shows why it last started: "power dip
(brownout)" points at the supply.
