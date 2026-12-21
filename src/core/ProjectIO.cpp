// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// Session: importing, project files, autosave and bounce.
#include <cmath>
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <map>
#include <set>
#include <regex>
#include "../dsp/MidiFile.h"
#include "../dsp/Stretch.h"
#include "Files.h"
#include "Internal.h"
#include "Json.h"
#include "Mp3Gapless.h"
#include "Session.h"

namespace core {

namespace {
const int kProjectVersion = 4;   // 4: mixer groups, mix snapshots, per-track MIDI channel (older programs ignore these fields)

std::string typeToString(TrackType t) {
    switch (t) {
    case TrackType::Audio: return "audio";
    case TrackType::Instrument: return "instrument";
    case TrackType::Drums: return "drums";
    case TrackType::Drummer: return "drummer";
    }
    return "audio";
}

TrackType typeFromString(const std::string& s) {
    return s == "instrument" ? TrackType::Instrument : s == "drums" ? TrackType::Drums : s == "drummer" ? TrackType::Drummer : TrackType::Audio;
}

std::string colorToHex(Color c) {
    char b[8];
    std::snprintf(b, sizeof b, "#%02x%02x%02x", c.r, c.g, c.b);
    return b;
}

Color colorFromHex(const std::string& s, Color def) {
    unsigned v;
    if (s.size() == 7 && s[0] == '#' && std::sscanf(s.c_str() + 1, "%6x", &v) == 1) return Color{std::uint8_t(v >> 16), std::uint8_t(v >> 8), std::uint8_t(v)};
    return def;
}

Json paramsToJson(const dsp::ParamSet& set) {
    Json o = Json::object();
    for (const auto& p : set.params) o[p->name] = double(p->get());
    return o;
}

void applyParams(dsp::ParamSet& set, const Json& o) {
    for (const auto& p : set.params)
        if (o.contains(p->name)) p->set(float(o[p->name].toDouble(p->def)));
}

/// Tempo written in a loop's file name ("Funk Groove 100 bpm.wav"), or 0.
double bpmFromName(const std::string& name) {
    static const std::regex re("(\\d{2,3}(?:\\.\\d+)?)\\s*[-_ ]?\\s*bpm", std::regex::icase);
    std::smatch m;
    return std::regex_search(name, m, re) ? std::stod(m[1].str()) : 0.0;
}

const char* const kAutoKeys[4] = {"volAuto", "panAuto", "sendAAuto", "sendBAuto"};

/// [beat, value] or [beat, value, curve] when the segment is not linear.
Json pointToJson(const AutoPoint& p) {
    Json::Array a{p.beat, double(p.value)};
    if (p.curve != kCurveLinear) a.push_back(Json(int(p.curve)));
    return Json(a);
}
bool pointFromJson(const Json& a, AutoPoint& p) {
    if (a.size() < 2) return false;
    p.beat = a.items()[0].toDouble();
    p.value = float(a.items()[1].toDouble());
    p.curve = a.size() >= 3 ? std::uint8_t(std::clamp(int(a.items()[2].toDouble()), 0, 2)) : std::uint8_t(kCurveLinear);
    return true;
}
}  // namespace

void Session::importAudio(const std::string& path, int track, double startBeat) {
    decodeAsync(path, [this, track, startBeat](std::shared_ptr<AudioData> data, std::string err) {
        if (!data) { message(err); return; }
        int t = track;
        {
            std::lock_guard<std::mutex> l(m_mutex);
            if (t < 0 || t >= int(m_tracks.size()) || m_tracks[size_t(t)].type != TrackType::Audio) t = -1;
        }
        if (t < 0) t = addTrack(TrackType::Audio, data->name);
        else checkpoint();
        Region r;
        r.name = data->name;
        r.start = std::max(0.0, startBeat);
        r.source = r.audio = data;
        r.frames = r.srcFrames = data->frames();
        const double fileBpm = bpmFromName(data->name);   // loops that carry a tempo follow the project tempo
        if (fileBpm > 0) {
            r.sourceBpm = fileBpm;
            r.follow = true;
            const double bpm = tempoMap()->bpmAt(r.start);
            // Stretch outside the lock; this can take a moment for long files.
            const double ratio = fileBpm / bpm;
            auto d = std::make_shared<AudioData>();
            d->name = data->name;
            d->path = data->path;
            d->pcm = dsp::flex(data->pcm.data(), size_t(data->frames()), ratio, 0.0);
            computePeaks(*d);
            r.audio = d;
            r.offset = 0;
            r.frames = d->frames();
            r.flexBpm = bpm;
        }
        {
            std::lock_guard<std::mutex> l(m_mutex);
            if (t >= int(m_tracks.size())) return;
            m_tracks[size_t(t)].regions.push_back(r);
        }
        changed(false);
    });
}

void Session::importAudioPlacements(const std::string& path, const std::vector<AudioPlacement>& places) {
    if (places.empty()) return;
    decodeAsync(path, [this, places](std::shared_ptr<AudioData> data, std::string err) {
        if (!data) { message(err); return; }
        const i64 total = data->frames();
        {
            std::lock_guard<std::mutex> l(m_mutex);
            for (const AudioPlacement& p : places) {
                if (p.track < 0 || p.track >= int(m_tracks.size()) || m_tracks[size_t(p.track)].type != TrackType::Audio) continue;
                Region r;
                r.name = data->name;
                r.start = std::max(0.0, p.startBeat);
                r.source = r.audio = data;
                const i64 off = std::clamp<i64>(p.srcOffset, 0, total);
                const i64 len = p.frames > 0 ? std::min<i64>(p.frames, total - off) : total - off;
                if (len <= 0) continue;
                r.offset = r.srcOffset = off;
                r.frames = r.srcFrames = len;
                m_tracks[size_t(p.track)].regions.push_back(r);
            }
        }
        changed(false);
    });
}

// ------------------------------------------------------------------ MIDI files
bool Session::importMidiFile(const std::string& path, std::string* error, const MidiImportOptions& options) {
    std::string raw;
    if (!readFile(path, raw, error)) return false;
    dsp::MidiSong song;
    std::string err;
    if (!dsp::readMidiFile(std::vector<std::uint8_t>(raw.begin(), raw.end()), song, err)) return fail(error, err);
    pushUndo();
    bool empty = true;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        for (const Track& t : m_tracks) empty = empty && t.regions.empty();
    }
    const bool adopt = options.tempo == MidiTempoPolicy::UseFile || (options.tempo == MidiTempoPolicy::Auto && empty);
    if (adopt) {   // adopt the tempo map and the time signatures of the file
        auto tm = std::make_shared<dsp::TempoMap>(*tempoMap());
        std::vector<dsp::TempoPoint> tp;
        for (const auto& t : song.tempos) {
            if (!tp.empty() && std::fabs(tp.back().bpm - t.bpm) < 1e-6) continue;   // a repeated tempo is not a change
            if (!tp.empty() && std::fabs(tp.back().beat - t.beat) < 1e-9) tp.back().bpm = t.bpm;
            else tp.push_back({t.beat, t.bpm, false});
        }
        if (tp.empty()) tp.push_back({0, song.bpm, false});
        tm->setTempo(tp);
        std::vector<dsp::MeterPoint> mp;   // meter changes are given in beats: find the bar of each one
        int bar = 1, num = song.num, den = song.den;
        double at = 0;
        mp.push_back({1, num, den});
        for (const auto& m : song.meters) {
            if (m.beat <= 1e-9) { mp.front() = {1, m.num, m.den}; num = m.num; den = m.den; continue; }
            const double barLen = double(num) * 4.0 / double(den);
            bar += int(std::llround((m.beat - at) / barLen));
            at = m.beat; num = m.num; den = m.den;
            if (mp.back().bar == bar) mp.back() = {bar, num, den}; else mp.push_back({bar, num, den});
        }
        tm->setMeter(mp);
        setTempoMap(tm, false);
    }
    for (const auto& mk : song.markers) addMarker(mk.beat, mk.name);
    const auto tm = tempoMap();
    {
        std::lock_guard<std::mutex> l(m_mutex);
        int n = 1;
        auto addTrack = [&](const std::string& name, const std::vector<const dsp::MidiNote*>& notes, int channel) {
            bool drums = true;
            double maxEnd = 0;
            for (const dsp::MidiNote* note : notes) {
                drums = drums && note->channel == 9;
                maxEnd = std::max(maxEnd, note->startBeat + note->lengthBeats);
            }
            Track t = makeTrack(drums ? TrackType::Drummer : TrackType::Instrument, name);
            if (!drums && channel >= 0) t.midiChannel = channel + 1;   // exporting the project again gives the notes their channel back
            Region r;
            r.midi = true;
            r.name = name;
            r.start = 0;
            r.lengthBeats = std::max(tm->barLength(1), tm->nextBarLine(maxEnd));
            for (const dsp::MidiNote* note : notes) r.notes.push_back({note->pitch, note->startBeat, note->lengthBeats, note->velocity});
            t.regions.push_back(std::move(r));
            m_tracks.push_back(std::move(t));
        };
        for (const dsp::MidiTrack& mt : song.tracks) {
            const std::string name = mt.name.empty() ? tr("Imported %1").arg(n).str() : mt.name;
            std::map<int, std::vector<const dsp::MidiNote*>> byChannel;
            for (const dsp::MidiNote& note : mt.notes) byChannel[note.channel].push_back(&note);
            if (options.splitChannels && byChannel.size() > 1) {
                for (const auto& [ch, notes] : byChannel) addTrack(name + " (ch " + std::to_string(ch + 1) + ")", notes, ch);
            } else {
                std::vector<const dsp::MidiNote*> all;
                for (const dsp::MidiNote& note : mt.notes) all.push_back(&note);
                addTrack(name, all, byChannel.size() == 1 ? byChannel.begin()->first : -1);
            }
            ++n;
        }
    }
    changed(true);
    return true;
}

bool Session::exportMidiFile(const std::string& path, std::string* error) {
    const auto tm = tempoMap();
    dsp::MidiSong song;
    song.bpm = tm->bpmAt(0);
    song.num = tm->meterAtBeat(0).num;
    song.den = tm->meterAtBeat(0).den;
    {   // the tempo map: a glide (ramp) has no MIDI event, so it is written as one step per beat
        const auto& pts = tm->tempoPoints();
        for (size_t i = 0; i < pts.size(); ++i) {
            song.tempos.push_back({pts[i].beat, pts[i].bpm});
            if (pts[i].ramp && i + 1 < pts.size())
                for (double b = pts[i].beat + 1.0; b < pts[i + 1].beat - 1e-9; b += 1.0)
                    song.tempos.push_back({b, tm->bpmAt(b)});
        }
        for (const dsp::MeterPoint& mp : tm->meterPoints()) song.meters.push_back({tm->barStart(mp.bar), mp.num, mp.den});
        for (const Marker& mk : markers()) song.markers.push_back({mk.beat, mk.name});
    }
    const std::vector<Track> tracks = snapshot();
    // channels: a chosen channel is kept; the automatic ones are 1, 2, 3 ... in track order, skipping channel 10 (drums) and any chosen one
    std::set<int> taken;
    for (const Track& t : tracks)
        if (t.type == TrackType::Instrument && t.midiChannel > 0) taken.insert(t.midiChannel - 1);
    int nextAuto = 0;
    auto autoChannel = [&] {
        while (nextAuto == 9 || taken.count(nextAuto)) ++nextAuto;
        const int ch = nextAuto < 16 ? nextAuto : 0;   // more than 15 tracks: share channel 1
        ++nextAuto;
        return ch;
    };
    for (const Track& t : tracks) {
        if (t.type != TrackType::Instrument && t.type != TrackType::Drummer) continue;
        dsp::MidiTrack mt;
        mt.name = t.name;
        const int channel = t.type == TrackType::Drummer ? 9 : t.midiChannel > 0 ? t.midiChannel - 1 : autoChannel();
        for (const Region& r : t.regions) {
            if (!r.midi) continue;
            for (const Note& n : r.notes) {
                if (n.start >= r.lengthBeats) continue;
                mt.notes.push_back({channel, n.pitch, n.velocity, r.start + n.start,
                                    std::min(n.length, r.lengthBeats - n.start)});
            }
        }
        if (!mt.notes.empty()) song.tracks.push_back(std::move(mt));
    }
    if (song.tracks.empty()) return fail(error, tr("There are no MIDI notes to export."));
    const auto bytes = dsp::writeMidiFile(song);
    return writeFile(path, bytes.data(), bytes.size(), error);
}

// ------------------------------------------------------------------ save
bool Session::saveProject(const std::string& path, std::string* error) {
    if (!writeProject(path, false, error)) return false;
    m_path = path;
    m_dirty = false;
    clearAutosave();   // the autosave is obsolete once the project is saved
    return true;
}

// ------------------------------------------------------------------ autosave and crash recovery
std::string Session::autosavePath() const { return m_autosaveDir.empty() ? std::string() : m_autosaveDir + "/autosave.mdaw"; }

bool Session::hasAutosave() const { return !m_autosaveDir.empty() && fileExists(autosavePath()); }

bool Session::autosave(std::string* error) {
    if (m_autosaveDir.empty()) return false;
    makeDirs(m_autosaveDir);
    return writeProject(autosavePath(), true, error);
}

void Session::clearAutosave() {
    if (m_autosaveDir.empty()) return;
    removeFile(autosavePath());
    removeTree(m_autosaveDir + "/audio");
    m_autoFiles.clear();
}

void Session::markRecovered() {
    m_path.clear();
    markDirty();
}

/// Writes the project. An autosave never changes the project's path or dirty state; it keeps every
/// path absolute and stores new recordings once in '<autosave dir>/audio'.
bool Session::writeProject(const std::string& path, bool autosave, std::string* error, const PackageMap* packageMap) {
    const std::string dir = parentDir(path);
    const std::string audioDir = baseName(path) + "_audio";
    const std::vector<Track> tracksSnapshot = snapshot();
    int take = 1;

    Json tracks = Json::array();
    for (const Track& t : tracksSnapshot) {
        Json o = Json::object();
        o["name"] = t.name;
        o["color"] = colorToHex(t.color);
        o["type"] = typeToString(t.type);
        o["volume"] = double(t.volume);
        o["pan"] = double(t.pan);
        o["sendA"] = double(t.sendA);
        o["sendB"] = double(t.sendB);
        o["mute"] = t.mute;
        o["solo"] = t.solo;
        if (t.group > 0) o["group"] = t.group;
        if (t.midiChannel > 0) o["midiChannel"] = t.midiChannel;
        if (t.type == TrackType::Drums) {
            Json rows = Json::array();
            for (const auto& row : t.steps) {
                std::string s;
                for (bool b : row) s += b ? 'x' : '.';
                rows.push(s);
            }
            o["steps"] = rows;
        }
        if (t.instrument) {
            o["instrument"] = t.instrumentId;
            o["preset"] = t.preset;
            o["synth"] = paramsToJson(*t.instrument);
            if (startsWith(t.instrumentId, "vst3:") && m_hooks.saveState) o["state"] = m_hooks.saveState(*t.instrument);
        }
        Json inserts = Json::array();
        for (const auto& fx : t.inserts) {
            Json f = Json::object();
            f["id"] = std::string(fx->id());
            f["bypass"] = fx->bypass.load();
            f["params"] = paramsToJson(*fx);
            if (startsWith(fx->id(), "vst3:") && m_hooks.saveState) f["state"] = m_hooks.saveState(*fx);
            inserts.push(f);
        }
        o["inserts"] = inserts;
        for (int k = 0; k < 4; ++k) {
            const auto& pts = t.autoOf(AutoParam(k));
            if (k > 0 && pts.empty()) continue;   // older files only know volAuto
            Json autom = Json::array();
            for (const AutoPoint& p : pts) autom.push(pointToJson(p));
            o[kAutoKeys[k]] = autom;
        }
        bool modes = false, locks = false;
        for (int k = 0; k < 4; ++k) { modes = modes || t.autoMode[k] != AutoMode::Read; locks = locks || t.autoLocked[k]; }
        if (modes) { Json m = Json::array(); for (int k = 0; k < 4; ++k) m.push(Json(int(t.autoMode[k]))); o["autoMode"] = m; }
        if (locks) { Json m = Json::array(); for (int k = 0; k < 4; ++k) m.push(Json(t.autoLocked[k])); o["autoLocked"] = m; }
        if (!t.paramLanes.empty()) {
            Json lanes = Json::array();
            for (const ParamLane& pl : t.paramLanes) {
                Json lo = Json::object();
                lo["slot"] = pl.slot;
                lo["param"] = pl.param;
                lo["mode"] = int(pl.mode);
                if (pl.locked) lo["locked"] = true;
                Json pts = Json::array();
                for (const AutoPoint& p : pl.points) pts.push(pointToJson(p));
                lo["points"] = pts;
                lanes.push(lo);
            }
            o["paramLanes"] = lanes;
        }

        Json regs = Json::array();
        for (const Region& r : t.regions) {
            Json ro = Json::object();
            ro["name"] = r.name;
            ro["start"] = r.start;
            ro["midi"] = r.midi;
            if (r.mute) ro["mute"] = true;
            if (r.midi) {
                ro["length"] = r.lengthBeats;
                Json notes = Json::array();
                for (const Note& n : r.notes) notes.push(Json(Json::Array{n.pitch, n.start, n.length, n.velocity}));
                ro["notes"] = notes;
                if (r.drummer) {
                    Json d = Json::object();
                    d["style"] = r.drum.style;
                    d["complexity"] = r.drum.complexity;
                    d["loudness"] = r.drum.loudness;
                    d["swing"] = r.drum.swing;
                    d["fills"] = r.drum.fills;
                    d["seed"] = r.drum.seed;
                    d["bars"] = r.drum.bars;
                    ro["drummer"] = d;
                }
            } else {
                const auto src = r.source ? r.source : r.audio;
                std::string p = src ? src->path : r.pendingPath;
                bool mapped = false;       // a package or backup says where this audio goes
                if (packageMap) {
                    auto it = src ? packageMap->byData.find(src.get()) : packageMap->byData.end();
                    if (it != packageMap->byData.end()) { p = it->second; mapped = true; }
                    else { const auto jt = packageMap->byPath.find(p); if (jt != packageMap->byPath.end()) { p = jt->second; mapped = true; } }
                }
                // Audio that only exists in the autosave folder counts as fresh when the project is really saved.
                const bool inAutosave = !mapped && !autosave && src && !m_autosaveDir.empty() && startsWith(p, m_autosaveDir);
                if (!mapped && autosave && src && p.empty()) {   // fresh recording: written once, reused by the next autosaves
                    const auto it = m_autoFiles.find(src.get());
                    if (it != m_autoFiles.end() && !it->second.first.expired()) {
                        p = it->second.second;
                    } else {
                        makeDirs(dir + "/audio");
                        const std::string file = dir + "/audio/rec_" + std::to_string(m_autoTake++) + ".wav";
                        std::string werr;
                        if (!writeWavFile(file, src->pcm, &werr)) return fail(error, werr);
                        m_autoFiles[src.get()] = {src, file};
                        p = file;
                    }
                }
                if (!mapped && src && (p.empty() || inAutosave)) {   // a fresh recording: store it next to the project file
                    makeDirs(dir + "/" + audioDir);
                    std::string file;
                    do { file = dir + "/" + audioDir + "/take_" + std::to_string(take++) + ".wav"; } while (fileExists(file));
                    std::string werr;
                    if (!writeWavFile(file, src->pcm, &werr)) return fail(error, werr);
                    src->path = file;
                    p = file;
                }
                ro["path"] = autosave ? p : relativePath(p, dir);
                ro["srcOffset"] = double(r.srcOffset);
                ro["srcFrames"] = double(r.srcFrames);
                ro["follow"] = r.follow;
                ro["sourceBpm"] = r.sourceBpm;
                ro["semitones"] = r.semitones;
                if (r.gainDb != 0.f) ro["gainDb"] = double(r.gainDb);
                if (r.fadeIn > 0) ro["fadeIn"] = double(r.fadeIn);
                if (r.fadeOut > 0) ro["fadeOut"] = double(r.fadeOut);
            }
            regs.push(ro);
        }
        o["regions"] = regs;
        tracks.push(o);
    }

    const auto tm = tempoMap();
    Json tempo = Json::array(), meter = Json::array();
    for (const auto& p : tm->tempoPoints()) {
        Json j = Json::object();
        j["beat"] = p.beat;
        j["bpm"] = p.bpm;
        j["ramp"] = p.ramp;
        tempo.push(j);
    }
    for (const auto& m : tm->meterPoints()) {
        Json j = Json::object();
        j["bar"] = m.bar;
        j["num"] = m.num;
        j["den"] = m.den;
        meter.push(j);
    }

    Json root = Json::object();
    root["format"] = "MiniDAW";
    root["version"] = kProjectVersion;
    root["tempo"] = tempo;
    root["meter"] = meter;
    {
        Json marks = Json::array();
        for (const Marker& m : markers()) {
            Json j = Json::object();
            j["beat"] = m.beat;
            j["name"] = m.name;
            marks.push(j);
        }
        root["markers"] = marks;
    }
    {   // clip launcher (v0.15): the scenes, and the clips in their slots. Audio that has no file of its own (a fresh recording) or that a package does
        // not carry is left out: a clip is only kept when the project can find its audio again.
        std::map<std::pair<int, int>, Region> clips;
        std::vector<std::string> scenes;
        {
            std::lock_guard<std::mutex> l(m_mutex);
            clips = m_clips;
            scenes = m_sceneNames;
        }
        Json sc = Json::array();
        for (const std::string& n : scenes) sc.push(Json(n));
        root["scenes"] = sc;
        Json cl = Json::array();
        for (size_t ti = 0; ti < tracksSnapshot.size(); ++ti)
            for (int scene = 0; scene < int(scenes.size()); ++scene) {
                const auto it = clips.find({tracksSnapshot[ti].id, scene});
                if (it == clips.end()) continue;
                const Region& c = it->second;
                Json co = Json::object();
                co["track"] = int(ti);
                co["scene"] = scene;
                co["name"] = c.name;
                co["midi"] = c.midi;
                if (c.midi) {
                    co["length"] = c.lengthBeats;
                    Json notes = Json::array();
                    for (const Note& n : c.notes) notes.push(Json(Json::Array{n.pitch, n.start, n.length, n.velocity}));
                    co["notes"] = notes;
                    if (c.drummer) {
                        Json d = Json::object();
                        d["style"] = c.drum.style;
                        d["complexity"] = c.drum.complexity;
                        d["loudness"] = c.drum.loudness;
                        d["swing"] = c.drum.swing;
                        d["fills"] = c.drum.fills;
                        d["seed"] = c.drum.seed;
                        d["bars"] = c.drum.bars;
                        co["drummer"] = d;
                    }
                } else {
                    const auto src = c.source ? c.source : c.audio;
                    std::string p = src ? src->path : c.pendingPath;
                    if (packageMap) {
                        auto bi = src ? packageMap->byData.find(src.get()) : packageMap->byData.end();
                        if (bi != packageMap->byData.end()) p = bi->second;
                        else { const auto jt = packageMap->byPath.find(p); if (jt != packageMap->byPath.end()) p = jt->second; else p.clear(); }
                    }
                    if (p.empty()) continue;
                    co["path"] = autosave ? p : relativePath(p, dir);
                    co["srcOffset"] = double(c.srcOffset);
                    co["srcFrames"] = double(c.srcFrames);
                    co["follow"] = c.follow;
                    co["sourceBpm"] = c.sourceBpm;
                    co["semitones"] = c.semitones;
                    if (c.gainDb != 0.f) co["gainDb"] = double(c.gainDb);
                    if (c.fadeIn > 0) co["fadeIn"] = double(c.fadeIn);
                    if (c.fadeOut > 0) co["fadeOut"] = double(c.fadeOut);
                }
                cl.push(co);
            }
        root["clips"] = cl;
    }
    {   // Cubase style mixer snapshots (v0.12)
        Json snaps = Json::array();
        std::lock_guard<std::mutex> l(m_mutex);
        for (const MixSnapshot& sn : m_snapshots) {
            Json j = Json::object();
            j["name"] = sn.name;
            j["master"] = double(sn.master);
            Json chans = Json::array();
            for (const MixChannel& c : sn.channels) {
                Json o = Json::object();
                o["id"] = c.trackId;
                o["volume"] = double(c.volume);
                o["pan"] = double(c.pan);
                o["sendA"] = double(c.sendA);
                o["sendB"] = double(c.sendB);
                o["mute"] = c.mute;
                o["solo"] = c.solo;
                chans.push(o);
            }
            j["channels"] = chans;
            snaps.push(j);
        }
        root["snapshots"] = snaps;
    }
    root["loopOn"] = loopOn();
    root["loopA"] = loopA();
    root["loopB"] = loopB();
    if (m_punchIn < m_punchOut) { Json pj = Json::object(); pj["on"] = m_punchOn.load(); pj["in"] = m_punchIn.load(); pj["out"] = m_punchOut.load(); root["punch"] = pj; }
    if (m_preRoll > 0) root["preRoll"] = m_preRoll.load();
    root["metronome"] = metronome();
    root["countIn"] = countIn();
    root["master"] = double(m_master.load());
    root["auxA"] = paramsToJson(*m_aux[0]);
    root["auxB"] = paramsToJson(*m_aux[1]);
    root["limiter"] = paramsToJson(*m_limiter);
    root["tracks"] = tracks;

    return writeFile(path, root.dump(2), error);
}

// ------------------------------------------------------------------ load
int Session::projectFileVersion() { return kProjectVersion; }

bool Session::loadProject(const std::string& path, std::string* error) {
    std::string text;
    if (!readFile(path, text, error)) return false;
    Json root;
    if (!Json::parse(text, root) || !root.isObject() || root["format"].toString() != "MiniDAW")
        return fail(error, tr("Not a valid MiniDAW project file."));
    const std::string dir = parentDir(path);
    m_loadedVersion = int(root["version"].toInt(0));

    stopRecording();
    m_playing = false;
    m_countRemain = 0;

    auto tm = std::make_shared<dsp::TempoMap>();
    std::vector<dsp::TempoPoint> tempo;
    for (const Json& o : root["tempo"].items()) tempo.push_back({o["beat"].toDouble(), o["bpm"].toDouble(120), o["ramp"].toBool()});
    if (tempo.empty()) tempo.push_back({0, root["bpm"].toDouble(120), false});   // projects from v0.2
    std::vector<dsp::MeterPoint> meter;
    for (const Json& o : root["meter"].items()) meter.push_back({o["bar"].toInt(1), o["num"].toInt(4), o["den"].toInt(4)});
    tm->setTempo(tempo);
    tm->setMeter(meter);
    { std::lock_guard<std::mutex> l(m_tempoMutex); m_tempo = tm; }

    std::vector<std::string> toDecode;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        m_tracks.clear();
        m_undo.clear();
        m_redo.clear();
        m_nextId = 1;
        m_audition.reset();
        m_markers.clear();
        m_sceneNames.clear();
        m_clips.clear();
        for (const Json& mo : root["markers"].items()) m_markers.push_back({mo["beat"].toDouble(), mo["name"].toString()});
        std::sort(m_markers.begin(), m_markers.end(), [](const Marker& a, const Marker& b) { return a.beat < b.beat; });
        m_snapshots.clear();
        for (const Json& so : root["snapshots"].items()) {
            MixSnapshot sn;
            sn.name = so["name"].toString();
            sn.master = float(so["master"].toDouble(0.9));
            for (const Json& co : so["channels"].items()) {
                MixChannel c;
                c.trackId = int(co["id"].toDouble());
                c.volume = float(co["volume"].toDouble(0.8));
                c.pan = float(co["pan"].toDouble(0));
                c.sendA = float(co["sendA"].toDouble(0));
                c.sendB = float(co["sendB"].toDouble(0));
                c.mute = co["mute"].toBool();
                c.solo = co["solo"].toBool();
                sn.channels.push_back(c);
            }
            sn.name = sn.name.empty() ? "Snapshot" : sn.name;
            m_snapshots.push_back(std::move(sn));
        }
        for (const Json& o : root["tracks"].items()) {
            Track t = makeTrack(typeFromString(o["type"].toString()), o["name"].toString());
            t.color = colorFromHex(o["color"].toString(), t.color);
            t.volume = float(o["volume"].toDouble(0.8));
            t.pan = float(o["pan"].toDouble(0));
            t.sendA = float(o["sendA"].toDouble(0));
            t.sendB = float(o["sendB"].toDouble(0));
            t.mute = o["mute"].toBool();
            t.solo = o["solo"].toBool();
            t.group = std::clamp(int(o["group"].toInt(0)), 0, 8);
            t.midiChannel = std::clamp(int(o["midiChannel"].toInt(0)), 0, 16);
            if (t.type == TrackType::Drums) {
                const auto& rows = o["steps"].items();
                for (size_t r = 0; r < size_t(kDrumRows) && r < rows.size(); ++r) {
                    const std::string s = rows[r].toString();
                    for (size_t k = 0; k < size_t(kSteps) && k < s.size(); ++k) t.steps[r][k] = (s[k] == 'x');
                }
            }
            if (t.instrument) {
                const std::string id = o["instrument"].toString(t.instrumentId);
                if (id != t.instrumentId) {
                    if (auto inst = makeInstrument(id)) { t.instrument = inst; t.instrumentId = id; }
                    else message(tr("Instrument plug-in not available: %1").arg(id));
                }
                t.preset = o["preset"].toInt();
                applyParams(*t.instrument, o["synth"]);
                if (startsWith(t.instrumentId, "vst3:") && o.contains("state") && m_hooks.loadState)
                    m_hooks.loadState(*t.instrument, o["state"].toString());
            }
            for (const Json& io : o["inserts"].items()) {
                auto fx = makeEffect(io["id"].toString());
                if (!fx) { message(tr("Effect plug-in not available: %1").arg(io["id"].toString())); continue; }
                fx->bypass = io["bypass"].toBool();
                applyParams(*fx, io["params"]);
                if (io.contains("state") && m_hooks.loadState) m_hooks.loadState(*fx, io["state"].toString());
                t.inserts.push_back(fx);
            }
            for (int k = 0; k < 4; ++k)
                for (const Json& a : o[kAutoKeys[k]].items()) { AutoPoint ap; if (pointFromJson(a, ap)) t.autoOf(AutoParam(k)).push_back(ap); }
            for (int k = 0; k < 4 && k < int(o["autoMode"].size()); ++k) t.autoMode[k] = AutoMode(std::clamp(int(o["autoMode"].items()[size_t(k)].toDouble()), 0, 4));
            for (int k = 0; k < 4 && k < int(o["autoLocked"].size()); ++k) t.autoLocked[k] = o["autoLocked"].items()[size_t(k)].toBool();
            for (const Json& lo : o["paramLanes"].items()) {
                ParamLane pl;
                pl.slot = int(lo["slot"].toDouble(-1));
                pl.param = lo["param"].toString();
                pl.mode = AutoMode(std::clamp(int(lo["mode"].toDouble(1)), 0, 4));
                pl.locked = lo["locked"].toBool();
                for (const Json& a : lo["points"].items()) { AutoPoint ap; if (pointFromJson(a, ap)) pl.points.push_back(ap); }
                if (!pl.param.empty()) t.paramLanes.push_back(std::move(pl));
            }
            for (const Json& ro : o["regions"].items()) {
                Region r;
                r.name = ro["name"].toString();
                r.start = ro["start"].toDouble();
                r.midi = ro["midi"].toBool();
                r.mute = ro["mute"].toBool();
                if (r.midi) {
                    r.lengthBeats = ro["length"].toDouble(4);
                    for (const Json& nv : ro["notes"].items()) {
                        if (nv.size() != 4) continue;
                        const auto& a = nv.items();
                        r.notes.push_back(Note{a[0].toInt(), a[1].toDouble(), a[2].toDouble(), a[3].toInt()});
                    }
                    if (ro.contains("drummer")) {
                        const Json& d = ro["drummer"];
                        r.drummer = true;
                        r.drum.style = d["style"].toInt();
                        r.drum.complexity = d["complexity"].toDouble(0.5);
                        r.drum.loudness = d["loudness"].toDouble(0.6);
                        r.drum.swing = d["swing"].toDouble();
                        r.drum.fills = d["fills"].toBool(true);
                        r.drum.seed = d["seed"].toInt(1);
                        r.drum.bars = d["bars"].toInt(4);
                    }
                } else {
                    r.pendingPath = absolutePath(toUtf8(toPath(dir) / toPath(ro["path"].toString())));
                    r.srcOffset = i64(ro["srcOffset"].toDouble(ro["offset"].toDouble()));   // "offset" in v0.2 projects
                    r.srcFrames = i64(ro["srcFrames"].toDouble(ro["frames"].toDouble()));
                    r.follow = ro["follow"].toBool();
                    r.sourceBpm = ro["sourceBpm"].toDouble();
                    r.semitones = ro["semitones"].toDouble();
                    r.gainDb = float(ro["gainDb"].toDouble(0));
                    r.fadeIn = i64(ro["fadeIn"].toDouble(0));
                    r.fadeOut = i64(ro["fadeOut"].toDouble(0));
                    if (std::find(toDecode.begin(), toDecode.end(), r.pendingPath) == toDecode.end()) toDecode.push_back(r.pendingPath);
                }
                t.regions.push_back(r);
            }
            m_tracks.push_back(std::move(t));
        }
        for (const Json& so : root["scenes"].items()) m_sceneNames.push_back(so.toString().empty() ? "Scene " + std::to_string(m_sceneNames.size() + 1) : so.toString());
        for (const Json& co : root["clips"].items()) {   // clip launcher (v0.15)
            const int ti = int(co["track"].toInt(-1)), scene = int(co["scene"].toInt(-1));
            if (ti < 0 || ti >= int(m_tracks.size()) || scene < 0 || scene >= int(m_sceneNames.size())) continue;
            Region c;
            c.name = co["name"].toString();
            c.midi = co["midi"].toBool();
            if (c.midi) {
                c.lengthBeats = co["length"].toDouble(4);
                for (const Json& nv : co["notes"].items()) {
                    if (nv.size() != 4) continue;
                    const auto& a = nv.items();
                    c.notes.push_back(Note{a[0].toInt(), a[1].toDouble(), a[2].toDouble(), a[3].toInt()});
                }
                if (co.contains("drummer")) {
                    const Json& d = co["drummer"];
                    c.drummer = true;
                    c.drum.style = d["style"].toInt();
                    c.drum.complexity = d["complexity"].toDouble(0.5);
                    c.drum.loudness = d["loudness"].toDouble(0.6);
                    c.drum.swing = d["swing"].toDouble();
                    c.drum.fills = d["fills"].toBool(true);
                    c.drum.seed = d["seed"].toInt(1);
                    c.drum.bars = d["bars"].toInt(4);
                }
            } else {
                c.pendingPath = absolutePath(toUtf8(toPath(dir) / toPath(co["path"].toString())));
                c.srcOffset = i64(co["srcOffset"].toDouble(0));
                c.srcFrames = i64(co["srcFrames"].toDouble(0));
                c.follow = co["follow"].toBool();
                c.sourceBpm = co["sourceBpm"].toDouble();
                c.semitones = co["semitones"].toDouble();
                c.gainDb = float(co["gainDb"].toDouble(0));
                c.fadeIn = i64(co["fadeIn"].toDouble(0));
                c.fadeOut = i64(co["fadeOut"].toDouble(0));
                if (std::find(toDecode.begin(), toDecode.end(), c.pendingPath) == toDecode.end()) toDecode.push_back(c.pendingPath);
            }
            m_clips[{m_tracks[size_t(ti)].id, scene}] = std::move(c);
        }
        m_pos = 0;
    }
    m_loopOn = root["loopOn"].toBool();
    m_loopA = root["loopA"].toDouble(0);
    m_loopB = root["loopB"].toDouble(16);
    m_punchOn = false; m_punchIn = 0.0; m_punchOut = 0.0; m_preRoll = 0;
    if (root.contains("punch")) { m_punchIn = root["punch"]["in"].toDouble(0); m_punchOut = root["punch"]["out"].toDouble(0); m_punchOn = root["punch"]["on"].toBool() && m_punchOut > m_punchIn; }
    m_preRoll = std::clamp(int(root["preRoll"].toInt(0)), 0, 4);
    m_metro = root["metronome"].toBool();
    m_countIn = root["countIn"].toBool();
    m_master = float(root["master"].toDouble(0.9));
    applyParams(*m_aux[0], root["auxA"]);
    applyParams(*m_aux[1], root["auxB"]);
    applyParams(*m_limiter, root["limiter"]);
    m_path = path;
    m_flush |= 2;
    m_dirty = false;
    if (m_hooks.changed) m_hooks.changed(true);
    if (m_hooks.tempoChanged) m_hooks.tempoChanged();
    if (m_hooks.loopChanged) m_hooks.loopChanged();

    // Decode the referenced audio files and attach them to their regions.
    for (const std::string& p : toDecode) decodeAndAttach(p);
    return true;
}

/// Decodes an audio file in the background and gives it to every region that waits for it (after a project was loaded or a missing file was linked again).
void Session::decodeAndAttach(const std::string& p) {
    decodeAsync(p, [this, p](std::shared_ptr<AudioData> data, std::string) {
            if (!data) { message(tr("Missing audio file: %1").arg(p)); return; }
            const auto tmap = tempoMap();
            struct Job { int trackId; size_t ri; Region copy; };
            std::vector<Job> jobs;
            struct ClipJob { std::pair<int, int> key; Region copy; };
            std::vector<ClipJob> clipJobs;
            {
                std::lock_guard<std::mutex> l(m_mutex);
                for (auto& kv : m_clips) {   // the clips of the launcher wait for their audio in the same way
                    Region& r = kv.second;
                    if (r.midi || r.source || r.pendingPath != p) continue;
                    r.source = r.audio = data;
                    if (r.srcFrames <= 0 || r.srcOffset + r.srcFrames > data->frames()) r.srcFrames = data->frames() - r.srcOffset;
                    r.offset = r.srcOffset;
                    r.frames = r.srcFrames;
                    r.pendingPath.clear();
                    if (r.flexed()) clipJobs.push_back({kv.first, r});
                }
                for (Track& t : m_tracks)
                    for (size_t i = 0; i < t.regions.size(); ++i) {
                        Region& r = t.regions[i];
                        if (r.midi || r.source || r.pendingPath != p) continue;
                        r.source = r.audio = data;
                        if (r.srcFrames <= 0 || r.srcOffset + r.srcFrames > data->frames()) r.srcFrames = data->frames() - r.srcOffset;
                        r.offset = r.srcOffset;
                        r.frames = r.srcFrames;
                        r.pendingPath.clear();
                        if (r.flexed()) jobs.push_back({t.id, i, r});
                    }
            }
            for (ClipJob& j : clipJobs) {   // a clip that follows the tempo or is transposed: stretched for the tempo at the start of the project
                const double bpm = tmap->bpmAt(0.0);
                const double ratio = (j.copy.follow && j.copy.sourceBpm > 0) ? j.copy.sourceBpm / bpm : 1.0;
                auto d = std::make_shared<AudioData>();
                d->name = data->name;
                d->path = data->path;
                d->pcm = dsp::flex(data->pcm.data() + j.copy.srcOffset * 2, size_t(j.copy.srcFrames), ratio, j.copy.semitones);
                computePeaks(*d);
                j.copy.audio = d; j.copy.offset = 0; j.copy.frames = d->frames(); j.copy.flexBpm = bpm;
            }
            {
                std::lock_guard<std::mutex> l(m_mutex);
                for (const ClipJob& j : clipJobs) {
                    auto it = m_clips.find(j.key);
                    if (it != m_clips.end() && it->second.source == data) { it->second.audio = j.copy.audio; it->second.offset = j.copy.offset; it->second.frames = j.copy.frames; it->second.flexBpm = j.copy.flexBpm; }
                }
            }
            for (Job& j : jobs) {   // stretch regions that follow the tempo, outside the lock
                const double bpm = tmap->bpmAt(j.copy.start);
                const double ratio = (j.copy.follow && j.copy.sourceBpm > 0) ? j.copy.sourceBpm / bpm : 1.0;
                auto d = std::make_shared<AudioData>();
                d->name = data->name;
                d->path = data->path;
                d->pcm = dsp::flex(data->pcm.data() + j.copy.srcOffset * 2, size_t(j.copy.srcFrames), ratio, j.copy.semitones);
                computePeaks(*d);
                j.copy.audio = d;
                j.copy.offset = 0;
                j.copy.frames = d->frames();
                j.copy.flexBpm = bpm;
            }
            {
                std::lock_guard<std::mutex> l(m_mutex);
                for (const Job& j : jobs)
                    for (Track& t : m_tracks)
                        if (t.id == j.trackId && j.ri < t.regions.size() && t.regions[j.ri].source == data) {
                            Region& dst = t.regions[j.ri];
                            dst.audio = j.copy.audio; dst.offset = j.copy.offset; dst.frames = j.copy.frames; dst.flexBpm = j.copy.flexBpm;
                        }
            }
            if (m_hooks.changed) m_hooks.changed(false);
        });
}

// ------------------------------------------------------------------ bounce
bool Session::exportWav(const std::string& path, std::string* error) {
    return exportAudio(path, ExportOptions{}, error);
}

bool Session::exportAudio(const std::string& path, const ExportOptions& opt, std::string* error) {
    const auto tempo = tempoMap();
    std::lock_guard<std::mutex> lk(m_mutex);
    m_tm = tempo.get();
    double startBeat = 0, endBeat = 0;
    if (opt.cycleOnly) {
        startBeat = m_loopA.load();
        endBeat = m_loopB.load();
        if (!(endBeat > startBeat)) return fail(error, tr("Set a cycle range first (right-drag on the ruler)."));
    } else {
        bool anyDrums = false;
        for (const Track& t : m_tracks) {
            for (const Region& r : t.regions) endBeat = std::max(endBeat, r.start + regionBeats(r));
            if (t.type == TrackType::Drums)
                for (const auto& row : t.steps)
                    for (bool b : row) anyDrums |= b;
        }
        if (anyDrums) endBeat = std::max(endBeat, tempo->barStart(5));   // at least 4 bars of drums
    }
    if (endBeat <= startBeat) return fail(error, tr("There is nothing to bounce."));
    const i64 first = i64(std::llround(tempo->beatToFrame(startBeat)));
    const i64 end = i64(std::llround(tempo->beatToFrame(endBeat))) + (opt.tail ? i64(kSampleRate) * 2 : 0);   // tail for reverb / echo
    const i64 total = end - first;

    constexpr int kBlock = 4096;
    ensureScratch(size_t(kBlock) * 2);
    // Renders [first, end) through the whole signal path and hands every block to 'sink'.
    auto pass = [&](auto&& sink) {
        flushDsp();
        m_expected = -1;
        for (i64 p = first; p < end; p += kBlock) {
            const int n = int(std::min<i64>(kBlock, end - p));
            renderBlock(p, n, m_scratch.data(), true);
            masterProcess(m_scratch.data(), n);
            if (!sink(m_scratch.data(), n)) break;
        }
        flushDsp();
        m_expected = -1;
    };

    float gain = 1.f;
    if (opt.normalize) {   // first pass: find the peak of the finished mix
        float peak = 0;
        pass([&](const float* b, int n) { peak = std::max(peak, dsp::peakOf(b, size_t(n))); return true; });
        gain = dsp::normalizeGain(peak, opt.normalizeDb);
    }

    const bool fast = opt.container == ExportContainer::Wav && opt.sampleRate == kSampleRate;
    if (fast) {   // the usual case: WAV at 44.1 kHz is streamed, so long projects need no memory
        std::ofstream out(toPath(path), std::ios::binary | std::ios::trunc);
        if (!out) return fail(error, "cannot write " + path);
        const auto header = dsp::wavHeader(opt.format, kSampleRate, std::uint64_t(total));
        out.write(reinterpret_cast<const char*>(header.data()), std::streamsize(header.size()));
        std::vector<std::uint8_t> bytes;
        std::uint32_t seed = 12345u;
        pass([&](const float* b, int n) {
            bytes.clear();
            dsp::encodeSamples(b, size_t(n), opt.format, gain, opt.dither, seed, bytes);
            out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
            return bool(out);
        });
        out.flush();
        if (!out) return fail(error, "cannot write " + path);
        return true;
    }

    // Other formats / sample rates: render into memory, convert, then write.
    static const int kRates[] = {44100, 48000, 88200, 96000};
    if (std::find(std::begin(kRates), std::end(kRates), opt.sampleRate) == std::end(kRates)) return fail(error, tr("This sample rate is not supported."));
    if (opt.container == ExportContainer::Aiff && opt.format == dsp::WavFormat::Float32) return fail(error, tr("AIFF files are 16-bit or 24-bit."));
    int kbps = opt.mp3Kbps;
    if (opt.container == ExportContainer::Mp3) {
        if (!m_hooks.encodeMp3) return fail(error, tr("MP3 export is not available on this system."));
        if (opt.sampleRate != 44100 && opt.sampleRate != 48000) return fail(error, tr("MP3 files can be 44.1 or 48 kHz."));
        static const int kRatesMp3[] = {128, 160, 192, 224, 256, 320};
        int best = kRatesMp3[0];
        for (int r : kRatesMp3) if (std::abs(r - kbps) < std::abs(best - kbps)) best = r;
        kbps = best;
    }
    if (total > i64(kSampleRate) * 60 * 90) return fail(error, tr("The project is too long to export in this format (90 minutes at most)."));
    std::vector<float> mix;
    mix.reserve(size_t(total) * 2);
    pass([&](const float* b, int n) { mix.insert(mix.end(), b, b + size_t(n) * 2); return true; });
    if (gain != 1.f) for (float& v : mix) v *= gain;
    if (opt.sampleRate != kSampleRate) mix = resampleStereo(mix, kSampleRate, opt.sampleRate);
    const std::uint64_t frames = mix.size() / 2;

    if (opt.container == ExportContainer::Mp3) {
        std::string eerr;
        if (!m_hooks.encodeMp3(mix, opt.sampleRate, kbps, path, &eerr)) return fail(error, eerr.empty() ? std::string(tr("The MP3 encoder failed.")) : eerr);
        std::string terr;
        if (!addGaplessHeader(path, frames, kMp3EncoderDelay, &terr)) return fail(error, terr);   // gapless: delay / padding in an Info frame
        if (!prependId3v2(path, opt.tags, &terr)) return fail(error, terr);
        return true;
    }
    std::ofstream out(toPath(path), std::ios::binary | std::ios::trunc);
    if (!out) return fail(error, "cannot write " + path);
    const bool aiff = opt.container == ExportContainer::Aiff;
    const auto header = aiff ? dsp::aiffHeader(opt.format, opt.sampleRate, frames) : dsp::wavHeader(opt.format, opt.sampleRate, frames);
    out.write(reinterpret_cast<const char*>(header.data()), std::streamsize(header.size()));
    std::vector<std::uint8_t> bytes;
    std::uint32_t seed = 12345u;
    constexpr size_t kChunk = 1 << 16;
    for (size_t at = 0; at < frames; at += kChunk) {
        const size_t n = std::min<size_t>(kChunk, size_t(frames) - at);
        bytes.clear();
        dsp::encodeSamples(mix.data() + at * 2, n, opt.format, 1.f, opt.dither, seed, bytes);
        if (aiff) dsp::swapSampleBytes(bytes, dsp::bytesPerSample(opt.format));
        out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    }
    out.flush();
    if (!out) return fail(error, "cannot write " + path);
    return true;
}

bool Session::exportStems(const std::string& folder, const ExportOptions& optIn, std::vector<std::string>* written, std::string* error) {
    ExportOptions opt = optIn;
    opt.cycleOnly = optIn.cycleOnly;
    opt.stemSends = optIn.stemSends;
    const auto tracks = snapshot();
    std::vector<int> audible;   // tracks that have something to play
    for (int i = 0; i < int(tracks.size()); ++i) {
        const Track& t = tracks[size_t(i)];
        bool content = !t.regions.empty();
        if (t.type == TrackType::Drums) for (const auto& row : t.steps) for (bool b : row) content |= b;
        if (content && !t.mute) audible.push_back(i);
    }
    if (audible.empty()) return fail(error, tr("There is nothing to bounce."));
    makeDirs(folder);
    const char* ext = opt.container == ExportContainer::Mp3 ? ".mp3" : opt.container == ExportContainer::Aiff ? ".aiff" : ".wav";
    // every stem has the length of the whole project, so the files line up: the length is decided once from the whole mix
    std::vector<std::pair<bool, bool>> saved;   // original mute / solo
    for (const Track& t : tracks) saved.emplace_back(t.mute, t.solo);
    const float savedMaster = m_master;
    const bool savedLimiterBypass = m_limiter->bypass;
    auto restore = [&] {
        std::lock_guard<std::mutex> l(m_mutex);
        for (size_t i = 0; i < m_tracks.size() && i < saved.size(); ++i) { m_tracks[i].mute = saved[i].first; m_tracks[i].solo = saved[i].second; }
        m_master = savedMaster;
        m_limiter->bypass = savedLimiterBypass;
        m_noSends = false;
    };
    if (!opt.stemSends) { std::lock_guard<std::mutex> l(m_mutex); m_noSends = true; }   // dry stems: the aux returns stay out
    if (!opt.masterEffects) {   // stems with the track effects only: no master volume, no limiter
        std::lock_guard<std::mutex> l(m_mutex);
        m_master = 1.f;
        m_limiter->bypass = true;
    }
    bool ok = true;
    std::string firstError;
    int number = 0;
    for (int idx : audible) {
        {
            std::lock_guard<std::mutex> l(m_mutex);
            for (size_t i = 0; i < m_tracks.size(); ++i) { m_tracks[i].solo = int(i) == idx; m_tracks[i].mute = false; }
        }
        std::string name = tracks[size_t(idx)].name;
        for (char& c : name) if (std::string("\\/:*?\"<>|").find(c) != std::string::npos) c = '_';
        char num[16];
        std::snprintf(num, sizeof num, "%02d ", ++number);
        const std::string file = folder + "/" + num + name + ext;
        std::string err;
        ExportOptions o = opt;
        o.normalize = false;   // stems keep their level relative to each other
        if (opt.container == ExportContainer::Mp3 && o.tags.title.empty()) o.tags.title = name;
        if (exportAudio(file, o, &err)) { if (written) written->push_back(file); }
        else { ok = false; if (firstError.empty()) firstError = err; }
    }
    restore();
    changed(false);
    if (!ok) return fail(error, firstError);
    return true;
}

}  // namespace core
