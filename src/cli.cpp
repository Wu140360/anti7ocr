#include "anti7ocr.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <thread>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace a7 {

static const char* kVersion = "0.1.0-cpp17";

// --------------------------- CLI option parsing ------------------------------
class Args {
public:
    std::vector<std::string> positional;
    std::map<std::string, std::vector<std::string>> opts;
    explicit Args(int argc, char** argv, int start = 2) {
        for (int i = start; i < argc; ++i) {
            std::string a = argv[i];
            if (a.rfind("--", 0) == 0) {
                std::string key = a.substr(2);
                std::string value = "true";
                size_t eq = key.find('=');
                if (eq != std::string::npos) { value = key.substr(eq + 1); key = key.substr(0, eq); }
                if (key == "sensitive-check") { opts["sensitive-check"] = {"true"}; continue; }
                if (key == "no-sensitive-check") { opts["sensitive-check"] = {"false"}; continue; }
                if (eq == std::string::npos && i + 1 < argc && std::string(argv[i+1]).rfind("--", 0) != 0)
                    value = argv[++i];
                opts[key].push_back(value);
            } else positional.push_back(a);
        }
    }
    bool has(const std::string& k) const { return opts.count(k) > 0; }
    std::string str(const std::string& k, const std::string& def = "") const {
        auto it = opts.find(k);
        return (it == opts.end() || it->second.empty()) ? def : it->second.back();
    }
    int64_t integer(const std::string& k, int64_t def = -1) const {
        auto it = opts.find(k);
        if (it == opts.end() || it->second.empty()) return def;
        try { return std::stoll(it->second.back()); } catch (...) { return def; }
    }
    std::vector<std::string> all(const std::string& k) const {
        auto it = opts.find(k);
        return it == opts.end() ? std::vector<std::string>{} : it->second;
    }
};

static void echo_json(const Value& v, bool pretty = false, bool newline = true) {
    std::string s = json_dump(v, pretty);
    fwrite(s.data(), 1, s.size(), stdout);
    if (newline) fputc('\n', stdout);
}

static Value build_sensitive_override(const Args& args) {
    bool enable_set = args.has("sensitive-check");
    auto keywords = args.all("sensitive-keyword");
    bool has = enable_set || !keywords.empty() || args.has("sensitive-mode") ||
               args.has("sensitive-max-attempts") || args.has("sensitive-backend");
    if (!has) return Value::object();
    Value sc = Value::object();
    if (enable_set) sc.set("enable", Value::boolean(args.str("sensitive-check") != "false"));
    if (!keywords.empty()) {
        Value list = Value::array();
        for (const auto& k : keywords) list.list.push_back(Value::str(k));
        sc.set("keywords", list);
    }
    if (args.has("sensitive-mode")) sc.set("mode", Value::str(args.str("sensitive-mode")));
    if (args.has("sensitive-max-attempts")) sc.set("max_attempts", Value::integer(args.integer("sensitive-max-attempts", 1)));
    if (args.has("sensitive-backend")) sc.set("backend", Value::str(args.str("sensitive-backend")));
    Value out = Value::object();
    out.set("sensitive_check", sc);
    return out;
}

static std::string check_format(const Args& args) {
    std::string f = args.str("format", "PNG");
    std::transform(f.begin(), f.end(), f.begin(), ::toupper);
    if (f != "PNG" && f != "JPEG" && f != "WEBP") throw std::runtime_error("format must be one of PNG/JPEG/WEBP");
    return f;
}

static int cmd_preset(int argc, char** argv) {
    if (argc < 3) throw std::runtime_error("usage: preset list|show <name>");
    std::string sub = argv[2];
    if (sub == "list") {
        Value v = Value::object(); Value list = Value::array();
        for (const auto& n : preset_names()) list.list.push_back(Value::str(n));
        v.set("presets", list); echo_json(v);
    } else if (sub == "show") {
        if (argc < 4) throw std::runtime_error("usage: preset show <name>");
        echo_json(build_preset(argv[3]), true);
    } else throw std::runtime_error("unknown preset subcommand: " + sub);
    return 0;
}

static int cmd_generate(int argc, char** argv) {
    Args a(argc, argv, 2);
    std::string text = a.str("text");
    if (text.empty() && a.has("text-file")) text = read_file(a.str("text-file"));
    if (text.empty() && !a.has("text-file")) throw std::runtime_error("Either --text or --text-file must be provided.");
    if (!a.has("output")) throw std::runtime_error("--output is required");
    GenOptions opt;
    opt.text = text;
    opt.config = build_sensitive_override(a);
    opt.preset = a.str("preset");
    opt.config_path = a.str("config");
    int64_t seed = a.integer("seed");
    opt.has_seed = a.has("seed");
    opt.seed = seed;
    opt.output_path = a.str("output");
    opt.output_format = check_format(a);
    GenerationResult r = generate(opt);
    Value out = Value::object();
    out.set("seed", Value::integer(r.seed));
    out.set("output_path", Value::str(r.output_path));
    echo_json(out);
    return 0;
}

static int cmd_batch(int argc, char** argv) {
    Args a(argc, argv, 2);
    if (!a.has("input-file")) throw std::runtime_error("--input-file is required");
    GenOptions opt;
    opt.config = build_sensitive_override(a);
    opt.preset = a.str("preset");
    opt.config_path = a.str("config");
    opt.has_seed = a.has("base-seed");
    opt.seed = a.integer("base-seed");
    opt.output_format = check_format(a);
    Value out = generate_batch(opt, a.str("input-file"), a.str("output-dir", "outputs"), a.str("seed-strategy", "incremental"));
    echo_json(out);
    return 0;
}

static int cmd_eval(int argc, char** argv) {
    Args a(argc, argv, 2);
    if (!a.has("manifest")) throw std::runtime_error("--manifest is required");
    std::vector<std::string> images, texts;
    std::istringstream in(read_file(a.str("manifest")));
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] != '{') continue;
        Value item = parse_json(line);
        std::string path = item.get("output_path").as_str();
        if (path.empty()) continue;
        images.push_back(path);
        texts.push_back(item.get("text").as_str());
    }
    std::vector<std::string> backends = a.all("backend");
    if (backends.empty()) backends.push_back("tesseract");
    Value payload = evaluate_images(images, texts, backends);
    if (a.has("report")) {
        std::string path = a.str("report");
        size_t slash = path.find_last_of('/');
        if (slash != std::string::npos) ensure_dir(path.substr(0, slash));
        if (!write_file(path, json_dump(payload, true))) throw std::runtime_error("cannot write report");
        payload.set("report_path", Value::str(path));
    }
    echo_json(payload);
    return 0;
}

static int cmd_font_check(int argc, char** argv) {
    Args a(argc, argv, 2);
    if (!a.has("text")) throw std::runtime_error("--text is required");
    echo_json(font_check(a.str("text"), a.all("font-path"), a.all("font-dir"), int(a.integer("size", 24))));
    return 0;
}

static int cmd_compat(int argc, char** argv) {
    // AntiOcr-compatible call semantics: AntiOcr()(texts, font_fp=..., ratios...)
    Args a(argc, argv, 2);
    GenOptions opt;
    opt.text = a.str("text");
    if (opt.text.empty()) throw std::runtime_error("--text is required");
    Value cfg = Value::object();
    Value t = Value::object(), f = Value::object(), cv = Value::object(), bg = Value::object();
    t.set("enable_char_to_pinyin", Value::boolean(true));
    t.set("char_to_pinyin_ratio", Value::floating(a.has("char-to-pinyin-ratio") ? std::stod(a.str("char-to-pinyin-ratio")) : 0.1));
    t.set("enable_char_reverse", Value::boolean(true));
    t.set("char_reverse_ratio", Value::floating(a.has("char-reverse-ratio") ? std::stod(a.str("char-reverse-ratio")) : 0.1));
    Value paths = Value::array();
    if (a.has("font-fp")) paths.list.push_back(Value::str(a.str("font-fp")));
    f.set("paths", paths);
    f.set("directories", Value::array());
    f.set("min_size", Value::integer(a.integer("min-font-size", 15)));
    f.set("max_size", Value::integer(a.integer("max-font-size", 60)));
    Color c = to_color(Value::str(a.str("text-color", "black")));
    Value color = Value::array();
    color.list = {Value::integer(c.r), Value::integer(c.g), Value::integer(c.b)};
    cv.set("text_color", color);
    bg.set("enable", Value::boolean(!a.has("bg-image")));
    cfg.set("text", t); cfg.set("font", f); cfg.set("canvas", cv); cfg.set("background", bg);
    opt.config = cfg;
    opt.has_seed = a.has("seed");
    opt.seed = a.integer("seed");
    opt.output_path = a.str("output", "outputs/compat.png");
    opt.output_format = check_format(a);
    GenerationResult r = generate(opt);
    Value out = Value::object();
    out.set("seed", Value::integer(r.seed)); out.set("output_path", Value::str(r.output_path));
    echo_json(out);
    return 0;
}

static int cmd_split(int argc, char** argv) {
    Args a(argc, argv, 2);
    Value arr = Value::array();
    for (auto& v : split_like_antiocr(a.str("text"))) arr.list.push_back(v);
    echo_json(arr);
    return 0;
}

int run_cli(int argc, char** argv) {
    if (argc < 2) {
        printf("anti7ocr %s (C++17 rewrite)\nCommands: preset | generate | batch | eval | font-check | compat | split | serve\n", kVersion);
        return 0;
    }
    std::string cmd = argv[1];
    if (cmd == "--version" || cmd == "version") { printf("%s\n", kVersion); return 0; }
    if (cmd == "preset") return cmd_preset(argc, argv);
    if (cmd == "generate") return cmd_generate(argc, argv);
    if (cmd == "batch") return cmd_batch(argc, argv);
    if (cmd == "eval") return cmd_eval(argc, argv);
    if (cmd == "font-check") return cmd_font_check(argc, argv);
    if (cmd == "compat") return cmd_compat(argc, argv);
    if (cmd == "split") return cmd_split(argc, argv);
    if (cmd == "serve") {
        Args a(argc, argv, 2);
        return run_server(int(a.integer("port", 8080)), a.str("output-dir", "outputs"));
    }
    throw std::runtime_error("unknown command: " + cmd);
}

// ------------------------------- HTTP server ---------------------------------
static std::string url_decode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '+') out += ' ';
        else if (s[i] == '%' && i + 2 < s.size()) {
            try { out += char(std::stoul(s.substr(i+1, 2), nullptr, 16)); i += 2; }
            catch (...) { out += s[i]; }
        } else out += s[i];
    }
    return out;
}
static std::map<std::string, std::string> parse_query(const std::string& q) {
    std::map<std::string, std::string> out;
    size_t start = 0;
    while (start < q.size()) {
        size_t amp = q.find('&', start);
        std::string part = q.substr(start, amp == std::string::npos ? q.size() - start : amp - start);
        size_t eq = part.find('=');
        out[url_decode(part.substr(0, eq))] = eq == std::string::npos ? "" : url_decode(part.substr(eq + 1));
        if (amp == std::string::npos) break;
        start = amp + 1;
    }
    return out;
}
static std::string content_type(const std::string& path) {
    if (path.size() > 4 && path.substr(path.size()-4) == ".png") return "image/png";
    if (path.size() > 4 && (path.substr(path.size()-4) == ".jpg" || path.substr(path.size()-5) == ".jpeg")) return "image/jpeg";
    if (path.size() > 5 && path.substr(path.size()-5) == ".webp") return "image/webp";
    if (path.size() > 5 && path.substr(path.size()-5) == ".json") return "application/json";
    return "application/octet-stream";
}
static void send_response(int fd, int code, const std::string& body, const std::string& type = "application/json; charset=utf-8") {
    static std::map<int, std::string> reasons = {{200,"OK"},{400,"Bad Request"},{404,"Not Found"},{405,"Method Not Allowed"},{500,"Internal Server Error"}};
    std::ostringstream h;
    h << "HTTP/1.1 " << code << " " << reasons[code] << "\r\n"
      << "Content-Type: " << type << "\r\n"
      << "Content-Length: " << body.size() << "\r\n"
      << "Access-Control-Allow-Origin: *\r\n"
      << "Connection: close\r\n\r\n";
    std::string header = h.str();
    send(fd, header.data(), header.size(), 0);
    if (!body.empty()) send(fd, body.data(), body.size(), 0);
}
static Value err_payload(const std::string& msg) {
    Value v = Value::object(); v.set("error", Value::str(msg)); return v;
}

static const char* kIndexHtml = R"HTML(<!doctype html><html lang="zh-CN"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>anti7ocr · Anti-OCR 图片生成</title>
<style>body{margin:0;background:#11131a;color:#e8eaf0;font:15px/1.6 system-ui,"Microsoft YaHei",sans-serif}
main{max-width:920px;margin:0 auto;padding:32px 20px}h1{font-size:22px;margin:0 0 4px}small{color:#8b90a0}
.panel{margin-top:22px;background:#1a1d27;border:1px solid #2b3040;border-radius:12px;padding:18px}
label{display:block;margin:10px 0 4px;color:#aeb4c4;font-size:13px}
textarea,input,select,button{font:inherit;border-radius:8px;border:1px solid #343a4d;background:#12141c;color:#e8eaf0;padding:9px 11px}
textarea{width:100%;box-sizing:border-box;height:90px;resize:vertical}input,select{margin-right:10px}
button{background:#5b7cfa;border:0;cursor:pointer;font-weight:600;padding:9px 20px}button:hover{background:#7290ff}
#out{margin-top:20px}img{max-width:100%;border:1px solid #343a4d;border-radius:8px;background:#fff}
code{color:#9ecbff}#meta{color:#8b90a0;font-size:13px;margin-top:10px}</style></head><body><main>
<h1>anti7ocr <small>C++17 重构版 · 人可读，机器难辨</small></h1>
<small>六段式 pipeline：layout → render → fragment → perturb → export → evaluate</small>
<div class="panel"><label>文字内容</label><textarea id="text">拒绝图片文字被 OCR，让文字自由传播。</textarea>
<label>参数预设 / seed / 格式</label>
<select id="preset"><option>tw_readable</option><option>tw_balanced</option><option>tw_aggressive</option><option>tw_hardened</option></select>
<input id="seed" type="number" value="20260308" style="width:130px"><select id="format"><option>PNG</option><option>JPEG</option><option>WEBP</option></select>
<button id="go">生成图片</button></div>
<div id="out"></div><div id="meta"></div></main><script>
const $=id=>document.getElementById(id);
$('go').onclick=async()=>{ $('meta').textContent='生成中…'; $('go').disabled=true;
try{const body={text:$('text').value,preset:$('preset').value,seed:Number($('seed').value),format:$('format').value};
const r=await fetch('/generate?raw=1',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(body)});
if(!r.ok){const t=await r.text();$('meta').textContent='错误：'+t;return;}
const blob=await r.blob(),url=URL.createObjectURL(blob);
$('out').innerHTML='<img src="'+url+'" alt="anti-ocr result">';
$('meta').innerHTML='seed <code>'+r.headers.get('X-Anti7ocr-Seed')+'</code> · 档案 <code>'+r.headers.get('X-Anti7ocr-Path')+'</code> · <a href="'+url+'" download="'+$('format').value.toLowerCase()+'" style="color:#9ecbff">下载</a>';
}catch(e){$('meta').textContent='错误：'+e}finally{$('go').disabled=false}};
</script></body></html>)HTML";

static void handle_connection(int fd, const std::string& output_dir) {
    std::string raw;
    char buf[8192];
    size_t expected = 0, header_end = std::string::npos;
    while (true) {
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        raw.append(buf, size_t(n));
        if (header_end == std::string::npos) {
            header_end = raw.find("\r\n\r\n");
            if (header_end != std::string::npos) {
                std::string head = raw.substr(0, header_end);
                std::istringstream hs(head);
                std::string line;
                while (std::getline(hs, line)) {
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    std::string low = line; std::transform(low.begin(), low.end(), low.begin(), ::tolower);
                    if (low.rfind("content-length:", 0) == 0) {
                        try { expected = size_t(std::stoul(line.substr(15))); } catch (...) {}
                    }
                }
            }
        }
        if (header_end != std::string::npos && raw.size() >= header_end + 4 + expected) break;
    }
    if (header_end == std::string::npos) { close(fd); return; }
    std::string head = raw.substr(0, header_end);
    std::string body = raw.substr(header_end + 4, expected);
    std::istringstream hs(head);
    std::string request_line;
    std::getline(hs, request_line);
    std::istringstream rl(request_line);
    std::string method, target, version;
    rl >> method >> target >> version;
    size_t q = target.find('?');
    std::string path = q == std::string::npos ? target : target.substr(0, q);
    auto query = q == std::string::npos ? std::map<std::string, std::string>{} : parse_query(target.substr(q + 1));
    auto it_seed = query.find("seed");
    auto it_raw = query.find("raw");
    try {
        if (method == "GET" && (path == "/" || path == "/ui" || path == "/index.html")) {
            send_response(fd, 200, kIndexHtml, "text/html; charset=utf-8");
        } else if (method == "GET" && path == "/healthz") {
            Value v = Value::object();
            v.set("status", Value::str("ok")); v.set("version", Value::str(kVersion));
            v.set("pipeline", Value::str("layout -> render -> fragment -> perturb -> export -> evaluate"));
            send_response(fd, 200, json_dump(v));
        } else if (method == "GET" && path == "/presets") {
            Value v = Value::object(); Value list = Value::array();
            for (const auto& n : preset_names()) list.list.push_back(Value::str(n));
            v.set("presets", list); send_response(fd, 200, json_dump(v));
        } else if (method == "GET" && path == "/preset") {
            send_response(fd, 200, json_dump(build_preset(query.count("name") ? query["name"] : ""), true));
        } else if (method == "GET" && path == "/font-check") {
            send_response(fd, 200, json_dump(font_check(query.count("text") ? query["text"] : "", {}, {}, 24)));
        } else if (method == "GET" && path.rfind("/outputs/", 0) == 0) {
            std::string name = path.substr(9);
            if (name.find("..") != std::string::npos || name.find('/') != std::string::npos) {
                send_response(fd, 404, json_dump(err_payload("not found")));
            } else {
                std::string full = join_path(output_dir, name);
                std::string data = file_exists(full) ? read_file(full) : "";
                if (data.empty()) send_response(fd, 404, json_dump(err_payload("not found")));
                else send_response(fd, 200, data, content_type(full));
            }
        } else if (method == "POST" && path == "/generate") {
            Value req = parse_json(body);
            GenOptions opt;
            opt.text = req.get("text").as_str();
            if (opt.text.empty()) throw std::runtime_error("text is required");
            opt.preset = req.get("preset").as_str();
            opt.output_format = req.get("format", Value::str("PNG")).as_str("PNG");
            if (req.find("seed")) { opt.has_seed = true; opt.seed = req.get("seed").as_int(); }
            else if (it_seed != query.end()) { opt.has_seed = true; opt.seed = std::stoll(it_seed->second); }
            if (req.find("config")) opt.config = *req.find("config");
            std::string ext = opt.output_format;
            std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
            std::string name = "web_" + std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count()) + "." + ext;
            opt.output_path = join_path(output_dir, name);
            ensure_dir(output_dir);
            GenerationResult r = generate(opt);
            if (it_raw != query.end() && it_raw->second == "1") {
                std::string data = read_file(r.output_path);
                std::ostringstream h;
                h << "HTTP/1.1 200 OK\r\nContent-Type: " << content_type(r.output_path)
                  << "\r\nContent-Length: " << data.size()
                  << "\r\nX-Anti7ocr-Seed: " << r.seed << "\r\nX-Anti7ocr-Path: " << name
                  << "\r\nAccess-Control-Allow-Origin: *\r\nAccess-Control-Expose-Headers: X-Anti7ocr-Seed, X-Anti7ocr-Path"
                  << "\r\nConnection: close\r\n\r\n";
                std::string header = h.str();
                send(fd, header.data(), header.size(), 0);
                send(fd, data.data(), data.size(), 0);
            } else {
                Value out = Value::object();
                out.set("seed", Value::integer(r.seed));
                out.set("output_path", Value::str(r.output_path));
                out.set("url", Value::str("/outputs/" + name));
                out.set("sensitive_check", r.metadata.get("sensitive_check", Value::object()));
                send_response(fd, 200, json_dump(out));
            }
        } else if (method == "POST" && path == "/batch") {
            Value req = parse_json(body);
            std::string ext = req.get("format", Value::str("PNG")).as_str("PNG");
            GenOptions opt;
            opt.preset = req.get("preset").as_str();
            opt.output_format = ext;
            opt.has_seed = bool(req.find("base_seed"));
            opt.seed = req.get("base_seed").as_int();
            std::string ts = std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count());
            std::string input = join_path(output_dir, ".batch_input_" + ts + ".txt");
            std::string content;
            const Value* texts = req.find("texts");
            if (texts && texts->is_list()) for (const auto& t : texts->list) content += t.as_str() + "\n";
            else if (req.find("input_file")) content = read_file(req.get("input_file").as_str());
            else throw std::runtime_error("texts or input_file is required");
            ensure_dir(output_dir);
            write_file(input, content);
            std::string dir = join_path(output_dir, "batch_" + ts);
            Value out = generate_batch(opt, input, dir, req.get("seed_strategy", Value::str("incremental")).as_str());
            std::remove(input.c_str());
            send_response(fd, 200, json_dump(out));
        } else if (method == "POST" && path == "/eval") {
            Value req = parse_json(body);
            std::vector<std::string> images, texts, backends;
            const Value* ims = req.find("images");
            const Value* gts = req.find("texts");
            if (ims && ims->is_list() && gts && gts->is_list()) {
                for (const auto& i : ims->list) images.push_back(i.as_str());
                for (const auto& t : gts->list) texts.push_back(t.as_str());
            } else if (req.find("manifest")) {
                std::istringstream mf(read_file(req.get("manifest").as_str()));
                std::string line;
                while (std::getline(mf, line)) {
                    if (line.empty() || line[0] != '{') continue;
                    Value item = parse_json(line);
                    images.push_back(item.get("output_path").as_str());
                    texts.push_back(item.get("text").as_str());
                }
            } else throw std::runtime_error("images/texts or manifest is required");
            const Value* bs = req.find("backends");
            if (bs && bs->is_list()) for (const auto& b : bs->list) backends.push_back(b.as_str());
            else backends.push_back(req.get("backend", Value::str("tesseract")).as_str());
            send_response(fd, 200, json_dump(evaluate_images(images, texts, backends)));
        } else {
            send_response(fd, 404, json_dump(err_payload("not found")));
        }
    } catch (const std::exception& e) {
        send_response(fd, 400, json_dump(err_payload(e.what())));
    }
    close(fd);
}

int run_server(int port, const std::string& output_dir) {
    ensure_dir(output_dir);
    int server = socket(AF_INET, SOCK_STREAM, 0);
    if (server < 0) throw std::runtime_error("socket() failed");
    int one = 1;
    setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr{};
    addr.sin_family = AF_INET; addr.sin_addr.s_addr = htonl(INADDR_ANY); addr.sin_port = htons(uint16_t(port));
    if (bind(server, (struct sockaddr*)&addr, sizeof(addr)) != 0) { close(server); throw std::runtime_error("bind() failed"); }
    if (listen(server, 32) != 0) { close(server); throw std::runtime_error("listen() failed"); }
    printf("anti7ocr %s serving on 0.0.0.0:%d, output_dir=%s\n", kVersion, port, output_dir.c_str());
    fflush(stdout);
    while (true) {
        int fd = accept(server, nullptr, nullptr);
        if (fd < 0) continue;
        std::thread(handle_connection, fd, output_dir).detach();
    }
    close(server);
    return 0;
}

} // namespace a7

int main(int argc, char** argv) {
    try { return a7::run_cli(argc, argv); }
    catch (const std::exception& e) {
        fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
