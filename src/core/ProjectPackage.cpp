// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// Session: projects that carry their files - Save Project as Package, Collect Files, Back Up Project, missing files, unused files (v0.15).
#include <algorithm>
#include <cctype>
#include <set>

#include "AudioIO.h"
#include "FileTypes.h"
#include "Files.h"
#include "Internal.h"
#include "Session.h"
#include "Zip.h"

namespace core {

namespace {

std::string lowered(std::string s) { for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c))); return s; }

/// Paths are compared as they are written, except that Windows does not tell upper from lower case.
std::string pathKey(const std::string& p) {
    std::string a = absolutePath(p);
#ifdef _WIN32
    a = lowered(a);
#endif
    return a;
}

bool hasComponent(const std::string& path, const char* name) {
    const std::string want = lowered(name);
    std::string comp;
    const std::string p = toUtf8(toPath(path));
    for (size_t i = 0; i <= p.size(); ++i) {
        if (i == p.size() || p[i] == '/') { if (lowered(comp) == want) return true; comp.clear(); }
        else comp += p[i];
    }
    return false;
}

/// Which folder of a package an audio file belongs to: Samples for loops from the library, Bounces for bounced tracks, else Audio.
const char* packageFolderOf(const std::string& existingPath, const std::string& name) {
    if (!existingPath.empty()) {
        if (hasComponent(existingPath, "Bounces")) return "Bounces";
        if (hasComponent(existingPath, "Samples") || hasComponent(existingPath, "loops")) return "Samples";
        return "Audio";
    }
    return name.find("(Bounce)") != std::string::npos ? "Bounces" : "Audio";
}

std::string safeFileName(std::string s) {
    for (char& c : s) if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') c = '_';
    while (!s.empty() && (s.back() == ' ' || s.back() == '.')) s.pop_back();
    return s.empty() ? std::string("audio") : s;
}

struct Item {
    const AudioData* data = nullptr;       ///< loaded audio (may have no file yet)
    std::string path;                      ///< its file, or the file a region still waits for ("" for a recording without a file)
    std::string name;
    const char* folder = "Audio";
    std::string dest;                      ///< absolute destination (a package) or the name inside the archive (a backup)
    bool exists = false;
};

}  // namespace

/// The files that the project uses, one item for each file or recording, with the place they get in the package.
static std::vector<Item> planPackage(const std::vector<Track>& tracks, const std::string& root, const std::string& prefix) {
    std::vector<Item> items;
    std::map<std::string, size_t> byKey;
    std::map<const AudioData*, size_t> byData;
    std::set<std::string> taken;                    // destination names (lower case) already used
    for (const Track& t : tracks)
        for (const Region& r : t.regions) {
            if (r.midi) continue;
            const std::shared_ptr<const AudioData> src = r.source ? r.source : r.audio;
            if (!src && r.pendingPath.empty()) continue;
            Item it;
            it.data = src.get();
            it.path = src ? src->path : r.pendingPath;
            it.name = src ? src->name : baseName(r.pendingPath);
            if (src) { if (byData.count(src.get())) continue; }
            else if (byKey.count(pathKey(it.path))) continue;
            if (src && !it.path.empty() && byKey.count(pathKey(it.path))) { byData[src.get()] = byKey[pathKey(it.path)]; continue; }   // another copy of the same file
            it.exists = !it.path.empty() && fileExists(it.path);
            it.folder = packageFolderOf(it.path, it.name);
            const std::string file = it.path.empty() ? safeFileName(it.name) + ".wav" : toUtf8(toPath(it.path).filename());
            std::string stem = toUtf8(toPath(file).stem()), ext = toUtf8(toPath(file).extension());
            std::string cand = std::string(it.folder) + "/" + stem + ext;
            for (int n = 2; taken.count(lowered(cand)); ++n) cand = std::string(it.folder) + "/" + stem + "_" + std::to_string(n) + ext;
            taken.insert(lowered(cand));
            it.dest = (prefix.empty() ? root : prefix) + "/" + cand;
            items.push_back(it);
            if (src) byData[src.get()] = items.size() - 1;
            if (!it.path.empty()) byKey[pathKey(it.path)] = items.size() - 1;
        }
    return items;
}

static bool sameFile(const std::string& a, const std::string& b) { return pathKey(a) == pathKey(b); }

bool Session::saveProjectAsPackage(const std::string& folder, const std::string& name, PackageReport& report, std::string* error) {
    report = PackageReport{};
    const std::string safe = safeFileName(name);
    const std::string pkg = absolutePath(folder) + "/" + safe;
    if (fileExists(pkg + "/" + safe + ".mdaw")) { if (error) *error = "A project called \"" + safe + "\" already exists in that folder."; return false; }
    makeDirs(pkg);
    const std::vector<Track> tracks = snapshot();
    std::vector<Item> items = planPackage(tracks, pkg, std::string());
    PackageMap map;
    for (Item& it : items) {
        const std::string target = it.dest;
        makeDirs(parentDir(target));
        bool done = false;
        if (it.exists) {
            if (sameFile(it.path, target)) done = true;                      // already in its place
            else {
                std::error_code ec;
                fs::copy_file(toPath(it.path), toPath(target), fs::copy_options::overwrite_existing, ec);
                if (ec) { if (error) *error = "Cannot copy " + it.path + ": " + ec.message(); return false; }
                ++report.copied;
                std::error_code sz;
                report.bytes += std::uint64_t(fs::file_size(toPath(target), sz));
                done = true;
            }
        } else if (it.data && !it.data->pcm.empty()) {                       // a recording without a file, or a file that was lost but is still in memory
            std::string werr;
            if (!writeWavFile(target, it.data->pcm, &werr)) { if (error) *error = werr; return false; }
            ++report.copied;
            report.bytes += std::uint64_t(it.data->pcm.size()) * 2 + 44;
            done = true;
        }
        if (!done) { report.missing.push_back(it.path); continue; }
        if (std::string(it.folder) == "Samples") ++report.samples;
        else if (std::string(it.folder) == "Bounces") ++report.bounces;
        else ++report.audioFiles;
        if (it.data) map.byData[it.data] = target;
        if (!it.path.empty()) map.byPath[it.path] = target;
    }
    const std::string file = pkg + "/" + safe + ".mdaw";
    if (!writeProject(file, false, error, &map)) return false;
    // the project now belongs to the package: the audio knows its new file, regions that wait for a file wait for the new one
    {
        std::lock_guard<std::mutex> l(m_mutex);
        auto fix = [&](Track& t) {
            for (Region& r : t.regions) {
                if (r.midi) continue;
                const std::shared_ptr<const AudioData> src = r.source ? r.source : r.audio;
                if (src) {   // by the data, or by the file (another region that decoded the same file has its own copy of the data)
                    const auto it = map.byData.find(src.get());
                    if (it != map.byData.end()) src->path = it->second;
                    else { const auto jt = map.byPath.find(src->path); if (jt != map.byPath.end()) src->path = jt->second; }
                }
                if (!r.pendingPath.empty()) { const auto jt = map.byPath.find(r.pendingPath); if (jt != map.byPath.end()) r.pendingPath = jt->second; }
            }
        };
        for (Track& t : m_tracks) fix(t);
        for (UndoState& u : m_undo) for (Track& t : u.tracks) fix(t);
        for (UndoState& u : m_redo) for (Track& t : u.tracks) fix(t);
    }
    m_path = file;
    m_dirty = false;
    clearAutosave();
    report.projectFile = file;
    if (m_hooks.changed) m_hooks.changed(true);
    return true;
}

bool Session::collectFiles(PackageReport& report, std::string* error) {
    report = PackageReport{};
    if (m_path.empty()) { if (error) *error = "Save the project first."; return false; }
    const std::string dir = parentDir(m_path);
    const std::vector<Track> tracks = snapshot();
    std::vector<Item> items = planPackage(tracks, dir, std::string());
    PackageMap map;
    for (Item& it : items) {
        // a file that is already inside the Audio / Samples / Bounces folder of this project stays where it is
        bool inside = false;
        if (it.exists) {
            const std::string rel = relativePath(it.path, dir);
            inside = rel.rfind("Audio/", 0) == 0 || rel.rfind("Samples/", 0) == 0 || rel.rfind("Bounces/", 0) == 0;
        }
        const std::string target = inside ? it.path : it.dest;
        bool done = false;
        if (it.exists) {
            if (!inside) {
                makeDirs(parentDir(target));
                std::error_code ec;
                fs::copy_file(toPath(it.path), toPath(target), fs::copy_options::overwrite_existing, ec);
                if (ec) { if (error) *error = "Cannot copy " + it.path + ": " + ec.message(); return false; }
                ++report.copied;
                std::error_code sz;
                report.bytes += std::uint64_t(fs::file_size(toPath(target), sz));
            }
            done = true;
        } else if (it.data && !it.data->pcm.empty()) {
            makeDirs(parentDir(target));
            std::string werr;
            if (!writeWavFile(target, it.data->pcm, &werr)) { if (error) *error = werr; return false; }
            ++report.copied;
            report.bytes += std::uint64_t(it.data->pcm.size()) * 2 + 44;
            done = true;
        }
        if (!done) { report.missing.push_back(it.path); continue; }
        const std::string folderName = inside ? std::string(packageFolderOf(it.path, it.name)) : std::string(it.folder);
        if (folderName == "Samples") ++report.samples; else if (folderName == "Bounces") ++report.bounces; else ++report.audioFiles;
        if (it.data) map.byData[it.data] = target;
        if (!it.path.empty()) map.byPath[it.path] = target;
    }
    if (!writeProject(m_path, false, error, &map)) return false;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        auto fix = [&](Track& t) {
            for (Region& r : t.regions) {
                if (r.midi) continue;
                const std::shared_ptr<const AudioData> src = r.source ? r.source : r.audio;
                if (src) {   // by the data, or by the file (another region that decoded the same file has its own copy of the data)
                    const auto it = map.byData.find(src.get());
                    if (it != map.byData.end()) src->path = it->second;
                    else { const auto jt = map.byPath.find(src->path); if (jt != map.byPath.end()) src->path = jt->second; }
                }
                if (!r.pendingPath.empty()) { const auto jt = map.byPath.find(r.pendingPath); if (jt != map.byPath.end()) r.pendingPath = jt->second; }
            }
        };
        for (Track& t : m_tracks) fix(t);
        for (UndoState& u : m_undo) for (Track& t : u.tracks) fix(t);
        for (UndoState& u : m_redo) for (Track& t : u.tracks) fix(t);
    }
    m_dirty = false;
    report.projectFile = m_path;
    if (m_hooks.changed) m_hooks.changed(true);
    return true;
}

bool Session::backupProject(const std::string& zipPath, PackageReport& report, std::string* error) {
    report = PackageReport{};
    const std::string name = safeFileName(m_path.empty() ? std::string("Project") : baseName(m_path));
    const std::string tmp = toUtf8(fs::temp_directory_path()) + "/minidaw_backup_" + std::to_string(std::uint64_t(std::chrono::steady_clock::now().time_since_epoch().count()));
    makeDirs(tmp + "/" + name);
    const std::vector<Track> tracks = snapshot();
    std::vector<Item> items = planPackage(tracks, std::string(), name);   // names inside the archive: "<name>/Audio/take.wav"
    PackageMap map;
    std::vector<ZipSource> archive;
    bool ok = true;
    for (Item& it : items) {
        const std::string inArchive = it.dest;                                 // "<name>/Folder/file"
        const std::string local = tmp + "/" + inArchive;
        std::string disk;
        if (it.exists) disk = it.path;
        else if (it.data && !it.data->pcm.empty()) {
            makeDirs(parentDir(local));
            std::string werr;
            if (!writeWavFile(local, it.data->pcm, &werr)) { if (error) *error = werr; ok = false; break; }
            disk = local;
            report.bytes += std::uint64_t(it.data->pcm.size()) * 2 + 44;
        } else { report.missing.push_back(it.path); continue; }
        archive.push_back({inArchive, disk});
        ++report.copied;
        if (std::string(it.folder) == "Samples") ++report.samples; else if (std::string(it.folder) == "Bounces") ++report.bounces; else ++report.audioFiles;
        // the project file refers to it as it will lie after unpacking
        const std::string after = tmp + "/" + inArchive;
        if (it.data) map.byData[it.data] = after;
        if (!it.path.empty()) map.byPath[it.path] = after;
    }
    if (ok) {
        const std::string projectFile = tmp + "/" + name + "/" + name + ".mdaw";
        if (!writeProject(projectFile, true, error, &map)) ok = false;   // (as an "autosave": it changes nothing of this session)
        else {
            // writeProject(autosave = true) keeps absolute paths: rewrite them relative to the project folder
            std::string text;
            if (!readFile(projectFile, text, error)) ok = false;
            else {
                const std::string prefix = tmp + "/" + name + "/";
                for (size_t pos = 0; (pos = text.find(prefix, pos)) != std::string::npos;) text.erase(pos, prefix.size());
                if (!writeFile(projectFile, text, error)) ok = false;
            }
            archive.insert(archive.begin(), {name + "/" + name + ".mdaw", projectFile});
        }
    }
    if (ok) ok = zipCreate(zipPath, archive, error);
    removeTree(tmp);
    if (ok) { report.projectFile = zipPath; std::error_code ec; report.bytes = std::uint64_t(fs::file_size(toPath(zipPath), ec)); }
    return ok;
}

bool Session::restoreBackup(const std::string& zipPath, const std::string& destFolder, std::string* projectFile, std::string* error) {
    std::vector<ZipEntry> list;
    if (!zipList(zipPath, list, error)) return false;
    std::string project;
    for (const ZipEntry& e : list) if (!e.directory && fileExtension(e.name) == ".mdaw") { project = e.name; break; }
    if (project.empty()) { if (error) *error = "This archive has no MiniDAW project."; return false; }
    if (!zipExtract(zipPath, destFolder, error)) return false;
    if (projectFile) *projectFile = absolutePath(destFolder) + "/" + project;
    return true;
}

std::vector<Session::MissingFile> Session::missingFiles() const {
    std::map<std::string, int> count;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        for (const Track& t : m_tracks)
            for (const Region& r : t.regions)
                if (!r.midi && !r.source && !r.audio && !r.pendingPath.empty() && !fileExists(r.pendingPath)) ++count[r.pendingPath];
    }
    std::vector<MissingFile> out;
    for (const auto& kv : count) out.push_back({kv.first, kv.second});
    return out;
}

bool Session::relinkFile(const std::string& oldPath, const std::string& newPath) {
    if (!fileExists(newPath)) return false;
    bool any = false;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        for (Track& t : m_tracks)
            for (Region& r : t.regions)
                if (!r.midi && !r.source && r.pendingPath == oldPath) { r.pendingPath = absolutePath(newPath); any = true; }
        for (UndoState& u : m_undo) for (Track& t : u.tracks) for (Region& r : t.regions) if (!r.midi && !r.source && r.pendingPath == oldPath) r.pendingPath = absolutePath(newPath);
        for (UndoState& u : m_redo) for (Track& t : u.tracks) for (Region& r : t.regions) if (!r.midi && !r.source && r.pendingPath == oldPath) r.pendingPath = absolutePath(newPath);
    }
    if (!any) return false;
    markDirty();
    decodeAndAttach(absolutePath(newPath));
    return true;
}

int Session::relinkMissing(const std::string& searchFolder) {
    const auto missing = missingFiles();
    if (missing.empty()) return 0;
    std::map<std::string, std::vector<std::string>> byName;   // lower case file name -> places
    std::error_code ec;
    for (fs::recursive_directory_iterator it(toPath(searchFolder), fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (!it->is_regular_file(e2)) continue;
        byName[lowered(toUtf8(it->path().filename()))].push_back(toUtf8(it->path()));
    }
    int n = 0;
    for (const MissingFile& m : missing) {
        const auto it = byName.find(lowered(toUtf8(toPath(m.path).filename())));
        if (it == byName.end()) continue;
        // several files with that name: the one whose folder names match the old path best
        std::string best = it->second[0];
        int bestScore = -1;
        for (const std::string& cand : it->second) {
            int score = 0;
            const std::string a = toUtf8(toPath(m.path).parent_path()), b = toUtf8(toPath(cand).parent_path());
            for (size_t i = 1; i <= std::min(a.size(), b.size()) && a[a.size() - i] == b[b.size() - i]; ++i) ++score;
            if (score > bestScore) { bestScore = score; best = cand; }
        }
        if (relinkFile(m.path, best)) ++n;
    }
    return n;
}

std::vector<std::string> Session::unusedFiles() const {
    if (m_path.empty()) return {};
    const std::string dir = parentDir(m_path);
    std::set<std::string> used;
    {
        std::lock_guard<std::mutex> l(m_mutex);
        auto add = [&](const std::vector<Track>& tracks) {
            for (const Track& t : tracks)
                for (const Region& r : t.regions) {
                    if (r.midi) continue;
                    if (r.source && !r.source->path.empty()) used.insert(pathKey(r.source->path));
                    if (r.audio && !r.audio->path.empty()) used.insert(pathKey(r.audio->path));
                    if (!r.pendingPath.empty()) used.insert(pathKey(r.pendingPath));
                }
        };
        add(m_tracks);
        for (const UndoState& u : m_undo) add(u.tracks);     // a file that only the undo history needs is still needed
        for (const UndoState& u : m_redo) add(u.tracks);
    }
    std::vector<std::string> out;
    for (const std::string& sub : {std::string("Audio"), std::string("Samples"), std::string("Bounces"), baseName(m_path) + "_audio"}) {
        std::error_code ec;
        for (fs::recursive_directory_iterator it(toPath(dir + "/" + sub), fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code e2;
            if (!it->is_regular_file(e2)) continue;
            const std::string p = toUtf8(it->path());
            if (!used.count(pathKey(p))) out.push_back(p);
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

int Session::removeUnusedFiles(std::uint64_t* freed) {
    int n = 0;
    std::uint64_t bytes = 0;
    for (const std::string& p : unusedFiles()) {
        std::error_code ec;
        const auto size = fs::file_size(toPath(p), ec);
        if (fs::remove(toPath(p), ec) && !ec) { ++n; bytes += std::uint64_t(size); }
    }
    if (freed) *freed = bytes;
    return n;
}

}  // namespace core
