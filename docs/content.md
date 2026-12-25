# What goes on the SD card

Format the card as FAT32 and create these folders at the top level:

```
/Music/         Songs (the bulk of the programming)
/Commercials/   Advertisements, played every 4-5 songs
/Skits/         Comedy, played every 10-12 songs
/News/          Bulletins, played every 9-11 songs
/Christmas/     Songs for Christmas mode (optional)
/Halloween/     Songs for Halloween mode (optional)
```

Files must be MP3. Any bitrate and sample rate works (the radio reconfigures
its output for each file), mono or stereo. Long file names are fine.

You can copy files onto the card from a computer, or add them later from the
radio's web page (Recordings key) without taking the card out. New files join
the rotation straight away.

## Finding recordings

This repository includes no recordings. Some places to find 1930s-40s material:

- **Internet Archive (archive.org).** The *WWII News and Related Sound files*
  collections (`WWII_News_1939` … `WWII_News_1945`) have hundreds of short
  bulletins and reports from CBS, NBC, Mutual, the BBC and the CBC, marked
  public domain. Good News folder material: look for reporters' bulletins
  (Murrow, Shirer, Elmer Davis, Kaltenborn) and skip the long speeches.
- **Old-time radio collections** on archive.org for commercials and comedy.
- **78 rpm transfers** (archive.org's *Great 78 Project*) for music.

Check the rights for anything you use. Some 1940s recordings are public domain
in some countries but not others, and a "public domain" label on an upload
isn't a guarantee.

## How much fits

At typical bitrates a song is 3-8 MB, so even an 8 GB card holds over a
thousand. The radio lists up to 500 recordings per folder
(`MAX_PLAYLIST_SIZE` in `main/config.h`).

See [programming.md](programming.md) for how the radio picks what to play.
