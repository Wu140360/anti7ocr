// anti7ocr C++17 rewrite: public contracts shared by all compilation units.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace a7 {

// ---------------------------------------------------------------------------
// Generic config / JSON value (YAML and JSON are both normalized into this).
// ---------------------------------------------------------------------------
struct Value {
    enum class Type { Null, Bool, Int, Double, Str, List, Map };
    Type type = Type::Null;
    bool b = false;
    int64_t i = 0;
    double d = 0.0;
    std::string s;
    std::vector<Value> list;
    std::map<std::string, Value> map;

    static Value null() { return Value{}; }
    static Value boolean(bool v) { Value x; x.type = Type::Bool; x.b = v; return x; }
    static Value integer(int64_t v) { Value x; x.type = Type::Int; x.i = v; x.d = double(v); return x; }
    static Value floating(double v) { Value x; x.type = Type::Double; x.d = v; x.i = int64_t(v); return x; }
    static Value str(const std::string& v) { Value x; x.type = Type::Str; x.s = v; return x; }
    static Value array() { Value x; x.type = Type::List; return x; }
    static Value object() { Value x; x.type = Type::Map; return x; }

    bool is_map() const { return type == Type::Map; }
    bool is_list() const { return type == Type::List; }
    bool is_null() const { return type == Type::Null; }
    double as_double(double fallback = 0.0) const;
    int64_t as_int(int64_t fallback = 0) const;
    bool as_bool(bool fallback = false) const;
    std::string as_str(const std::string& fallback = "") const;
    const Value* find(const std::string& key) const;
    Value* find(const std::string& key);
    const Value& at(const std::string& key) const;
    Value get(const std::string& key, Value fallback = Value::null()) const;
    void set(const std::string& key, Value v) { map[key] = std::move(v); }
};

std::string json_dump(const Value& v, bool pretty = false, int depth = 0);
Value parse_json(const std::string& text);
Value parse_yaml(const std::string& text);
void deep_merge(Value& base, const Value& override_);

Value default_config();
std::vector<std::string> preset_names();
Value build_preset(const std::string& name);
Value resolve_config(const std::string& preset, const std::string& yaml_path, const Value& overrides);

// ---------------------------------------------------------------------------
// Deterministic random sources.
// PyRandom mirrors CPython random.Random (MT19937 + init_by_array + getrandbits).
// NoiseRNG is a self-contained PCG64-like stream for pixel-level noise.
// ---------------------------------------------------------------------------
class PyRandom {
public:
    explicit PyRandom(int64_t seed = 0) { seed_with(seed); }
    void seed_with(int64_t seed);
    uint32_t genrand_int32();
    uint64_t getrandbits(int bits);
    double random();                       // [0,1)
    int64_t randbelow(int64_t n);          // [0,n)
    int64_t randint(int64_t a, int64_t b); // inclusive, like Python
    double uniform(double a, double b);
    int64_t choice_size(size_t n) { return randbelow(int64_t(n)); }
private:
    uint32_t mt_[624]{};
    int index_ = 624;
    void init_by_array(const std::vector<uint32_t>& key);
};

class NoiseRNG {
public:
    explicit NoiseRNG(uint64_t seed = 0) : state_(seed ? seed : 0x9e3779b97f4a7c15ULL) {}
    uint64_t next_u64();
    double uniform01();
    double uniform(double a, double b) { return a + (b - a) * uniform01(); }
    double normal(double mean, double stddev);
private:
    uint64_t state_;
    bool has_spare_ = false;
    double spare_ = 0.0;
};

// ---------------------------------------------------------------------------
// UTF-8 helpers and text transforms.
// ---------------------------------------------------------------------------
std::vector<uint32_t> utf8_decode(const std::string& s);
std::string utf8_encode(uint32_t cp);
std::string utf8_encode(const std::vector<uint32_t>& cps);
std::string normalize_text(const std::string& text, const std::string& mode);
bool is_cjk(uint32_t cp);
std::vector<Value> split_like_antiocr(const std::string& text);

struct GlyphToken {
    uint32_t cp = 0;
    bool reverse = false;
    int line_index = 0;
    double kerning_jitter = 0.0;
    double baseline_jitter = 0.0;
    double scale_jitter = 0.0;
    double rotation = 0.0;
};

struct LayoutResult {
    std::vector<GlyphToken> tokens;
    std::vector<std::string> lines;
};

std::vector<GlyphToken> transform_text_to_tokens(
    const std::string& text, PyRandom& rng,
    double char_to_pinyin_ratio, double char_reverse_ratio,
    int rot_lo, int rot_hi, bool enable_pinyin, bool enable_reverse);
LayoutResult wrap_tokens(std::vector<GlyphToken> tokens, int max_chars_per_line);

// ---------------------------------------------------------------------------
// Image canvas (RGBA8) and drawing primitives.
// ---------------------------------------------------------------------------
struct Color { uint8_t r = 0, g = 0, b = 0; };
Color to_color(const Value& v);

class Image {
public:
    int w = 0, h = 0;
    std::vector<uint8_t> px; // RGBA, row major
    Image() = default;
    Image(int width, int height, Color bg = {255, 255, 255});
    uint8_t* at(int x, int y);
    const uint8_t* at(int x, int y) const;
    void set(int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255);
    void blend(int x, int y, Color c, double alpha);
    void paste(const Image& src, int dx, int dy);
    void line(int x1, int y1, int x2, int y2, Color c, int width = 1);
    void rect(int x0, int y0, int x1, int y1, Color c);
    void alpha_composite(const Image& overlay, int dx = 0, int dy = 0);
    Image crop(int x0, int y0, int x1, int y1) const;
    Image rotate(double angle_degrees, bool expand) const;
    Image max_filter3() const;
    Image lanczos_resize(int nw, int nh) const;
    Image rolled(int shift_y, int shift_x) const;
    std::vector<uint8_t> gray_edges() const;
    void enhance_contrast(int x0, int y0, int x1, int y1, double factor);
    std::vector<uint8_t> rgb() const;
};

struct GlyphRenderMeta {
    uint32_t cp = 0;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    int line_index = 0;
    int font_size = 0;
    bool reverse = false;
};

struct RenderResult {
    Image image;
    std::vector<GlyphRenderMeta> glyphs;
};

// ---------------------------------------------------------------------------
// Font discovery / rasterization.
// ---------------------------------------------------------------------------
struct GlyphBitmap {
    int w = 0, h = 0, xoff = 0, yoff = 0;
    int advance = 0, ascent = 0, descent = 0;
    float scale = 1.0f;
    std::vector<uint8_t> alpha;
    bool valid() const { return !alpha.empty(); }
};

class FontManager {
public:
    FontManager(std::vector<std::string> paths, std::vector<std::string> directories,
                bool fallback_to_default = true);
    bool has_fonts() const;
    std::vector<std::string> available_fonts() const;
    Value inspect_text_coverage(const std::string& text, int size) const;
    GlyphBitmap get_font(uint32_t cp, int size) const; // first supporting font, else builtin
    bool supports(uint32_t cp, int size) const;
private:
    struct FontEntry {
        std::string path;
        std::shared_ptr<std::vector<uint8_t>> bytes;
        int index = 0;
        mutable std::shared_ptr<void> info; // stbtt_fontinfo*, type-erased
    };
    std::vector<FontEntry> fonts_;
    bool fallback_to_default_ = true;
    static std::shared_ptr<void> open_font(const FontEntry& e);
};

GlyphBitmap builtin_glyph(uint32_t cp, int size);

struct BBox { int x0 = 0, y0 = 0, x1 = 0, y1 = 0; };
void draw_glyph(Image& image, const GlyphBitmap& g, int x, int y, Color color);
BBox draw_rotated_char(Image& image, const GlyphBitmap& g, int ax, int ay, Color color, double angle);
void add_noise_background(Image& image, PyRandom& rng, double density, Color color,
                          int min_font_size, int max_font_size, FontManager& fm);

// ---------------------------------------------------------------------------
// Pipeline context and engine.
// ---------------------------------------------------------------------------
struct Context {
    std::string text;
    Value config;
    PyRandom py;
    NoiseRNG np;
    int64_t seed = 0;
    LayoutResult layout;
    RenderResult render;
    Image image;
    std::map<std::string, Value> metadata;
    bool has_layout = false;
    bool has_render = false;
    bool has_image = false;
};

void run_pipeline(Context& ctx);
void stage_layout(Context& ctx);
void stage_render(Context& ctx);
void stage_fragment(Context& ctx);
void stage_perturb(Context& ctx);
void stage_export(Context& ctx);
void stage_evaluate(Context& ctx);

// ---------------------------------------------------------------------------
// OCR backends, CER, evaluation, sensitive keyword checks.
// ---------------------------------------------------------------------------
struct BackendResult { std::string text; std::string error; };
BackendResult recognize(const std::string& backend, const Image& image);
double cer(const std::string& reference, const std::string& hypothesis);
Value evaluate_images(const std::vector<std::string>& images,
                      const std::vector<std::string>& gt_texts,
                      const std::vector<std::string>& backends);
Value run_sensitive_check(const Image& image, const Value& cfg);

// ---------------------------------------------------------------------------
// Public API equivalents of the Python package.
// ---------------------------------------------------------------------------
struct GenOptions {
    std::string text;
    Value config = Value::object();
    std::string preset;
    std::string config_path;
    int64_t seed = -1;
    std::string output_path;
    std::string output_format = "PNG";
    bool has_seed = false;
};

struct GenerationResult {
    Image image;
    int64_t seed = 0;
    std::string output_path;
    Value metadata;
};

GenerationResult generate(const GenOptions& opt);
Value generate_batch(const GenOptions& base, const std::string& input_path,
                     const std::string& output_dir, const std::string& seed_strategy);
Value font_check(const std::string& text, const std::vector<std::string>& paths,
                 const std::vector<std::string>& dirs, int size);

// ---------------------------------------------------------------------------
// CLI / HTTP server.
// ---------------------------------------------------------------------------
int run_cli(int argc, char** argv);
int run_server(int port, const std::string& output_dir);

std::string read_file(const std::string& path);
bool write_file(const std::string& path, const std::string& data);
bool write_image(const std::string& path, const Image& image, const std::string& format, int quality);
std::string png_bytes(const Image& image);
std::string app_root();
std::string join_path(const std::string& a, const std::string& b);
void ensure_dir(const std::string& path);
bool file_exists(const std::string& path);
std::vector<std::string> list_files(const std::string& dir, const std::string& suffix);

} // namespace a7
