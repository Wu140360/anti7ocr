#include "anti7ocr.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <sys/stat.h>
#include <dirent.h>

namespace a7 {

// ---------------------------- Value ----------------------------------------
double Value::as_double(double fallback) const {
    switch (type) {
        case Type::Double: return d;
        case Type::Int: return double(i);
        case Type::Bool: return b ? 1.0 : 0.0;
        case Type::Str: { try { return std::stod(s); } catch (...) { return fallback; } }
        default: return fallback;
    }
}
int64_t Value::as_int(int64_t fallback) const {
    switch (type) {
        case Type::Int: return i;
        case Type::Double: return int64_t(d);
        case Type::Bool: return b ? 1 : 0;
        case Type::Str: { try { return std::stoll(s); } catch (...) { return fallback; } }
        default: return fallback;
    }
}
bool Value::as_bool(bool fallback) const {
    switch (type) {
        case Type::Bool: return b;
        case Type::Int: return i != 0;
        case Type::Double: return d != 0.0;
        case Type::Str: return s == "true" || s == "True" || s == "yes" || s == "on" || s == "1";
        default: return fallback;
    }
}
std::string Value::as_str(const std::string& fallback) const {
    if (type == Type::Str) return s;
    if (type == Type::Int) return std::to_string(i);
    if (type == Type::Bool) return b ? "true" : "false";
    if (type == Type::Double) { std::ostringstream o; o << d; return o.str(); }
    return fallback;
}
const Value* Value::find(const std::string& key) const {
    if (type != Type::Map) return nullptr;
    auto it = map.find(key);
    return it == map.end() ? nullptr : &it->second;
}
Value* Value::find(const std::string& key) {
    if (type != Type::Map) return nullptr;
    auto it = map.find(key);
    return it == map.end() ? nullptr : &it->second;
}
const Value& Value::at(const std::string& key) const {
    static Value empty;
    auto it = map.find(key);
    return it == map.end() ? empty : it->second;
}
Value Value::get(const std::string& key, Value fallback) const {
    const Value* p = find(key);
    return p ? *p : fallback;
}

// ------------------------- JSON dumping ------------------------------------
static std::string json_escape(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            default:
                if (c < 0x20) { char buf[8]; snprintf(buf, sizeof(buf), "\\u%04x", c); out += buf; }
                else out += char(c);
        }
    }
    return out;
}

std::string json_dump(const Value& v, bool pretty, int depth) {
    const std::string pad = pretty ? std::string((depth + 1) * 2, ' ') : "";
    const std::string pad_end = pretty ? std::string(depth * 2, ' ') : "";
    const char* nl = pretty ? "\n" : "";
    const char* sep = pretty ? ": " : ":";
    switch (v.type) {
        case Value::Type::Null: return "null";
        case Value::Type::Bool: return v.b ? "true" : "false";
        case Value::Type::Int: return std::to_string(v.i);
        case Value::Type::Double: {
            std::ostringstream o; o << std::setprecision(12) << v.d;
            std::string s = o.str();
            if (s.find('.') == std::string::npos && s.find('e') == std::string::npos) s += ".0";
            return s;
        }
        case Value::Type::Str: return "\"" + json_escape(v.s) + "\"";
        case Value::Type::List: {
            if (v.list.empty()) return "[]";
            std::string out = std::string("[") + nl;
            for (size_t i = 0; i < v.list.size(); ++i) {
                out += pad + json_dump(v.list[i], pretty, depth + 1);
                if (i + 1 < v.list.size()) out += ",";
                out += nl;
            }
            return out + pad_end + "]";
        }
        case Value::Type::Map: {
            if (v.map.empty()) return "{}";
            std::string out = std::string("{") + nl;
            size_t i = 0;
            for (const auto& kv : v.map) {
                out += pad + "\"" + json_escape(kv.first) + "\"" + sep + json_dump(kv.second, pretty, depth + 1);
                if (++i < v.map.size()) out += ",";
                out += nl;
            }
            return out + pad_end + "}";
        }
    }
    return "null";
}

// ------------------------- JSON parsing ------------------------------------
class JsonParser {
public:
    explicit JsonParser(const std::string& s) : s_(s) {}
    Value parse() { skip(); Value v = value(); return v; }
private:
    const std::string& s_;
    size_t p_ = 0;
    void skip() { while (p_ < s_.size() && (unsigned char)s_[p_] <= ' ') ++p_; }
    bool eat(char c) { skip(); if (p_ < s_.size() && s_[p_] == c) { ++p_; return true; } return false; }
    [[noreturn]] void fail() { throw std::runtime_error("invalid JSON at offset " + std::to_string(p_)); }
    Value value() {
        skip();
        if (p_ >= s_.size()) fail();
        char c = s_[p_];
        if (c == '{') return object();
        if (c == '[') return array();
        if (c == '"') return Value::str(string());
        if (c == 't' || c == 'f' || c == 'n') return literal();
        return number();
    }
    Value object() {
        Value v = Value::object();
        ++p_; skip();
        if (eat('}')) return v;
        while (true) {
            skip();
            if (p_ >= s_.size() || s_[p_] != '"') fail();
            std::string key = string();
            if (!eat(':')) fail();
            v.set(key, value());
            if (eat('}')) break;
            if (!eat(',')) fail();
        }
        return v;
    }
    Value array() {
        Value v = Value::array();
        ++p_; skip();
        if (eat(']')) return v;
        while (true) {
            v.list.push_back(value());
            if (eat(']')) break;
            if (!eat(',')) fail();
        }
        return v;
    }
    std::string string() {
        std::string out;
        ++p_; // opening quote
        while (p_ < s_.size()) {
            char c = s_[p_++];
            if (c == '"') return out;
            if (c != '\\') { out += c; continue; }
            if (p_ >= s_.size()) fail();
            char e = s_[p_++];
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'u': {
                    if (p_ + 4 > s_.size()) fail();
                    uint32_t cp = uint32_t(std::stoul(s_.substr(p_, 4), nullptr, 16));
                    p_ += 4;
                    if (cp >= 0xD800 && cp <= 0xDBFF && p_ + 6 <= s_.size() && s_[p_] == '\\' && s_[p_+1] == 'u') {
                        uint32_t lo = uint32_t(std::stoul(s_.substr(p_ + 2, 4), nullptr, 16));
                        p_ += 6;
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    out += utf8_encode(cp);
                    break;
                }
                default: fail();
            }
        }
        fail();
    }
    Value literal() {
        if (s_.compare(p_, 4, "true") == 0) { p_ += 4; return Value::boolean(true); }
        if (s_.compare(p_, 5, "false") == 0) { p_ += 5; return Value::boolean(false); }
        if (s_.compare(p_, 4, "null") == 0) { p_ += 4; return Value::null(); }
        fail();
    }
    Value number() {
        size_t start = p_;
        while (p_ < s_.size() && (isdigit((unsigned char)s_[p_]) || s_[p_] == '-' || s_[p_] == '+' ||
                                  s_[p_] == '.' || s_[p_] == 'e' || s_[p_] == 'E')) ++p_;
        std::string tok = s_.substr(start, p_ - start);
        if (tok.empty()) fail();
        if (tok.find_first_of(".eE") != std::string::npos) return Value::floating(std::stod(tok));
        return Value::integer(std::stoll(tok));
    }
};

Value parse_json(const std::string& text) { return JsonParser(text).parse(); }

// ------------------------- YAML parsing ------------------------------------
// The project's config files use a small, well-defined YAML subset:
// nested mappings, inline [a, b, c] sequences, quoted strings, numbers,
// booleans and nulls. This parser covers that subset exactly.
static std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char)s[a] <= ' ') ++a;
    while (b > a && (unsigned char)s[b - 1] <= ' ') --b;
    return s.substr(a, b - a);
}

static std::string strip_comment(const std::string& s) {
    bool in_single = false, in_double = false;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c == '\'' && !in_double) in_single = !in_single;
        else if (c == '"' && !in_single) in_double = !in_double;
        else if (c == '#' && !in_single && !in_double && (i == 0 || (unsigned char)s[i-1] <= ' ')) return s.substr(0, i);
    }
    return s;
}

static Value yaml_scalar(const std::string& raw) {
    std::string s = trim(strip_comment(raw));
    if (s.empty()) return Value::null();
    if (s.size() >= 2 && ((s.front() == '"' && s.back() == '"') || (s.front() == '\'' && s.back() == '\''))) {
        std::string inner = s.substr(1, s.size() - 2);
        if (s.front() == '"') {
            std::string out;
            for (size_t i = 0; i < inner.size(); ++i) {
                if (inner[i] == '\\' && i + 1 < inner.size()) {
                    char e = inner[++i];
                    out += (e == 'n') ? '\n' : (e == 't') ? '\t' : e;
                } else out += inner[i];
            }
            return Value::str(out);
        }
        return Value::str(inner);
    }
    if (s.front() == '[' && s.back() == ']') {
        Value v = Value::array();
        std::string inner = s.substr(1, s.size() - 2);
        size_t start = 0;
        int depth = 0;
        bool quote = false;
        for (size_t i = 0; i <= inner.size(); ++i) {
            if (i < inner.size()) {
                char c = inner[i];
                if (c == '"' || c == '\'') quote = !quote;
                else if (!quote && (c == '[' || c == '{')) ++depth;
                else if (!quote && (c == ']' || c == '}')) --depth;
            }
            if (i == inner.size() || (inner[i] == ',' && depth == 0 && !quote)) {
                std::string part = trim(inner.substr(start, i - start));
                if (!part.empty()) v.list.push_back(yaml_scalar(part));
                start = i + 1;
            }
        }
        return v;
    }
    std::string lower = s;
    std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
    if (lower == "true" || lower == "yes" || lower == "on") return Value::boolean(true);
    if (lower == "false" || lower == "no" || lower == "off") return Value::boolean(false);
    if (lower == "null" || lower == "~" || s == "[]") return s == "[]" ? Value::array() : Value::null();
    bool numeric = true;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (!(isdigit((unsigned char)c) || c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E')) { numeric = false; break; }
    }
    if (numeric) {
        try {
            if (s.find_first_of(".eE") != std::string::npos) return Value::floating(std::stod(s));
            return Value::integer(std::stoll(s));
        } catch (...) { /* fall through to string */ }
    }
    return Value::str(s);
}

struct YLine { int indent; std::string text; };

static Value parse_yaml_block(const std::vector<YLine>& lines, size_t& idx, int indent) {
    Value result = Value::object();
    while (idx < lines.size()) {
        const YLine& ln = lines[idx];
        if (ln.indent < indent) break;
        if (ln.indent > indent) { ++idx; continue; }
        std::string text = trim(strip_comment(ln.text));
        if (text.empty()) { ++idx; continue; }
        if (text.rfind("- ", 0) == 0) { // block sequence of scalars
            Value arr = Value::array();
            while (idx < lines.size() && lines[idx].indent == indent) {
                std::string t = trim(strip_comment(lines[idx].text));
                if (t.rfind("- ", 0) != 0) break;
                arr.list.push_back(yaml_scalar(t.substr(2)));
                ++idx;
            }
            return arr;
        }
        size_t colon = text.find(':');
        if (colon == std::string::npos) { ++idx; continue; }
        std::string key = trim(text.substr(0, colon));
        std::string rest = trim(text.substr(colon + 1));
        ++idx;
        if (!rest.empty()) {
            result.set(key, yaml_scalar(rest));
        } else if (idx < lines.size() && lines[idx].indent > indent) {
            int child_indent = lines[idx].indent;
            result.set(key, parse_yaml_block(lines, idx, child_indent));
        } else {
            result.set(key, Value::null());
        }
    }
    return result;
}

Value parse_yaml(const std::string& text) {
    std::vector<YLine> lines;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t a = 0;
        while (a < line.size() && line[a] == ' ') ++a;
        if (a < line.size() && line[a] == '\t') throw std::runtime_error("YAML tabs are not supported");
        std::string body = trim(strip_comment(line.substr(a)));
        if (body.empty() || body[0] == '#') continue;
        lines.push_back({int(a), body});
    }
    size_t idx = 0;
    Value v = parse_yaml_block(lines, idx, lines.empty() ? 0 : lines[0].indent);
    if (!v.is_map()) throw std::runtime_error("YAML config must be a mapping object");
    return v;
}

void deep_merge(Value& base, const Value& override_) {
    if (!override_.is_map()) return;
    for (const auto& kv : override_.map) {
        if (kv.second.is_map() && base.is_map()) {
            Value* child = base.find(kv.first);
            if (child && child->is_map()) { deep_merge(*child, kv.second); continue; }
        }
        if (base.type != Value::Type::Map) base = Value::object();
        base.set(kv.first, kv.second);
    }
}

// -------------------- Defaults & presets (mirrors presets.py) ---------------
static const char* kDefaultYaml = R"YAML(
text:
  unicode_normalization: NFC
  enable_char_to_pinyin: true
  char_to_pinyin_ratio: 0.10
  enable_char_reverse: true
  char_reverse_ratio: 0.10
  reverse_rotation_range: [170, 190]
canvas:
  width: 1280
  height: 720
  margin: 24
  background_color: [255, 255, 255]
  text_color: [20, 20, 20]
  supersample: 2
  dpi: 96
layout:
  max_chars_per_line: 36
  line_height_multiplier: 1.35
  micro_kerning_jitter: 1.25
  baseline_jitter: 1.50
  character_scale_jitter: 0.08
font:
  paths: []
  directories: []
  fallback_to_default: true
  min_size: 28
  max_size: 46
background:
  enable: true
  density: 0.15
  min_font_size: 10
  max_font_size: 24
  foreground: [130, 130, 130]
fragment:
  enable: true
  stroke_fragmentation_prob: 0.28
  closed_structure_break_prob: 0.30
  closed_structure_chars: "口日目田國囗回園圖器品問間門閩"
  erase_width: 2
  erase_ratio: 0.08
  max_stroke_fragments: 2
  max_closed_breaks: 1
perturb:
  enable: true
  edge_jitter_strength: 0.07
  edge_brightness_noise: 16
  local_contrast_noise: 0.15
  local_contrast_patches: 18
  adversarial_watermark_enable: true
  watermark_text: anti7ocr
  watermark_opacity: 22
  watermark_density: 0.16
  watermark_scale: 0.60
export:
  format: PNG
  quality: 95
sensitive_check:
  enable: false
  backend: tesseract
  keywords: []
  case_sensitive: true
  mode: warn
  max_attempts: 1
)YAML";

static const std::map<std::string, const char*>& preset_yaml() {
    static const std::map<std::string, const char*> m = {
        {"tw_readable", R"YAML(
text: {char_to_pinyin_ratio: 0.08, char_reverse_ratio: 0.08}
fragment: {stroke_fragmentation_prob: 0.18, closed_structure_break_prob: 0.20}
perturb: {edge_jitter_strength: 0.05, edge_brightness_noise: 10, local_contrast_noise: 0.10, watermark_opacity: 16}
)YAML"},
        {"tw_balanced", R"YAML(
text: {char_to_pinyin_ratio: 0.10, char_reverse_ratio: 0.12}
layout: {micro_kerning_jitter: 1.5, baseline_jitter: 1.6, character_scale_jitter: 0.10}
fragment: {stroke_fragmentation_prob: 0.24, closed_structure_break_prob: 0.26, max_stroke_fragments: 2, max_closed_breaks: 1}
perturb: {edge_jitter_strength: 0.08, edge_brightness_noise: 14, local_contrast_noise: 0.16, local_contrast_patches: 20, watermark_opacity: 20}
)YAML"},
        {"tw_aggressive", R"YAML(
text: {char_to_pinyin_ratio: 0.14, char_reverse_ratio: 0.16}
fragment: {stroke_fragmentation_prob: 0.35, closed_structure_break_prob: 0.36}
perturb: {edge_jitter_strength: 0.12, edge_brightness_noise: 26, local_contrast_noise: 0.25, watermark_opacity: 28}
)YAML"},
        {"tw_hardened", R"YAML(
text: {char_to_pinyin_ratio: 0.18, char_reverse_ratio: 0.20}
layout: {micro_kerning_jitter: 2.2, baseline_jitter: 2.2, character_scale_jitter: 0.14}
background: {density: 0.22}
fragment: {stroke_fragmentation_prob: 0.40, closed_structure_break_prob: 0.44, erase_ratio: 0.10, max_stroke_fragments: 3, max_closed_breaks: 2}
perturb: {edge_jitter_strength: 0.15, edge_brightness_noise: 30, local_contrast_noise: 0.30, local_contrast_patches: 24, watermark_opacity: 34, watermark_density: 0.22, watermark_scale: 0.75}
)YAML"},
    };
    return m;
}

Value default_config() { return parse_yaml(kDefaultYaml); }

std::vector<std::string> preset_names() {
    std::vector<std::string> out;
    for (const auto& kv : preset_yaml()) out.push_back(kv.first);
    std::sort(out.begin(), out.end());
    return out;
}

Value build_preset(const std::string& name) {
    Value cfg = default_config();
    const auto& m = preset_yaml();
    auto it = m.find(name.empty() ? "tw_readable" : name);
    if (it != m.end()) {
        // Inline-map form is expanded to block form for the same YAML subset.
        std::string expanded;
        std::istringstream in(it->second);
        std::string line;
        while (std::getline(in, line)) {
            std::string body = trim(line);
            if (body.empty()) continue;
            size_t colon = body.find(':');
            std::string section = body.substr(0, colon);
            std::string rest = trim(body.substr(colon + 1));
            expanded += section + ":\n";
            if (rest.size() >= 2 && rest.front() == '{' && rest.back() == '}') {
                std::string inner = rest.substr(1, rest.size() - 2);
                size_t start = 0;
                for (size_t i = 0; i <= inner.size(); ++i) {
                    if (i == inner.size() || inner[i] == ',') {
                        expanded += "  " + trim(inner.substr(start, i - start)) + "\n";
                        start = i + 1;
                    }
                }
            }
        }
        deep_merge(cfg, parse_yaml(expanded));
    }
    return cfg;
}

Value resolve_config(const std::string& preset, const std::string& yaml_path, const Value& overrides) {
    Value cfg = build_preset(preset);
    if (!yaml_path.empty() && file_exists(yaml_path)) deep_merge(cfg, parse_yaml(read_file(yaml_path)));
    deep_merge(cfg, overrides);
    return cfg;
}

// ---------------------------- Filesystem ------------------------------------
std::string read_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open file: " + path);
    std::ostringstream ss; ss << f.rdbuf();
    return ss.str();
}
bool write_file(const std::string& path, const std::string& data) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(data.data(), std::streamsize(data.size()));
    return bool(f);
}
void ensure_dir(const std::string& path) {
    if (path.empty()) return;
    std::string cur;
    for (size_t i = 0; i <= path.size(); ++i) {
        if (i == path.size() || path[i] == '/') {
            if (!cur.empty() && cur != "." && cur != "..") mkdir(cur.c_str(), 0755);
            if (i < path.size()) cur += '/';
        } else cur += path[i];
    }
}
bool file_exists(const std::string& path) {
    struct stat st{};
    return stat(path.c_str(), &st) == 0;
}
std::string join_path(const std::string& a, const std::string& b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    if (a.back() == '/') return a + b;
    return a + "/" + b;
}
std::vector<std::string> list_files(const std::string& dir, const std::string& suffix) {
    std::vector<std::string> out;
    DIR* d = opendir(dir.c_str());
    if (!d) return out;
    struct dirent* e;
    while ((e = readdir(d)) != nullptr) {
        std::string name = e->d_name;
        if (suffix.empty() || (name.size() >= suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0))
            out.push_back(join_path(dir, name));
    }
    closedir(d);
    std::sort(out.begin(), out.end());
    return out;
}

std::string app_root() {
    const char* env = getenv("ANTI7OCR_ROOT");
    if (env && *env) return std::string(env);
    return ".";
}

} // namespace a7
