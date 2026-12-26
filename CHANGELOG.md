# Changelog

All notable changes to this project are documented in this file.

## [0.15] - in progress

### Added (wip15: light theme)
- **Theme: Dark / Light** in Preferences (Vulkan, Native and Qt); the Vulkan version also has *View > Light Theme* and applies it at once, as does the Native version. The setting is kept (`theme` / Qt `ui/theme`).
- Vulkan and Native translate every colour where it is drawn (`src/ui/ThemeMap.h`): greys change their lightness, strong colours keep their hue (bright ones are darkened a little to be readable on white), logos are not changed, and About uses the wordmarks made for light backgrounds.
- Qt: a light palette and the style sheet with its colours swapped, applied at the next start. Not compiled here; widgets that paint with their own dark colours may stay dark.
- Not done: the Apple app follows its own appearance and has no switch.
- Tests: the command and both toolkits' light screens in the UI tests.

### Added (wip14: loop recording takes)
- With the cycle on, an audio recording that passes the end of the loop becomes one take per pass, each a region of its own on the track (`Session::addLoopTakes`). The newest complete pass plays; the others are muted and lie under it, ready for Quick Swipe Comping (`swipeComp`). One undo step for the whole recording. Not with punch, and MIDI recording is unchanged.
- Tests: `testV015LoopTakes` (two and a half passes, a start in the middle of the loop, no complete pass, one take when the loop end is not reached or punch is on; ASan/UBSan clean) and a loop recording in the Vulkan UI test.

### Added (wip13: the MiniDAW logo)
- The logo and wordmark by SegFault777 (CC BY-NC-SA 4.0, `resources/logos/`) are used in About MiniDAW, the README, the program icon (`resources/app.ico`, also the source of the Linux and macOS icons), the Windows installers (wizard images and setup icon) and inside the program (menu bar of the Vulkan version, control bar of the Native version, window icon of the Qt version).
- About MiniDAW shows what the edition is built on with MiniDAW's own wordmarks (`for Vulkan`, `for Qt`, `for Metal` in the Apple app, `for Win32` in the Native version); no logo of another company is used. Trademark notices for the names are in About and in THIRD-PARTY.md.
- `tools/gen_logos.py` makes `src/ui/LogoData.h` (the logos as runs of pixels, so no renderer needs image support), the icon and the installer images from the PNG files.
- Fixed: the Windows icon resource was named `IDI_ICON1` while the windows load resource 1, so they had no icon of their own.
- Not tried: the Qt, Apple and installer changes were not compiled here (no Qt, no Mac, no Inno Setup).

### Added (wip12: punch, pre-roll, input level)
- **Punch In / Out** (`Session::setPunch`, `src/core/Recording15.cpp`; *Transport > Punch In/Out*, *Set Punch to Cycle Range*): while it is on, a recording keeps only what lies between the two beats. The transport may start earlier and run on; an audio recording drops the input before the punch-in and after the punch-out (counted in input frames from where the transport started), a MIDI recording ignores notes played outside and cuts a held note at the punch-out; the new region starts at the punch-in. The play position reaching the punch-out stops the recording by itself (`punchDone()`, checked every frame by the Vulkan UI). The range is shown as a red band in the strip above the ruler and a red tint with two lines in the lanes.
- **Pre-roll** (`Session::setPreRollBars`, *Transport > Pre-roll: Next Setting*: off / 1 / 2 / 4 bars): when a recording starts with the transport stopped, playback begins that many bars before the recording start (the punch-in if punch is on); nothing from the pre-roll is kept. It works together with the count-in and with punch.
- **Input level** (`Session::inputPeak()`, `inputClipped()`): a bar under the record button shows the peak of the recorded input (slow fall), it turns red when the input reached full scale; a click on it resets it.
- Punch (on, in, out) and pre-roll are saved with the project; older projects load with both off.
- Not done: the audio device side (WASAPI exclusive, ASIO, input monitoring, latency measurement) needs hardware and the platform code; the input offset is still the manual one in Preferences; no loop recording into takes yet (comping of existing takes is there).
- Tests: `testV015Recording` (punch 2 s .. 3 s out of 5 s of input is exactly that second, pre-roll of 2 bars skips 4 s, pre-roll and punch together, punch done and a range that is not one, MIDI notes outside the punch are ignored and a held note is cut, the input level with a slow fall and clipping, saving and loading, a recording without both is kept whole as before; ASan/UBSan clean) and the punch / pre-roll commands, the level bar, the clip indicator and the automatic punch-out in the Vulkan UI test.

### Added (wip11: clip launcher is saved)
- The scenes (names) and the clips in the launcher cells are saved with the project (`"scenes"` and `"clips"` in the .mdaw file, `src/core/ProjectIO.cpp`) and come back when it is loaded; loading a project replaces the scenes of the session. MIDI clips (notes, drummer settings) and audio clips that come from a file (path, used part, follow tempo / transpose, gain, fades) are kept; audio clips wait for their decoding like regions do (`decodeAndAttach` handles them too, a clip that follows the tempo is stretched for the tempo at the start of the project).
- Not kept: a clip of a fresh recording that has no file of its own, and in a project package or backup a clip whose audio the package does not carry (it is dropped instead of pointing to a file that is not there). Projects without scenes load as before.
- Tests: `testV015LauncherSave` (scenes, MIDI and audio clips, gain and fades, launching the loaded clips, saving again after removing a scene, a loaded project replaces the scenes; ASan/UBSan clean) and a save / load round trip with screenshots in the Vulkan UI test.

### Added (wip10: clip launcher)
- **Clip Launcher** (`src/core/Launcher15.cpp`, the **Launcher** tab of the bottom panel, command *Mix > Show Launcher*): scenes are rows and tracks are columns. A cell keeps a copy of a region (**+** keeps the selected region of that track as a clip, **x** removes it). A click on a clip **launches** it: copies of it are put on the track's timeline back to back from the next bar (**Quantize**: 1 bar, 1/2 bar, 1 beat or now) for 64 beats (`launchClip(t, scene, quantizeBeats, horizonBeats)`), and whatever an earlier launch put on that track is cut at the same boundary. A scene name launches the whole row (tracks without a clip in it stop theirs), the small square in a track's column head stops that track, **Stop All** stops everything (regions that were launched are cut at the boundary; MIDI notes and audio frames are cut with them). The clip that plays or is next is highlighted.
- Launching works by placing ordinary regions (`Region::launchScene` marks them), so the engine is unchanged and what was launched can be bounced, edited and saved like any other region. One undo step per click, also for a whole scene or Stop All.
- Not done: (the slots are saved since wip11) clips do not loop forever (64 beats from the launch, launch again to go on); no follow actions, no launching of a clip while the transport is stopped differently from playing (the boundary is computed from the play position either way); no recording into slots.
- Tests: `testV015Launcher` (scenes, slots, quantized launch from 5.3 -> 8, cut by another launch, stop in the middle of a clip cuts its notes, scene launch with stop of the other tracks, Stop All, removing a scene moves the clips up, audio clips share the audio and are cut by frames; ASan/UBSan clean) and a Launcher tab test in `tests/vulkan_tests.cpp` (add scene, keep a region, launch, stop, scene label, Stop All, quantize, clear, remove scene).

### Added (wip9: syllables and transients)
- **Syllables** (`dsp::findSyllables`, the **Syllables** button next to Beats): the starts of the syllables of a voice are shown as blue markers instead of the hits. The level envelope (10 ms rms, smoothed over 25 ms) is searched for peaks; two peaks are two syllables when the level between them drops by 14 - 12 * sensitivity dB (8 dB at 0.5) and they are at least 80 ms apart; a boundary is the lowest point between two peaks, the first start is where the first peak begins to rise. **Sens -/+** change the sensitivity. Dragging a marker moves that syllable start only (`Session::moveBeat(..., syllables = true)`): the parts next to it are stretched, the rest is bit for bit the same; one undo step.
- **Attacks** (`Session::scaleTransients`, the **Attack -** / **Attack +** buttons): the attack of every hit in the selection (or in the whole region) gets 3 dB softer or stronger, as a bell from 10 ms before to 30 ms after the hit, the rest of the audio is not touched. **Restore** works afterwards; with no hit in the range nothing happens and there is no undo step.
- Tests: `testV015SyllablesTransients` (four syllables with a 16 dB dip found within 40 ms, a constant tone is one syllable, silence none, moving the third syllable by 50 ms while the others stay and the audio before it is identical; eight clicks made 6 dB stronger, only the hits of a range made softer, nothing outside the bells changes, restore, no-op cases; ASan/UBSan clean) and the Syllables / Attack clicks in the Vulkan UI test.

### Added (wip8: formant-keeping pitch shift)
- **Formants** (`dsp::shiftPitchFormant` in `src/dsp/Stretch.cpp`; **Formants** toggle in the Pitch view): Tune and the **-1 st / +1 st** buttons can keep the colour of the voice. The part is shifted as before (`flex`), then every frame of the result is given the spectral envelope of the same moment of the original: STFT 2048 / hop 512, cepstral smoothing (40 coefficients) of both spectra, the ratio limited to +-12 dB, overlap-add. `Session::shiftPitchRange` and `tunePitchRange` got a `keepFormants` argument (default false). It is off by default because it has not been listened to, and it is slower.
- On a synthetic vowel (150 Hz, formant at 800 Hz) a plain shift of +5 semitones moves the formant to 1067 Hz, the formant-keeping shift to 843 Hz; -4 semitones: 640 Hz against 745 Hz. It is a correction of the envelope, not a perfect one: expect a few percent to 20 % of the formant to follow the pitch, and a level change of a few dB.
- Tests: `testV015Formants` (the vowel above for +5 and -4, pitch within 15 cents, level within 6 dB, short input, through `shiftPitchRange` with and without `keepFormants`; ASan/UBSan clean) and the Formants toggle and a shift with it in the Vulkan UI test.

### Added (wip7: scales, vibrato)
- **Tune into a scale** (`Session::tunePitchRange(..., scaleMask, root)`): the **Scale** button of the Pitch view cycles Chromatic / Major / Minor / Major Pentatonic / Minor Pentatonic and **Key** the root; **Tune** then moves every note to the nearest note that the scale allows (0xFFF = every semitone, 0xAB5 = major, 0x5AD = natural minor).
- **Vibrato** (`Session::flattenVibrato`, the **Vibrato** button): takes the vibrato out of the notes in the selection (or of the whole region). The deviation of the pitch from the median of its note is followed frame by frame and the note is played back a little slower where it is too high and faster where it is too low (variable-rate resampling with Catmull-Rom interpolation); a vibrato has no mean, so the read position drifts by a millisecond at most. Length, loudness and the pitch of the note stay; 10 ms at both ends are blended with the original.
- **Changed**: `dsp::segmentPitch` no longer cuts a note when a wide vibrato (up to a semitone from top to bottom) swings: a note ends when the pitch has left the average of the last ~270 ms by more than the split value for four frames in a row, and the new note begins at the first of them. This also makes Convert Vocal to MIDI and Tune more reliable for singers with a strong vibrato.
- The toolbar under the waveform has two rows now (editing; Beats / Pitch with their tools), the buttons no longer run under the inspector.
- Tests: `testV015ScaleAndVibrato` (C# + 30 cents goes to D in C major and to C# chromatic, A minor pentatonic, an empty scale; a +-50 cent vibrato goes from 0.32 to below 40 % of that, half amount about half, the note stays at 60.0 +- 0.12, level within 1.5 dB, undo) and the Scale / Key / Vibrato clicks in the Vulkan UI test.

### Added (wip6: vocal to MIDI)
- **Convert Vocal to MIDI** (`Session::convertVocalToMidi`, `src/core/Pitch15.cpp`; Region menu and the **To MIDI** button of the Pitch view): one voice or instrument becomes MIDI notes on a new track, built from the pitch notes of wip5. Unlike Convert Melody to MIDI (v0.14, which needs an attack for every note) a change of pitch starts a new note, so **legato singing** works; vibrato stays inside one note; two notes of the same pitch with a gap under 50 ms become one; velocity follows the level of each note. Pitches are rounded to the nearest semitone (24 .. 108). One undo step.
- Tests: `testV015VocalToMidi` (legato 57 - 60 - 64 with vibrato of 30 cents found as three notes within 0.2 beats, which Convert Melody cannot do; gaps of 30 ms and 200 ms; noise; bad input) and the To MIDI button in the Vulkan UI test.

### Added (wip5: vocal pitch)
- **Pitch tracking** (`dsp::trackPitch`, `dsp::segmentPitch` in `src/dsp/AudioAnalysis.cpp`): YIN on the mono mix (70 .. 1000 Hz, a result every 512 frames, at 22.05 kHz internally), then grouping of the voiced frames into sung notes (a new note when the pitch leaves the running median by more than 0.7 semitone, notes shorter than 60 ms are dropped).
- **Pitch view** (Vulkan Editor tab, **Pitch** button): the notes as bars at their pitch with the semitones as faint lines; a note that is more than 10 cents off its semitone is orange, and the bar is labelled with the note name and the deviation in cents. Beats and Pitch exclude each other.
- **Correction by section** (`src/core/Pitch15.cpp`): `Session::shiftPitchRange` (the **-1 st / +1 st** buttons on the selection, Shift = 10 cents) and `Session::tunePitchRange` (**Tune**: every note that touches the selection, or the whole region without a selection, moves to the nearest semitone, `strength` 0..1). The length does not change, the edges of a changed part are blended with the original over up to 10 ms, one undo step.
- Not done: formant preservation (the shift is a plain pitch shift, so large shifts change the vowel colour), scales / keys other than chromatic, drawing the pitch curve by hand.
- Tests: `testV015Pitch` (three notes found within 80 ms and 10 cents, one tuned alone, all tuned, half strength, +2 semitones on a section, undo, bad input; ASan/UBSan clean) and a pitch UI test in `tests/vulkan_tests.cpp`.

### Added (wip4: audio beat markers)
- **Beat markers** (`src/core/BeatMarkers15.cpp`, Vulkan Editor tab): the **Beats** button shows the hits found in the audio as orange markers (`Session::beatMarkers`; **Sens -/+** find fewer or more hits). Dragging a marker moves that hit only (`Session::moveBeat`): the two parts next to it are time-stretched, everything before the previous hit and after the next one is bit for bit the same, and the move is held within what the neighbours allow (stretch between 1/4 and 4, at least 10 ms). One undo step.
- **Groove correction of audio** (`Session::grooveCorrectAudio`, the **Groove** button): the hits move to where the groove template (Make Groove Template on a MIDI region) puts them, with the same elastic warping as Elastic Quantize. Region length and position stay the same.
- Tests: `testV015BeatMarkers` (eight clicks found within 6 ms, one moved by 60 ms while the others stay, the audio before it bit identical, undo, clamping, bad input; a groove with two late 16ths; ASan/UBSan clean) and a marker drag test in `tests/vulkan_tests.cpp`.

### Added (wip3: waveform editing)
- **Selection editing in the audio editor** (`src/core/WaveEdit15.cpp`, Vulkan Editor tab): drag in the waveform to select a part (a click still moves the playhead), then **Delete** (cuts it out and closes the gap; the Delete / Backspace key does the same while the mouse is over the editor), **Silence**, **Fade In / Fade Out** over the selection, **-3 dB / +3 dB**, and **Restore** (brings the original audio back into the selection). Silence and gain have 5 ms ramps at the edges, Delete crossfades the join, so none of them clicks. Every edit is one undo step and works on a new copy of the audio (the file is not touched).
- **Restore** keeps the audio from before the first selection edit in memory (`Region::orig`); it works after silence, gain, fades and earlier restores, not after Delete (the length changed) and not after saving and reopening the project (not saved). Other operations that replace the audio drop the link, which is checked, not assumed.
- **Gain handle**: the square handle at the right of the waveform sets the region gain by dragging (+12 dB at the top, -24 dB at the bottom, double-click = 0 dB), one undo step per grab.
- **Start point**: `Start -` / `Start +` move the audio under the region by 10 ms (Shift: 1 ms) while the region keeps its place (`Session::slipRegionAudio`).
- Zoom, drag trimming of the fades and Trim Start / Trim End at the playhead were already there since v0.12 / v0.13.
- Tests: `testV015WaveEdit` (silence, gain, fades, delete with a join without a jump, restore to the sample, undo, slip, bad input; ASan/UBSan clean), a selection test in `tests/vulkan_tests.cpp` (drag, Silence, Restore, Delete key, undo).

### Added (wip2: automation of any parameter)
- **Lanes for any parameter** (`src/core/Automation15.cpp`, `Model.h`): `ParamLane` for a parameter of a track's instrument (slot -1) or insert (slot 0, ...), found by name; the four fader lanes and the new ones are handled alike (lane numbers: 0..3 fader, 4 and up parameter lanes). Segments are **linear, smooth or step** (`AutoPoint::curve`, saved in the project as a third number), lanes can be **locked**, and each has a **mode: Off, Read, Touch, Latch, Write** (engine: `automationTick` in `renderBlock`; Touch and Latch wait for `automationTouch` from knobs and faders or for a plug-in window's begin/end of edit). Writing keeps the line as it was up to the first touch, thins the points when playback stops and goes back to the old line over an eighth of a beat. **Copy, Cut, Paste, Delete Range** between the locators / at the playhead with the values scaled to the range of the target lane (a volume curve can become a filter sweep). **Automation follows regions** is an option (off by default): automation belongs to the track, region edits leave it alone.
- Interface (Vulkan, Automation tab): lane menu with "+ Add Parameter...", Mode, Curve (for new points), Lock, Remove Lane, Clear Lane, Copy / Cut / Paste / Delete Range; double-click on a point changes the curve of its segment. Knobs, pans, sends and faders report press and release to Session.
- **VST3 parameters as ordinary parameters** (`src/vst3/Vst3Params.h`, no Qt): `ParamBridge` makes a `dsp::Param` for each visible parameter of the plug-in's edit controller (stepped ones with the plug-in's names), hands changes to the processor as `IParameterChanges` (no allocation, once per change), takes edits of the plug-in window back and tells the controller what automation changed. **It is not connected to `Vst3Host.cpp` yet** (see HANDOVER.md).
- Tests: `testV015Automation` (curves, every mode, lock, copy / paste scaling, an insert's parameter, project round trip, region independence), a lane test in `tests/vulkan_tests.cpp`, the bridge in `tests/vst3_process_tests.cpp` (a made-up edit controller against the SDK headers).

### Added (wip1: projects that carry their files)
- **Save Project as Package, Collect Files, Back Up / Open Backup, Find Missing Files, Clean Up Unused Files** (`src/core/ProjectPackage.cpp`, File menu; `docs/user/projects-and-backup.md`). The package folder holds the project and the folders `Audio`, `Samples` (library loops) and `Bounces`; paths are relative; a file used by several regions is copied once (also when each region decoded its own copy); recordings without a file are written as WAV; the undo history counts as use when files are cleaned up. `writeProject` got a `PackageMap` (where the audio of each file goes), `decodeAndAttach` was cut out of `loadProject` for the relinking.
- **ZIP without a library** (`src/core/Zip.{h,cpp}`): CRC-32, Deflate (LZ77 with the fixed Huffman code) and a complete Inflate (stored, fixed and dynamic blocks), archives with UTF-8 names, refusal of names that leave the folder (zip slip) and of damaged data (checksum). No ZIP64: 4 GiB limit.
- Tests: `tests/zip_tests.cpp` (round trips, damaged streams, archives written by us are read by Python's `zipfile` and the other way round), `testV015Package` (package, move, missing file, relink, unused files and undo history, backup, restore, Collect Files).

## [0.14] - 2026-12-06

### Changed (wip1: Insert Silence / Delete Time, the mixing loops)
- **Insert Silence and Delete Time move the automation and the tempo track too** (`src/core/Features13.cpp`): the points of the four automation lanes (volume, pan, send A, send B) behind the span move with the music; Insert Silence holds the value at the cut across the gap, Delete Time starts the value that was at the end of the span at its beginning. The tempo points move the same way, a tempo ramp across the cut is held flat over the gap, and a tempo point inside a deleted span hands its tempo to the beginning of the span. Still one undo step; the time signature track is not moved yet.
- **`renderBlock` mixing loops** (`src/core/Session.cpp`): the fade curve (a sine per sample) of an audio region is worked out only inside the two fades, the rest is a plain gain (bit-identical output); the fader loop has a fixed case without any per-sample decision (bit-identical output, the default benchmark checksum did not change) and an automated case in which the pan law is not `cos` and `sin` for every sample but a rotation of (cos, sin) by a fixed angle in double precision. Output of automated tracks differs from before by at most one step of 16 bits. `tests/bench.cpp mix`: 32 audio tracks with fades and automation, 40 -> 70 times real time.
### Fixed (wip2 to wip4: CI)
- wip1 failed in every workflow: `tests/run.sh` ran the instrument test before building it (an old binary on the developer's machine hid this), and `Instruments.cpp` used `M_PI`, which MSVC does not define. Fixed in wip2; `tests/run.sh` is now checked with every test binary deleted first.
- **The Apple build** (`Build Linux and macOS` > `macos-apple`, failing since v0.13): `Json.cpp` used `std::to_chars` for doubles (macOS 13.3 and later) while the Apple version targets macOS 13. A fallback with snprintf / strtod is used for that target (`MINIDAW_JSON_NO_TO_CHARS` forces it; `tests/json_fallback_test.cpp`). The error was found by letting the CI job print compiler errors as annotations, which can be read through the API without the log.
- Version strings: every place says 0.14 (programs, installers, packaging scripts, `Package.swift`, CMake, CI).

### Added (wip2 to wip3: fifteen functions, VST3 limits)
- **Fifteen more functions** (`src/core/Features14.cpp`; commands in `StudioCommands.cpp`, dialogs in `StudioDialogs.cpp`; each one undo step; listed in `docs/user/editing.md`): Logic Pro - Convert Audio Hits to MIDI, Detect Chords, Transpose Project, Split Stereo Region, Set (Rounded) Locators from Region. Ableton Live - Duplicate Loop, Consolidate Regions, Region Speed x2 and /2, Insert / Delete Bar at Playhead, Convert Melody to MIDI (autocorrelation pitch tracking). Pro Tools - Close Gaps, Invert Polarity, Mono Mixdown, Fade All Regions, Remove Short Regions. `Session::insertSilenceImpl` (no undo step) lets Duplicate Loop be one step.
- **The audio side of the VST3 host is its own file** (`src/vst3/Vst3Process.h`, needs only the interface headers of the VST3 SDK, no Qt): any bus layout (mono, stereo, 5.1, 7.1 with a downmix), 64-bit plug-ins, blocks up to 8192 frames (was 2048), and oversampling by 2 or 4 (`MINIDAW_VST3_OVERSAMPLE`, a 129 / 257 tap Blackman filter, 64 frames of delay, error below -100 dB in the test). `Vst3Host.cpp` uses it. Described in `docs/user/plugins.md`.
- `tests/vst3_process_tests.cpp`: a made-up plug-in (mono in / 5.1 out, 64-bit only, refuses stereo, refuses 88.2 kHz, ...) checks the layouts, the pieces, the events, the fallbacks and the oversampling; run by `tests/run.sh` when `VST3_SDK_DIR` is set (CI clones the SDK for it). `Vst3Host.cpp` itself (Qt) cannot be built here; the part that uses the SDK was checked with the SDK headers only.
- `testV014Functions` (`tests/core_tests.cpp`): synthetic kick / snare / hi-hat, a melody of three notes, chord progression C - F - G7 and the rest.
- CI: the macOS (Apple) job prints the Swift errors as annotations (`::error::`), so that they can be read without downloading the log.

### Added (wip1: twenty built-in instruments)
- **Twenty calculated instruments** (`src/dsp/Instruments.{h,cpp}`): Grand Piano, Rhodes Piano, Harpsichord, Hammond Organ, Pipe Organ, FM Synthesizer, Synth Pad, Supersaw Lead, 808 Bass, Electric Bass, Acoustic Steel Guitar, Acoustic Nylon Guitar, Electric Guitar, String Ensemble, Harp, Flute, Alto Saxophone, Trumpet, Vibraphone, Choir. Five sound generators share the voice handling (16 voices): modal partials, a Karplus-Strong string, FM, additive organ, and a subtractive voice with a filter and formants. No sample files. Ids are `inst:<name>` and are stored in projects; they appear in the Browser (Inst tab), the instrument menu and as the title of the instrument card. Each has Volume, Tone and Release. Described in `docs/user/instruments.md`. The remaining instruments of the planned list (about 270) will follow in v0.15 to v0.25.
- `Session::makeInstrument` knows the ids (save, load, duplicate track and undo work without further changes). The Qt version plays them but does not list them.
- Tests: `tests/dsp_instruments_tests.cpp` (every instrument: finite and between -22 and -0.4 dBFS, in tune within 25 cents at three notes, velocity, release, quick release, reset, 24 notes at once, identical output on a new instance, Volume 0) and `testV014BuiltinInstruments` (play, save / load, duplicate, unknown id).

### Tests of wip1
- `testV014InsertDeleteAutomationTempo`, `testV014MixingLoops` (a lane that holds one value sounds like the fader; fades; a moving pan equals the fixed pan at the same frame; 64, 256 and 1000 frame blocks).

## [0.13] - 2026-12-04

### Added
- **Linux build (CMake)**: `CMakeLists.txt` builds the engine, the Qt version (`minidaw-qt`, Qt 6.4+) and the tests on Linux and macOS (Windows keeps `build.sh`). The Qt version builds and runs on Ubuntu 24.04.
- **Linux sound (ALSA)**: `src/platform/AudioAlsa.cpp` - sound output and input through ALSA, which also reaches PipeWire and PulseAudio. libasound is loaded at run time (no libasound: silent device, no crash). Low delay: the buffer is two periods of half the asked size, the audio thread asks for real-time priority and blocks in `snd_pcm_writei`. Tested against ALSA's own `null` device (`platform_tests.cpp`); not yet tried on real sound hardware.
- **Linux packages for the Qt version**: `packaging/linux/` - `make-deb.sh` (Debian / Ubuntu `.deb`, installs under `/opt`, launcher in `/usr/bin`, menu entry, icon) and `make-portable.sh` (`.tar.gz`; a `MiniDAW.portable` file makes the program keep settings and autosaves in a `data` folder beside it - implemented in `main.cpp` for Linux).
- **Apple version (not built or tried: no Mac)**: `Package.swift`, `apple/MiniDAW/*.swift` (SwiftUI window, toolbar, track list, mixer, inspector; AppKit file panels, key / scroll / pinch events and the host view; a Metal arrangement view with regions, waveforms and playhead), `src/platform/AudioCoreAudio.cpp` (Core Audio output with a small device buffer) and the C bridge `src/apple/MiniDAWBridge.*` (this one is tested on Linux: `tests/bridge_tests.cpp`).
- `tests/bench.cpp`: a benchmark of the audio engine with a busy project and a checksum of the output.

- **Vulkan version on Linux** (`src/vulkan/VkMainLinux.cpp`): an X11 window (xcb), xkbcommon keyboard, system TrueType fonts with per-language fallbacks (`TrueType.cpp` gained horizontal metrics, text rendering and `.ttc` files), file dialogs through zenity / kdialog, clipboard through xclip / wl-clipboard, portable mode and XDG paths, the glyph budget and the device-list cache of the Windows shell. `VkRenderer.cpp` creates an xcb surface on Linux. CMake target `MiniDAWVulkan` (shaders compiled with glslangValidator). Tried with Xvfb + lavapipe (software Vulkan) and xdotool, including Korean text. Not there yet: input methods (Korean, Japanese, Chinese - use the Qt version), dragging files into the window, VST3, MIDI input, native Wayland.
- **More Linux packages**: `.deb` and portable `.tar.gz` for the Vulkan version too, and AppImages for both versions (`packaging/linux/make-appimage.sh`, `fetch-tools.sh`; the Qt AppImage carries Qt and the platform plug-ins).
- **macOS packaging and CI**: `packaging/macos/` (Qt `.app` with `macdeployqt` as `.zip` + `.dmg`; Apple `.app` universal as `.zip` + `.dmg`) and `.github/workflows/build-unix.yml` (Linux packages, macOS Qt, macOS Apple). The macOS parts have never run.
- **Buffer size 64** (about 1.5 ms) in Preferences. The engine renders a busy project at 15 to 20 times real time with 64-frame blocks (`tests/bench.cpp 64`); how low the delay can go is decided by the sound system and the driver.
- `core::DenormalGuard` (`src/core/Denormals.h`): the engine flushes denormal numbers to zero while it renders (x86 and ARM64), the way audio programs usually do. A benchmark of effect tails (`bench tail`) showed no difference on the test machine, so this is a precaution, not a measured gain.
- Documentation: `docs/dev/cross-platform.md`, `docs/dev/apple.md`, Linux and macOS in `docs/user/installation.md` and `troubleshooting.md`.

### Added (the 25 functions: step 3 of 3, the two big ones; wip9)
- **Quick Swipe Comping** (Logic Pro): `Session::swipeComp` and `flattenComp` in `src/core/Features13.cpp`. Overlapping audio regions on a track are the takes; a swipe cuts them at the locators, lets the chosen take play and mutes the others there (5 ms fades at the edges). Commands: Comp: Swipe Take at Locators, Comp: Use Take for Whole Region, Comp: Flatten Track.
- **Elastic Quantize** (Pro Tools): `Session::elasticQuantize` finds the transients, then stretches each part between two hits (`dsp::flex`, ratio kept between 0.25 and 4, no part shorter than 10 ms) so that the hits land on the grid. Dialog: grid, sensitivity, strength. The region keeps position and length; the result is a new recording inside the region (the link to the file is gone, undo restores it).
- `testV013Big` (`tests/core_tests.cpp`): six hits that are 10 to 30 ms off the grid are found within 8 ms of the grid after Elastic Quantize; one undo step; strength 0 changes nothing. Comping: take cut in three, one playing and one muted piece between the locators, flatten leaves one region.
- All 25 functions of the list are done now. Still to do: the unified version strings (0.13), real-hardware checks.

### Added (the 25 functions: step 2 of 3, timeline and MIDI functions; wip8)
- **Twelve functions** (`src/core/Features13.cpp`, `MidiOps.cpp`; commands in `StudioCommands.cpp`, dialogs in `StudioDialogs.cpp`): Insert Silence and Delete Time (Ableton Live), Fit Region to Locators (Logic Pro), Flam and Chop Notes (FL Studio), Separate Region at Locators, Repeat Region..., Auto Crossfade and Trim Region to Locators (Pro Tools), Transpose Track, Dissolve Region by Pitch and Move Region to Playhead (Cubase). Described in `docs/user/editing.md`.
- `Session::splitPieces`: the cutting of a region is now a pure function (no lock, no undo step), so a function that cuts on several tracks is still one undo step. `splitRegion` uses it.
- `testV013Features` (`tests/core_tests.cpp`): checks the results, e.g. the notes of a cut region, the marker positions after Insert Silence and Delete Time, the stretched length after Fit Region to Locators (2 s for 4 beats at 120 BPM), the fades of Auto Crossfade, undo steps (one each) and refusals.
- Still to do: Quick Swipe Comping (Logic Pro) and Elastic Quantize (Pro Tools).

### Added (the 25 functions: step 1 of 3, the thirteen effects; wip7)
- **Thirteen new effects** (`src/dsp/EffectsExtra.cpp`), taken from five DAWs: Utility, Auto Pan, Beat Repeat (Ableton Live); Phaser, Flanger, Tremolo, Ring Shifter (Logic Pro); Maximizer (Soundgoodizer), Gater (Gross Beat), Ping-Pong Delay (FL Studio); Gate (Pro Tools Dyn3 Expander/Gate); De-esser, Stereo Enhancer (Cubase). They appear in the browser and in the insert menu (`insertEffectIds()`), and are described in `docs/user/mixing-and-effects.md`.
- **Tempo for effects**: `dsp::Effect::setTempo(bpm)`; `Session::renderBlock` tells every insert and aux effect the tempo at the start of the block, so Sync, Gater and Beat Repeat follow tempo changes.
- `tests/dsp_effects_extra_tests.cpp` checks each effect against what it should do (not only that it runs): +6 dB doubles the level, the phaser's notch sits at the centre frequency, a flanger impulse gives one echo at the delay time, the ring shifter's 1000 Hz tone becomes 900 + 1100 Hz, the gater's steps open and close at the right moments for 120 and 60 bpm, the ping-pong echoes alternate sides and halve, the gate closes by its range, the de-esser leaves 300 Hz alone, the beat repeat repeats exactly the slice before the interval, and so on.
- Still to do from the list in HANDOVER.md: twelve timeline and MIDI functions (Insert Silence, Delete Time, Fit Region to Locators, Flam, Chop Notes, Separate Region at Locators, Repeat Region..., Auto Crossfade, Trim Region to Locators, Transpose Track, Dissolve Region by Pitch, Move Region to Playhead) and the two big ones (Quick Swipe Comping, Elastic Quantize).

### Changed (speed, wip6)
- **Project files are written with the shortest exact number text** (`std::to_chars` in `Json.cpp`): saving a project with 200 000 notes takes 293 ms instead of 553 ms, loading 121 ms instead of 149 ms, and the file is 21.3 MB instead of 23.2 MB (`bench project`). 3 million doubles were written and read back and every one is bit for bit the same (`core_tests.cpp`, `testJsonNumbers`, checks 200 000 of them each run). Old files read as before.
- **Measured and left alone**: building a frame of the Vulkan interface for a 15-track project takes 0.86 ms of CPU (53 000 vertices; a 60 fps frame is 16.7 ms), idle or playing (`tests/bench_ui.cpp`); `snapshot()` of 200 000 notes takes 1 ms, an edit with its undo step 1 ms.
- **Tried and dropped**: rewriting the reverb to run each comb filter over a whole block gave the same output but was *slower* (9.5 instead of 7.0 microseconds per block): one filter at a time is a single dependency chain, while the original interleaved 16 independent chains. The engine's remaining cost in the stress project is the synths (96 voices at once); the other effects take 4 to 7 microseconds per 256-frame block each.

### Fixed (Linux, Vulkan version: "the window appears for 0.1 s and disappears", reported on Arch Linux, KDE Plasma 6.8)
- The cause could not be reproduced here (no real GPU, no Wayland, no Arch), so the program now explains itself instead of quitting silently: a **dialog** for every start-up failure (`showError`: zenity, kdialog or xmessage), the log `vulkan-startup.log` with one line per Vulkan step (loader, instance, graphics cards and whether their queues can present to the window, surface, swap chain) and the fonts, a **crash report** (`vulkan-crash.log` with a backtrace, shown once at the next start), `--diagnose`, `--version`, `--help`, `MINIDAW_LOG=1`. The Linux CI job now starts the program under Xvfb with lavapipe and checks for "start-up complete".

### Fixed (CI)
- **`tests/run.sh` on Ubuntu failed with `alsa/asoundlib.h: No such file`**: `AudioAlsa.cpp` needed the ALSA headers only for type names although libasound is loaded at run time. It now declares the few types it uses itself, so building needs neither libasound nor `libasound2-dev` (checked by hiding `/usr/include/alsa`).
- **`ctest` on Linux: `platform_tests` failed (plug-in list, Tremolo)**: the test scanned `/tmp/mdplugins`, which only `tests/run.sh` fills. CMake now builds the two example plug-ins (`md_tremolo`, `md_bitcrusher`) into `<build>/mdplugins` and passes that folder through `MINIDAW_TEST_PLUGINS`; the test reads it (default `/tmp/mdplugins`, so `run.sh` is unchanged).
- **macOS jobs: "The configuration 'macos-14-arm64-us-default' is not supported"**: `build-unix.yml` uses `runs-on: macos-latest` instead of the retired `macos-14` label.

- **`tests/run.sh` on Ubuntu: `xcb/xcb.h: No such file`**: `VkRenderer.cpp` included the xcb header itself, which the test job (it checks the file against a mock Vulkan header) does not have. The real Vulkan header includes it for `VK_USE_PLATFORM_XCB_KHR`; the mock declares the two xcb types it needs. Checked with `/usr/include/xcb` hidden.
- **Linux packages: `stage.sh: Permission denied`**: the scripts lost their executable bit; the package scripts now call each other through `bash`.
- **macOS, `platform_tests`**: the tests assumed that only the silent sound device exists. They now accept the system's devices when the machine has a sound system (one default device), and the tests that need a silent stream ask for `"null"` explicitly.
- **macOS, `vulkan_tests` (line 878, only with libc++)**: the test looped over `s.snapshot()[2].regions`, a member of a temporary that is destroyed before the loop runs (undefined behaviour: it worked by luck with libstdc++). Reproduced with clang + libc++ and fixed by copying the regions first.
- **A 64-frame buffer was raised to 128**: `Audio.cpp` clamped the buffer to at least 128 frames, so the 64 entry in Preferences did nothing. The minimum is 64 now.
- **Apple version, `swift build`**: the likely compile errors were removed without being able to compile (overlapping access in `&buf, buf.count`, `CGFloat` against `Float`, a `[weak engine]` capture of a property, the header symlink replaced by the real file in `src/apple/include/`). `make-apple-app.sh` now prints the compiler's `error:` lines when `swift build` fails.

### Changed (speed)
- **Synth** renders about 1.6 times faster: a polynomial sine instead of `std::sin` on doubles (error below -108 dB), the waveform switch moved out of the per-sample loop (templates), no library `fmod` in the square wave, the sub oscillator is skipped when it is off. The output differs from before by less than -124 dB.
- **Playback of MIDI regions** no longer converts every note from beats to frames in every block: regions and notes that cannot start or end in the block are skipped first. The output is bit-identical (same checksum in `bench.cpp`).
- The Qt version's default version string is 0.13.

## [0.12] - 2026-11-07

### Added
- **The Vulkan version (`MiniDAWVulkan.exe`)**: a new user interface written from scratch and drawn by the GPU (`src/vulkan/`). Layers:
  `DrawList` (one vertex format, anti-aliased shapes by signed distance fields), `Fonts` (glyph atlas; GDI glyphs on Windows, built-in font in tests),
  `Gui` (immediate-mode toolkit: buttons, sliders, knobs, faders, text fields, dropdowns, menus, tooltips), `Studio` (the DAW screens) and `VkRenderer`
  (Vulkan backend, `vulkan-1.dll` loaded at run time). `SoftRaster` runs a draw list through the arithmetic of the fragment shader on the CPU, so the whole UI is tested
  and screenshotted without a GPU. Per-monitor DPI aware, `Interface scale` preference.
- **Command registry and palette**: one table of ~165 commands feeds the menus, shortcuts, the `Ctrl+K` command palette and the `F1` shortcut sheet.
- **Ten functions borrowed from other DAWs** (engine in `src/core`, tested in `core_tests.cpp`): Logic Pro *Adapt Project Tempo to Region* and *Groove Template*;
  Ableton Live *Capture MIDI* and *Fold / Scale Highlight* (+ Transform tools Stretch, Strum, Double Pattern); FL Studio *Chord Stamp* and *Riff Machine*;
  Cubase *Logical Editor* and *MixConsole Snapshots* (saved in the project file); Pro Tools *Tab to Transient* and *Beat Detective*.
- **Piano roll in the style of Logic Pro and Ableton Live**: real piano keys, velocity colours, note names, region bar, Auto grid, Quantize button, Functions menu,
  chord name display, paintable velocity lane, ghost notes, zoom sliders, info line, `B` / `Q` / arrow / `Ctrl+D` keys.
- **Vulkan UI, best of five DAWs**: overview strip with Start/End/Length counter (Pro Tools, Ableton), track number chips (Cubase, Pro Tools), track height presets (Pro Tools),
  browser tabs All / Loops / Inst / FX / Project (FL Studio) where *Project* is the clip list (Pro Tools), mixer strips tinted with the track colour (FL Studio) with a coloured
  name plate, numeric dB field, peak hold and dB scale (Logic, Ableton, Pro Tools), mixer filter and narrow strips (Logic, Cubase), track count and fps in the status bar.
- Other UI ideas: tool box (`1`-`5`), snap + grid menu with Auto, workspaces (`F5` / `F6` / `F7`), maximize panel, Ripple Delete (Pro Tools Shuffle), `Alt`+drag duplicate, hover info line.
- **Icon style** (Vulkan version): File > Preferences > Icon style chooses Material Symbols Outlined (default), Rounded, Sharp or the Classic icons, applied at once. The Material Symbols icons that MiniDAW uses are built into the program (a 20 KB subset, `IconFontData.cpp`, made by `tools/subset-material-symbols.py`); complete font files in a `fonts` folder replace them. Also used for the marks of the controls (drop-down arrow, check mark, sub-menu arrow, section fold marks, close buttons). Drawn by a built-in TrueType reader (`TrueType.*`, no new dependency); a missing icon falls back to the classic drawing. Apache-2.0 notice: `THIRD-PARTY.md`, `licenses/`.
- **Tutorial**: 3 new pages (mixer groups, bringing files in, exporting for other DAWs), 18 pages in all; translated into ko/ja/zh_CN/es (ja/zh_CN/es need a native review). Duplicate keys removed from the translation tables.
- **MIDI import options** (`MidiImportOptions`): File > Import MIDI File... asks for the tempo / time signature policy (adopt if empty, use the file's, keep the project's) and whether a file track that uses several MIDI channels is split into one track per channel. Both UIs; drops and the command line keep the old behaviour.
- **Dry stems**: new option "Stems: keep reverb and echo sends" in both Bounce dialogs (`ExportOptions::stemSends`); off = the aux returns (Rev, Echo) stay out of the stems, the insert effects of the tracks stay in.
- **Stems without the master chain**: new option "Stems: keep master volume and limiter" in both Bounce dialogs (`ExportOptions::masterEffects`); off = stems carry only the track effects. The master volume and limiter are restored after the export.
- **Logic Pro projects (.logicx)** (`core/LogicImport`, `LogicArrangement`, `LogicProjectData`, `Bplist`): File > Import Logic Pro Project Folder..., drag and drop and the command line accept a `.logicx` folder. Reads the tempo map, time signatures, markers, audio regions (file, position, trim, length) and MIDI regions with notes from ProjectData; track names from the arrange list (logicxkit findings, see `THIRD-PARTY.md`). Byte layouts from LogicProFormatWriter (MIT); checked against its decoder on 89 fixtures and on a real Logic Pro X 10.5 project (see `docs/dev/logicx.md`). The Session got `importAudioPlacements` (one decode per file, many regions). MIDI regions get their exact length from the region record. Native UI: File > Import Logic Pro Project Folder...
- **Trim audio regions at the playhead**: `Session::trimRegionStart/End` (audio only, not for stretched or transposed regions; the audio keeps its place, the region only gets shorter; the fade in / out are cut to what is left; one undo step each). Region > Trim Start to Playhead / Trim End to Playhead, and two buttons in the audio editor (a click in the waveform sets the playhead). The ruler no longer shows "-0 s".
- **Fix: dragging a region gain / fade slider in the inspector made one undo step per frame** (about sixty a second, which pushed the older history out of the 60 steps). `Session::checkpointCoalesced(tag)`: a change with the same tag within 0.6 s joins the previous undo step; used by `setRegionAudio`. One drag is one step; a pause, another kind of change, undo or redo ends it.
- **Audio editor** (Editor tab with an audio region selected; E): the whole region as a waveform with a time ruler, the audio as it is (dim) and as it is heard with gain and fades (bright), the fade-in and fade-out curves with a round handle each (drag to change, whole milliseconds; double-click removes the fade), the playhead, a click in the waveform moves the playhead, Normalize and Reverse buttons. A drag is one undo step. Zoom 1x-64x with the +/- buttons or Ctrl + wheel (around the mouse), the wheel scrolls when zoomed; a handle moves the fade by what the mouse moves, so at 4x a pixel is a quarter of the time. Until now the Editor tab was empty for audio regions.
- **Preferences reads the audio / MIDI device lists from a cache** that the host fills in a worker thread (`Host::refreshDevices`, `Host::devicesReady`; `DeviceCache` in `VkMain.cpp`): enumerating devices can block for seconds on some drivers (Bluetooth, virtual cables) and froze the window. The lists are read at the start and again each time Preferences is opened; if they are not there yet, a message asks to try again in a moment instead of waiting.
- **IME typing (Korean / Japanese / Chinese) in the Vulkan UI**: the text being composed is drawn inside the text field at the caret, underlined in the accent colour, and joins the text when the IME commits it (`Gui::setPreedit`, `Gui::imeCaret`; `WM_IME_STARTCOMPOSITION / COMPOSITION / ENDCOMPOSITION` in `VkMain.cpp`). The IME windows (composition, candidates) are put at the caret. While no text field has the focus the window's input context is taken away (`syncIme`), so with a Korean keyboard in Hangul mode the shortcuts (Space, R, M, S ...) keep working. The last syllable that arrives together with Enter is no longer lost. Links `imm32.lib`. The Win32 part could not be compiled or tried on Linux: only the field drawing and the commit order are tested (`vulkan_tests.cpp`).
- **Tutorial page "Preferences and handy extras"** (19 pages in all): Preferences, the MIDI channel of a track, remembered layout and the palette. "Try it" opens Preferences. Translated into ko/ja/zh_CN/es (ja/zh_CN/es need a native review).
- **Fix: Preferences / Tutorial froze the window for up to 20 s ("Not responding")**: every new glyph is rasterized through GDI (Windows font linking is slow for Korean / Japanese), and a dialog or a tutorial page brings hundreds of new glyphs in one frame. `Fonts::setFrameBudgetMs()` / `beginFrame()` / `takePending()`: the Vulkan UI now spends at most 8 ms per frame on new glyphs; the rest is drawn empty (not cached) and the next frame is drawn at once, so the window answers all the time and the text fills in over a few frames. The budget is off by default (tests, other UIs).
- **Project file version 4, newer files are reported**: `kProjectVersion` is 4 (mixer groups, mix snapshots, MIDI channels were added in v0.12; older programs ignore these fields). `Session::loadedFileVersion()` / `loadedFromNewerVersion()`: a project saved by a newer MiniDAW still opens, and both UIs say that some settings may be missing instead of "Opened ...".
- **Tests**: glyph atlas overflow (cleared once, flag consumed, no overlap, huge glyph skipped), file version.
- **MIDI channel per track** (`Track::midiChannel`, `Session::setTrackMidiChannel`): the Inspector of an instrument track has a *MIDI Ch* drop-down (Auto, 1-16) and the palette has `MIDI Channel: ...` commands. Export MIDI uses the chosen channel; *Auto* numbers the instrument tracks 1, 2, 3 ... skipping channel 10 and the chosen channels. Saved in the project (`midiChannel`), undoable, kept by *Duplicate Track*, and set from the file when a MIDI file with one channel per track is imported. Native UI: Track > MIDI Channel... (instrument tracks).
- **Gapless MP3** (`core/Mp3Gapless`): exported MP3 files get an Info frame (Xing / LAME header) with encoder delay and padding, so they decode to exactly the project length (checked with ffmpeg: 2.000 s in, 2.000 s out). Imported MP3 files with such a header have the decoder delay removed (skipped when the decoder already did it).
- Installers (Native and Vulkan): task *Add MiniDAW to the "Open with" list* for mp3, wav, aiff, flac, m4a, ogg and mid files (does not take over the default program).
- **Portable mode** (`core/AppPaths`): a file `MiniDAW.portable` next to the program keeps settings, autosaves and plug-ins in a `data` folder. Portable zips for Native, Vulkan and Qt.
- Native UI: features that only the Qt version had - **Aux A / Aux B effect editing**, *Play Test Tone*, *Choose Loops Folder...* / *Add VST3 Folder...* (folder picker), **Recover Autosaved Project**, **Open Recent > Clear Menu**,
  *Browser: Preview on Click*, an **unsaved-changes prompt** for New / Open / Recover, a message when the MIDI input cannot be opened.
- `build.sh all` builds all three programs; `shaders`, `vulkan`, `vulkan-release`, `native-deploy` (installer payload + portable folder) targets; a `vulkan` CI job.
- Vulkan interface: **multi-region selection** (Shift / Ctrl+click, rubber band, Ctrl+A), moving regions **between tracks** (dragging over another track moves them there when they fit), group move, group delete and Alt+drag duplicate, each as one undo step. Cut / Copy / Paste (spacing and track layout kept), Mute and Ripple Delete also work on the whole selection.
- Vulkan interface: **tempo lane** in the Automation tab (Parameter > Tempo (BPM)): add, drag, ramp (double-click a point) and delete tempo changes; each edit can be undone.
- Vulkan interface: **Drummer tab** (`Ctrl+7`, or double-click a Drummer region): style, complexity, loudness, swing, fills, bars, seed ("Roll New Variation") and a preview of the generated pattern, one row per drum. Slider drags are one undo step.
- Vulkan interface: **Help > Tutorial...** - a 15-page built-in tutorial (`src/vulkan/StudioTutorial.cpp`), translated into Korean, Japanese, Simplified Chinese and Spanish.
- **Exchange with other DAWs**: Bounce / Export Audio now writes **WAV 16 / 24 / 32-bit float, AIFF 16 / 24-bit and MP3** at 44.1 / 48 / 88.2 / 96 kHz (MP3: 44.1 / 48), with **ID3 tags** and the choice of bit rate (`ExportOptions`, `core/ExportFormats`, `core/Id3`). MP3 is encoded by Windows (Media Foundation, `platform/Mp3Encode.cpp`; `Session::Hooks::encodeMp3`). **Stems**: one file for every track, all the same length (`Session::exportStems`). Export at other sample rates uses a new high quality windowed-sinc converter (`core::resampleStereo`), which now also converts imported 48 / 96 kHz files.
- **File types**: File > Open, drag and drop and "open with" accept projects, audio files (wav, aiff, mp3, m4a, aac, flac, wma, ogg, opus ...) and MIDI files (`core/FileTypes`, `openAny`); AIFF is read by the core without a codec (`core::readAiffFile`).
- **MIDI**: export and import now carry the whole tempo map, time signature changes and markers (conductor track named "Temp"), like Logic Pro and the other DAWs.
- Vulkan version: `vulkan-settings.ini` is created at the first start and written again when the program closes (with the layout); before, it only appeared after a setting had changed. The Preferences window and the About window now show the real path of the file.
- Vulkan version: an **installer** (`installer/MiniDAW-Vulkan.iss`, `build.sh vulkan-installer`; `vulkan-release` now builds it) next to the portable zip, with its own AppId and folder so it installs beside the Native version. The portable copy is now made from the install folder like in the Native version, so the installer never contains the `MiniDAW.portable` marker.
- Build: VST3 hosting now links with the current Steinberg SDK. `build.sh` adds the SDK files that moved (`threadchecker_win32.cpp`, `commonstringconvert.cpp`, the file defining `IPlugFrame::iid`) by searching for them, and `Vst3Native.cpp` defines `IPlugFrame::iid` itself when no SDK file does. Before, the link failed (LNK2019) and the build silently continued without VST3.
- Vulkan interface: the window draws itself while its edge is dragged (WM_SIZE / WM_PAINT render immediately), so the newly exposed area follows the mouse instead of staying black until the button is released.
- **Mixer groups** (Vulkan interface): eight groups (A to H); grouped tracks share fader ratio, pan and send offsets, mute and solo. Alt bypasses. Saved in the project file (`Track::group`, `Session::setTrackGroup`).
- Vulkan interface comfort: the layout (panels, sizes, bottom tab, track height, zoom, Snap, Follow) is remembered between sessions (`Host::storeSettings`, `Studio::layoutSettings`); floating toast notifications; middle-mouse drag pans the view; edge scrolling while dragging regions or a rubber band.
- Performance (Vulkan interface): while the song plays, only the meters are refreshed instead of copying the whole project every frame; the full copy is made when the project changes (`Session::revision()`, `Session::trackPeaks()`) or while recording.
- Windows build fixes found by CI: `small` macro of `<windows.h>` (Theme.h), `std::min` with `LONG` / `int` in VkMain.cpp, `NOMINMAX` redefinition warnings.
- CI: the GLSL compiler for the Vulkan job is installed from the LunarG Vulkan SDK (Chocolatey), with a build from the glslang source as the fallback.
- Translations of the Vulkan interface (166 new texts) in Korean, Japanese, Simplified Chinese and Spanish; messages with numbers now use `%1` patterns (`Studio::fmt`).
- English documentation: all of `docs/` (`user/`, `dev/`, `project/`), the root `README.md` and `ARCHITECTURE.md`. `docs/dev/` and `docs/project/` were rewritten to describe the three executables, `src/vulkan`, portable mode and the new build targets; `docs/project/ui-design.md` now compares five DAWs.

### Changed
- **Executable names**: Native is now `MiniDAW.exe` (was `MiniDAWNative.exe` in the build folder), Qt is `MiniDAWQt.exe` (was `MiniDAW.exe`), Vulkan is `MiniDAWVulkan.exe`.
- Versions bumped to 0.12 in all version strings.

### Not done yet
- Windows-only code (`VkMain.cpp`, `VkRenderer.cpp`, the Win32 changes) and the shaders were not compiled on Windows / a GPU in this session.

## [0.11] - 2026-11-04

### Changed
- **The native (Qt-free) version is now the product.** `build.sh native-release` builds it, creates the portable zip
  (`MiniDAW-windows-x64-portable.zip`) and the Inno Setup installer (`installer/MiniDAW.iss`, which upgrades an old
  Qt installation and removes its leftover files). The Qt version is only built as `MiniDAW-Qt-windows-x64-portable.zip`
  (`build.sh qt`; its installer script is `installer/MiniDAW-Qt.iss`). The CI workflow has the jobs `tests` (Linux),
  `native` (installer, portable zip, release) and `qt`.
- **UI redesign** after comparing Logic Pro and Ableton Live (see `docs/project/ui-design.md`): the loop browser is now a
  searchable **Browser** on the right with loops, instruments and effects; items can be **dragged onto tracks** (loops and
  instruments also onto an empty part of the arrangement). *Smart Controls* became **Devices**: a chain of cards with
  rotary **knobs**, bypass / remove / editor buttons, pages for many parameters and an "Add an effect" card.
  Three **track heights** (View menu), a **hover help line** in the status bar, `I` opens the Inspector tab.
- Command line: `MiniDAW.exe project.mdaw` opens a project (file association).

### Added
- **MiniDAW plug-ins without Qt** (`platform/PluginHost`, tested on Linux) and **VST3 hosting without Qt**
  (`native/Vst3Native`, built when `VST3_SDK_DIR` is set; falls back to a build without VST3 if it fails): instruments and
  effects, their own editor windows (`E` button), plug-in state in the project file, plug-in scan in the background,
  Preferences: VST3 folders and *Rescan plug-ins*.
- Piano roll **multi-selection**: Shift-click, Shift-drag rubber band, `Ctrl+A`; move, resize, change velocity and delete the
  selection together; `Ctrl+C` / `Ctrl+X` / `Ctrl+V` / `Ctrl+D` for notes.
- About 150 new texts in the Korean, Japanese, Chinese and Spanish translations; messages with names use `%1` patterns.
- **Documentation** in `docs/` (`user/`, `dev/`, `project/`).

### Not done yet
- The native version is not DPI aware (Windows scales it, slightly blurry on high-resolution screens).
- No clip launcher (session view), no score view. See `docs/project/roadmap.md`.
- `src/native/*` (Win32 shell, VST3 host) is only verified by the Windows CI build.

## [0.10_1] - 2026-11-03

### Fixed
- Native build (MSVC): `Win32App.cpp` included `windows.h` without `NOMINMAX`, so the `min` / `max` macros broke the
  members called `min` and `max` in `dsp/Param.h` (C4003, C2059) and everything after it. `NOMINMAX` and
  `WIN32_LEAN_AND_MEAN` are now defined before the include (and passed on the compiler command line of the native
  target). Also silenced the `fopen` / `sscanf` deprecation warnings and a double-to-int conversion warning.

## [0.10] - 2026-11-03

### Added (native version, `MiniDAWNative.exe`)
- **Dialogs** (`ui/Dialog`): a modal panel with number, slider, check box, choice, text and button fields. Used by
  Transpose, Crescendo, Repeat, Quantize (grid, strength, swing, lengths), Scale Quantize, Humanize, Arpeggiate,
  Chord Trigger, Fixed Note Length, Scale Velocity, Strip Silence, Detect Tempo, Convert Pattern to MIDI, Tempo,
  Time Signature, Bounce (range, format, dither, normalize, tail), Rename and Preferences.
- **Bottom panel with tabs**: Mixer, **Inspector** (track colour, volume, pan, sends, instrument presets, insert
  effects with bypass / remove, region name / mute / gain / fades / reverse / normalize / follow tempo / transpose),
  **Smart Controls** (every parameter of the instrument and of each insert), **Piano Roll** (add, move, resize,
  delete notes, velocity lane, keyboard with audition, zoom and scroll), **Step Sequencer**, **Drummer** editor
  (style, complexity, loudness, swing, fills, new variation, bars), **Automation** (volume, pan, sends and the
  project tempo lane) and the **Loop Browser** (folder scan, tempo from the file name, preview, add at the playhead).
- Markers on the ruler (add, jump, drag, rename, delete), cycle range by Shift-dragging the ruler, tap tempo,
  musical typing, recent projects, Cut / Mute region, Duplicate / Move / Rename track, Bounce in Place.
- **Preferences**: output / input device, buffer size, recording latency compensation, MIDI keyboard, language,
  autosave interval and loops folder, stored in `%LOCALAPPDATA%\MiniDAW\native-settings.ini`. Autosave and crash
  recovery use the same files as the Qt version.
- **Translations**: every drawn text is looked up in the `translations/*.tsv` files (`ui::Canvas::setTranslations`),
  so the whole UI follows the language setting without touching the drawing code. About 140 new texts were added
  to the Korean, Japanese, Chinese and Spanish files.
- `Session::renameRegion`; the CI workflow builds the native version in its own job.

### Not done yet
- VST3 and plug-in SDK (`.mdplugin`) hosting and their windows are only in the Qt version; the native version has
  the built-in instruments and effects.
- Multi-selection, rubber-band selection and copy / paste of notes in the piano roll; per-step velocity in the step
  sequencer; Score and Musical Typing keyboard display; drag and drop of loops onto a lane.
- Qt is still built, because of the plug-in hosting above.

## [0.9] - 2026-11-02

### Added
- **Qt-free user interface (experimental, `MiniDAWNative.exe`)**: `src/ui` is a software-rendered UI toolkit (pixel
  canvas, anti-aliased shapes and text) with its own look: control bar with transport and LCD, toolbar menus
  (File, Edit, Functions, View), arrangement with ruler / track headers / regions with waveforms and note
  previews, drag to move and resize regions, snap, zoom, a mixer with insert slots, pan knobs, dB faders and
  level meters, context menus and keyboard shortcuts. `src/native/Win32App.cpp` is the whole Windows shell
  (window, GDI text, file dialogs, drag and drop of audio files, WASAPI output, microphone recording). The UI
  is tested headless (`tests/ui_tests.cpp` renders screenshots and replays mouse and keyboard input).
  Build it with `bash build.sh native`; `bash build.sh all` builds it next to the Qt version.
- Eight more **Logic Pro style editing features** (also in the native *Functions* menu): **Fix Overlaps**,
  **Remove Duplicate Notes**, **Fixed Note Length**, **Retrograde**, **Invert Pitches**, **Scale Velocity**,
  **Strip Silence** (cuts quiet parts out of an audio region) and **Measure Loudness** (integrated LUFS,
  ITU-R BS.1770 / EBU R128). They live in the Qt-free core (`MidiOps`, `dsp/AudioAnalysis`) and are covered by tests.
- `tools/gen_font.py` generates the built-in anti-aliased font tables (`src/ui/FontData.cpp`, Liberation Sans,
  SIL Open Font License 1.1).

### Not done yet
- The Qt version is still the complete editor and is still built: piano roll, drum step editor, inspector,
  preferences, plug-in windows, automation lanes, markers, tempo editing and the loop browser exist only
  there. The native UI does not have them yet, and its texts are English only. Qt will be removed once the
  native UI reaches parity.
- The new v0.9 editing features have no dialogs in the Qt version.

## [0.8_1] - 2026-11-01

### Fixed
- Windows build: `MainWindow.cpp` used `selectedMidiRegion` before its definition (C3861); `platform/Audio.cpp`
  was missing `#include <algorithm>` (C2039 for `std::clamp`). Added the same missing standard includes to a few
  other source files.

## [0.8] - 2026-11-01

### Changed
- **Platform layer without Qt** (`src/platform/`): audio output and input use WASAPI shared mode directly
  (event driven, converted to 44.1 kHz stereo), MIDI keyboards use winmm, and MP3 / AAC / M4A / FLAC / WMA
  are decoded with Media Foundation (WAV is read by the core). The Qt Multimedia module is no longer needed.
  A silent "null" audio device makes the whole audio path testable without hardware.
- Translation files are parsed by the Qt-free `core::I18n`; `Translator` is only a thin shell around it.
- `Engine` no longer uses `QAudioSink`, `QAudioSource`, `QAudioDecoder` or `QThread`: it owns the platform
  streams, a decode worker thread and a 3 second device poll.
- Saved audio device ids changed from the Qt format to WASAPI endpoint ids. An old device choice in the
  preferences is ignored and the system default device is used (no error). OGG still does not open with
  Media Foundation's default codecs (same as before).

### Added
- Seven **Logic Pro style editing features**: **Legato**, **Transpose…**, **Crescendo / Decrescendo…**
  (Edit > MIDI Transform), **Repeat Region…** (`Ctrl+R`), **Join Regions** (`Ctrl+J`), **Detect Tempo…**
  for audio regions (a Smart Tempo like analysis: follow the project tempo or set the project tempo) and
  **Convert Pattern to MIDI Region** for drum machine tracks (Track menu).
- Tests for the platform layer (`tests/platform_tests.cpp`), the new MIDI operations and the tempo detector.

### Fixed
- Tempo detection no longer reports half the tempo of fast clicks (160 BPM was found as 80 BPM) and no longer
  confuses a pattern with a hi-hat on every 8th note for a tempo three grid steps long (a 100 BPM drum loop
  was found as 133 BPM). Very busy material with several competing pulses can still be wrong; the dialog lets
  you decide whether to use the result.

## [0.7] - 2026-10-31

### Changed
- **Qt-free core.** The engine was split into a platform-independent `core::Session` (`src/core/`: project
  model, tracks and regions, undo, tempo, transport, recording, offline rendering, bounce, project files,
  autosave, import / export) and a thin Qt layer. `Engine` keeps the same public API for the user interface
  and now only provides audio devices, file decoding (`QAudioDecoder`), plug-in hosts and Qt signals.
- Project files are read and written with MiniDAW's own JSON implementation (`core::Json`); files are
  handled with `std::filesystem` and UTF-8 paths (`core::Files`); WAV files are read and written without Qt
  (`core::AudioIO`). The file format is unchanged (still version 3).
- The model types (`Track`, `Region`, `Note`, `Marker`, ...) use `std::string` and `core::Color` instead of
  `QString` and `QColor`; `QtBridge.h` converts for the user interface.
- Offline rendering, bounce and export now run on the core without a sound device. Export streams to disk.

### Added
- **Bounce in Place** (`Ctrl+Alt+B`, Track menu and track-header menu).
- **Quantize Region…** with strength and swing (`Ctrl+Shift+Q`).
- **Arpeggiate Region…** (`Ctrl+Shift+A`): six patterns, rate, octave range and gate.
- **Scale Quantize…**, **Humanize…** and **Chord Trigger…** (Edit > MIDI Transform).
- `tests/core_tests.cpp`: JSON, text formatting, WAV files, save / load round trip, undo, clipboard, track
  duplication, autosave and recovery, export formats, cycle export, normalization, bounce in place (the bounced
  track renders like the original), pan automation and every MIDI operation. `tests/run.sh` builds and runs
  everything with g++ or clang++; a new GitHub Actions workflow (`tests.yml`) runs it on Linux.

## [0.6] - 2026-10-30

### Added
- **Pan, Send A and Send B automation** in addition to volume (*Edit > Automation Parameter*); pan automation
  uses the pan law per sample. Saved in the project file.
- **Autosave and crash recovery**: autosaves to the local app-data folder while the project has unsaved
  changes (interval in *Preferences > General*, default 3 minutes). A leftover lock file after a crash makes
  MiniDAW offer the last autosave. New recordings are written once and reused by later autosaves.
- **Markers** (`M`, `Alt+Left`, `Alt+Right`): strip above the ruler, add / rename / delete / drag, saved in the
  project and covered by undo.
- **Move Track Up / Down** and **Track Color** in the track header menu.
- **Mute Region** (`Ctrl+M` and region menu), dimmed on the timeline and saved in the project.
- **Chorus** and **Filter** insert effects.
- **Open Recent** (8 projects) and **Tap Tempo** (`Shift+T`).
- **MiniDAW plug-in SDK**: `plugin-sdk/mdplugin.h` (plain C API, version 1), `dsp::NativeEffect` host wrapper,
  loader for the `plugins` folders and two example plug-ins (Tremolo, Bitcrusher) that are built and shipped
  by `build.sh deploy`. Unit tests load the examples with `dlopen`.

### Changed
- The ruler is 12 px taller to make room for the marker strip.
- Project files are still version 3; v0.6 files open in v0.5 except for the new automation lanes, markers
  and muted regions, which older versions ignore.

## [0.5_1] - 2026-10-29

### Fixed
- Build failure in `MainWindow.cpp` (missing `QPushButton` include used by the new Bounce dialog).

## [0.5] - 2026-10-29

### Added
- **Cut / Copy / Paste** for regions (`Ctrl+X`, `Ctrl+C`, `Ctrl+V`) and a region context menu. Audio regions
  paste on Audio tracks, MIDI regions on Software Instrument and Drummer tracks; regions that follow the
  tempo are re-stretched for the tempo at the paste position.
- **Duplicate Track** (`Ctrl+Shift+D` and the track-header menu) with independent copies of the instrument
  and insert effects (including VST3 plug-in state).
- **Audio input device** selection and **recording latency compensation** (-500 .. +500 ms) in Preferences.
- **Audio region editing** in the Inspector: gain (-60 .. +24 dB), fade in / fade out, Reverse and Normalize.
  Fades are drawn on the region, split regions keep the fades on their outer edges, and everything is saved
  in the project.
- **Bounce dialog** with whole-project or cycle-range export, 16-bit / 24-bit PCM and 32-bit float WAV,
  TPDF dither, normalization to a chosen peak level and an optional 2 s reverb / echo tail.
- Qt-free `dsp/AudioOps` module (fades, gain, reverse, recording offset, WAV encoding) with unit tests.

### Changed
- Project files are written as version 3 (older versions of MiniDAW ignore the new region fields).
- Translations (Korean, Japanese, Simplified Chinese, Spanish) cover the new texts.

## [0.4_1] - 2026-10-29

### Fixed
- Build failure in `Preferences.cpp` (missing `QComboBox`, `QAudioDevice` and `<algorithm>` includes)
  that broke the GitHub Actions Windows build.

## [0.4] - 2026-10-28

### Added
- **Tempo track** with step changes and linear ramps, editable in the Tracks area (`G`).
- **Time signature** changes at any bar; the ruler, bar numbers, metronome accents, count-in,
  Drummer and recorded regions follow the meter.
- **Time stretching and pitch shifting** (WSOLA): regions can follow the project tempo and be
  transposed. Loops that carry a tempo in their file name follow the project tempo automatically.
- Tempo and time-signature edits take part in undo / redo and in saved projects.
- Logic-style Mixer strips (FX slots, sends, pan, dB fader, name tags), track-type icons in the track
  headers, a Drummer editor with an XY pad, and a lighter LCD with tempo and time signature.

## [0.3] - 2026-10-28

### Added
- **VST3 hosting** for instruments and effects, with editor windows and saved plug-in state
  (compiled when the VST3 SDK is available).
- **Drummer** tracks: styles, complexity / loudness pad, swing, fills and variations.
- **MIDI keyboard input** (winmm) with sustain pedal; **import and export of Standard MIDI Files**.
- **Loop Browser** with search, preview, drag and drop, and sample loops.
- **Preferences**: audio device and buffer size, MIDI input, language, loops folder, VST3 folders.
- **Languages**: Korean, Japanese, Simplified Chinese and Spanish, from plain-text translation files.

### Fixed
- Playback could stay silent on devices that reject 44.1 kHz / 16-bit. MiniDAW now falls back to the
  device's preferred format (with conversion), reports the opened device in the status bar and
  offers a test tone.

### Changed
- Project files use the extension `.mdaw` and store the tempo and meter maps (projects from v0.2 still open).

## [0.2] - 2026-10-25

### Added
- Logic Pro-inspired interface: control bar with LCD display, Inspector, Tracks area and an
  editor area with Mixer, Smart Controls, Piano Roll and Step Sequencer.
- Software Instrument tracks with a built-in 16-voice subtractive synthesizer and presets.
- Piano Roll with draw / move / resize, velocity lane, grid selection and quantize.
- Audio and MIDI recording (MIDI via Musical Typing), count-in and metronome.
- Insert effects (Channel EQ, Compressor, Echo, Reverb, Overdrive), two aux sends and a master limiter.
- Volume automation, cycle range, region split / duplicate / resize.
- Undo / redo, project save / load (`.mdaw`), bounce to WAV.
- Windows installer built with Inno Setup and a portable ZIP, produced by GitHub Actions.
- GPL-3.0-or-later license, README and changelog.

### Changed
- The build is driven by `build.sh` (moc, MSVC and Inno Setup) instead of CMake.
- Positions are stored in beats so MIDI follows tempo changes.
- Audio output now runs continuously so instruments can be played while the transport is stopped.

## [0.1] - 2026-10-24

### Added
- Initial multitrack timeline with drag-and-drop audio import, 16-step drum machine,
  basic mixer, metronome, loop and WAV export.
