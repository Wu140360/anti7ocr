# anti7ocr · C++17 重构版 + Compose 一键部署包

把 `j7johnny/anti7ocr`（Python / Pillow / NumPy / pypinyin / click）重写为**单文件 C++17 二进制**，功能与接口对齐原项目，并补上 `docker compose` 一键部署形态（HTTP 服务 + Web UI）。

- 核心二进制：**631 KB**（静态链接标准库，无 Python 解释器、无 numpy / Pillow / pypinyin / click）
- 运行镜像：`debian:bookworm-slim` + tesseract-ocr + 字体 + 配置 + 拼音数据，构建完成只 COPY 一个二进制
- 保留原项目全部能力：六段式 pipeline、四组预设、YAML 配置优先级、seed 可重现、OCR 评估（CER）、敏感词检查（warn/retry）、CLI 命令族
- 新增 `serve`：让 CLI 工具具备 compose 可部署的服务形态（`/generate`、`/batch`、`/eval`、`/healthz`、Web UI）

> **先说清楚"功能一模一样"的边界**：配置项、预设、pipeline 顺序、CLI 参数与输出契约、评估与敏感词语义均为**等价实现**，因此调用方式与产出类型完全一致。但**不保证与 Python 版逐像素相同**——字体光栅化（Pillow/FreeType vs stb_truetype）、NumPy 噪声分布、LANCZOS 重采样细节在跨语言时无法逐位复刻。同一 seed 在 C++ 版内部严格逐字节可重现，抗 OCR 效果和"人可读、机器难辨"目标一致。详见 [已知差异](#已知差异与等价边界)。

---

## 一键部署

```bash
unzip anti7ocr-compose.zip
cd anti7ocr-compose
./deploy.sh                     # 等价于 docker compose up -d --build + 健康等待
```

或者手动：

```bash
cp .env.example .env
docker compose up -d --build
```

打开 `http://localhost:8080/` 即可在 Web UI 输入文字、选预设、生成图片。
`outputs/` 为主机挂载目录，所有生成结果落在这里。

| 常用操作 | 命令 |
|---|---|
| 查看日志 | `docker compose logs -f` |
| 停止 | `docker compose down` |
| 健康检查 | `curl localhost:8080/healthz` |
| 容器内 CLI | `docker compose exec anti7ocr anti7ocr preset list` |
| 本地编译 | `make -j$(nproc)`（需 g++ ≥ 支持 C++17） |
| 功能验收 | `bash scripts/smoke.sh`（26 项断言，纯 bash） |

环境变量（`.env`）：`ANTI7OCR_PORT`、`ANTI7OCR_TESSERACT_LANG`、`CNOCR_ENDPOINT`。

---

## 目录结构

```
anti7ocr-compose/
├── Dockerfile                # 多阶段：gcc 编译 → slim 运行
├── docker-compose.yml        # 一键编排（含 healthcheck、只读配置挂载）
├── deploy.sh                 # 一键部署脚本
├── Makefile                  # g++ -std=c++17
├── .env.example
├── src/
│   ├── anti7ocr.hpp          # 统一契约：Value / RNG / Image / Context / API
│   ├── value.cpp             # YAML + JSON 解析、默认配置、presets、deep merge、优先级
│   ├── rng_text.cpp          # 与 CPython random.Random 等价的 MT19937、UTF-8、拼音、文本变换
│   ├── image_font.cpp        # RGBA 画布、stb_truetype 光栅化、旋转/滤波/LANCZOS/导出
│   ├── pipeline.cpp          # 六段式 stage + engine
│   ├── api_eval.cpp          # generate / batch / OCR backends / CER / 敏感词 / font-check
│   └── cli.cpp               # CLI + HTTP 服务 + Web UI + main
├── include/                  # stb_truetype.h / stb_image.h / stb_image_write.h
├── configs/                  # tw_readable / tw_balanced / tw_aggressive / tw_hardened (原样保留)
├── data/pinyin.tsv           # 26,713 条单字拼音（由 pinyin-data 去声调生成，替代 pypinyin）
├── fonts/wqy-microhei.ttc    # 随包正体中文可显示字体（5 MB，避免依赖系统字体）
├── scripts/smoke.sh          # 等价性验收脚本
└── docs/功能对照.md           # 逐项功能对照表
```

---

## 功能对照（原 Python 版 → 本版）

| 原项目能力 | 本版实现 |
|---|---|
| 文字转图片、随机字号、中文随机倒转/旋转、部分转拼音、干扰背景、指定字体 | 全部保留，按相同配置字段驱动 |
| `layout → render → fragment → perturb → export → evaluate` | 同名 6 个 stage + `run_pipeline`，可独立调用 |
| 笔画级 fragmentation、封闭结构字局部破坏 | 相同概率 / 次数 / 区域算法 |
| edge jitter、brightness noise、local contrast noise、adversarial watermark | 相同参数与顺序 |
| supersample 渲染后 downsample、micro kerning / baseline / scale jitter | 相同字段与语义 |
| YAML config、4 组 preset、seed 控制、`CLI > YAML > preset > default` | 完整复刻（含 deep merge 语义） |
| OCR backend：tesseract / cnocr / `static:<text>` / noop | 全部支持（cnocr 改为 HTTP 适配） |
| CER 计算、每 backend 报告 | 相同 Levenshtein/CER 定义与报告结构 |
| 敏感词检查：默认关闭、warn / retry、max_attempts、keywords、case_sensitive | 完整复刻，retry 使用 `seed + attempt` |
| Python API：`generate` / `generate_batch` / `evaluate` / `AntiOcr` 兼容层 | 改为等价 CLI 与 HTTP API（见下） |
| CLI：`preset / generate / batch / eval / font-check` + 敏感词开关 | 同名同参数，另加 `compat` / `split` / `serve` |
| pytest 测试集（可重现、优先级、集成 workflow、敏感词、CLI） | `scripts/smoke.sh` 26 项断言，全部通过 |
| wheel 构建 + PowerShell smoke | Dockerfile + compose + `deploy.sh` |

### CLI 对照示例

原版 PowerShell：

```powershell
& .\.venv\Scripts\anti7ocr.exe generate --text "这是一段测试文字" --preset tw_readable --seed 7 --output outputs/demo.png --format PNG
```

本版（本地或容器内）：

```bash
./anti7ocr generate --text "这是一段测试文字" --preset tw_readable --seed 7 --output outputs/demo.png --format PNG
# 或
docker compose exec anti7ocr anti7ocr generate --text "测试" --seed 7 --output /app/outputs/demo.png
```

`preset list/show`、`batch`、`eval`、`font-check`、`--sensitive-check/--no-sensitive-check`、`--sensitive-keyword`、`--sensitive-mode`、`--sensitive-max-attempts`、`--sensitive-backend` 全部保留同名参数。

### HTTP API（compose 暴露）

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/` | Web UI |
| GET | `/healthz` | 健康与版本 |
| GET | `/presets`、`/preset?name=` | 预设列表 / 完整配置 |
| GET | `/font-check?text=` | 字体覆盖检查 |
| GET | `/outputs/<file>` | 读取生成结果 |
| POST | `/generate` | `{text,preset,seed,format,config}` → seed/路径/URL；`?raw=1` 直接回图片 |
| POST | `/batch` | `{texts[] | input_file,preset,base_seed,seed_strategy,format}` |
| POST | `/eval` | `{manifest | images+texts, backends[]}` → CER 报告 |

---

## 配置与优先级

四份 `configs/*.yaml` 与原仓库逐字段一致；内置默认配置与 presets 也按 `presets.py` 复刻。
合并顺序：`overrides(CLI/HTTP) > YAML > preset > default`，嵌套字典递归合并。

关键字段：`text.*`（拼音/倒转比例与旋转范围）、`canvas.*`（尺寸、颜色、supersample）、`layout.*`（每行字数、抖动）、`font.*`（路径/目录/字号）、`background.*`、`fragment.*`、`perturb.*`、`export.*`、`sensitive_check.*`。

---

## 已知差异与等价边界

1. **像素级不一致，功能级一致**：同 seed 在 C++ 版内逐字节可重现；与 Python 版的产物不逐像素相同。原因是字体光栅化与 NumPy 噪声/重采样实现不同。若业务依赖"与旧版完全相同的图片文件"，需保留旧版；若依赖"抗 OCR 效果与调用契约"，可直接替换。
2. **`cnocr` 后端**：原版 `from cnocr import CnOcr`；本版走 `CNOCR_ENDPOINT` 的 HTTP 适配（`{"image": "<base64 png>"}` → `{"text":...}` 或 `{"results":[{"text":...}]}`），让主服务不引入 Python。`tesseract` 后端通过镜像内 `tesseract-ocr` + `chi_tra+eng` 调用，语义与 `pytesseract` 一致。
3. **Python API 不可直接 import**：改为 CLI `compat`（对应 `AntiOcr()` 调用参数）、`split`（对应 `AntiOcr.split`）与 HTTP API；字段与输出契约对齐。
4. **WEBP 导出**：PNG/JPEG 由内置编码器原生输出；WEBP 调用镜像内 `cwebp`（已安装，quality 透传）。
5. **Unicode NFC**：CJK 与 ASCII（本项目目标域）下为恒等变换；未内置完整 Unicode 合成表，含组合音标的文本不做完整规范化。
6. **默认字体**：随包提供 `wqy-microhei.ttc`，替代 Pillow `ImageFont.load_default()`；可用 `font.paths` / `font.directories` 覆盖。
7. **evaluate 回调**：Python 的 `evaluate_callback` 改为 `evaluate_backend` 配置钩子，在 `evaluate` stage 写入 `metadata.evaluation`。
8. **简体中文文案**：文档、Web UI、部署脚本提示与提交信息统一为简体中文。`configs/*.yaml` 与源码中的 `closed_structure_chars`（"口日目田國囗回園圖器品問間門閩"）是封闭结构字符集，属于功能数据而非文案，保留原字形以维持与原版等价。

---

## 验收

`bash scripts/smoke.sh` 覆盖：版本/预设、同 seed 逐字节一致、配置优先级、batch manifest、eval CER 报告、font-check、split、敏感词 warn/retry/关闭、JPEG 导出、HTTP 服务与 Web UI。

```
PASS=26 FAIL=0
```

---

## 致谢与许可

设计承袭 [breezedeus/antiOCR](https://github.com/breezedeus/antiOCR) 与 [j7johnny/anti7ocr](https://github.com/j7johnny/anti7ocr)；OCR 评估思路参考 [CnOCR](https://github.com/breezedeus/CnOCR)。本包使用 Pillow 生态之外的开源组件：stb（public domain）、pinyin-data、文泉驿微米黑字体、Tesseract OCR。

沿用原项目 **MIT** 许可，见 `LICENSE`。
