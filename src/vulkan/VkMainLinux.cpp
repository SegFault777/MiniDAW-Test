// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// The Vulkan version, Linux shell: an X11 window (xcb), keyboard through xkbcommon, text from the system's TrueType fonts, file dialogs through
// zenity / kdialog when they are installed, sound through ALSA (src/platform/AudioAlsa.cpp). Everything that is not the window is the same code as
// on Windows (Studio, Gui, DrawList, VkRenderer, the engine); VkMain.cpp is the Win32 shell.
//
// Not there yet: typing with an input method (Korean, Japanese, Chinese: XIM / IBus / Fcitx), dragging files into the window (XDND),
// plug-in hosting (VST3), and Wayland as a native window (it runs under XWayland).
#include <execinfo.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/utsname.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <unistd.h>
#include <xcb/xcb.h>
#define explicit explicit_   // xcb/xkb.h has a field called 'explicit', which is a keyword in C++
#include <xcb/xkb.h>
#undef explicit
#include <xkbcommon/xkbcommon-x11.h>
#include <xkbcommon/xkbcommon.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../core/AppPaths.h"
#include "../core/AudioIO.h"
#include "../core/I18n.h"
#include "../core/Session.h"
#include "../platform/Audio.h"
#include "../platform/Decode.h"
#include "../platform/Midi.h"
#include "../platform/Mp3Encode.h"
#include "../platform/PluginHost.h"
#include "Gui.h"
#include "Studio.h"
#include "Text.h"
#include "Theme.h"
#include "TrueType.h"
#include "VkRenderer.h"

#ifndef MINIDAW_VERSION
#define MINIDAW_VERSION "0.14"
#endif

namespace {

using Clock = std::chrono::steady_clock;

// ------------------------------------------------------------------------------------------------------------- small helpers
bool fileExists(const std::string& p) { struct stat st; return ::stat(p.c_str(), &st) == 0; }

bool makeDirs(const std::string& path) {
    std::string cur;
    for (size_t i = 0; i <= path.size(); ++i) {
        if (i == path.size() || path[i] == '/') {
            if (!cur.empty() && !fileExists(cur)) ::mkdir(cur.c_str(), 0755);
        }
        if (i < path.size()) cur.push_back(path[i]);
    }
    return fileExists(path);
}

std::string selfExeDir() {
    char buf[4096];
    const ssize_t n = ::readlink("/proc/self/exe", buf, sizeof buf - 1);
    if (n <= 0) return ".";
    std::string p(buf, size_t(n));
    return p.substr(0, p.find_last_of('/'));
}

std::string envOr(const char* name, const std::string& fallback) {
    const char* v = std::getenv(name);
    return v && *v ? v : fallback;
}

/// Runs a command and returns what it printed on its standard output (one trailing newline removed). Used for the file dialogs and fc-match.
std::string runCapture(const std::string& cmd, int* exitCode = nullptr) {
    FILE* f = ::popen(cmd.c_str(), "r");
    if (!f) { if (exitCode) *exitCode = -1; return {}; }
    std::string out;
    char buf[512];
    while (size_t n = std::fread(buf, 1, sizeof buf, f)) out.append(buf, n);
    const int rc = ::pclose(f);
    if (exitCode) *exitCode = rc;
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return out;
}

bool haveCommand(const std::string& name) {
    const std::string path = envOr("PATH", "/usr/bin:/bin");
    size_t start = 0;
    while (start <= path.size()) {
        size_t end = path.find(':', start);
        if (end == std::string::npos) end = path.size();
        if (end > start && ::access((path.substr(start, end - start) + "/" + name).c_str(), X_OK) == 0) return true;
        start = end + 1;
    }
    return false;
}

std::string shellQuote(const std::string& s) {
    std::string q = "'";
    for (char c : s) { if (c == '\'') q += "'\\''"; else q.push_back(c); }
    return q + "'";
}

// ------------------------------------------------------------------------------------------------------------------- fonts
/// Text from the system's TrueType fonts. fontconfig (fc-match) names the files when it is installed, else a few well-known places are tried.
/// A character that the first font lacks is looked up in the next ones (Korean, Japanese, Chinese). OpenType fonts with CFF outlines
/// (most "Noto Sans CJK" files) cannot be read by the small rasterizer: for those languages a TrueType font such as Nanum Gothic, Droid Sans Fallback
/// or WenQuanYi is needed (the packages depend on fonts-dejavu-core | fonts-noto-core and suggest fonts-nanum).
class TtfFontSource : public vkui::FontSource {
public:
    TtfFontSource() {
        auto add = [&](std::vector<Face>& list, const std::string& path) {
            if (path.empty() || !fileExists(path)) return;
            for (const Face& f : list) if (f.path == path) return;
            std::ifstream in(path, std::ios::binary);
            std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            Face face;
            face.path = path;
            face.font = std::make_unique<vkui::TrueTypeFont>();
            if (face.font->load(std::move(data))) list.push_back(std::move(face));
        };
        const bool fc = haveCommand("fc-match");
        auto match = [&](const std::string& pattern) { return fc ? runCapture("fc-match -f '%{file}' " + shellQuote(pattern) + " 2>/dev/null") : std::string(); };
        // regular: the desktop's sans-serif, then known files
        add(m_regular, match("sans-serif"));
        for (const char* p : {"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
                              "/usr/share/fonts/truetype/ubuntu/Ubuntu-R.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf", "/usr/share/fonts/dejavu/DejaVuSans.ttf",
                              "/usr/share/fonts/liberation/LiberationSans-Regular.ttf", "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf"})
            add(m_regular, p);
        add(m_bold, match("sans-serif:bold"));
        for (const char* p : {"/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf",
                              "/usr/share/fonts/truetype/ubuntu/Ubuntu-B.ttf", "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf", "/usr/share/fonts/dejavu/DejaVuSans-Bold.ttf"})
            add(m_bold, p);
        // fallbacks for the scripts that the first font does not have
        for (const char* lang : {"ko", "ja", "zh-cn", "zh-tw", "ar", "he", "th", "ru", "el"}) {
            add(m_fallback, match(std::string(":lang=") + lang));
        }
        for (const char* p : {"/usr/share/fonts/truetype/nanum/NanumGothic.ttf", "/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf",
                              "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc", "/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc", "/usr/share/fonts/truetype/unifont/unifont.ttf",
                              "/usr/share/fonts/truetype/freefont/FreeSans.ttf", "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"})
            add(m_fallback, p);
        if (m_bold.empty()) m_bold.clear();   // no bold file: the regular one is used for bold text
    }

    bool hasFonts() const { return !m_regular.empty(); }

    /// The font files that were read, for the start-up log.
    std::string describe() const {
        std::string d;
        auto list = [&](const char* what, const std::vector<Face>& faces) { for (const Face& f : faces) d += std::string("  ") + what + ": " + f.path + "\n"; };
        list("regular", m_regular); list("bold", m_bold); list("fallback", m_fallback);
        return d;
    }

    bool rasterize(std::uint32_t cp, bool bold, int px, vkui::GlyphBitmap& out) override {
        if (cp == ' ' || cp == 0xA0) { return spaceOf(bold, px, out); }
        if (const Hit h = find(cp, bold)) return h.font->rasterizeText(h.glyph, px, out) && (out.advance > 0 || true);
        return false;
    }

    float lineHeight(bool bold, int px) override {
        const vkui::TrueTypeFont* f = primary(bold);
        if (!f) return float(px) * 1.3f;
        const float s = float(px) / float(f->unitsPerEm());
        const float h = float(f->ascender() - f->descender() + f->lineGap()) * s;
        return std::ceil(std::max(h, float(px) * 1.1f));
    }

private:
    struct Face { std::string path; std::unique_ptr<vkui::TrueTypeFont> font; };
    struct Hit { const vkui::TrueTypeFont* font = nullptr; int glyph = 0; explicit operator bool() const { return font && glyph > 0; } };

    const vkui::TrueTypeFont* primary(bool bold) const {
        if (bold && !m_bold.empty()) return m_bold.front().font.get();
        return m_regular.empty() ? nullptr : m_regular.front().font.get();
    }

    Hit find(std::uint32_t cp, bool bold) const {
        auto search = [&](const std::vector<Face>& list, Hit& h) {
            for (const Face& f : list) { const int g = f.font->glyphIndex(cp); if (g > 0) { h = {f.font.get(), g}; return true; } }
            return false;
        };
        Hit h;
        if (bold && search(m_bold, h)) return h;
        if (search(m_regular, h)) return h;
        search(m_fallback, h);
        return h;
    }

    bool spaceOf(bool bold, int px, vkui::GlyphBitmap& out) {
        out = vkui::GlyphBitmap();
        const vkui::TrueTypeFont* f = primary(bold);
        const int g = f ? f->glyphIndex(' ') : 0;
        out.advance = f && g > 0 ? float(f->advanceUnits(g)) * float(px) / float(f->unitsPerEm()) : float(px) * 0.3f;
        return true;
    }

    std::vector<Face> m_regular, m_bold, m_fallback;
};

// ------------------------------------------------------------------------------------------------------- errors and crashes
/// Shows a message where the user will see it: a dialog (zenity, kdialog or xmessage), and always the terminal. A program that is started from the
/// menu or the file manager has no terminal, and a window that disappears after a moment tells nothing.
void showError(const std::string& title, const std::string& text) {
    std::fprintf(stderr, "%s\n\n%s\n", title.c_str(), text.c_str());
    if (haveCommand("zenity")) runCapture("zenity --error --no-markup --width=620 --title=" + shellQuote(title) + " --text=" + shellQuote(text) + " 2>/dev/null");
    else if (haveCommand("kdialog")) runCapture("kdialog --error " + shellQuote(text) + " --title " + shellQuote(title) + " 2>/dev/null");
    else if (haveCommand("xmessage")) runCapture("xmessage -center " + shellQuote(title + "\n\n" + text) + " 2>/dev/null");
}

char gCrashPath[1024];

/// Signal handler: writes what it can (async-signal-safe calls only) into the crash file and to the terminal, then lets the signal do its work.
void crashHandler(int sig) {
    void* frames[64];
    const int n = ::backtrace(frames, 64);
    const char* name = sig == SIGSEGV ? "SIGSEGV (invalid memory access)" : sig == SIGABRT ? "SIGABRT (abort, usually an uncaught exception)" : sig == SIGBUS ? "SIGBUS" : sig == SIGFPE ? "SIGFPE" : sig == SIGILL ? "SIGILL (illegal instruction)" : "a signal";
    const char head[] = "MiniDAW (Vulkan) crashed: ";
    const char tail[] = "\nThe functions that were running, innermost first:\n";
    for (int fd : {::open(gCrashPath, O_WRONLY | O_CREAT | O_TRUNC, 0644), 2}) {
        if (fd < 0) continue;
        if (::write(fd, head, sizeof head - 1) < 0) {}
        if (::write(fd, name, std::strlen(name)) < 0) {}
        if (::write(fd, tail, sizeof tail - 1) < 0) {}
        ::backtrace_symbols_fd(frames, n, fd);
        if (fd != 2) ::close(fd);
    }
    ::signal(sig, SIG_DFL);
    ::raise(sig);
}

void installCrashHandlers(const std::string& dataDir) {
    std::snprintf(gCrashPath, sizeof gCrashPath, "%s/vulkan-crash.log", dataDir.c_str());
    for (int sig : {SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL}) ::signal(sig, crashHandler);
    std::set_terminate([] {
        const char* what = "an exception that is not a std::exception";
        std::string text;
        try { if (auto e = std::current_exception()) std::rethrow_exception(e); } catch (const std::exception& ex) { text = ex.what(); what = text.c_str(); } catch (...) {}
        std::fprintf(stderr, "MiniDAW (Vulkan): terminate called after an uncaught exception: %s\n", what);
        std::abort();   // the crash handler writes the backtrace
    });
}

std::string readFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

/// The things that decide whether a Vulkan window can work on this machine.
std::string environmentReport() {
    std::string r;
    auto add = [&](const char* name) { const char* v = std::getenv(name); r += std::string("  ") + name + "=" + (v ? v : "(not set)") + "\n"; };
    utsname u{};
    if (::uname(&u) == 0) r += std::string("  kernel: ") + u.sysname + " " + u.release + " " + u.machine + "\n";
    for (const char* v : {"XDG_SESSION_TYPE", "XDG_CURRENT_DESKTOP", "WAYLAND_DISPLAY", "DISPLAY", "VK_ICD_FILENAMES", "VK_DRIVER_FILES", "VK_LOADER_DEBUG", "APPIMAGE", "APPDIR", "LD_LIBRARY_PATH", "LANG"}) add(v);
    return r;
}

// ------------------------------------------------------------------------------------------------------------------- the app
struct App {
    core::Session session;
    std::shared_ptr<vkui::Fonts> fonts;
    vkui::Gui gui;
    vkui::DrawList dl;
    std::unique_ptr<vkui::Studio> studio;
    std::unique_ptr<vkui::VkRenderer> renderer;
    std::unique_ptr<platform::AudioStream> out, in;
    std::unique_ptr<platform::MidiPort> midi;
    std::map<std::string, std::string> settings;
    std::string settingsPath, dataDir, exeDir;
    int autosaveMinutes = 2;
    float userScale = 1.f, dpiScale = 1.f;
    bool dirty = true, inFrame = false, portable = false, running = true;
    std::string audioStatus;
    Clock::time_point start = Clock::now();

    // X11
    xcb_connection_t* conn = nullptr;
    xcb_screen_t* screen = nullptr;
    xcb_window_t window = 0;
    xcb_atom_t atomProtocols = 0, atomDelete = 0, atomName = 0, atomUtf8 = 0;
    xkb_context* xkbCtx = nullptr;
    xkb_keymap* keymap = nullptr;
    xkb_state* xkbState = nullptr;
    xcb_generic_event_t* pending = nullptr;   // an event that was read ahead (see the key release handling)
    int xkbFirstEvent = 0;
    std::int32_t xkbDevice = -1;
    int width = 1440, height = 900;
    std::map<int, xcb_cursor_t> cursors;
    int shownCursor = -1;
    std::string clipboard;

    // work that other threads hand to the UI thread
    std::mutex jobMutex;
    std::vector<std::function<void()>> jobs;
    int wakeFd = -1;
    std::atomic<int> decoding{0};
};
App* gApp = nullptr;

double nowSeconds(const App& a) { return std::chrono::duration<double>(Clock::now() - a.start).count() + 1.0; }

void wake(App& a) {
    if (a.wakeFd >= 0) { const std::uint64_t one = 1; if (::write(a.wakeFd, &one, sizeof one) < 0) {} }
}

void post(App& a, std::function<void()> fn) {
    { std::lock_guard<std::mutex> l(a.jobMutex); a.jobs.push_back(std::move(fn)); }
    wake(a);
}

// ---- settings (the same simple key=value file as on Windows)
void loadSettings(App& a) {
    std::ifstream in(a.settingsPath);
    std::string line;
    while (std::getline(in, line)) {
        const size_t eq = line.find('=');
        if (eq != std::string::npos && line[0] != '#') a.settings[line.substr(0, eq)] = line.substr(eq + 1);
    }
}

void saveSettings(App& a) {
    makeDirs(a.dataDir);
    std::ofstream out(a.settingsPath, std::ios::trunc);
    out << "# MiniDAW (Vulkan) settings - written by the program, safe to delete\n";
    for (const auto& kv : a.settings) out << kv.first << '=' << kv.second << '\n';
}

void openAudio(App& a) {
    a.out.reset();
    std::string err;
    const std::string id = a.settings.count("output") ? a.settings["output"] : std::string();
    const int buffer = a.settings.count("buffer") ? std::max(64, std::atoi(a.settings["buffer"].c_str())) : 256;
    a.out = platform::openOutput(id, buffer, [&a](std::int16_t* o, int n) { a.session.fillInt16(o, n); }, &err);
    if (!a.out && !id.empty()) a.out = platform::openOutput("", buffer, [&a](std::int16_t* o, int n) { a.session.fillInt16(o, n); }, &err);   // the saved device is gone
    a.audioStatus = a.out ? a.out->status() : "No audio output: " + err;
    if (a.studio) a.studio->message(a.audioStatus);
}

void openMidi(App& a) {
    a.midi.reset();
    const std::string want = a.settings.count("midiInput") ? a.settings["midiInput"] : std::string();
    if (want.empty()) return;
    const auto names = platform::midiInputs();
    for (size_t i = 0; i < names.size(); ++i)
        if (names[i] == want) {
            a.midi = platform::openMidiInput(int(i), [&a](int status, int d1, int d2) {
                const int cmd = status & 0xF0;
                const int track = a.studio ? a.studio->selectedTrack() : -1;
                if (track < 0) return;
                if (cmd == 0x90 && d2 > 0) a.session.noteOn(track, d1, d2);
                else if (cmd == 0x80 || (cmd == 0x90 && d2 == 0)) a.session.noteOff(track, d1);
            });
            if (a.midi) return;
            break;
        }
    if (a.studio) a.studio->message("Could not open the MIDI input " + want);
}

void applySettings(App& a) {
    a.autosaveMinutes = a.settings.count("autosave") ? std::max(0, std::atoi(a.settings["autosave"].c_str())) : 2;
    a.userScale = a.settings.count("uiScale") ? std::clamp(float(std::atof(a.settings["uiScale"].c_str())), 0.75f, 2.0f) : 1.f;
    if (a.settings.count("recOffset")) a.session.setRecordingOffsetMs(std::atoi(a.settings["recOffset"].c_str()));
    openAudio(a);
    openMidi(a);
    a.dirty = true;
}

// ---- dialogs through zenity or kdialog
std::string fileDialog(const std::string& title, const std::string& filter, bool save) {
    const size_t bar = filter.find('|');
    const std::string name = bar == std::string::npos ? "" : filter.substr(0, bar);
    std::string patterns = bar == std::string::npos ? "" : filter.substr(bar + 1);
    std::replace(patterns.begin(), patterns.end(), ';', ' ');
    if (haveCommand("zenity")) {
        std::string cmd = "zenity --file-selection --title=" + shellQuote(title);
        if (save) cmd += " --save --confirm-overwrite";
        if (!patterns.empty()) cmd += " --file-filter=" + shellQuote(name + " | " + patterns) + " --file-filter='All files | *'";
        int rc = 0;
        const std::string out = runCapture(cmd + " 2>/dev/null", &rc);
        return rc == 0 ? out : std::string();
    }
    if (haveCommand("kdialog")) {
        std::string cmd = std::string("kdialog ") + (save ? "--getsavefilename" : "--getopenfilename") + " . " + shellQuote(patterns.empty() ? "*" : patterns + "|" + name) + " --title " + shellQuote(title);
        int rc = 0;
        const std::string out = runCapture(cmd + " 2>/dev/null", &rc);
        return rc == 0 ? out : std::string();
    }
    if (gApp && gApp->studio) gApp->studio->message("Install zenity (or kdialog) to choose files: sudo apt install zenity");
    return {};
}

std::string folderDialog(const std::string& title) {
    int rc = 0;
    std::string out;
    if (haveCommand("zenity")) out = runCapture("zenity --file-selection --directory --title=" + shellQuote(title) + " 2>/dev/null", &rc);
    else if (haveCommand("kdialog")) out = runCapture("kdialog --getexistingdirectory . --title " + shellQuote(title) + " 2>/dev/null", &rc);
    else return {};
    return rc == 0 ? out : std::string();
}

// ---- clipboard: kept in the program, and mirrored through xclip / wl-clipboard when one of them is installed
std::string clipboardGet(App& a) {
    int rc = 0;
    std::string t;
    if (haveCommand("wl-paste") && std::getenv("WAYLAND_DISPLAY")) t = runCapture("wl-paste --no-newline 2>/dev/null", &rc);
    else if (haveCommand("xclip")) t = runCapture("xclip -selection clipboard -o 2>/dev/null", &rc);
    else return a.clipboard;
    return rc == 0 ? t : a.clipboard;
}

void clipboardSet(App& a, const std::string& s) {
    a.clipboard = s;
    const char* cmd = haveCommand("wl-copy") && std::getenv("WAYLAND_DISPLAY") ? "wl-copy" : haveCommand("xclip") ? "xclip -selection clipboard -i" : nullptr;
    if (!cmd) return;
    if (FILE* f = ::popen((std::string(cmd) + " >/dev/null 2>&1").c_str(), "w")) { std::fwrite(s.data(), 1, s.size(), f); ::pclose(f); }
}

// ------------------------------------------------------------------------------------------------------------------- X11
xcb_atom_t internAtom(xcb_connection_t* c, const char* name) {
    xcb_intern_atom_reply_t* r = xcb_intern_atom_reply(c, xcb_intern_atom(c, 0, uint16_t(std::strlen(name)), name), nullptr);
    const xcb_atom_t a = r ? r->atom : XCB_ATOM_NONE;
    std::free(r);
    return a;
}

void setTitle(App& a, const std::string& t) {
    xcb_change_property(a.conn, XCB_PROP_MODE_REPLACE, a.window, a.atomName, a.atomUtf8, 8, uint32_t(t.size()), t.data());
    xcb_change_property(a.conn, XCB_PROP_MODE_REPLACE, a.window, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8, uint32_t(t.size()), t.data());
    xcb_flush(a.conn);
}

xcb_cursor_t cursorFor(App& a, vkui::Cursor c) {
    // glyph numbers of the standard "cursor" font
    int glyph = 68;   // left_ptr
    switch (c) {
    case vkui::Cursor::Hand: glyph = 60; break;
    case vkui::Cursor::ResizeH: glyph = 108; break;
    case vkui::Cursor::ResizeV: glyph = 116; break;
    case vkui::Cursor::IBeam: glyph = 152; break;
    case vkui::Cursor::Cross: glyph = 34; break;
    case vkui::Cursor::Move: glyph = 52; break;
    case vkui::Cursor::Pencil: glyph = 86; break;
    case vkui::Cursor::Scissors: glyph = 34; break;
    case vkui::Cursor::Eraser: glyph = 40; break;
    case vkui::Cursor::NotAllowed: glyph = 0; break;
    default: break;
    }
    auto it = a.cursors.find(glyph);
    if (it != a.cursors.end()) return it->second;
    const xcb_font_t font = xcb_generate_id(a.conn);
    xcb_open_font(a.conn, font, 6, "cursor");
    const xcb_cursor_t cur = xcb_generate_id(a.conn);
    xcb_create_glyph_cursor(a.conn, cur, font, font, uint16_t(glyph), uint16_t(glyph + 1), 0, 0, 0, 0xffff, 0xffff, 0xffff);
    xcb_close_font(a.conn, font);
    a.cursors[glyph] = cur;
    return cur;
}

void applyCursor(App& a) {
    const int want = int(a.gui.cursor());
    if (want == a.shownCursor) return;
    a.shownCursor = want;
    const uint32_t v = cursorFor(a, a.gui.cursor());
    xcb_change_window_attributes(a.conn, a.window, XCB_CW_CURSOR, &v);
    xcb_flush(a.conn);
}

int modsFromState(unsigned state) {
    return ((state & XCB_MOD_MASK_CONTROL) ? vkui::ModCtrl : 0) | ((state & XCB_MOD_MASK_SHIFT) ? vkui::ModShift : 0) | ((state & XCB_MOD_MASK_1) ? vkui::ModAlt : 0);
}

int mapKeysym(xkb_keysym_t sym, bool shift) {
    if (sym >= 'a' && sym <= 'z') return int(sym - 'a' + 'A');
    if ((sym >= 'A' && sym <= 'Z') || (sym >= '0' && sym <= '9')) return int(sym);
    if (sym >= XKB_KEY_F1 && sym <= XKB_KEY_F12) return vkui::KeyF1 + int(sym - XKB_KEY_F1);
    switch (sym) {
    case XKB_KEY_space: return vkui::KeySpace;
    case XKB_KEY_Delete: case XKB_KEY_KP_Delete: return vkui::KeyDelete;
    case XKB_KEY_BackSpace: return vkui::KeyBackspace;
    case XKB_KEY_Left: case XKB_KEY_KP_Left: return vkui::KeyLeft;
    case XKB_KEY_Right: case XKB_KEY_KP_Right: return vkui::KeyRight;
    case XKB_KEY_Up: case XKB_KEY_KP_Up: return vkui::KeyUp;
    case XKB_KEY_Down: case XKB_KEY_KP_Down: return vkui::KeyDown;
    case XKB_KEY_Home: case XKB_KEY_KP_Home: return vkui::KeyHome;
    case XKB_KEY_End: case XKB_KEY_KP_End: return vkui::KeyEnd;
    case XKB_KEY_Prior: case XKB_KEY_KP_Prior: return vkui::KeyPageUp;
    case XKB_KEY_Next: case XKB_KEY_KP_Next: return vkui::KeyPageDown;
    case XKB_KEY_Return: case XKB_KEY_KP_Enter: return vkui::KeyEnter;
    case XKB_KEY_Escape: return vkui::KeyEscape;
    case XKB_KEY_Tab: case XKB_KEY_ISO_Left_Tab: return vkui::KeyTab;
    case XKB_KEY_comma: return ',';
    case XKB_KEY_period: return '.';
    case XKB_KEY_slash: return '/';
    case XKB_KEY_bracketleft: return '[';
    case XKB_KEY_bracketright: return ']';
    case XKB_KEY_plus: case XKB_KEY_KP_Add: return vkui::KeyPlus;
    case XKB_KEY_equal: return shift ? vkui::KeyPlus : '=';
    case XKB_KEY_minus: case XKB_KEY_KP_Subtract: return vkui::KeyMinus;
    default: return 0;
    }
}

bool setupKeyboard(App& a) {
    a.xkbCtx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (!a.xkbCtx) return false;
    uint16_t major = 0, minor = 0;
    uint8_t firstEvent = 0, firstError = 0;
    if (!xkb_x11_setup_xkb_extension(a.conn, 1, 0, XKB_X11_SETUP_XKB_EXTENSION_NO_FLAGS, &major, &minor, &firstEvent, &firstError)) return false;
    a.xkbFirstEvent = firstEvent;
    a.xkbDevice = xkb_x11_get_core_keyboard_device_id(a.conn);
    if (a.xkbDevice < 0) return false;
    a.keymap = xkb_x11_keymap_new_from_device(a.xkbCtx, a.conn, a.xkbDevice, XKB_KEYMAP_COMPILE_NO_FLAGS);
    if (!a.keymap) return false;
    a.xkbState = xkb_x11_state_new_from_device(a.keymap, a.conn, a.xkbDevice);
    return a.xkbState != nullptr;
}

// ------------------------------------------------------------------------------------------------------------------- frames
float uiScale(const App& a) { return std::max(0.75f, a.dpiScale * a.userScale); }

void renderFrame(App& a) {
    if (a.inFrame || !a.renderer || !a.studio || a.width <= 0 || a.height <= 0) return;
    a.inFrame = true;
    const float scale = uiScale(a);
    a.renderer->resize(a.width, a.height);
    for (int pass = 0; pass < 2; ++pass) {   // a second pass only when the glyph atlas had to be cleared
        a.fonts->beginFrame();
        a.dl.begin(float(a.width) / scale, float(a.height) / scale, scale, a.fonts.get());
        const double t = nowSeconds(a);
        a.gui.beginFrame(a.dl, t);
        a.studio->frame(a.gui, t);
        a.gui.endFrame();
        if (!a.fonts->consumeOverflow()) break;
    }
    if (!a.renderer->render(a.dl, *a.fonts, vkui::theme::bg0)) a.dirty = true;   // the swap chain was rebuilt: draw again
    if (a.fonts->takePending()) a.dirty = true;
    applyCursor(a);
    a.inFrame = false;
}

void handleEvent(App& a, xcb_generic_event_t* ev) {
    const uint8_t type = ev->response_type & 0x7f;
    const float sc = uiScale(a);
    auto feedMods = [&](unsigned state) { a.gui.setMods(modsFromState(state)); a.dirty = true; };
    switch (type) {
    case XCB_EXPOSE: a.dirty = true; break;
    case XCB_CONFIGURE_NOTIFY: {
        auto* e = reinterpret_cast<xcb_configure_notify_event_t*>(ev);
        if (e->width != a.width || e->height != a.height) { a.width = e->width; a.height = e->height; a.dirty = true; }
        break;
    }
    case XCB_MOTION_NOTIFY: {
        auto* e = reinterpret_cast<xcb_motion_notify_event_t*>(ev);
        a.gui.onMouseMove(float(e->event_x) / sc, float(e->event_y) / sc);
        feedMods(e->state);
        break;
    }
    case XCB_LEAVE_NOTIFY: a.gui.onMouseLeave(); a.dirty = true; break;
    case XCB_BUTTON_PRESS: {
        auto* e = reinterpret_cast<xcb_button_press_event_t*>(ev);
        a.gui.onMouseMove(float(e->event_x) / sc, float(e->event_y) / sc);
        a.gui.setMods(modsFromState(e->state));
        switch (e->detail) {
        case 1: a.gui.onMouseButton(0, true, nowSeconds(a)); break;
        case 2: a.gui.onMouseButton(2, true); break;
        case 3: a.gui.onMouseButton(1, true, nowSeconds(a)); break;
        case 4: a.gui.onWheel(0, 1.f); break;
        case 5: a.gui.onWheel(0, -1.f); break;
        case 6: a.gui.onWheel(-1.f, 0); break;
        case 7: a.gui.onWheel(1.f, 0); break;
        default: break;
        }
        a.dirty = true;
        break;
    }
    case XCB_BUTTON_RELEASE: {
        auto* e = reinterpret_cast<xcb_button_release_event_t*>(ev);
        a.gui.onMouseMove(float(e->event_x) / sc, float(e->event_y) / sc);
        if (e->detail == 1) a.gui.onMouseButton(0, false);
        else if (e->detail == 2) a.gui.onMouseButton(2, false);
        else if (e->detail == 3) a.gui.onMouseButton(1, false);
        feedMods(e->state);
        break;
    }
    case XCB_KEY_PRESS: case XCB_KEY_RELEASE: {
        auto* e = reinterpret_cast<xcb_key_press_event_t*>(ev);
        const xkb_keycode_t code = e->detail;
        bool isPress = type == XCB_KEY_PRESS, repeat = false;
        // X11 reports auto-repeat as a release followed by a press with the same time stamp: that release is not a real one
        if (!isPress) {
            if (xcb_generic_event_t* next = xcb_poll_for_queued_event(a.conn)) {
                bool same = false;
                if ((next->response_type & 0x7f) == XCB_KEY_PRESS) {
                    auto* n = reinterpret_cast<xcb_key_press_event_t*>(next);
                    same = n->detail == e->detail && n->time == e->time;
                }
                if (same) { std::free(next); isPress = true; repeat = true; }   // handle it as a repeated press
                else a.pending = next;                                          // anything else: handled right after this release
            }
        }
        const bool press = isPress;
        const int mods = modsFromState(e->state);
        const xkb_keysym_t sym = xkb_state_key_get_one_sym(a.xkbState, code);
        const int k = mapKeysym(sym, (e->state & XCB_MOD_MASK_SHIFT) != 0);
        a.gui.setMods(mods);
        if (k) a.gui.onKey(k, mods, press, repeat);
        if (press && !(mods & vkui::ModCtrl) && !(mods & vkui::ModAlt)) {
            char buf[16] = {};
            const int n = xkb_state_key_get_utf8(a.xkbState, code, buf, sizeof buf);
            if (n > 0 && static_cast<unsigned char>(buf[0]) >= 32 && static_cast<unsigned char>(buf[0]) != 127) a.gui.onText(std::string(buf, size_t(n)));
        }
        a.dirty = true;
        break;
    }
    case XCB_FOCUS_OUT: a.gui.setMods(0); break;
    case XCB_CLIENT_MESSAGE: {
        auto* e = reinterpret_cast<xcb_client_message_event_t*>(ev);
        if (e->type == a.atomProtocols && e->data.data32[0] == a.atomDelete) {
            if (a.session.isDirty() && a.studio) { a.studio->runCommand("Quit"); a.dirty = true; }   // the unsaved-changes question is the program's own dialog
            else a.running = false;
        }
        break;
    }
    default:
        if (a.xkbFirstEvent && type == a.xkbFirstEvent) {   // the keyboard layout or the modifier state changed
            const auto* any = reinterpret_cast<const xcb_xkb_state_notify_event_t*>(ev);
            if (any->xkbType == XCB_XKB_STATE_NOTIFY) {
                xkb_state_update_mask(a.xkbState, any->baseMods, any->latchedMods, any->lockedMods, uint32_t(any->baseGroup), uint32_t(any->latchedGroup), uint32_t(any->lockedGroup));
            } else if (any->xkbType == XCB_XKB_NEW_KEYBOARD_NOTIFY || any->xkbType == XCB_XKB_MAP_NOTIFY) {
                if (xkb_keymap* km = xkb_x11_keymap_new_from_device(a.xkbCtx, a.conn, a.xkbDevice, XKB_KEYMAP_COMPILE_NO_FLAGS)) {
                    if (xkb_state* st = xkb_x11_state_new_from_device(km, a.conn, a.xkbDevice)) {
                        xkb_state_unref(a.xkbState); xkb_keymap_unref(a.keymap);
                        a.keymap = km; a.xkbState = st;
                    } else xkb_keymap_unref(km);
                }
            }
        }
        break;
    }
}

}  // namespace

int main(int argc, char** argv) {
    bool diagnose = false;
    std::string fileArg;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--version") { std::printf("MiniDAW (Vulkan) %s\n", MINIDAW_VERSION); return 0; }
        if (a == "--help" || a == "-h") {
            std::printf("MiniDAW (Vulkan) %s\nUsage: minidaw-vulkan [--diagnose] [project or audio file]\n  --diagnose  open the window, print what Vulkan, the fonts and the session look like, and quit\n"
                        "  The start-up log is kept in the data folder (vulkan-startup.log); MINIDAW_SCALE sets the interface scale on a HiDPI screen.\n", MINIDAW_VERSION);
            return 0;
        }
        if (a == "--diagnose") diagnose = true;
        else if (a.rfind("--", 0) != 0 && fileArg.empty()) fileArg = a;
    }
    App app;
    gApp = &app;
    app.exeDir = selfExeDir();
    const std::string home = envOr("HOME", "/tmp");
    const core::AppPaths paths = core::resolveAppPaths(app.exeDir, envOr("XDG_DATA_HOME", home + "/.local/share"), fileExists, '/');
    app.dataDir = paths.dataDir;   // "<program folder>/data" in a portable copy, else ~/.local/share/MiniDAW
    app.portable = paths.portable;
    makeDirs(app.dataDir);
    installCrashHandlers(app.dataDir);
    {   // the last run crashed: say so, once, and keep the file for a bug report
        const std::string crash = readFile(gCrashPath);
        if (!crash.empty()) {
            std::rename(gCrashPath, (std::string(gCrashPath) + ".old").c_str());
            showError("MiniDAW (Vulkan) crashed the last time", crash + "\n(Saved as " + gCrashPath + ".old. Please send it with the start-up log: " + app.dataDir + "/vulkan-startup.log)");
        }
    }
    app.settingsPath = app.dataDir + "/vulkan-settings.ini";
    loadSettings(app);
    if (!fileExists(app.settingsPath)) saveSettings(app);

    // fonts
    auto source = std::make_unique<TtfFontSource>();
    const std::string fontReport = source->describe();
    if (!source->hasFonts()) {
        showError("MiniDAW (Vulkan) cannot start", "No TrueType font was found. Install one (Arch: sudo pacman -S ttf-dejavu, Debian / Ubuntu: sudo apt install fonts-dejavu-core), or use the Qt version.");
        return 1;
    }
    app.fonts = std::make_shared<vkui::Fonts>(std::move(source));
    app.fonts->setFrameBudgetMs(8);

    // language
    std::shared_ptr<core::TranslationTable> table;
    {
        const auto languages = core::findLanguages(app.exeDir + "/translations");
        std::string code = app.settings.count("language") ? app.settings["language"] : "auto";
        if (code == "auto") {
            std::string l = envOr("LC_ALL", envOr("LC_MESSAGES", envOr("LANG", "en_US")));
            l = l.substr(0, l.find('.'));
            code = core::pickLanguage(languages, l);
        }
        for (const auto& lang : languages)
            if (lang.code == code) {
                auto t = std::make_shared<core::TranslationTable>();
                if (t->load(lang.path)) { table = t; app.session.setTranslations(t); }
            }
    }

    app.wakeFd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);

    core::Session::Hooks hooks;
    hooks.changed = [&app](bool) { if (app.studio) app.studio->invalidate(); wake(app); };
    hooks.message = [&app](const std::string& s) { if (app.studio) app.studio->message(s); };
    hooks.encodeMp3 = [](const std::vector<float>& pcm, int rate, int kbps, const std::string& path, std::string* err) { return platform::encodeMp3(pcm, rate, kbps, path, err); };
    hooks.decode = [&app](const std::string& path, core::Session::DecodeDone done) {
        ++app.decoding;
        std::thread([&app, path, done = std::move(done)]() mutable {
            auto data = std::make_shared<core::AudioData>();
            const size_t slash = path.find_last_of('/');
            data->path = path;
            const size_t from = slash == std::string::npos ? 0 : slash + 1;
            data->name = path.substr(from, path.find_last_of('.') > from ? path.find_last_of('.') - from : std::string::npos);
            std::string err;
            const bool ok = platform::decodeFile(path, data->pcm, &err) && data->frames() > 0;
            if (ok) core::computePeaks(*data);
            post(app, [done = std::move(done), ok, data, err]() mutable { done(ok ? data : nullptr, ok ? std::string() : (err.empty() ? "Could not decode " + data->name : err)); });
            --app.decoding;
        }).detach();
    };
    hooks.startInput = [&app] {
        std::string e;
        app.in = platform::openInput("", [&app](const float* st, int n) { app.session.pushRecorded(std::vector<float>(st, st + size_t(n) * 2)); }, &e);
        if (!app.in && app.studio) app.studio->message("Could not open the microphone: " + e);
    };
    hooks.stopInput = [&app] { app.in.reset(); };
    hooks.makeEffect = [](const std::string& id) -> std::shared_ptr<dsp::Effect> { return platform::createNativePlugin(id); };
    app.session.setHooks(std::move(hooks));

    vkui::Host host;
    host.fileDialog = [](const std::string& t, const std::string& f, bool save) { return fileDialog(t, f, save); };
    host.folderDialog = [](const std::string& t) { return folderDialog(t); };
    host.quit = [&app] { app.running = false; wake(app); };
    host.setTitle = [&app](const std::string& t) { if (app.conn) setTitle(app, t); };
    host.loopFolder = app.settings.count("loops") && !app.settings["loops"].empty() ? app.settings["loops"] : app.exeDir + "/loops";
    host.settings = app.settings;
    host.dataDir = app.dataDir;
    host.iconFontDirs = {app.exeDir + "/fonts", app.dataDir + "/fonts"};
    host.portable = app.portable;
    struct DeviceCache {   // read in the background: listing devices can block for seconds
        std::mutex m;
        std::vector<std::pair<std::string, std::string>> outs, ins;
        std::vector<std::string> midis;
        bool ready = false;
        std::atomic<bool> busy{false};
    };
    auto devices = std::make_shared<DeviceCache>();
    host.refreshDevices = [devices] {
        if (devices->busy.exchange(true)) return;
        std::thread([devices] {
            std::vector<std::pair<std::string, std::string>> o, i;
            for (const auto& d : platform::audioOutputs()) o.emplace_back(d.id, d.name);
            for (const auto& d : platform::audioInputs()) i.emplace_back(d.id, d.name);
            std::vector<std::string> mi = platform::midiInputs();
            { std::lock_guard<std::mutex> l(devices->m); devices->outs = std::move(o); devices->ins = std::move(i); devices->midis = std::move(mi); devices->ready = true; }
            devices->busy = false;
        }).detach();
    };
    host.devicesReady = [devices] { std::lock_guard<std::mutex> l(devices->m); return devices->ready; };
    host.audioDevices = [devices](bool input) { std::lock_guard<std::mutex> l(devices->m); return input ? devices->ins : devices->outs; };
    host.midiDevices = [devices] { std::lock_guard<std::mutex> l(devices->m); return devices->midis; };
    host.refreshDevices();
    host.plugins = [] {
        std::vector<vkui::PluginEntry> v;
        for (const auto& p : platform::nativePlugins()) v.push_back({p.id, p.name, p.vendor, false});
        return v;
    };
    host.rescanPlugins = [&app] { platform::scanNativePlugins({app.exeDir + "/plugins", app.dataDir + "/plugins"}); };
    host.languages = [&app] {
        std::vector<std::pair<std::string, std::string>> v;
        for (const auto& l : core::findLanguages(app.exeDir + "/translations")) v.emplace_back(l.code, l.name);
        return v;
    };
    host.storeSettings = [&app](const std::map<std::string, std::string>& s) { for (const auto& kv : s) app.settings[kv.first] = kv.second; saveSettings(app); };
    host.applySettings = [&app](const std::map<std::string, std::string>& s) { app.settings = s; saveSettings(app); applySettings(app); };
    app.studio = std::make_unique<vkui::Studio>(app.session, host);
    if (table) app.studio->setTranslations(table);
    app.gui.clipboardGet = [&app] { return clipboardGet(app); };
    app.gui.clipboardSet = [&app](const std::string& s) { clipboardSet(app, s); };

    // ---- the window
    int screenNum = 0;
    app.conn = xcb_connect(nullptr, &screenNum);
    if (!app.conn || xcb_connection_has_error(app.conn)) {
        showError("MiniDAW (Vulkan) cannot start", "It cannot connect to the X server (DISPLAY is " + std::string(std::getenv("DISPLAY") ? std::getenv("DISPLAY") : "not set") + "). On a Wayland desktop XWayland must be running; the Qt version (minidaw-qt) runs natively on Wayland.");
        return 1;
    }
    {
        const xcb_setup_t* setup = xcb_get_setup(app.conn);
        xcb_screen_iterator_t it = xcb_setup_roots_iterator(setup);
        for (int i = 0; i < screenNum && it.rem; ++i) xcb_screen_next(&it);
        app.screen = it.data;
    }
    if (const char* s = std::getenv("MINIDAW_SCALE")) app.dpiScale = std::clamp(float(std::atof(s)), 0.75f, 4.f);   // set by hand on a HiDPI screen
    else if (app.screen && app.screen->height_in_millimeters > 0) {
        const float dpi = float(app.screen->height_in_pixels) * 25.4f / float(app.screen->height_in_millimeters);
        app.dpiScale = dpi > 130.f ? std::clamp(std::round(dpi / 96.f * 4.f) / 4.f, 1.f, 3.f) : 1.f;
    }
    applySettings(app);   // the scale from the settings (and sound) before the window gets its size
    app.window = xcb_generate_id(app.conn);
    const uint32_t mask = XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK;
    const uint32_t values[] = {app.screen->black_pixel,
                               XCB_EVENT_MASK_EXPOSURE | XCB_EVENT_MASK_STRUCTURE_NOTIFY | XCB_EVENT_MASK_POINTER_MOTION | XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_BUTTON_RELEASE |
                                   XCB_EVENT_MASK_KEY_PRESS | XCB_EVENT_MASK_KEY_RELEASE | XCB_EVENT_MASK_LEAVE_WINDOW | XCB_EVENT_MASK_FOCUS_CHANGE};
    if (const char* w = std::getenv("MINIDAW_WIDTH")) app.width = std::max(640, std::atoi(w));
    if (const char* h = std::getenv("MINIDAW_HEIGHT")) app.height = std::max(400, std::atoi(h));
    app.width = std::min<int>(app.width, app.screen->width_in_pixels);
    app.height = std::min<int>(app.height, app.screen->height_in_pixels);
    xcb_create_window(app.conn, XCB_COPY_FROM_PARENT, app.window, app.screen->root, 0, 0, uint16_t(app.width), uint16_t(app.height), 0, XCB_WINDOW_CLASS_INPUT_OUTPUT,
                      app.screen->root_visual, mask, values);
    app.atomProtocols = internAtom(app.conn, "WM_PROTOCOLS");
    app.atomDelete = internAtom(app.conn, "WM_DELETE_WINDOW");
    app.atomName = internAtom(app.conn, "_NET_WM_NAME");
    app.atomUtf8 = internAtom(app.conn, "UTF8_STRING");
    xcb_change_property(app.conn, XCB_PROP_MODE_REPLACE, app.window, app.atomProtocols, XCB_ATOM_ATOM, 32, 1, &app.atomDelete);
    const char klass[] = "minidaw-vulkan\0MiniDAW";
    xcb_change_property(app.conn, XCB_PROP_MODE_REPLACE, app.window, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, 8, sizeof klass, klass);
    setTitle(app, std::string("MiniDAW ") + MINIDAW_VERSION + " (Vulkan)");
    if (!setupKeyboard(app)) {
        showError("MiniDAW (Vulkan) cannot start", "It cannot read the keyboard layout from the X server (the XKB extension is missing or refused).");
        return 1;
    }
    {   // tell the server which keyboard changes we want to hear about
        const uint16_t events = XCB_XKB_EVENT_TYPE_STATE_NOTIFY | XCB_XKB_EVENT_TYPE_NEW_KEYBOARD_NOTIFY | XCB_XKB_EVENT_TYPE_MAP_NOTIFY;
        const uint16_t mapParts = XCB_XKB_MAP_PART_KEY_TYPES | XCB_XKB_MAP_PART_KEY_SYMS | XCB_XKB_MAP_PART_MODIFIER_MAP | XCB_XKB_MAP_PART_EXPLICIT_COMPONENTS | XCB_XKB_MAP_PART_KEY_ACTIONS |
                                  XCB_XKB_MAP_PART_VIRTUAL_MODS | XCB_XKB_MAP_PART_VIRTUAL_MOD_MAP;
        const xcb_xkb_select_events_details_t details{};
        xcb_xkb_select_events_aux(app.conn, XCB_XKB_ID_USE_CORE_KBD, events, 0, 0, mapParts, mapParts, &details);
    }
    xcb_map_window(app.conn, app.window);
    xcb_flush(app.conn);

    app.renderer = std::make_unique<vkui::VkRenderer>();
    app.renderer->resize(app.width, app.height);
    {
        std::string err;
        const bool ok = app.renderer->init(app.conn, reinterpret_cast<void*>(std::uintptr_t(app.window)), app.exeDir + "/shaders", err);
        // the log of this start: kept in the data folder, so that "the window disappears" can be looked at afterwards
        std::string report = std::string("MiniDAW (Vulkan) ") + MINIDAW_VERSION + (ok ? ": started\n" : ": FAILED to start\n") + environmentReport() + "Vulkan:\n" + app.renderer->diagnostics() +
                             "Fonts:\n" + fontReport + "Window: " + std::to_string(app.width) + "x" + std::to_string(app.height) + ", scale " + std::to_string(uiScale(app)) + "\n";
        if (!ok) report += "Error: " + err + "\n";
        { std::ofstream(app.dataDir + "/vulkan-startup.log", std::ios::trunc) << report; }
        if (!ok) {
            showError("MiniDAW (Vulkan) could not start", err + "\n\nWhat it found:\n" + app.renderer->diagnostics() + "\nThe full log is " + app.dataDir + "/vulkan-startup.log\nThe Qt version (minidaw-qt) does not need Vulkan.");
            return 1;
        }
        if (diagnose) { std::printf("%s", report.c_str()); return 0; }
        if (std::getenv("MINIDAW_LOG")) std::fprintf(stderr, "%s", report.c_str());
        if (std::getenv("MINIDAW_TEST_CRASH")) ::raise(SIGSEGV);   // to try the crash report
    }

    app.session.setAutosaveDir(app.dataDir + "/autosave");
    makeDirs(app.dataDir + "/autosave");
    const std::string lock = app.dataDir + "/autosave/running-vulkan.lock";
    if (fileExists(lock) && app.session.hasAutosave()) {
        std::string e;
        if (app.session.loadProject(app.session.autosavePath(), &e)) { app.session.markRecovered(); app.studio->message("MiniDAW did not close properly last time: restored the autosaved project."); }
    }
    { std::ofstream(lock) << "running"; }
    app.studio->openAny(fileArg);   // a project or an audio file given on the command line
    platform::scanNativePlugins({app.exeDir + "/plugins", app.dataDir + "/plugins"});

    // ---- the main loop: X events, work from other threads, timers, then a frame when something changed
    auto lastAutosave = Clock::now(), lastTick = Clock::now();
    const int xfd = xcb_get_file_descriptor(app.conn);
    while (app.running) {
        for (;;) {
            xcb_generic_event_t* ev = app.pending ? app.pending : xcb_poll_for_event(app.conn);
            app.pending = nullptr;
            if (!ev) break;
            handleEvent(app, ev);
            std::free(ev);
        }
        if (xcb_connection_has_error(app.conn)) break;
        std::vector<std::function<void()>> jobs;
        { std::lock_guard<std::mutex> l(app.jobMutex); jobs.swap(app.jobs); }
        for (auto& j : jobs) { j(); app.dirty = true; }
        const auto now = Clock::now();
        if (app.autosaveMinutes > 0 && now - lastAutosave > std::chrono::minutes(app.autosaveMinutes)) {
            lastAutosave = now;
            if (app.session.isDirty() && !app.session.isRecording()) app.session.autosave();
        }
        if (now - lastTick > std::chrono::milliseconds(250)) {
            lastTick = now;
            if (app.out && app.out->failed()) app.studio->message("Audio device lost - restart MiniDAW");
        }
        if (app.dirty || app.studio->wantsFrame() || app.gui.needsFrame()) {
            app.dirty = false;
            renderFrame(app);
            if (app.studio->quitRequested()) app.running = false;
        } else {
            pollfd fds[2] = {{xfd, POLLIN, 0}, {app.wakeFd, POLLIN, 0}};
            ::poll(fds, 2, 100);
            if (fds[1].revents & POLLIN) { std::uint64_t v; if (::read(app.wakeFd, &v, sizeof v) < 0) {} }
        }
    }

    for (const auto& kv : app.studio->layoutSettings()) app.settings[kv.first] = kv.second;   // remember the layout
    saveSettings(app);
    app.in.reset();
    app.midi.reset();
    app.out.reset();
    app.renderer.reset();
    app.session.clearAutosave();
    ::unlink(lock.c_str());
    for (int i = 0; i < 400 && app.decoding > 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    if (app.xkbState) xkb_state_unref(app.xkbState);
    if (app.keymap) xkb_keymap_unref(app.keymap);
    if (app.xkbCtx) xkb_context_unref(app.xkbCtx);
    xcb_disconnect(app.conn);
    return 0;
}
