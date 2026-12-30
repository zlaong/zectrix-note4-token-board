#!/bin/bash
# 把「每 5 分钟把设备数据推到自己的服务器」装成 launchd 用户代理。
# 只在常开的机器上装（当前是 Mac mini）。
#
#   ./deploy/install-server-push-job.sh install
#   ./deploy/install-server-push-job.sh status
#   ./deploy/install-server-push-job.sh uninstall
#
# 服务器地址和写令牌二选一：
#   1) 环境变量 ZECTRIX_DEVICE_URL / ZECTRIX_DEVICE_TOKEN
#   2) ~/.config/zectrix-note4/device.json  { "url": "...", "writeToken": "..." }
#
# 为什么是 5 分钟而不是 30：设备上的「刷新」只能拿到服务器上已有的那份数据，
# 服务器不能反向叫醒 Mac mini。推得勤一点，刷新才不至于看到半小时前的数。
set -euo pipefail

LABEL="local.zectrix-push-server"
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_DIR="$(cd "$HERE/.." && pwd)"
OUT_DIR="$HOME/.cache/zectrix-usage-hub"
LOG_FILE="$OUT_DIR/server-push.log"
PLIST="$HOME/Library/LaunchAgents/$LABEL.plist"
INTERVAL="${INTERVAL:-300}"

NODE_BIN="$(ls -d "$HOME"/.local/share/fnm/node-versions/*/installation/bin/node 2>/dev/null | sort -V | tail -1 || true)"
if [ -z "$NODE_BIN" ]; then
  NODE_BIN="$(command -v node || true)"
  if [ -n "$NODE_BIN" ]; then
    NODE_BIN="$(cd "$(dirname "$NODE_BIN")" && pwd -P)/$(basename "$NODE_BIN")"
  fi
fi
if [ -z "$NODE_BIN" ] || [ ! -x "$NODE_BIN" ]; then
  echo "✗ 找不到 node，请先安装或在有 node 的 shell 里执行（fnm/nvm 用户执行 eval \"\$(fnm env)\" 或 nvm use）" >&2
  exit 1
fi

case "${1:-install}" in
  install)
    if [ -z "${ZECTRIX_DEVICE_URL:-}" ] && [ ! -f "$HOME/.config/zectrix-note4/device.json" ]; then
      echo "✗ 没有服务器地址：设置 ZECTRIX_DEVICE_URL 环境变量，或先写 ~/.config/zectrix-note4/device.json" >&2
      exit 1
    fi
    mkdir -p "$OUT_DIR" "$HOME/Library/LaunchAgents"
    {
      echo '<?xml version="1.0" encoding="UTF-8"?>'
      echo '<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">'
      echo '<plist version="1.0">'
      echo '<dict>'
      echo "  <key>Label</key><string>$LABEL</string>"
      echo '  <key>ProgramArguments</key>'
      echo '  <array>'
      echo "    <string>$NODE_BIN</string>"
      echo "    <string>$PROJECT_DIR/src/push-server.js</string>"
      echo '  </array>'
      echo "  <key>WorkingDirectory</key><string>$PROJECT_DIR</string>"
      # 只把非空的变量写进 plist，避免空字符串覆盖掉 device.json
      if [ -n "${ZECTRIX_DEVICE_URL:-}" ]; then
        echo "  <key>EnvironmentVariables</key><dict><key>ZECTRIX_DEVICE_URL</key><string>$ZECTRIX_DEVICE_URL</string></dict>"
      fi
      echo "  <key>StartInterval</key><integer>$INTERVAL</integer>"
      echo '  <key>RunAtLoad</key><true/>'
      echo "  <key>StandardOutPath</key><string>$LOG_FILE</string>"
      echo "  <key>StandardErrorPath</key><string>$LOG_FILE</string>"
      echo '</dict>'
      echo '</plist>'
    } > "$PLIST"

    launchctl bootout "gui/$(id -u)/$LABEL" 2>/dev/null || true
    launchctl bootstrap "gui/$(id -u)" "$PLIST"
    launchctl kickstart -k "gui/$(id -u)/$LABEL"
    echo "✓ 已安装 ${LABEL}（每 ${INTERVAL}s 推一次）"
    echo "  日志：$LOG_FILE"
    ;;
  uninstall)
    launchctl bootout "gui/$(id -u)/$LABEL" 2>/dev/null || true
    rm -f "$PLIST"
    echo "✓ 已卸载 $LABEL"
    ;;
  status)
    launchctl print "gui/$(id -u)/$LABEL" 2>/dev/null | grep -E "state|last exit|runs =|pid =" || echo "未安装"
    [ -f "$LOG_FILE" ] && tail -3 "$LOG_FILE"
    ;;
  *)
    echo "用法: $0 install|status|uninstall" >&2
    exit 1
    ;;
esac