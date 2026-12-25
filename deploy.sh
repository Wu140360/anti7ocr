#!/usr/bin/env bash
# anti7ocr C++17 · compose 一键部署
set -euo pipefail
cd "$(dirname "$0")"

if ! command -v docker >/dev/null 2>&1; then
  echo "[ERROR] 未检测到 docker，请先安装 Docker Engine / Docker Desktop" >&2
  exit 1
fi
if ! docker compose version >/dev/null 2>&1; then
  echo "[ERROR] 未检测到 docker compose 插件（docker compose version 失败）" >&2
  exit 1
fi

[ -f .env ] || cp .env.example .env
PORT="$(sed -n 's/^ANTI7OCR_PORT=//p' .env | head -1)"
PORT="${PORT:-8080}"
mkdir -p outputs

echo "[1/3] 构建镜像（C++17 单二进制 + 字体 + 配置）..."
docker compose up -d --build

echo "[2/3] 等待服务就绪..."
ok=0
for i in $(seq 1 30); do
  if curl -fsS "http://127.0.0.1:${PORT}/healthz" >/dev/null 2>&1; then ok=1; break; fi
  sleep 1
done
if [ "$ok" -ne 1 ]; then
  echo "[ERROR] 服务未就绪，查看日志：docker compose logs" >&2
  exit 1
fi

echo "[3/3] 部署完成"
echo "---------------------------------------------"
curl -sS "http://127.0.0.1:${PORT}/healthz"; echo
echo "Web UI : http://127.0.0.1:${PORT}/"
echo "输出目录: $(pwd)/outputs"
echo "日志   : docker compose logs -f"
echo "停止   : docker compose down"
echo "---------------------------------------------"
echo "CLI 示例：docker compose exec anti7ocr anti7ocr generate --text \"测试\" --seed 7 --output /app/outputs/demo.png"
