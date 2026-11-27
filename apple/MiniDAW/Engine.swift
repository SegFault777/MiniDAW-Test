// MiniDAW for macOS - the engine as seen from SwiftUI.
// NOT BUILT OR TRIED on the machine that wrote it (no Mac): the first build on a Mac may need small fixes.
import Foundation
import CMiniDAW

struct TrackInfo: Identifiable, Equatable {
    let id: Int          // the index in the session
    var name: String
    var type: Int32
    var volume: Float
    var pan: Float
    var muted: Bool
    var solo: Bool
    var regions: [RegionInfo]
}

struct RegionInfo: Identifiable, Equatable {
    let id: Int
    var start: Double    // beats
    var length: Double
    var isMidi: Bool
    var muted: Bool
}

/// Owns the C++ session and mirrors what the views need as published values. The views never touch the C handle: every change goes through here, then
/// `refresh()` reads the state again. The playhead and the meters are polled 30 times a second while the window is visible.
@MainActor
final class Engine: ObservableObject {
    private let session: OpaquePointer
    @Published var tracks: [TrackInfo] = []
    @Published var positionBeats: Double = 0
    @Published var playing = false
    @Published var bpm: Double = 120
    @Published var audioStatus = ""
    @Published var meters: [Int: (Float, Float)] = [:]
    @Published var selectedTrack: Int? = nil
    @Published var projectURL: URL? = nil
    @Published var message = ""
    @Published var bufferFrames: Int = 128 { didSet { restartAudio() } }
    private var timer: Timer?

    init() {
        session = md_create()
        restartAudio()
        refresh()
        timer = Timer.scheduledTimer(withTimeInterval: 1.0 / 30.0, repeats: true) { [weak self] _ in
            Task { @MainActor in self?.poll() }
        }
    }

    deinit {
        md_destroy(session)   // the timer holds the engine only weakly
    }

    /// Fills a C buffer through 'fill' (pointer, capacity) and returns it as a String. The buffer is a local variable, so there is no overlapping access.
    private static func text(capacity: Int, _ fill: (UnsafeMutablePointer<CChar>, Int) -> Void) -> String {
        var buf = [CChar](repeating: 0, count: capacity)
        buf.withUnsafeMutableBufferPointer { p in fill(p.baseAddress!, p.count) }
        return String(cString: buf)
    }

    var version: String { String(cString: md_version()) }

    // MARK: sound
    func restartAudio() {
        md_audio_stop(session)
        if md_audio_start(session, Int32(bufferFrames)) == 1 {
            let handle = session
            audioStatus = Engine.text(capacity: 160) { p, n in _ = md_audio_status(handle, p, n) }
        } else {
            audioStatus = "No audio output"
        }
    }

    // MARK: polling
    func poll() {
        positionBeats = md_position_beats(session)
        let isPlaying = md_is_playing(session) != 0
        if isPlaying != playing { playing = isPlaying }
        var m: [Int: (Float, Float)] = [:]
        for t in tracks {
            var l: Float = 0, r: Float = 0
            md_track_meter(session, Int32(t.id), &l, &r)
            m[t.id] = (l, r)
        }
        meters = m
    }

    func refresh() {
        var list: [TrackInfo] = []
        for i in 0..<Int(md_track_count(session)) {
            let handle = session
            let trackName = Engine.text(capacity: 128) { p, n in _ = md_track_name(handle, Int32(i), p, n) }
            var regions: [RegionInfo] = []
            for r in 0..<Int(md_region_count(session, Int32(i))) {
                var info = MDRegionInfo()
                if md_region_info(session, Int32(i), Int32(r), &info) == 1 {
                    regions.append(RegionInfo(id: r, start: info.startBeat, length: info.lengthBeats, isMidi: info.isMidi != 0, muted: info.isMuted != 0))
                }
            }
            list.append(TrackInfo(id: i, name: trackName, type: md_track_type(session, Int32(i)),
                                  volume: md_track_volume(session, Int32(i)), pan: md_track_pan(session, Int32(i)),
                                  muted: md_track_muted(session, Int32(i)) != 0, solo: md_track_solo(session, Int32(i)) != 0, regions: regions))
        }
        tracks = list
        bpm = md_bpm(session)
    }

    // MARK: transport
    func togglePlay() { if playing { md_stop(session) } else { md_play(session) }; poll() }
    func stop() { md_stop(session); md_seek_beats(session, 0); poll() }
    func seek(_ beats: Double) { md_seek_beats(session, beats); poll() }
    func setBpm(_ v: Double) { md_set_bpm(session, v); bpm = md_bpm(session) }

    // MARK: tracks
    func addTrack(_ type: Int32, name: String) { _ = md_add_track(session, type, name); refresh() }
    func setVolume(_ t: Int, _ v: Float) { md_set_track_volume(session, Int32(t), v); refresh() }
    func setPan(_ t: Int, _ v: Float) { md_set_track_pan(session, Int32(t), v); refresh() }
    func setMuted(_ t: Int, _ on: Bool) { md_set_track_muted(session, Int32(t), on ? 1 : 0); refresh() }
    func setSolo(_ t: Int, _ on: Bool) { md_set_track_solo(session, Int32(t), on ? 1 : 0); refresh() }

    /// 'buckets' peak values of an audio region, for drawing its waveform.
    func peaks(track: Int, region: Int, buckets: Int) -> [Float] {
        var out = [Float](repeating: 0, count: max(buckets, 1))
        let n = md_region_peaks(session, Int32(track), Int32(region), Int32(buckets), &out)
        return n > 0 ? out : []
    }

    // MARK: files
    func importAudio(_ url: URL, track: Int?, atBeat: Double) {
        let ok = url.path.withCString { md_import_audio(session, $0, Int32(track ?? -1), atBeat) }
        message = ok == 1 ? "Imported \(url.lastPathComponent)" : "Could not import \(url.lastPathComponent)"
        refresh()
    }

    func save(to url: URL) {
        let handle = session
        var failure = ""
        let ok = url.path.withCString { path -> Int32 in
            var result: Int32 = 0
            failure = Engine.text(capacity: 256) { p, n in result = md_save(handle, path, p, n) }
            return result
        }
        if ok == 1 { projectURL = url; message = "Saved \(url.lastPathComponent)" } else { message = failure.isEmpty ? "Could not save" : failure }
    }

    func open(_ url: URL) {
        let handle = session
        var failure = ""
        let ok = url.path.withCString { path -> Int32 in
            var result: Int32 = 0
            failure = Engine.text(capacity: 256) { p, n in result = md_load(handle, path, p, n) }
            return result
        }
        if ok == 1 { projectURL = url; message = "Opened \(url.lastPathComponent)" } else { message = failure.isEmpty ? "Could not open" : failure }
        refresh()
    }

    func undo() { _ = md_undo(session); refresh() }
    func redo() { _ = md_redo(session); refresh() }
}
