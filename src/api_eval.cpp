#include "anti7ocr.hpp"
#include "stb_image.h"
#include "stb_image_write.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <random>
#include <sstream>
#include <thread>
#include <chrono>
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace a7 {

static int64_t system_seed() {
    std::random_device rd;
    uint64_t v = (uint64_t(rd()) << 32) | uint64_t(rd());
    return int64_t(v % 2147483647ULL) + 1;
}
static std::string trim_copy(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char)s[a] <= ' ') ++a;
    while (b > a && (unsigned char)s[b-1] <= ' ') --b;
    return s.substr(a, b - a);
}
static std::string lower_copy_(std::string s) { std::transform(s.begin(), s.end(), s.begin(), ::tolower); return s; }

// ------------------------------- CER ----------------------------------------
double cer(const std::string& reference, const std::string& hypothesis) {
    auto a = utf8_decode(reference), b = utf8_decode(hypothesis);
    if (a.empty() && b.empty()) return 0.0;
    if (a.empty()) return 1.0;
    if (a == b) return 0.0;
    std::vector<int> prev(b.size() + 1), curr(b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j) prev[j] = int(j);
    for (size_t i = 1; i <= a.size(); ++i) {
        curr[0] = int(i);
        for (size_t j = 1; j <= b.size(); ++j) {
            int cost = a[i-1] == b[j-1] ? 0 : 1;
            curr[j] = std::min({prev[j] + 1, curr[j-1] + 1, prev[j-1] + cost});
        }
        std::swap(prev, curr);
    }
    return double(prev[b.size()]) / double(std::max<size_t>(1, a.size()));
}

// ---------------------------- HTTP client ------------------------------------
static std::string base64_encode(const std::string& in) {
    static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    size_t i = 0;
    while (i + 2 < in.size()) {
        uint32_t v = (uint8_t(in[i]) << 16) | (uint8_t(in[i+1]) << 8) | uint8_t(in[i+2]);
        out += tbl[(v >> 18) & 63]; out += tbl[(v >> 12) & 63];
        out += tbl[(v >> 6) & 63]; out += tbl[v & 63];
        i += 3;
    }
    if (i < in.size()) {
        uint32_t v = uint8_t(in[i]) << 16;
        if (i + 1 < in.size()) v |= uint8_t(in[i+1]) << 8;
        out += tbl[(v >> 18) & 63]; out += tbl[(v >> 12) & 63];
        out += (i + 1 < in.size()) ? tbl[(v >> 6) & 63] : '=';
        out += '=';
    }
    return out;
}

static bool http_post_json(const std::string& url, const std::string& body, std::string& response,
                           int timeout_sec = 10) {
    std::string rest = url;
    if (rest.rfind("http://", 0) == 0) rest = rest.substr(7);
    else if (rest.rfind("https://", 0) == 0) return false; // TLS client not bundled
    size_t slash = rest.find('/');
    std::string hostport = rest.substr(0, slash == std::string::npos ? rest.size() : slash);
    std::string path = slash == std::string::npos ? "/" : rest.substr(slash);
    std::string host = hostport; int port = 80;
    size_t colon = hostport.find(':');
    if (colon != std::string::npos) { host = hostport.substr(0, colon); port = std::stoi(hostport.substr(colon + 1)); }
    struct hostent* he = gethostbyname(host.c_str());
    if (!he || !he->h_addr_list[0]) return false;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return false;
    struct timeval tv{timeout_sec, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in addr{};
    addr.sin_family = AF_INET; addr.sin_port = htons(uint16_t(port));
    memcpy(&addr.sin_addr, he->h_addr_list[0], size_t(he->h_length));
    if (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) != 0) { close(fd); return false; }
    std::ostringstream req;
    req << "POST " << path << " HTTP/1.1\r\nHost: " << hostport
        << "\r\nContent-Type: application/json\r\nContent-Length: " << body.size()
        << "\r\nConnection: close\r\n\r\n" << body;
    std::string request = req.str();
    if (send(fd, request.data(), request.size(), 0) != ssize_t(request.size())) { close(fd); return false; }
    char buf[8192];
    std::string raw;
    ssize_t n;
    while ((n = recv(fd, buf, sizeof(buf), 0)) > 0) raw.append(buf, size_t(n));
    close(fd);
    size_t sep = raw.find("\r\n\r\n");
    if (sep == std::string::npos) return false;
    response = raw.substr(sep + 4);
    // Chunked transfer decoding
    if (raw.find("Transfer-Encoding: chunked") != std::string::npos) {
        std::string decoded, payload = response;
        size_t p = 0;
        while (p < payload.size()) {
            size_t eol = payload.find("\r\n", p);
            if (eol == std::string::npos) break;
            size_t chunk = 0;
            try { chunk = std::stoul(payload.substr(p, eol - p), nullptr, 16); } catch (...) { break; }
            if (chunk == 0) break;
            p = eol + 2;
            if (p + chunk > payload.size()) break;
            decoded += payload.substr(p, chunk);
            p += chunk + 2;
        }
        response = decoded;
    }
    return true;
}

// ---------------------------- OCR backends -----------------------------------
static std::string backend_name(const std::string& spec) {
    std::string n = lower_copy_(trim_copy(spec));
    if (n == "noop") return "static";
    if (n.rfind("static:", 0) == 0) return "static";
    if (n == "tesseract") return "tesseract";
    if (n == "cnocr") return "cnocr";
    return n;
}

BackendResult recognize(const std::string& backend_in, const Image& image) {
    std::string backend = trim_copy(backend_in);
    std::string low = lower_copy_(backend);
    if (low == "noop") return {"", ""};
    if (low.rfind("static:", 0) == 0) return {backend.substr(backend.find(':') + 1), ""};
    if (low == "tesseract") {
        std::string tmp = ".anti7ocr_ocr_" + std::to_string(getpid()) + ".png";
        if (!write_image(tmp, image, "PNG", 95)) return {"", "cannot write temporary image"};
        const char* env = getenv("ANTI7OCR_TESSERACT_LANG");
        std::string lang = env && *env ? env : "chi_tra+eng";
        for (char c : lang) if (!(isalnum((unsigned char)c) || c == '+' || c == '_')) return {"", "invalid tesseract language"};
        std::string cmd = "tesseract '" + tmp + "' stdout -l " + lang + " 2>/dev/null";
        std::string out;
        FILE* pipe = popen(cmd.c_str(), "r");
        if (!pipe) { std::remove(tmp.c_str()); return {"", "tesseract is not available"}; }
        char buf[4096];
        while (fgets(buf, sizeof(buf), pipe)) out += buf;
        int rc = pclose(pipe);
        std::remove(tmp.c_str());
        if (rc != 0) return {"", "tesseract failed (is 'tesseract-ocr' + 'chi_tra' installed?)"};
        return {trim_copy(out), ""};
    }
    if (low == "cnocr") {
        const char* env = getenv("CNOCR_ENDPOINT");
        std::string endpoint = env && *env ? env : "http://127.0.0.1:8080/ocr";
        Value req = Value::object();
        req.set("image", Value::str(base64_encode(png_bytes(image))));
        std::string resp;
        if (!http_post_json(endpoint, json_dump(req), resp))
            return {"", "cnocr endpoint not reachable: " + endpoint};
        try {
            Value v = parse_json(resp);
            if (v.is_map()) {
                const Value* t = v.find("text");
                if (t) return {t->as_str(), ""};
                const Value* r = v.find("results");
                if (r && r->is_list()) {
                    std::string joined;
                    for (const auto& item : r->list) {
                        const Value* t2 = item.find("text");
                        if (t2) joined += t2->as_str();
                    }
                    return {trim_copy(joined), ""};
                }
            }
            if (v.type == Value::Type::Str) return {v.s, ""};
        } catch (...) { return {"", "invalid cnocr response"}; }
        return {"", "cnocr response has no text field"};
    }
    return {"", "Unknown OCR backend: " + backend};
}

Value evaluate_images(const std::vector<std::string>& images,
                      const std::vector<std::string>& gt_texts,
                      const std::vector<std::string>& backends) {
    std::vector<std::string> names;
    for (const auto& b : backends) names.push_back(backend_name(b));
    std::map<std::string, double> sum;
    std::map<std::string, int> count;
    for (const auto& n : names) { sum[n] = 0; count[n] = 0; }
    Value samples = Value::array();
    size_t n = std::min(images.size(), gt_texts.size());
    for (size_t idx = 0; idx < n; ++idx) {
        Image image;
        // Load PNG/JPEG/WebP by delegating to stbi; only PNG is produced by this
        // toolkit, but the evaluator accepts any image readable via stbi.
        int w = 0, h = 0, channels = 0;
        unsigned char* data = stbi_load(images[idx].c_str(), &w, &h, &channels, 4);
        if (data) {
            image = Image(w, h);
            std::copy(data, data + size_t(w*h*4), image.px.begin());
            stbi_image_free(data);
        }
        Value sample = Value::object();
        sample.set("sample_id", Value::str("sample_" + [](size_t i){ char b[16]; snprintf(b, sizeof(b), "%04zu", i); return std::string(b); }(idx)));
        sample.set("ground_truth", Value::str(gt_texts[idx]));
        Value recognized = Value::object(), scores = Value::object(), errors = Value::object();
        for (size_t bi = 0; bi < backends.size(); ++bi) {
            BackendResult r = recognize(backends[bi], image);
            double score = r.error.empty() ? cer(gt_texts[idx], r.text) : 1.0;
            recognized.set(names[bi], Value::str(r.text));
            scores.set(names[bi], Value::floating(score));
            if (!r.error.empty()) errors.set(names[bi], Value::str(r.error));
            sum[names[bi]] += score; ++count[names[bi]];
        }
        sample.set("recognized", recognized);
        sample.set("cer", scores);
        sample.set("errors", errors);
        samples.list.push_back(sample);
    }
    Value avg = Value::object();
    for (const auto& kv : sum) avg.set(kv.first, Value::floating(count[kv.first] ? kv.second / count[kv.first] : 0.0));
    Value out = Value::object();
    out.set("avg_cer", avg);
    out.set("sample_count", Value::integer(int64_t(samples.list.size())));
    out.set("samples", samples);
    return out;
}

// ------------------------- Sensitive keyword check ---------------------------
Value run_sensitive_check(const Image& image, const Value& cfg) {
    Value out = Value::object();
    bool enabled = cfg.get("enable", Value::boolean(false)).as_bool();
    std::string backend = cfg.get("backend", Value::str("tesseract")).as_str();
    out.set("enabled", Value::boolean(enabled));
    out.set("backend", enabled ? Value::str(backend) : Value::null());
    out.set("recognized_text", Value::str(""));
    out.set("detected", Value::boolean(false));
    out.set("detected_keywords", Value::array());
    out.set("error", Value::null());
    if (!enabled) return out;
    std::vector<std::string> keywords;
    const Value* kw = cfg.find("keywords");
    if (kw && kw->is_list()) for (const auto& k : kw->list) { std::string s = k.as_str(); if (!trim_copy(s).empty()) keywords.push_back(s); }
    if (keywords.empty()) { out.set("error", Value::str("No keywords configured")); return out; }
    BackendResult r = recognize(backend, image);
    if (!r.error.empty()) { out.set("error", Value::str(r.error)); return out; }
    out.set("recognized_text", Value::str(r.text));
    bool case_sensitive = cfg.get("case_sensitive", Value::boolean(true)).as_bool(true);
    std::string hay = case_sensitive ? r.text : lower_copy_(r.text);
    Value detected = Value::array();
    for (const auto& k : keywords) {
        std::string needle = case_sensitive ? k : lower_copy_(k);
        if (hay.find(needle) != std::string::npos) detected.list.push_back(Value::str(k));
    }
    out.set("detected_keywords", detected);
    out.set("detected", Value::boolean(!detected.list.empty()));
    return out;
}

// ------------------------------ generate ------------------------------------
static Value metadata_value(const std::map<std::string, Value>& m) {
    Value v = Value::object();
    for (const auto& kv : m) v.set(kv.first, kv.second);
    return v;
}

GenerationResult generate(const GenOptions& opt) {
    int64_t runtime_seed = opt.has_seed ? opt.seed : system_seed();
    Value resolved = resolve_config(opt.preset, opt.config_path, opt.config);
    if (!opt.output_format.empty()) {
        Value* exp = resolved.find("export");
        if (!exp || !exp->is_map()) resolved.set("export", Value::object());
        resolved.find("export")->set("format", Value::str(opt.output_format));
    }
    Value sc = resolved.get("sensitive_check", Value::object());
    std::string mode = lower_copy_(sc.get("mode", Value::str("warn")).as_str());
    if (mode != "warn" && mode != "retry") throw std::runtime_error("sensitive_check.mode must be one of: warn, retry");
    int max_attempts = std::max(1, int(sc.get("max_attempts", Value::integer(1)).as_int()));

    GenerationResult result;
    result.seed = runtime_seed;
    Value last_sensitive;
    for (int attempt = 0; attempt < max_attempts; ++attempt) {
        int64_t attempt_seed = runtime_seed + attempt;
        Context ctx;
        ctx.text = opt.text;
        ctx.config = resolved;
        ctx.py.seed_with(attempt_seed);
        ctx.np = NoiseRNG(uint64_t(attempt_seed));
        ctx.seed = attempt_seed;
        ctx.metadata["attempt"] = Value::integer(attempt + 1);
        if (!opt.output_path.empty()) ctx.metadata["output_path"] = Value::str(opt.output_path);
        run_pipeline(ctx);
        result.image = ctx.image;
        result.output_path = ctx.metadata.count("saved_path") ? ctx.metadata["saved_path"].as_str() : "";
        last_sensitive = run_sensitive_check(ctx.image, sc);
        ctx.metadata["sensitive_check"] = last_sensitive;
        result.metadata = metadata_value(ctx.metadata);
        if (!last_sensitive.get("enabled").as_bool()) break;
        if (!last_sensitive.get("detected").as_bool()) break;
        if (mode == "warn") break;
    }
    result.metadata.set("attempt_count", Value::integer(result.metadata.get("attempt", Value::integer(1)).as_int()));
    if (!last_sensitive.is_null()) result.metadata.set("sensitive_check", last_sensitive);
    return result;
}

Value generate_batch(const GenOptions& base, const std::string& input_path,
                      const std::string& output_dir, const std::string& seed_strategy) {
    if (seed_strategy != "incremental" && seed_strategy != "random")
        throw std::runtime_error("Unknown seed_strategy: " + seed_strategy);
    std::string content = read_file(input_path);
    std::vector<std::string> texts;
    std::istringstream in(content);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty() && line.size() >= 3 && (unsigned char)line[0] == 0xEF) {
            // strip UTF-8 BOM
            static const std::string bom = "\xEF\xBB\xBF";
            if (line.compare(0, 3, bom) == 0) line = line.substr(3);
        }
        if (!trim_copy(line).empty()) texts.push_back(line);
    }
    ensure_dir(output_dir);
    int64_t base_seed = base.has_seed ? base.seed : system_seed();
    Value items = Value::array();
    std::string manifest;
    std::string ext = lower_copy_(base.output_format.empty() ? "PNG" : base.output_format);
    for (size_t idx = 0; idx < texts.size(); ++idx) {
        int64_t item_seed = seed_strategy == "incremental" ? base_seed + int64_t(idx) : system_seed();
        char name[64];
        snprintf(name, sizeof(name), "sample_%04zu.%s", idx, ext.c_str());
        std::string output_path = join_path(output_dir, name);
        GenOptions opt = base;
        opt.text = texts[idx];
        opt.has_seed = true;
        opt.seed = item_seed;
        opt.output_path = output_path;
        GenerationResult r = generate(opt);
        Value item = Value::object();
        char id[32]; snprintf(id, sizeof(id), "sample_%04zu", idx);
        item.set("id", Value::str(id));
        item.set("text", Value::str(texts[idx]));
        item.set("seed", Value::integer(item_seed));
        item.set("output_path", Value::str(r.output_path));
        items.list.push_back(item);
        manifest += json_dump(item) + "\n";
    }
    std::string manifest_path = join_path(output_dir, "manifest.jsonl");
    if (!write_file(manifest_path, manifest)) throw std::runtime_error("cannot write manifest");
    Value out = Value::object();
    out.set("items", Value::integer(int64_t(items.list.size())));
    out.set("manifest_path", Value::str(manifest_path));
    return out;
}

Value font_check(const std::string& text, const std::vector<std::string>& paths,
                 const std::vector<std::string>& dirs, int size) {
    FontManager fm(paths, dirs, true);
    return fm.inspect_text_coverage(text, size);
}

} // namespace a7
