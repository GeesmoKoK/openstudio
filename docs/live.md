# Playing live with separate tracks

Each song is prepared once. For each service or concert you choose songs, order and key, and the session is made from them.

## Preparing a song

Tools ▸ **Prepare a song…** turns a folder with the separate tracks of one song (MP3, WAV, FLAC, OGG, AIFF; M4A with `ffmpeg`) into an ordinary session,
kept in a folder of its own.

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

## Songs for a service
Tools ▸ **Songs for a service…** lists the prepared songs. Add them, put them in order, choose the key of each in semitones and what happens at its end, and press *Make the session*.

- The session is saved in `Setlists` inside the folder of the songs. One that is already there is never replaced.
- Songs share tracks and buses with the same name. Levels, effects and outputs can be taken from the last list.
- Drums, percussion, click and guide keep their pitch when the key changes.
- With a list open, the same window changes it: *Update the session* keeps your work on tracks and buses. It is one step to undo.

## Playing
The **Live** window (F9) opens with the session. A click on a song or section jumps there at once; with *Wait for the end of the section* it goes when the section that is playing ends.
The right button skips, repeats, says what comes after a song and moves it in the list. Space plays and pauses. The commands of the group *Live* can have keys and MIDI controllers of their own.

**From a phone or tablet:** tick *Control from a phone or tablet* and open the address shown, on the same network. The page is ReaSet, by djenttleman, connected to OpenStudio.
As *Director* it controls; as *Player* it only shows. It is off until you turn it on. Set a PIN in Options ▸ Live: without one, anyone on the network can control it, and anyone can look in any case.
The connection is not encrypted, so use a network you trust. If a phone loses the network the music goes on, because the program decides what comes next.
Lyrics and chords are not made yet.

## In the session
Sections are ordinary arranger sections. `extra.live` = `{title, atEnd, endBar}` describes the song; each bus is a folder with `extra.liveBus`, its name.
The list is in `extra.setlist` = `{songs, options}`; tracks that came from songs have `extra.fromSong`.
The code is in `src/prep` and `src/live` (no widgets), `src/ui/shell/song_prep.cpp` and `src/ui/shell/live_ui.cpp`.
