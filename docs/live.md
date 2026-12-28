# Preparing songs for playing live

Tools ▸ **Prepare a song…** turns a folder with the separate tracks of one song (MP3, WAV, FLAC, OGG, AIFF; M4A with `ffmpeg`) into an ordinary session,
kept in a folder of its own. The setlist and the live mode that will use these songs are not made yet.

1. Drop the folder on the window. Reading takes from half a minute to a few minutes, depending on the computer and on how much the guide says.
2. Go over what was found. Sections marked "Perhaps a bar off" are the ones to check. *Bar earlier* and *Bar later* move the selected sections, or all of them.
3. *Save and open*, or *Save and prepare another*. A song that is already there is never replaced: the new one gets a number.

| What | Where it comes from |
|---|---|
| Tempo, bars | The click track, also with tempo changes. Without one, the guide and the music, for songs with one steady tempo; a click track can then be added |
| Time signature | How the click is accented, what the guide counts. If it is wrong, choose it; *Bars start on click* moves the bar lines |
| Sections | What the guide says ("Coro", "Verse 2, two, three, four"), in Spanish or English, one or two bars ahead |
| Buses | The names of the files: CLICK, GUIDE, MD, DRUMS, PERC, BASS, AG, EG, KEYS, CHOIR, VOICE, OTHERS, ORIGINAL (muted) |

**Reading the guide** is optional. Options ▸ Live ▸ *Download* fetches the file it needs (190 MB, the *small* model of Whisper) once; after that everything is done on
the computer and no audio is sent anywhere. On x86 it needs a processor with AVX2 (most since 2013 to 2015). Without it, sections are added by hand.

Tracks are stored as FLAC next to the session (16 bits when they come from a compressed file, 24 if not), mono when both sides are the same. Silent files are left out.

## In the session
Sections are ordinary arranger sections. `extra.live` = `{title, atEnd, endBar}` describes the song; each bus is a folder with `extra.liveBus`, its name.
The code is in `src/prep` (no widgets) and `src/ui/shell/song_prep.cpp`.
