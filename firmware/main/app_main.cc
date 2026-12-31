/**
 * ZECTRIX NOTE4 —— 设备端主程序
 *
 * 屏幕 400×300 1bpp，没有触摸。交互模型和网页原型完全一致：
 *   上下移焦点、短按确认进入、长按退一层；根页长按开抽屉，抽屉第一项是「刷新」。
 *
 * 数据链路只有一条：连上 Wi-Fi 后 GET /api/v1/snapshot（约 1.2KB），
 * 之后翻页、下钻全在本地算，不再发请求。
 */
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_sleep.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "zectrix_board.h"
#include "zectrix_board_config.h"
#include "zectrix_canvas.h"
#include "zectrix_epd.h"
#include "zectrix_nfc.h"
#include "rtc_pcf8563.h"

#include "app_config.h"
#include "ui.h"
#include "zx_draw.h"
#include "zx_battery.h"
#include "zx_net.h"

#if defined(__has_include)
#if __has_include("zx_debug.h")
#include "zx_debug.h"
#endif
#endif

#if defined(ZX_DEBUG_FONT_RULER)
#include "zx_font_ruler.h"
#endif

namespace {

constexpr const char* kTag = "note4";

// 真实睡眠统计（微秒 + 次数）：用来算「醒着的时间占比」。
// 插着 USB 时为了保住串口我们自己拿 NO_LIGHT_SLEEP 锁（见 ServiceUsbAwake），
// 那段统计没有意义，所以拔电的瞬间清零重算 —— 屏幕上的「已睡 X%」只反映电池供电的真实情况。
static int64_t g_sleep_us = 0;
static int64_t g_sleep_count = 0;
static int64_t g_sleep_base_us = 0;

// 上一次成功拉到的数据存这里：断网 / 重启之后先把旧数据摆出来，别留一片空白。
constexpr const char* kCacheNamespace = "zxcache";
constexpr const char* kCacheKey = "snap";
constexpr const char* kSettingsNamespace = "zxsettings";
constexpr const char* kSetDark = "dark";
constexpr const char* kSetSync = "sync";
constexpr const char* kSetPartial = "part";

// 柱状图占用的纵向范围：这一段只能走灰阶，不能走黑白局刷
constexpr int kChartTop = 160;

/** 4 级灰阶刷新（一遍绝对波形，约 1.2 秒）；y0 < 0 表示整屏 */
esp_err_t RefreshGray4(zectrix_epd_handle_t epd, const uint8_t* frame, int x0, int y0,
                       int x1, int y1) {
    if (frame == nullptr) return ESP_ERR_INVALID_ARG;
    if (y0 < 0 || y1 < y0 || y1 >= ZectrixCanvas::kHeight) {
        return zectrix_epd_refresh_gray4(epd, nullptr, frame, ZECTRIX_EPD_4BPP_FRAME_BYTES);
    }
    zectrix_epd_rect_t box = {x0, y0, x1 - x0 + 1, y1 - y0 + 1};
    return zectrix_epd_refresh_gray4(epd, &box, frame, ZECTRIX_EPD_4BPP_FRAME_BYTES);
}

/**
 * 灰阶（4bpp）开关。
 *
 * 这块屏的 16 级灰阶只能靠「从白底开始叠 5 遍」实现，一次 7.55 秒；
 * 而且刷完驱动必须再补一次 1.33 秒的黑白全刷，才能恢复 410 毫秒的局刷。
 * 也就是说：只要用灰阶，静置海报一挂上，之后每次同步、每次按键都躲不开全刷。
 *
 * 现在关掉。看板的「轻重」改由 1bpp 网点承担（像素级 4×4 Bayer），
 * 任何变化都走单窗口局刷，最差一次 1.33 秒全刷，不会再出现 7.5 秒的长黑闪。
 * 想再看灰阶就把它改成 1（同时 kBoardGray / kGrayPoster 才会有意义）。
 */
#define ZX_ENABLE_GRAY 1

#if ZX_ENABLE_GRAY
// 看板页的灰阶帧（400×300，两像素一字节）。60KB。
// 放 PSRAM：内部 RAM 只有 512KB，Wi-Fi + TLS 已经吃掉大半，别拿它装图。
static uint8_t* g_gray_frame = nullptr;
#endif

// 刷屏规则（对齐原厂固件的 dirty + remaining 预算思路）：
//   1) 冷启动 / 换页 → 全刷；
//   2) 真实变化像素超过屏幕 35% → 全刷（不是包围盒，见 Render 里的注释）；
//   3) 连着局刷 8 次、或累计脏像素超过 3 屏 → 插一次全刷清残影；
//   4) 脏区包围框超过整屏 50% → 全刷（都这么大一块了，不如顺手清残影）；
//   5) 局刷报错 → 立刻全刷补救。
constexpr int kMaxPartialStreak = 8;
// 灰阶刷新攒到这个次数也要来一次深度清屏（白底 1bpp + 灰阶4）
constexpr int kMaxGrayRefreshStreak = 6;
constexpr int kMaxDirtyScreens = 3;
// 局刷窗口超过屏幕这个比例就直接全刷。灰阶带刷和全刷耗时几乎一样
// （1.36s vs 1.33s），但前者只会把这一大块推黑再拉回来，看着像花屏。
constexpr int kMaxPartialBoxPercent = 50;
// 黑白局刷窗口的取舍：列表首尾互跳会同时改最上和最下两行，包围框接近整屏，
// 但真实变化像素很少（<35%），一次局刷约 750ms 仍比全刷 1.33 秒快且不闪整屏。
constexpr int kMaxBwPartialBoxPercent = 85;

// 静置美化：看板页停手这么久之后，做一次灰阶全刷（7.5 秒，没人看的时候做）。
// 拿起按键时先补一次黑白全刷（1.3 秒）把面板拉回快速路径，之后又是 49ms 局刷。
constexpr uint32_t kGrayIdleMs = 10000;

// 定期清残影：软件算不清面板的真实残留，就按时间兜底。
// 到点了就整屏全刷一次（1.33 秒），保证再久也不会积累成脏底。
constexpr uint32_t kFullRefreshMs = 30u * 60u * 1000u;

// 状态栏时钟单独限频：墨水屏每刷一次都是一次真实耗电，在线看板上
// 「走一分钟刷一次」一天就是 1440 次，还会把局刷次数顶到上限、
// 逼出一次 7.5 秒的灰阶全刷。默认跟数据同步同频（10 分钟），
// 按键 / 同步 / 切页都会立刻重画，所以人看到的时间不会是旧的。
constexpr uint32_t kClockIdleMs = 10u * 60u * 1000u;
// 充电灯是纯开关（没有 PWM 亮度），就靠时间表达状态：
// 插上线亮这么多毫秒当「插上了」的提示，之后只有没充满才常亮，充满了就灭。
constexpr uint32_t kChargeLedFlashMs = 3000;
constexpr int kBootSplashMs = 1200;
constexpr int kConnectTimeoutMs = 15000;

// 同步失败后的重试退避：1 → 2 → 4 → 8 → 10 分钟封顶。
// 以前失败时 last_sync_ms_ 不更新，主循环每一轮（约 250ms）都会再发一次
// HTTP/TLS 请求，断网放一晚就一直空转（串口里 260ms 一条「拉快照失败」），
// 电池就是这么被耗光的。
constexpr uint32_t kSyncRetryMinMs = 60u * 1000u;
constexpr uint32_t kSyncRetryMaxMs = 10u * 60u * 1000u;
// 配网热点开出来 15 分钟还没人提交，就自己关掉，别整晚开着 AP 广播。
constexpr uint32_t kPortalIdleTimeoutMs = 15u * 60u * 1000u;

/** 两个时间点之间是否过了 ms 毫秒 */
bool Elapsed(uint32_t now_ms, uint32_t since_ms, uint32_t ms) {
    return static_cast<uint32_t>(now_ms - since_ms) >= ms;
}

/** 和 ui.cc 里那 5 档电池图标同一套分桶（只用来判断「要不要重画」） */
int BatteryBucket(int percent) {
    // 必须和 ui.cc 的 BatteryLevel 保持同一套阈值，否则图标该变时不重画。
    if (percent > 90) return 0;
    if (percent > 55) return 1;
    if (percent > 35) return 2;
    if (percent > 15) return 3;
    return 4;
}

class App {
public:
    /** 连接等待期间每秒被网络层叫一次，刷新「已等 N 秒」 */
    void OnConnectTick(int seconds);
    void Run();

private:
    void InitHardware();
    void LoadSettings();
    void SaveSettings();
    void ServiceChargeLed();
    void ServiceLowBattery();
    void ServiceUsbAwake();
    void Render(bool force_full = false);
    void FullRefresh(const char* reason, bool clean_base = false);
    esp_err_t CleanWhiteBase();
    bool GrayBoard() const;
    bool GrayPosterWanted() const;
    void ShowGrayPoster();
    void ShowGrayBand(int x0, int y0, int x1, int y1);
#if defined(ZX_DEBUG_FONT_RULER)
    void ShowFontRuler();  // 调试：字体标尺，上屏后自动回看板
#endif
    void HandleKey(const ZectrixButtonEvent& event);
    void OpenDetail(int sub);
    void ActivateMenuItem();
    void ActivateSetting();
    void OpenPower();
    void RestartDevice();
    void PowerOff();
    void OpenAbout();
    void OpenBattery();
    void OpenWifiManager();
    void RefreshWifiList();
    void ConnectWifiFromList(int index);

    void DeleteWifiFromList(int index);
    void ShowTip(const char* text, int hold_ms);
    bool LoadData();
    bool LoadCache();
    void SaveCache();
    void RefreshData();
    void StartProvisioning();
    void ConnectWithUi(bool offline_fallback = true, const char* ssid_hint = nullptr);
    void Tick();
#if defined(ZX_DEBUG_SELFTEST)
    void SelfTest();
#endif

    static constexpr int kUp = -1;
    static constexpr int kDown = 1;

    ZectrixBoard board_;
    ZectrixCanvas canvas_;
    ZectrixCanvas shown_;  // 屏幕上当前这一帧，用来算差量
    zectrix_epd_handle_t epd_ = nullptr;
    ZxNet net_;

    AppState st_;
    UiEnv env_;
    ZxSnapshot snap_;
    bool have_data_ = false;
    bool data_ok_ = false;  // 最近一次拉数据是否成功（状态栏据此画划掉的 Wi-Fi）
    uint32_t last_sync_ms_ = 0;
    uint32_t connect_start_ms_ = 0;   // 本次连接界面出现的时刻，进度条按它走真时间
    uint32_t sync_backoff_ms_ = 0;   // 下次同步的退避时长；0 = 按设置的周期
    uint32_t prov_started_ms_ = 0;   // 配网热点开出来的时刻，用来做超时关闭
    bool force_sync_ = false;        // 刚恢复联网，立刻补一次数据
    bool net_was_connected_ = false;  // 上一轮看到的联网状态，用来抓「刚连上 / 刚断开」
    uint32_t last_power_ms_ = 0;
    uint32_t last_rtc_write_ms_ = 0;  // 上次把网络时间写进 RTC 的时刻
    bool rtc_written_ = false;         // 有没有成功写过一次（第一次要立刻写）
    uint32_t last_activity_ms_ = 0;  // 最后一次按键 / 重绘，用来判断「停手多久了」
    uint32_t last_full_ms_ = 0;      // 上一次全刷的时间
    uint32_t last_deep_ms_ = 0;      // 上一次带白底重置的深度清屏时间
    bool gray_poster_ = false;       // 屏幕上现在是一帧灰阶海报
    int last_tab_ = -1;              // 上一帧在第几页（用来识别切页）
    bool user_action_ = false;       // 这次变化是按键引起的（而不是定时同步）
    bool led_on_ = false;    // 充电指示灯当前状态，只在变化时动 GPIO
    bool led_plugged_ = false;      // 上一次判断时的「插着电」，用来抓插入的瞬间
    bool charge_full_ = false;      // 上一次读到的「电池已充满」
    uint32_t led_flash_at_ms_ = 0;  // 插入提示的起始时间
    uint32_t low_batt_since_ms_ = 0;  // 电量跌到 3% 以下的起点，0 = 没在计时
    uint32_t last_clock_ms_ = 0;     // 上一次因为「分钟变了」而重画的时刻（限频用）
    uint32_t charge_start_ms_ = 0;   // 这次插上线的时刻，0 = 不知道（开机就插着）
    uint32_t charge_start_epoch_ = 0;  // 同上，墙钟秒；存 NVS，重启不丢
    bool plugged_last_ = false;      // 上一轮的插电状态，用来抓「刚插上」
    int partial_count_ = 0;       // 连续局刷次数，攒够了做一次全刷清残影
    int gray_since_deep_ = 0;     // 距上次深度清屏累计的灰阶刷新次数
    uint64_t dirty_since_full_ = 0;  // 自上次全刷以来累计刷过的像素（残影预算）
    uint64_t dirty_since_deep_ = 0;  // 自上次深度清屏以来累计刷过的面积

    // 调试口保活：ESP32-S3 进轻睡眠会把 USB PHY 关掉，Mac 就认不出串口。
    // 插着电 / 停在「关于设备」时拿 NO_LIGHT_SLEEP 锁，别让 CPU 真的睡下去。
    esp_pm_lock_handle_t usb_pm_lock_ = nullptr;
    bool usb_awake_ = false;        // 锁现在是不是拿着，避免重复加解锁
    uint32_t about_awake_ms_ = 0;   // 电池供电时停在「关于设备」的起点，0 = 没在计时

    char ssid_[33] = {};
    char ap_ssid_[33] = {};
};

void App::InitHardware() {
    ESP_ERROR_CHECK(board_.Init());

    // 开机页右下角显示编译时的版本号（git 短哈希），排查问题时报这个号最准
    env_.version = esp_app_get_description()->version;

    // 轻睡眠：闲置时 CPU 降频/睡下去，有按键或到点自动醒，不重启、不重新刷屏。
    // 按键是低电平有效，睡眠期间也要能把它叫醒。
    esp_pm_config_t pm = {};
    pm.max_freq_mhz = 160;
    pm.min_freq_mhz = 80;
    pm.light_sleep_enable = true;
    if (esp_pm_configure(&pm) == ESP_OK) {
        // 调试串口的保活锁（ServiceUsbAwake 负责加解锁）。创建失败不影响主功能，
        // 只是插线后可能还是认不出串口。
        if (esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "usb", &usb_pm_lock_) != ESP_OK) {
            usb_pm_lock_ = nullptr;
        }
        gpio_wakeup_enable(ZECTRIX_BUTTON_UP, GPIO_INTR_LOW_LEVEL);
        gpio_wakeup_enable(ZECTRIX_BUTTON_DOWN, GPIO_INTR_LOW_LEVEL);
        gpio_wakeup_enable(ZECTRIX_BUTTON_OK, GPIO_INTR_LOW_LEVEL);
        esp_sleep_enable_gpio_wakeup();
        // 统计真实睡眠时间：只有它能回答「为什么放着也掉电」。
        // 每次睡醒累加实际睡了多久，日志里就能算出醒着的时间占比。
        esp_pm_sleep_cbs_register_config_t cbs = {};
        cbs.exit_cb = [](int64_t sleep_us, void* arg) -> esp_err_t {
            g_sleep_us += sleep_us;
            ++g_sleep_count;
            // 轻睡眠里 GPIO 中断不工作：按键把 CPU 叫醒后那一次中断已经丢了，
            // 醒来先读一次电平，有按下就把按键任务叫起来，否则这一按就白按。
            if (arg != nullptr) {
                static_cast<App*>(arg)->board_.NotifyIfButtonPressed();
            }
            return ESP_OK;
        };
        cbs.exit_cb_user_arg = this;
        cbs.exit_cb_prior = 2;
        if (esp_pm_light_sleep_register_cbs(&cbs) == ESP_OK) {
            ESP_LOGI(kTag, "轻睡眠已开启（按键唤醒）");
        } else {
            ESP_LOGI(kTag, "轻睡眠已开启（未挂统计回调）");
        }
    } else {
        ESP_LOGW(kTag, "轻睡眠没开起来，保持常醒");
    }

    zectrix_epd_config_t config = {};
    zectrix_epd_get_default_config(&config);
    // 全刷/灰阶刷新在低温柔性较大，2 秒 BUSY 超时容易误判；给到 5 秒
    config.busy_timeout_ms = 5000;
    ESP_ERROR_CHECK(zectrix_epd_new(&config, &epd_));
#if ZX_ENABLE_GRAY
    // 60KB 灰阶帧优先从 PSRAM 拿；拿不到就退回内部 RAM，功能不受影响
    g_gray_frame = static_cast<uint8_t*>(
        heap_caps_malloc(ZECTRIX_EPD_4BPP_FRAME_BYTES, MALLOC_CAP_SPIRAM));
    if (g_gray_frame == nullptr) {
        g_gray_frame = static_cast<uint8_t*>(
            heap_caps_malloc(ZECTRIX_EPD_4BPP_FRAME_BYTES, MALLOC_CAP_INTERNAL));
    }
    if (g_gray_frame != nullptr) {
        canvas_.SetGrayBuffer(g_gray_frame);  // 画的时候顺手把墨量也记下来
    } else {
        ESP_LOGW(kTag, "灰阶缓冲分配失败，看板退回黑白");
    }
#endif
    ESP_LOGI(kTag, "EPD 就绪");

    // 这一版没有 NFC 功能，但 NFC 芯片上电后会一直挂着（毫安级待机）。
    // 用不到就先关掉，以后做刷卡交互时再按需打开。
    if (board_.nfc() != nullptr) {
        board_.nfc()->PowerOff();
        ESP_LOGI(kTag, "NFC 电源已关闭（当前固件不用）");
    }

    ESP_ERROR_CHECK(net_.Init());

    // 开机打一行真实内存：不接串口也能从「关于设备」里看到同一组数字
    ESP_LOGI(kTag, "内存：内部空闲 %u KB（历史最低 %u KB），PSRAM 空闲 %u KB",
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024),
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
}

void App::Tick() {
    // 时间优先用系统时间：连上 Wi-Fi 后 SNTP 开始校时，之后每小时自动再校一次，
    // 所以只要网是通的，界面上就是准的。
    // RTC 只在断网时兜底 —— 它一年能漂几分钟，而且过去只在「开机连网后那 6 秒」
    // 里写过一次：那 6 秒没等到 NTP，RTC 就一直错着，之后再也没有机会纠正。
    env_.time_valid = false;
    const time_t sys_sec = time(nullptr);
    if (sys_sec > 1700000000) {
        localtime_r(&sys_sec, &env_.now);
        env_.time_valid = true;

        // 顺手把系统时间回写 RTC，每 10 分钟一次（第一次拿到网络时间立刻写）。
        // 写秒寄存器会清掉 PCF8563 的低电压标志，否则断电后 GetTime 一直返回
        // false，状态栏就永远停在 --/--。
        const uint32_t rtc_now = static_cast<uint32_t>(esp_timer_get_time() / 1000);
        if (!rtc_written_ || Elapsed(rtc_now, last_rtc_write_ms_, 10u * 60u * 1000u)) {
            last_rtc_write_ms_ = rtc_now;
            rtc_written_ = true;
            if (board_.rtc() != nullptr) {
                tm prev = {};
                if (board_.rtc()->GetTime(prev)) {
                    const time_t prev_sec = mktime(&prev);
                    const long drift = static_cast<long>(sys_sec - prev_sec);
                    if (std::labs(drift) >= 60) {
                        ESP_LOGW(kTag, "RTC 偏了 %ld 分钟，按网络时间拨正为 %04d-%02d-%02d %02d:%02d",
                                 drift / 60, env_.now.tm_year + 1900, env_.now.tm_mon + 1,
                                 env_.now.tm_mday, env_.now.tm_hour, env_.now.tm_min);
                    }
                }
                board_.rtc()->SetTime(env_.now);
            }
        }
    } else if (board_.rtc() != nullptr) {
        tm t = {};
        if (board_.rtc()->GetTime(t) && t.tm_year + 1900 >= 2024) {
            env_.now = t;
            env_.time_valid = true;
        }
    }
    // I2C 用完就把音频/上拉那条轨放下来（省一颗整天待机的编解码器）
    board_.ServicePowerRail();
    const ZectrixPowerSnapshot power = board_.ReadPowerSnapshot();
    env_.battery_valid = power.battery_valid;
    env_.battery_known = power.battery_percent_known;
    env_.battery = power.battery_percent;
    env_.battery_mv = power.battery_mv;
    env_.charge_full = power.charge.full;
    env_.charging = power.charge.charging;
    env_.power_present = power.charge.power_present;
    env_.charge_cv = power.charge.constant_voltage;
    env_.charge_precharge = power.charge.precharge;

    // 记下这次「插上线」的时刻：充电中没法用电压算百分比（充电器把电压顶在 4.2V），
    // 但至少能告诉用户已经充了多久；开机就插着电的记为未知，不瞎猜。
    {
        const bool plugged_now = env_.charging || env_.power_present;
        if (plugged_now && !plugged_last_) {
            charge_start_ms_ = static_cast<uint32_t>(esp_timer_get_time() / 1000);
            // 重启时本来就插着：沿用上次存下来的时刻，别用开机时间覆盖它
            if (charge_start_epoch_ == 0) {
                charge_start_epoch_ = env_.time_valid ? static_cast<uint32_t>(sys_sec) : 0;
                if (charge_start_epoch_ != 0) ZxBatterySaveChargeStart(charge_start_epoch_);
            }
        } else if (!plugged_now) {
            charge_start_ms_ = 0;
            if (charge_start_epoch_ != 0) {
                charge_start_epoch_ = 0;
                ZxBatterySaveChargeStart(0);
            }
        }
        plugged_last_ = plugged_now;
    }

    // 记一条电池日志（30 分钟一条）：以后问「昨晚掉了多少」有账可查
    if (env_.time_valid) {
        ZxPowerView pv;
        pv.mv = power.battery_mv;
        pv.percent = power.battery_percent_known ? power.battery_percent : -1;
        pv.charging = power.charge.charging;
        pv.full = power.charge.full;
        pv.plugged = power.charge.power_present || power.charge.charging;
        ZxBatteryLogTick(static_cast<uint32_t>(sys_sec), pv);
    }
    // 状态或电量变了才打一行，别刷屏：以后排查「灯不亮 / 不显示充电」直接看这行
    static int last_state = -1;
    static int last_pct = -1;
    if (static_cast<int>(power.charge.state) != last_state ||
        static_cast<int>(power.battery_percent) != last_pct) {
        last_state = static_cast<int>(power.charge.state);
        last_pct = static_cast<int>(power.battery_percent);
        char pct_text[16] = "未知";
        if (power.battery_percent_known) {
            snprintf(pct_text, sizeof(pct_text), "%u%%", power.battery_percent);
        }
        ESP_LOGI(kTag, "电源：detect=%d full=%d → 状态%d 在位=%d 充电=%d 满=%d，电池 %umV %s",
                 gpio_get_level(GPIO_NUM_2), gpio_get_level(GPIO_NUM_1),
                 static_cast<int>(power.charge.state), power.charge.power_present,
                 power.charge.charging, power.charge.full, power.battery_mv, pct_text);
    }
    // 充电指示灯：插上线先亮 3 秒确认「插上了」，充满后熄灭（软件没有亮度档位，只能靠亮/灭）
    charge_full_ = power.charge.full;
    ServiceChargeLed();
    env_.wifi = net_.IsConnected();
    env_.net_ok = env_.wifi && data_ok_;
    env_.net_hint = net_.FailHint();
    env_.connect_timeout = kConnectTimeoutMs / 1000;
    env_.ssid = ssid_;
    env_.ap_ssid = ap_ssid_;
    env_.data = have_data_ ? &snap_ : nullptr;
}

/**
 * 低电量收尾：原厂到 0% 会自己关机（固件里有 “Battery depleted, shutting down”
 * 这句日志），我们之前完全不管，等于让电池保护板硬切。
 *
 * 电压法在尾部特别陡（3.6V 还有 31%，3.44V 就是 0%），Wi-Fi 一发射就可能
 * 读到 0%。所以必须「连续 2 分钟都在 3% 以下」才动手，一次塌陷不算。
 */
void App::ServiceLowBattery() {
    const uint32_t now_ms = static_cast<uint32_t>(esp_timer_get_time() / 1000);
    const bool plugged = env_.charging || env_.power_present;
    if (plugged || !env_.battery_known || env_.battery > 3) {
        low_batt_since_ms_ = 0;
        return;
    }
    if (low_batt_since_ms_ == 0) low_batt_since_ms_ = now_ms;
    if (!Elapsed(now_ms, low_batt_since_ms_, 120u * 1000u)) return;

    ESP_LOGW(kTag, "电量耗尽（%d%%），关机", env_.battery);
    st_.tip = "电量耗尽，请插电";
    Render(true);
    vTaskDelay(pdMS_TO_TICKS(3000));
    st_.tip = nullptr;         // 屏上留着这句话（墨水屏不刷不掉）；万一 USB 又插上了，下次重绘会清掉
    board_.CutBatteryPower();  // 拉低电源锁存；插着 USB 时硬件仍会供电
    low_batt_since_ms_ = 0;
}

// 充电灯状态机：
//   插上电 → 亮 3 秒（告知「插上了」）
//   之后没充满 → 保持常亮；充满了 → 熄灭
//   拔掉 → 熄灭
// 不插电时读不到充满标志，这里只在插电状态下用 charge_full_，避免误灭灯。
void App::ServiceChargeLed() {
    const uint32_t now_ms = static_cast<uint32_t>(esp_timer_get_time() / 1000);
    const bool plugged = env_.power_present || env_.charging;
    if (plugged && !led_plugged_) {
        led_flash_at_ms_ = now_ms;  // 插入瞬间：开始计时那 3 秒提示
        ESP_LOGI(kTag, "充电指示灯：插上，亮 %u ms 提示", static_cast<unsigned>(kChargeLedFlashMs));
    }
    led_plugged_ = plugged;

    const bool flashing = !Elapsed(now_ms, led_flash_at_ms_, kChargeLedFlashMs);
    const bool want = plugged && (!charge_full_ || flashing);
    if (want != led_on_) {
        board_.SetPowerLed(want);
        led_on_ = want;
        ESP_LOGI(kTag, "充电指示灯：%s", want ? "亮" : (plugged ? "灭（已充满）" : "灭（拔线）"));
    }
}

/**
 * USB 串口保活：为什么插着 Mac 还是认不出串口。
 *
 * ESP32-S3 一进轻睡眠就会把 USB Serial/JTAG 的 PHY 关掉（sleep_modes.c 里的
 * usj_pad_backup_and_disable），主机那边看到的是「设备一直在掉线」，
 * 枚举永远走不完。IDF 不会因为拿 USB 当调试口就替我们挡住睡眠，得自己拿锁。
 *
 * 插着电时没有省电压力，只要检测到 USB 在位就不睡；另外停在「关于设备」
 * 也算一次手动请求（充电检测万一失灵还有条后路）。电池供电时手动请求最多
 * 保 10 分钟，免得看完忘了退出去，一晚上把电耗光。
 */
void App::ServiceUsbAwake() {
    if (usb_pm_lock_ == nullptr) return;
    const uint32_t now_ms = static_cast<uint32_t>(esp_timer_get_time() / 1000);
    const bool usb_power = env_.power_present || env_.charging;
    // 设置里只有「关于设备」这一层明细，进到这一层就等于用户在等串口
    const bool about_open = st_.app == 1 && st_.layer == AppState::Layer::kDetail &&
                            strcmp(st_.detail_title, "关于设备") == 0;

    if (about_open && !usb_power) {
        if (about_awake_ms_ == 0) about_awake_ms_ = now_ms == 0 ? 1 : now_ms;
    } else {
        about_awake_ms_ = 0;
    }
    const bool about_awake = about_open && !usb_power &&
                             !Elapsed(now_ms, about_awake_ms_, 10u * 60u * 1000u);

    const bool want = usb_power || about_awake;
    if (want == usb_awake_) return;
    if (want) {
        if (esp_pm_lock_acquire(usb_pm_lock_) != ESP_OK) return;
        ESP_LOGI(kTag, "USB 串口：保持唤醒（%s）", usb_power ? "插着电" : "关于设备页");
    } else {
        esp_pm_lock_release(usb_pm_lock_);
        ESP_LOGI(kTag, "USB 串口：恢复随系统睡眠");
    }
    usb_awake_ = want;
    if (about_open) {
        // 「关于设备」最后一行的状态跟着变，重画一次（只在状态翻转时）
        snprintf(st_.detail_value[5], sizeof(st_.detail_value[5]), "%s",
                 want ? "保持唤醒" : "随系统睡眠");
        Render();
    }
}

/** 把 canvas_ 与屏上那一帧比对，只刷变了的那块；变得太多就整屏全刷 */
#if defined(ZX_DEBUG_DUMP_UI)
/** 把状态栏那 24 行按像素打成字符：'#' 黑、'.' 白。用来核对真实排版 */
void DumpStrip(ZectrixCanvas& c, int y0, int y1) {
    for (int y = y0; y < y1; ++y) {
        char line[ZectrixCanvas::kWidth + 1];
        const uint8_t* row = c.data() + static_cast<size_t>(y) * ZectrixCanvas::kStride;
        for (int x = 0; x < ZectrixCanvas::kWidth; ++x) {
            line[x] = (row[x >> 3] & (0x80 >> (x & 7))) ? '#' : '.';
        }
        line[ZectrixCanvas::kWidth] = 0;
        ESP_LOGI(kTag, "ROW%02d|%s", y, line);
    }
}
#endif

void App::Render(bool force_full) {
    Tick();
    UiDraw(&canvas_, st_, env_);

    // 切页必须把状态栏也带上：三枚页点在 1bpp 里都是黑的（浅灰 10 也按黑画），
    // 只有灰阶缓冲里才有差别，所以「只比 1bpp」会认为那几行没变，
    // 页点就停在上一页 —— 这就是「点点有时候不变化」的原因。
    const bool tab_changed = st_.tab != last_tab_;
    last_tab_ = st_.tab;

    constexpr int kWidth = ZectrixCanvas::kWidth;
    constexpr int kHeight = ZectrixCanvas::kHeight;
    const int total_pixels = kWidth * kHeight;

    // 逐行比对，记下每行的左右边界，同时数「真实变了多少个像素」。
    // 注意不能用包围盒面积代替——状态栏跳一分钟 + 右下角弹个菜单，
    // 包围盒会从屏幕顶上一直框到底下，看着像整屏变了，其实只有两小块。
    static int row_left[kHeight];
    static int row_right[kHeight];
    static uint8_t row_dirty[kHeight];
    uint64_t changed = 0;
    bool any = false;

    for (int y = 0; y < kHeight; ++y) {
        row_dirty[y] = 0;
        const uint8_t* a = canvas_.data() + static_cast<size_t>(y) * ZectrixCanvas::kStride;
        const uint8_t* b = shown_.data() + static_cast<size_t>(y) * ZectrixCanvas::kStride;
        if (memcmp(a, b, ZectrixCanvas::kStride) == 0) continue;

        int left = -1;
        int right = -1;
        for (int x = 0; x < kWidth; ++x) {
            const uint8_t mask = static_cast<uint8_t>(0x80 >> (x & 7));
            if ((a[x >> 3] & mask) == (b[x >> 3] & mask)) continue;
            changed++;
            if (left < 0) left = x;
            right = x;
        }
        if (left < 0) continue;
        row_left[y] = left;
        row_right[y] = right;
        row_dirty[y] = 1;
        any = true;
    }

    const bool explicit_full_mode = !st_.partial_refresh;
    if (explicit_full_mode) force_full = true;  // 设置里选了「整屏全刷」
    if (!any) {
        if (force_full) {
            FullRefresh("强制全刷", explicit_full_mode);
            return;
        }
        // 只差页点（1bpp 完全相同、灰阶不同）：单独补刷状态栏那一条
        if (tab_changed && gray_poster_ && canvas_.gray() != nullptr) {
            ShowGrayBand(0, 0, kWidth - 1, 25);
        }
        return;  // 没有任何变化，别碰屏幕
    }
    const uint32_t now_ms = static_cast<uint32_t>(esp_timer_get_time() / 1000);
    const bool gray_page = GrayBoard() && canvas_.gray() != nullptr;
    const bool deep_due =
        Elapsed(now_ms, last_deep_ms_, kFullRefreshMs) ||
        gray_since_deep_ >= kMaxGrayRefreshStreak ||
        dirty_since_deep_ + changed > static_cast<uint64_t>(total_pixels) * kMaxDirtyScreens;
    const bool budget_due =
        partial_count_ >= kMaxPartialStreak ||
        Elapsed(now_ms, last_full_ms_, kFullRefreshMs) ||
        dirty_since_full_ + changed > static_cast<uint64_t>(total_pixels) * kMaxDirtyScreens;
    if (force_full) {
        FullRefresh("强制全刷", explicit_full_mode || deep_due);
        return;
    }
    if (deep_due || budget_due) {
        FullRefresh(deep_due ? "深度清屏" : "残影预算", true);
        return;
    }
    if (changed > static_cast<uint64_t>(total_pixels) * 35 / 100) {
        FullRefresh("整屏变化", false);
        return;
    }

#if defined(ZX_DEBUG_FRAME_DUMP)
    if (have_data_ && !gray_poster_) {
        static const char* kHex = "0123456789abcdef";
        char line[8 + 64 * 2 + 1];
        const uint8_t* f = canvas_.data();
        int index = 0;
        for (size_t off = 0; off < canvas_.size(); off += 64, ++index) {
            snprintf(line, sizeof(line), "R%04d:", index);
            for (int i = 0; i < 64; ++i) {
                const uint8_t b = f[off + i];
                line[6 + i * 2] = kHex[b >> 4];
                line[7 + i * 2] = kHex[b & 0x0F];
            }
            line[6 + 128] = 0;
            ESP_LOGI(kTag, "%s", line);
        }
    }
#endif

    // 看板页一律走灰阶：整屏变化就整屏刷一遍（1.4 秒，跟黑白全刷差不多），
    // 小变化只刷变化的那条横带。4 级波形是绝对的，同一屏反复叠刷不会累积
    // 残影，所以不需要「先黑白刷一次、静置 10 秒再补灰」那一来一回。
    // 纯黑白的小变化可以直接走 1bpp 局刷，不用灰阶重刷整条横带
    bool bw_partial_ok = false;
    if (gray_page) {
        int top = -1;
        int bottom = -1;
        for (int y = 0; y < kHeight; ++y) {
            if (!row_dirty[y]) continue;
            if (top < 0) top = y;
            bottom = y;
        }
        if (tab_changed && top > 0) top = 0;  // 页点在状态栏里，切页时一并刷
        if (gray_poster_ && top >= 0) {
            // 判据必须按「驱动真正会碰到的窗口」算，不能只看变了的像素：
            // 局刷窗口左右按 8 像素对齐，卡片左边界 x=190 会扩到 x=184，
            // 多出来的那 6 像素如果是灰柱子，黑白波形里「黑→黑」并不是不动，
            // 而是一个「保持黑」的驱动脉冲，会把灰柱子推成纯黑。
            int left = kWidth - 1;
            int right = 0;
            for (int y = top; y <= bottom; ++y) {
                if (row_dirty[y] == 0) continue;
                left = std::min(left, row_left[y]);
                right = std::max(right, row_right[y]);
            }
            const int win_left = std::max(0, left & ~7);
            const int win_right = std::min(kWidth - 1, ((right + 8) & ~7) - 1);
            // 驱动的局刷窗口覆盖整个包围框，不只脏行：中间没变的行如果有灰，
            // 1bpp 局刷同样会把它们推成纯黑，所以整个窗口都要检查。
            bool has_gray = false;
            const uint8_t* g = canvas_.gray();
            for (int y = top; y <= bottom && !has_gray; ++y) {
                for (int x = win_left; x <= win_right; ++x) {
                    const uint8_t pair = g[static_cast<size_t>(y) * (kWidth / 2) + x / 2];
                    const uint8_t level = (x & 1) ? pair & 0x0F : pair >> 4;
                    if (level > 2 && level < 13) {
                        has_gray = true;
                        break;
                    }
                }
            }
            // 窗口已经过半屏就别再走灰阶带刷：两种刷法耗时几乎一样（1.36s vs 1.33s），
            // 但灰阶带刷只会把「这一大块」推到黑再拉回来，观感像局部抽风；
            // 干脆整屏全刷，顺带清残影。
            const uint64_t band_area =
                static_cast<uint64_t>(win_right - win_left + 1) *
                static_cast<uint64_t>(bottom - top + 1);
            if (band_area * 100 > static_cast<uint64_t>(total_pixels) * kMaxPartialBoxPercent) {
                FullRefresh("灰阶窗口过大", false);
                return;
            }
            if (!has_gray) {
                bw_partial_ok = true;
            } else {
                ShowGrayBand(left, top, right, bottom);
                return;
            }
        } else {
            FullRefresh("看板", false);
            return;
        }
    }

    if (gray_poster_ && !bw_partial_ok) {
        // 从灰阶页切到黑白页：4bpp 之后驱动的黑白基准已作废，先整屏补一次
        gray_poster_ = false;
        FullRefresh("退出灰阶", false);
        return;
    }

    // 局刷窗口的取舍：这块屏一次局刷的时间跟窗口大小几乎无关
    // （实测：9x1 和 383x233 都是 410ms 面板时间 + 复位/上电/断电约 340ms），
    // 所以「分几块刷几次」反而更慢——3 块就是 2.2 秒，还不如整屏全刷 1.33 秒。
    // 因此这里只取一个包围框：
    //   包围框占屏 < 78% → 一次局刷（约 750ms）
    //   否则 → 直接全刷（1.33 秒，顺手清残影）
    int bx0 = kWidth;
    int bx1 = -1;
    int by0 = kHeight;
    int by1 = -1;
    for (int y = 0; y < kHeight; ++y) {
        if (row_dirty[y] == 0) continue;
        by0 = std::min(by0, y);
        by1 = y;
        bx0 = std::min(bx0, row_left[y]);
        bx1 = std::max(bx1, row_right[y]);
    }
    if (bx1 < bx0 || by1 < by0) return;
    const uint64_t box_area =
        static_cast<uint64_t>(bx1 - bx0 + 1) * static_cast<uint64_t>(by1 - by0 + 1);
    if (box_area * 100 > static_cast<uint64_t>(total_pixels) * kMaxBwPartialBoxPercent) {
        FullRefresh("整屏变化", false);
        return;
    }

    static uint8_t patch[kWidth * kHeight / 8];
    const int w = bx1 - bx0 + 1;
    const int h = by1 - by0 + 1;
    const int row_bytes = (w + 7) / 8;
    memset(patch, 0xFF, static_cast<size_t>(row_bytes) * h);
    for (int y = 0; y < h; ++y) {
        const uint8_t* src =
            canvas_.data() + static_cast<size_t>(by0 + y) * ZectrixCanvas::kStride;
        for (int x = 0; x < w; ++x) {
            const int sx = bx0 + x;
            if ((src[sx >> 3] & (0x80 >> (sx & 7))) == 0) {
                patch[y * row_bytes + (x >> 3)] &= static_cast<uint8_t>(~(0x80 >> (x & 7)));
            }
        }
    }

    const zectrix_epd_rect_t rect = {bx0, by0, w, h};
    const int64_t t_band = esp_timer_get_time();
    zectrix_epd_power_on(epd_);
    const esp_err_t err = zectrix_epd_refresh_partial_1bpp(
        epd_, &rect, patch, static_cast<size_t>(row_bytes) * h);
    zectrix_epd_power_off(epd_);
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "局刷失败 %s，改用全刷", esp_err_to_name(err));
        FullRefresh("局刷失败", true);
        return;
    }
    ESP_LOGI(kTag, "局刷 %d,%d %dx%d（%dms · 覆盖 %d%%）", bx0, by0, w, h,
             static_cast<int>((esp_timer_get_time() - t_band) / 1000),
             static_cast<int>(box_area * 100 / total_pixels));

    shown_ = canvas_;
    // 只有状态栏那一小条在变（走时钟）不算残影预算：否则它会把
    // 「连续局刷 8 次」的额度一路吃满，逼出一次 7.5 秒的灰阶全刷，
    // 一天多刷几十次。状态栏的残影交给定期全刷兜底。
    const bool status_clock_only = by1 <= 25 && box_area <= 2000;
    if (!status_clock_only) {
        partial_count_++;
        // 残影是按「被刷过的面积」累积的，不是按「变了多少像素」：
        // 一次把 74% 的屏幕都过一遍电场，就吃掉了 0.74 屏的残影预算。
        dirty_since_full_ += box_area;
        dirty_since_deep_ += box_area;
    }
    last_activity_ms_ = static_cast<uint32_t>(esp_timer_get_time() / 1000);
}

/** 全刷：清残影的唯一手段；顺带把局刷计数和累计脏像素一起归零 */
/** 看板页 = 灰阶；其它页面保持黑白（4bpp 一次 7.5 秒，不能到处用） */
// 看板页走灰阶：4 级一遍 1.4 秒，和黑白全刷（1.33 秒）几乎一样，
// 所以切页也是直接一次刷成灰阶，不再「先黑白、静置再补灰」闪两次。
// 代价：这一页的按键（菜单高亮）也要 1.4 秒，不再是 49ms 局刷。
constexpr bool kBoardGray = true;

bool App::GrayBoard() const {
    if (!kBoardGray) return false;
    if (st_.view == AppState::View::kOff) return true;
    if (!have_data_ || st_.view != AppState::View::kApp || st_.app != 0) {
        return false;
    }
    // 首页和「今日 / 构成」都要灰阶；分时/分机/关于设备仍是纯黑白列表
    if (st_.layer == AppState::Layer::kDetail) {
        return st_.detail_style == 1 || st_.detail_style == 2 || st_.detail_style == 3;
    }
    // 三个一级页都走灰阶
    return st_.layer == AppState::Layer::kPage;
}

/** 现在这一屏适合做灰阶海报吗：看板页、没菜单、没提示条、有数据 */
bool App::GrayPosterWanted() const {
#if ZX_ENABLE_GRAY
    return st_.view == AppState::View::kApp && st_.app == 0 &&
           st_.layer == AppState::Layer::kPage && st_.tab == 0 && !st_.drawer &&
           st_.tip == nullptr && have_data_;
#else
    return false;  // 灰阶关闭：所有变化都走局刷
#endif
}

/**
 * 灰阶全刷前的白底重置：SSD2683 的 4 级灰阶外部波形虽然能落到目标灰度，
 * 但直接叠在旧画面上时清不干净（数据手册也建议 4bpp 前先做一次白色 1bpp 全刷）。
 */
esp_err_t App::CleanWhiteBase() {
    static uint8_t white[ZECTRIX_EPD_1BPP_FRAME_BYTES];
    memset(white, 0xFF, sizeof(white));
    const int64_t t0 = esp_timer_get_time();
    const esp_err_t err = zectrix_epd_refresh_full_1bpp(epd_, white, sizeof(white));
    ESP_LOGI(kTag, "白底 1bpp 全刷耗时 %lldms err=%d", (esp_timer_get_time() - t0) / 1000,
             static_cast<int>(err));
    return err;
}

/** 静置美化：把当前画面用 16 级灰阶重刷一遍（7.5 秒，只在没人动的时候做） */
#if ZX_ENABLE_GRAY
void App::ShowGrayPoster() {
    Tick();
    UiDraw(&canvas_, st_, env_);
    zectrix_epd_power_on(epd_);
    ESP_LOGI(kTag, "全刷（静置美化 · 灰阶）");
#if defined(ZX_DEBUG_GRAY_DUMP)
    {
        static const char* kHex = "0123456789abcdef";
        char line[8 + 64 * 2 + 1];
        const uint8_t* g = canvas_.gray();
        int index = 0;
        for (size_t off = 0; off < ZECTRIX_EPD_4BPP_FRAME_BYTES; off += 64, ++index) {
            snprintf(line, sizeof(line), "V%04d:", index);
            for (int i = 0; i < 64; ++i) {
                const uint8_t b = g[off + i];
                line[6 + i * 2] = kHex[b >> 4];
                line[7 + i * 2] = kHex[b & 0x0F];
            }
            line[6 + 128] = 0;
            ESP_LOGI(kTag, "%s", line);
        }
    }
#endif
    CleanWhiteBase();
    const int64_t t_gray = esp_timer_get_time();
    const esp_err_t gray_err = RefreshGray4(epd_, canvas_.gray(), 0, -1, 0, 0);
    ESP_LOGI(kTag, "灰阶4 整屏耗时 %lldms err=%d", (esp_timer_get_time() - t_gray) / 1000,
             static_cast<int>(gray_err));
    if (gray_err == ESP_OK) {
        zectrix_epd_adopt_1bpp_base(epd_, canvas_.data(), canvas_.size());
        gray_poster_ = true;
    } else {
        zectrix_epd_refresh_full_1bpp(epd_, canvas_.data(), canvas_.size());
        gray_poster_ = false;
    }
    zectrix_epd_power_off(epd_);
    shown_ = canvas_;
    const uint32_t now_ms = static_cast<uint32_t>(esp_timer_get_time() / 1000);
    last_full_ms_ = now_ms;
    last_deep_ms_ = now_ms;
    partial_count_ = 0;
    gray_since_deep_ = 0;
    dirty_since_full_ = 0;
    dirty_since_deep_ = 0;
    last_activity_ms_ = now_ms;
}
/**
 * 只把真正变了几行的那条横带用 4 级灰阶重画一遍。
 *
 * 4 级波形是绝对的：每个 code 都把自己那一像素驱到固定灰度，不看上一次
 * 是什么，所以窗口之外完全不用管，也不会累积残影。
 */
void App::ShowGrayBand(int x0, int y0, int x1, int y1) {
    if (y0 < 0) {
        ShowGrayPoster();
        return;
    }
    // 四周各放 2px：字形底边和圆角常压在边界上
    const int left = std::max(0, x0 - 2);
    const int right = std::min(ZectrixCanvas::kWidth - 1, x1 + 2);
    const int top = std::max(0, y0 - 2);
    const int bottom = std::min(ZectrixCanvas::kHeight - 1, y1 + 2);
    zectrix_epd_power_on(epd_);
    const int64_t t_gray = esp_timer_get_time();
    const esp_err_t err = RefreshGray4(epd_, canvas_.gray(), left, top, right, bottom);
    ESP_LOGI(kTag, "灰阶4 局部 x%d-%d y%d-%d 耗时 %lldms err=%d", left, right, top, bottom,
             (esp_timer_get_time() - t_gray) / 1000, static_cast<int>(err));
    if (err != ESP_OK) {
        zectrix_epd_power_off(epd_);
        ESP_LOGW(kTag, "灰阶4 局部失败，改用深度全刷");
        FullRefresh("灰阶带刷失败", true);
        return;
    }
    zectrix_epd_adopt_1bpp_base(epd_, canvas_.data(), canvas_.size());
    zectrix_epd_power_off(epd_);
    shown_ = canvas_;
    gray_poster_ = true;
    // 局部灰刷不清零预算：它一样会消耗面板残影额度，攒够再做深度清屏
    const uint64_t band_area =
        static_cast<uint64_t>(right - left + 1) * static_cast<uint64_t>(bottom - top + 1);
    ++partial_count_;
    ++gray_since_deep_;
    dirty_since_full_ += band_area;
    dirty_since_deep_ += band_area;
    last_activity_ms_ = static_cast<uint32_t>(esp_timer_get_time() / 1000);
}

#else
void App::ShowGrayPoster() {}  // 灰阶关闭：空实现，调用点保持不变
#endif

#if defined(ZX_DEBUG_FONT_RULER)
/** 调试：把候选字体样张按行贴上屏（每页一次全刷，22 秒后翻页，最后回看板） */
void App::ShowFontRuler() {
    // 第 1 页：中文候选（A~D），第 2 页：数字候选（E~G）
    const char* titles[2] = {"字体标尺 1/2 中文", "字体标尺 2/2 数字"};
    const int starts[2] = {0, 4};
    const int counts[2] = {4, 3};
    const int steps[2] = {68, 86};  // 48px 样张更高，行距要放开
    bool quit = false;
    // 两页循环显示，按任意键退出回看板
    for (int page = 0; !quit; page = (page + 1) % 2) {
        canvas_.Clear(true);
        ZxText(&canvas_, ZxFont::k16, 8, 4, titles[page]);
        ZxDashedLine(&canvas_, 12, 388, 26, 2, 3, 0);
        for (int i = 0; i < counts[page]; ++i) {
            const ZxRulerSample& s = kRulerSamples[starts[page] + i];
            const int y = 34 + i * steps[page];
            ZxText(&canvas_, ZxFont::k16, 8, y, s.tag);
            for (int row = 0; row < s.h; ++row) {
                for (int col = 0; col < s.w; ++col) {
                    const uint8_t b = s.bits[row * ((s.w + 7) / 8) + (col >> 3)];
                    if ((b & (0x80 >> (col & 7))) != 0) canvas_.Pixel(8 + col, y + 18 + row, true);
                }
            }
        }
#if defined(ZX_DEBUG_FRAME_DUMP)
        {
            static const char* kHex = "0123456789abcdef";
            char line[8 + 64 * 2 + 1];
            const uint8_t* f = canvas_.data();
            for (size_t off = 0; off < canvas_.size(); off += 64) {
                const int index = static_cast<int>(off / 64);
                snprintf(line, sizeof(line), "S%04d:", index);
                for (int i = 0; i < 64; ++i) {
                    const uint8_t b = f[off + i];
                    line[6 + i * 2] = kHex[b >> 4];
                    line[7 + i * 2] = kHex[b & 0x0F];
                }
                line[6 + 128] = 0;
                ESP_LOGI(kTag, "%s", line);
            }
        }
#endif
        zectrix_epd_power_on(epd_);
        ESP_LOGI(kTag, "[自测] %s", titles[page]);
        zectrix_epd_refresh_full_1bpp(epd_, canvas_.data(), canvas_.size());
        zectrix_epd_power_off(epd_);
        // 停 22 秒等你看，中途按任意键就退出回看板
        ZectrixButtonEvent ev;
        if (board_.WaitButton(&ev, pdMS_TO_TICKS(22000))) quit = true;
    }
    Render(true);
    last_activity_ms_ = static_cast<uint32_t>(esp_timer_get_time() / 1000);
}
#endif

void App::FullRefresh(const char* reason, bool clean_base) {
    const int64_t t_full = esp_timer_get_time();
    bool ok = false;
    bool gray_done = false;
    zectrix_epd_power_on(epd_);
    if (GrayBoard() && canvas_.gray() != nullptr) {
        ESP_LOGI(kTag, "全刷（%s · 灰阶%s）", reason, clean_base ? " · 先白底" : "");
#if defined(ZX_DEBUG_GRAY_DUMP)
        {
            static const char* kHex = "0123456789abcdef";
            char line[8 + 64 * 2 + 1];
            const uint8_t* g = canvas_.gray();
            int index = 0;
            for (size_t off = 0; off < ZECTRIX_EPD_4BPP_FRAME_BYTES; off += 64, ++index) {
                snprintf(line, sizeof(line), "G%04d:", index);
                for (int i = 0; i < 64; ++i) {
                    const uint8_t b = g[off + i];
                    line[6 + i * 2] = kHex[b >> 4];
                    line[7 + i * 2] = kHex[b & 0x0F];
                }
                line[6 + 128] = 0;
                ESP_LOGI(kTag, "%s", line);
            }
        }
#endif
        // 深度清屏：先做一次白色 1bpp 全刷，把上一帧的残留电场清掉，
        // 再上 4 级灰阶波形；普通切页不做白底，节省 1.3 秒。
        if (clean_base) CleanWhiteBase();
        const int64_t t_gray = esp_timer_get_time();
        esp_err_t gray_err = RefreshGray4(epd_, canvas_.gray(), 0, -1, 0, 0);
        if (gray_err != ESP_OK) {
            ESP_LOGW(kTag, "灰阶4 失败 %s，重试一次", esp_err_to_name(gray_err));
            if (clean_base) CleanWhiteBase();
            gray_err = RefreshGray4(epd_, canvas_.gray(), 0, -1, 0, 0);
        }
        ESP_LOGI(kTag, "灰阶4 耗时 %lldms err=%d", (esp_timer_get_time() - t_gray) / 1000,
                 static_cast<int>(gray_err));
        if (gray_err == ESP_OK) {
            zectrix_epd_adopt_1bpp_base(epd_, canvas_.data(), canvas_.size());
            gray_poster_ = true;
            gray_done = true;
            ok = true;
        } else {
            // 灰阶失败别把白底留在屏上：用当前 1bpp 画面兜底
            ESP_LOGW(kTag, "灰阶4 两次失败，回退 1bpp 全刷");
            esp_err_t b_err = zectrix_epd_refresh_full_1bpp(epd_, canvas_.data(), canvas_.size());
            if (b_err == ESP_OK) {
                gray_poster_ = false;
                ok = true;
            }
        }
    } else {
        ESP_LOGI(kTag, "全刷（%s）", reason);
#if defined(ZX_DEBUG_FRAME_DUMP)
        {
            static const char* kHex = "0123456789abcdef";
            char line[8 + 64 * 2 + 1];
            const uint8_t* f = canvas_.data();
            int index = 0;
            for (size_t off = 0; off < canvas_.size(); off += 64, ++index) {
                snprintf(line, sizeof(line), "B%04d:", index);
                for (int i = 0; i < 64; ++i) {
                    const uint8_t b = f[off + i];
                    line[6 + i * 2] = kHex[b >> 4];
                    line[7 + i * 2] = kHex[b & 0x0F];
                }
                line[6 + 128] = 0;
                ESP_LOGI(kTag, "%s", line);
            }
        }
#endif
        esp_err_t err = zectrix_epd_refresh_full_1bpp(epd_, canvas_.data(), canvas_.size());
        if (err != ESP_OK) {
            ESP_LOGW(kTag, "1bpp 全刷失败 %s，重试一次", esp_err_to_name(err));
            err = zectrix_epd_refresh_full_1bpp(epd_, canvas_.data(), canvas_.size());
        }
        if (err == ESP_OK) {
            gray_poster_ = false;
            ok = true;
        } else {
            ESP_LOGE(kTag, "1bpp 全刷失败 %s", esp_err_to_name(err));
        }
    }
    zectrix_epd_power_off(epd_);
    const uint32_t now_ms = static_cast<uint32_t>(esp_timer_get_time() / 1000);
    ESP_LOGI(kTag, "本次全刷耗时 %dms ok=%d", static_cast<int>((esp_timer_get_time() - t_full) / 1000),
             ok ? 1 : 0);
    if (ok) {
        shown_ = canvas_;
        last_full_ms_ = now_ms;
        partial_count_ = 0;
        dirty_since_full_ = 0;
        if (gray_done) {
            if (clean_base) {
                last_deep_ms_ = now_ms;
                gray_since_deep_ = 0;
                dirty_since_deep_ = 0;
            } else {
                ++gray_since_deep_;
                dirty_since_deep_ += static_cast<uint64_t>(ZectrixCanvas::kWidth) *
                                     static_cast<uint64_t>(ZectrixCanvas::kHeight);
            }
        } else {
            last_deep_ms_ = now_ms;
            gray_since_deep_ = 0;
            dirty_since_deep_ = 0;
        }
    }
    last_activity_ms_ = now_ms;
}

void App::ShowTip(const char* text, int hold_ms) {
    st_.tip = text;
    Render();
    vTaskDelay(pdMS_TO_TICKS(hold_ms));
    st_.tip = nullptr;
    Render();
}

void App::OpenDetail(int sub) {
    if (!have_data_) return;
    const ZxSnapshot& d = snap_;
    st_.detail_style = 0;   // 只有设计稿里的三页用新式版式，其余仍是列表

    // 第 2、3 页的下一层不是列表，各有自己的版式
    if (st_.tab == 1) {
        st_.detail_style = 2;
        st_.detail_count = 0;
        st_.layer = AppState::Layer::kDetail;
        return;
    }
    if (st_.tab == 2) {
        st_.detail_style = 3;
        st_.detail_count = 0;
        st_.layer = AppState::Layer::kDetail;
        return;
    }

    if (sub == 0) {
        // 设计稿 V1-1：这一层改成「今日 / 构成」，不再是五行列表
        snprintf(st_.detail_title, sizeof(st_.detail_title), "今日 / 构成");
        st_.detail_style = 1;
        st_.detail_count = 0;
        st_.layer = AppState::Layer::kDetail;
        return;
    }

    if (sub == 1) {
        // 只列有量的时段，按量排前 6 —— 比按时间排有用
        int idx[24];
        int n = 0;
        for (int h = 0; h < 24; ++h) {
            if (d.hourly[h] > 0) idx[n++] = h;
        }
        for (int i = 0; i < n; ++i) {
            for (int j = i + 1; j < n; ++j) {
                if (d.hourly[idx[j]] > d.hourly[idx[i]]) {
                    const int t = idx[i];
                    idx[i] = idx[j];
                    idx[j] = t;
                }
            }
        }
        snprintf(st_.detail_title, sizeof(st_.detail_title), "分时用量");
        st_.detail_count = n < 6 ? n : 6;
        for (int i = 0; i < st_.detail_count; ++i) {
            snprintf(st_.detail_label[i], sizeof(st_.detail_label[i]), "%02d 时", idx[i]);
            const double v = d.hourly[idx[i]];
            if (v >= 1e8) snprintf(st_.detail_value[i], sizeof(st_.detail_value[i]), "%.2f亿", v / 1e8);
            else if (v >= 1e4) snprintf(st_.detail_value[i], sizeof(st_.detail_value[i]), "%.0f万", v / 1e4);
            else snprintf(st_.detail_value[i], sizeof(st_.detail_value[i]), "%.0f", v);
        }
        st_.layer = AppState::Layer::kDetail;
        return;
    }

    if (sub == 2) {
        int order[ZX_MAX_NODES];
        for (int i = 0; i < d.node_count; ++i) order[i] = i;
        for (int i = 0; i < d.node_count; ++i) {
            for (int j = i + 1; j < d.node_count; ++j) {
                if (d.nodes[order[j]].today > d.nodes[order[i]].today) {
                    const int t = order[i];
                    order[i] = order[j];
                    order[j] = t;
                }
            }
        }
        snprintf(st_.detail_title, sizeof(st_.detail_title), "分机用量");
        st_.detail_count = d.node_count;
        for (int i = 0; i < d.node_count; ++i) {
            const ZxNode& node = d.nodes[order[i]];
            snprintf(st_.detail_label[i], sizeof(st_.detail_label[i]), "%s", node.label);
            char num[16];
            if (node.today >= 1e8) snprintf(num, sizeof(num), "%.2f亿", node.today / 1e8);
            else if (node.today >= 1e4) snprintf(num, sizeof(num), "%.0f万", node.today / 1e4);
            else snprintf(num, sizeof(num), "%.0f", node.today);
            snprintf(st_.detail_value[i], sizeof(st_.detail_value[i]), "%s \xc2\xb7 %d%%", num,
                     static_cast<int>(std::lround(node.share * 100)));
        }
        st_.layer = AppState::Layer::kDetail;
        return;
    }

    // 模型分布：列表页没有单独的明细，留在原页
}

void App::ActivateMenuItem() {
    st_.app = st_.cursor == 0 ? 0 : 1;
    st_.drawer = false;
    st_.layer = AppState::Layer::kPage;
    st_.set_cursor = 0;
    if (st_.app == 0) st_.tab = 0;  // 进「Token 看板」落到第一页，不留着上次的页签
    Render(true);  // 换应用等于整页换掉，这一次值得全刷
}

void App::ActivateSetting() {
    switch (st_.set_cursor) {
        case 0:
            // 刷新频率：5 → 10 → 15 → 30 → 60 分钟循环
            st_.sync_min = st_.sync_min == 5    ? 10
                           : st_.sync_min == 10 ? 15
                           : st_.sync_min == 15 ? 30
                           : st_.sync_min == 30 ? 60
                                                : 5;
            SaveSettings();
            Render();
            return;
        case 1:
            // 月度预算：规则暂未确定，先留界面入口
            ShowTip("月度预算待讨论", 900);
            return;
        case 2:
            OpenWifiManager();
            return;
        case 3:
            st_.partial_refresh = !st_.partial_refresh;
            SaveSettings();
            Render();
            return;
        case 4:
            st_.dark_skin = !st_.dark_skin;
            SaveSettings();
            Render(true);  // 整屏反色，必须全刷
            return;
        case 5:
            OpenAbout();
            return;
        case 6:
            OpenPower();
            return;
        default:
            break;
    }
}

void App::OpenPower() {
    st_.detail_style = 0;
    st_.detail_count = 0;
    snprintf(st_.detail_title, sizeof(st_.detail_title), "电源");
    st_.power_cursor = 0;
    st_.layer = AppState::Layer::kDetail;
    Render(true);
}

void App::RestartDevice() {
    ESP_LOGI(kTag, "用户触发重启");
    st_.tip = "正在重启";
    Render();
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_restart();
}

void App::PowerOff() {
    ESP_LOGI(kTag, "用户触发关机");
    // 先停射频和指示灯，再刷关机画面；电池供电时 CutBatteryPower 会直接断电，
    // 屏幕靠墨水屏本身保持这帧固定画面。
    net_.SuspendRadio();
    board_.SetPowerLed(false);
    st_.view = AppState::View::kOff;
    st_.drawer = false;
    st_.layer = AppState::Layer::kPage;
    st_.app = 0;
    Render(true);
    board_.CutBatteryPower();
    // 插着 USB 时硬件仍会供电：停在关机画面，等长按圆钮重新开机
    for (;;) {
        ZectrixButtonEvent ev;
        if (board_.WaitButton(&ev, pdMS_TO_TICKS(1000))) {
            if (ev.button == ZectrixButton::kOk &&
                ev.action == ZectrixButtonAction::kLongPress) {
                ESP_LOGI(kTag, "关机状态下长按圆钮开机");
                esp_restart();
            }
        }
    }
}

void App::OpenBattery() {
    const uint32_t now_epoch = static_cast<uint32_t>(time(nullptr));
    ZxPowerView pv;
    pv.mv = static_cast<uint16_t>(env_.battery_mv);
    pv.percent = env_.battery_known ? env_.battery : -1;
    pv.charging = env_.charging;
    pv.full = env_.charge_full;
    pv.plugged = env_.charging || env_.power_present;
    const ZxBatterySummary sum = ZxBatteryLogSummary(now_epoch, pv);

    snprintf(st_.detail_title, sizeof(st_.detail_title), "电池");
    const char* labels[6] = {"当前", "上次拔电", "之后", "平均", "24h 区间", "低功耗"};
    for (int i = 0; i < 6; ++i) {
        snprintf(st_.detail_label[i], sizeof(st_.detail_label[i]), "%s", labels[i]);
    }

    // ① 当前：充电时电压被充电器顶在 4.2V，算不出真实百分比；
    //    能给的只有「阶段 + 已充多久」和充满信号，别编一个假数字。
    if (env_.charge_full) {
        snprintf(st_.detail_value[0], sizeof(st_.detail_value[0]), "已充满 · %d.%02dV",
                 env_.battery_mv / 1000, (env_.battery_mv % 1000) / 10);
    } else if (env_.charging) {
        const char* phase = env_.charge_cv ? "快满" : (env_.charge_precharge ? "涓流" : "充电中");
        // 时长优先用存在 NVS 里的「插上线」墙钟时刻（重启也不会丢），
        // 没记到再用本次运行里观察到的插线时刻。
        uint32_t charged_ms = 0;
        if (charge_start_epoch_ != 0 && now_epoch >= charge_start_epoch_ &&
            now_epoch - charge_start_epoch_ < 2u * 86400u) {
            charged_ms = (now_epoch - charge_start_epoch_) * 1000u;
        } else if (charge_start_ms_ != 0) {
            charged_ms = static_cast<uint32_t>(esp_timer_get_time() / 1000) - charge_start_ms_;
        }
        if (charged_ms > 0) {
            const uint32_t mins = charged_ms / 60000u;
            snprintf(st_.detail_value[0], sizeof(st_.detail_value[0]), "%s %u:%02u", phase,
                     static_cast<unsigned>(mins / 60u), static_cast<unsigned>(mins % 60u));
        } else {
            snprintf(st_.detail_value[0], sizeof(st_.detail_value[0]), "%s", phase);
        }
    } else if (env_.power_present) {
        snprintf(st_.detail_value[0], sizeof(st_.detail_value[0]), "已接电源");
    } else if (env_.battery_known) {
        snprintf(st_.detail_value[0], sizeof(st_.detail_value[0]), "%d%% · %d.%02dV",
                 env_.battery, env_.battery_mv / 1000, (env_.battery_mv % 1000) / 10);
    } else {
        snprintf(st_.detail_value[0], sizeof(st_.detail_value[0]), "读取中");
    }

    // ② 上次拔电：时间和当时的电量
    if (sum.has_unplug) {
        const time_t t = static_cast<time_t>(sum.unplug_epoch);
        tm tm_unplug = {};
        localtime_r(&t, &tm_unplug);
        snprintf(st_.detail_value[1], sizeof(st_.detail_value[1]), "%d/%d %02d:%02d · %d%%",
                 tm_unplug.tm_mon + 1, tm_unplug.tm_mday, tm_unplug.tm_hour,
                 tm_unplug.tm_min, sum.unplug_percent);
    } else {
        snprintf(st_.detail_value[1], sizeof(st_.detail_value[1]), "%s",
                 sum.time_valid ? "这次还没拔过" : "时间未同步");
    }

    // ③ 拔电后过了多久、掉了多少
    if (sum.has_unplug && sum.hours_since_unplug > 0) {
        const int total_min = static_cast<int>(sum.hours_since_unplug * 60.0);
        const int hours = total_min / 60;
        const int mins = total_min % 60;
        const int drop = sum.drop_since_unplug;
        // 先写进大缓冲再拷：直接 snprintf 到 28 字节字段，编译器会报
        // 「最坏情况可能截断」；这些数实际不会超过 2~3 位。
        char line[64];
        snprintf(line, sizeof(line), "%d 小时 %d 分 · 掉 %d%%", hours, mins, drop);
        const size_t cap = sizeof(st_.detail_value[2]);
        const size_t n = strnlen(line, cap - 1);
        memcpy(st_.detail_value[2], line, n);
        st_.detail_value[2][n] = 0;
        if (sum.percent_per_hour > 0) {
            const int tenths = static_cast<int>(sum.percent_per_hour * 10.0 + 0.5);
            snprintf(st_.detail_value[3], sizeof(st_.detail_value[3]), "%d.%d%% / 小时",
                     tenths / 10, tenths % 10);
        } else {
            snprintf(st_.detail_value[3], sizeof(st_.detail_value[3]), "0%% / 小时");
        }
    } else {
        snprintf(st_.detail_value[2], sizeof(st_.detail_value[2]), "攒够 15 分钟再看");
        snprintf(st_.detail_value[3], sizeof(st_.detail_value[3]), "-");
    }

    // ④ 最近 24 小时的区间
    if (sum.has_log) {
        snprintf(st_.detail_value[4], sizeof(st_.detail_value[4]), "%d%% ~ %d%%",
                 sum.min_percent, sum.max_percent);
    } else {
        snprintf(st_.detail_value[4], sizeof(st_.detail_value[4]), "-");
    }

    // ⑤ 低功耗：真实睡眠时间占比（插着电时也有参考价值）
    if (env_.sleep_percent >= 0) {
        char line[64];
        snprintf(line, sizeof(line), "已睡 %d%% · 醒 %d%%", env_.sleep_percent,
                 100 - env_.sleep_percent);
        const size_t cap = sizeof(st_.detail_value[5]);
        const size_t n = strnlen(line, cap - 1);
        memcpy(st_.detail_value[5], line, n);
        st_.detail_value[5][n] = 0;
    } else {
        snprintf(st_.detail_value[5], sizeof(st_.detail_value[5]), "拔电后才统计");
    }

    st_.detail_count = 6;
    st_.layer = AppState::Layer::kDetail;
    Render();
}

void App::OpenWifiManager() {
    RefreshWifiList();
    st_.wifi_cursor = 0;
    st_.wifi_menu_sel = -1;
    st_.layer = AppState::Layer::kWifiList;
    Render();
}

void App::RefreshWifiList() {
    st_.wifi_count = 0;
    for (int i = 0; i < ZX_WIFI_MAX_PROFILES; ++i) {
        if (!ZxWifiStoreGet(i, st_.wifi_ssid[i], sizeof(st_.wifi_ssid[i]), nullptr, 0)) break;
        ++st_.wifi_count;
    }
    if (st_.wifi_cursor >= st_.wifi_count + 1) st_.wifi_cursor = st_.wifi_count;
}

void App::ConnectWifiFromList(int index) {
    if (index < 0 || index >= st_.wifi_count) return;
    char target[33] = {};
    snprintf(target, sizeof(target), "%s", st_.wifi_ssid[index]);

    // 先回到看板层：连上之后 ConnectWithUi 画的就是看板，而不是还停在列表上
    st_.layer = AppState::Layer::kPage;
    ConnectWithUi(false, target);

    if (st_.view == AppState::View::kApp) {
        LoadData();
        net_.SuspendRadio();  // 切网这一趟同步完也立刻关射频，别一直挂着
        Render(true);
        ShowTip("已连接", 900);
    } else {
        // 连不上：退回列表让用户换一个，别把人留在错误页
        net_.SuspendRadio();
        st_.view = AppState::View::kApp;
        st_.layer = AppState::Layer::kWifiList;
        RefreshWifiList();
        Render(true);
        ShowTip("连接失败", 900);
    }
}

void App::DeleteWifiFromList(int index) {
    if (index < 0 || index >= st_.wifi_count) return;
    const char* target = st_.wifi_ssid[index];
    ZxWifiStoreRemove(target);
    RefreshWifiList();
    Render(true);
    ShowTip("已删除", 900);
}

void App::OpenAbout() {
    snprintf(st_.detail_title, sizeof(st_.detail_title), "关于设备");
    const char* labels[6] = {"固件", "屏幕", "电量", "Wi-Fi", "内存", "USB"};
    for (int i = 0; i < 6; ++i) {
        snprintf(st_.detail_label[i], sizeof(st_.detail_label[i]), "%s", labels[i]);
    }
    snprintf(st_.detail_value[0], sizeof(st_.detail_value[0]), "%s",
             env_.version != nullptr && env_.version[0] != 0 ? env_.version : "自编译");
    snprintf(st_.detail_value[1], sizeof(st_.detail_value[1]), "400 x 300 1bpp");
    if (env_.charge_full) {
        snprintf(st_.detail_value[2], sizeof(st_.detail_value[2]), "已充满");
    } else if (env_.charging) {
        snprintf(st_.detail_value[2], sizeof(st_.detail_value[2]), "充电中");
    } else if (env_.power_present) {
        snprintf(st_.detail_value[2], sizeof(st_.detail_value[2]), "已接电源");
    } else if (!env_.battery_known) {
        snprintf(st_.detail_value[2], sizeof(st_.detail_value[2]), "读取中");
    } else {
        snprintf(st_.detail_value[2], sizeof(st_.detail_value[2]), "%d%% · %d.%02dV",
                 env_.battery, env_.battery_mv / 1000, (env_.battery_mv % 1000) / 10);
    }
    snprintf(st_.detail_value[3], sizeof(st_.detail_value[3]), "%s",
             !env_.wifi ? "未连接" : (env_.net_ok ? "已连接" : "无网络"));
    // 内存数字放在「关于设备」里：以后怀疑内存不够，不用接串口就知道还剩多少
    snprintf(st_.detail_value[4], sizeof(st_.detail_value[4]), "%uK 低 %uK",
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024));
    // 这一行同时是「串口为什么认不出来」的现场证据：进来就保活，
    // 真的没插电时最多保 10 分钟，到点自动改回「随系统睡眠」。
    snprintf(st_.detail_value[5], sizeof(st_.detail_value[5]), "%s", "保持唤醒");
    st_.detail_count = 6;
    st_.layer = AppState::Layer::kDetail;  // 设置里的下一层，确认就返回设置
    Render();
}

void App::HandleKey(const ZectrixButtonEvent& event) {
    last_activity_ms_ = static_cast<uint32_t>(esp_timer_get_time() / 1000);
    user_action_ = true;
    struct UserActionGuard {
        bool* flag;
        ~UserActionGuard() { *flag = false; }
    } guard{&user_action_};
    const bool up = event.button == ZectrixButton::kUp && event.action == ZectrixButtonAction::kClick;
    const bool down = event.button == ZectrixButton::kDown && event.action == ZectrixButtonAction::kClick;
    const bool ok = event.button == ZectrixButton::kOk && event.action == ZectrixButtonAction::kClick;
    const bool long_press = event.action == ZectrixButtonAction::kLongPress;

    if (st_.view == AppState::View::kOff) return;
    if (st_.view == AppState::View::kProv) {
        // 配网页面期间侧键不响应（热点一重启手机就掉线），
        // 但必须留一条退路：长按圆钮 = 放弃配网、回看板，不能把人锁死在这一页。
        if (long_press && event.button == ZectrixButton::kOk) {
            net_.StopPortal();
            st_.view = AppState::View::kApp;
            st_.prov_failed = false;
            Render(true);
            ShowTip("已退出配网", 900);
        }
        return;
    }
    if (st_.view == AppState::View::kFailed) {
        if (long_press) StartProvisioning();
        return;
    }
    if (st_.view != AppState::View::kApp) return;

    // 设置 → Wi-Fi 管理：上下选，圆钮打开这条的操作菜单，长按侧键退回设置
    if (st_.layer == AppState::Layer::kWifiList) {
        const int rows = st_.wifi_count + 1;

        // 菜单开着时，按键先给菜单用，不改列表光标
        if (st_.wifi_menu_sel >= 0) {
            if (up || down) {
                st_.wifi_menu_sel = 1 - st_.wifi_menu_sel;
                Render();
            } else if (ok) {
                const int sel = st_.wifi_menu_sel;
                const int row = st_.wifi_cursor;
                st_.wifi_menu_sel = -1;
                if (sel == 0) {
                    ConnectWifiFromList(row);
                } else {
                    DeleteWifiFromList(row);
                }
            } else if (long_press) {
                st_.wifi_menu_sel = -1;
                Render();
            }
            return;
        }

        if (up) {
            st_.wifi_cursor = (st_.wifi_cursor + rows - 1) % rows;
            Render();
        } else if (down) {
            st_.wifi_cursor = (st_.wifi_cursor + 1) % rows;
            Render();
        } else if (ok) {
            if (st_.wifi_cursor == st_.wifi_count) {
                StartProvisioning();  // 最后一行：开热点，加一组新的
            } else {
                st_.wifi_menu_sel = 0;  // 打开「连接 / 删除」菜单
                Render();
            }
        } else if (long_press) {
            st_.layer = AppState::Layer::kPage;
            st_.app = 1;
            Render(true);
        }
        return;
    }

    // ⓪ 系统菜单：长按圆钮打开 / 再长按圆钮关闭
    if (st_.drawer) {
        if (up || down) {
            st_.cursor = (st_.cursor + 1) % 2;
            Render();
        } else if (ok) {
            ActivateMenuItem();
        } else if (long_press && event.button == ZectrixButton::kOk) {
            st_.drawer = false;
            Render();
        }
        return;  // 菜单开着就吃掉所有按键，不往下落到页面逻辑
    }
    // ① 设置页：上下选、确认改；二级页长按回设置，设置首页长按回看板
    if (st_.app == 1) {
        if (st_.layer == AppState::Layer::kDetail) {
            if (strcmp(st_.detail_title, "电源") == 0) {
                if (up || down) {
                    st_.power_cursor = 1 - st_.power_cursor;
                    Render();
                    return;
                }
                if (ok) {
                    if (st_.power_cursor == 0) RestartDevice();
                    else PowerOff();
                    return;
                }
                if (long_press && event.button == ZectrixButton::kOk) {
                    st_.layer = AppState::Layer::kPage;
                    st_.app = 1;
                    Render(true);
                }
                return;
            }
            if ((long_press && event.button == ZectrixButton::kOk) || ok) {
                st_.layer = AppState::Layer::kPage;
                st_.app = 1;
                Render(true);
            }
            return;
        }
        if (long_press && event.button == ZectrixButton::kOk) {
            st_.app = 0;
            st_.layer = AppState::Layer::kPage;
            Render(true);
            return;
        }
        if (up) st_.set_cursor = (st_.set_cursor + 6) % 7;
        else if (down) st_.set_cursor = (st_.set_cursor + 1) % 7;
        else if (ok) { ActivateSetting(); return; }
        Render();
        return;
    }

    // ② 长按圆钮打开菜单（主页面/明细页）
    if (long_press && event.button == ZectrixButton::kOk) {
        st_.drawer = true;
        st_.cursor = 0;
        Render();
        return;
    }

    // ② 下一层（明细）：圆钮切下一张主页面，上键返回当前主页面；长按下键刷新
    if (st_.layer == AppState::Layer::kDetail) {
        if (long_press && event.button == ZectrixButton::kDown) {
            RefreshData();
            return;
        }
        if (ok) {
            st_.tab = (st_.tab + 1) % kUiTabCount;
            st_.layer = AppState::Layer::kPage;
            st_.sub = 0;
            ESP_LOGI(kTag, "切页：%s", kUiTabs[st_.tab].title);
            Render(true);
            return;
        }
        if (up) {
            st_.layer = AppState::Layer::kPage;
            st_.sub = 0;
            ESP_LOGI(kTag, "返回页：%s", kUiTabs[st_.tab].title);
            Render(true);
            return;
        }
        return;
    }

    // ③ 页层：圆钮切三张主页面；下键下探当前页，上键不动；长按下键刷新
    if (long_press && event.button == ZectrixButton::kDown) {
        RefreshData();
        return;
    }
    if (ok) {
        st_.tab = (st_.tab + 1) % kUiTabCount;
        st_.sub = 0;
        ESP_LOGI(kTag, "切页：%s", kUiTabs[st_.tab].title);
        Render();
        return;
    }
    if (down) {
        if (kUiTabs[st_.tab].has_detail) {
            st_.sub = 0;
            OpenDetail(st_.sub);
            ESP_LOGI(kTag, "进明细：%s", st_.detail_title);
            Render(true);
        } else {
            ShowTip("这一页还没做", 700);
        }
        return;
    }
    if (up) return;
}

void App::StartProvisioning() {
    net_.GetSsid(ssid_, sizeof(ssid_));
    net_.StartPortal();
    net_.GetApSsid(ap_ssid_, sizeof(ap_ssid_));
    prov_started_ms_ = static_cast<uint32_t>(esp_timer_get_time() / 1000);
    st_.view = AppState::View::kProv;
    st_.prov_failed = false;
    st_.drawer = false;
    st_.layer = AppState::Layer::kPage;
    Render(true);
}

void App::OnConnectTick(int seconds) {
    const uint32_t now_ms = static_cast<uint32_t>(esp_timer_get_time() / 1000);
    int elapsed = connect_start_ms_ != 0
                      ? static_cast<int>((now_ms - connect_start_ms_) / 1000)
                      : seconds;
    if (elapsed < seconds) elapsed = seconds;
    const int limit = env_.connect_timeout > 0 ? env_.connect_timeout : 15;
    if (elapsed > limit) elapsed = limit;
    if (elapsed == env_.connect_seconds) return;
    env_.connect_seconds = elapsed;
    Render();
}

// 网络层是纯 C 风格回调：用 thunk 转回 App
namespace {
void ConnectTickThunk(void* ctx, int seconds) {
    static_cast<App*>(ctx)->OnConnectTick(seconds);
}
}  // namespace

void App::ConnectWithUi(bool offline_fallback, const char* ssid_hint) {
    if (ssid_hint != nullptr && ssid_hint[0] != 0) {
        snprintf(ssid_, sizeof(ssid_), "%s", ssid_hint);
    } else {
        net_.GetSsid(ssid_, sizeof(ssid_));
    }
    st_.view = AppState::View::kConnecting;
    env_.connect_seconds = 0;
    connect_start_ms_ = static_cast<uint32_t>(esp_timer_get_time() / 1000);
    Render(true);

    // 配网页刚填的那组就直接连它；开机/重连才按「扫一遍、挑信号最好的」来
    esp_err_t err = ESP_ERR_NOT_FOUND;
    if (ssid_hint != nullptr) err = net_.ConnectTo(ssid_hint, kConnectTimeoutMs);
    if (err == ESP_ERR_NOT_FOUND) err = net_.Connect(kConnectTimeoutMs);

    if (err == ESP_OK) {
        // 等 NTP 把时间拿到手，再写回 RTC；最多等 6 秒
        for (int i = 0; i < 30; ++i) {
            if (time(nullptr) > 1700000000) break;
            vTaskDelay(pdMS_TO_TICKS(200));
            OnConnectTick(0);  // 等 NTP 的这段时间进度条也继续走
        }
        const time_t now = time(nullptr);
        if (now > 1700000000 && board_.rtc() != nullptr) {
            tm local = {};
            localtime_r(&now, &local);
            board_.rtc()->SetTime(local);
            ESP_LOGI(kTag, "对时：%04d-%02d-%02d %02d:%02d", local.tm_year + 1900,
                     local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min);
        } else {
            ESP_LOGW(kTag, "没拿到网络时间，状态栏用 RTC 现有时间");
        }
        if (net_.PortalRunning()) net_.StopPortal();
        st_.view = AppState::View::kApp;
        Render(true);
    } else {
        // 连不上 Wi-Fi 也要能用：停在离线看板（有上次缓存就显示缓存）。
        // 联网只是「让数据变新」，不能成为开机的前提条件。
        st_.view = offline_fallback ? AppState::View::kApp : AppState::View::kFailed;
        Render(true);
        ESP_LOGW(kTag, "Wi-Fi 没连上，%s", offline_fallback ? "先按离线看板用" : "配网失败");
    }
}

void App::LoadSettings() {
    nvs_handle_t h = 0;
    if (nvs_open(kSettingsNamespace, NVS_READONLY, &h) != ESP_OK) return;
    uint8_t dark = 0;
    uint8_t sync = 0;
    uint8_t part = 0;
    if (nvs_get_u8(h, kSetDark, &dark) == ESP_OK) st_.dark_skin = dark != 0;
    if (nvs_get_u8(h, kSetSync, &sync) == ESP_OK &&
        (sync == 5 || sync == 10 || sync == 15 || sync == 30 || sync == 60)) {
        st_.sync_min = sync;
    }
    if (nvs_get_u8(h, kSetPartial, &part) == ESP_OK) st_.partial_refresh = part != 0;
    nvs_close(h);
}

void App::SaveSettings() {
    nvs_handle_t h = 0;
    if (nvs_open(kSettingsNamespace, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, kSetDark, st_.dark_skin ? 1 : 0);
    nvs_set_u8(h, kSetSync, static_cast<uint8_t>(st_.sync_min));
    nvs_set_u8(h, kSetPartial, st_.partial_refresh ? 1 : 0);
    nvs_commit(h);
    nvs_close(h);
}

bool App::LoadData() {
    if (!net_.IsConnected()) return false;
    if (net_.FetchSnapshot(&snap_, 15000)) {
        have_data_ = true;
        data_ok_ = true;
        env_.data = &snap_;
        env_.data_error = nullptr;
        last_sync_ms_ = static_cast<uint32_t>(esp_timer_get_time() / 1000);
        sync_backoff_ms_ = 0;  // 成功了就回到正常同步周期
        st_.view = AppState::View::kApp;
        SaveCache();  // 存一份到 NVS：下次断网开机也能先把旧数据摆出来
        ESP_LOGI(kTag, "看板数据：今日 %d 万 token，成本 %.2f，节点 %d 个，模型 %d 个",
                 static_cast<int>(snap_.today_total / 10000.0), snap_.today_cost, snap_.node_count,
                 snap_.model_count);
        // 数据到了必须立刻重画：之前只在等待帧画过一次，
        // 那一帧还没有数据，界面就一直停在「加载中」。
        Render();
        return true;
    }
    data_ok_ = false;
    env_.data_error = "网络不通";
    return false;
}

bool App::LoadCache() {
    nvs_handle_t h = 0;
    if (nvs_open(kCacheNamespace, NVS_READONLY, &h) != ESP_OK) return false;
    ZxSnapshot cached;
    size_t len = sizeof(cached);
    const esp_err_t err = nvs_get_blob(h, kCacheKey, &cached, &len);
    nvs_close(h);
    if (err != ESP_OK || len != sizeof(cached) || cached.at <= 0) return false;
    snap_ = cached;
    have_data_ = true;
    env_.data = &snap_;
    ESP_LOGI(kTag, "载入上次缓存的数据（离线也能看）");
    return true;
}

void App::SaveCache() {
    nvs_handle_t h = 0;
    if (nvs_open(kCacheNamespace, NVS_READWRITE, &h) != ESP_OK) return;
    const esp_err_t err = nvs_set_blob(h, kCacheKey, &snap_, sizeof(snap_));
    if (err == ESP_OK) nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) ESP_LOGW(kTag, "缓存数据写入失败: %s", esp_err_to_name(err));
}

void App::RefreshData() {
    ShowTip("刷新中", 80);
    // 平时射频是关着的，手动刷新要先唤醒，刷完再关回去
    const bool net_up = net_.ResumeRadio(8000);
    const bool ok = net_up && LoadData();
    net_.SuspendRadio();
    if (!ok) ShowTip("刷新失败", 800);
    Render();
}

#if defined(ZX_DEBUG_SELFTEST)
void App::SelfTest() {
    // 按键语义自测：重点验证「菜单是浮层，不进返回链路」。
    struct Step {
        ZectrixButton b;
        ZectrixButtonAction a;
        const char* name;
        int tab;
        AppState::Layer layer;
        bool drawer;
        int app;
    };
    const Step steps[] = {
        {ZectrixButton::kOk, ZectrixButtonAction::kClick, "确认 → 进今日明细", 0,
         AppState::Layer::kDetail, false, 0},
        {ZectrixButton::kUp, ZectrixButtonAction::kLongPress, "长按上 → 开菜单（页面不动）", 0,
         AppState::Layer::kDetail, true, 0},
        {ZectrixButton::kDown, ZectrixButtonAction::kClick, "下 → 菜单选到第 2 项", 0,
         AppState::Layer::kDetail, true, 0},
        {ZectrixButton::kOk, ZectrixButtonAction::kLongPress, "长按确认 → 取消菜单（仍停在明细层级）", 0,
         AppState::Layer::kDetail, false, 0},
        {ZectrixButton::kUp, ZectrixButtonAction::kLongPress, "长按上 → 再开菜单", 0,
         AppState::Layer::kDetail, true, 0},
        {ZectrixButton::kUp, ZectrixButtonAction::kLongPress, "长按上 → 取消菜单", 0,
         AppState::Layer::kDetail, false, 0},
        {ZectrixButton::kOk, ZectrixButtonAction::kClick, "确认 → 返回页", 0,
         AppState::Layer::kPage, false, 0},
        {ZectrixButton::kDown, ZectrixButtonAction::kClick, "下 → 第 2 页", 1,
         AppState::Layer::kPage, false, 0},
        {ZectrixButton::kDown, ZectrixButtonAction::kLongPress, "长按下 → 第 2 页上开菜单", 1,
         AppState::Layer::kPage, true, 0},
        {ZectrixButton::kDown, ZectrixButtonAction::kClick, "下 → 菜单选到第 2 项", 1,
         AppState::Layer::kPage, true, 0},
        {ZectrixButton::kUp, ZectrixButtonAction::kLongPress, "长按上 → 取消菜单（页/页签都不变）", 1,
         AppState::Layer::kPage, false, 0},
        {ZectrixButton::kUp, ZectrixButtonAction::kLongPress, "长按上 → 再开菜单", 1,
         AppState::Layer::kPage, true, 0},
        {ZectrixButton::kDown, ZectrixButtonAction::kClick, "下 → 菜单选到 Token 看板", 1,
         AppState::Layer::kPage, true, 0},
        {ZectrixButton::kOk, ZectrixButtonAction::kClick, "确认 → 切到看板并重绘", 1,
         AppState::Layer::kPage, false, 0},
    };
    int fail = 0;
    for (const Step& st : steps) {
        vTaskDelay(pdMS_TO_TICKS(1200));
        ZectrixButtonEvent ev;
        ev.button = st.b;
        ev.action = st.a;
        HandleKey(ev);
        const bool pass = st_.tab == st.tab && st_.layer == st.layer &&
                          st_.drawer == st.drawer && st_.app == st.app;
        if (!pass) fail++;
        ESP_LOGI(kTag, "[自测]%s %s → 页%d 层%d 抽屉%d 应用%d（期望 页%d 层%d 抽屉%d 应用%d）",
                 pass ? "OK  " : "FAIL", st.name, st_.tab, static_cast<int>(st_.layer),
                 st_.drawer, st_.app, st.tab, static_cast<int>(st.layer), st.drawer, st.app);
    }
    ESP_LOGI(kTag, "[自测] 结束，失败 %d 步", fail);

    // 验证「两个互不相干的脏区各刷各的」：等状态栏分钟跳变，同时在底部弹一条提示。
    if (have_data_) {
        st_.layer = AppState::Layer::kPage;
        st_.app = 0;
        st_.tab = 0;
        Render(true);
        Tick();
        const int minute = env_.now.tm_min;
        st_.tip = "刷新中";
        for (int i = 0; i < 140; ++i) {
            vTaskDelay(pdMS_TO_TICKS(500));
            Tick();
            if (env_.now.tm_min != minute) break;
        }
        ESP_LOGI(kTag, "[自测] 菜单/提示双脏区 → 应该看到两条局刷日志");
        Render();
        st_.tip = nullptr;
        Render();
    }
}
#endif

void App::Run() {
    // 设备只给中文用户用，时区固定北京时间。
    // 不设的话状态栏会跑 UTC，比实际慢 8 小时（自测时踩到过）。
    setenv("TZ", "CST-8", 1);
    tzset();

    InitHardware();
    LoadSettings();
    ZxBatteryLogInit();
    charge_start_epoch_ = ZxBatteryLoadChargeStart();
    {
        int last_sleep = -1;
        int last_min = 0;
        ZxBatteryLoadSleep(&last_sleep, &last_min);
        if (last_sleep >= 0) {
            ESP_LOGI(kTag, "上次电池供电：已睡 %d%%（统计 %d 分钟）", last_sleep, last_min);
        }
    }
    net_.SetConnectTick(&ConnectTickThunk, this);

    st_.view = AppState::View::kBoot;
    Render(true);
    vTaskDelay(pdMS_TO_TICKS(kBootSplashMs));

    // 本地调试构建才会真的做事：扫到目标 Wi-Fi 就把账号写进 NVS
    net_.DebugAutoProvision();

    if (net_.HasCredentials()) {
        LoadCache();   // 断网也能先把上次的数据摆出来
        ConnectWithUi();
        if (st_.view == AppState::View::kApp) {
            LoadData();
        }
        // 开机这一趟同步已经完事：射频立刻关掉，往后只在到点时唤醒
        net_.SuspendRadio();


#if defined(ZX_DEBUG_SELFTEST)
        SelfTest();
        led_on_ = false;  // 自检末尾会把灯关掉，这里同步一下，免得充电中灯不亮
#endif
    } else {
        StartProvisioning();
    }

    // 进主循环前先记住当前联网状态：开机那次连接（ConnectWithUi → LoadData）
    // 已经拉过数据了，不要让循环里再补一次，避免开机就发两个请求。
    net_was_connected_ = net_.IsConnected();




    while (true) {
        // 插着 USB 就别让 CPU 睡，否则 Mac 上枚举不出串口（见 ServiceUsbAwake）
        ServiceUsbAwake();
        if (st_.view == AppState::View::kProv) {
            char ssid[33] = {};
            char pass[65] = {};
            if (net_.TakePortalSubmission(ssid, sizeof(ssid), pass, sizeof(pass))) {
                // 先把「已保存」送到手机，再一边保持热点、一边去连家里 Wi-Fi。
                // 热点不能提前关：手机还在读响应，掐断就变成浏览器报错。
                vTaskDelay(pdMS_TO_TICKS(2000));
                // 直接连刚填的那组：此时别的已保存网络可能信号更强，
                // 但用户明确要连这个，不能自作主张换成别的
                ConnectWithUi(false, ssid);
                if (st_.view == AppState::View::kApp) {
                    net_.StopPortal();
                    LoadData();
                    // 配网完这一趟同步也就够了，射频关掉回到省电常态
                    net_.SuspendRadio();
                } else {
                    // 没连上：热点还开着，手机还在上面，直接退回配网页让用户重填，
                    // 并在屏上说明失败原因（密码错 / 没搜到 / 只支持 2.4G）
                    st_.view = AppState::View::kProv;
                    st_.prov_failed = true;
                    Render(true);
                }
            }

            // 热点开了 15 分钟还没人提交，就自己关掉：开放热点一直在广播，
            // 一夜下来也是实打实的耗电。关掉后停在「连接失败」页，
            // 长按确认键可以重新开热点。
            const uint32_t prov_now = static_cast<uint32_t>(esp_timer_get_time() / 1000);
            if (st_.view == AppState::View::kProv &&
                Elapsed(prov_now, prov_started_ms_, kPortalIdleTimeoutMs)) {
                ESP_LOGW(kTag, "配网热点 15 分钟无人提交，已关闭");
                net_.StopPortal();
                // 热点关掉就把射频也关掉：没人配网时它开着纯耗电
                net_.SuspendRadio();
                // 回离线看板：配网失败不该让设备停在死屏幕上
                st_.view = AppState::View::kApp;
                Render(true);
            }
        }

        ZectrixButtonEvent event;
        // 主循环的空转节拍：没事时每 500ms 醒一次看一眼（电量/时钟/同步/状态栏）。
        // 按键不靠它——事件是塞进队列的，队列一到主循环立刻被唤醒，跟这个超时无关。
        if (board_.WaitButton(&event, pdMS_TO_TICKS(500))) {
            HandleKey(event);
        }

#if defined(ZX_DEBUG_FONT_RULER)
        {
            static bool ruler_done = false;
            const uint32_t ruler_now = static_cast<uint32_t>(esp_timer_get_time() / 1000);
            if (!ruler_done && have_data_ && st_.view == AppState::View::kApp &&
                Elapsed(ruler_now, last_activity_ms_, 2000)) {
                ruler_done = true;
                ShowFontRuler();
            }
        }
#endif

        // 停手够久、又停在看板上：做一次灰阶海报（只在没人操作时发生）
        const uint32_t idle_now = static_cast<uint32_t>(esp_timer_get_time() / 1000);
        if (!gray_poster_ && GrayPosterWanted() &&
            Elapsed(idle_now, last_activity_ms_, kGrayIdleMs)) {
            ShowGrayPoster();
        }
#if defined(ZX_DEBUG_POSTER_TEST)
        {
            static bool fired = false;
            if (!fired && gray_poster_ && Elapsed(idle_now, last_activity_ms_, 3000)) {
                fired = true;
                ESP_LOGI(kTag, "[自测] 海报上按一下上键，应该看到「全刷（退出灰阶）」");
                ZectrixButtonEvent ev;
                ev.button = ZectrixButton::kUp;
                ev.action = ZectrixButtonAction::kClick;
                HandleKey(ev);
            }
        }
#endif

#if defined(ZX_DEBUG_SYNC_TEST)
        {
            // 模拟「定时同步拿到新数据」：改几个小时值和总量，看刷屏策略选了局刷还是全刷
            static uint32_t last_fake = 0;
            if (have_data_ && Elapsed(idle_now, last_fake, 8000)) {
                last_fake = idle_now;
                static int tick = 0;
                ++tick;
                snap_.today_total *= (1.0 + 0.004 * tick);
                snap_.today_cost *= (1.0 + 0.004 * tick);
                for (int i = 0; i < 24; ++i) {
                    if (snap_.hourly[i] > 0) {
                        snap_.hourly[i] *= (1.0 + 0.02 * ((i % 3) - 1));
                    }
                }
                ESP_LOGI(kTag, "[自测] 模拟同步新数据");
                Render();
            }
        }
#endif

        // 充电器插拔 / 电量变化：每 2 秒看一次，变了才重画。
// 只按「5 档电量桶」和「是否插电」判断，否则 ADC 抖动 1% 就会一直刷屏。
        const uint32_t power_now = static_cast<uint32_t>(esp_timer_get_time() / 1000);
        // 低功耗账：醒着的时间占多少。这个数一直高，说明有东西在拦住睡眠。
        {
            static uint32_t last_sleep_log_ms = 0;
            const int64_t uptime_us = esp_timer_get_time();
            const int64_t window_us = uptime_us - g_sleep_base_us;
            const bool on_battery = !(env_.charging || env_.power_present);
            // 插着 USB 时我们拿着 NO_LIGHT_SLEEP 锁（保串口），睡了才是新闻，
            // 这种时候不报数，免得把调试状态当成真实功耗。
            env_.sleep_percent = -1;
            if (on_battery && window_us > 60 * 1000000LL) {
                const double sleep_ratio =
                    100.0 * static_cast<double>(g_sleep_us) / static_cast<double>(window_us);
                env_.sleep_percent = static_cast<int>(sleep_ratio + 0.5);
                if (Elapsed(power_now, last_sleep_log_ms, 5u * 60u * 1000u)) {
                    last_sleep_log_ms = power_now;
                    const int64_t avg_ms = g_sleep_count > 0 ? g_sleep_us / g_sleep_count / 1000 : 0;
                    ESP_LOGI(kTag, "低功耗：已睡 %.1f%%，平均每次睡 %lld ms，醒 %.1f%%",
                             sleep_ratio, static_cast<long long>(avg_ms), 100.0 - sleep_ratio);
                    // 电池供电时串口是断的，把这个数存下来，插回 USB 才看得到
                    ZxBatterySaveSleep(env_.sleep_percent,
                                       static_cast<int>(window_us / 60000000LL));
                }
            }
        }
        if (Elapsed(power_now, last_power_ms_, 2000)) {
            last_power_ms_ = power_now;
            const bool was_plugged = env_.charging || env_.power_present;
            const bool was_full = env_.charge_full;
            const int was_bucket = BatteryBucket(env_.battery);
            const bool had_time = env_.time_valid;
            const int was_min = env_.now.tm_hour * 60 + env_.now.tm_min;
            Tick();
            if (was_plugged && !(env_.charging || env_.power_present)) {
                // 刚拔掉 USB：从这里重新统计睡眠占比（插着 USB 时系统根本不让睡）
                g_sleep_us = 0;
                g_sleep_count = 0;
                g_sleep_base_us = esp_timer_get_time();
            }
            if ((env_.charging || env_.power_present) != was_plugged ||
                env_.charge_full != was_full ||
                BatteryBucket(env_.battery) != was_bucket) {
                Render();
            } else if (!had_time && env_.time_valid) {
                // 网络时间比开机画面晚到：补一次重绘，别让状态栏一直挂着 --:--
                Render();
            } else if (env_.time_valid &&
                       was_min != env_.now.tm_hour * 60 + env_.now.tm_min &&
                       Elapsed(power_now, last_clock_ms_, kClockIdleMs)) {
                // 时钟限频：没人操作时最多 10 分钟跟一次；按键、同步、切页
                // 本来就会重画，那时钟自然是最新的。原来每分钟刷一次，
                // 一天 1440 次局刷，还会每 8 次逼出一次 7.5 秒的全刷。
                last_clock_ms_ = power_now;
                Render();
            }
            ServiceLowBattery();
        }

        // 充电灯：每轮都过一遍（约 500ms），这样插入提示的 3 秒能准点结束，
        // 不用等上面 2 秒一次的电源轮询。
        ServiceChargeLed();

        // 联网状态有变化：刚恢复就立刻补一次数据；刚断开就把状态栏改成「未连接」
        const bool connected = net_.IsConnected();
        if (st_.view == AppState::View::kApp) {
            if (connected && !net_was_connected_) {
                force_sync_ = true;
                sync_backoff_ms_ = 0;
            } else if (!connected && net_was_connected_) {
                Render();
            }
        }
        net_was_connected_ = connected;

        // 到点自动同步（同步周期在设置页里改）。
        // 平时 Wi-Fi 射频是关着的（省电），到点先唤醒、同步完再关掉。
        // 失败按 1/2/4/8/10 分钟退避，绝不能让主循环每 250ms 重发一次请求。
        if (st_.view == AppState::View::kApp) {
            const uint32_t now_ms = static_cast<uint32_t>(esp_timer_get_time() / 1000);
            const uint32_t period = static_cast<uint32_t>(st_.sync_min) * 60u * 1000u;
            const uint32_t interval = sync_backoff_ms_ == 0 ? period
                                                            : (sync_backoff_ms_ < period
                                                                   ? sync_backoff_ms_
                                                                   : period);
            if (force_sync_ || Elapsed(now_ms, last_sync_ms_, interval)) {
                force_sync_ = false;
                // 唤醒最长等 8 秒（正常重连 1~2 秒）；没唤醒成功就别白等 HTTP 超时
                const bool net_up = net_.ResumeRadio(8000);
                const bool ok = net_up && LoadData();
                // 同步完（不管成败）先把射频关掉；下次到点再唤醒
                net_.SuspendRadio();
                last_sync_ms_ = now_ms;
                if (ok) {
                    sync_backoff_ms_ = 0;
                } else {
                    sync_backoff_ms_ = sync_backoff_ms_ == 0
                                           ? kSyncRetryMinMs
                                           : sync_backoff_ms_ * 2;
                    if (sync_backoff_ms_ > kSyncRetryMaxMs) {
                        sync_backoff_ms_ = kSyncRetryMaxMs;
                    }
                    ESP_LOGW(kTag, "同步失败，%u 秒后再试",
                             static_cast<unsigned>(sync_backoff_ms_ / 1000));
                }
            }
        }
    }
}

}  // namespace

extern "C" void app_main(void) {
    static App app;
    app.Run();
}