# Linux and macOS

Since v0.13 the engine and two of the user interfaces run outside Windows. This page is the map: what is shared, what is new per platform, how the packages are made.

## What is shared and what is per platform
| Layer | Windows | Linux | macOS |
| --- | --- | --- | --- |
| Engine (`src/core`, `src/dsp`) | same code | same | same |
| Sound (`src/platform`) | `AudioWasapi.cpp` | `AudioAlsa.cpp` | `AudioCoreAudio.cpp` (not tried on a Mac) |
| MIDI in, decoding, MP3 encoding, VST3 | Windows APIs | silent fallbacks (no MIDI input, WAV only, no MP3 export, no VST3) | the same fallbacks |
| Native plug-ins (`PluginHost.cpp`) | `LoadLibrary` | `dlopen` | `dlopen` |
| Qt version (`src/*.cpp`) | built by `build.sh` | CMake, Qt 6.4+ | CMake, Qt 6 |
| Vulkan version | `VkMain.cpp` (Win32 shell) | `VkMainLinux.cpp` (X11 shell) | not built |
| Apple version | - | - | `apple/MiniDAW/*.swift` (Swift Package Manager) |

`VkRenderer.cpp` is the same on Windows and Linux; only the creation of the window surface differs (`vkCreateWin32SurfaceKHR` / `vkCreateXcbSurfaceKHR`, the Vulkan loader is opened with `dlopen`).
`AudioWasapi.cpp` also holds the silent stubs for platforms without a backend: they are compiled when the platform is neither Windows, Linux nor Apple.

## The ALSA backend (`AudioAlsa.cpp`)
- `libasound` is loaded at run time (`dlopen`): no libasound means no system audio and the silent device, never a failure to start. ALSA's configuration errors are silenced (probing a machine without sound prints pages of them).
- `hasSystemAudio()` is true only when "default", "pipewire", "pulse" or "sysdefault" can be opened. PipeWire and PulseAudio offer ALSA devices, so one backend reaches every desktop sound server; the device list is "System default", "pipewire", "pulse" and the `plughw:` devices (which convert the sample rate).
- **Latency:** the buffer is two periods of `bufferFrames / 2` frames (at least 32), sample format S16, 44.1 kHz stereo. The audio thread asks for `SCHED_FIFO` (priority 70; silently skipped when the system does not allow it: give the user the `audio` group / `rtkit` for that) and blocks in `snd_pcm_writei`, so every period is rendered just before the device needs it. An underrun is repaired with `snd_pcm_recover` and the next period is rendered instead of the rest of the old one. `status()` shows the real buffer in milliseconds.
- Tested without hardware against ALSA's `null` device (`platform_tests.cpp`, `testAlsaBackend`). Not measured on real hardware: nobody has recorded a round-trip latency yet.

## The X11 shell of the Vulkan version (`VkMainLinux.cpp`)
It does what `VkMain.cpp` does for Windows, with the same `Studio` / `Gui` / `DrawList` / `VkRenderer`:
- **Window and events:** xcb. `WM_DELETE_WINDOW` runs the `Quit` command, so the unsaved-changes question is the program's own dialog. Mouse buttons 4-7 are the wheel. The scale comes from the screen's DPI (`MINIDAW_SCALE` overrides it); `MINIDAW_WIDTH` / `MINIDAW_HEIGHT` set the window size.
- **Keyboard:** xkbcommon-x11 (the real layout and modifier state); the text of a key comes from `xkb_state_key_get_utf8`. X11 reports auto-repeat as release + press with the same time stamp: the shell turns that pair into a repeated press. `xcb/xkb.h` has a field called `explicit`, which is a C++ keyword: it is included with `#define explicit explicit_`.
- **Text:** `TtfFontSource` reads the system's TrueType fonts with the small rasterizer of the program (`TrueType.cpp`, which gained horizontal metrics, text bearings and `.ttc` support for this). fontconfig's `fc-match` names the files when it is installed, else well-known paths are tried; characters the first font lacks come from fallback fonts per language. OpenType/CFF fonts (Noto Sans CJK) cannot be read. Korean needs a TrueType font such as Nanum Gothic.
- **File dialogs:** `zenity` or `kdialog` through `popen`. **Clipboard:** kept in the program and mirrored through `xclip` or `wl-clipboard` when one is installed.
- **Paths:** `core::resolveAppPaths` with `/` as the separator: `MiniDAW.portable` next to the program means `<program folder>/data`, else `$XDG_DATA_HOME/MiniDAW` (`~/.local/share/MiniDAW`).
- **Loop:** `poll()` on the X connection and an `eventfd` that other threads (decoding, device refresh) use to wake the loop; the glyph budget and the device cache of the Windows shell are used as they are.
- **Diagnostics:** every start writes `vulkan-startup.log` (environment, `VkRenderer::diagnostics()`: loader, instance, each graphics card with its queues and whether they can present to the window, the surface and swap chain, the fonts that were read). A failure to start shows a dialog (zenity, kdialog or xmessage) with the same text, so that a window that vanishes is never silent. Signal handlers (SIGSEGV, SIGABRT ...) and `std::set_terminate` write `vulkan-crash.log` with a backtrace (`-rdynamic`, so the function names survive `strip`); the next start shows it once and renames it to `.old`. `--diagnose` starts the window, prints the log and quits (CI runs it under Xvfb with lavapipe); `MINIDAW_TEST_CRASH=1` raises a SIGSEGV to try the report.
- **Not there yet:** an input method (Korean, Japanese, Chinese: XIM, IBus or Fcitx; the Qt version has it), drag and drop of files (XDND), VST3, MIDI input, native Wayland.
- Tested with `Xvfb` + `mesa-vulkan-drivers` (lavapipe, software Vulkan) and `xdotool`: the window, the command palette, typing, and Korean text. Not tried on a real GPU, on Wayland, or with a high-DPI screen.

## The Qt version outside Windows
Builds as it is (CMake). Portable mode (`MiniDAW.portable`) is implemented in `main.cpp` for Linux by pointing the XDG variables at a `data` folder before Qt starts. On Linux the AppImage bundles Qt together with the platform plug-ins, so input methods work there.

## Packages (`packaging/`)
| Script | Result |
| --- | --- |
| `linux/stage.sh <qt\|vulkan> <build> <dir>` | The program folder shared by every package: the program, `loops`, `translations`, `licenses`, `fonts`, `shaders` (Vulkan), icon, desktop file. Programs look for these next to the executable, found through `/proc/self/exe`. |
| `linux/make-portable.sh` | `.tar.gz` with `MiniDAW.portable` |
| `linux/make-deb.sh` | `.deb` (under `/opt/minidaw-<variant>`, launcher in `/usr/bin`, menu entry, icon; `Depends` and `Recommends` per variant) |
| `linux/make-appimage.sh` (+ `fetch-tools.sh`) | AppImage with `linuxdeploy`, its Qt plug-in and `appimagetool` |
| `macos/make-qt-app.sh` | Qt `MiniDAW.app` (`macdeployqt`, ad-hoc signature) as `.zip` and `.dmg` |
| `macos/make-apple-app.sh` | the Apple `MiniDAW.app` (universal) as `.zip` and `.dmg` |

CI: `.github/workflows/build-unix.yml` (Linux packages for both versions; macOS Qt; macOS Apple). The Windows packages stay in `build.yml`. The macOS parts have never run.

## Latency
What decides the delay: the buffer that the backend asks for (Preferences: 64 to 2048 frames), the sound system and the driver, and whether the audio thread runs on time.
- **The engine** is not the limit: `tests/bench.cpp 64` renders a busy project (15 tracks, 8 of them audio with three effects, 6 synths with 200 notes) in about 0.09 ms per 1.45 ms block on the test machine; `tests/bench.cpp 64 contend` adds a thread that keeps taking `Session::snapshot()` (the user interface does that while something is dragged): no block was late. The occasional long block that the benchmark shows (3 ms) is the operating system's scheduler on a one-core test machine, which is what real-time priority is for.
- **Linux (ALSA)**: two periods of half the asked size, `SCHED_FIFO` when allowed. To get real-time priority without root: add the user to the `audio` group (`/etc/security/limits.d/` with `rtprio 95` and `memlock unlimited`) or run `rtkit`; the status bar shows the buffer in milliseconds. With PipeWire the sound server adds its own quantum (`pw-metadata -n settings 0 clock.force-quantum 64`).
- **macOS (Core Audio)**: the I/O buffer of the default device is asked for `bufferFrames` frames (written without a Mac; not measured).
- **Windows (WASAPI, shared mode, event driven, MMCSS "Pro Audio")**: the shared-mode engine period (about 10 ms) is the floor. Going lower needs `IAudioClient3` low-latency streams, which want the device's own format (no automatic conversion): the engine would have to resample 44.1 kHz to the device rate itself. Not done; it needs Windows hardware to test.
- **Denormals**: `core::DenormalGuard` flushes them to zero while rendering (see `Denormals.h`). The `bench tail` benchmark (echo, reverb and chorus ringing out) showed no difference on the test machine.

## Speed and the benchmark
`tests/bench.cpp` also has `project` (save, load, snapshot and undo times of a 200 000 note project) and `tail` (effects ringing out); `tests/bench_ui.cpp` times one frame of the Vulkan interface. Reference numbers on the one-core test machine: engine 14 to 20 times real time for the stress project, interface frame 0.86 ms, project save 293 ms / load 121 ms at 200 000 notes. Measure before and after: one rewrite of the reverb that looked faster was 35 % slower.
`tests/bench.cpp` renders a busy project (8 audio tracks with three effects, 6 synths with 200 notes, drums) and prints the time per block and a checksum of the output; use the checksum to prove that an optimization did not change the sound. Build line in its first comment. `gprof` (`-pg`) shows where the time goes. The engine is compiled with `-fno-math-errno -fno-trapping-math` outside MSVC.
