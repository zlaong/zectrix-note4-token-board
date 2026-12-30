# 网络方案决策记录

## 背景

远程开发机（运行 OpenCode 和拓竹打印机）通过 Tailscale 组建虚拟局域网。ESP32 设备需要能访问远程开发机上的服务。

## 方案对比

### 方案 A：ESP32 运行 MicroLink Tailscale 客户端

**技术实现**：
- 使用 ESP-IDF 组件：`fugo101/microlink` (v3.1.1+)
- 支持 ESP32-S3 + 8MB PSRAM（完全匹配 ZECTRIX Note 4 硬件）
- 实现完整 Tailscale 协议：ts2021 + WireGuard + DERP + DISCO + STUN

**内存开销**：
- SRAM：~100KB 静态分配
- PSRAM：64KB+ 缓冲区（MapResponse 解析、WireGuard 数据包）
- 对你的设备（512KB SRAM + 8MB PSRAM）来说充足

**配置步骤**：
1. 在 Tailscale 管理后台生成 auth key（可复用密钥）
2. ESP-IDF `menuconfig` 配置 PSRAM、分区表、TLS
3. 代码中初始化 MicroLink：
   ```c
   microlink_config_t config;
   microlink_get_default_config(&config);
   config.auth_key = "tskey-auth-xxxxx";  // 从 NVS 读取
   config.device_name = "note4-80456b36c274";
   microlink_t *ml = microlink_init(&config);
   microlink_connect(ml);
   ```
4. 设备获得 Tailscale VPN IP（如 `100.64.x.x`），可以被 tailnet 中任何设备访问

**优点**：
- ✅ 设备是 tailnet 的一等公民，端到端加密
- ✅ 不依赖本地常驻机器，设备可以随意移动/切换网络
- ✅ MagicDNS 自动分配域名（`note4-device.your-tailnet.ts.net`）
- ✅ 远程开发机可以直接用 VPN IP 或域名连接设备

**缺点**：
- ❌ 固件复杂度增加（多了 WireGuard 协议栈）
- ❌ 内存占用增加（但对你的设备不是问题）
- ❌ 需要 Tailscale auth key（配置多一步）

**适用场景**：
- 设备会移动（家里、公司、其他地方）
- 想要最大的灵活性和安全性
- 不想依赖本地常驻机器

---

### 方案 B：本地 Mac 当 Tailscale Subnet Router

**技术实现**：
- 本地 Mac（或任何常驻机器）运行：
  ```bash
  sudo tailscale up --advertise-routes=192.168.x.0/24
  ```
- 在 Tailscale 管理后台批准这条路由
- ESP32 保持正常 Wi-Fi 连接，不需要任何 Tailscale 代码
- 远程开发机通过 Mac 的 Tailscale 代理访问 ESP32 的局域网 IP

**优点**：
- ✅ ESP32 固件零修改，完全不涉及 VPN 逻辑
- ✅ 内存开销小，代码简单
- ✅ 调试阶段方便（不用每次改固件都管 auth key）

**缺点**：
- ❌ **依赖本地常驻机器**（Mac 关机就断了）
- ❌ 设备必须在同一个局域网（换网络就失效）
- ❌ 局域网内其他设备也能访问 ESP32（安全边界变宽）
- ❌ 不是点对点加密（流量经过 subnet router 转发）

**适用场景**：
- 设备固定在家里/办公室，不会移动
- 本地有一台 24 小时开机的机器（Mac/NAS/树莓派）
- 希望固件保持简单

---

## 推荐方案

**初期开发阶段（现在）**：先用**方案 B（Subnet Router）**
- 理由：你现在主要精力在搞清楚硬件驱动（Wi-Fi、音频、墨水屏、按键），网络连接只是基础设施，先用最简单的方式打通，避免一开始就陷入 WireGuard 协议栈和 Tailscale 握手逻辑的坑
- 操作：本地 Mac 跑 `sudo tailscale up --advertise-routes=192.168.1.0/24`（改成你家网段），批准路由，ESP32 直接 Wi-Fi 连本地路由器，用局域网 IP 通信即可

**长期迭代（未来）**：升级到**方案 A（MicroLink）**
- 触发条件：当固件的核心功能（OpenCode 助手、拓竹监控）都跑通了，想让设备脱离本地依赖、可以带到任何地方用的时候
- 理由：那时候你对 ESP-IDF 已经很熟了，再加一个 MicroLink 组件不算复杂，而且收益明显（设备真正成为"便携式算力中枢控制器"）

---

## 决策记录

- **当前阶段**：方案 B（Subnet Router）
- **开发机操作系统**：Linux（待确认）
- **ESP32 所在网段**：192.168.x.0/24（待确认具体网段）
- **远程开发机 Tailscale 域名/IP**：（待确认）

---

**创建时间**：2026-10-09  
**决策人**：用户 + AI 助手  
**状态**：待用户确认网段和开发机信息
