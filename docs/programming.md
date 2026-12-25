# How the radio picks what to play

## Recordings within a folder

Each time the radio needs a song (or commercial, skit, news bulletin), it picks
at random among the recordings in that folder that **haven't played recently**.
"Recently" means the last half of the folder: with 188 songs, the last 94 songs
played are skipped.

- No song comes back within half the library (94 songs, about 5 hours).
- Every song still gets an even share over time.
- The order never settles into a pattern, unlike a shuffle that is replayed.

The history of what played is saved in the ESP32's flash (NVS), so switching
the radio off and on doesn't bring back the songs from the last session. It
remembers recordings by file name, so adding files, reinserting the card, or
replacing a file keeps the history.

Measured over 20,000 simulated plays on the current card:

| Folder | Files | Shortest gap before a repeat | Average gap |
|--------|-------|------------------------------|-------------|
| Music | 188 | 95 songs | 188 |
| Commercials | 100 | 51 | 100 |
| Skits | 68 | 35 | 68 |
| News | 3 | 2 | 3 |

With very few files (like 3 news bulletins) repeats come round quickly. Add
more recordings to that folder to hear more variety.

## Breaks between songs

| Break | How often (`main/config.h`) |
|-------|------------------------------|
| News | Every 9-11 songs (`NEWS_MIN`, `NEWS_MAX`) |
| Commercial | Every 4-5 songs (`COMMERCIAL_MIN`, `COMMERCIAL_MAX`) |
| Skit | Every 10-12 songs (`SKIT_MIN`, `SKIT_MAX`) |

Each interval is picked at random again after every break. There is never more
than one break between two songs. If two are due at once, news goes first and
the other waits until after the next song.

## Modes

The switch on the web page chooses which songs the station plays:

| Mode | Songs from |
|------|------------|
| Normal | `Music` |
| Christmas | `Christmas` |
| Halloween | `Halloween` |

Commercials, skits and news come round as usual in every mode. Changing the
mode brings a moment of static, then the station returns part-way through one
of the new songs. The radio remembers the mode when it's switched off. It
doesn't follow the calendar: switch it back when the holiday is over.

A holiday folder with no songs plays the normal music until you add some. With
only a few songs they repeat often, so aim for a couple of dozen.

## Power-on

The radio always tunes in part-way through a song. How far it is from the next
commercial, skit and news is randomised, so the first break doesn't always come
after the same number of songs.
