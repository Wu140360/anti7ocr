#include "anti7ocr.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>

namespace a7 {

// ------------------- CPython random.Random compatible MT19937 ----------------
void PyRandom::init_by_array(const std::vector<uint32_t>& key) {
    auto init_genrand = [&](uint32_t s) {
        mt_[0] = s;
        for (int i = 1; i < 624; ++i)
            mt_[i] = (1812433253U * (mt_[i-1] ^ (mt_[i-1] >> 30)) + uint32_t(i));
    };
    init_genrand(19650218U);
    int i = 1, j = 0;
    int k = std::max(624, int(key.size()));
    size_t keylen = key.size();
    for (; k; --k) {
        mt_[i] = (mt_[i] ^ ((mt_[i-1] ^ (mt_[i-1] >> 30)) * 1664525U)) + key[j] + uint32_t(j);
        ++i; ++j;
        if (i >= 624) { mt_[0] = mt_[623]; i = 1; }
        if (j >= int(keylen)) j = 0;
    }
    for (k = 623; k; --k) {
        mt_[i] = (mt_[i] ^ ((mt_[i-1] ^ (mt_[i-1] >> 30)) * 1566083941U)) - uint32_t(i);
        ++i;
        if (i >= 624) { mt_[0] = mt_[623]; i = 1; }
    }
    mt_[0] = 0x80000000U;
    index_ = 624;
}

void PyRandom::seed_with(int64_t seed) {
    uint64_t n = seed < 0 ? uint64_t(-seed) : uint64_t(seed);
    std::vector<uint32_t> key;
    do { key.push_back(uint32_t(n & 0xffffffffULL)); n >>= 32; } while (n);
    if (key.empty()) key.push_back(0);
    // CPython uses little-endian 32-bit words of abs(seed), which matches the above.
    init_by_array(key);
}

uint32_t PyRandom::genrand_int32() {
    static const uint32_t MATRIX_A = 0x9908b0dfU, UPPER = 0x80000000U, LOWER = 0x7fffffffU;
    if (index_ >= 624) {
        for (int i = 0; i < 624; ++i) {
            uint32_t y = (mt_[i] & UPPER) | (mt_[(i + 1) % 624] & LOWER);
            mt_[i] = mt_[(i + 397) % 624] ^ (y >> 1) ^ ((y & 1) ? MATRIX_A : 0U);
        }
        index_ = 0;
    }
    uint32_t y = mt_[index_++];
    y ^= (y >> 11);
    y ^= (y << 7) & 0x9d2c5680U;
    y ^= (y << 15) & 0xefc60000U;
    y ^= (y >> 18);
    return y;
}

uint64_t PyRandom::getrandbits(int bits) {
    if (bits <= 0) return 0;
    if (bits <= 32) return uint64_t(genrand_int32() >> (32 - bits));
    uint64_t result = 0;
    for (int i = 0; i < bits; i += 32) {
        uint32_t r = genrand_int32();
        if (i + 32 > bits) r >>= (32 - (bits - i));
        result |= uint64_t(r) << i;
    }
    return result;
}

double PyRandom::random() {
    uint32_t a = genrand_int32() >> 5, b = genrand_int32() >> 6;
    return (double(a) * 67108864.0 + double(b)) / 9007199254740992.0;
}

int64_t PyRandom::randbelow(int64_t n) {
    if (n <= 0) throw std::runtime_error("randbelow called with non-positive bound");
    int bits = 0;
    for (int64_t t = n; t; t >>= 1) ++bits; // n.bit_length()
    int64_t r;
    do { r = int64_t(getrandbits(bits)); } while (r >= n);
    return r;
}

int64_t PyRandom::randint(int64_t a, int64_t b) { return a + randbelow(b - a + 1); }
double PyRandom::uniform(double a, double b) { return a + (b - a) * random(); }

// ----------------------------- NoiseRNG -------------------------------------
uint64_t NoiseRNG::next_u64() {
    // PCG64-style LCG + XSH-RR output permutation.
    uint64_t old = state_;
    state_ = old * 6364136223846793005ULL + 1442695040888963407ULL;
    uint32_t xorshifted = uint32_t(((old >> 18U) ^ old) >> 27U);
    uint32_t rot = uint32_t(old >> 59U);
    uint32_t out32 = (xorshifted >> rot) | (xorshifted << ((-int32_t(rot)) & 31));
    return (uint64_t(out32) << 32) | uint64_t(~out32 & 0xffffffffU);
}
double NoiseRNG::uniform01() { return double(next_u64() >> 11) / 9007199254740992.0; }
double NoiseRNG::normal(double mean, double stddev) {
    if (has_spare_) { has_spare_ = false; return mean + stddev * spare_; }
    double u1 = std::max(1e-12, uniform01()), u2 = uniform01();
    double r = std::sqrt(-2.0 * std::log(u1));
    double theta = 2.0 * 3.14159265358979323846 * u2;
    spare_ = r * std::sin(theta);
    has_spare_ = true;
    return mean + stddev * r * std::cos(theta);
}

// ------------------------------- UTF-8 --------------------------------------
std::vector<uint32_t> utf8_decode(const std::string& s) {
    std::vector<uint32_t> out;
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = (unsigned char)s[i];
        uint32_t cp = 0xFFFD;
        size_t n = 1;
        if (c < 0x80) cp = c;
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; n = 2; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; n = 3; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; n = 4; }
        if (i + n > s.size()) { out.push_back(0xFFFD); break; }
        for (size_t k = 1; k < n; ++k) {
            unsigned char cc = (unsigned char)s[i + k];
            if ((cc & 0xC0) != 0x80) { cp = 0xFFFD; break; }
            cp = (cp << 6) | (cc & 0x3F);
        }
        out.push_back(cp);
        i += n;
    }
    return out;
}

std::string utf8_encode(uint32_t cp) {
    std::string out;
    if (cp < 0x80) out += char(cp);
    else if (cp < 0x800) {
        out += char(0xC0 | (cp >> 6)); out += char(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += char(0xE0 | (cp >> 12));
        out += char(0x80 | ((cp >> 6) & 0x3F));
        out += char(0x80 | (cp & 0x3F));
    } else {
        out += char(0xF0 | (cp >> 18));
        out += char(0x80 | ((cp >> 12) & 0x3F));
        out += char(0x80 | ((cp >> 6) & 0x3F));
        out += char(0x80 | (cp & 0x3F));
    }
    return out;
}
std::string utf8_encode(const std::vector<uint32_t>& cps) {
    std::string out;
    for (uint32_t cp : cps) out += utf8_encode(cp);
    return out;
}

// NFC normalization: CJK ideographs and ASCII contain no combining sequences,
// so the transform is identity for this project's target domain. Full Unicode
// composition data is intentionally not shipped (see README, "已知差异").
std::string normalize_text(const std::string& text, const std::string& /*mode*/) { return text; }

bool is_cjk(uint32_t cp) {
    return (0x4E00 <= cp && cp <= 0x9FFF) ||
           (0x3400 <= cp && cp <= 0x4DBF) ||
           (0x20000 <= cp && cp <= 0x2A6DF) ||
           (0x2A700 <= cp && cp <= 0x2B73F) ||
           (0x2B740 <= cp && cp <= 0x2B81F) ||
           (0x2B820 <= cp && cp <= 0x2CEAF) ||
           (0xF900 <= cp && cp <= 0xFAFF);
}

static bool is_eng_letter(uint32_t cp) {
    return (cp >= '0' && cp <= '9') || (cp >= 'a' && cp <= 'z') ||
           (cp >= 'A' && cp <= 'Z') || (cp == ' ') ||
           (cp >= 0x21 && cp <= 0x2F) || (cp >= 0x3A && cp <= 0x40) ||
           (cp >= 0x5B && cp <= 0x60) || (cp >= 0x7B && cp <= 0x7E);
}

std::vector<Value> split_like_antiocr(const std::string& text) {
    std::vector<Value> parts;
    auto cps = utf8_decode(text);
    if (cps.empty()) return parts;
    std::string cur_type = is_eng_letter(cps[0]) ? "en" : "cn";
    size_t start = 0;
    for (size_t i = 0; i < cps.size(); ++i) {
        std::string t = is_eng_letter(cps[i]) ? "en" : "cn";
        if (t == cur_type) continue;
        Value item = Value::object();
        item.set("char", Value::str(utf8_encode(std::vector<uint32_t>(cps.begin() + start, cps.begin() + i))));
        item.set("type", Value::str(cur_type));
        parts.push_back(item);
        start = i;
        cur_type = t;
    }
    Value item = Value::object();
    item.set("char", Value::str(utf8_encode(std::vector<uint32_t>(cps.begin() + start, cps.end()))));
    item.set("type", Value::str(cur_type));
    parts.push_back(item);
    return parts;
}

// --------------------------- Pinyin dictionary ------------------------------
static std::map<uint32_t, std::string>& pinyin_dict() {
    static std::map<uint32_t, std::string> dict;
    static bool loaded = false;
    if (loaded) return dict;
    loaded = true;
    std::vector<std::string> candidates;
    const char* env = getenv("ANTI7OCR_PINYIN");
    if (env && *env) candidates.push_back(env);
    candidates.push_back(join_path(app_root(), "data/pinyin.tsv"));
    candidates.push_back("data/pinyin.tsv");
    candidates.push_back("/app/data/pinyin.tsv");
    for (const auto& path : candidates) {
        if (!file_exists(path)) continue;
        std::ifstream f(path);
        std::string line;
        while (std::getline(f, line)) {
            size_t tab = line.find('\t');
            if (tab == std::string::npos) continue;
            try { dict[uint32_t(std::stoul(line.substr(0, tab), nullptr, 16))] = line.substr(tab + 1); }
            catch (...) { /* skip malformed */ }
        }
        if (!dict.empty()) break;
    }
    return dict;
}

static std::string lazy_pinyin(uint32_t cp) {
    auto& d = pinyin_dict();
    auto it = d.find(cp);
    if (it != d.end()) return it->second;
    return utf8_encode(cp); // pypinyin returns the original char for non-Chinese
}

std::vector<GlyphToken> transform_text_to_tokens(
    const std::string& text, PyRandom& rng,
    double char_to_pinyin_ratio, double char_reverse_ratio,
    int rot_lo, int rot_hi, bool enable_pinyin, bool enable_reverse) {
    std::vector<GlyphToken> tokens;
    for (uint32_t cp : utf8_decode(text)) {
        if (cp == '\n') { GlyphToken t; t.cp = cp; tokens.push_back(t); continue; }
        if (enable_pinyin && is_cjk(cp) && rng.random() < char_to_pinyin_ratio) {
            for (uint32_t p : utf8_decode(lazy_pinyin(cp))) { GlyphToken t; t.cp = p; tokens.push_back(t); }
            continue;
        }
        bool reverse = enable_reverse && is_cjk(cp) && rng.random() < char_reverse_ratio;
        GlyphToken t;
        t.cp = cp;
        t.reverse = reverse;
        t.rotation = reverse ? double(rng.randint(rot_lo, rot_hi)) : 0.0;
        tokens.push_back(t);
    }
    return tokens;
}

LayoutResult wrap_tokens(std::vector<GlyphToken> tokens, int max_chars_per_line) {
    LayoutResult out;
    int line_index = 0, char_count = 0;
    std::vector<std::vector<uint32_t>> lines(1);
    for (auto& token : tokens) {
        if (token.cp == '\n') {
            ++line_index; char_count = 0; lines.emplace_back();
            continue;
        }
        if (max_chars_per_line > 0 && char_count >= max_chars_per_line) {
            ++line_index; char_count = 0; lines.emplace_back();
        }
        token.line_index = line_index;
        out.tokens.push_back(token);
        lines[line_index].push_back(token.cp);
        ++char_count;
    }
    for (const auto& line : lines) if (!line.empty()) out.lines.push_back(utf8_encode(line));
    return out;
}

} // namespace a7
