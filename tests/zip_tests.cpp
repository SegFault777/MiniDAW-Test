// Tests of the ZIP code (src/core/Zip.cpp): Deflate both ways, archives that other programs can read and archives from other programs.
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>
#include "../src/core/Files.h"
#include "../src/core/Zip.h"

using namespace core;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

static std::string tmp() { const std::string d = "/tmp/minidaw_zip_test"; removeTree(d); makeDirs(d); return d; }

int main() {
    // crc32 of "123456789" is the well known check value
    CHECK(crc32("123456789", 9) == 0xCBF43926u);
    std::mt19937 rng(5);
    // Deflate round trips: empty, tiny, text, random (does not shrink), long runs, a window-sized repeat
    {
        std::vector<std::vector<std::uint8_t>> cases;
        cases.push_back({});
        cases.push_back({'a'});
        std::string text;
        for (int i = 0; i < 3000; ++i) text += "The quick brown fox jumps over the lazy dog " + std::to_string(i % 17) + "\n";
        cases.push_back(std::vector<std::uint8_t>(text.begin(), text.end()));
        std::vector<std::uint8_t> rnd(100000);
        for (auto& b : rnd) b = std::uint8_t(rng());
        cases.push_back(rnd);
        cases.push_back(std::vector<std::uint8_t>(200000, 7));
        std::vector<std::uint8_t> rep(70000);
        for (size_t i = 0; i < rep.size(); ++i) rep[i] = std::uint8_t((i % 40000) * 31 % 251);
        cases.push_back(rep);
        for (const auto& c : cases) {
            const auto z = deflateRaw(c.data(), c.size());
            std::vector<std::uint8_t> back;
            CHECK(inflateRaw(z.data(), z.size(), c.size(), back) && back == c);
            std::vector<std::uint8_t> back2;
            CHECK(inflateRaw(z.data(), z.size(), 0, back2) && back2 == c);
        }
        const auto z = deflateRaw(cases[2].data(), cases[2].size());
        CHECK(z.size() < cases[2].size() / 5);              // text shrinks a lot
        const auto z2 = deflateRaw(cases[4].data(), cases[4].size());
        CHECK(z2.size() < 2000);                            // 200000 equal bytes
        // damaged streams are refused, not crashed on
        for (int k = 0; k < 300; ++k) {
            auto bad = z;
            bad[size_t(rng()) % bad.size()] ^= std::uint8_t(1 + rng() % 255);
            std::vector<std::uint8_t> out;
            inflateRaw(bad.data(), bad.size(), cases[2].size(), out);   // true or false, but no crash
        }
        std::vector<std::uint8_t> out;
        CHECK(!inflateRaw(z.data(), z.size() / 2, cases[2].size(), out));
    }
    // an archive: stored and packed files, a unicode name, an empty file; our reader gives the same bytes back
    const std::string d = tmp();
    {
        std::string text;
        for (int i = 0; i < 5000; ++i) text += "line " + std::to_string(i) + " of a project file\n";
        writeFile(d + "/a.txt", text);
        std::string bin(50000, 0);
        for (auto& c : bin) c = char(rng());
        writeFile(d + "/b.wav", bin);
        writeFile(d + "/empty.dat", std::string());
        writeFile(d + "/\xEA\xB3\xA1.txt", "unicode name");                  // a Korean name
        std::vector<ZipSource> src = {{"Song/a.txt", d + "/a.txt"}, {"Song/Audio/b.wav", d + "/b.wav"}, {"Song/empty.dat", d + "/empty.dat"}, {"Song/\xEA\xB3\xA1.txt", d + "/\xEA\xB3\xA1.txt"}};
        std::string err;
        CHECK(zipCreate(d + "/t.zip", src, &err));
        std::vector<ZipEntry> list;
        CHECK(zipList(d + "/t.zip", list, &err) && list.size() == 4);
        CHECK(list[0].name == "Song/a.txt" && list[0].packed < list[0].size / 3 && list[1].packed == list[1].size);
        CHECK(zipExtract(d + "/t.zip", d + "/out", &err));
        std::string a, b, e, u;
        CHECK(readFile(d + "/out/Song/a.txt", a) && a == text);
        CHECK(readFile(d + "/out/Song/Audio/b.wav", b) && b == bin);
        CHECK(readFile(d + "/out/Song/empty.dat", e) && e.empty());
        CHECK(readFile(d + "/out/Song/\xEA\xB3\xA1.txt", u) && u == "unicode name");
        // a damaged archive is refused (checksum), a missing one too
        std::string raw;
        readFile(d + "/t.zip", raw);
        raw[100] ^= 0x55;
        writeFile(d + "/bad.zip", raw);
        CHECK(!zipExtract(d + "/bad.zip", d + "/out2", &err) && !err.empty());
        CHECK(!zipList(d + "/nothing.zip", list, &err));
        writeFile(d + "/notzip.zip", "this is not an archive at all, it is only text.");
        CHECK(!zipList(d + "/notzip.zip", list, &err));
    }
    // other programs: Python reads our archive and gives us one made with real Deflate (dynamic Huffman codes)
    if (std::system("python3 -c 'import zipfile' >/dev/null 2>&1") == 0) {
        const std::string py = "python3 -c \"import zipfile,sys;z=zipfile.ZipFile('" + d + "/t.zip');assert z.testzip() is None;assert len(z.namelist())==4;print(len(z.read('Song/a.txt')))\" >/dev/null 2>&1";
        CHECK(std::system(py.c_str()) == 0);
        const std::string mk = "python3 -c \"import zipfile,random;random.seed(1);z=zipfile.ZipFile('" + d + "/py.zip','w',zipfile.ZIP_DEFLATED,compresslevel=9);"
                               "z.writestr('x/words.txt',' '.join(random.choice(['alpha','beta','gamma','delta','x'+str(i%50)]) for i in range(60000)));"
                               "z.writestr('x/sub/n.bin',bytes(random.randrange(256) for _ in range(30000)));z.writestr('x/dir/',b'');z.close()\" >/dev/null 2>&1";
        CHECK(std::system(mk.c_str()) == 0);
        std::string err;
        CHECK(zipExtract(d + "/py.zip", d + "/pyout", &err));
        std::string w, n;
        CHECK(readFile(d + "/pyout/x/words.txt", w) && w.size() > 100000 && readFile(d + "/pyout/x/sub/n.bin", n) && n.size() == 30000);
        const std::string cmp = "python3 -c \"import zipfile;z=zipfile.ZipFile('" + d + "/py.zip');assert z.read('x/words.txt')==open('" + d + "/pyout/x/words.txt','rb').read()\" >/dev/null 2>&1";
        CHECK(std::system(cmp.c_str()) == 0);
    } else std::printf("python3 not found: the tests with other programs' archives are skipped\n");
    // a hostile archive (zip slip) is refused
    if (std::system("python3 -c 'import zipfile' >/dev/null 2>&1") == 0) {
        const std::string mk = "python3 -c \"import zipfile;z=zipfile.ZipFile('" + d + "/slip.zip','w');z.writestr('../evil.txt','x');z.close()\" >/dev/null 2>&1";
        CHECK(std::system(mk.c_str()) == 0);
        std::string err;
        CHECK(!zipExtract(d + "/slip.zip", d + "/slipout", &err) && !fileExists(d + "/evil.txt"));
        const std::string mk2 = "python3 -c \"import zipfile;z=zipfile.ZipFile('" + d + "/slip2.zip','w');z.writestr('/abs.txt','x');z.writestr('C:/win.txt','x');z.close()\" >/dev/null 2>&1";
        CHECK(std::system(mk2.c_str()) == 0);
        CHECK(!zipExtract(d + "/slip2.zip", d + "/slipout2", &err));
    }
    std::printf("zip fails=%d\n", fails);
    return fails;
}
