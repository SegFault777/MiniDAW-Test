// MiniDAW - a lightweight Logic Pro-inspired digital audio workstation
// Copyright (C) 2026 MiniDAW contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "Zip.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>

#include "Files.h"

namespace core {

namespace {

const std::array<std::uint32_t, 256>& crcTable() {
    static const std::array<std::uint32_t, 256> t = [] {
        std::array<std::uint32_t, 256> a{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            a[i] = c;
        }
        return a;
    }();
    return t;
}

// ------------------------------------------------------------------------------------------------ Deflate: writing

struct BitWriter {
    std::vector<std::uint8_t>& out;
    std::uint32_t acc = 0;
    int bits = 0;
    explicit BitWriter(std::vector<std::uint8_t>& o) : out(o) {}
    void put(std::uint32_t value, int n) {      // least significant bit first
        acc |= value << bits;
        bits += n;
        while (bits >= 8) { out.push_back(std::uint8_t(acc & 0xFF)); acc >>= 8; bits -= 8; }
    }
    void huffman(std::uint32_t code, int n) {   // Huffman codes go most significant bit first
        std::uint32_t r = 0;
        for (int i = 0; i < n; ++i) r |= ((code >> i) & 1u) << (n - 1 - i);
        put(r, n);
    }
    void flush() { if (bits > 0) { out.push_back(std::uint8_t(acc & 0xFF)); acc = 0; bits = 0; } }
};

void fixedLiteral(BitWriter& w, int sym) {      // the fixed code of RFC 1951 3.2.6
    if (sym < 144) w.huffman(0x30 + sym, 8);
    else if (sym < 256) w.huffman(0x190 + (sym - 144), 9);
    else if (sym < 280) w.huffman(sym - 256, 7);
    else w.huffman(0xC0 + (sym - 280), 8);
}

const int kLenBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
const int kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
const int kDistBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
const int kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

// ------------------------------------------------------------------------------------------------ Deflate: reading

struct BitReader {
    const std::uint8_t* p;
    std::size_t n, pos = 0;
    std::uint32_t acc = 0;
    int bits = 0;
    bool bad = false;
    BitReader(const std::uint8_t* d, std::size_t s) : p(d), n(s) {}
    std::uint32_t get(int k) {
        while (bits < k) {
            if (pos >= n) { bad = true; return 0; }
            acc |= std::uint32_t(p[pos++]) << bits;
            bits += 8;
        }
        const std::uint32_t v = acc & ((k == 32) ? 0xFFFFFFFFu : ((1u << k) - 1));
        acc >>= k;
        bits -= k;
        return v;
    }
};

struct Huff {
    std::array<std::uint16_t, 16> count{};
    std::array<std::uint16_t, 288> symbol{};
    bool build(const std::uint8_t* lengths, int n) {
        count.fill(0);
        for (int i = 0; i < n; ++i) ++count[lengths[i]];
        count[0] = 0;
        int left = 1;
        for (int len = 1; len < 16; ++len) { left <<= 1; left -= count[len]; if (left < 0) return false; }
        std::array<std::uint16_t, 16> offs{};
        for (int len = 1; len < 15; ++len) offs[len + 1] = std::uint16_t(offs[len] + count[len]);
        for (int i = 0; i < n; ++i) if (lengths[i]) symbol[offs[lengths[i]]++] = std::uint16_t(i);
        return true;
    }
    int decode(BitReader& br) const {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len < 16; ++len) {
            code |= int(br.get(1));
            if (br.bad) return -1;
            const int c = count[len];
            if (code - c < first) return symbol[size_t(index + (code - first))];
            index += c;
            first += c;
            first <<= 1;
            code <<= 1;
        }
        return -1;
    }
};

bool inflateBlock(BitReader& br, std::vector<std::uint8_t>& out, const Huff& lit, const Huff& dist, std::size_t limit) {
    for (;;) {
        const int sym = lit.decode(br);
        if (sym < 0) return false;
        if (sym < 256) { out.push_back(std::uint8_t(sym)); }
        else if (sym == 256) return true;
        else {
            const int s = sym - 257;
            if (s >= 29) return false;
            const int len = kLenBase[s] + int(br.get(kLenExtra[s]));
            const int ds = dist.decode(br);
            if (ds < 0 || ds >= 30) return false;
            const std::size_t d = std::size_t(kDistBase[ds]) + br.get(kDistExtra[ds]);
            if (br.bad || d > out.size()) return false;
            for (int i = 0; i < len; ++i) out.push_back(out[out.size() - d]);
        }
        if (br.bad || (limit && out.size() > limit)) return false;
    }
}

// ------------------------------------------------------------------------------------------------ the archive

void le16(std::vector<std::uint8_t>& v, std::uint32_t x) { v.push_back(std::uint8_t(x)); v.push_back(std::uint8_t(x >> 8)); }
void le32(std::vector<std::uint8_t>& v, std::uint32_t x) { le16(v, x & 0xFFFF); le16(v, x >> 16); }
std::uint32_t rd16(const std::uint8_t* p) { return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8); }
std::uint32_t rd32(const std::uint8_t* p) { return rd16(p) | (rd16(p + 2) << 16); }

bool fail(std::string* e, const std::string& m) { if (e) *e = m; return false; }

bool fileSize(const std::string& path, std::uint64_t& size) {
    std::error_code ec;
    const auto s = fs::file_size(toPath(path), ec);
    if (ec) return false;
    size = std::uint64_t(s);
    return true;
}

/// Reads a file in pieces: CRC and, when 'out' is given, the whole content.
bool crcOfFile(const std::string& path, std::uint32_t& crc) {
    std::ifstream f(toPath(path), std::ios::binary);
    if (!f) return false;
    std::vector<char> buf(1 << 20);
    crc = 0;
    while (f) {
        f.read(buf.data(), std::streamsize(buf.size()));
        const std::streamsize n = f.gcount();
        if (n > 0) crc = crc32(buf.data(), size_t(n), crc);
    }
    return true;
}

void dosTime(std::uint16_t& time, std::uint16_t& date) { time = 0; date = (1 << 5) | 1 | ((2026 - 1980) << 9); }   // a fixed time: the archives are reproducible

}  // namespace

std::uint32_t crc32(const void* data, std::size_t size, std::uint32_t previous) {
    const auto& t = crcTable();
    std::uint32_t c = ~previous;
    const auto* p = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0; i < size; ++i) c = t[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return ~c;
}

std::vector<std::uint8_t> deflateRaw(const std::uint8_t* data, std::size_t size) {
    std::vector<std::uint8_t> out;
    out.reserve(size / 2 + 64);
    BitWriter w(out);
    w.put(1, 1);   // the last (and only) block
    w.put(1, 2);   // fixed Huffman codes
    constexpr int kHashBits = 15, kWindow = 32768, kMaxChain = 48, kMinMatch = 3, kMaxMatch = 258;
    std::vector<std::int32_t> head(1u << kHashBits, -1), prev(size ? size : 1, -1);
    auto hash = [&](std::size_t i) { return ((std::uint32_t(data[i]) << 10) ^ (std::uint32_t(data[i + 1]) << 5) ^ data[i + 2]) & ((1u << kHashBits) - 1); };
    std::size_t i = 0;
    while (i < size) {
        int bestLen = 0;
        std::size_t bestDist = 0;
        if (i + kMinMatch <= size) {
            const std::uint32_t h = hash(i);
            std::int32_t cand = head[h];
            int chain = 0;
            while (cand >= 0 && i - std::size_t(cand) <= std::size_t(kWindow) && chain++ < kMaxChain) {
                const std::size_t maxLen = std::min<std::size_t>(kMaxMatch, size - i);
                std::size_t l = 0;
                while (l < maxLen && data[std::size_t(cand) + l] == data[i + l]) ++l;
                if (int(l) > bestLen) { bestLen = int(l); bestDist = i - std::size_t(cand); if (l == maxLen) break; }
                cand = prev[std::size_t(cand)];
            }
        }
        if (bestLen >= kMinMatch) {
            int s = 28;
            while (kLenBase[s] > bestLen) --s;
            fixedLiteral(w, 257 + s);
            if (kLenExtra[s]) w.put(std::uint32_t(bestLen - kLenBase[s]), kLenExtra[s]);
            int d = 29;
            while (kDistBase[d] > int(bestDist)) --d;
            w.huffman(std::uint32_t(d), 5);
            if (kDistExtra[d]) w.put(std::uint32_t(int(bestDist) - kDistBase[d]), kDistExtra[d]);
            for (int k = 0; k < bestLen; ++k, ++i)
                if (i + kMinMatch <= size) { const std::uint32_t h = hash(i); prev[i] = head[h]; head[h] = std::int32_t(i); }
        } else {
            fixedLiteral(w, data[i]);
            if (i + kMinMatch <= size) { const std::uint32_t h = hash(i); prev[i] = head[h]; head[h] = std::int32_t(i); }
            ++i;
        }
    }
    fixedLiteral(w, 256);
    w.flush();
    return out;
}

bool inflateRaw(const std::uint8_t* data, std::size_t size, std::size_t expected, std::vector<std::uint8_t>& out) {
    out.clear();
    if (expected) out.reserve(expected);
    BitReader br(data, size);
    const std::size_t limit = expected ? expected : std::size_t(1) << 32;
    int last;
    do {
        last = int(br.get(1));
        const int type = int(br.get(2));
        if (br.bad) return false;
        if (type == 0) {
            br.acc = 0; br.bits = 0;
            if (br.pos + 4 > br.n) return false;
            const std::uint32_t len = rd16(br.p + br.pos), nlen = rd16(br.p + br.pos + 2);
            br.pos += 4;
            if ((len ^ 0xFFFF) != nlen || br.pos + len > br.n) return false;
            out.insert(out.end(), br.p + br.pos, br.p + br.pos + len);
            br.pos += len;
        } else if (type == 1) {
            static const std::pair<Huff, Huff> fixedCodes = [] {   // built once (thread safe)
                std::pair<Huff, Huff> c;
                std::uint8_t l[288];
                for (int i = 0; i < 144; ++i) l[i] = 8;
                for (int i = 144; i < 256; ++i) l[i] = 9;
                for (int i = 256; i < 280; ++i) l[i] = 7;
                for (int i = 280; i < 288; ++i) l[i] = 8;
                c.first.build(l, 288);
                std::uint8_t d[30];
                std::fill(d, d + 30, std::uint8_t(5));
                c.second.build(d, 30);
                return c;
            }();
            const Huff& lit = fixedCodes.first;
            const Huff& dist = fixedCodes.second;
            if (!inflateBlock(br, out, lit, dist, limit)) return false;
        } else if (type == 2) {
            const int nlen = int(br.get(5)) + 257, ndist = int(br.get(5)) + 1, ncode = int(br.get(4)) + 4;
            if (br.bad || nlen > 286 || ndist > 30) return false;
            static const int order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
            std::uint8_t lengths[320] = {};
            for (int i = 0; i < ncode; ++i) lengths[order[i]] = std::uint8_t(br.get(3));
            Huff lencode;
            if (!lencode.build(lengths, 19)) return false;
            std::uint8_t ll[320] = {};
            int idx = 0;
            while (idx < nlen + ndist) {
                const int sym = lencode.decode(br);
                if (sym < 0) return false;
                if (sym < 16) ll[idx++] = std::uint8_t(sym);
                else {
                    int rep, value = 0;
                    if (sym == 16) { if (idx == 0) return false; value = ll[idx - 1]; rep = 3 + int(br.get(2)); }
                    else if (sym == 17) rep = 3 + int(br.get(3));
                    else rep = 11 + int(br.get(7));
                    if (idx + rep > nlen + ndist) return false;
                    while (rep--) ll[idx++] = std::uint8_t(value);
                }
                if (br.bad) return false;
            }
            Huff lit, dist;
            if (!lit.build(ll, nlen) || !dist.build(ll + nlen, ndist)) return false;
            if (!inflateBlock(br, out, lit, dist, limit)) return false;
        } else return false;
        if (limit && out.size() > limit) return false;
    } while (!last);
    return !expected || out.size() == expected;
}

bool zipCreate(const std::string& zipPath, const std::vector<ZipSource>& files, std::string* error) {
    struct Central { std::string name; std::uint32_t crc, csize, usize, offset; std::uint16_t method; };
    std::vector<Central> central;
    std::vector<std::uint8_t> header;
    std::ofstream out(toPath(zipPath), std::ios::binary | std::ios::trunc);
    if (!out) return fail(error, "Cannot write " + zipPath);
    std::uint64_t pos = 0;
    auto write = [&](const void* d, std::size_t n) { out.write(static_cast<const char*>(d), std::streamsize(n)); pos += n; };
    std::uint16_t dt, dd;
    dosTime(dt, dd);
    for (const ZipSource& f : files) {
        std::uint64_t usize64;
        if (!fileSize(f.diskPath, usize64)) return fail(error, "Cannot read " + f.diskPath);
        if (usize64 >= 0xFFFFFFFFull || pos >= 0xFFFFFFF0ull) return fail(error, "A file or the archive is too big for this ZIP writer (4 GiB): " + f.diskPath);
        std::uint32_t crc = 0;
        if (!crcOfFile(f.diskPath, crc)) return fail(error, "Cannot read " + f.diskPath);
        std::vector<std::uint8_t> packed;
        std::uint16_t method = 0;
        const std::uint32_t usize = std::uint32_t(usize64);
        std::string content;
        if (usize > 0 && usize <= (64u << 20)) {                 // up to 64 MB: try to pack it (audio usually does not shrink: then it is stored)
            if (!readFile(f.diskPath, content, error)) return false;
            packed = deflateRaw(reinterpret_cast<const std::uint8_t*>(content.data()), content.size());
            if (packed.size() + packed.size() / 20 < content.size()) method = 8;       // at least 5 % smaller
        }
        const std::uint32_t csize = method == 8 ? std::uint32_t(packed.size()) : usize;
        header.clear();
        le32(header, 0x04034b50); le16(header, 20); le16(header, 0x0800); le16(header, method); le16(header, dt); le16(header, dd);
        le32(header, crc); le32(header, csize); le32(header, usize); le16(header, std::uint32_t(f.name.size())); le16(header, 0);
        const std::uint32_t offset = std::uint32_t(pos);
        write(header.data(), header.size());
        write(f.name.data(), f.name.size());
        if (method == 8) write(packed.data(), packed.size());
        else if (usize > 0) {
            if (!content.empty()) write(content.data(), content.size());
            else {   // a big file: copied in pieces
                std::ifstream in(toPath(f.diskPath), std::ios::binary);
                std::vector<char> buf(1 << 20);
                while (in) { in.read(buf.data(), std::streamsize(buf.size())); if (in.gcount() > 0) write(buf.data(), size_t(in.gcount())); }
            }
        }
        central.push_back({f.name, crc, csize, usize, offset, method});
    }
    const std::uint32_t cdStart = std::uint32_t(pos);
    for (const Central& c : central) {
        header.clear();
        le32(header, 0x02014b50); le16(header, 20); le16(header, 20); le16(header, 0x0800); le16(header, c.method); le16(header, dt); le16(header, dd);
        le32(header, c.crc); le32(header, c.csize); le32(header, c.usize); le16(header, std::uint32_t(c.name.size())); le16(header, 0); le16(header, 0);
        le16(header, 0); le16(header, 0); le32(header, 0); le32(header, c.offset);
        write(header.data(), header.size());
        write(c.name.data(), c.name.size());
    }
    const std::uint32_t cdSize = std::uint32_t(pos) - cdStart;
    header.clear();
    le32(header, 0x06054b50); le16(header, 0); le16(header, 0); le16(header, std::uint32_t(central.size())); le16(header, std::uint32_t(central.size()));
    le32(header, cdSize); le32(header, cdStart); le16(header, 0);
    write(header.data(), header.size());
    out.close();
    if (!out) return fail(error, "Cannot write " + zipPath);
    return true;
}

namespace {
struct CentralRecord { std::string name; std::uint32_t crc, csize, usize, offset; std::uint16_t method; };

bool readCentral(const std::string& zipPath, std::string& data, std::vector<CentralRecord>& recs, std::string* error) {
    if (!readFile(zipPath, data, error)) return false;
    const auto* d = reinterpret_cast<const std::uint8_t*>(data.data());
    if (data.size() < 22) return fail(error, "This is not a ZIP archive.");
    std::size_t eocd = std::string::npos;
    for (std::size_t i = data.size() - 22 + 1; i-- > 0;) if (rd32(d + i) == 0x06054b50) { eocd = i; break; }
    if (eocd == std::string::npos) return fail(error, "This is not a ZIP archive (no end record).");
    const std::uint32_t count = rd16(d + eocd + 10), cdSize = rd32(d + eocd + 12), cdOff = rd32(d + eocd + 16);
    if (std::uint64_t(cdOff) + cdSize > data.size()) return fail(error, "The ZIP archive is damaged.");
    std::size_t p = cdOff;
    for (std::uint32_t i = 0; i < count; ++i) {
        if (p + 46 > data.size() || rd32(d + p) != 0x02014b50) return fail(error, "The ZIP archive is damaged.");
        CentralRecord r;
        r.method = std::uint16_t(rd16(d + p + 10));
        r.crc = rd32(d + p + 16); r.csize = rd32(d + p + 20); r.usize = rd32(d + p + 24);
        const std::uint32_t nl = rd16(d + p + 28), el = rd16(d + p + 30), cl = rd16(d + p + 32);
        r.offset = rd32(d + p + 42);
        if (r.csize == 0xFFFFFFFFu || r.usize == 0xFFFFFFFFu || r.offset == 0xFFFFFFFFu) return fail(error, "ZIP64 archives are not supported.");
        if (p + 46 + nl > data.size()) return fail(error, "The ZIP archive is damaged.");
        r.name.assign(data.data() + p + 46, nl);
        recs.push_back(std::move(r));
        p += 46 + nl + el + cl;
    }
    return true;
}
}  // namespace

bool zipList(const std::string& zipPath, std::vector<ZipEntry>& entries, std::string* error) {
    std::string data;
    std::vector<CentralRecord> recs;
    if (!readCentral(zipPath, data, recs, error)) return false;
    entries.clear();
    for (const CentralRecord& r : recs) {
        ZipEntry e;
        e.name = r.name; e.size = r.usize; e.packed = r.csize; e.crc = r.crc;
        e.directory = !r.name.empty() && r.name.back() == '/';
        entries.push_back(std::move(e));
    }
    return true;
}

bool zipExtract(const std::string& zipPath, const std::string& destDir, std::string* error) {
    std::string data;
    std::vector<CentralRecord> recs;
    if (!readCentral(zipPath, data, recs, error)) return false;
    const auto* d = reinterpret_cast<const std::uint8_t*>(data.data());
    const std::string root = absolutePath(destDir);
    makeDirs(root);
    for (const CentralRecord& r : recs) {
        // a name must stay below the destination: no "..", no drive, no leading slash
        std::string name = r.name;
        std::replace(name.begin(), name.end(), '\\', '/');
        bool bad = name.empty() || name[0] == '/' || (name.size() > 1 && name[1] == ':');
        for (std::size_t s = 0; !bad && s <= name.size();) {
            const std::size_t e = name.find('/', s);
            const std::string part = name.substr(s, e == std::string::npos ? std::string::npos : e - s);
            if (part == "..") bad = true;
            if (e == std::string::npos) break;
            s = e + 1;
        }
        if (bad) return fail(error, "The ZIP archive contains a name that leaves the folder: " + r.name);
        if (name.back() == '/') { makeDirs(root + "/" + name); continue; }
        if (r.offset + 30 > data.size() || rd32(d + r.offset) != 0x04034b50) return fail(error, "The ZIP archive is damaged (" + r.name + ").");
        const std::size_t start = r.offset + 30 + rd16(d + r.offset + 26) + rd16(d + r.offset + 28);
        if (start + std::size_t(r.csize) > data.size()) return fail(error, "The ZIP archive is damaged (" + r.name + ").");
        std::vector<std::uint8_t> raw;
        if (r.method == 0) raw.assign(d + start, d + start + r.csize);
        else if (r.method == 8) { if (!inflateRaw(d + start, r.csize, r.usize, raw)) return fail(error, "A file in the ZIP archive is damaged: " + r.name); }
        else return fail(error, "This ZIP archive uses a compression method that is not supported: " + r.name);
        if (raw.size() != r.usize || crc32(raw.data(), raw.size()) != r.crc) return fail(error, "The checksum of a file in the ZIP archive does not match: " + r.name);
        const std::string target = root + "/" + name;
        makeDirs(parentDir(target));
        if (!writeFile(target, raw.data(), raw.size(), error)) return false;
    }
    return true;
}

}  // namespace core
