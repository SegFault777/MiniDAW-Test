// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The Qt-free heart of MiniDAW: project model, undo, tempo, transport, recording, rendering, export,
// project files and autosave. Audio devices, file decoding and the user interface live in the platform
// layer, which talks to the Session through 'Hooks'.
#include <array>
#include <chrono>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include "../dsp/AudioAnalysis.h"
#include "../dsp/TempoMap.h"
#include "AudioIO.h"
#include "I18n.h"
#include "MidiOps.h"
#include "Model.h"

namespace core {

class Session {
public:
    using DecodeDone = std::function<void(std::shared_ptr<AudioData>, std::string error)>;

    /// Everything the Session needs from the platform layer. All members are optional.
    struct Hooks {
        std::function<void(bool structural)> changed;                 ///< model changed (structural: tracks / effects, else regions)
        std::function<void()> tempoChanged, loopChanged;
        std::function<void(const std::string&)> message;              ///< a message for the user (already translated)
        std::function<std::string(const char*)> translate;            ///< English source text -> user language
        std::function<std::shared_ptr<dsp::Effect>(const std::string& id)> makeEffect;           ///< "vst3:..." / "native:..." effects
        std::function<std::shared_ptr<dsp::Instrument>(const std::string& id)> makeInstrument;   ///< "vst3:..." instruments
        std::function<std::string(dsp::ParamSet&)> saveState;         ///< plug-in state as base64 text
        std::function<void(dsp::ParamSet&, const std::string&)> loadState;
        std::function<void(const std::string& path, DecodeDone)> decode;   ///< decodes any audio file asynchronously
        /// Encodes interleaved stereo float samples to an MP3 file (no tags: the session adds them). Returns false with a message.
        std::function<bool(const std::vector<float>& stereo, int sampleRate, int kbps, const std::string& path, std::string* error)> encodeMp3;
        std::function<void()> startInput, stopInput;                  ///< microphone capture for audio recording
    };

    Session();
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    void setHooks(Hooks h) { m_hooks = std::move(h); }
    /// Used for message texts when no translate hook is set.
    void setTranslations(std::shared_ptr<const TranslationTable> t) { m_table = std::move(t); }

    // ---- Model (UI thread) ----
    std::vector<Track> snapshot() const;
    /// Live level (L, R peak) of every track: a cheap alternative to snapshot() for drawing meters while the song plays.
    void trackPeaks(std::vector<std::pair<float, float>>& out) const;
    int trackCount() const;
    DrumPattern drumPattern(int track) const;
    double regionBeats(const Region& r) const;
    double projectEndBeats() const;

    int addTrack(TrackType type, const std::string& name = {});
    void removeTrack(int i);
    void renameTrack(int i, const std::string& name);
    /// Mixer groups: tracks with the same group number (1..8, 0 = none) follow each other. A volume change keeps the ratio between
    /// the members, pan and sends keep their difference, mute and solo are shared. One undo step.
    void setTrackGroup(int track, int group);
    void setTrackMidiChannel(int track, int channel);   ///< 0 = automatic, 1..16: the channel of the track in an exported MIDI file
    /// While false the setters below change only the track they are called for (the UI turns it off while Alt is held).
    void setGroupLinking(bool on) { m_groupLink = on; }
    void setVolume(int i, float v);
    void setPan(int i, float p);
    void setSendA(int i, float v);
    void setSendB(int i, float v);
    void setMute(int i, bool on);
    void setSolo(int i, bool on);
    void setArmed(int i, bool on);
    void setMasterVolume(float v) { m_master = v; markDirty(); }
    float masterVolume() const { return m_master; }

    void addInsert(int track, const std::string& effectId);
    void removeInsert(int track, int slot);
    void setInsertBypass(int track, int slot, bool bypass);
    void setInstrument(int track, const std::string& instrumentId);
    void setInstrumentPreset(int track, int preset);
    std::shared_ptr<dsp::Effect> auxEffect(int bus) const { return m_aux[size_t(bus)]; }
    std::shared_ptr<dsp::Effect> limiter() const { return m_limiter; }

    void importAudio(const std::string& path, int track, double startBeat);

    /// One use of an audio file: a region of an existing audio track starting at 'startBeat', playing 'frames' frames from
    /// 'srcOffset' (frames of the engine sample rate; frames <= 0 = to the end of the file). Used by the Logic Pro import.
    struct AudioPlacement { int track = 0; double startBeat = 0; long long srcOffset = 0; long long frames = 0; };
    /// Decodes the file once and puts a region for every placement on its track (no tempo following, no stretching).
    void importAudioPlacements(const std::string& path, const std::vector<AudioPlacement>& places);
    bool importMidiFile(const std::string& path, std::string* error, const MidiImportOptions& options = MidiImportOptions());
    bool exportMidiFile(const std::string& path, std::string* error);
    int addMidiRegion(int track, double startBeat, double lengthBeats);
    int addDrummerRegion(int track, double startBeat, int bars);
    void setDrummerParams(int track, int region, const dsp::DrummerParams& p);
    void moveRegion(int t, int r, double startBeat);
    void resizeRegion(int t, int r, double lengthBeats);
    void removeRegion(int t, int r);
    void splitRegion(int t, int r, double atBeat);
    int duplicateRegion(int t, int r);
    bool copyRegion(int t, int r);
    bool hasClipboard() const { return m_hasClip; }
    int pasteRegion(int track, double beat);
    int duplicateTrack(int i);
    /// 'undoStep' false: no undo step of its own (a drag makes one step at its start and changes the values without more).
    void setRegionAudio(int t, int r, float gainDb, i64 fadeInFrames, i64 fadeOutFrames, bool undoStep = true);
    void setRegionMute(int t, int r, bool mute);
    void renameRegion(int t, int r, const std::string& name);
    void moveTrack(int from, int to);
    void setTrackColor(int i, Color color);
    /// Cut the start / the end of an audio region at a beat inside it (the audio itself is kept: the region is only made shorter). False when the beat is
    /// not inside the region or the region is stretched (follow tempo / transposed). One undo step each.
    bool trimRegionStart(int t, int r, double atBeat);
    bool trimRegionEnd(int t, int r, double atBeat);
    void reverseRegion(int t, int r);
    void normalizeRegion(int t, int r, float targetDb = -1.f);
    void setRegionNotes(int t, int r, const std::vector<Note>& notes);
    void setRegionFlex(int t, int r, bool follow, double sourceBpm, double semitones);
    void setStep(int track, int row, int step, bool on);
    void setDrumPattern(int track, const DrumPattern& p);

    // ---- Logic Pro style editing (v0.7) ----
    /// Renders a track (instrument, effects, fader and pan, without sends and master) to a new audio track and
    /// mutes the original, like Logic's "Bounce in Place". Returns the index of the new track or -1.
    int bounceTrackInPlace(int track);
    /// Replaces the chords of a MIDI region by an arpeggio.
    bool arpeggiateRegion(int t, int r, const ArpParams& p);
    /// Quantizes the notes of a MIDI region with strength and swing.
    bool quantizeRegion(int t, int r, const QuantizeParams& p);
    /// Moves the notes of a MIDI region into a scale.
    bool scaleQuantizeRegion(int t, int r, const ScaleParams& p);
    /// Randomises timing and velocity of the notes of a MIDI region.
    bool humanizeRegion(int t, int r, const HumanizeParams& p);
    /// Turns every note of a MIDI region into a chord.
    bool chordTriggerRegion(int t, int r, const ChordParams& p);
    // ---- more Logic Pro style editing (v0.8) ----
    bool legatoRegion(int t, int r);
    bool transposeRegion(int t, int r, int semitones);
    bool velocityRampRegion(int t, int r, int fromVelocity, int toVelocity);
    /// Puts 'copies' copies of a region directly after it (Logic's Repeat Regions). Returns how many were made.
    int repeatRegion(int t, int r, int copies);
    /// Merges a region with the next region of the track (MIDI regions, or neighbouring parts of one recording).
    bool joinRegions(int t, int r);
    /// Tempo of an audio region in BPM (0 when it has no clear pulse), like the analysis of Logic's Smart Tempo.
    double detectRegionTempo(int t, int r) const;
    /// Converts the step pattern of a drum machine track into a MIDI region on a new Drummer track.
    int convertPatternToMidi(int track, int bars);
    // ---- more Logic Pro style editing (v0.9) ----
    bool fixOverlapsRegion(int t, int r);
    bool removeDuplicatesRegion(int t, int r);
    bool fixedLengthRegion(int t, int r, double lengthBeats);
    bool retrogradeRegion(int t, int r);
    bool invertRegion(int t, int r);
    bool scaleVelocityRegion(int t, int r, int percent, int offset);
    /// Cuts the quiet parts out of an audio region (Logic's Strip Silence). Returns how many regions remain (0: failed).
    int stripSilenceRegion(int t, int r, double thresholdDb, double minSilenceMs, double padMs);
    /// Integrated loudness of an audio region in LUFS (dsp::kSilentLufs when silent or too short; 1000 when not audio).
    double regionLoudness(int t, int r) const;

    // ---- v0.12: features borrowed from other DAWs ----
    // Logic Pro: Smart Tempo "adapt project tempo to region" and Make Groove Template.
    /// Sets the project tempo so that the audio region lasts exactly 'beats' beats (<= 0: guess the beats from the detected tempo,
    /// rounded to whole bars). Returns the new tempo or 0.
    double adaptTempoToRegion(int t, int r, double beats = 0);
    /// Moves several regions at once by 'beatDelta' beats and 'trackDelta' tracks (v0.12). The group never moves before beat 0.
    /// A region that does not fit the track it would land on (audio only on Audio tracks, MIDI on Instrument / Drummer,
    /// Drummer regions on Drummer) stays on its own track and only moves in time. Does not checkpoint (call checkpoint() once
    /// at the start of a drag). Returns the new (track, region) of every moved region, in the order of 'sel'.
    /// Region group clipboard (v0.12): copies several regions, keeping their spacing and their track layout.
    bool copyRegions(const std::vector<std::pair<int, int>>& sel);
    /// Pastes the group: the earliest region lands at 'beat' on 'baseTrack', the others keep their offsets (in time and in tracks).
    /// Regions that would land on a track they do not fit, or past the last track, are skipped. One undo step.
    std::vector<std::pair<int, int>> pasteRegions(int baseTrack, double beat);
    /// Mutes / unmutes several regions as one undo step.
    int muteRegions(const std::vector<std::pair<int, int>>& sel, bool mute);
    /// Pro Tools-style ripple delete of several regions: they are removed and the regions behind them close the gap on their own track.
    /// One undo step. Returns the total number of beats removed.
    double rippleDeleteRegions(const std::vector<std::pair<int, int>>& sel);
    /// Start of a region in beats, or -1 when there is no such region.
    double regionStartBeat(int t, int r) const;
    /// Deletes several regions as ONE undo step. Returns how many were removed.
    int removeRegions(const std::vector<std::pair<int, int>>& sel);
    /// Duplicates several regions (each copy directly after its original) as ONE undo step. Returns the new (track, region)s.
    std::vector<std::pair<int, int>> duplicateRegions(const std::vector<std::pair<int, int>>& sel);
    std::vector<std::pair<int, int>> moveRegions(const std::vector<std::pair<int, int>>& sel, double beatDelta, int trackDelta);
    bool makeGrooveTemplate(int t, int r, double grid = 0.25);
    bool applyGrooveTemplate(int t, int r, double strength = 1.0);
    bool hasGrooveTemplate() const { return m_groove.valid(); }
    Groove grooveTemplate() const { return m_groove; }
    // Ableton Live: Capture MIDI - what you played while not recording becomes a region.
    int captureMidi(int track, double maxSeconds = 60);
    int capturedNotes(int track) const;
    /// Feeds the capture buffer like a live note would (also used by tests); times are in seconds, offSeconds < 0 = still held.
    void injectCapture(int trackId, int pitch, int velocity, double onSeconds, double offSeconds);
    // FL Studio: Riff Machine (the chord stamp lives in MidiOps and the piano roll).
    bool riffRegion(int t, int r, const RiffParams& p);
    // Cubase: Logical Editor and MixConsole snapshots.
    int logicalEditRegion(int t, int r, const LogicalParams& p);
    std::vector<MixSnapshot> mixSnapshots() const;
    int saveMixSnapshot(const std::string& name = {});
    bool recallMixSnapshot(int index);
    void removeMixSnapshot(int index);
    void renameMixSnapshot(int index, const std::string& name);
    // Pro Tools: Tab to Transient and Beat Detective (separate at transients, conform to the grid).
    /// Beat of the next / previous transient of an audio region after 'fromBeat'; -1 when there is none.
    double nextTransient(int t, int r, double fromBeat, bool forward, double sensitivity = 0.5) const;
    /// Cuts an audio region at its transients; with conformGrid > 0 the pieces move toward the grid by 'strength'. Returns the piece count.
    int separateAtTransients(int t, int r, double sensitivity = 0.5, double conformGrid = 0, double strength = 1.0);

    // ---- v0.13: features borrowed from other DAWs (all of them one undo step) ----
    // FL Studio: Flam and Chop Notes (see MidiOps.h).
    bool flamRegion(int t, int r, double spacing, int velocityPercent);
    bool chopRegion(int t, int r, int parts);
    // Ableton Live: Insert Silence / Delete Time. The span [beat, beat + beats) of EVERY track: regions after it move later / earlier,
    // regions that cross it are cut. Markers behind the span move with them. Returns false when nothing changed.
    bool insertSilence(double beat, double beats);
    bool deleteTime(double beat, double beats);
    // Logic Pro: stretches an audio region so that it starts at the left locator and ends at the right one (follows the tempo afterwards).
    bool fitRegionToLocators(int t, int r);
    // Pro Tools: cuts a region at the locators (returns the number of pieces, 0 when the locators do not cross the region),
    // keeps only the part inside the locators, and makes the overlap of neighbouring audio regions a crossfade.
    int separateRegionAtLocators(int t, int r);
    bool trimRegionToLocators(int t, int r);
    // ---- waveform editing (v0.15; WaveEdit15.cpp). Ranges are in frames from the start of the region, [a, b). Every one is a single undo step.
    // Edge ramps of up to 5 ms keep silence / gain / delete from clicking. They need a region that is not stretched or transposed.
    bool silenceRegionRange(int t, int r, i64 a, i64 b);
    bool deleteRegionRange(int t, int r, i64 a, i64 b);              // closes the gap: the region gets shorter (restore is not possible afterwards)
    bool fadeRegionRange(int t, int r, i64 a, i64 b, bool fadeIn);   // a fade over the selection, worked into the audio
    bool gainRegionRange(int t, int r, i64 a, i64 b, float db);
    bool restoreRegionRange(int t, int r, i64 a, i64 b);             // the selection as it was before the first range edit
    bool slipRegionAudio(int t, int r, i64 deltaFrames);             // moves the audio under the region: the start point, the region stays where it is
    int autoCrossfade(int t);
    // Cubase: transposes every region of a track (MIDI notes, or the pitch of audio regions; Drummer regions stay), and splits a MIDI region
    // into one region per pitch (returns how many regions were made, 0 when the region has fewer than two pitches).
    bool transposeTrack(int t, int semitones);
    int dissolveRegionByPitch(int t, int r);
    // Logic Pro: Quick Swipe Comping. Takes are audio regions that lie on top of each other on one track. A swipe makes the part of region 'r'
    // between 'beatA' and 'beatB' the one that plays (the other takes are cut there and muted; beatB <= beatA = the whole region). Returns how many
    // pieces of other takes were muted, or -1 when it failed. flattenComp throws away the muted pieces that are covered by a playing region;
    // what is left is the comp as ordinary regions. One undo step each.
    int swipeComp(int t, int r, double beatA, double beatB);
    int flattenComp(int t);
    // Pro Tools: Elastic Quantize. Finds the transients of an audio region and time-stretches the stretches between them so that every hit
    // lands on the grid (strength 1) or part of the way (strength < 1). The region keeps its start and length. Returns how many hits moved
    // (0: nothing to do or failed). Undoable; the result is a new recording inside the region (no longer linked to the original file).
    int elasticQuantize(int t, int r, double gridBeats, double sensitivity, double strength);
    // ---- clip launcher (v0.15; Launcher15.cpp). A clip is a copy of a region that is kept in a slot (track x scene). Launching puts copies of it on
    // the track's timeline, back to back from the next quantize boundary, so that playback needs no special engine and what was launched can be
    // edited, bounced and saved like any other region. A launch stops whatever an earlier launch put on the track from the same boundary on.
    // The slots themselves are not saved with the project yet; the regions that were launched are.
    struct ClipInfo { bool valid = false; std::string name; bool midi = false; double lengthBeats = 0; };
    int sceneCount() const;
    std::string sceneName(int scene) const;
    int addScene(const std::string& name = "");                    // returns its index
    bool renameScene(int scene, const std::string& name);
    bool removeScene(int scene);                                   // its clips go with it; later scenes move up
    bool setClip(int t, int scene, int r);                         // the slot gets a copy of region r of track t
    bool clearClip(int t, int scene);
    ClipInfo clipInfo(int t, int scene) const;
    /// Launches the clip at the next multiple of 'quantizeBeats' (0 = now, at the play position); the clip repeats until 'horizonBeats' after the start.
    /// Returns the beat where it starts, or -1.
    double launchClip(int t, int scene, double quantizeBeats = 4.0, double horizonBeats = 64.0);
    bool stopClip(int t, double quantizeBeats = 4.0);              // stops what was launched on track t at the next boundary
    int launchScene(int scene, double quantizeBeats = 4.0, double horizonBeats = 64.0);   // every track with a clip in the scene starts it; the others stop theirs
    int stopAllClips(double quantizeBeats = 4.0);
    int launchedScene(int t) const;                                // the scene whose launched region is playing at the play position, or the next one to start; -1 = none
    // ---- vocal pitch (v0.15; Pitch15.cpp). Positions are frames from the start of the region.
    std::vector<dsp::PitchSegment> pitchNotes(int t, int r) const;                     // the sung notes found in the region (empty: none / not an audio region)
    bool shiftPitchRange(int t, int r, i64 a, i64 b, double semitones, bool keepFormants = false);                 // moves the pitch of [a, b) by 'semitones' (fractions are cents / 100); the length stays
    /// 'scaleMask': bit k = the note k semitones above 'root' is allowed (0xFFF = every semitone, 0xAB5 = major, 0x5AD = natural minor)
    int tunePitchRange(int t, int r, i64 a, i64 b, double strength = 1.0, unsigned scaleMask = 0xFFF, int root = 0, bool keepFormants = false);
    /// Takes the vibrato out of the notes that touch [a, b): 'amount' 1 = the pitch of the note is as steady as its median, 0 = nothing changes. Returns how many notes changed.
    int flattenVibrato(int t, int r, i64 a, i64 b, double amount = 1.0);
    // One voice or instrument to MIDI on a new track. Unlike convertMelodyToMidi it does not need an attack for every note: a change of pitch
    // starts a new note (legato singing), vibrato stays inside one note, and two notes of the same pitch with a gap of less than 50 ms are one.
    int convertVocalToMidi(int t, int r, double splitSemitones = 0.7, double minNoteMs = 60.0);             // moves every note that touches [a, b) towards the nearest semitone; returns how many moved
    // ---- audio beat markers (v0.15; BeatMarkers15.cpp). Positions are frames from the start of the region.
    /// Where the hits are (empty: none / not an audio region). With 'syllables' the starts of the syllables (dsp::findSyllables) instead of the hits.
    std::vector<i64> beatMarkers(int t, int r, double sensitivity = 0.5, bool syllables = false) const;
    /// Moves ONE hit (or syllable start); only the parts next to it are stretched.
    bool moveBeat(int t, int r, i64 fromFrame, i64 toFrame, double sensitivity = 0.5, bool syllables = false);
    /// Makes the attack of every hit that lies in [a, b) louder or softer by 'db' (a bell of 10 ms before to 30 ms after the hit; the rest of the audio is not touched).
    /// Restore works afterwards. Returns how many hits were changed.
    int scaleTransients(int t, int r, i64 a, i64 b, double db, double sensitivity = 0.5);
    int grooveCorrectAudio(int t, int r, double sensitivity = 0.5, double strength = 1.0);              // the hits go where the groove template says (see makeGrooveTemplate)

    // ---- v0.14: fifteen more functions (src/core/Features14.cpp), one undo step each ----
    // Logic Pro. audioHitsToMidi: finds the hits of an audio region (kick / snare / hi-hat from their sound) and writes them as notes of a new
    // Drum Kit track (returns the number of notes). detectChords: puts a marker with the chord name (C, Am7, ...) where the chord of a MIDI region
    // changes (returns the number of markers). transposeProject: every MIDI region and the pitch of every audio region. splitStereoRegion: left and
    // right channel of an audio region on two new tracks (hard left / hard right); the original is muted. setLocatorsFromRegion: the locators
    // follow the region, optionally rounded out to whole bars.
    int audioHitsToMidi(int t, int r, double sensitivity);
    int detectChords(int t, int r);
    bool transposeProject(int semitones);
    int splitStereoRegion(int t, int r);
    bool setLocatorsFromRegion(int t, int r, bool roundToBars);
    // Ableton Live. duplicateLoop: copies what lies between the locators right behind it (everything after moves later) and doubles the loop.
    // consolidateRegions: the regions of a track inside the locators (all of them without locators) become one region (MIDI: one with all notes;
    // audio: one rendered recording). regionSpeed: 2 = twice as fast and half as long (audio keeps its pitch; MIDI notes are rescaled).
    // insertBars / deleteBars: Insert Silence / Delete Time with the length of whole bars. convertMelodyToMidi: one voice or instrument to
    // the notes of a new Software Instrument track (returns the number of notes).
    bool duplicateLoop();
    int consolidateRegions(int t);
    bool regionSpeed(int t, int r, double factor);
    bool insertBars(double beat, int bars);
    bool deleteBars(double beat, int bars);
    int convertMelodyToMidi(int t, int r);
    // Pro Tools. closeGaps: regions move left until they touch (returns how many moved). invertPolarity / monoMixdown: new audio inside the region
    // (undo restores the original). batchFades: the same fades on every audio region of the track. removeShortRegions: deletes the regions that are
    // shorter than 'minBeats'.
    int closeGaps(int t);
    bool invertPolarity(int t, int r);
    bool monoMixdown(int t, int r);
    int batchFades(int t, i64 fadeInFrames, i64 fadeOutFrames);
    int removeShortRegions(int t, double minBeats);


    // ---- Markers (kept sorted by position) ----
    std::vector<Marker> markers() const;
    int addMarker(double beat, const std::string& name = {});
    void removeMarker(int i);
    void renameMarker(int i, const std::string& name);
    int moveMarker(int i, double beat);

    void setVolAuto(int track, const std::vector<AutoPoint>& pts);
    void setAuto(int track, AutoParam param, const std::vector<AutoPoint>& pts);

    // ---- Tempo and time signature ----
    std::shared_ptr<const dsp::TempoMap> tempoMap() const;
    void setTempoPoints(const std::vector<dsp::TempoPoint>& pts, bool commit = true);
    void setMeterPoints(const std::vector<dsp::MeterPoint>& pts);
    void commitTempo();
    double bpm() const;
    void setBpm(double bpm);
    double beatToFrame(double beat) const { return tempoMap()->beatToFrame(beat); }
    double frameToBeat(double frame) const { return tempoMap()->frameToBeat(frame); }

    // ---- Undo / redo ----
    void checkpoint() { m_undoTag.clear(); pushUndo(); }
    /// Like checkpoint(), but a change with the same tag within 0.6 s of the previous one joins that undo step: a slider drag that sets a value
    /// every frame is one step, not sixty (which would push the older history out).
    void checkpointCoalesced(const std::string& tag);
    std::size_t undoDepth() const { std::lock_guard<std::mutex> l(m_mutex); return m_undo.size(); }   // for the tests
    void clearHistory() { m_undo.clear(); m_redo.clear(); }
    void undo();
    void redo();
    bool canUndo() const { return !m_undo.empty(); }
    bool canRedo() const { return !m_redo.empty(); }

    // ---- Transport ----
    void play();
    void pause();
    void stop();
    bool isPlaying() const { return m_playing; }
    bool isRecording() const { return m_recording; }
    bool startRecording();
    void stopRecording();
    void seekBeats(double beat);
    double positionBeats() const { return frameToBeat(double(m_pos.load())); }
    void setMetronome(bool on) { m_metro = on; }
    bool metronome() const { return m_metro; }
    void setCountIn(bool on) { m_countIn = on; }
    bool countIn() const { return m_countIn; }
    void setLoop(bool on, double a = -1, double b = -1);
    bool loopOn() const { return m_loopOn; }
    double loopA() const { return m_loopA; }
    double loopB() const { return m_loopB; }
    void masterPeaks(float& l, float& r) const;
    void setRecordingOffsetMs(int ms) { m_recOffsetMs = std::clamp(ms, -500, 500); }
    // ---- Punch and pre-roll (v0.15; Recording15.cpp)
    /// Punch In / Out: while it is on, a recording only keeps what lies between the two beats (the transport may run before and after it). With no
    /// beats given the earlier ones stay. Recording is possible while the transport is already running and passes the punch-in.
    void setPunch(bool on, double inBeat = -1, double outBeat = -1);
    bool punchOn() const { return m_punchOn; }
    double punchIn() const { return m_punchIn; }
    double punchOut() const { return m_punchOut; }
    bool punchDone() const;                                        // recording with punch on and the play position has passed the punch-out: the caller stops the recording
    /// Pre-roll: when a recording starts with the transport stopped, playback begins this many bars before the recording start (0 .. 4); nothing is kept from the pre-roll.
    void setPreRollBars(int bars) { m_preRoll = std::clamp(bars, 0, 4); }
    int preRollBars() const { return m_preRoll; }
    // ---- Input level (v0.15): the peak of the recorded input with a slow fall, and whether it reached full scale since the last reset (clipping)
    float inputPeak() const { return m_inPeak; }
    bool inputClipped() const { return m_inClip; }
    void resetInputMeter() { m_inPeak = 0.f; m_inClip = false; }
    void playTestTone();
    void audition(const std::string& path);
    void stopAudition();

    // ---- Live playing ----
    void noteOn(int track, int pitch, int velocity);
    void noteOff(int track, int pitch);

    // ---- Project ----
    std::string projectPath() const { return m_path; }
    bool isDirty() const { return m_dirty; }
    void markDirty() { m_dirty = true; ++m_rev; }
    /// Counts every change of the project (any call that marks it dirty). A user interface compares it with the last value
    /// it saw to know when a new snapshot() is needed.
    std::uint64_t revision() const { return m_rev; }
    void newProject();
    bool saveProject(const std::string& path, std::string* error);
    bool loadProject(const std::string& path, std::string* error);
    static int projectFileVersion();            ///< the file version this program writes (4 since v0.12: mixer groups, snapshots, MIDI channels)
    int loadedFileVersion() const { return m_loadedVersion; }   ///< version number of the last loaded file (0 = none or very old)
    bool loadedFromNewerVersion() const { return m_loadedVersion > projectFileVersion(); }   ///< saved by a newer MiniDAW: unknown settings were ignored
    // ---- Autosave and crash recovery ----
    void setAutosaveDir(const std::string& dir) { m_autosaveDir = dir; }
    std::string autosavePath() const;

    // ---- v0.15: automation of any parameter (src/core/Automation15.cpp) ----
    // Lane numbers of a track: 0..3 are volume, pan, send A and send B; 4 and up are the track's ParamLanes (lane - 4).
    static constexpr int kBuiltinLanes = 4;
    int laneCount(int t) const;
    /// A lane for a parameter of the instrument (slot -1) or of an insert (slot 0, 1, ...), found by the parameter's name. Returns its lane number
    /// (the existing one when there is one already), or -1 when the track, the slot or the parameter does not exist.
    int addParamLane(int t, int slot, const std::string& param);
    bool removeParamLane(int t, int lane);
    /// Name and range of a lane ("Volume", "Insert 1: Filter > Cutoff"); the range of a parameter that is not there (any more) is 0..1.
    std::string laneName(int t, int lane) const;
    std::pair<float, float> laneRange(int t, int lane) const;
    /// Replaces the points of a lane (sorted and limited to the range of the lane). False when the lane is locked or does not exist.
    bool setLaneAuto(int t, int lane, std::vector<AutoPoint> points, bool undoStep = true);
    /// What the lane would show when it has no points: the fader, or the current value of the parameter.
    float laneValue(int t, int lane) const;
    bool setLaneMode(int t, int lane, AutoMode mode);
    bool setLaneLocked(int t, int lane, bool locked);
    bool laneLocked(int t, int lane) const;
    /// The control of a lane is held (true) or let go (false): what Touch and Latch wait for. The user interface calls it when a knob or fader is
    /// pressed or released, a plug-in window when the plug-in begins and ends an edit.
    void automationTouch(int t, int lane, bool down);
    /// Copy, cut and paste of the points of a lane between two beats. Pasting scales the values to the range of the target lane, so that a copy
    /// of a volume curve can become a filter sweep. The clipboard is shared by all lanes.
    bool copyAutomation(int t, int lane, double beatA, double beatB);
    bool cutAutomation(int t, int lane, double beatA, double beatB);
    bool pasteAutomation(int t, int lane, double atBeat);
    bool deleteAutomationRange(int t, int lane, double beatA, double beatB);
    bool hasAutomationClip() const { return !m_autoClip.points.empty() || m_autoClip.length > 0; }
    /// With 'follow' on, moving a region also moves the automation points under it (all lanes of its track). Off by default: automation belongs to
    /// the track, not to the regions.
    void setAutomationFollowsRegions(bool follow) { m_autoFollowsRegions = follow; }
    bool automationFollowsRegions() const { return m_autoFollowsRegions.load(); }

    // ---- v0.15: projects that carry their files (src/core/ProjectPackage.cpp) ----
    struct PackageReport {
        int audioFiles = 0, samples = 0, bounces = 0;     ///< files in the folders Audio, Samples and Bounces
        int copied = 0;                                   ///< files copied or written (a file that was already in its place is not copied again)
        std::uint64_t bytes = 0;                          ///< size of everything that was copied or written
        std::vector<std::string> missing;                 ///< audio files that could not be found (the regions keep waiting for them)
        std::string projectFile;                          ///< the .mdaw file (of the package, or the backup's name)
    };
    struct MissingFile { std::string path; int regions = 0; };
    /// Save Project as Package: creates '<folder>/<name>/' with '<name>.mdaw' and the folders Audio (recordings and imported audio), Samples (loops
    /// from the library) and Bounces (bounced tracks), copies every audio file the project uses into them (a file that several regions use is
    /// copied once; a recording that was never saved is written as a WAV file), and saves the project with paths relative to its folder. The project
    /// now belongs to the package. Files that cannot be found are reported and stay missing.
    bool saveProjectAsPackage(const std::string& folder, const std::string& name, PackageReport& report, std::string* error = nullptr);
    /// The same for the folder of the project that is open (Collect Files): what lies outside the folders Audio, Samples and Bounces is copied in.
    bool collectFiles(PackageReport& report, std::string* error = nullptr);
    /// Back Up Project: a ZIP archive with '<name>/<name>.mdaw' and the audio, made from the project as it is now. The project itself is not changed.
    bool backupProject(const std::string& zipPath, PackageReport& report, std::string* error = nullptr);
    /// Opens a backup: unpacks it into 'destFolder' and returns the project file in 'projectFile' (it is not loaded).
    static bool restoreBackup(const std::string& zipPath, const std::string& destFolder, std::string* projectFile, std::string* error = nullptr);
    /// Audio files that regions wait for but that are not there.
    std::vector<MissingFile> missingFiles() const;
    /// Link a missing file again: every region that waits for 'oldPath' uses 'newPath' (the file is read in the background).
    bool relinkFile(const std::string& oldPath, const std::string& newPath);
    /// Looks for the missing files by name in 'searchFolder' and below it; returns how many were found.
    int relinkMissing(const std::string& searchFolder);
    /// Files in the project's Audio, Samples and Bounces folders (and '<name>_audio') that no region uses, not even in the undo history.
    std::vector<std::string> unusedFiles() const;
    /// Deletes them for good; returns how many files; 'freed' gets their size.
    int removeUnusedFiles(std::uint64_t* freed = nullptr);
    bool hasAutosave() const;
    bool autosave(std::string* error = nullptr);
    void clearAutosave();
    void markRecovered();

    bool exportWav(const std::string& path, std::string* error);
    bool exportAudio(const std::string& path, const ExportOptions& opt, std::string* error);
    /// Exports every track that makes sound as its own file in 'folder' (stems, "01 Name.wav"). All files start at the same point and
    /// have the same length, so they line up when they are dropped into another DAW at bar 1. Mute / solo are restored afterwards.
    /// 'written' (optional) receives the file names. Returns false when nothing could be exported.
    bool exportStems(const std::string& folder, const ExportOptions& opt, std::vector<std::string>* written, std::string* error);

    // ---- Called by the audio threads ----
    void fillInt16(std::int16_t* out, int frames);
    void pushRecorded(const std::vector<float>& stereo);

    /// Renders the whole project from 'startFrame' without a device (tests, offline tools). Returns stereo float.
    std::vector<float> renderOffline(i64 startFrame, i64 frames);

private:
    struct Ev { int off; bool on; int pitch; int vel; };
    struct UndoState { std::vector<Track> tracks; std::shared_ptr<const dsp::TempoMap> tempo; std::vector<Marker> markers; };

    Text tr(const char* key) const;
    void message(const std::string& text) const { if (m_hooks.message) m_hooks.message(text); }
    std::shared_ptr<dsp::Effect> makeEffect(const std::string& id) const;
    std::shared_ptr<dsp::Instrument> makeInstrument(const std::string& id) const;
    Track makeTrack(TrackType type, const std::string& name);
    void changed(bool structural);
    void pushUndo();
    void restore(UndoState s);
    void decodeAsync(const std::string& path, DecodeDone done);
    void startPlayback();
    void flushDsp();
    void regenDrummer(Region& r, const dsp::TempoMap& tm) const;
    void renderBlock(i64 pos, int frames, float* out, bool running);
    void addClicks(i64 timelineFrame, int frames, float* out);
    void masterProcess(float* buf, int frames);
    void setTempoMap(std::shared_ptr<const dsp::TempoMap> map, bool commit);
    /// Where the audio of a package or a backup goes: a recording that has no file yet (by its data), a file that exists (by its path).
    struct PackageMap { std::map<const AudioData*, std::string> byData; std::map<std::string, std::string> byPath; };
    bool writeProject(const std::string& path, bool autosave, std::string* error, const PackageMap* packageMap = nullptr);
    // automation
    void automationTick(double beat0, double beat1, bool running);   // from renderBlock (m_mutex held)
    void finishAutomationWrite();
    void shiftAutomation(int t, double from, double to, double delta);
    static bool readsLane(const Track& t, int k) { return t.autoMode[k] != AutoMode::Off && !t.autoRt[k].writing; }
    struct AutoClip { std::vector<AutoPoint> points; double length = 0; };   // values 0..1 within the lane's range
    AutoClip m_autoClip;
    std::atomic<bool> m_autoFollowsRegions{false};
    void decodeAndAttach(const std::string& path);   // read an audio file in the background and give it to the regions that wait for it
    void ensureScratch(size_t need);
    /// Cuts a region in two at a beat (pure: no lock, no undo). False when the beat is not inside the region.
    bool splitPieces(const Region& orig, double atBeat, const dsp::TempoMap& tm, Region& a, Region& b) const;
    bool insertSilenceImpl(double beat, double beats);
    bool processRegionAudio(int t, int r, const std::function<void(const float* in, float* out, i64 frames)>& f);   // new audio for a region   // insertSilence without the undo step (for functions that do more)
    bool editNotes(int t, int r, const std::function<std::vector<Note>(const std::vector<Note>&, double regionBeats)>& edit);

    Hooks m_hooks;
    std::shared_ptr<const TranslationTable> m_table;
    mutable std::mutex m_mutex;
    std::vector<Track> m_tracks;
    std::vector<UndoState> m_undo, m_redo;
    std::vector<Marker> m_markers;   // guarded by m_mutex
    bool addLoopTakes(Track& track, const std::vector<float>& take, const dsp::TempoMap& tm);   // one take per pass of the cycle
    std::vector<std::string> m_sceneNames;                 // clip launcher (guarded by m_mutex)
    std::map<std::pair<int, int>, Region> m_clips;         // (track id, scene) -> clip (guarded by m_mutex)
    std::string m_autosaveDir;
    int m_autoTake = 1;
    std::map<const void*, std::pair<std::weak_ptr<const AudioData>, std::string>> m_autoFiles;
    int m_nextId = 1;
    std::array<std::shared_ptr<dsp::Effect>, 2> m_aux;   // aux A: reverb, aux B: echo
    std::shared_ptr<dsp::Effect> m_limiter;

    mutable std::mutex m_tempoMutex;
    std::shared_ptr<const dsp::TempoMap> m_tempo;
    const dsp::TempoMap* m_tm = nullptr;   // valid while the audio thread holds m_mutex

    i64 m_drumMax = 0;
    int m_only = -1;   // >= 0 while one track is rendered on its own (Bounce in Place); guarded by m_mutex
    std::vector<float> m_scratch, m_trackBuf;
    std::array<std::vector<float>, 2> m_auxBuf;
    std::vector<Ev> m_events;
    bool m_noSends = false;   // true while stems are exported without the aux returns (reverb, echo)
    float m_masterL = 0, m_masterR = 0;

    std::atomic<i64> m_pos{0}, m_expected{-1}, m_countRemain{0}, m_countTotal{0}, m_idle{0};
    std::atomic<i64> m_countClick{0}, m_toneRemain{0};
    std::atomic<int> m_countPerBar{4};
    std::atomic<double> m_loopA{0.0}, m_loopB{16.0};
    std::atomic<bool> m_playing{false}, m_recording{false}, m_recAudio{false};
    std::atomic<bool> m_metro{false}, m_countIn{false}, m_loopOn{false}, m_dirty{false};
    std::atomic<std::uint64_t> m_rev{0};
    std::atomic<bool> m_groupLink{true};
    int m_loadedVersion = 0;
    std::string m_undoTag;
    std::chrono::steady_clock::time_point m_undoTagTime{};
    std::atomic<int> m_flush{0};   // bit 0: release synth notes, bit 1: reset every effect
    std::atomic<float> m_master{0.9f};
    std::atomic<int> m_recOffsetMs{0};
    std::atomic<bool> m_punchOn{false};
    std::atomic<double> m_punchIn{0.0}, m_punchOut{0.0};
    std::atomic<int> m_preRoll{0};
    std::atomic<float> m_inPeak{0.f};
    std::atomic<bool> m_inClip{false};
    i64 m_recSkip = 0, m_recLimit = -1, m_recSeen = 0;   // the part of the input that is kept, in input frames (guarded by m_recMutex)
    Region m_clip;                 // region clipboard (guarded by m_mutex)
    std::vector<Region> m_clipGroup;      // group clipboard: starts are relative to the earliest region (guarded by m_mutex)
    std::vector<int> m_clipGroupTrack;    // track offset of each region relative to the first one
    std::atomic<bool> m_hasClip{false};
    std::shared_ptr<const AudioData> m_audition;
    i64 m_auditionPos = 0;

    // Recording state
    std::mutex m_recMutex;
    std::vector<float> m_recBuf;
    std::atomic<int> m_recTrackId{-1};
    double m_recStartBeat = 0;
    struct Pending { double start; int vel; };
    std::map<int, Pending> m_recPending;
    std::vector<Note> m_recNotes;   // absolute beat positions

    std::string m_path;
    struct CapNote { int trackId; int pitch, vel; double on, off; };
    void captureEvent(int trackId, int pitch, int velocity, bool on);
    std::mutex m_capMutex;
    std::vector<CapNote> m_capture;
    Groove m_groove;
    std::vector<MixSnapshot> m_snapshots;
};

}  // namespace core
