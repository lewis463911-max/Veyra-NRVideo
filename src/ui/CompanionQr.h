#pragma once
// A small QR code encoder for the companion's phone address: byte mode, error correction
// level L, versions 1-5 (up to 106 bytes). At level L these versions are a single
// Reed-Solomon block, which keeps it short. ISO/IEC 18004.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <string_view>
#include <vector>

namespace veyra::ui::qr {

struct Code {
    int size = 0;
    std::vector<uint8_t> dark;      // size * size, 1 = dark
    bool at(int x, int y) const { return dark[size_t(y * size + x)] != 0; }
};

namespace detail {
inline uint8_t multiply(uint8_t a, uint8_t b) {
    int product = 0;
    for (int i = 7; i >= 0; --i) product = (product << 1) ^ ((product >> 7) * 0x11D) ^ (((b >> i) & 1) * a);
    return uint8_t(product);
}

inline std::vector<uint8_t> remainder(const std::vector<uint8_t>& data, int degree) {
    std::vector<uint8_t> divisor(size_t(degree), 0);
    divisor.back() = 1;
    uint8_t root = 1;
    for (int i = 0; i < degree; ++i) {
        for (size_t j = 0; j < divisor.size(); ++j) {
            divisor[j] = multiply(divisor[j], root);
            if (j + 1 < divisor.size()) divisor[j] ^= divisor[j + 1];
        }
        root = multiply(root, 2);
    }
    std::vector<uint8_t> out(size_t(degree), 0);
    for (const uint8_t byte : data) {
        const uint8_t factor = byte ^ out.front();
        out.erase(out.begin());
        out.push_back(0);
        for (size_t i = 0; i < out.size(); ++i) out[i] ^= multiply(divisor[i], factor);
    }
    return out;
}

inline bool masked(int mask, int x, int y) {
    switch (mask) {
    case 0: return (x + y) % 2 == 0;
    case 1: return y % 2 == 0;
    case 2: return x % 3 == 0;
    case 3: return (x + y) % 3 == 0;
    case 4: return (x / 3 + y / 2) % 2 == 0;
    case 5: return x * y % 2 + x * y % 3 == 0;
    case 6: return (x * y % 2 + x * y % 3) % 2 == 0;
    default: return ((x + y) % 2 + x * y % 3) % 2 == 0;
    }
}

// Long runs, solid blocks and a dark/light imbalance make a code hard to read.
inline int penalty(const Code& c) {
    int score = 0, dark = 0;
    for (int a = 0; a < c.size; ++a)
        for (int turn = 0; turn < 2; ++turn) {
            int run = 0;
            bool last = false;
            for (int b = 0; b < c.size; ++b) {
                const bool now = turn ? c.at(a, b) : c.at(b, a);
                run = b > 0 && now == last ? run + 1 : 1;
                last = now;
                if (run == 5) score += 3;
                else if (run > 5) ++score;
            }
        }
    for (int y = 0; y < c.size; ++y)
        for (int x = 0; x < c.size; ++x) {
            dark += c.at(x, y);
            if (x + 1 < c.size && y + 1 < c.size && c.at(x, y) == c.at(x + 1, y) && c.at(x, y) == c.at(x, y + 1)
                && c.at(x, y) == c.at(x + 1, y + 1))
                score += 3;
        }
    return score + std::abs(dark * 20 - c.size * c.size * 10) / (c.size * c.size) * 10;
}
} // namespace detail

// Empty (size 0) when the text is too long.
inline Code encode(std::string_view text) {
    constexpr std::array<int, 6> dataBytes{0, 19, 34, 55, 80, 108}, checkBytes{0, 7, 10, 15, 20, 26};
    int version = 1;
    while (version <= 5 && int(text.size()) + 2 > dataBytes[size_t(version)]) ++version;
    if (version > 5) return {};

    // Mode 0100, an 8-bit length, the bytes, then the terminator and padding.
    std::vector<uint8_t> words;
    uint32_t carry = 0b0100;
    words.push_back(uint8_t(carry << 4 | text.size() >> 4));
    carry = uint32_t(text.size() & 15u);
    for (const char ch : text) {
        words.push_back(uint8_t(carry << 4 | uint8_t(ch) >> 4));
        carry = uint8_t(ch) & 15u;
    }
    words.push_back(uint8_t(carry << 4));
    for (uint8_t pad = 0xEC; int(words.size()) < dataBytes[size_t(version)]; pad ^= 0xEC ^ 0x11) words.push_back(pad);
    const auto check = detail::remainder(words, checkBytes[size_t(version)]);
    words.insert(words.end(), check.begin(), check.end());

    Code code;
    code.size = 17 + 4 * version;
    const int n = code.size;
    code.dark.assign(size_t(n * n), 0);
    std::vector<uint8_t> fixed(size_t(n * n), 0);
    const auto set = [&](int x, int y, bool dark) {
        if (x < 0 || y < 0 || x >= n || y >= n) return;
        code.dark[size_t(y * n + x)] = dark;
        fixed[size_t(y * n + x)] = 1;
    };
    for (int i = 0; i < n; ++i) { set(6, i, i % 2 == 0); set(i, 6, i % 2 == 0); }
    const auto finder = [&](int cx, int cy) {
        for (int dy = -4; dy <= 4; ++dy)
            for (int dx = -4; dx <= 4; ++dx) {
                const int ring = std::max(std::abs(dx), std::abs(dy));
                set(cx + dx, cy + dy, ring != 2 && ring != 4);
            }
    };
    finder(3, 3); finder(n - 4, 3); finder(3, n - 4);
    if (version > 1)
        for (int dy = -2; dy <= 2; ++dy)
            for (int dx = -2; dx <= 2; ++dx) set(n - 7 + dx, n - 7 + dy, std::max(std::abs(dx), std::abs(dy)) != 1);
    const auto format = [&](int mask) {
        const int data = 1 << 3 | mask;      // 01 = level L
        int rest = data;
        for (int i = 0; i < 10; ++i) rest = (rest << 1) ^ ((rest >> 9) * 0x537);
        const int bits = (data << 10 | rest) ^ 0x5412;
        const auto bit = [bits](int i) { return (bits >> i & 1) != 0; };
        for (int i = 0; i <= 5; ++i) set(8, i, bit(i));
        set(8, 7, bit(6)); set(8, 8, bit(7)); set(7, 8, bit(8));
        for (int i = 9; i < 15; ++i) set(14 - i, 8, bit(i));
        for (int i = 0; i < 8; ++i) set(n - 1 - i, 8, bit(i));
        for (int i = 8; i < 15; ++i) set(8, n - 15 + i, bit(i));
        set(8, n - 8, true);
    };
    format(0);       // reserves its cells before the data goes in
    size_t at = 0;
    for (int right = n - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5;
        for (int step = 0; step < n; ++step)
            for (int j = 0; j < 2; ++j) {
                const int x = right - j;
                const bool up = ((right + 1) & 2) == 0;
                const int y = up ? n - 1 - step : step;
                if (fixed[size_t(y * n + x)] || at >= words.size() * 8) continue;
                code.dark[size_t(y * n + x)] = words[at >> 3] >> (7 - (at & 7)) & 1;
                ++at;
            }
    }
    const Code plain = code;
    Code best;
    int bestScore = 0;
    for (int mask = 0; mask < 8; ++mask) {
        code = plain;
        format(mask);
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x)
                if (!fixed[size_t(y * n + x)] && detail::masked(mask, x, y)) code.dark[size_t(y * n + x)] ^= 1;
        const int score = detail::penalty(code);
        if (best.size == 0 || score < bestScore) { best = code; bestScore = score; }
    }
    return best;
}

} // namespace veyra::ui::qr
