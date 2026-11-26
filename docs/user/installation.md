# Installation

## Installer (recommended, Native version)
1. Download `MiniDAW-<version>-setup.exe` from the release page and run it.
2. Choose how to install: for **your account only** (no administrator rights needed) or for **all users**.
3. Optional items
   - desktop shortcut
   - association of `.mdaw` project files (double-click to open)
   - a folder for your own plug-ins (`%LOCALAPPDATA%\MiniDAW\plugins`)
4. When the installer finishes, start **MiniDAW** from the Start menu.

If an older Qt version is installed, the same installer **upgrades it in place** and removes the Qt files that are no longer needed.

## The Vulkan version has an installer too
`MiniDAW-Vulkan-<version>-setup.exe` installs the Vulkan version (`MiniDAWVulkan.exe`) as **MiniDAW Vulkan**, in its own folder and with its own Start menu entry, so it can sit next to the
Native version. Associating `.mdaw` files with it is off by default because the Native version may already use them. Both versions open the same projects.

## Portable editions (no installation)
| Download | Contents |
| --- | --- |
| `MiniDAW-windows-x64-portable.zip` | Native version: `MiniDAW.exe` |
| `MiniDAW-Vulkan-windows-x64-portable.zip` | Vulkan version: `MiniDAWVulkan.exe` and its `shaders` folder |
| `MiniDAW-Qt-windows-x64-portable.zip` | Qt version: `MiniDAWQt.exe` |

Unzip into any folder (a USB stick works too) and run the program. In the Native and Vulkan editions the file **`MiniDAW.portable`** sits next to the program: it switches on
**portable mode**. Settings, autosaves and your own plug-ins are then kept in the **`data`** folder beside the program, so nothing is written to the computer and you can
carry everything with you. Delete `MiniDAW.portable` to use `%LOCALAPPDATA%\MiniDAW` again. The status bar of the Vulkan version shows "Portable" when the mode is on.

## Linux (Ubuntu, Debian and others)
Two versions are built for Linux: the **Vulkan** version (`minidaw-vulkan`, the main one) and the **Qt** version (`minidaw-qt`). Both open the same projects and use the same engine.

| Download | What it is |
| --- | --- |
| `minidaw-vulkan_<version>_amd64.deb`, `minidaw-qt_<version>_amd64.deb` | Installer for Debian, Ubuntu and their relatives: `sudo apt install ./minidaw-vulkan_<version>_amd64.deb` (apt fetches the libraries it needs). Start it from the menu or with `minidaw-vulkan` / `minidaw-qt`. Remove it with `sudo apt remove minidaw-vulkan`. |
| `MiniDAW-<version>-vulkan-x86_64.AppImage`, `MiniDAW-<version>-qt-x86_64.AppImage` | One file for most distributions, nothing to install: `chmod +x` it and run it (double-click in the file manager). The libraries are inside; sound, the graphics driver and the fonts come from the system. Needs FUSE (`libfuse2`), or run it with `--appimage-extract-and-run`. |
| `MiniDAW-<version>-vulkan-linux-x86_64-portable.tar.gz`, `MiniDAW-<version>-qt-linux-x86_64-portable.tar.gz` | Portable folder: unpack anywhere and run `./minidaw-vulkan` or `./minidaw-qt`. The file **`MiniDAW.portable`** next to the program keeps settings and autosaves in the `data` folder beside it. |

What the system provides: sound through **ALSA** (PipeWire and PulseAudio offer ALSA devices, so they work too), for the Vulkan version a **Vulkan driver** for your graphics card (`mesa-vulkan-drivers`, or the NVIDIA driver), **X11** (Wayland desktops run it through XWayland), a **TrueType font** (`fonts-dejavu-core`), and **zenity** or **kdialog** for the file dialogs (`sudo apt install zenity`).
The Vulkan version reads text from TrueType fonts: for Korean, Japanese and Chinese install one that has those characters (`fonts-nanum`, `fonts-wqy-microhei` or `fonts-droid-fallback`; the "Noto Sans CJK" files are OpenType/CFF and cannot be used).

**What is not there yet on Linux (Vulkan version):** typing with an input method (Korean, Japanese, Chinese: use the Qt version for that), dragging files into the window (use **File > Import** instead) and VST3 plug-ins. The Qt version has the input method.

## macOS
Two versions are built for macOS (macOS 13 or newer, Apple silicon and Intel):

| Download | What it is |
| --- | --- |
| `MiniDAW-<version>-apple-macos-universal.dmg` / `-portable.zip` | The **Apple version**: SwiftUI windows, a Metal timeline, Core Audio. Open the `.dmg` and drag MiniDAW to Applications; or unzip the portable `.zip` anywhere. |
| `MiniDAW-<version>-qt-macos-<arch>.dmg` / `-portable.zip` | The **Qt version** (the full interface of the Qt version, with Qt inside the app). |

The apps are not signed with an Apple developer certificate: the first time, **right-click the app and choose Open** (or allow it in System Settings > Privacy & Security). Both macOS versions were written without a Mac at hand and have not been tried on one yet: see [Troubleshooting](troubleshooting.md) if something does not work, and please report it.

## System requirements
- Windows 10 or 11 (64-bit)
- An audio device for playback (the built-in sound device is fine); a microphone or audio interface for recording
- Vulkan version only: a graphics card or integrated GPU with a Vulkan 1.0 driver (all graphics drivers since about 2017 include one). If Vulkan is not available the program says so and offers to start the Native version.

## Uninstall
Settings > Apps > MiniDAW > Uninstall. Your settings, autosaves and your own plug-ins stay in `%LOCALAPPDATA%\MiniDAW`; delete that folder to remove them completely.
