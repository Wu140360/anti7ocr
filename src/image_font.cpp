#include "anti7ocr.hpp"

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <set>
#include <sstream>
#include <sys/stat.h>
#include <dirent.h>

namespace a7 {

// ------------------------------- Color --------------------------------------
static uint8_t clamp_u8(double v) { return uint8_t(std::max(0.0, std::min(255.0, v))); }

Color to_color(const Value& v) {
    if (v.is_list() && v.list.size() == 3) {
        return {clamp_u8(v.list[0].as_double()), clamp_u8(v.list[1].as_double()), clamp_u8(v.list[2].as_double())};
    }
    if (v.type == Value::Type::Int || v.type == Value::Type::Double) {
        uint8_t c = clamp_u8(v.as_double()); return {c, c, c};
    }
    if (v.type == Value::Type::Str) {
        const std::string& s = v.s;
        if (s == "black") return {0, 0, 0};
        if (s == "white") return {255, 255, 255};
        if (s == "red") return {255, 0, 0};
        if (s == "blue") return {0, 0, 255};
        if (s.size() == 7 && s[0] == '#') {
            try {
                return {uint8_t(std::stoul(s.substr(1, 2), nullptr, 16)),
                        uint8_t(std::stoul(s.substr(3, 2), nullptr, 16)),
                        uint8_t(std::stoul(s.substr(5, 2), nullptr, 16))};
            } catch (...) { /* fall through */ }
        }
    }
    return {0, 0, 0};
}

// ------------------------------- Image --------------------------------------
Image::Image(int width, int height, Color bg) : w(width), h(height), px(size_t(width * height * 4)) {
    for (int i = 0; i < width * height; ++i) {
        px[size_t(i)*4+0] = bg.r; px[size_t(i)*4+1] = bg.g; px[size_t(i)*4+2] = bg.b; px[size_t(i)*4+3] = 255;
    }
}
uint8_t* Image::at(int x, int y) {
    if (x < 0 || y < 0 || x >= w || y >= h || px.empty()) return nullptr;
    return px.data() + (size_t(y) * w + x) * 4;
}
const uint8_t* Image::at(int x, int y) const {
    if (x < 0 || y < 0 || x >= w || y >= h || px.empty()) return nullptr;
    return px.data() + (size_t(y) * w + x) * 4;
}
void Image::set(int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    uint8_t* p = at(x, y);
    if (!p) return;
    p[0] = r; p[1] = g; p[2] = b; p[3] = a;
}
void Image::blend(int x, int y, Color c, double alpha) {
    uint8_t* p = at(x, y);
    if (!p || alpha <= 0) return;
    double a = std::min(1.0, alpha);
    p[0] = clamp_u8(double(c.r) * a + double(p[0]) * (1 - a));
    p[1] = clamp_u8(double(c.g) * a + double(p[1]) * (1 - a));
    p[2] = clamp_u8(double(c.b) * a + double(p[2]) * (1 - a));
    p[3] = clamp_u8(double(p[3]) * (1 - a) + 255.0 * a);
}
void Image::paste(const Image& src, int dx, int dy) {
    for (int y = 0; y < src.h; ++y)
        for (int x = 0; x < src.w; ++x) {
            const uint8_t* p = src.at(x, y);
            if (p) set(dx + x, dy + y, p[0], p[1], p[2], p[3]);
        }
}
void Image::line(int x1, int y1, int x2, int y2, Color c, int width) {
    int steps = std::max(1, int(std::max(std::abs(x2 - x1), std::abs(y2 - y1))));
    for (int i = 0; i <= steps; ++i) {
        int x = int(x1 + (x2 - x1) * double(i) / steps);
        int y = int(y1 + (y2 - y1) * double(i) / steps);
        for (int oy = -width / 2; oy <= width / 2; ++oy)
            for (int ox = -width / 2; ox <= width / 2; ++ox) set(x + ox, y + oy, c.r, c.g, c.b, 255);
    }
}
void Image::rect(int x0, int y0, int x1, int y1, Color c) {
    for (int y = std::min(y0, y1); y <= std::max(y0, y1); ++y)
        for (int x = std::min(x0, x1); x <= std::max(x0, x1); ++x) set(x, y, c.r, c.g, c.b, 255);
}
void Image::alpha_composite(const Image& overlay, int dx, int dy) {
    for (int y = 0; y < overlay.h; ++y)
        for (int x = 0; x < overlay.w; ++x) {
            const uint8_t* s = overlay.at(x, y);
            uint8_t* d = at(x + dx, y + dy);
            if (!s || !d || s[3] == 0) continue;
            double a = double(s[3]) / 255.0;
            d[0] = clamp_u8(double(s[0]) * a + double(d[0]) * (1 - a));
            d[1] = clamp_u8(double(s[1]) * a + double(d[1]) * (1 - a));
            d[2] = clamp_u8(double(s[2]) * a + double(d[2]) * (1 - a));
            d[3] = clamp_u8(double(d[3]) + (255.0 - double(d[3])) * a);
        }
}
Image Image::crop(int x0, int y0, int x1, int y1) const {
    Image out(std::max(0, x1 - x0), std::max(0, y1 - y0), {255, 255, 255});
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) {
            const uint8_t* p = at(x, y);
            if (p) out.set(x - x0, y - y0, p[0], p[1], p[2], p[3]);
        }
    return out;
}
Image Image::rotate(double angle, bool expand) const {
    double rad = angle * 3.14159265358979323846 / 180.0;
    double cs = std::cos(rad), sn = std::sin(rad);
    int nw = w, nh = h;
    if (expand) {
        nw = int(std::ceil(std::abs(double(w) * cs) + std::abs(double(h) * sn)));
        nh = int(std::ceil(std::abs(double(w) * sn) + std::abs(double(h) * cs)));
    }
    Image out(nw, nh, {255, 255, 255});
    for (int i = 0; i < nw * nh; ++i) out.px[size_t(i)*4+3] = 0; // transparent
    double ox = w / 2.0, oy = h / 2.0, cx = nw / 2.0, cy = nh / 2.0;
    for (int y = 0; y < nh; ++y)
        for (int x = 0; x < nw; ++x) {
            double dx = x + 0.5 - cx, dy = y + 0.5 - cy;
            // Pillow rotates counter-clockwise; inverse map rotates clockwise.
            int sx = int(std::floor(cs * dx + sn * dy + ox));
            int sy = int(std::floor(-sn * dx + cs * dy + oy));
            const uint8_t* p = at(sx, sy);
            if (p) out.set(x, y, p[0], p[1], p[2], p[3]);
        }
    return out;
}
Image Image::max_filter3() const {
    Image out(w, h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            uint8_t best[4] = {0, 0, 0, 0};
            for (int oy = -1; oy <= 1; ++oy)
                for (int ox = -1; ox <= 1; ++ox) {
                    const uint8_t* p = at(x + ox, y + oy);
                    if (!p) continue;
                    for (int c = 0; c < 4; ++c) best[c] = std::max(best[c], p[c]);
                }
            out.set(x, y, best[0], best[1], best[2], best[3]);
        }
    return out;
}
static double sinc(double x) {
    if (std::abs(x) < 1e-9) return 1.0;
    double v = 3.14159265358979323846 * x;
    return std::sin(v) / v;
}
static double lanczos3(double x) { return std::abs(x) < 3.0 ? sinc(x) * sinc(x / 3.0) : 0.0; }

Image Image::lanczos_resize(int nw, int nh) const {
    Image out(nw, nh, {255, 255, 255});
    // horizontal pass
    Image tmp(nw, h, {255, 255, 255});
    double scale_x = double(w) / double(nw);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < nw; ++x) {
            double sx = (x + 0.5) * scale_x - 0.5;
            int base = int(std::floor(sx));
            double ws[6], sum = 0;
            for (int k = -2; k <= 3; ++k) { ws[k+2] = lanczos3(sx - (base + k)); sum += ws[k+2]; }
            if (std::abs(sum) < 1e-9) sum = 1;
            double acc[4] = {0,0,0,0};
            for (int k = -2; k <= 3; ++k) {
                const uint8_t* p = at(base + k, y);
                if (!p) continue;
                double wgt = ws[k+2] / sum;
                for (int c = 0; c < 4; ++c) acc[c] += p[c] * wgt;
            }
            tmp.set(x, y, clamp_u8(acc[0]), clamp_u8(acc[1]), clamp_u8(acc[2]), clamp_u8(acc[3]));
        }
    // vertical pass
    double scale_y = double(h) / double(nh);
    for (int y = 0; y < nh; ++y)
        for (int x = 0; x < nw; ++x) {
            double sy = (y + 0.5) * scale_y - 0.5;
            int base = int(std::floor(sy));
            double ws[6], sum = 0;
            for (int k = -2; k <= 3; ++k) { ws[k+2] = lanczos3(sy - (base + k)); sum += ws[k+2]; }
            if (std::abs(sum) < 1e-9) sum = 1;
            double acc[4] = {0,0,0,0};
            for (int k = -2; k <= 3; ++k) {
                const uint8_t* p = tmp.at(x, base + k);
                if (!p) continue;
                double wgt = ws[k+2] / sum;
                for (int c = 0; c < 4; ++c) acc[c] += p[c] * wgt;
            }
            out.set(x, y, clamp_u8(acc[0]), clamp_u8(acc[1]), clamp_u8(acc[2]), clamp_u8(acc[3]));
        }
    return out;
}
Image Image::rolled(int shift_y, int shift_x) const {
    Image out(w, h, {255, 255, 255});
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            int sx = ((x - shift_x) % w + w) % w;
            int sy = ((y - shift_y) % h + h) % h;
            const uint8_t* p = at(sx, sy);
            if (p) out.set(x, y, p[0], p[1], p[2], p[3]);
        }
    return out;
}
std::vector<uint8_t> Image::gray_edges() const {
    std::vector<uint8_t> gray(size_t(w * h));
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const uint8_t* p = at(x, y);
            gray[size_t(y)*w+x] = uint8_t(0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2]);
        }
    std::vector<uint8_t> edges(size_t(w * h), 0);
    static const int kernel[9] = {-1,-1,-1,-1,8,-1,-1,-1,-1};
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            int acc = 0;
            for (int oy = -1; oy <= 1; ++oy)
                for (int ox = -1; ox <= 1; ++ox) {
                    int sx = std::min(w - 1, std::max(0, x + ox));
                    int sy = std::min(h - 1, std::max(0, y + oy));
                    acc += kernel[(oy+1)*3 + ox+1] * int(gray[size_t(sy)*w+sx]);
                }
            edges[size_t(y)*w+x] = clamp_u8(std::abs(acc));
        }
    return edges;
}
void Image::enhance_contrast(int x0, int y0, int x1, int y1, double factor) {
    double sum = 0; int count = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) {
            const uint8_t* p = at(x, y);
            if (!p) continue;
            sum += 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2];
            ++count;
        }
    double mean = count ? sum / count : 127.0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) {
            uint8_t* p = at(x, y);
            if (!p) continue;
            p[0] = clamp_u8(mean + factor * (double(p[0]) - mean));
            p[1] = clamp_u8(mean + factor * (double(p[1]) - mean));
            p[2] = clamp_u8(mean + factor * (double(p[2]) - mean));
        }
}
std::vector<uint8_t> Image::rgb() const {
    std::vector<uint8_t> out(size_t(w * h * 3));
    for (int i = 0; i < w * h; ++i) {
        out[size_t(i)*3+0] = px[size_t(i)*4+0];
        out[size_t(i)*3+1] = px[size_t(i)*4+1];
        out[size_t(i)*3+2] = px[size_t(i)*4+2];
    }
    return out;
}

// ---------------------------- Glyph drawing ---------------------------------
void draw_glyph(Image& image, const GlyphBitmap& g, int x, int y, Color color) {
    // anchor "la": y is the ascender line; baseline = y + ascent*scale.
    int baseline = int(std::round(y + g.ascent * g.scale));
    for (int gy = 0; gy < g.h; ++gy)
        for (int gx = 0; gx < g.w; ++gx) {
            double a = double(g.alpha[size_t(gy)*g.w + gx]) / 255.0;
            if (a <= 0) continue;
            image.blend(x + g.xoff + gx, baseline + g.yoff + gy, color, a);
        }
}

static BBox glyph_bbox(const GlyphBitmap& g, int x, int y) {
    int advance = int(std::round(g.advance * g.scale));
    int height = int(std::round((g.ascent - g.descent) * g.scale));
    return {x, y, x + std::max(1, advance), y + std::max(1, height)};
}

BBox draw_rotated_char(Image& image, const GlyphBitmap& g, int ax, int ay, Color color, double angle) {
    BBox bb = glyph_bbox(g, ax, ay);
    int tw = std::max(2, bb.x1 - bb.x0 + 4), th = std::max(2, bb.y1 - bb.y0 + 4);
    Image tile(tw, th, {255, 255, 255});
    for (int i = 0; i < tw * th; ++i) tile.px[size_t(i)*4+3] = 0;
    draw_glyph(tile, g, 2, 2, color);
    Image rotated = tile.rotate(angle, true);
    image.alpha_composite(rotated, ax, int(ay - th * 0.8));
    return {ax, ay, ax + rotated.w, ay + rotated.h};
}

void add_noise_background(Image& image, PyRandom& rng, double density, Color color,
                          int min_font_size, int max_font_size, FontManager& fm) {
    static const char* kEng = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~";
    std::string letters(kEng);
    int count = int(0.003 * density * image.w * image.h);
    for (int i = 0; i < count; ++i) {
        uint32_t cp = uint32_t(letters[size_t(rng.choice_size(letters.size()))]);
        int font_size = int(rng.randint(min_font_size, std::max(min_font_size, max_font_size)));
        GlyphBitmap g = fm.get_font(cp, font_size);
        int x = int(rng.randint(0, std::max(0, image.w - 1)));
        int y = int(rng.randint(0, std::max(0, image.h - 1)));
        double angle = double(rng.randint(0, 360));
        draw_rotated_char(image, g, x, y, color, angle);
    }
    // Note: the original helper returns image.filter(MaxFilter(3)); the caller
    // discards that return value, so the in-place drawing above is the exact
    // observable behaviour of the Python implementation.
}

// ---------------------------- FontManager -----------------------------------
static bool ends_with(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}
static std::string lower_copy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), ::tolower); return s;
}
static void scan_font_dir(const std::string& dir, std::vector<std::string>& out) {
    std::vector<std::string> entries = list_files(dir, "");
    for (const auto& e : entries) {
        struct stat st{};
        if (stat(e.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) { if (e != dir && e != dir + "/." && e != dir + "/..") scan_font_dir(e, out); }
        else {
            std::string ext = lower_copy(e.substr(e.find_last_of('.') == std::string::npos ? e.size() : e.find_last_of('.')));
            if (ext == ".ttf" || ext == ".otf" || ext == ".ttc") out.push_back(e);
        }
    }
}

static stbtt_fontinfo* font_ptr(const std::shared_ptr<void>& p) {
    return static_cast<stbtt_fontinfo*>(p.get());
}

std::shared_ptr<void> FontManager::open_font(const FontEntry& e) {
    auto info = std::make_shared<stbtt_fontinfo>();
    int offset = stbtt_GetFontOffsetForIndex(e.bytes->data(), e.index);
    if (offset < 0 || !stbtt_InitFont(info.get(), e.bytes->data(), offset)) return nullptr;
    return std::static_pointer_cast<void>(info);
}

FontManager::FontManager(std::vector<std::string> paths, std::vector<std::string> directories,
                         bool fallback_to_default) : fallback_to_default_(fallback_to_default) {
    std::vector<std::string> found;
    for (const auto& p : paths) if (file_exists(p)) found.push_back(p);
    for (const auto& d : directories) scan_font_dir(d, found);
    std::sort(found.begin(), found.end());
    std::set<std::string> seen;
    for (const auto& p : found) {
        if (!seen.insert(p).second) continue;
        FontEntry e;
        e.path = p;
        e.bytes = std::make_shared<std::vector<uint8_t>>();
        std::ifstream f(p, std::ios::binary);
        if (!f) continue;
        *e.bytes = std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (e.bytes->empty()) continue;
        e.info = open_font(e);
        if (e.info) fonts_.push_back(std::move(e));
    }
    if (fonts_.empty() && fallback_to_default_) {
        const std::vector<std::string> builtin = {
            join_path(app_root(), "fonts/wqy-microhei.ttc"), "fonts/wqy-microhei.ttc",
            "/app/fonts/wqy-microhei.ttc", "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
            "/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf"
        };
        for (const auto& p : builtin) {
            if (!file_exists(p)) continue;
            FontEntry e; e.path = p;
            e.bytes = std::make_shared<std::vector<uint8_t>>();
            std::ifstream f(p, std::ios::binary);
            *e.bytes = std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            e.info = open_font(e);
            if (e.info) { fonts_.push_back(std::move(e)); break; }
        }
    }
}
bool FontManager::has_fonts() const { return !fonts_.empty(); }
std::vector<std::string> FontManager::available_fonts() const {
    std::vector<std::string> out;
    for (const auto& f : fonts_) out.push_back(f.path);
    return out;
}

GlyphBitmap FontManager::get_font(uint32_t cp, int size) const {
    for (const auto& e : fonts_) {
        if (!e.info) continue;
        if (stbtt_FindGlyphIndex(font_ptr(e.info), int(cp)) == 0) continue;
        float scale = stbtt_ScaleForPixelHeight(font_ptr(e.info), float(std::max(8, size)));
        int w = 0, h = 0, xoff = 0, yoff = 0, advance = 0, lsb = 0, ascent = 0, descent = 0, gap = 0;
        unsigned char* bits = stbtt_GetCodepointBitmap(font_ptr(e.info), scale, scale, int(cp), &w, &h, &xoff, &yoff);
        GlyphBitmap g;
        g.scale = scale;
        if (bits && w > 0 && h > 0) {
            g.w = w; g.h = h; g.xoff = xoff; g.yoff = yoff;
            g.alpha.assign(bits, bits + size_t(w) * h);
        } // whitespace / empty glyphs keep a zero-sized bitmap but valid metrics
        if (bits) stbtt_FreeBitmap(bits, nullptr);
        stbtt_GetCodepointHMetrics(font_ptr(e.info), int(cp), &advance, &lsb);
        stbtt_GetFontVMetrics(font_ptr(e.info), &ascent, &descent, &gap);
        g.advance = advance; g.ascent = ascent; g.descent = descent;
        return g;
    }
    if (fallback_to_default_) return builtin_glyph(cp, size);
    throw std::runtime_error("No available font supports char " + std::to_string(cp));
}
bool FontManager::supports(uint32_t cp, int /*size*/) const {
    if (fonts_.empty()) return fallback_to_default_;
    for (const auto& e : fonts_) if (e.info && stbtt_FindGlyphIndex(font_ptr(e.info), int(cp)) != 0) return true;
    return false;
}
Value FontManager::inspect_text_coverage(const std::string& text, int size) const {
    std::set<std::string> missing;
    for (uint32_t cp : utf8_decode(text)) {
        if (cp == '\n') continue;
        if (supports(cp, size)) continue;
        missing.insert(utf8_encode(cp));
    }
    Value list = Value::array();
    for (const auto& s : missing) list.list.push_back(Value::str(s));
    Value out = Value::object();
    out.set("missing_chars", list);
    out.set("count", Value::integer(int64_t(missing.size())));
    return out;
}

GlyphBitmap builtin_glyph(uint32_t cp, int size) {
    static FontManager fm = FontManager({}, {}, true);
    if (fm.has_fonts()) {
        for (const auto& p : fm.available_fonts()) {
            FontManager one({p}, {}, false);
            if (one.supports(cp, size)) return one.get_font(cp, size);
        }
    }
    // Last-resort placeholder so generation never crashes without fonts.
    GlyphBitmap g;
    g.w = g.h = std::max(8, size / 2);
    g.xoff = 0; g.yoff = -g.h; g.scale = 1.0f;
    g.advance = g.w; g.ascent = g.h; g.descent = 0;
    g.alpha.assign(size_t(g.w) * g.h, 0);
    for (int i = 0; i < g.w; ++i) {
        g.alpha[size_t(0)*g.w+i] = 255; g.alpha[size_t(g.h-1)*g.w+i] = 255;
        g.alpha[size_t(i)*g.w+0] = 255; g.alpha[size_t(i)*g.w+g.w-1] = 255;
    }
    return g;
}

// ------------------------------ Export --------------------------------------
std::string png_bytes(const Image& image) {
    int len = 0;
    unsigned char* buf = stbi_write_png_to_mem(image.px.data(), image.w * 4, image.w, image.h, 4, &len);
    if (!buf) return "";
    std::string out(reinterpret_cast<char*>(buf), size_t(len));
    STBIW_FREE(buf);
    return out;
}

bool write_image(const std::string& path, const Image& image, const std::string& format_in, int quality) {
    std::string format = format_in;
    std::transform(format.begin(), format.end(), format.begin(), ::toupper);
    size_t slash = path.find_last_of('/');
    if (slash != std::string::npos) ensure_dir(path.substr(0, slash));
    if (format == "PNG") {
        return stbi_write_png(path.c_str(), image.w, image.h, 4, image.px.data(), image.w * 4) != 0;
    }
    if (format == "JPEG" || format == "JPG") {
        auto buf = image.rgb();
        return stbi_write_jpg(path.c_str(), image.w, image.h, 3, buf.data(), quality) != 0;
    }
    if (format == "WEBP") {
        std::string tmp = path + ".tmp.png";
        if (!stbi_write_png(tmp.c_str(), image.w, image.h, 4, image.px.data(), image.w * 4)) return false;
        std::string cmd = "cwebp -quiet -q " + std::to_string(quality) + " '" + tmp + "' -o '" + path + "'";
        int rc = std::system(cmd.c_str());
        std::remove(tmp.c_str());
        return rc == 0;
    }
    throw std::runtime_error("Unsupported export format: " + format_in);
}

} // namespace a7
