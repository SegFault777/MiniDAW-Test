# Editing

## Regions
A region is a "piece" lying on a track. An audio region holds part of a recording or file, a MIDI region holds notes.

| To do this | Native | Vulkan |
| --- | --- | --- |
| Select | click | click |
| Move | drag (follows the Snap grid) | drag (follows the grid; hold `Alt` to move freely) |
| Resize | drag the right edge | drag the right edge |
| Duplicate while moving | - | `Alt`+drag (Logic Pro / Pro Tools) |
| Split | put the playhead there and `Ctrl+T` | `S` at the playhead, or the **Scissors** tool (`3`) and a click |
| Copy / cut / paste | `Ctrl+C` / `Ctrl+X` / `Ctrl+V` (paste goes to the playhead) | same |
| Duplicate | `Ctrl+D` | `Ctrl+D` |
| Delete | `Delete` | `Delete` (the **Eraser** tool `4` deletes by clicking); `Shift+Delete` is a **Ripple Delete** that closes the gap (Pro Tools Shuffle) |
| Mute | `Ctrl+M` | `Ctrl+Shift+M`, or the **Mute** tool (`5`) |
| Rename | `F2` | `F2` |
| Create | double-click an empty part of a Software Instrument / Drummer lane (4 bars) | the same, or draw with the **Pencil** (`2`) |

All editing functions are in the **Functions** menu (Native) or the **Region / MIDI / Audio** menus (Vulkan), and in the right-click menu of a region.

### All regions
- **Repeat Region...** - puts N copies one after another.
- **Join Regions** - merges the region with the next one. MIDI notes are combined; audio from the same recording is joined.

### MIDI region functions
| Function | Description |
| --- | --- |
| Quantize... | Moves notes onto a grid (1/4 to 1/32) with strength (0-100%), swing and an option to quantize lengths too. |
| Scale Quantize... | Moves notes into the key and scale you choose. 12 scales. |
| Humanize... | Loosens timing and velocity a little so it sounds played by a person. |
| Arpeggiate... | Spreads stacked notes into an arpeggio. |
| Chord Trigger... | Turns single notes into chords (10 types). |
| Transpose... | -48 to +48 semitones |
| Crescendo / Decrescendo... | Changes velocity gradually from a start to an end value. |
| Fixed Note Length... | Makes all notes the same length |
| Scale Velocity... | Multiplies velocity (%) and adds an offset |
| Legato | Stretches each note up to the next one. |
| Fix Overlaps | Cuts the earlier note when the same pitch overlaps. |
| Remove Duplicate Notes | Keeps one of two identical notes. |
| Retrograde | Plays backwards |
| Invert Pitches | Mirrors the pitches around the middle of the lowest and highest note. |

### Audio region functions
| Function | Description |
| --- | --- |
| Strip Silence... | Cuts away the parts quieter than a threshold (dB). You set the minimum silence length and padding; the cut edges get a short fade. |
| Detect Tempo... | Analyses the tempo and lets you choose *follow the project tempo* or *set the project tempo to this value*. |
| Reverse Region | Plays backwards |
| Trim Start to Playhead / Trim End to Playhead | Cuts the start or the end of the region at the playhead (Vulkan version; the audio keeps its place, the region only gets shorter). Not for stretched or transposed audio. See [the audio editor](vulkan-interface.md). |
| Normalize Region | Raises the level until the loudest peak reaches the maximum. |
| Measure Loudness | Reports the integrated loudness of the region in LUFS (ITU-R BS.1770 / EBU R128). |

Strip Silence cannot be used on audio that has been stretched or transposed (Follow project tempo, Transpose).

The **gain** and the **fade in / out** of an audio region are set in the inspector (sliders) or, in the Vulkan version, by dragging the fade handles in the [audio editor](vulkan-interface.md).

**Editing a part of the waveform (Vulkan version, Editor tab).** Drag in the waveform to select a part; the buttons under it work on the selection: **Delete** (closes the gap, the region gets shorter), **Silence**, **Fade In**, **Fade Out**, **-3 dB**, **+3 dB** and **Restore** (the original audio again, only after silence, gain or fade edits and only until the project is closed). While the mouse is over the editor, the Delete key cuts the selection instead of deleting the region. The square handle at the right sets the region gain, **Start -** / **Start +** move the audio under the region by 10 ms (Shift: 1 ms) without moving the region. Ctrl + wheel zooms. Every edit is one undo step. Not available for stretched or transposed audio.

**Beat markers (Vulkan version, Editor tab).** The **Beats** button shows the hits found in the audio as markers (**Sens -** / **Sens +** find fewer or more). Drag a marker to move that hit only: the parts next to it are stretched, the rest of the audio is not changed. **Groove** moves the hits to where the current groove template puts them (make one first with Make Groove Template on a MIDI region). Not available for stretched or transposed audio. Every move is one undo step.

**Syllables and attacks.** With **Beats** on, the **Syllables** button shows the starts of the syllables of a voice (blue) instead of the hits (orange); drag one to move that syllable only. **Attack -** / **Attack +** make the attacks of the hits in the selection (or in the whole region) 3 dB softer or stronger; the rest of the audio does not change and **Restore** brings the original back.

**Pitch (Vulkan version, Editor tab).** The **Pitch** button shows the sung notes found in the audio as bars at their pitch; orange bars are more than 10 cents away from a semitone. **Tune** moves the notes in the selection (or in the whole region when nothing is selected) to the nearest note of the chosen **Scale** and **Key** (Chromatic = every semitone); **Vibrato** takes the vibrato out of those notes while the pitch of each note stays; **-1 st** / **+1 st** move the selection by a semitone (Shift: 10 cents). The length of the audio does not change; large shifts change the colour of a voice unless **Formants** is on (it keeps the spectral envelope of the voice; slower, and not perfect). Every edit is one undo step.

**Vocal to MIDI.** *Region > Convert Vocal to MIDI* (or **To MIDI** in the Pitch view) writes the sung notes of an audio region as MIDI notes on a new track. It follows the pitch, so notes sung legato (without a new attack) are found, and vibrato does not split a note. It works for one voice or instrument at a time, not for chords; for plucked or struck notes with clear attacks, *Convert Melody to MIDI* can be the better choice.

## Functions borrowed from other DAWs (v0.12, Vulkan version)
| From | Function | What it does |
| --- | --- | --- |
| **Logic Pro** | **Adapt Project Tempo to Region...** (Region menu) | Sets the project tempo so the selected audio region lasts exactly N beats (0 = guess the beats from the audio). Drop in a drum loop and the whole project follows it. |
| **Logic Pro** | **Make Groove Template** / **Apply Groove Template...** (MIDI menu) | Takes the timing and velocity feel of one MIDI region and lays it over another, with a strength control. |
| **Ableton Live** | **Capture MIDI** (`Ctrl+Shift+C`) | Turns what you just played, without recording, into a MIDI region. See [Recording](recording.md). |
| **Ableton Live** | **Fold** and **Scale Highlight** in the piano roll; **Transform** tools | Fold shows only the rows that have notes or belong to the scale; Highlight shades the scale and outlines notes outside it; Stretch x2 / /2, Strum, Double Pattern in the Functions menu. |
| **FL Studio** | **Chord Stamp** (Stamp menu of the piano roll) | One click writes a whole chord (any of 10 types, or a diatonic triad / seventh in the key). |
| **FL Studio** | **Riff Machine...** (`Ctrl+R`, `Ctrl+Alt+R` for a new roll) | Writes a musical melody in the key and scale you pick; the seed decides which riff you get. |
| **Cubase** | **Logical Editor...** (`Ctrl+L`) | Filter notes by pitch, velocity, length and position (two conditions) and then delete, transpose, set or scale velocity and length, move... all the matching notes. |
| **Cubase** | **MixConsole Snapshots** | Save the whole mixer balance under a name and recall it; see [Mixing](mixing-and-effects.md). |
| **Pro Tools** | **Tab to Transient** (`Tab` / `Shift+Tab`) | Jumps the playhead to the next / previous hit of the selected audio region. |
| **Pro Tools** | **Beat Detective...** (Region menu) | Cuts an audio region at its transients and can pull the pieces onto the grid (conform). |

## More functions from other DAWs (v0.13, Vulkan version)
All of them are in the command palette (`Ctrl+K`) and the menus named below; each one is a single undo step. "Locators" are the left and right ends of the cycle range.
| From | Function | What it does |
| --- | --- | --- |
| **Ableton Live** | **Insert Silence at Locators** / **Delete Time at Locators** (Edit menu) | Opens or closes a gap of the locator length on **every** track. Regions that cross the edge are cut; markers, the points of the automation lanes and the tempo changes behind it move with the music (the time signature does not). |
| **Logic Pro** | **Fit Region to Locators** (Region menu) | Stretches the selected audio region so that it starts at the left locator and ends at the right one. The region follows the tempo afterwards. |
| **FL Studio** | **Flam...** (MIDI menu) | Adds a quieter grace note of the same pitch a few ticks (960 per beat) before every note. |
| **FL Studio** | **Chop Notes...** (MIDI menu) | Cuts every note into 2 to 32 equal pieces that retrigger (stutter effect). |
| **Pro Tools** | **Separate Region at Locators**, **Trim Region to Locators** (Region menu) | Cuts the region at both locators, or throws away everything outside them. |
| **Pro Tools** | **Repeat Region...** (Region menu) | Puts the number of copies you type (1 to 64) directly behind the region. |
| **Pro Tools** | **Auto Crossfade** (Region menu) | Where audio regions of the track overlap, the earlier one fades out and the later one fades in over the overlap. |
| **Cubase** | **Transpose Track...** (Track menu) | Moves every region of the track: the notes of MIDI regions, the pitch of audio regions. Drummer regions are left alone. |
| **Cubase** | **Dissolve Region by Pitch** (MIDI menu) | Splits a MIDI region into one region per pitch, each named after its note (they lie on top of each other on the same track). |
| **Cubase** | **Move Region to Playhead** (Region menu) | Moves the selected region so that it starts at the playhead. |
| **Logic Pro** | **Comp: Swipe Take at Locators** (Region menu) | Record several takes on top of each other (they lie as overlapping regions on one track). Select a take, set the locators, and this take plays between them: the other takes are cut there and muted (still on the track, so you can swipe again). |
| **Logic Pro** | **Comp: Use Take for Whole Region** / **Comp: Flatten Track** (Region menu) | The first one makes the selected take play everywhere it lies. Flatten deletes the muted pieces that lie under a playing region, which leaves the comp as ordinary regions. |
| **Pro Tools** | **Elastic Quantize...** (Region menu) | Finds the hits in an audio region and stretches the parts between them so that every hit lands on the grid (strength 1) or part of the way. The region keeps its position and length; undo brings the original back. Works on regions that are not time-stretched or transposed. |
| **Logic Pro** | **Convert Audio Hits to MIDI...** (Region menu) | Finds the hits of an audio region and tells kick (mostly low sound), hi-hat (noisy) and snare (the rest) apart; writes them as notes of a new Drum Kit track. The louder the hit, the higher the velocity. |
| **Logic Pro** | **Detect Chords** (MIDI menu) | Puts a marker with the name of the chord (C, F, G7, Am7, ...) where the chord of a MIDI region changes. Triads, suspended, sixth and seventh chords. |
| **Logic Pro** | **Transpose Project...** (Edit menu) | Every MIDI region and the pitch of every audio region by the same interval. Drummer regions stay. |
| **Logic Pro** | **Split Stereo Region** (Region menu) | Left and right channel of an audio region on two new tracks, hard left and hard right; the original is muted. |
| **Logic Pro** | **Set Locators from Region** / **Set Rounded Locators from Region** (Region menu) | The locators follow the region; the rounded one takes whole bars. |
| **Ableton Live** | **Duplicate Loop** (Edit menu) | Copies what is between the locators right behind it on every track (what was behind moves later) and makes the loop twice as long. |
| **Ableton Live** | **Consolidate Regions** (Region menu) | The regions of the selected track inside the locators become one region: MIDI with all the notes, audio as one new recording. |
| **Ableton Live** | **Region Speed x2** / **Region Speed /2** (Region menu) | Audio: twice as fast and half as long (or the other way round) with the same pitch. MIDI: the notes are rescaled. |
| **Ableton Live** | **Insert Bar at Playhead** / **Delete Bar at Playhead** (Edit menu) | Insert Silence / Delete Time with the length of one bar, at the playhead. |
| **Ableton Live** | **Convert Melody to MIDI** (Region menu) | One voice or instrument (not chords, not drums) to the notes of a new Software Instrument track. |
| **Pro Tools** | **Close Gaps** (Region menu) | The regions of the track move left until they touch. |
| **Pro Tools** | **Invert Polarity**, **Mono Mixdown** (Region menu) | New audio inside the region: the signal turned upside down, or left and right added. Undo brings the original back. |
| **Pro Tools** | **Fade All Regions...** (Region menu) | The same fade in and fade out (in ms) on every audio region of the track. |
| **Pro Tools** | **Remove Short Regions...** (Region menu) | Deletes the regions of the track that are shorter than the length you give. |

## Piano roll
Double-click a MIDI region, or open the **Piano Roll** tab (`P`, Native) / **Editor** tab (`E`, Vulkan).

- **Add a note**: click an empty cell; drag to the right to set the length.
- **Move**: drag a note (time and pitch). **Resize**: drag the right end of a note.
- **Delete**: right-click a note, or select it and press `Delete`.
- **Select several notes**: `Shift`+click adds / removes, `Shift`+drag on an empty spot draws a rectangle, `Ctrl+A` selects all.
  Selected notes move and resize together, and you can use `Ctrl+C` / `Ctrl+X` / `Ctrl+V` (paste at the playhead) and `Ctrl+D` (duplicate right behind).
- **Velocity**: drag the bars in the lower area up and down.
- **Keys**: click the keys on the left to hear them.
- **Zoom**: `Ctrl`+wheel (horizontal), wheel (vertical scroll), `Shift`+wheel (horizontal scroll)

### The Vulkan piano roll
The Vulkan version's piano roll follows the MIDI editors of Logic Pro and Ableton Live:
- A real **piano** on the left; click or glide across it to hear the notes.
- **Velocity colours** (Logic Pro): blue = soft, green, yellow, red = hard; switch to track colour with the *Colour* menu. Notes show their names when long enough.
- **Region bar** above the ruler (Logic Pro): drag its end to resize the region.
- **Grid** menu with **Auto** (Ableton Live), **Snap**, and a **Quantize** button with its own value (`Q`).
- **Functions** menu: Scale Quantize, Humanize, Legato, Fixed Length, Transpose, Crescendo, Stretch, Strum, Double Pattern, Retrograde, Chord Trigger, Arpeggiator, Logical Editor, Groove ...
- The **chord** of the selected notes (or of what sounds at the playhead) is named in the toolbar: C, Am, G7, Cmaj7, C/E ...
- **Key and scale**, **Highlight**, **Fold**, **Lock** (notes snap to the scale), **Stamp** (chords), **Ghost** notes of the other regions.
- A **velocity lane** you can paint: drag across the notes. Drag the divider above it to make it taller.
- Keys: `B` draw mode, `Q` quantize, arrows nudge in time (left / right) or by a semitone (up / down; `Shift` = octave), `Ctrl+D` duplicate, `Alt`+drag copy, `Delete` remove, `Esc` deselect.
- Two zoom sliders (H and V) in the toolbar and the **info line** in the status bar that describes the note under the mouse.
- `Shift+X` makes the bottom panel as large as possible; `F7` switches to the Edit workspace.

## Step sequencer
Select a Drum Machine track (double-click its header) and the **Step Sequencer** tab opens. Click the cells of 4 rows (Kick, Snare, Hi-Hat, Clap) x 16 steps to switch them on or off; drag to paint several cells.
While playing, the current step has a white outline. The pattern repeats one bar (sixteen 16th notes) at a time.
**Track > Convert Pattern to MIDI Region...** turns the pattern into a MIDI region of any number of bars.

## Drummer
Select a Drummer region and open the **Drummer** tab.
- **Style**: Rock, Pop, Hip-Hop, House, Funk, Disco
- **Complexity / Loudness / Swing**: sliders
- **Fills**: a fill at the end of bars
- **New variation**: the same settings played differently (changes the random seed)
- **Bars**: region length

## Undo
`Ctrl+Z` (undo), `Ctrl+Shift+Z` or `Ctrl+Y` (redo). Tempo and automation changes can be undone too. The last 60 steps are kept. A drag (a fade handle, or the gain and fade sliders of an audio region) is one step, not one per movement.

## Clip Launcher (Vulkan version)

Open the **Launcher** tab of the bottom panel (*Mix > Show Launcher*). Each row is a scene, each column a track. Select a region on a track and click **+** in a cell to keep a copy of it as a clip. Click a clip to launch it: it starts at the next bar (change **Quantize** to half bar, beat or now) and repeats for 64 beats; launching another clip on the same track replaces it from the same boundary on. Click a scene name to launch the whole row (tracks that have no clip in the scene stop), the small square at the top of a column stops that track, **Stop All** stops everything. What was launched is put on the timeline as ordinary regions, so you can edit, bounce and save it. The scenes and the clips in the cells are saved with the project (a clip of a fresh recording that has no file of its own is not).

## Light and dark theme

Preferences > **Theme** switches between Dark and Light (the Vulkan version also has *View > Light Theme*). The Vulkan and Native versions change at once, the Qt version at its next start.

## Punch In / Out, pre-roll and the input level (Vulkan version)

With the cycle on (and punch off) every pass of an audio recording becomes a take of its own; the newest complete pass plays, the others are muted under it for comping. *Transport > Punch In/Out* turns punch on; *Set Punch to Cycle Range* takes the range from the cycle range (the range shows as a red band above the ruler). With punch on, a recording keeps only what lies between the punch-in and the punch-out and stops by itself at the punch-out; MIDI notes outside the range are ignored. *Pre-roll: Next Setting* cycles 0 / 1 / 2 / 4 bars that play before the recording starts. The bar under the record button shows the input level; it turns red when the input reached full scale (click it to reset). Punch and pre-roll are saved with the project.
