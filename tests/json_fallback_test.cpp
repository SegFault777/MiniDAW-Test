// Json.cpp built with MINIDAW_JSON_NO_TO_CHARS (the way it is built for macOS 13, where std::to_chars for doubles does not exist):
// the numbers must still read back exactly and be as short as before.
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include "../src/core/Json.h"

using namespace core;
static int fails = 0;
static std::string text(double v) { std::string t = Json(v).dump(); while (!t.empty() && (t.back() == '\n' || t.back() == ' ')) t.pop_back(); return t; }
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

int main() {
    CHECK(text(0.0155) == "0.0155");
    CHECK(text(0.1) == "0.1" && text(1.5) == "1.5" && text(-2.25) == "-2.25" && text(3.0) == "3");
    std::mt19937_64 rng(42);
    std::uniform_real_distribution<double> u(-1e6, 1e6);
    for (int i = 0; i < 20000; ++i) {
        const double v = (i % 3 == 0) ? u(rng) : (i % 3 == 1) ? double(float(u(rng))) / 1000.0 : u(rng) * 1e-9;
        const std::string t = text(v);
        CHECK(std::strtod(t.c_str(), nullptr) == v);
        CHECK(t.size() <= 24);
    }
    CHECK(text(1e-300).size() < 12 && text(1e300).size() < 12);
    std::printf("json fallback fails=%d\n", fails);
    return fails;
}
