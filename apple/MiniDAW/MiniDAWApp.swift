// MiniDAW for macOS - the app: one window, the menu bar commands, the Settings window.
// NOT BUILT OR TRIED on the machine that wrote it (no Mac).
import SwiftUI
import AppKit
import UniformTypeIdentifiers

@main
struct MiniDAWApp: App {
    @StateObject private var engine = Engine()

    var body: some Scene {
        WindowGroup("MiniDAW") {
            ContentView()
                .environmentObject(engine)
                .frame(minWidth: 960, minHeight: 560)
        }
        .commands {
            CommandGroup(replacing: .newItem) {
                Button("Open...") { Panels.openProject(engine) }.keyboardShortcut("o")
                Button("Save") { if let url = engine.projectURL { engine.save(to: url) } else { Panels.saveProject(engine) } }.keyboardShortcut("s")
                Button("Save As...") { Panels.saveProject(engine) }.keyboardShortcut("s", modifiers: [.command, .shift])
                Divider()
                Button("Import Audio...") { Panels.importAudio(engine) }.keyboardShortcut("i")
            }
            CommandGroup(replacing: .undoRedo) {
                Button("Undo") { engine.undo() }.keyboardShortcut("z")
                Button("Redo") { engine.redo() }.keyboardShortcut("z", modifiers: [.command, .shift])
            }
            CommandMenu("Transport") {
                Button(engine.playing ? "Pause" : "Play") { engine.togglePlay() }.keyboardShortcut(.space, modifiers: [])
                Button("Stop and Return to Start") { engine.stop() }.keyboardShortcut(.return, modifiers: [])
            }
            CommandMenu("Track") {
                Button("New Audio Track") { engine.addTrack(0, name: "Audio") }.keyboardShortcut("n", modifiers: [.command, .option])
                Button("New Software Instrument Track") { engine.addTrack(1, name: "Instrument") }.keyboardShortcut("n", modifiers: [.command, .shift])
                Button("New Drummer Track") { engine.addTrack(3, name: "Drummer") }
            }
        }
        Settings {
            SettingsView().environmentObject(engine)
        }
    }
}

/// The macOS file panels (AppKit): SwiftUI has no panel of its own for opening a project file with a custom type.
enum Panels {
    static let projectType = UTType(filenameExtension: "mdaw") ?? .json

    @MainActor static func openProject(_ engine: Engine) {
        let p = NSOpenPanel()
        p.allowedContentTypes = [projectType]
        p.canChooseDirectories = false
        if p.runModal() == .OK, let url = p.url { engine.open(url) }
    }

    @MainActor static func saveProject(_ engine: Engine) {
        let p = NSSavePanel()
        p.allowedContentTypes = [projectType]
        p.nameFieldStringValue = "Untitled.mdaw"
        if p.runModal() == .OK, let url = p.url { engine.save(to: url) }
    }

    @MainActor static func importAudio(_ engine: Engine) {
        let p = NSOpenPanel()
        p.allowedContentTypes = [.audio, .wav, .mp3, .aiff]
        p.allowsMultipleSelection = true
        guard p.runModal() == .OK else { return }
        for url in p.urls { engine.importAudio(url, track: engine.selectedTrack, atBeat: engine.positionBeats) }
    }
}

struct SettingsView: View {
    @EnvironmentObject var engine: Engine
    var body: some View {
        Form {
            Picker("Audio buffer", selection: $engine.bufferFrames) {
                Text("64 frames (lowest delay)").tag(64)
                Text("128 frames").tag(128)
                Text("256 frames").tag(256)
                Text("512 frames (safest)").tag(512)
            }
            Text(engine.audioStatus).font(.caption).foregroundStyle(.secondary)
            Text("The output device is chosen in System Settings > Sound.").font(.caption).foregroundStyle(.secondary)
        }
        .padding(20)
        .frame(width: 420)
    }
}
