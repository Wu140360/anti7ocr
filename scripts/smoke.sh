#!/usr/bin/env bash
# 功能等价验收：覆盖原 Python 版 pytest 的关键契约（纯 bash，无 Python 依赖）
set -euo pipefail
cd "$(dirname "$0")/.."
BIN=./anti7ocr
TMP=.smoke
mkdir -p "$TMP"
pass=0
fail=0
check() { # check <说明> <条件表达式结果>
  if [ "$2" = "0" ]; then echo "  [PASS] $1"; pass=$((pass+1));
  else echo "  [FAIL] $1"; fail=$((fail+1)); fi
}
has() { grep -q "$2" "$1" 2>/dev/null; echo $?; }

echo "== 0. 构建 =="
[ -x "$BIN" ] || make -j"$(nproc 2>/dev/null || echo 2)" >/dev/null
[ -x "$BIN" ]; check "二进制存在" $?
"$BIN" --version | grep -q "cpp17"; check "版本号" $?

echo "== 1. preset =="
"$BIN" preset list > "$TMP/presets.json"
for p in tw_readable tw_balanced tw_aggressive tw_hardened; do
  check "preset $p" "$(has "$TMP/presets.json" "$p")"
done
"$BIN" preset show tw_hardened > "$TMP/preset.json"
check "preset show 输出完整配置" "$(has "$TMP/preset.json" 'char_to_pinyin_ratio')"

echo "== 2. generate / seed 可重现 =="
TEXT='拒绝图片文字被 OCR，让文字自由传播。'
"$BIN" generate --text "$TEXT" --preset tw_readable --seed 12345 --output "$TMP/a.png" --format PNG > "$TMP/gen.json"
"$BIN" generate --text "$TEXT" --preset tw_readable --seed 12345 --output "$TMP/b.png" --format PNG >/dev/null
cmp -s "$TMP/a.png" "$TMP/b.png"; check "同 seed 逐字节一致" $?
[ -s "$TMP/a.png" ]; check "输出 PNG 非空" $?
check "CLI 输出 seed/output_path" "$(has "$TMP/gen.json" 'output_path')"

echo "== 3. 配置优先级 CLI > YAML > preset > default =="
printf 'canvas:\n  width: 320\n  height: 180\n  supersample: 1\ntext:\n  char_to_pinyin_ratio: 0.01\n' > "$TMP/cfg.yaml"
"$BIN" generate --text "配置优先序测试" --config "$TMP/cfg.yaml" --seed 3 --output "$TMP/cfg.png" >/dev/null
file "$TMP/cfg.png" | grep -q "320 x 180"; check "YAML 覆盖 canvas 尺寸" $?

echo "== 4. batch / manifest =="
printf 'line one\nline two\n第三段测试\n' > "$TMP/input.txt"
"$BIN" batch --input-file "$TMP/input.txt" --preset tw_balanced --base-seed 100 \
  --seed-strategy incremental --output-dir "$TMP/batch" --format PNG > "$TMP/batch.json"
[ "$(wc -l < "$TMP/batch/manifest.jsonl")" = "3" ]; check "manifest 3 行" $?
[ "$(ls "$TMP"/batch/sample_*.png | wc -l)" = "3" ]; check "3 张图片" $?
check "seed incremental" "$(has "$TMP/batch/manifest.jsonl" '101')"

echo "== 5. eval / CER =="
"$BIN" eval --manifest "$TMP/batch/manifest.jsonl" --backend "static:mocked_ocr" --report "$TMP/report.json" > "$TMP/eval.json"
check "报告写出" "$(has "$TMP/eval.json" 'report_path')"
check "sample_count 3" "$(has "$TMP/eval.json" '"sample_count":3')"
check "avg_cer 含 static" "$(has "$TMP/eval.json" '"static"')"

echo "== 6. font-check / split =="
"$BIN" font-check --text "口日目田国测试ABC123" > "$TMP/font.json"
check "字体覆盖检查" "$(has "$TMP/font.json" 'missing_chars')"
"$BIN" split --text "中文abc 123" > "$TMP/split.json"
check "antiOCR 风格切分" "$(has "$TMP/split.json" '"type":"cn"')"

echo "== 7. 敏感词 warn / retry =="
"$BIN" generate --text "test" --output "$TMP/warn.png" --seed 2 --sensitive-check \
  --sensitive-keyword "secret_keyword" --sensitive-backend "static:contains_secret_keyword" \
  --sensitive-mode warn >/dev/null
[ -s "$TMP/warn.png" ]; check "warn 模式生成成功" $?
# retry 3 次时，最终图应等价于 seed+2 的普通生成
"$BIN" generate --text "test" --output "$TMP/retry.png" --seed 2 --sensitive-check \
  --sensitive-keyword "always_hit" --sensitive-backend "static:always_hit" \
  --sensitive-mode retry --sensitive-max-attempts 3 >/dev/null
"$BIN" generate --text "test" --output "$TMP/seed4.png" --seed 4 >/dev/null
cmp -s "$TMP/retry.png" "$TMP/seed4.png"; check "retry 三次后使用 seed+2 结果" $?
"$BIN" generate --text "test" --output "$TMP/off.png" --seed 2 --no-sensitive-check >/dev/null
"$BIN" generate --text "test" --output "$TMP/seed2_base.png" --seed 2 >/dev/null
cmp -s "$TMP/off.png" "$TMP/seed2_base.png"; check "--no-sensitive-check 关闭检查" $?

echo "== 8. 导出格式 =="
"$BIN" generate --text "JPEG 测试" --seed 9 --output "$TMP/j.jpg" --format JPEG >/dev/null
file "$TMP/j.jpg" | grep -q "JPEG"; check "JPEG 导出" $?

echo "== 9. HTTP 服务（可选，需 curl）=="
if command -v curl >/dev/null 2>&1; then
  "$BIN" serve --port 18099 --output-dir "$TMP/web" > "$TMP/server.log" 2>&1 &
  SRV=$!
  sleep 1
  curl -fsS http://127.0.0.1:18099/healthz > "$TMP/health.json"
  check "/healthz" "$(has "$TMP/health.json" '"status":"ok"')"
  curl -fsS -X POST http://127.0.0.1:18099/generate -H 'Content-Type: application/json' \
    -d '{"text":"HTTP 测试","preset":"tw_readable","seed":42}' > "$TMP/http.json"
  check "POST /generate" "$(has "$TMP/http.json" '"url"')"
  curl -fsS http://127.0.0.1:18099/ -o "$TMP/index.html"
  check "Web UI" "$(has "$TMP/index.html" 'anti7ocr')"
  kill "$SRV" 2>/dev/null || true
else
  echo "  [SKIP] curl 不可用"
fi

echo "---------------------------------------------"
echo "PASS=$pass FAIL=$fail"
rm -rf "$TMP"
[ "$fail" -eq 0 ]
