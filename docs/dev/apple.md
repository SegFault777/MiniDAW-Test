# The Apple version (SwiftUI, AppKit, Metal)

**Status: written without a Mac. Nothing here has been compiled, run or looked at on macOS, except the C bridge, which is tested on Linux.** Expect small fixes on the first build.

## Idea
The windows and controls are native (SwiftUI), the places where SwiftUI is not enough use AppKit, and the timeline is drawn on the GPU with Metal. The engine is the same C++ as on every other platform, reached through a plain C interface, so no C++ crosses into Swift.

```
SwiftUI views ── Engine.swift (ObservableObject) ── C bridge (src/apple/include/MiniDAWBridge.h) ── engine (src/core, src/dsp, src/platform)
        └─ AppKit: file panels, key / scroll / pinch events, the MTKView subclass
        └─ Metal: ArrangementView.swift (regions, waveforms, ruler, playhead)
```

## Files
| File | Role |
| --- | --- |
| `Package.swift` | Swift package: the C++ target `CMiniDAW` (`src/core`, `src/dsp`, `src/platform`, the bridge) and the executable `MiniDAW` (`apple/MiniDAW`). macOS 13+, C++20. |
| `src/apple/include/MiniDAWBridge.h`, `src/apple/MiniDAWBridge.cpp` | The C interface: session, transport, tracks, mixer, regions, waveform peaks, import, project files, undo, sound output. **Tested** (`tests/bridge_tests.cpp`, runs on Linux). |
| `src/platform/AudioCoreAudio.cpp` | Core Audio output: the default output unit, 44.1 kHz float stereo (the system converts), and the device's I/O buffer asked for `bufferFrames` through `kAudioDevicePropertyBufferFrameSize`. No recording yet. |
| `apple/MiniDAW/Engine.swift` | The `ObservableObject` that owns the session; everything the views show is a published copy that `refresh()` reads again; a 30 Hz timer polls the playhead and meters. |
| `apple/MiniDAW/MiniDAWApp.swift` | The `App`: menu bar commands (open, save, import, undo, transport, new tracks), the `Settings` window (audio buffer size), the `NSOpenPanel` / `NSSavePanel` helpers. |
| `apple/MiniDAW/ContentView.swift` | `NavigationSplitView` with the track list, the arrangement, the mixer strip row (rotated sliders and level meters) and the inspector; the toolbar with transport and tempo. |
| `apple/MiniDAW/ArrangementView.swift` | `NSViewRepresentable` around an `MTKView`: the shader is a string compiled at run time (`makeLibrary(source:)`, no `.metal` build step); everything is one instanced draw of coloured quads; waveforms are one quad per column from `md_region_peaks`; `keyDown` (Space), `scrollWheel` (scroll; Command = zoom), `magnify` (pinch) and mouse clicks (ruler = seek, lane = select) are AppKit. |
| `packaging/macos/make-apple-app.sh`, `Info-apple.plist.in` | `.app` bundle, ad-hoc signature, `.zip` and `.dmg`. |

## Building
```
swift build -c release          # needs Xcode 15+ (or its command line tools)
swift run MiniDAW
bash packaging/macos/make-apple-app.sh dist 0.13
```

## What to check first on a Mac
1. `swift build`: the C++ target compiles `src/platform/*.cpp` (`AudioWasapi.cpp` has the silent stubs only for platforms that are neither Windows, Linux nor Apple, so it compiles to nothing here). Missing frameworks go into `linkerSettings` in `Package.swift`.
2. Sound: does `AudioCoreAudio.cpp` open the default output, and what does the status line in the window say? Try the buffer sizes in Settings.
3. Does the Metal view show the lanes and does the playhead move? `view.isPaused = true` with `setNeedsDisplay` from `updateNSView`: the engine's 30 Hz polling triggers redraws.
4. Import audio (File > Import Audio), open and save a `.mdaw` project from the Qt or Vulkan version: the file format is the same.

## Not done
Recording, MIDI input, a piano roll and step sequencer, effects and instrument editing, automation, VST3 / Audio Units hosting, the browser with loops, translations. The Qt version for macOS has more of the program today.
