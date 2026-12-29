# Playing live with separate tracks

Each song is prepared once. For each service or concert you choose songs, order and key, and the session is made from them.

## Preparing a song

Tools ▸ **Prepare a song…** turns a folder with the separate tracks of one song (MP3, WAV, FLAC, OGG, AIFF; M4A with `ffmpeg`) into an ordinary session,
kept in a folder of its own. It also takes [a finished song](#from-a-finished-song) and makes the separate tracks from it.

1. Drop the folder or the song on the window. Reading takes from half a minute to a few minutes, depending on the computer and on how much the guide says.
2. Go over what was found. Sections marked "Perhaps a bar off" are the ones to check. *Bar earlier* and *Bar later* move the selected sections, or all of them.
3. *Save and open*, or *Save and prepare another*. A song that is already there is never replaced: the new one gets a number.

| What | Where it comes from |
|---|---|
| Tempo, bars | The click track, also with tempo changes. Without one, [the music](#downloads), also when its tempo changes; a click track that follows it can then be added |
| Time signature | How the click is accented, what the guide counts. If it is wrong, choose it; *Bars start on click* moves the bar lines |
| Sections | What the guide says ("Coro", "Verse 2, two, three, four"), in Spanish or English, one or two bars ahead |
| Buses | The names of the files: CLICK, GUIDE, MD, DRUMS, PERC, BASS, AG, EG, KEYS, CHOIR, VOICE, OTHERS, ORIGINAL (muted) |

### From a finished song
A single file is separated into DRUMS, BASS, VOICE and OTHERS, and the song itself is kept muted in ORIGINAL. This takes about as long as the song lasts, or a little more on a slow computer.
Some of each part is always heard in the others. Use songs that you have the right to use.

### Downloads
Three things need a file that is downloaded once, only when you ask for it, in this window or in Options ▸ Live:

| What | File | Without it |
|---|---|---|
| Separating a finished song | HTDemucs, 84 MB | The song stays in one piece |
| Following the beat of a song without a click track | Beat This!, 40 MB | Only songs with one steady tempo |
| Reading what the guide says | Whisper *small*, 190 MB | Sections are added by hand |

After that everything is done on the computer and no audio is sent anywhere. On x86 they need a processor with AVX2 (most since 2013 to 2015).
In songs with little percussion the bars can start on the wrong beat: *Bars start on click* corrects it for the whole song.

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

**From a phone or tablet:** tick *Control from a phone or tablet* and open the address shown, on the same network. The page is based on ReaSet, by djenttleman.
As *Director* it controls; as *Player* it only shows. It is off until you turn it on. Set a PIN in Options ▸ Live: without one, anyone on the network can control it, and anyone can look in any case.
The connection is not encrypted, so use a network you trust. If a phone loses the network the music goes on, because the program decides what comes next.
Lyrics and chords are not made yet.

## In the session
Sections are ordinary arranger sections. `extra.live` = `{title, atEnd, endBar}` describes the song; each bus is a folder with `extra.liveBus`, its name.
The list is in `extra.setlist` = `{songs, options}`; tracks that came from songs have `extra.fromSong`.
The code is in `src/prep` and `src/live` (no widgets), `src/ui/shell/song_prep.cpp` and `src/ui/shell/live_ui.cpp`.
