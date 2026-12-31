#ifndef ZX_UI_H_
#define ZX_UI_H_

#include <ctime>

#include "zectrix_canvas.h"
#include "zx_net.h"

/** 应用状态：按键改它，UiDraw 按它出图 */
struct AppState {
    enum class View { kBoot, kProv, kConnecting, kFailed, kOff, kApp };
    /** 层级：页 → 下一层（明细）。确认键往下走，到明细页确认就往上返 */
    enum class Layer { kPage, kDetail, kWifiList };

    View view = View::kBoot;
    Layer layer = Layer::kPage;
    int app = 0;   // 0 = 用量 App，1 = 设置
    int tab = 0;   // 当前页（tab）：上下键直接切页
    int sub = 0;   // 明细页里的子视图（今日页有 明细/分时/分机/模型）
    bool drawer = false;
    int cursor = 0;
    int set_cursor = 0;
    int power_cursor = 0;  // 电源页：0=重启 1=关机
    int sync_min = 10;  // 默认 10 分钟；设置页可在 5/10/30/60 之间切
    bool partial_refresh = true;
    bool dark_skin = false;   // 暗黑皮肤：整幅画面反色（二维码页/关机画面除外）
    const char* tip = nullptr;

    // 0 = 通用列表（分时 / 分机 / 关于设备）
    // 1 = 今日构成（V1-1）  2 = 逐日账单（V2-1）  3 = 成本真相（V3-1）
    int detail_style = 0;
    // 通用明细页（今日明细 / 分时 / 分机 / 关于设备 都复用它）
    char detail_title[16] = {};
    char detail_label[6][28] = {};
    char detail_value[6][28] = {};
    int detail_count = 0;

    // 设置 → Wi-Fi 管理：已保存的几组（最多 5） + 最后一行「添加新网络」
    int wifi_count = 0;
    int wifi_cursor = 0;
    char wifi_ssid[ZX_WIFI_MAX_PROFILES][33] = {};
    /** 选中某条网络后弹出的操作菜单：-1=关着，0=连接，1=删除 */
    int wifi_menu_sel = -1;

    /** 配网页：上一次提交没连上，在屏上提一句（不然用户以为没生效） */
    bool prov_failed = false;
};

/** 画图要用到的「实时信息」 */
struct UiEnv {
    const ZxSnapshot* data = nullptr;
    bool wifi = false;
    /** 连得上外网、最近一次数据同步成功（wifi 只是「连上了路由器」） */
    bool net_ok = false;
    int battery = 0;
    bool charging = false;      // 真的在给电池充电
    bool power_present = false; // 插着电（充满时 charging 为 false，但仍在供电）
    bool charge_cv = false;     // 充电器已经进恒压段（快充满了）
    bool charge_precharge = false;  // 涓流预充（电太低了）
    bool battery_valid = false;
    /** 有没有可信的电量百分比（插着电时可能还没有） */
    bool battery_known = false;
    /** 电池电压（mV），电池页显示用 */
    int battery_mv = 0;
    /** 真实睡眠时间占比（%），-1 = 还没统计够 */
    int sleep_percent = -1;
    /** 充电器说「已充满」 */
    bool charge_full = false;
    const char* ssid = "";
    const char* ap_ssid = "";
    /** 固件版本（开机页右下角显示，取自编译时的 git 版本号） */
    const char* version = "";
    /** 连接页：已经等了几秒（真时间，由网络层每秒回调）/ 最多等几秒 */
    int connect_seconds = 0;
    int connect_timeout = 15;
    const char* ip = "";
    const char* data_error = nullptr;
    /** 上一次连不上 Wi-Fi 的原因（“密码不对”“没搜到这个 Wi-Fi”…），连上就清空 */
    const char* net_hint = nullptr;
    tm now = {};
    bool time_valid = false;
};

void UiDraw(ZectrixCanvas* canvas, const AppState& st, const UiEnv& env);

/** 一个 App 里的「页」：上下键在页之间切换，像手机上的 tab */
struct UiTab {
    const char* title;
    bool has_detail;  // 有没有下一层可进
};
extern const UiTab kUiTabs[];
extern const int kUiTabCount;

#endif  // ZX_UI_H_