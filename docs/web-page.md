# WiFi: the radio's web page

The radio has its own web page for adding recordings, joining your home WiFi,
and installing firmware. It also shows what's on the air and where the volume
knob is set.

## Reaching the radio

| How | Address |
|-----|---------|
| Through its own hotspot: join **`40sRadio`**, password **`radio1940`** | http://192.168.4.1 |
| On your home WiFi, once it has joined (see below) | http://40sradio.local |

The hotspot is always on, so it still works if your home network is down or
its password changes. While a computer or phone is on the hotspot, it has no
internet.

`40sradio.local` works on Mac, iPhone, Windows 10+, and most Linux. On older
Android, use the IP address shown under the WiFi key instead.

## Joining your home WiFi

1. Open the page (through the hotspot the first time).
2. Press the **WiFi** key on the cabinet, then tap **Find networks**.
3. Pick your network, type its password, and tap **Join network**.
4. The magic-eye tube next to the dial lights up once it's connected. The
   narrower its dark wedge, the stronger the signal.

The radio remembers the network and rejoins it after a power cut. If the
network disappears it keeps trying in the background.

- The ESP32 only sees **2.4 GHz** networks. A 5 GHz-only network won't show up.
- While joining, a phone on the hotspot may drop off for a moment, because the
  hotspot moves to your router's channel.
- **Forget** removes the saved network; the hotspot stays on.

## Adding recordings

1. Press the **Recordings** key on the cabinet.
2. Choose the folder: Music, Commercials, Skits or News (its lamp lights up).
3. Tap **Choose MP3 files** and pick one or more files.

Each file shows its own progress. New recordings join the rotation straight
away, with no restart. A file with the same name as an existing one replaces it,
unless that recording is on the air at that moment.

From a computer you can also use curl:
```bash
curl --data-binary @Song.mp3 "http://40sradio.local/upload?folder=Music&name=Song.mp3"
```

Names can be up to 120 characters and can't contain `/ \ : * ? " < > |`.

## SD card

If the card is missing at power-on, or is pulled out while playing, the radio
just hisses like a set with no station and keeps checking for the card every
few seconds. Put it back and the station returns on its own.

An empty card works too: add music from the web page and it starts playing.

## Security

Anyone who can reach the page (on the hotspot, or on your home network) can
add recordings and install firmware. Set your own `WIFI_PASSWORD` in `main/config_local.h`
to change the hotspot password.
