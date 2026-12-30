#!/bin/bash
# ESP-IDF 5.4 安装（保留可重入：中断后重跑会接着来）
#
# 这台机器 github.com 直连超时，只有镜像能通；镜像在传大仓库时会偶发
# HTTP/2 断流，所以这里固定用 HTTP/1.1 并把大缓冲打开，失败自动换镜像重试。
LOG="$HOME/.cache/idf-install.log"
mkdir -p "$(dirname "$LOG")"
exec >> "$LOG" 2>&1

export PIP_INDEX_URL="https://pypi.tuna.tsinghua.edu.cn/simple"
export IDF_GITHUB_ASSETS="dl.espressif.com/github_assets"
export PATH="$HOME/Library/Python/3.9/bin:$PATH"

MIRRORS=(
  "https://ghproxy.net/https://github.com"
  "https://gh-proxy.com/https://github.com"
  "https://ghfast.top/https://github.com"
)

echo "=== 克隆 ESP-IDF ==="
if [ -d "$HOME/esp/esp-idf/.git" ]; then
  echo "已存在，跳过"
else
  mkdir -p "$HOME/esp"
  ok=0
  for m in "${MIRRORS[@]}"; do
    echo "--- 尝试 $m"
    rm -rf "$HOME/esp/esp-idf"
    if git -c http.version=HTTP/1.1 -c http.postBuffer=524288000 \
        clone -b release/v5.4 --depth 1 --single-branch "$m/espressif/esp-idf.git" "$HOME/esp/esp-idf"; then
      ok=1; break
    fi
    echo "--- 失败，换下一个镜像"
  done
  [ "$ok" = 1 ] || { echo "克隆全部失败"; exit 1; }
fi

cd "$HOME/esp/esp-idf" || exit 1

echo "=== 子模块 ==="
git config http.version HTTP/1.1
git config http.postBuffer 524288000
if [ -z "$(git config --get url.https://ghproxy.net/https://github.com/.insteadOf)" ]; then
  git config url."https://ghproxy.net/https://github.com/".insteadOf "https://github.com/"
fi
git submodule update --init --depth 1 --recursive || { echo "子模块失败"; exit 1; }

echo "=== 工具链 ==="
./install.sh esp32s3 || { echo "工具链安装失败"; exit 1; }

echo "=== 完成 ==="
echo "以后每次用之前: source $HOME/esp/esp-idf/export.sh"