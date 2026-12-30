#!/usr/bin/env bash
# 在公网服务器上安装 NOTE4 数据出口。需要 root。
#
#   sudo ./install.sh
#
# 装完会打印两把令牌：
#   读令牌 → 烧进/配网时写进设备
#   写令牌 → 只给 Mac mini 的上行脚本用
set -euo pipefail

APP=/opt/zectrix-note4
DATA=/var/lib/zectrix-note4
ETC=/etc/zectrix-note4
HERE=$(cd "$(dirname "$0")" && pwd)

mkdir -p "$APP" "$ETC"
chmod 700 "$ETC"

install -m 0644 "$HERE/service.py" "$APP/service.py"

# 令牌只生成一次：已经存在就不覆盖，免得重装一次设备就失联
[ -f "$ETC/read.token" ]  || openssl rand -hex 16 > "$ETC/read.token"
[ -f "$ETC/write.token" ] || openssl rand -hex 16 > "$ETC/write.token"
chmod 600 "$ETC/read.token" "$ETC/write.token"

# 这台机器同时跑着中转，所以服务本身关进沙箱：
# 不用 root（DynamicUser）、系统目录只读、没有 home、没有设备节点、
# 内存上限 64MB、系统调用白名单。真被攻破也拿不到 tailnet 的凭据。
cat > /etc/systemd/system/zectrix-note4.service <<'UNIT'
[Unit]
Description=ZECTRIX NOTE4 data endpoint
After=network-online.target
Wants=network-online.target

[Service]
Type=simple
DynamicUser=yes
StateDirectory=zectrix-note4
# 沙箱里的进程是 DynamicUser，读不到 root 600 的令牌文件，
# 由 systemd 以 root 身份读出来，塞进只有本服务可见的凭据目录
LoadCredential=read:/etc/zectrix-note4/read.token
LoadCredential=write:/etc/zectrix-note4/write.token
ExecStart=/usr/bin/python3 /opt/zectrix-note4/service.py
Environment=PORT=8787
Environment=DATA_DIR=/var/lib/zectrix-note4
Restart=always
RestartSec=3

NoNewPrivileges=yes
ProtectSystem=strict
ProtectHome=yes
PrivateTmp=yes
PrivateDevices=yes
ProtectKernelTunables=yes
ProtectKernelModules=yes
ProtectControlGroups=yes
RestrictAddressFamilies=AF_INET AF_INET6
RestrictNamespaces=yes
LockPersonality=yes
MemoryMax=64M
TasksMax=32
SystemCallFilter=@system-service
SystemCallErrorNumber=EPERM

[Install]
WantedBy=multi-user.target
UNIT

systemctl daemon-reload
systemctl enable --now zectrix-note4

sleep 1
echo "--- 自检 ---"
if ! curl -s --max-time 5 http://127.0.0.1:8787/health; then
  echo
  echo "✗ 自检失败，下面是服务日志的最后 20 行："
  journalctl -u zectrix-note4 -n 20 --no-pager || true
  exit 1
fi
echo
echo "读令牌: $(cat "$ETC/read.token")"
echo "写令牌: $(cat "$ETC/write.token")"
echo
echo "别忘了在云厂商安全组放行 TCP 8787（0.0.0.0/0）。"