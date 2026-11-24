// MiniDAW for macOS - the window: transport toolbar, track list, arrangement (Metal), mixer, inspector.
// NOT BUILT OR TRIED on the machine that wrote it (no Mac).
import SwiftUI

struct ContentView: View {
    @EnvironmentObject var engine: Engine
    @State private var showInspector = true

    var body: some View {
        NavigationSplitView {
            TrackListView()
                .navigationSplitViewColumnWidth(min: 190, ideal: 230, max: 320)
        } detail: {
            HStack(spacing: 0) {
                VStack(spacing: 0) {
                    ArrangementView()
                    Divider()
                    MixerView().frame(height: 176)
                }
                if showInspector {
                    Divider()
                    InspectorView().frame(width: 230)
                }
            }
        }
        .toolbar {
            ToolbarItemGroup(placement: .navigation) {
                Button { engine.stop() } label: { Image(systemName: "backward.end.fill") }.help("Stop and return to start")
                Button { engine.togglePlay() } label: { Image(systemName: engine.playing ? "pause.fill" : "play.fill") }.help("Play / pause (Space)")
            }
            ToolbarItem(placement: .principal) { PositionDisplay() }
            ToolbarItemGroup(placement: .primaryAction) {
                Menu {
                    Button("Audio Track") { engine.addTrack(0, name: "Audio") }
                    Button("Software Instrument") { engine.addTrack(1, name: "Instrument") }
                    Button("Drummer") { engine.addTrack(3, name: "Drummer") }
                } label: { Image(systemName: "plus") }.help("New track")
                Button { Panels.importAudio(engine) } label: { Image(systemName: "square.and.arrow.down") }.help("Import audio")
                Toggle(isOn: $showInspector) { Image(systemName: "sidebar.right") }.help("Inspector")
            }
        }
        .safeAreaInset(edge: .bottom) {
            HStack {
                Text(engine.message).lineLimit(1)
                Spacer()
                Text(engine.audioStatus)
            }
            .font(.caption).foregroundStyle(.secondary).padding(.horizontal, 10).padding(.vertical, 4)
            .background(.bar)
        }
    }
}

/// Bar | beat and the tempo (a number field).
struct PositionDisplay: View {
    @EnvironmentObject var engine: Engine
    var body: some View {
        HStack(spacing: 14) {
            Text(barBeat).font(.system(.title3, design: .monospaced)).frame(minWidth: 96)
            HStack(spacing: 4) {
                TextField("BPM", value: Binding(get: { engine.bpm }, set: { engine.setBpm($0) }), format: .number.precision(.fractionLength(0...2)))
                    .frame(width: 64).textFieldStyle(.roundedBorder).multilineTextAlignment(.trailing)
                Text("BPM").font(.caption).foregroundStyle(.secondary)
            }
        }
    }
    private var barBeat: String {
        let b = max(0, engine.positionBeats)
        let bar = Int(b / 4) + 1
        let beat = Int(b.truncatingRemainder(dividingBy: 4)) + 1
        let tick = Int((b - floor(b)) * 960)
        return String(format: "%d.%d.%03d", bar, beat, tick)
    }
}

struct TrackListView: View {
    @EnvironmentObject var engine: Engine
    var body: some View {
        List(selection: $engine.selectedTrack) {
            ForEach(engine.tracks) { t in
                HStack {
                    Image(systemName: icon(t.type)).foregroundStyle(color(t.type)).frame(width: 22)
                    VStack(alignment: .leading, spacing: 1) {
                        Text(t.name).lineLimit(1)
                        Text(kind(t.type)).font(.caption).foregroundStyle(.secondary)
                    }
                    Spacer()
                    Button { engine.setMuted(t.id, !t.muted) } label: { Text("M").font(.caption.bold()).frame(width: 18) }
                        .buttonStyle(.bordered).tint(t.muted ? .orange : nil)
                    Button { engine.setSolo(t.id, !t.solo) } label: { Text("S").font(.caption.bold()).frame(width: 18) }
                        .buttonStyle(.bordered).tint(t.solo ? .yellow : nil)
                }
                .tag(t.id)
            }
        }
        .listStyle(.sidebar)
    }
    private func icon(_ type: Int32) -> String { type == 0 ? "waveform" : type == 1 ? "pianokeys" : "circle.grid.3x3.fill" }
    private func color(_ type: Int32) -> Color { type == 0 ? .blue : type == 1 ? .green : .orange }
    private func kind(_ type: Int32) -> String { type == 0 ? "Audio" : type == 1 ? "Software Instrument" : type == 2 ? "Drum Machine" : "Drummer" }
}

struct MixerView: View {
    @EnvironmentObject var engine: Engine
    var body: some View {
        ScrollView(.horizontal) {
            HStack(alignment: .top, spacing: 6) {
                ForEach(engine.tracks) { t in MixerStrip(track: t) }
            }
            .padding(8)
        }
        .background(Color(nsColor: .underPageBackgroundColor))
    }
}

struct MixerStrip: View {
    @EnvironmentObject var engine: Engine
    let track: TrackInfo
    var body: some View {
        VStack(spacing: 4) {
            HStack(spacing: 6) {
                Slider(value: Binding(get: { Double(track.volume) }, set: { engine.setVolume(track.id, Float($0)) }), in: 0...1.5)
                    .frame(width: 110).rotationEffect(.degrees(-90)).frame(width: 26, height: 112)
                LevelMeter(level: engine.meters[track.id]?.0 ?? 0).frame(width: 7, height: 104)
                LevelMeter(level: engine.meters[track.id]?.1 ?? 0).frame(width: 7, height: 104)
            }
            Text(track.name).font(.caption).lineLimit(1).frame(width: 74)
        }
        .padding(6)
        .background(RoundedRectangle(cornerRadius: 6).fill(engine.selectedTrack == track.id ? Color.accentColor.opacity(0.25) : Color.clear))
        .onTapGesture { engine.selectedTrack = track.id }
    }
}

struct LevelMeter: View {
    let level: Float
    var body: some View {
        GeometryReader { g in
            ZStack(alignment: .bottom) {
                RoundedRectangle(cornerRadius: 2).fill(Color.black.opacity(0.35))
                RoundedRectangle(cornerRadius: 2).fill(level > 0.9 ? Color.red : Color.green)
                    .frame(height: g.size.height * CGFloat(min(max(level, 0), 1)))
            }
        }
    }
}

struct InspectorView: View {
    @EnvironmentObject var engine: Engine
    var body: some View {
        Form {
            if let id = engine.selectedTrack, let t = engine.tracks.first(where: { $0.id == id }) {
                Section("Track") {
                    Text(t.name).font(.headline)
                    LabeledContent("Volume") {
                        Slider(value: Binding(get: { Double(t.volume) }, set: { engine.setVolume(t.id, Float($0)) }), in: 0...1.5)
                    }
                    LabeledContent("Pan") {
                        Slider(value: Binding(get: { Double(t.pan) }, set: { engine.setPan(t.id, Float($0)) }), in: -1...1)
                    }
                    Toggle("Mute", isOn: Binding(get: { t.muted }, set: { engine.setMuted(t.id, $0) }))
                    Toggle("Solo", isOn: Binding(get: { t.solo }, set: { engine.setSolo(t.id, $0) }))
                }
                Section("Regions") { Text("\(t.regions.count) region(s)").foregroundStyle(.secondary) }
            } else {
                Text("Select a track to see its settings.").foregroundStyle(.secondary)
            }
        }
        .formStyle(.grouped)
    }
}
