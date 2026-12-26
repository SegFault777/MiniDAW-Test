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
            CommandGroup(replacing: .appInfo) {
                Button("About MiniDAW") { About.show() }
            }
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

/// About MiniDAW: the wordmark and "for Metal" (copied into the app bundle by packaging/macos/make-apple-app.sh).
enum About {
    static func show() {
        let stack = NSStackView()
        stack.orientation = .vertical
        stack.spacing = 10
        let dark = NSApp.effectiveAppearance.bestMatch(from: [.aqua, .darkAqua]) == .darkAqua
        for (name, width) in [(dark ? "MiniDAW_Word" : "MiniDAW_Word_Black", CGFloat(260)), (dark ? "forMET_W" : "forMET_B", CGFloat(180))] {
            guard let url = Bundle.main.url(forResource: name, withExtension: "png"), let image = NSImage(contentsOf: url), image.size.width > 0 else { continue }
            image.size = NSSize(width: width, height: width * image.size.height / image.size.width)
            stack.addArrangedSubview(NSImageView(image: image))
        }
        stack.frame = NSRect(x: 0, y: 0, width: 280, height: 160)
        let alert = NSAlert()
        alert.messageText = "MiniDAW"
        alert.informativeText = "Apple edition, drawn with Metal. GPL-3.0-or-later.\nMetal is a trademark of Apple Inc.\nMiniDAW logo \u{00A9} SegFault777, CC BY-NC-SA 4.0."
        if let url = Bundle.main.url(forResource: "MiniDAW", withExtension: "png"), let icon = NSImage(contentsOf: url) { alert.icon = icon }
        alert.accessoryView = stack
        alert.runModal()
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
