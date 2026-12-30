#!/bin/bash
# 把「每 5 分钟渲染用量面板 + 推到设备 3 号持久页」装成 launchd 用户代理。
# 只在常开的机器上装（当前是 Mac mini）；另一台装了会重复推送。
#
#   ./deploy/install-push-job.sh install
#   ./deploy/install-push-job.sh status
#   ./deploy/install-push-job.sh uninstall
set -euo pipefail

LABEL="local.zectrix-push"
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_DIR="$(cd "$HERE/.." && pwd)"
OUT_DIR="$HOME/.cache/zectrix-usage-hub"
LOG_FILE="$OUT_DIR/push.log"
PLIST="$HOME/Library/LaunchAgents/$LABEL.plist"
INTERVAL="${INTERVAL:-300}"
PAGE_ID="${PAGE_ID:-3}"
DEVICE="${DEVICE:-AA:BB:CC:DD:EE:FF}"

# launchd 没有登录 shell 的 PATH，node 必须写绝对路径。
# fnm 的 multishell 路径是会话级临时目录，不能写进 plist，先取稳定的版本目录。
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
    mkdir -p "$OUT_DIR" "$HOME/Library/LaunchAgents"
    cat > "$PLIST" <<PLIST_EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>Label</key><string>$LABEL</string>
  <key>ProgramArguments</key>
  <array>
    <string>$NODE_BIN</string>
    <string>$PROJECT_DIR/src/panel-push.js</string>
    <string>--page</string><string>$PAGE_ID</string>
    <string>--device</string><string>$DEVICE</string>
  </array>
  <key>WorkingDirectory</key><string>$PROJECT_DIR</string>
  <key>StartInterval</key><integer>$INTERVAL</integer>
  <key>RunAtLoad</key><true/>
  <key>StandardOutPath</key><string>$LOG_FILE</string>
  <key>StandardErrorPath</key><string>$LOG_FILE</string>
</dict>
</plist>
PLIST_EOF
    launchctl bootout "gui/$(id -u)/$LABEL" 2>/dev/null || true
    launchctl bootstrap "gui/$(id -u)" "$PLIST"
    launchctl kickstart -k "gui/$(id -u)/$LABEL"
    echo "✓ 已安装 ${LABEL}（每 ${INTERVAL}s 推一次 → 第 ${PAGE_ID} 页）"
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