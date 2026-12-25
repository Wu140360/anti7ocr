#include "anti7ocr.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace a7 {

using Cfg = Value;

static const Value& section(const Value& cfg, const std::string& key) { return cfg.at(key); }
static double num(const Value& cfg, const std::string& sec, const std::string& key, double def) {
    const Value* s = cfg.find(sec);
    if (!s) return def;
    const Value* v = s->find(key);
    return v ? v->as_double(def) : def;
}
static int numi(const Value& cfg, const std::string& sec, const std::string& key, int def) {
    return int(num(cfg, sec, key, double(def)));
}
static bool flag(const Value& cfg, const std::string& sec, const std::string& key, bool def) {
    const Value* s = cfg.find(sec);
    if (!s) return def;
    const Value* v = s->find(key);
    return v ? v->as_bool(def) : def;
}
static std::string text(const Value& cfg, const std::string& sec, const std::string& key, const std::string& def) {
    const Value* s = cfg.find(sec);
    if (!s) return def;
    const Value* v = s->find(key);
    return v ? v->as_str(def) : def;
}
static std::vector<std::string> str_list(const Value& v) {
    std::vector<std::string> out;
    if (!v.is_list()) return out;
    for (const auto& item : v.list) out.push_back(item.as_str());
    return out;
}

// ------------------------------- layout -------------------------------------
void stage_layout(Context& ctx) {
    const Value& t = section(ctx.config, "text");
    const Value& l = section(ctx.config, "layout");
    std::string normalized = normalize_text(ctx.text, t.get("unicode_normalization", Value::str("NFC")).as_str("NFC"));
    const Value* range = t.find("reverse_rotation_range");
    int lo = 170, hi = 190;
    if (range && range->is_list() && range->list.size() == 2) { lo = int(range->list[0].as_int(170)); hi = int(range->list[1].as_int(190)); }
    std::vector<GlyphToken> tokens = transform_text_to_tokens(
        normalized, ctx.py,
        t.get("char_to_pinyin_ratio", Value::floating(0.0)).as_double(),
        t.get("char_reverse_ratio", Value::floating(0.0)).as_double(),
        lo, hi,
        t.get("enable_char_to_pinyin", Value::boolean(false)).as_bool(),
        t.get("enable_char_reverse", Value::boolean(false)).as_bool());
    LayoutResult layout = wrap_tokens(std::move(tokens), int(l.get("max_chars_per_line", Value::integer(0)).as_int()));

    double kerning = l.get("micro_kerning_jitter", Value::floating(0)).as_double();
    double baseline = l.get("baseline_jitter", Value::floating(0)).as_double();
    double scale = l.get("character_scale_jitter", Value::floating(0)).as_double();
    for (auto& token : layout.tokens) {
        token.kerning_jitter = ctx.py.uniform(-kerning, kerning);
        token.baseline_jitter = ctx.py.uniform(-baseline, baseline);
        token.scale_jitter = ctx.py.uniform(-scale, scale);
    }
    ctx.layout = std::move(layout);
    ctx.has_layout = true;
    ctx.metadata["line_count"] = Value::integer(int64_t(ctx.layout.lines.size()));
}

// ------------------------------- render -------------------------------------
static BBox glyph_bbox_at(const GlyphBitmap& g, int x, int y) {
    int advance = std::max(1, int(std::round(g.advance * g.scale)));
    int height = std::max(1, int(std::round((g.ascent - g.descent) * g.scale)));
    return {x, y, x + advance, y + height};
}

void stage_render(Context& ctx) {
    if (!ctx.has_layout) throw std::runtime_error("Layout result is required before render stage");
    int ss = std::max(1, numi(ctx.config, "canvas", "supersample", 1));
    int cw = numi(ctx.config, "canvas", "width", 1280), ch = numi(ctx.config, "canvas", "height", 720);
    int width = cw * ss, height = ch * ss;
    int margin = numi(ctx.config, "canvas", "margin", 24) * ss;
    int min_size = std::max(8, numi(ctx.config, "font", "min_size", 24) * ss);
    int max_size = std::max(min_size + 1, numi(ctx.config, "font", "max_size", min_size + 1) * ss);
    double line_height_base = max_size * num(ctx.config, "layout", "line_height_multiplier", 1.2);
    Color text_color = to_color(ctx.config.at("canvas").get("text_color", Value::str("black")));
    Color bg_color = to_color(ctx.config.at("canvas").get("background_color", Value::str("white")));

    Image image(width, height, bg_color);
    FontManager fm(str_list(ctx.config.at("font").get("paths")),
                   str_list(ctx.config.at("font").get("directories")),
                   ctx.config.at("font").get("fallback_to_default", Value::boolean(true)).as_bool(true));

    if (flag(ctx.config, "background", "enable", true)) {
        add_noise_background(image, ctx.py,
            num(ctx.config, "background", "density", 0.10),
            to_color(ctx.config.at("background").get("foreground", Value::array())),
            std::max(8, numi(ctx.config, "background", "min_font_size", 10) * ss),
            std::max(9, numi(ctx.config, "background", "max_font_size", 20) * ss), fm);
    }

    std::vector<GlyphRenderMeta> glyphs;
    int line_index = 0;
    int x = margin;
    int y = margin + int(max_size * 0.9);
    for (auto& token : ctx.layout.tokens) {
        if (token.line_index != line_index) {
            line_index = token.line_index;
            x = margin;
            y = margin + int(line_height_base * line_index + max_size * 0.9);
        }
        int jittered = int(ctx.py.randint(min_size, max_size) * (1.0 + token.scale_jitter));
        int font_size = std::max(8, jittered);
        int yj = int(y + token.baseline_jitter * ss);
        GlyphBitmap g = fm.get_font(token.cp, font_size);
        BBox probe = glyph_bbox_at(g, x, yj);
        int glyph_w = std::max(1, probe.x1 - probe.x0);
        if (probe.x1 >= width - margin) {
            ++line_index;
            token.line_index = line_index;
            x = margin;
            y = margin + int(line_height_base * line_index + max_size * 0.9);
            yj = int(y + token.baseline_jitter * ss);
            probe = glyph_bbox_at(g, x, yj);
            glyph_w = std::max(1, probe.x1 - probe.x0);
        }
        while (probe.y1 >= image.h - margin) {
            Image expanded(image.w, image.h * 2, bg_color);
            expanded.paste(image, 0, 0);
            image = std::move(expanded);
            probe = glyph_bbox_at(g, x, yj);
        }
        BBox bbox;
        if (token.reverse) {
            double angle = token.rotation;
            if (angle == 0.0) {
                const Value* range = ctx.config.at("text").find("reverse_rotation_range");
                int lo = 170, hi = 190;
                if (range && range->is_list() && range->list.size() == 2) { lo = int(range->list[0].as_int()); hi = int(range->list[1].as_int()); }
                angle = double(ctx.py.randint(lo, hi));
            }
            bbox = draw_rotated_char(image, g, x, yj, text_color, angle);
        } else {
            draw_glyph(image, g, x, yj, text_color);
            bbox = glyph_bbox_at(g, x, yj);
        }
        GlyphRenderMeta meta;
        meta.cp = token.cp;
        meta.x0 = bbox.x0; meta.y0 = bbox.y0; meta.x1 = bbox.x1; meta.y1 = bbox.y1;
        meta.line_index = token.line_index;
        meta.font_size = int(font_size / ss);
        meta.reverse = token.reverse;
        glyphs.push_back(meta);
        x = int(x + glyph_w + token.kerning_jitter * ss);
        x = std::max(margin, x);
    }
    if (ss > 1) {
        image = image.lanczos_resize(cw, ch);
        for (auto& g : glyphs) {
            g.x0 = int(g.x0 / ss); g.y0 = int(g.y0 / ss);
            g.x1 = int(g.x1 / ss); g.y1 = int(g.y1 / ss);
        }
    }
    ctx.render = RenderResult{std::move(image), std::move(glyphs)};
    ctx.image = ctx.render.image;
    ctx.has_render = true;
    ctx.has_image = true;
}

// ------------------------------ fragment -------------------------------------
void stage_fragment(Context& ctx) {
    const Value* fc = ctx.config.find("fragment");
    if ((fc && fc->is_map() && fc->get("enable", Value::boolean(true)).as_bool(true) == false) ||
        !ctx.has_render || !ctx.has_image) return;
    if (!fc || !fc->is_map()) return;
    Image image = ctx.image;
    Color bg = to_color(ctx.config.at("canvas").get("background_color", Value::str("white")));
    int erase_width = std::max(1, int(fc->get("erase_width", Value::integer(2)).as_int()));
    double erase_ratio = std::max(0.0, fc->get("erase_ratio", Value::floating(0.05)).as_double());
    double stroke_prob = std::max(0.0, fc->get("stroke_fragmentation_prob", Value::floating(0.2)).as_double());
    double closed_prob = std::max(0.0, fc->get("closed_structure_break_prob", Value::floating(0.2)).as_double());
    std::string closed_str = fc->get("closed_structure_chars", Value::str("口日目田國囗回園圖器品問間門閩")).as_str();
    std::vector<uint32_t> closed_cps = utf8_decode(closed_str);
    std::set<uint32_t> closed_chars(closed_cps.begin(), closed_cps.end());
    int max_stroke = std::max(1, int(fc->get("max_stroke_fragments", Value::integer(2)).as_int()));
    int max_closed = std::max(1, int(fc->get("max_closed_breaks", Value::integer(1)).as_int()));

    const auto& glyphs = ctx.render.glyphs;
    if (glyphs.empty()) return;
    int fragment_count = std::max(1, int(glyphs.size() * erase_ratio));
    for (int i = 0; i < fragment_count; ++i) {
        const auto& glyph = glyphs[size_t(ctx.py.choice_size(glyphs.size()))];
        if (ctx.py.random() > stroke_prob) continue;
        int left = glyph.x0, top = glyph.y0, right = glyph.x1, bottom = glyph.y1;
        if (right - left < 3 || bottom - top < 3) continue;
        int frags = int(ctx.py.randint(1, max_stroke));
        for (int f = 0; f < frags; ++f) {
            int x1 = int(ctx.py.randint(left, std::max(left, right - 1)));
            int y1 = int(ctx.py.randint(top, std::max(top, bottom - 1)));
            int x2 = int(ctx.py.randint(left, std::max(left, right - 1)));
            int y2 = int(ctx.py.randint(top, std::max(top, bottom - 1)));
            image.line(x1, y1, x2, y2, bg, erase_width);
        }
    }
    for (const auto& glyph : glyphs) {
        if (!closed_chars.count(glyph.cp) || ctx.py.random() > closed_prob) continue;
        int left = glyph.x0, top = glyph.y0, right = glyph.x1, bottom = glyph.y1;
        int width = std::max(1, right - left), height = std::max(1, bottom - top);
        int cuts = int(ctx.py.randint(1, max_closed));
        for (int c = 0; c < cuts; ++c) {
            int cut_w = std::max(1, int(width * ctx.py.uniform(0.10, 0.25)));
            int cut_h = std::max(1, int(height * ctx.py.uniform(0.10, 0.25)));
            int cx = left + int(width * ctx.py.uniform(0.25, 0.55));
            int cy = top + int(height * ctx.py.uniform(0.25, 0.55));
            image.rect(cx, cy, cx + cut_w, cy + cut_h, bg);
        }
    }
    ctx.image = std::move(image);
}

// ------------------------------- perturb -------------------------------------
static int percentile70(const std::vector<uint8_t>& gray) {
    size_t hist[256] = {0};
    for (uint8_t v : gray) ++hist[v];
    size_t target = size_t(double(gray.size()) * 0.70);
    size_t acc = 0;
    for (int i = 0; i < 256; ++i) { acc += hist[i]; if (acc > target) return i; }
    return 255;
}

static void apply_edge_noise(Image& image, NoiseRNG& rng, double jitter_strength, double brightness_noise) {
    std::vector<uint8_t> edges = image.gray_edges();
    int threshold = percentile70(edges);
    std::vector<uint8_t> mask(size_t(image.w * image.h), 0);
    for (size_t i = 0; i < edges.size(); ++i) mask[i] = edges[i] > threshold ? 1 : 0;
    Image rolled;
    bool need_roll = jitter_strength > 0;
    double blend_ratio = std::min(0.35, std::max(0.05, jitter_strength * 2.0));
    if (need_roll) {
        int shift_x = int(std::max(-3.0, std::min(3.0, rng.normal(0, 2.0 * jitter_strength * 10))));
        int shift_y = int(std::max(-3.0, std::min(3.0, rng.normal(0, 2.0 * jitter_strength * 10))));
        rolled = image.rolled(shift_y, shift_x);
    }
    for (int y = 0; y < image.h; ++y)
        for (int x = 0; x < image.w; ++x) {
            size_t idx = size_t(y) * image.w + x;
            if (!mask[idx]) continue;
            uint8_t* p = image.at(x, y);
            double v[3] = {double(p[0]), double(p[1]), double(p[2])};
            if (jitter_strength > 0) {
                const uint8_t* r = rolled.at(x, y);
                for (int c = 0; c < 3; ++c) {
                    v[c] = (1.0 - blend_ratio) * v[c] + blend_ratio * (r ? double(r[c]) : 0.0);
                    v[c] += rng.normal(0, 255.0 * jitter_strength);
                }
            }
            if (brightness_noise > 0)
                for (int c = 0; c < 3; ++c) v[c] += rng.uniform(-brightness_noise, brightness_noise);
            p[0] = uint8_t(std::max(0.0, std::min(255.0, v[0])));
            p[1] = uint8_t(std::max(0.0, std::min(255.0, v[1])));
            p[2] = uint8_t(std::max(0.0, std::min(255.0, v[2])));
        }
}

static void apply_local_contrast_noise(Image& image, PyRandom& rng, double noise_strength, int patch_count) {
    if (noise_strength <= 0 || patch_count <= 0) return;
    for (int i = 0; i < patch_count; ++i) {
        int pw = std::max(8, int(image.w * rng.uniform(0.04, 0.14)));
        int ph = std::max(8, int(image.h * rng.uniform(0.03, 0.10)));
        int left = int(rng.randint(0, std::max(0, image.w - pw)));
        int top = int(rng.randint(0, std::max(0, image.h - ph)));
        double factor = std::max(0.2, 1.0 + rng.uniform(-noise_strength, noise_strength));
        image.enhance_contrast(left, top, left + pw, top + ph, factor);
    }
}

static void apply_watermark(Image& image, PyRandom& rng, FontManager& fm, const std::string& text,
                            int opacity, double density, double scale) {
    if (text.empty()) return;
    Image overlay(image.w, image.h, {255, 255, 255});
    for (int i = 0; i < image.w * image.h; ++i) overlay.px[size_t(i)*4+3] = 0;
    Color color{40, 40, 40};
    uint8_t alpha = uint8_t(std::max(0, std::min(255, opacity)));
    int step = std::max(16, int(std::sqrt(double(image.w) * image.h) * std::max(0.04, density)));
    int font_size = std::max(10, int(std::min(image.w, image.h) * std::max(0.02, scale * 0.05)));
    int offset_x = int(rng.randint(0, step)), offset_y = int(rng.randint(0, step));
    auto cps = utf8_decode(text);
    // Precompute the glyphs of the watermark string once (Pillow uses one font).
    std::vector<GlyphBitmap> glyphs;
    int text_w = 0;
    for (uint32_t cp : cps) {
        GlyphBitmap g = fm.get_font(cp, font_size);
        text_w += std::max(1, int(std::round(g.advance * g.scale)));
        glyphs.push_back(std::move(g));
    }
    for (int y = -step + offset_y; y < image.h + step; y += step)
        for (int x = -step + offset_x; x < image.w + step; x += step) {
            int pen = x;
            for (const auto& g : glyphs) {
                int baseline = int(std::round(y + g.ascent * g.scale));
                for (int gy = 0; gy < g.h; ++gy)
                    for (int gx = 0; gx < g.w; ++gx) {
                        uint8_t cov = g.alpha[size_t(gy)*g.w+gx];
                        if (cov == 0) continue;
                        overlay.set(pen + g.xoff + gx, baseline + g.yoff + gy,
                                    color.r, color.g, color.b,
                                    uint8_t(int(alpha) * int(cov) / 255));
                    }
                pen += std::max(1, int(std::round(g.advance * g.scale)));
            }
        }
    double rotation = rng.uniform(-6.0, 6.0);
    Image rotated = overlay.rotate(rotation, false);
    image.alpha_composite(rotated);
}

void stage_perturb(Context& ctx) {
    const Value* pc = ctx.config.find("perturb");
    if (!ctx.has_image || (pc && pc->get("enable", Value::boolean(true)).as_bool(true) == false)) return;
    if (!pc) return;
    apply_edge_noise(ctx.image, ctx.np,
        pc->get("edge_jitter_strength", Value::floating(0)).as_double(),
        pc->get("edge_brightness_noise", Value::floating(0)).as_double());
    apply_local_contrast_noise(ctx.image, ctx.py,
        pc->get("local_contrast_noise", Value::floating(0)).as_double(),
        int(pc->get("local_contrast_patches", Value::integer(0)).as_int()));
    if (pc->get("adversarial_watermark_enable", Value::boolean(true)).as_bool(true)) {
        FontManager fm(str_list(ctx.config.at("font").get("paths")),
                       str_list(ctx.config.at("font").get("directories")), true);
        apply_watermark(ctx.image, ctx.py, fm,
            pc->get("watermark_text", Value::str("anti7ocr")).as_str(),
            int(pc->get("watermark_opacity", Value::integer(18)).as_int()),
            pc->get("watermark_density", Value::floating(0.10)).as_double(),
            pc->get("watermark_scale", Value::floating(0.5)).as_double());
    }
}

// ------------------------------- export --------------------------------------
void stage_export(Context& ctx) {
    if (!ctx.has_image) throw std::runtime_error("Image is missing before export stage");
    auto it = ctx.metadata.find("output_path");
    if (it == ctx.metadata.end() || it->second.as_str().empty()) return;
    std::string path = it->second.as_str();
    std::string format = text(ctx.config, "export", "format", "PNG");
    int quality = numi(ctx.config, "export", "quality", 95);
    if (!write_image(path, ctx.image, format, quality)) throw std::runtime_error("failed to write image: " + path);
    ctx.metadata["saved_path"] = Value::str(path);
}

// ------------------------------ evaluate -------------------------------------
void stage_evaluate(Context& ctx) {
    auto it = ctx.metadata.find("evaluate_backend");
    if (it == ctx.metadata.end() || !ctx.has_image) return;
    BackendResult r = recognize(it->second.as_str(), ctx.image);
    Value v = Value::object();
    v.set("backend", Value::str(it->second.as_str()));
    v.set("recognized", Value::str(r.text));
    v.set("error", r.error.empty() ? Value::null() : Value::str(r.error));
    ctx.metadata["evaluation"] = v;
}

void run_pipeline(Context& ctx) {
    stage_layout(ctx);
    stage_render(ctx);
    stage_fragment(ctx);
    stage_perturb(ctx);
    stage_export(ctx);
    stage_evaluate(ctx);
}

} // namespace a7
