#ifndef ZX_NET_H_
#define ZX_NET_H_

#include <cstdint>

#include "esp_err.h"

// ---------- 设备契约（和 usage-hub/src/device-contract.js 一一对应） ----------
// 只留界面用得上的字段，全部定长数组，解析时不做动态分配——
// 设备内存紧张，且快照只有 1.2KB，没必要为它搞一套通用 JSON 树。

#define ZX_MAX_DAYS 31
#define ZX_MAX_RECENT 28
#define ZX_MAX_NODES 6
#define ZX_MAX_MODELS 4
#define ZX_MAX_TOOLS 4

struct ZxDay {
    uint8_t d = 0;      // 几号
    double t = 0;       // 当天 token
};

/** 近 28 天逐日（跨月）：热力图和「单日最高」用 */
struct ZxRecent {
    uint8_t d = 0;      // 几号
    uint8_t m = 0;      // 几月
    double t = 0;       // 当天 token
    double c = 0;       // 当天费用（元）
    char model[28] = {};  // 当天主力模型（最长 deepseek-v4.1-flash-1017 = 24 字节）
};

struct ZxNode {
    char label[24] = {};  // 机器名
    double today = 0;
    double share = 0;     // 今日占比 0..1
    double month = 0;
    double cost = 0;      // 今日费用（元）
    double cost_month = 0;// 本月费用（元）
    int events = 0;       // 今日请求数（0 = 服务端没给）
    char tool[20] = {};   // 主力工具
};

struct ZxNameValue {
    char label[28] = {};
    double total = 0;
    double cost = 0;    // 费用（元）
    int cache = 0;      // 缓存率，百分比整数
};

struct ZxSnapshot {
    int64_t at = 0;            // 数据生成时间（毫秒）
    double today_total = 0;
    double today_cost = 0;
    double today_cache = 0;
    double today_input = 0;
    double today_output = 0;
    int today_events = 0;
    double today_prev = 0;     // 昨天到同一时刻的累计（首页「较昨日」按时间进度比）

    double hourly[24] = {};
    int peak_hour = 0;
    double peak_total = 0;

    double month_total = 0;
    double month_cost = 0;
    double month_input = 0;
    double month_output = 0;
    double month_cache = 0;    // 本月缓存读取量（算「缓存已省」）
    double month_budget = 0;   // 预算基线：上月实际花费（元），0 = 没有可用历史
    ZxDay days[ZX_MAX_DAYS] = {};
    int day_count = 0;

    ZxRecent recent[ZX_MAX_RECENT] = {};
    int recent_count = 0;

    ZxNode nodes[ZX_MAX_NODES] = {};
    int node_count = 0;

    ZxNameValue models[ZX_MAX_MODELS] = {};
    int model_count = 0;

    ZxNameValue month_models[ZX_MAX_MODELS] = {};
    int month_model_count = 0;

    ZxNameValue tools[ZX_MAX_TOOLS] = {};
    int tool_count = 0;
};

/** 配网状态：主循环按它决定画哪一屏 */
enum class ZxNetState {
    kNoCredentials,  // 从没配过，等用户扫码
    kPortalRunning,  // 热点已开，等用户在网页里填 Wi-Fi
    kConnecting,     // 正在连家里的 Wi-Fi
    kConnected,      // 已连上
    kFailed,         // 连不上（密码错 / 信号差）
};

// ---------- Wi-Fi 档案（最多 5 组） ----------
// 第 0 组 = 最近一次连上的，开机优先试；配网页每提交一次就加一组。
// 连接时不挨个盲试：扫一遍，只连「已保存且信号最好」的那一个。
#define ZX_WIFI_MAX_PROFILES 5

/** 新增/更新一组账号，并把它排到第 0 组（超出 5 组丢最旧的） */
bool ZxWifiStoreSave(const char* ssid, const char* pass);
/** 连上之后把这组提到第 0 组 */
bool ZxWifiStorePromote(const char* ssid);
/** 删掉一组（设置页 / 配网页用） */
bool ZxWifiStoreRemove(const char* ssid);
int ZxWifiStoreCount();
bool ZxWifiStoreGet(int index, char* ssid, int ssid_len, char* pass, int pass_len);
void ZxWifiStoreClear();

class ZxNet {
public:
    esp_err_t Init();

    /** 有没有存过 Wi-Fi 账号（最多 5 组，第 0 组是最近用的） */
    bool HasCredentials();
    /**
     * 本地调试用：只有在构建目录里放了 zx_debug.h 时才有实际动作，
     * 否则永远返回 false。作用是不靠手机配网也能验证整条链路。
     */
    bool DebugAutoProvision();
    void GetSsid(char* out, int len);

    /** 开热点 + 二维码里的配置页；SSID 形如 ZECTRIX-A1B2（开放网络，无密码） */
    esp_err_t StartPortal();
    void StopPortal();
    /** 配网热点的名字（ZECTRIX-XXXX），二维码里用的就是它 */
    void GetApSsid(char* out, int len);
    /** 热点是不是还开着（连上家里 Wi-Fi 之后才关，别提前掐断手机） */
    bool PortalRunning() const;
    /** 用户在网页里提交了吗？提交了就返回 true 并填出 ssid/pass */
    bool TakePortalSubmission(char* ssid, int ssid_len, char* pass, int pass_len);

    esp_err_t Connect(int timeout_ms);
    /** 直接连指定的一组（配网页刚提交的那组）；没有这组返回 NOT_FOUND */
    esp_err_t ConnectTo(const char* ssid, int timeout_ms);
    bool IsConnected();
    /**
     * 省电：同步完把射频关掉，下次同步前再唤醒。
     * 关掉时 IsConnected() 仍返回 true（我们把它当「上一次同步是通的」），
     * 这样状态栏不会在两次同步之间闪成离线。
     */
    void SuspendRadio();
    /** 唤醒射频并等它重新拿到 IP；没在休眠就直接返回当前连接状态 */
    bool ResumeRadio(int timeout_ms);
    /** 连接等待期间每秒回调一次（参数：已等秒数），给界面画真进度用 */
    void SetConnectTick(void (*tick)(void* ctx, int seconds), void* ctx);
    /** 上一次连不上的原因（给屏幕显示用）；连上后返回空串 */
    const char* FailHint();
    void GetIp(char* out, int len);

    /** 拉一帧快照。失败时 out 保持原样。 */
    bool FetchSnapshot(ZxSnapshot* out, int timeout_ms);

    void set_state(ZxNetState s) { state_ = s; }

private:
    esp_err_t ConnectWithCreds(const char* ssid, const char* pass, int timeout_ms);
    ZxNetState state_ = ZxNetState::kNoCredentials;
};

#endif  // ZX_NET_H_