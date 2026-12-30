#!/usr/bin/env python3
"""ZECTRIX NOTE4 的数据出口。

职责只有两点，刻意不解析业务语义、不渲染画面：

  POST /api/v1/snapshot   Mac mini 把设备要的那份 JSON 推上来（带写令牌）
  GET  /api/v1/snapshot   设备取这份数据（带读令牌，带 ETag，没变就 304）
  GET  /health            无需鉴权，给监控用

只用 Python 标准库，Ubuntu 自带 python3 直接能跑，不需要装 Node/Docker。
"""

import hashlib
import json
import os
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

DATA_DIR = os.environ.get("DATA_DIR", "/var/lib/zectrix-note4")
PORT = int(os.environ.get("PORT", "8787"))
MAX_BODY = 256 * 1024       # 设备包现在约 1.3KB，留足余量
SNAPSHOT = "snapshot.json"


# systemd 会把 LoadCredential 指定的文件放进这个目录，权限是给本进程专用的。
# 沙箱里的服务跑在 DynamicUser 下，读不到 root 600 的 /etc/zectrix-note4/*.token，
# 所以正式部署走凭据目录；本地调试才回退到环境变量和明文文件。
CREDENTIALS_DIR = os.environ.get("CREDENTIALS_DIRECTORY")


def read_token(env_key, cred_name, file_path):
    value = os.environ.get(env_key)
    if value:
        return value.strip()
    if CREDENTIALS_DIR:
        path = os.path.join(CREDENTIALS_DIR, cred_name)
        if os.path.exists(path):
            with open(path, "r", encoding="utf-8") as f:
                return f.read().strip()
    with open(file_path, "r", encoding="utf-8") as f:
        return f.read().strip()


READ_TOKEN = read_token("READ_TOKEN", "read", "/etc/zectrix-note4/read.token")
WRITE_TOKEN = read_token("WRITE_TOKEN", "write", "/etc/zectrix-note4/write.token")


class Handler(BaseHTTPRequestHandler):
    server_version = "zectrix-note4/1"
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):  # 别把每个请求都写进 journal
        pass

    # ---------- 工具 ----------
    def authed(self, token):
        return self.headers.get("Authorization", "") == "Bearer " + token

    def out(self, code, body=b"", extra=None):
        self.send_response(code)
        for key, value in (extra or {}).items():
            self.send_header(key, value)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def snapshot_path(self):
        return os.path.join(DATA_DIR, SNAPSHOT)

    def read_snapshot(self):
        try:
            with open(self.snapshot_path(), "rb") as f:
                return f.read()
        except FileNotFoundError:
            return None

    # ---------- 路由 ----------
    def do_GET(self):
        if self.path == "/health":
            body = self.read_snapshot()
            if body is None:
                self.out(200, b'{"ok":true,"data":false}\n',
                         {"Content-Type": "application/json"})
                return
            mtime = int(os.stat(self.snapshot_path()).st_mtime)
            payload = ('{"ok":true,"data":true,"bytes":%d,"updated":%d}\n'
                       % (len(body), mtime)).encode()
            self.out(200, payload, {"Content-Type": "application/json"})
            return

        if self.path.startswith("/api/v1/snapshot"):
            if not self.authed(READ_TOKEN):
                self.out(401, b"unauthorized\n")
                return
            body = self.read_snapshot()
            if body is None:
                self.out(503, b"no data yet\n")
                return
            # ETag 用内容摘要：Mac mini 每次都会推，但没变化时设备不该重绘
            etag = '"%s"' % hashlib.sha256(body).hexdigest()[:16]
            if self.headers.get("If-None-Match") == etag:
                self.out(304, b"", {"ETag": etag})
                return
            self.out(200, body, {
                "Content-Type": "application/json; charset=utf-8",
                "ETag": etag,
                "X-Server-Time": str(int(time.time())),
                "Cache-Control": "no-cache",
            })
            return

        self.out(404, b"not found\n")

    def do_POST(self):
        if not self.path.startswith("/api/v1/snapshot"):
            self.out(404, b"not found\n")
            return
        if not self.authed(WRITE_TOKEN):
            self.out(401, b"unauthorized\n")
            return
        length = int(self.headers.get("Content-Length") or 0)
        if length <= 0 or length > MAX_BODY:
            self.out(413, b"bad size\n")
            return
        body = self.rfile.read(length)

        # 只做最基本的结构校验：能解析成 JSON 且带 v 字段。
        # 业务字段的校验是 Mac mini 的事，这里不越界。
        try:
            if "v" not in json.loads(body):
                raise ValueError("missing v")
        except Exception:
            self.out(400, b"bad json\n")
            return

        # 先写临时文件再原子替换：设备随时可能来读，不能让它拿到写了一半的包
        os.makedirs(DATA_DIR, exist_ok=True)
        tmp = self.snapshot_path() + ".tmp"
        with open(tmp, "wb") as f:
            f.write(body)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, self.snapshot_path())
        self.out(200, (hashlib.sha256(body).hexdigest()[:16] + "\n").encode())


if __name__ == "__main__":
    os.makedirs(DATA_DIR, exist_ok=True)
    print(f"listening on 0.0.0.0:{PORT}, data={DATA_DIR}", flush=True)
    ThreadingHTTPServer(("0.0.0.0", PORT), Handler).serve_forever()