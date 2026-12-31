#include "ui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "vendor/qrcodegen.h"
#include "zx_draw.h"
#include "zx_menu_masks.h"

namespace {

constexpr int W = ZectrixCanvas::kWidth;    // 400
constexpr int H = ZectrixCanvas::kHeight;   // 300
constexpr int M = 12;                       // 左右页边距
constexpr int RIGHT = W - M;                // 388

// 原厂图标码位（icomoon，U+E900–U+E91F），和汉字走同一条点阵管线
const char* kIconRefresh = "\xee\xa4\x94";   // U+E914
const char* kIconSettings = "\xee\xa4\x8d";  // U+E90D
const char* kIconWifi = "\xee\xa4\x8e";      // U+E90E
// 划掉的 Wi-Fi：已连上但拉不到数据、或者压根没连上时用这一枚
const char* kIconWifiOff = "\xee\xa4\x86";   // U+E906
// 注意顺序：原厂这五枚图标的实心比例不是按码位递增的。
// E901 满 / E904 约 65% / E903 约 45% / E902 约 20% / E905 空。
// 之前按码位顺序对应 100/75/50/25/0，结果 73% 画的是「快没电」那张。
const char* kBattery[5] = {
    "\xee\xa4\x81",  // 满 U+E901
    "\xee\xa4\x84",  // 约 65% U+E904
    "\xee\xa4\x83",  // 约 45% U+E903
    "\xee\xa4\x82",  // 约 20% U+E902
    "\xee\xa4\x85",  // 空 U+E905
};
// 带闪电的电池：充电时替代上面那五档
const char* kIconCharging = "\xee\xa4\x8c";  // U+E90C

const char* kWeek[7] = {"日", "一", "二", "三", "四", "五", "六"};

/** 底栏右侧箭头方向：返回时在文字左边，能进去时在文字右边 */
enum class FooterIcon { kNone, kBack, kEnter };

void FooterBar(ZectrixCanvas* c, const char* left, const char* right,
               FooterIcon icon = FooterIcon::kNone);
void FitText(ZxFont font, const char* src, int max_w, char* out, size_t len);
void BlitMaskInk(ZectrixCanvas* c, int x, int y, int w, int h, const uint8_t* bits,
                 bool white);
void DrawBatteryIcon(ZectrixCanvas* c, int x, int y, const UiEnv& env);
void DrawDottedRule(ZectrixCanvas* c, int y, uint8_t level = 0);


void FmtTokens(double n, char* out, size_t len) {
    if (n >= 1e8) snprintf(out, len, "%.2f亿", n / 1e8);
    else if (n >= 1e4) snprintf(out, len, "%.0f万", n / 1e4);
    else snprintf(out, len, "%.0f", n);
}
void FmtTokensSpaced(double n, char* out, size_t len) {
    if (n >= 1e8) snprintf(out, len, "%.2f 亿", n / 1e8);
    else if (n >= 1e4) snprintf(out, len, "%.0f 万", n / 1e4);
    else snprintf(out, len, "%.0f", n);
}

void ShortModelName(const char* label, char* out, size_t len) {
    if (strstr(label, "opus")) snprintf(out, len, "opus");
    else if (strstr(label, "deepseek")) snprintf(out, len, "ds");
    else if (strstr(label, "codex")) snprintf(out, len, "codex");
    else if (strstr(label, "gemini")) snprintf(out, len, "gemini");
    else if (strstr(label, "gpt")) snprintf(out, len, "gpt");
    else {
        int n = 0;
        while (label[n] != 0 && label[n] != '-' && n < static_cast<int>(len) - 1) {
            out[n] = label[n];
            ++n;
        }
        out[n] = 0;
        if (out[0] == 0) snprintf(out, len, "其他");
    }
}

void FmtMoney(double n, char* out, size_t len) { snprintf(out, len, "\xc2\xa5%.2f", n); }

/** 整元金额带千分位：¥1,912 —— 四位数开始不分组就难读了 */
void FmtMoneyGrouped(double n, char* out, size_t len) {
    const long v = static_cast<long>(std::lround(n));
    if (v >= 1000) snprintf(out, len, "\xc2\xa5%ld,%03ld", v / 1000, v % 1000);
    else snprintf(out, len, "\xc2\xa5%ld", v);
}

/** 带小数的千分位金额：¥2,955.0 / ¥98.5。金额位数要统一，不然一行 ¥1,971
 *  一行 ¥2956，看着像两套模板。 */
void FmtMoneyDec(double n, char* out, size_t len, int decimals) {
    char raw[32];
    snprintf(raw, sizeof(raw), "%.*f", decimals, n);
    char* dot = strchr(raw, '.');
    const int int_len = dot != nullptr ? static_cast<int>(dot - raw) : static_cast<int>(strlen(raw));
    char grouped[40];
    int g = 0;
    for (int i = 0; i < int_len; ++i) {
        if (i > 0 && (int_len - i) % 3 == 0) grouped[g++] = ',';
        grouped[g++] = raw[i];
    }
    grouped[g] = 0;
    snprintf(out, len, "\xc2\xa5%s%s", grouped, dot != nullptr ? dot : "");
}

void FmtHero(double n, char* number, size_t nlen, const char** unit) {
    if (n >= 1e8) {
        snprintf(number, nlen, "%.2f", n / 1e8);
        *unit = "亿 token";
    } else {
        snprintf(number, nlen, "%.1f", n / 1e4);
        *unit = "万 token";
    }
}

/** 拆成「数字 + 单位」：数字走大号数字字体（B612），单位走 12px 中文小字 */
void FmtSplit(double n, char* number, size_t nlen, const char** unit) {
    if (n >= 1e8) {
        snprintf(number, nlen, "%.2f", n / 1e8);
        *unit = "亿";
    } else if (n >= 1e4) {
        snprintf(number, nlen, "%.0f", n / 1e4);
        *unit = "万";
    } else {
        snprintf(number, nlen, "%.0f", n);
        *unit = "";
    }
}

int BatteryLevel(int percent) {
    // 五档图标的实际实心比例约为 100 / 65 / 45 / 20 / 0。
    // 档位按「图标画了多少」来分：满格只管 90% 以上，否则 85% 还顶着满格图标
    // 看着像没变（第二档本来就是 65% 实心，小图标下和满格差不多）。
    if (percent > 90) return 0;
    if (percent > 55) return 1;
    if (percent > 35) return 2;
    if (percent > 15) return 3;
    return 4;
}

void IconBars(ZectrixCanvas* c, int x, int y, ZxMode mode) {
    const bool ink = mode == ZxMode::kInk;
    const int bar[3][2] = {{1, 9}, {6, 3}, {11, 6}};
    for (const auto& b : bar) {
        const int h = 16 - b[1];
        c->FillRect(x + b[0], y + b[1], 3, h, ink);
        c->FillRect(x + b[0] + 1, y + b[1] + 1, 1, h - 2, !ink);
    }
}

void StatusBar(ZectrixCanvas* c, const UiEnv& env, int tab = 0, const char* mid = nullptr) {
    // 12px 点阵：日期 · 页指示 · 时钟 · 电池，靠一条很轻的分隔线划出信息区

    // 对齐规则：文字和图标共用一条视觉中线（y ≈ 12），左右边距都用 M，
    // 右侧一律按「右边贴齐 RIGHT」摆 —— 各档电池图标宽度差 1px，
    // 左对齐会让右边抖，看起来像没对齐。
    char date[32];
    if (env.time_valid) {
        snprintf(date, sizeof(date), "%d/%d 周%s", env.now.tm_mon + 1, env.now.tm_mday,
                 kWeek[env.now.tm_wday % 7]);
    } else {
        snprintf(date, sizeof(date), "--/-- 周-");
    }
    ZxText(c, ZxFont::k12, 14, 5, date);

    // 页指示：三枚 7×7 小方块，当前页实心。放在日期右边，不占正文行。
    // 明细层没有「第几页」的概念，改写成一行小字（V2-1 设计稿就是这样）。
    if (mid != nullptr && mid[0] != 0) {
        ZxText(c, ZxFont::k12, W / 2, 5, mid, ZxAlign::kCenter, ZxMode::kSub);
    } else if (tab >= 0) {
        int x = 14 + ZxTextWidth(ZxFont::k12, date) + 10;
        for (int i = 0; i < kUiTabCount; ++i) {
            if (i == tab) c->FillRect(x, 8, 7, 7, true);
            else c->FillRectLevel(x, 8, 7, 7, 10);   // 非当前页：浅灰实心块
            x += 12;
        }
    }

    // 右半边从右往左排：电池 → 时钟 → Wi-Fi
    // 间距按「墨迹」算，不按字模外框：图标右边常带 1~2px 空白，
    // 按外框对齐会让间距看起来忽大忽小。
    constexpr int kGap = 10;
    const bool plugged = env.charging || env.power_present;
    // 插电画充电插头；拔电后头十几秒还没算出可信电量时留空，
    // 别画一个「空电池」吓人（位置照样留着，时钟不会左右跳）。
    const bool battery_drawable = plugged || (env.battery_valid && env.battery_known);
    if (battery_drawable) {
        // 充满了就画满格电池：充电器和电池此时都到 4.2V，画「闪电」反而看不出已经充满
        const char* bat = env.charge_full ? kBattery[0]
                        : plugged         ? kIconCharging
                                          : kBattery[BatteryLevel(env.battery)];
        ZxGlyphIconRight(c, bat, RIGHT, 8);
    }
    int right_edge = RIGHT - 16 - kGap;

    char clock[8] = "--:--";
    if (env.time_valid) {
        snprintf(clock, sizeof(clock), "%02d:%02d", env.now.tm_hour, env.now.tm_min);
    }
    // 顺序：电量 → Wi-Fi → 时钟（时钟挨着 Wi-Fi 左边）
    // 网络不可用（没连上 / 连上了但拉不到数据）画划掉的 Wi-Fi。
    // 位置永远留着，否则时钟会随着「有没有网」左右跳。
    ZxGlyphIconRight(c, (env.wifi && env.net_ok) ? kIconWifi : kIconWifiOff, right_edge, 7);
    right_edge -= 16 + 8;
    ZxText(c, ZxFont::k12, right_edge, 5, clock, ZxAlign::kRight);

    c->FillRectLevel(0, 25, W, 1, 10);
}

/** 拉大字距的居中文本：做字标用（"Z E C T R I X"）。逐字画，间距自己控 */
void DrawTracked(ZectrixCanvas* c, ZxFont font, int center_x, int y, const char* text,
                 int tracking, ZxMode mode = ZxMode::kInk) {
    int width = 0;
    for (const char* p = text; *p != 0; ++p) {
        char one[2] = {*p, 0};
        width += ZxTextWidth(font, one) + tracking;
    }
    width -= tracking;
    int pen = center_x - width / 2;
    for (const char* p = text; *p != 0; ++p) {
        char one[2] = {*p, 0};
        ZxText(c, font, pen, y, one, ZxAlign::kLeft, mode);
        pen += ZxTextWidth(font, one) + tracking;
    }
}

/** 编译日期 → "2026.11"：比版本号更能说明「这一版是什么时候折腾出来的」 */
const char* BuildDateText() {
    static char text[16] = {};
    if (text[0] != 0) return text;
    const char* d = __DATE__;  // "Nov 21 2026"
    static const char* kMonth[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                     "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    int mon = 1;
    for (int i = 0; i < 12; ++i) {
        if (strncmp(d, kMonth[i], 3) == 0) {
            mon = i + 1;
            break;
        }
    }
    snprintf(text, sizeof(text), "%s.%02d", d + 7, mon);
    return text;
}

/**
 * 开机页：小墨水屏图标 + TOKEN BOARD + 落款与版本。
 * 电子墨水屏一次全刷就要 1.3 秒，所以这里不做动画也不做假进度条，
 * 只放「一眼能认出是什么设备」的东西，然后直接进看板。
 */
void BootScreen(ZectrixCanvas* c, const UiEnv& env) {
    c->Clear(true);

    // ① 设备图标：黑色圆角机身 + 白屏 + 三根柱子 + 下巴按钮
    ZxFillRoundRectLevel(c, 164, 56, 72, 54, 8, 0);
    ZxFillRoundRectLevel(c, 171, 63, 58, 34, 3, 15);
    ZxFillRoundRectLevel(c, 181, 80, 8, 12, 2, 5);
    ZxFillRoundRectLevel(c, 195, 70, 8, 22, 2, 0);
    ZxFillRoundRectLevel(c, 209, 75, 8, 17, 2, 0);
    ZxFillRoundRectLevel(c, 196, 102, 8, 3, 2, 15);

    // ② 标题：TOKEN BOARD
    DrawTracked(c, ZxFont::k16, W / 2, 135, "TOKEN BOARD", 5);

    // ③ 点线分隔
    for (int x = 110; x < 290; x += 4) {
        c->FillRectLevel(x, 174, 1, 1, 0);
    }

    // ④ 落款与底部设备署名
    char by[48] = {};
    snprintf(by, sizeof(by), "by zlaong \xc2\xb7 %s", BuildDateText());
    ZxText(c, ZxFont::k12, W / 2, 192, by, ZxAlign::kCenter, ZxMode::kInk);
    ZxText(c, ZxFont::k12, W / 2, 268, "Hardware \xc2\xb7 ZecTrix NOTE 4", ZxAlign::kCenter,
           ZxMode::kSub);
}
/** 画二维码，返回整块（含静区）的边长 */
int DrawQr(ZectrixCanvas* c, const char* text, int x, int y, int module, int quiet) {
    // 直接调 nayuki 的 qrcodegen：它能给出真实边长，方便居中
    // 两个缓冲区各约 3.9KB。以前放在栈上，而主任务栈只有 3584 字节——
    // 一进配网页就踩爆栈、把堆踩坏，表现成「随便哪个任务突然 panic 重启」。
    // 渲染只在主任务里发生，用 static 是安全的。
    static uint8_t qr[qrcodegen_BUFFER_LEN_MAX];
    static uint8_t tmp[qrcodegen_BUFFER_LEN_MAX];
    if (!qrcodegen_encodeText(text, tmp, qr, qrcodegen_Ecc_LOW, 1, 4, qrcodegen_Mask_AUTO, true)) {
        return 0;
    }

    const int n = qrcodegen_getSize(qr);
    const int box = n * module + quiet * 2 * module;
    const int ox = x > 0 ? x : (W - box) / 2;
    for (int row = 0; row < n; ++row) {
        for (int col = 0; col < n; ++col) {
            if (!qrcodegen_getModule(qr, col, row)) continue;
            c->FillRect(ox + (quiet + col) * module, y + (quiet + row) * module, module, module, true);
        }
    }
    return box;
}

void DrawNetworkHeader(ZectrixCanvas* c, const UiEnv& env, const char* title,
                       bool wifi_online) {
    ZxText(c, ZxFont::k12, 20, 10, title, ZxAlign::kLeft, ZxMode::kInk);
    BlitMaskInk(c, 328, 9, 22, 14,
                wifi_online ? zx_menu_masks::kMaskWifi : zx_menu_masks::kMaskWifiOff, false);
    DrawBatteryIcon(c, 356, 10, env);
    c->FillRectLevel(20, 30, 360, 2, 0);
}

void DrawNetworkBottomRow(ZectrixCanvas* c, const char* left_text, const char* right_text) {
    DrawDottedRule(c, 248);
    ZxText(c, ZxFont::k12, 20, 264, left_text, ZxAlign::kLeft, ZxMode::kSub);
    if (right_text != nullptr && right_text[0] != 0) {
        char fitted[64];
        FitText(ZxFont::k12, right_text, 260, fitted, sizeof(fitted));
        ZxText(c, ZxFont::k12, 380, 264, fitted, ZxAlign::kRight, ZxMode::kInk);
    }
}

const char* ProvErrorLabel(const char* hint) {
    if (hint != nullptr && strstr(hint, "密码") != nullptr) return "密码不对，请重试";
    if (hint != nullptr && strstr(hint, "没搜到") != nullptr) return "没搜到 Wi-Fi";
    if (hint != nullptr && strstr(hint, "拒绝") != nullptr) return "路由器连不上";
    if (hint != nullptr && strstr(hint, "信号") != nullptr) return "信号断了";
    return "配网失败，请重试";
}

const char* FailBadgeLabel(const char* hint) {
    if (hint != nullptr && strstr(hint, "密码") != nullptr) return "密码不对";
    if (hint != nullptr && strstr(hint, "没搜到") != nullptr) return "没搜到 Wi-Fi";
    if (hint != nullptr && strstr(hint, "拒绝") != nullptr) return "路由器不让连";
    if (hint != nullptr && strstr(hint, "信号") != nullptr) return "信号断了";
    return "连接失败";
}

void ProvScreen(ZectrixCanvas* c, const UiEnv& env, const AppState& st) {
    c->Clear(true);
    DrawNetworkHeader(c, env, "Wi-Fi 配网", false);

    char payload[96];
    snprintf(payload, sizeof(payload), "WIFI:T:nopass;S:%s;;", env.ap_ssid);
    DrawQr(c, payload, 0, 46, 4, 2);

    char hotspot[64];
    snprintf(hotspot, sizeof(hotspot), "热点 %s", env.ap_ssid);
    if (st.prov_failed) {
        const char* label = ProvErrorLabel(env.net_hint);
        const int badge_w = ZxTextWidth(ZxFont::k12, label) + 20;
        ZxFillRoundRectLevel(c, (400 - badge_w) / 2, 175, badge_w, 20, 4, 0);
        ZxText(c, ZxFont::k12, 200, 178, label, ZxAlign::kCenter, ZxMode::kPaper);
        ZxText(c, ZxFont::k16, 200, 204, hotspot, ZxAlign::kCenter, ZxMode::kInk);
    } else {
        ZxText(c, ZxFont::k16, 200, 182, hotspot, ZxAlign::kCenter, ZxMode::kInk);
        ZxText(c, ZxFont::k12, 200, 207, "扫码连接后自动打开配置页", ZxAlign::kCenter,
               ZxMode::kSub);
    }
    DrawNetworkBottomRow(c, "只支持 2.4G Wi-Fi", "长按圆钮退出");
}

/**
 * 连接中：进度条走的是「已经等了几秒」（网络层每秒回调），不是编出来的百分比。
 * 超过上限就自动放手，回到离线看板，不会停在这一页。
 */
void ConnectingScreen(ZectrixCanvas* c, const UiEnv& env, const char* ssid) {
    c->Clear(true);
    DrawNetworkHeader(c, env, "网络连接", true);

    ZxText(c, ZxFont::k12, 20, 95, "正在连接", ZxAlign::kLeft, ZxMode::kSub);
    char name[40] = {};
    FitText(ZxFont::k16, ssid, 360, name, sizeof(name));
    ZxText(c, ZxFont::k16, 20, 128, name, ZxAlign::kLeft, ZxMode::kInk);

    const int limit = env.connect_timeout > 0 ? env.connect_timeout : 15;
    const int seconds = env.connect_seconds > limit ? limit : env.connect_seconds;
    // 黑白页画不出浅灰：轨道用空心细边框，已等进度用实心黑条覆盖
    ZxStrokeRoundRect(c, 20, 160, 360, 7, 2, 1);
    if (seconds > 0) {
        const int filled = std::max(4, static_cast<int>(std::lround(seconds * 360.0 / limit)));
        ZxFillRoundRectLevel(c, 20, 160, std::min(360, filled), 7, 2, 0);
    }

    char waited[32];
    snprintf(waited, sizeof(waited), "已等 %d 秒", seconds);
    ZxText(c, ZxFont::k12, 20, 175, waited, ZxAlign::kLeft, ZxMode::kInk);
    char max_text[32];
    snprintf(max_text, sizeof(max_text), "最多 %d 秒", limit);
    ZxText(c, ZxFont::k12, 380, 175, max_text, ZxAlign::kRight, ZxMode::kSub);

    DrawNetworkBottomRow(c, "超时会自动显示离线看板", nullptr);
}

void FailedScreen(ZectrixCanvas* c, const UiEnv& env, const char* ssid) {
    c->Clear(true);
    DrawNetworkHeader(c, env, "连接失败", false);

    const char* hint = env.net_hint;
    const char* badge_label = FailBadgeLabel(hint);
    const int badge_w = ZxTextWidth(ZxFont::k12, badge_label) + 20;
    ZxFillRoundRectLevel(c, 20, 88, badge_w, 20, 4, 0);
    ZxText(c, ZxFont::k12, 20 + badge_w / 2, 92, badge_label, ZxAlign::kCenter,
           ZxMode::kPaper);

    char name[40] = {};
    FitText(ZxFont::k16, ssid, 360, name, sizeof(name));
    ZxText(c, ZxFont::k16, 20, 128, name, ZxAlign::kLeft, ZxMode::kInk);

    const bool auth = hint != nullptr && strstr(hint, "密码") != nullptr;
    const char* guide = auth ? "请重新输入密码后配网" : "请检查网络后重新配网";
    ZxText(c, ZxFont::k16, 20, 162, guide, ZxAlign::kLeft, ZxMode::kInk);

    DrawNetworkBottomRow(c, "也可拔插电源重试", "长按圆钮重新配网");
}
/** 关机后的固定画面：四角浅灰框线 + 电源图标 + 已关机 / 长按圆钮开机 */
void FillCircleLevel(ZectrixCanvas* c, int cx, int cy, double r, uint8_t level) {
    const int ir = static_cast<int>(std::ceil(r));
    for (int y = cy - ir; y <= cy + ir; ++y) {
        for (int x = cx - ir; x <= cx + ir; ++x) {
            const double dx = x - cx;
            const double dy = y - cy;
            if (dx * dx + dy * dy <= r * r) c->PixelLevel(x, y, level);
        }
    }
}

void ShutdownScreen(ZectrixCanvas* c) {
    c->Clear(true);

    // 最外层 1px 浅灰边框
    c->FillRectLevel(0, 0, W, 1, 10);
    c->FillRectLevel(0, H - 1, W, 1, 10);
    c->FillRectLevel(0, 0, 1, H, 10);
    c->FillRectLevel(W - 1, 0, 1, H, 10);

    // 四角浅灰取景框
    c->FillRectLevel(16, 16, 11, 1, 10);
    c->FillRectLevel(16, 16, 1, 11, 10);
    c->FillRectLevel(374, 16, 11, 1, 10);
    c->FillRectLevel(384, 16, 1, 11, 10);
    c->FillRectLevel(16, 274, 1, 11, 10);
    c->FillRectLevel(16, 284, 11, 1, 10);
    c->FillRectLevel(374, 284, 11, 1, 10);
    c->FillRectLevel(384, 274, 1, 11, 10);

    // 外圈浅灰虚线（半径 36，2px 实线 + 3px 空白）
    for (int y = 60; y <= 140; ++y) {
        for (int x = 160; x <= 240; ++x) {
            const double dx = x + 0.5 - 200.0;
            const double dy = y + 0.5 - 100.0;
            const double d = std::sqrt(dx * dx + dy * dy);
            if (std::fabs(d - 36.0) > 0.5) continue;
            double a = std::atan2(dy, dx);
            if (a < 0) a += 2.0 * M_PI;
            const double arc = a * 36.0;
            if (std::fmod(arc, 5.0) < 2.0) c->PixelLevel(x, y, 10);
        }
    }

    // 内圈白底黑边圆
    FillCircleLevel(c, 200, 100, 28.0, 15);
    for (int y = 70; y <= 130; ++y) {
        for (int x = 170; x <= 230; ++x) {
            const double dx = x - 200.0;
            const double dy = y - 100.0;
            const double d = std::sqrt(dx * dx + dy * dy);
            if (std::fabs(d - 28.0) <= 0.55) c->PixelLevel(x, y, 0);
        }
    }

    // 电源图标：开口圆弧（顶部留口）+ 中间竖线
    for (int y = 86; y <= 114; ++y) {
        for (int x = 186; x <= 214; ++x) {
            const double dx = x + 0.5 - 200.0;
            const double dy = y + 0.5 - 100.0;
            const double d = std::sqrt(dx * dx + dy * dy);
            if (d < 10.9 || d > 13.1) continue;
            double a = std::atan2(dy, dx) * 180.0 / M_PI;
            if (a < 0) a += 360.0;
            if (a > 225.0 && a < 315.0) continue;
            c->PixelLevel(x, y, 0);
        }
    }
    c->FillRectLevel(199, 84, 2, 16, 0);

    // 已关机（24px，字距 4）
    const char* title[3] = {"已", "关", "机"};
    int total_w = 0;
    for (int i = 0; i < 3; ++i) total_w += ZxTextWidth(ZxFont::k24, title[i]);
    total_w += 4 * 2;
    int pen = 200 - total_w / 2;
    for (int i = 0; i < 3; ++i) {
        ZxText(c, ZxFont::k24, pen, 146, title[i], ZxAlign::kLeft, ZxMode::kInk);
        pen += ZxTextWidth(ZxFont::k24, title[i]) + 4;
    }

    // 长按圆钮开机 提示胶囊
    ZxStrokeRoundRect(c, 142, 186, 116, 24, 12, 1);
    FillCircleLevel(c, 160, 198, 4.0, 0);
    ZxText(c, ZxFont::k12, 208, 192, "长按圆钮开机", ZxAlign::kCenter, ZxMode::kInk);

    // 点线 + 落款
    for (int x = 164; x < 236; x += 4) c->FillRectLevel(x, 244, 1, 1, 10);
    ZxText(c, ZxFont::k12, 200, 256, "by zlaong  \xc2\xb7  NOTE 4", ZxAlign::kCenter,
           ZxMode::kSub);
}

/**
 * 页标题：只写标题，不写任何操作提示。
 * 第几页由状态栏那三枚小方块表达，不在这里重复画一遍。
 */
void PageTitle(ZectrixCanvas* c, const AppState& st) {
    ZxText(c, ZxFont::k16, M, 34, kUiTabs[st.tab].title);
}

/** 反白圆角分区条：左边 16px 白字标题，右边 12px 白字补充信息 */
void SectionBar(ZectrixCanvas* c, int y, const char* title, const char* meta) {
    ZxFillRoundRect(c, M, y, W - M * 2, 22, 6, true);
    ZxText(c, ZxFont::k16, M + 8, y + 3, title, ZxAlign::kLeft, ZxMode::kPaper);
    if (meta != nullptr && meta[0] != 0) {
        ZxText(c, ZxFont::k12, RIGHT - 8, y + 5, meta, ZxAlign::kRight, ZxMode::kPaper);
    }
}

/** 还没做的页：只放一句占位，不写操作提示 */
void PlaceholderApp(ZectrixCanvas* c) {
    ZxText(c, ZxFont::k16, W / 2, 130, "这一页还没做", ZxAlign::kCenter);
}

/**
 * 柱状图只有三档灰，按「语义」分，不按高度分（对齐设计稿 V1）：
 *   峰值   → 纯黑（唯一的黑柱子，一眼能找到）
 *   有量   → 中灰
 *   没有量 → 浅灰的 4px 底座
 *
 * 高度本身已经在表达数值了，再按高度叠深浅是把同一件事说两遍；
 * 而且 9px 宽的柱子按高度切档，屏幕上只会显得脏。
 */
constexpr uint8_t kBarDark = 0;    // 纯黑
constexpr uint8_t kBarMid = 5;     // 中灰（设计稿 #5f6368）
constexpr uint8_t kBarLight = 10;  // 浅灰（设计稿 #d8d8d8）
constexpr int kBarStubH = 4;       // 零值底座高度

uint8_t BarShade(int hour, int peak_hour) {
    return hour == peak_hour ? kBarDark : kBarMid;
}

void DrawPageHeader(ZectrixCanvas* c, const UiEnv& env, int active);
void DrawSidePills(ZectrixCanvas* c, int level = 0);

/**
 * 今日首页（新 UI）：顶部三页点 + 日期，主数字与费用，24 小时柱状图，
 * 底部按模型族汇总今日费用。4 级灰阶版式。
 */
void BoardApp(ZectrixCanvas* c, const AppState& st, const UiEnv& env) {
    (void)st;
    constexpr int kLeft = 20;
    constexpr int kRight = 380;

    // 顶栏和右侧页位指示统一复用同一套规范
    DrawPageHeader(c, env, 0);
    DrawSidePills(c);

    const ZxSnapshot* d = env.data;
    if (d == nullptr) {
        ZxText(c, ZxFont::k16, W / 2, 120,
               env.data_error != nullptr ? "取不到数据" : "加载中");
        return;
    }

    // 主数字 + 今日费用
    char hero[16];
    const char* unit = nullptr;
    FmtHero(d->today_total, hero, sizeof(hero), &unit);
    const int hero_w = ZxDrawDigits(c, ZxFont::k48, kLeft, 78, hero);
    ZxText(c, ZxFont::k12, kLeft + hero_w + 5, 62, unit, ZxAlign::kLeft, ZxMode::kSub);

    char money[24];
    FmtMoney(d->today_cost, money, sizeof(money));
    const int cost_w = ZxDigitWidth(ZxFont::k32, money);
    ZxDrawDigits(c, ZxFont::k32, kRight - cost_w, 72, money);

    // 副标题：缓存 / 较昨日；右侧月累计
    const double side = d->today_cache + d->today_input + d->today_output;
    const int hit_pct = side > 0 ? static_cast<int>(std::lround(d->today_cache / side * 100)) : 0;
    char left_sub[64];
    if (d->today_prev > 0) {
        const int delta =
            static_cast<int>(std::lround((d->today_total - d->today_prev) / d->today_prev * 100));
        snprintf(left_sub, sizeof(left_sub), "缓存 %d%% \xc2\xb7 较昨 %+d%%", hit_pct, delta);
    } else {
        snprintf(left_sub, sizeof(left_sub), "缓存 %d%%", hit_pct);
    }
    ZxText(c, ZxFont::k12, kLeft, 85, left_sub, ZxAlign::kLeft, ZxMode::kSub);

    char month_money[24];
    FmtMoneyGrouped(d->month_cost, month_money, sizeof(month_money));
    char month_tokens[20];
    if (d->month_total >= 1e8) snprintf(month_tokens, sizeof(month_tokens), "%.1f亿", d->month_total / 1e8);
    else if (d->month_total >= 1e4) snprintf(month_tokens, sizeof(month_tokens), "%.0f万", d->month_total / 1e4);
    else snprintf(month_tokens, sizeof(month_tokens), "%.0f", d->month_total);
    char right_sub[64];
    snprintf(right_sub, sizeof(right_sub), "月 %s \xc2\xb7 %s", month_money, month_tokens);
    ZxText(c, ZxFont::k12, kRight, 85, right_sub, ZxAlign::kRight, ZxMode::kSub);

    // rule-dot：黑色点线
    for (int x = kLeft; x < kRight; x += 4) {
        c->FillRectLevel(x, 107, std::min(1, kRight - x), 1, 0);
    }

    // 小时柱状图：峰值 / 均值 / 24 根柱子
    int peak_hour = d->peak_hour;
    double peak_total = d->peak_total;
    if (peak_total <= 0) {
        peak_total = 0;
        for (int i = 0; i < 24; ++i) {
            if (d->hourly[i] > peak_total) {
                peak_total = d->hourly[i];
                peak_hour = i;
            }
        }
    }
    char peak_tok[20];
    FmtTokens(peak_total, peak_tok, sizeof(peak_tok));
    char peak_line[48];
    snprintf(peak_line, sizeof(peak_line), "峰 %02d:00 \xc2\xb7 %s", peak_hour, peak_tok);
    ZxText(c, ZxFont::k12, kRight, 117, peak_line, ZxAlign::kRight, ZxMode::kInk);

    double sum = 0;
    double max_v = 1;
    for (int i = 0; i < 24; ++i) {
        sum += d->hourly[i];
        if (d->hourly[i] > max_v) max_v = d->hourly[i];
    }
    const int mean_y = 174;
    for (int x = kLeft; x < kRight; x += 6) {
        c->FillRectLevel(x, mean_y, std::min(3, kRight - x), 1, 5);
    }
    char mean_tok[20];
    FmtTokens(sum / 24, mean_tok, sizeof(mean_tok));
    char mean_line[32];
    snprintf(mean_line, sizeof(mean_line), "均 %s", mean_tok);
    ZxText(c, ZxFont::k12, kRight, 157, mean_line, ZxAlign::kRight, ZxMode::kSub);

    constexpr int kBarX0 = 22;
    constexpr int kBarStep = 15;
    constexpr int kBarW = 10;
    constexpr int kBarBottom = 216;
    constexpr int kBarMaxH = 88;
    for (int i = 0; i < 24; ++i) {
        const int bx = kBarX0 + i * kBarStep;
        if (d->hourly[i] <= 0) {
            c->FillRectLevel(bx, kBarBottom - 4, kBarW, 4, 10);
            continue;
        }
        const int bh = std::max(3, static_cast<int>(std::lround(d->hourly[i] / max_v * kBarMaxH)));
        const bool is_peak = i == peak_hour;
        c->FillRectLevel(bx, kBarBottom - bh, kBarW, bh, is_peak ? 0 : 5);
        if (is_peak) {
            const int cx = bx + kBarW / 2;
            const int top = kBarBottom - bh - 6;
            const int widths[5] = {7, 5, 3, 1, 1};
            for (int r = 0; r < 5; ++r) {
                c->FillRectLevel(cx - widths[r] / 2, top + r, widths[r], 1, 0);
            }
        }
    }
    c->FillRectLevel(kLeft, kBarBottom, kRight - kLeft, 1, 0);

    const int hours[5] = {0, 6, 12, 18, 23};
    for (int i = 0; i < 5; ++i) {
        char label[4];
        snprintf(label, sizeof(label), "%02d", hours[i]);
        int lx = kBarX0 + hours[i] * kBarStep;
        if (hours[i] == 23) lx -= 3;
        ZxText(c, ZxFont::k12, lx, 224, label, ZxAlign::kLeft, ZxMode::kSub);
    }

    // rule-dot：黑色点线
    for (int x = kLeft; x < kRight; x += 4) {
        c->FillRectLevel(x, 246, std::min(1, kRight - x), 1, 0);
    }

    // 底栏：今日按模型族汇总的费用构成
    struct CostGroup {
        char name[10];
        double cost;
    };
    CostGroup groups[4] = {};
    int group_count = 0;
    for (int i = 0; i < d->model_count; ++i) {
        const char* label = d->models[i].label;
        if (d->models[i].cost <= 0) continue;
        char short_name[10] = {};
        if (strstr(label, "opus")) snprintf(short_name, sizeof(short_name), "opus");
        else if (strstr(label, "deepseek")) snprintf(short_name, sizeof(short_name), "ds");
        else if (strstr(label, "codex")) snprintf(short_name, sizeof(short_name), "codex");
        else if (strstr(label, "claude")) snprintf(short_name, sizeof(short_name), "claude");
        else if (strstr(label, "gemini")) snprintf(short_name, sizeof(short_name), "gemini");
        else if (strstr(label, "gpt")) snprintf(short_name, sizeof(short_name), "gpt");
        else {
            int n = 0;
            while (label[n] != 0 && label[n] != '-' && n < 9) {
                short_name[n] = label[n];
                ++n;
            }
            short_name[n] = 0;
        }
        int found = -1;
        for (int j = 0; j < group_count; ++j) {
            if (strcmp(groups[j].name, short_name) == 0) { found = j; break; }
        }
        if (found >= 0) groups[found].cost += d->models[i].cost;
        else if (group_count < 4) {
            snprintf(groups[group_count].name, sizeof(groups[group_count].name), "%s", short_name);
            groups[group_count].cost = d->models[i].cost;
            ++group_count;
        }
    }
    for (int i = 0; i < group_count; ++i) {
        for (int j = i + 1; j < group_count; ++j) {
            if (groups[j].cost > groups[i].cost) {
                const CostGroup tmp = groups[i];
                groups[i] = groups[j];
                groups[j] = tmp;
            }
        }
    }
    const int shown = std::min(group_count, 3);
    double group_total = 0;
    for (int i = 0; i < group_count; ++i) group_total += groups[i].cost;

    // 底栏：第一名做成黑色圆角徽章，其余模型按金额列在右侧
    int badge_right = kLeft;
    if (shown > 0 && group_total > 0) {
        const int pct0 = static_cast<int>(std::lround(groups[0].cost / group_total * 100));
        char badge[32];
        snprintf(badge, sizeof(badge), "%s %d%%", groups[0].name, pct0);
        const int badge_w = ZxTextWidth(ZxFont::k12, badge) + 18;
        badge_right = kLeft + badge_w;
        ZxFillRoundRectLevel(c, kLeft, 256, badge_w, 18, 4, 0);
        ZxText(c, ZxFont::k12, kLeft + badge_w / 2, 259, badge, ZxAlign::kCenter,
               ZxMode::kPaper);
    }
    char breakdown[128] = {};
    if (shown > 0 && group_total > 0) {
        for (int i = 0; i < shown; ++i) {
            char part[48];
            if (i == 0) snprintf(part, sizeof(part), "\xc2\xa5%.1f", groups[i].cost);
            else snprintf(part, sizeof(part), " \xc2\xb7 %s \xc2\xa5%.1f", groups[i].name, groups[i].cost);
            strncat(breakdown, part, sizeof(breakdown) - strlen(breakdown) - 1);
        }
    } else {
        snprintf(breakdown, sizeof(breakdown), "-");
    }
    char fitted[128];
    FitText(ZxFont::k12, breakdown, kRight - (badge_right + 8), fitted, sizeof(fitted));
    const char* rest = strstr(fitted, " \xc2\xb7 ");
    if (rest != nullptr && rest > fitted) {
        const int rest_w = ZxTextWidth(ZxFont::k12, rest);
        ZxText(c, ZxFont::k12, kRight, 259, rest, ZxAlign::kRight, ZxMode::kSub);
        char head[96] = {};
        const int n = static_cast<int>(rest - fitted);
        if (n > 0 && n < static_cast<int>(sizeof(head))) {
            memcpy(head, fitted, static_cast<size_t>(n));
            head[n] = 0;
        }
        ZxText(c, ZxFont::k12, kRight - rest_w, 259, head, ZxAlign::kRight, ZxMode::kInk);
    } else {
        ZxText(c, ZxFont::k12, kRight, 259, fitted, ZxAlign::kRight, ZxMode::kInk);
    }

    constexpr int kStackY = 279;
    constexpr int kStackH = 7;
    constexpr int kStackGap = 2;
    if (shown > 0 && group_total > 0) {
        const int avail = (kRight - kLeft) - kStackGap * (shown - 1);
        int widths[3] = {};
        int used = 0;
        for (int i = 0; i < shown; ++i) {
            if (i == shown - 1) {
                widths[i] = avail - used;
            } else {
                widths[i] = std::max(4, static_cast<int>(
                    std::lround(groups[i].cost / group_total * avail)));
                if (widths[i] > avail - used - 4 * (shown - 1 - i)) {
                    widths[i] = avail - used - 4 * (shown - 1 - i);
                }
                used += widths[i];
            }
        }
        int x = kLeft;
        for (int i = 0; i < shown; ++i) {
            const uint8_t level = i == 0 ? 0 : (i == 1 ? 5 : 10);
            ZxFillRoundRectLevel(c, x, kStackY, widths[i], kStackH, 2, level);
            x += widths[i] + kStackGap;
        }
    }
}
/** 手绘 3×5 箭头：点阵字库里没有 ‹ ›，只能自己画。y 是箭头最上面一行 */
void Chevron(ZectrixCanvas* c, int x, int y, bool left, ZxMode mode) {
    static const int kLeftPts[5][2] = {{2, 0}, {1, 1}, {0, 2}, {1, 3}, {2, 4}};
    static const int kRightPts[5][2] = {{0, 0}, {1, 1}, {2, 2}, {1, 3}, {0, 4}};
    for (int i = 0; i < 5; ++i) {
        const int dx = left ? kLeftPts[i][0] : kRightPts[i][0];
        const int dy = left ? kLeftPts[i][1] : kRightPts[i][1];
        c->PixelLevel(x + dx, y + dy, ZxTone(mode));
    }
}

/** 把 5 行高的箭头摆到文字墨迹的垂直中线上（行顶对齐会差好几像素） */
int ChevronY(ZxFont font, const char* text, int text_top) {
    int ink_top = 0;
    int ink_bottom = 0;
    ZxTextInkBox(font, text, &ink_top, &ink_bottom);
    return text_top + (ink_top + ink_bottom) / 2 - 2;
}

/**
 * 底栏：左侧灰色说明 + 右侧黑色操作提示。
 * 箭头按动作方向摆（返回在左、进入在右），并且对齐文字的墨迹中线。
 */
void FooterBar(ZectrixCanvas* c, const char* left, const char* right, FooterIcon icon) {
    c->FillRectLevel(M, 271, W - M * 2, 1, 10);
    ZxText(c, ZxFont::k12, 14, 277, left, ZxAlign::kLeft, ZxMode::kSub);

    constexpr int kIconW = 3;
    constexpr int kIconGap = 5;
    const int reserve = icon == FooterIcon::kNone ? 0 : kIconW + kIconGap;
    // 右边这段不许顶到左边的说明：放不下就先截断，免得被屏幕边缘切掉
    const int left_w = ZxTextWidth(ZxFont::k12, left);
    int max_w = RIGHT - reserve - 8 - (14 + left_w + 10);
    if (max_w < 40) max_w = 40;
    char text[64] = {};
    FitText(ZxFont::k12, right, max_w, text, sizeof(text));

    const int w = ZxTextWidth(ZxFont::k12, text);
    const int text_right = RIGHT - reserve;
    ZxText(c, ZxFont::k12, text_right, 277, text, ZxAlign::kRight, ZxMode::kInk);
    if (icon == FooterIcon::kNone) return;

    const int y = ChevronY(ZxFont::k12, text, 277);
    const int x = icon == FooterIcon::kBack ? (text_right - w - kIconGap - kIconW)
                                            : (RIGHT - kIconW);
    Chevron(c, x, y, icon == FooterIcon::kBack, ZxMode::kInk);
}

/** 明细页的反白分区条：返回箭头 + 16px 白字标题 + 右侧 12px 白字补充 */
void DetailBar(ZectrixCanvas* c, const char* title, const char* meta) {
    ZxFillRoundRect(c, M, 30, W - M * 2, 22, 6, true);
    Chevron(c, M + 8, ChevronY(ZxFont::k16, title, 33), true, ZxMode::kPaper);
    ZxText(c, ZxFont::k16, M + 18, 33, title, ZxAlign::kLeft, ZxMode::kPaper);
    if (meta != nullptr && meta[0] != 0) {
        ZxText(c, ZxFont::k12, RIGHT - 8, 35, meta, ZxAlign::kRight, ZxMode::kPaper);
    }
}

void DetailToday(ZectrixCanvas* c, const UiEnv& env) {
    const ZxSnapshot* d = env.data;
    if (d == nullptr) {
        ZxText(c, ZxFont::k16, W / 2, 120, env.data_error != nullptr ? "取不到数据" : "加载中");
        return;
    }
    DrawPageHeader(c, env, 0);

    const double input = d->today_input;
    const double output = d->today_output;
    const double cache = d->today_cache;
    double total = input + output + cache;
    if (total <= 0) total = d->today_total;

    char buf[48];
    char total_text[64];
    FmtTokensSpaced(total, buf, sizeof(buf));
    snprintf(total_text, sizeof(total_text), "共 %s", buf);
    ZxText(c, ZxFont::k12, 20, 39, "今日 Token 构成", ZxAlign::kLeft, ZxMode::kSub);
    ZxText(c, ZxFont::k12, 380, 39, total_text, ZxAlign::kRight, ZxMode::kInk);

    // 堆叠条：缓存（浅灰）/ 输入（深灰）/ 输出（黑），段间 2px
    const double vals[3] = {cache, input, output};
    const uint8_t levels[3] = {10, 5, 0};
    int segs = 0;
    for (int i = 0; i < 3; ++i) if (vals[i] > 0) ++segs;
    const int gap = 2;
    const int avail = 360 - gap * std::max(0, segs - 1);
    int widths[3] = {0, 0, 0};
    int used = 0;
    int last_seg = -1;
    for (int i = 0; i < 3; ++i) if (vals[i] > 0) last_seg = i;
    for (int i = 0; i < 3; ++i) {
        if (vals[i] <= 0) continue;
        if (i == last_seg) widths[i] = avail - used;
        else {
            widths[i] = std::max(2, static_cast<int>(std::lround(vals[i] / total * avail)));
            if (used + widths[i] > avail) widths[i] = avail - used;
            used += widths[i];
        }
    }
    int sx = 20;
    for (int i = 0; i < 3; ++i) {
        if (widths[i] <= 0) continue;
        ZxFillRoundRectLevel(c, sx, 58, widths[i], 8, 2, levels[i]);
        sx += widths[i] + gap;
    }

    struct Part {
        int x;
        const char* label;
        double value;
        uint8_t level;
        bool pct_dark;
    };
    const Part parts[3] = {
        {20, "缓存命中", cache, 10, false},
        {150, "输入", input, 5, false},
        {278, "输出", output, 0, true},
    };
    for (int i = 0; i < 3; ++i) {
        const Part& pt = parts[i];
        ZxFillRoundRectLevel(c, pt.x, 76, 8, 8, 2, pt.level);
        ZxText(c, ZxFont::k12, pt.x + 13, 73, pt.label, ZxAlign::kLeft, ZxMode::kSub);
        char value_text[32];
        FmtTokensSpaced(pt.value, value_text, sizeof(value_text));
        ZxText(c, ZxFont::k16, pt.x, 88, value_text, ZxAlign::kLeft, ZxMode::kInk);
        const int vw = ZxTextWidth(ZxFont::k16, value_text);
        const int pct = total > 0 ? static_cast<int>(std::lround(pt.value / total * 100)) : 0;
        char pct_text[16];
        snprintf(pct_text, sizeof(pct_text), "%d%%", pct);
        ZxText(c, ZxFont::k12, pt.x + vw + 6, 91, pct_text, ZxAlign::kLeft,
               pt.pct_dark ? ZxMode::kInk : ZxMode::kSub);
    }
    DrawDottedRule(c, 116);

    // 近 7 日花费
    ZxText(c, ZxFont::k12, 20, 125, "近 7 日花费", ZxAlign::kLeft, ZxMode::kSub);

    const int n = std::min(7, d->recent_count);
    const int slot0 = 7 - n;
    double max_c = 0;
    double sum_c = 0;
    int peak_idx = -1;
    for (int i = d->recent_count - n; i < d->recent_count; ++i) {
        const double v = d->recent[i].c;
        sum_c += v;
        if (v > max_c) { max_c = v; peak_idx = i; }
    }
    char meta[64];
    if (n > 0 && max_c > 0) {
        snprintf(meta, sizeof(meta), "均 \xc2\xa5%.1f \xc2\xb7 峰值 %d/%d", sum_c / n,
                 d->recent[peak_idx].m, d->recent[peak_idx].d);
    } else if (n > 0) {
        snprintf(meta, sizeof(meta), "均 \xc2\xa5%.1f", sum_c / n);
    } else {
        snprintf(meta, sizeof(meta), "-");
    }
    ZxText(c, ZxFont::k12, 380, 125, meta, ZxAlign::kRight, ZxMode::kSub);

    // 均值虚线 y=175
    for (int x = 20; x < 380; x += 8) {
        c->FillRectLevel(x, 175, std::min(4, 380 - x), 1, 5);
    }

    const double slot_w = 360.0 / 7.0;
    const int baseline = 230;
    const int max_h = 78;
    const int today_slot = n > 0 ? 6 : -1;
    for (int i = 0; i < n; ++i) {
        const int ri = d->recent_count - n + i;
        const ZxRecent& r = d->recent[ri];
        const int slot = slot0 + i;
        const int cx = static_cast<int>(std::lround(20 + slot_w * (slot + 0.5)));
        const int bx = cx - 13;
        const bool is_peak = ri == peak_idx && max_c > 0;
        const bool is_today = slot == today_slot;
        const double ratio = max_c > 0 ? r.c / max_c : 0;
        const int bh = r.c > 0 ? std::max(4, static_cast<int>(std::lround(ratio * max_h))) : 4;
        const int top = baseline - bh;
        const uint8_t level = (is_peak || is_today) ? 0 : (ratio >= 0.6 ? 5 : 10);
        ZxFillRoundRectLevel(c, bx, top, 26, bh, 2, level);
        char cost_text[16];
        snprintf(cost_text, sizeof(cost_text), "%.0f", r.c);
        ZxText(c, ZxFont::k12, cx, top - 16, cost_text, ZxAlign::kCenter,
               (is_peak || is_today) ? ZxMode::kInk : ZxMode::kSub);
        char day_label[8];
        if (is_today) snprintf(day_label, sizeof(day_label), "今");
        else snprintf(day_label, sizeof(day_label), "%d", r.d);
        ZxText(c, ZxFont::k12, cx, 235, day_label, ZxAlign::kCenter,
               (is_peak || is_today) ? ZxMode::kInk : ZxMode::kSub);
    }
    c->FillRectLevel(20, baseline, 360, 1, 0);
    DrawDottedRule(c, 257);

    char money[24];
    FmtMoneyDec(sum_c, money, sizeof(money), 1);
    char badge[64];
    snprintf(badge, sizeof(badge), "7日 %s", money);
    const int badge_w = ZxTextWidth(ZxFont::k12, badge) + 20;
    ZxFillRoundRectLevel(c, 20, 266, badge_w, 20, 4, 0);
    ZxText(c, ZxFont::k12, 20 + badge_w / 2, 270, badge, ZxAlign::kCenter, ZxMode::kPaper);

    const double avg7 = n > 0 ? sum_c / n : 0;
    char delta_text[64];
    if (avg7 > 0) {
        const int delta = static_cast<int>(std::lround((d->today_cost - avg7) / avg7 * 100));
        snprintf(delta_text, sizeof(delta_text), "今日较 7 日均 %+d%%", delta);
    } else {
        snprintf(delta_text, sizeof(delta_text), "-");
    }
    ZxText(c, ZxFont::k12, 380, 269, delta_text, ZxAlign::kRight, ZxMode::kInk);
    DrawSidePills(c, 1);
}

void DetailLedger(ZectrixCanvas* c, const AppState& st, const UiEnv& env);
void DetailCost(ZectrixCanvas* c, const AppState& st, const UiEnv& env);

/** 电源页：重启 / 关机 两个选择 */
void PowerApp(ZectrixCanvas* c, const AppState& st) {
    ZxText(c, ZxFont::k16, 20, 7, "电源", ZxAlign::kLeft, ZxMode::kInk);
    ZxText(c, ZxFont::k12, 380, 10, "长按返回设置", ZxAlign::kRight, ZxMode::kSub);
    c->FillRectLevel(20, 32, 360, 2, 0);

    const char* labels[2] = {"重启设备", "关机"};
    const char* values[2] = {"重新启动", "关闭电源"};
    const int tops[2] = {92, 152};
    for (int i = 0; i < 2; ++i) {
        const bool on = i == st.power_cursor;
        if (on) ZxFillRoundRectLevel(c, 20, tops[i], 360, 48, 4, 0);
        const ZxMode label_mode = on ? ZxMode::kPaper : ZxMode::kInk;
        const ZxMode value_mode = on ? ZxMode::kPaper : ZxMode::kSub;
        ZxText(c, ZxFont::k16, 34, tops[i] + 16, labels[i], ZxAlign::kLeft, label_mode);
        ZxText(c, ZxFont::k16, 356, tops[i] + 16, values[i], ZxAlign::kRight, value_mode);
        Chevron(c, 363, tops[i] + 21, false, value_mode);
    }
}

void DetailApp(ZectrixCanvas* c, const AppState& st, const UiEnv& env) {
    if (st.app == 1 && strcmp(st.detail_title, "电源") == 0) {
        PowerApp(c, st);
        return;
    }
    if (st.detail_style == 1) {
        DetailToday(c, env);
        return;
    }
    if (st.detail_style == 2) {
        DetailLedger(c, st, env);
        return;
    }
    if (st.detail_style == 3) {
        DetailCost(c, st, env);
        return;
    }
    ZxText(c, ZxFont::k16, 20, 7, st.detail_title, ZxAlign::kLeft, ZxMode::kInk);
    ZxText(c, ZxFont::k12, 380, 10, "长按返回设置", ZxAlign::kRight, ZxMode::kSub);
    c->FillRectLevel(20, 32, 360, 2, 0);
    const int count = std::min(st.detail_count, 6);
    for (int i = 0; i < count; ++i) {
        const int base = 64 + i * 34;
        ZxText(c, ZxFont::k16, 34, base - 14, st.detail_label[i], ZxAlign::kLeft,
               ZxMode::kInk);
        if (st.detail_value[i][0] != 0) {
            char fitted[48];
            FitText(ZxFont::k16, st.detail_value[i], 240, fitted, sizeof(fitted));
            ZxText(c, ZxFont::k16, 366, base - 14, fitted, ZxAlign::kRight, ZxMode::kSub);
        }
        if (i + 1 < count) {
            const int y = base + 16;
            for (int x = 20; x < 380; x += 4) c->FillRectLevel(x, y, 1, 1, 0);
        }
    }
}

/** 按像素宽度截断：模型名可能比「名字列」宽，截到放得下再补两个点 */
void FitText(ZxFont font, const char* src, int max_w, char* out, size_t len) {
    snprintf(out, len, "%s", src);
    if (ZxTextWidth(font, out) <= max_w) return;
    char* end = out + strlen(out);
    while (end > out) {
        --end;
        while (end > out && (static_cast<unsigned char>(*end) & 0xC0) == 0x80) --end;
        *end = 0;
        if (ZxTextWidth(font, out) + ZxTextWidth(font, "..") <= max_w) break;
    }
    const size_t used = strlen(out);
    if (used + 3 < len) {
        out[used] = '.';
        out[used + 1] = '.';
        out[used + 2] = 0;
    }
}

/** 逐日账单（新 UI）：近 7 日流水，按花费从高到低标出峰值 */
void DetailLedger(ZectrixCanvas* c, const AppState& st, const UiEnv& env) {
    (void)st;
    const ZxSnapshot* d = env.data;
    if (d == nullptr) {
        ZxText(c, ZxFont::k16, W / 2, 120, env.data_error != nullptr ? "取不到数据" : "加载中");
        return;
    }
    DrawPageHeader(c, env, 1);

    ZxText(c, ZxFont::k12, 20, 39, "日期", ZxAlign::kLeft, ZxMode::kSub);
    ZxText(c, ZxFont::k12, 150, 39, "Token 量", ZxAlign::kRight, ZxMode::kSub);
    ZxText(c, ZxFont::k12, 256, 39, "花费", ZxAlign::kRight, ZxMode::kSub);
    ZxText(c, ZxFont::k12, 380, 39, "主花费模型", ZxAlign::kRight, ZxMode::kSub);
    c->FillRectLevel(20, 58, 360, 1, 0);

    const int n = std::min(7, d->recent_count);
    double max_c = 0;
    double sum_t = 0;
    double sum_c = 0;
    int peak_idx = -1;
    for (int i = d->recent_count - n; i < d->recent_count; ++i) {
        const ZxRecent& r = d->recent[i];
        sum_t += r.t;
        sum_c += r.c;
        if (r.c > max_c) { max_c = r.c; peak_idx = i; }
    }
    for (int i = 0; i < n; ++i) {
        const int ri = d->recent_count - 1 - i;
        const ZxRecent& r = d->recent[ri];
        const int base = 79 + i * 28;
        const int top = base - 11;
        int wday = 0;
        if (env.time_valid) {
            wday = (env.now.tm_wday - i) % 7;
            if (wday < 0) wday += 7;
        }
        char date_text[24];
        if (env.time_valid) {
            snprintf(date_text, sizeof(date_text), "%d/%d %s", r.m, r.d, kWeek[wday]);
        } else {
            snprintf(date_text, sizeof(date_text), "%d/%d", r.m, r.d);
        }
        ZxText(c, ZxFont::k12, 20, top, date_text, ZxAlign::kLeft, ZxMode::kInk);
        char token_text[32];
        FmtTokensSpaced(r.t, token_text, sizeof(token_text));
        ZxText(c, ZxFont::k12, 150, top, token_text, ZxAlign::kRight, ZxMode::kInk);
        char cost_text[24];
        snprintf(cost_text, sizeof(cost_text), "\xc2\xa5%.1f", r.c);
        ZxText(c, ZxFont::k12, 256, top, cost_text, ZxAlign::kRight, ZxMode::kInk);
        if (ri == peak_idx && max_c > 0) {
            ZxFillRoundRectLevel(c, 336, base - 13, 44, 17, 3, 0);
            ZxText(c, ZxFont::k12, 358, base - 12, "峰值", ZxAlign::kCenter, ZxMode::kPaper);
        } else {
            char model[20];
            ShortModelName(r.model, model, sizeof(model));
            ZxText(c, ZxFont::k12, 380, top, model, ZxAlign::kRight,
                   i == 0 ? ZxMode::kInk : ZxMode::kSub);
        }
        if (i + 1 < n) DrawDottedRule(c, base + 9, 10);
    }
    DrawDottedRule(c, 257, 0);

    ZxText(c, ZxFont::k12, 20, 269, "近 7 日总计", ZxAlign::kLeft, ZxMode::kSub);
    char total_text[32];
    if (n > 0) FmtTokensSpaced(sum_t, total_text, sizeof(total_text));
    else snprintf(total_text, sizeof(total_text), "-");
    ZxText(c, ZxFont::k12, 150, 269, total_text, ZxAlign::kRight, ZxMode::kInk);
    char cost_text[24];
    if (n > 0) snprintf(cost_text, sizeof(cost_text), "\xc2\xa5%.1f", sum_c);
    else snprintf(cost_text, sizeof(cost_text), "-");
    ZxText(c, ZxFont::k12, 256, 269, cost_text, ZxAlign::kRight, ZxMode::kInk);
    char avg_text[40];
    if (n > 0) snprintf(avg_text, sizeof(avg_text), "均 \xc2\xa5%.1f/日", sum_c / n);
    else snprintf(avg_text, sizeof(avg_text), "-");
    ZxText(c, ZxFont::k12, 380, 269, avg_text, ZxAlign::kRight, ZxMode::kSub);
    DrawSidePills(c, 1);
}

/** 模型成本真相 + 设备明细（新 UI） */
void DetailCost(ZectrixCanvas* c, const AppState& st, const UiEnv& env) {
    (void)st;
    const ZxSnapshot* d = env.data;
    if (d == nullptr) {
        ZxText(c, ZxFont::k16, W / 2, 120, env.data_error != nullptr ? "取不到数据" : "加载中");
        return;
    }
    DrawPageHeader(c, env, 2);

    ZxText(c, ZxFont::k12, 20, 41, "模型", ZxAlign::kLeft, ZxMode::kSub);
    ZxText(c, ZxFont::k12, 210, 41, "次数", ZxAlign::kRight, ZxMode::kSub);
    ZxText(c, ZxFont::k12, 292, 41, "均价/次", ZxAlign::kRight, ZxMode::kSub);
    ZxText(c, ZxFont::k12, 380, 41, "\xc2\xa5/百万", ZxAlign::kRight, ZxMode::kSub);
    c->FillRectLevel(20, 61, 360, 1, 0);

    struct ModelGroup { char name[24]; double total; double cost; };
    ModelGroup groups[4] = {};
    int group_count = 0;
    for (int i = 0; i < d->model_count; ++i) {
        const char* label = d->models[i].label;
        char family[24] = {};
        if (strstr(label, "opus")) snprintf(family, sizeof(family), "claude-opus");
        else if (strstr(label, "deepseek")) snprintf(family, sizeof(family), "deepseek-v4.1");
        else if (strstr(label, "codex")) snprintf(family, sizeof(family), "gpt-5-codex");
        else {
            int n = 0;
            while (label[n] != 0 && label[n] != '-' && n < 23) {
                family[n] = label[n];
                ++n;
            }
            family[n] = 0;
            if (family[0] == 0) snprintf(family, sizeof(family), "其他");
        }
        int found = -1;
        for (int j = 0; j < group_count; ++j) {
            if (strcmp(groups[j].name, family) == 0) { found = j; break; }
        }
        if (found >= 0) {
            groups[found].total += d->models[i].total;
            groups[found].cost += d->models[i].cost;
        } else if (group_count < 4) {
            snprintf(groups[group_count].name, sizeof(groups[group_count].name), "%s", family);
            groups[group_count].total = d->models[i].total;
            groups[group_count].cost = d->models[i].cost;
            ++group_count;
        }
    }
    for (int i = 0; i < group_count; ++i) {
        for (int j = i + 1; j < group_count; ++j) {
            if (groups[j].cost > groups[i].cost) {
                const ModelGroup tmp = groups[i];
                groups[i] = groups[j];
                groups[j] = tmp;
            }
        }
    }
    double total_tokens = 0;
    for (int i = 0; i < group_count; ++i) total_tokens += groups[i].total;
    const int rows = std::min(group_count, 3);
    int counts[3] = {0, 0, 0};
    int assigned = 0;
    for (int i = 0; i < rows; ++i) {
        if (i == rows - 1) {
            counts[i] = std::max(0, d->today_events - assigned);
        } else {
            const int c_i = total_tokens > 0
                                ? static_cast<int>(std::lround(
                                      d->today_events * groups[i].total / total_tokens))
                                : 0;
            counts[i] = std::max(0, std::min(c_i, d->today_events - assigned));
            assigned += counts[i];
        }
    }
    double prices[3] = {0, 0, 0};
    for (int i = 0; i < rows; ++i) {
        const int base = 92 + i * 47;
        const int top = base - 14;
        const bool primary = i == 0;
        const ZxMode right_mode = primary ? ZxMode::kInk : ZxMode::kSub;
        char name_fit[24];
        FitText(ZxFont::k16, groups[i].name, 145, name_fit, sizeof(name_fit));
        ZxText(c, ZxFont::k16, 20, top, name_fit, ZxAlign::kLeft, ZxMode::kInk);
        char count_text[16];
        snprintf(count_text, sizeof(count_text), "%d", counts[i]);
        ZxText(c, ZxFont::k16, 210, top, count_text, ZxAlign::kRight, ZxMode::kInk);
        char avg_text[24];
        if (counts[i] > 0) snprintf(avg_text, sizeof(avg_text), "\xc2\xa5%.2f", groups[i].cost / counts[i]);
        else snprintf(avg_text, sizeof(avg_text), "\xc2\xa5--");
        ZxText(c, ZxFont::k16, 292, top, avg_text, ZxAlign::kRight, right_mode);
        prices[i] = groups[i].total > 0 ? groups[i].cost / (groups[i].total / 1e6) : 0;
        char pm_text[24];
        if (groups[i].total > 0) snprintf(pm_text, sizeof(pm_text), "\xc2\xa5%.2f", prices[i]);
        else snprintf(pm_text, sizeof(pm_text), "\xc2\xa5--");
        ZxText(c, ZxFont::k16, 380, top, pm_text, ZxAlign::kRight, right_mode);
        if (i + 1 < rows) DrawDottedRule(c, base + 16, 10);
    }

    if (rows >= 2 && prices[1] > 0 && prices[0] >= prices[1]) {
        const int ratio = static_cast<int>(std::lround(prices[0] / prices[1]));
        auto compare_name = [](const char* name) -> const char* {
            if (strstr(name, "opus")) return "opus";
            if (strstr(name, "deepseek")) return "deepseek";
            if (strstr(name, "codex")) return "codex";
            return name;
        };
        char line[96];
        snprintf(line, sizeof(line), "%s 单位成本约为 %s 的 %d 倍",
                 compare_name(groups[0].name), compare_name(groups[1].name), ratio);
        char fitted[96];
        FitText(ZxFont::k12, line, 290, fitted, sizeof(fitted));
        ZxText(c, ZxFont::k12, 20, 207, fitted, ZxAlign::kLeft, ZxMode::kSub);
    }
    char events_text[32];
    snprintf(events_text, sizeof(events_text), "共 %d 次", d->today_events);
    ZxText(c, ZxFont::k12, 380, 207, events_text, ZxAlign::kRight, ZxMode::kInk);
    DrawDottedRule(c, 234);

    // 设备占比
    int order[ZX_MAX_NODES];
    for (int i = 0; i < d->node_count; ++i) order[i] = i;
    for (int i = 0; i < d->node_count; ++i) {
        for (int j = i + 1; j < d->node_count; ++j) {
            if (d->nodes[order[j]].today > d->nodes[order[i]].today) {
                const int tmp = order[i];
                order[i] = order[j];
                order[j] = tmp;
            }
        }
    }
    double node_total = 0;
    for (int i = 0; i < d->node_count; ++i) node_total += d->nodes[i].today;
    const int top_nodes = std::min(d->node_count, 2);
    if (top_nodes > 0 && node_total > 0) {
        const ZxNode& first = d->nodes[order[0]];
        const int p0 = static_cast<int>(std::lround(first.today / node_total * 100));
        char badge[64];
        snprintf(badge, sizeof(badge), "%s %d%%", first.label, p0);
        char badge_fit[64];
        FitText(ZxFont::k12, badge, 180, badge_fit, sizeof(badge_fit));
        const int badge_w = ZxTextWidth(ZxFont::k12, badge_fit) + 20;
        ZxFillRoundRectLevel(c, 20, 250, badge_w, 20, 4, 0);
        ZxText(c, ZxFont::k12, 20 + badge_w / 2, 254, badge_fit, ZxAlign::kCenter, ZxMode::kPaper);
        if (top_nodes > 1) {
            const ZxNode& second = d->nodes[order[1]];
            const int p1 = static_cast<int>(std::lround(second.today / node_total * 100));
            char other[80];
            if (second.events > 0) {
                snprintf(other, sizeof(other), "%s %d%% \xc2\xb7 %d 次", second.label, p1,
                         second.events);
            } else {
                snprintf(other, sizeof(other), "%s %d%%", second.label, p1);
            }
            char fitted[80];
            FitText(ZxFont::k12, other, 380 - (20 + badge_w + 8), fitted, sizeof(fitted));
            ZxText(c, ZxFont::k12, 380, 254, fitted, ZxAlign::kRight, ZxMode::kInk);
        }
        const int gap = 2;
        const int avail = 360 - gap * std::max(0, top_nodes - 1);
        if (top_nodes == 1) {
            ZxFillRoundRectLevel(c, 20, 278, 360, 7, 2, 0);
        } else {
            const int w0 = std::max(4, static_cast<int>(std::lround(
                d->nodes[order[0]].today / node_total * avail)));
            const int w1 = std::max(1, avail - w0);
            ZxFillRoundRectLevel(c, 20, 278, w0, 7, 2, 0);
            ZxFillRoundRectLevel(c, 20 + w0 + gap, 278, w1, 7, 2, 5);
        }
    }
    DrawSidePills(c, 1);
}

/**
 * 模型 / 工具 / 设备分布（设计稿 V3）
 *
 * 模型行是「名字 + 用量比例条 + 用量·费用」，比例条按 token 占比画，
 * 但右边的金额可能和长度不成比例 —— 这正是这一页想让人看见的东西。
 */
void DrawPageHeader(ZectrixCanvas* c, const UiEnv& env, int active) {
    ZxFillRoundRectLevel(c, 20, 12, 6, 6, 2, active == 0 ? 0 : 10);
    ZxFillRoundRectLevel(c, 30, 12, 6, 6, 2, active == 1 ? 0 : 10);
    ZxFillRoundRectLevel(c, 40, 12, 6, 6, 2, active == 2 ? 0 : 10);
    char date[40];
    if (env.time_valid) {
        snprintf(date, sizeof(date), "%d/%d 周%s \xc2\xb7 %02d:%02d",
                 env.now.tm_mon + 1, env.now.tm_mday, kWeek[env.now.tm_wday % 7],
                 env.now.tm_hour, env.now.tm_min);
    } else {
        snprintf(date, sizeof(date), "--/-- 周- \xc2\xb7 --:--");
    }
    ZxText(c, ZxFont::k12, 380, 9, date, ZxAlign::kRight, ZxMode::kSub);

    // 顶部提醒：只在需要处理时出现，一次只显示优先级最高的一条，平时留空
    char alert[64] = {};
    if (env.battery_known && !env.charging && !env.power_present && env.battery <= 15) {
        if (env.battery <= 5) snprintf(alert, sizeof(alert), "电量很低，请马上充电");
        else snprintf(alert, sizeof(alert), "电量 %d%% · 请充电", env.battery);
    } else if (env.charge_full && (env.charging || env.power_present)) {
        snprintf(alert, sizeof(alert), "已充满 · 可拔电");
    } else if (!env.wifi) {
        if (env.ssid == nullptr || env.ssid[0] == 0) {
            snprintf(alert, sizeof(alert), "未配网 · 请先配网");
        } else {
            snprintf(alert, sizeof(alert), "Wi-Fi 未连接");
        }
    } else if (!env.net_ok) {
        if (env.data != nullptr) snprintf(alert, sizeof(alert), "同步失败 · 显示上次数据");
        else snprintf(alert, sizeof(alert), "同步失败");
    }
    if (alert[0] != 0) {
        char fitted[64];
        FitText(ZxFont::k12, alert, 200, fitted, sizeof(fitted));
        ZxText(c, ZxFont::k12, 56, 9, fitted, ZxAlign::kLeft, ZxMode::kInk);
    }
    c->FillRectLevel(20, 26, 360, 2, 0);
}
void DrawDottedRule(ZectrixCanvas* c, int y, uint8_t level) {
    for (int x = 20; x < 380; x += 4) {
        c->FillRectLevel(x, y, 1, 1, level);
    }
}

void DrawSidePills(ZectrixCanvas* c, int level) {
    ZxFillRoundRectLevel(c, 390, 130, 3, 18, 2, level == 0 ? 0 : 10);
    ZxFillRoundRectLevel(c, 390, 152, 3, 18, 2, level == 0 ? 10 : 0);
}

void DrawHeatCell(ZectrixCanvas* c, int x, int y, uint8_t level, bool outline) {
    if (outline) {
        ZxFillRoundRectLevel(c, x, y, 22, 18, 3, 10);
        ZxFillRoundRectLevel(c, x + 1, y + 1, 20, 16, 2, 15);
    } else {
        ZxFillRoundRectLevel(c, x, y, 22, 18, 3, level);
    }
}

void DistApp(ZectrixCanvas* c, const UiEnv& env) {
    const ZxSnapshot* d = env.data;
    if (d == nullptr) {
        ZxText(c, ZxFont::k16, W / 2, 120, env.data_error != nullptr ? "取不到数据" : "加载中");
        return;
    }
    DrawPageHeader(c, env, 2);

    // 顶部：今日调用次数 / 均价
    char calls[16];
    snprintf(calls, sizeof(calls), "%d", d->today_events);
    const int call_w = ZxDrawDigits(c, ZxFont::k48, 20, 72, calls);
    ZxText(c, ZxFont::k12, 20 + call_w + 4, 61, "次调用", ZxAlign::kLeft, ZxMode::kSub);

    char avg_money[24];
    if (d->today_events > 0) {
        snprintf(avg_money, sizeof(avg_money), "\xc2\xa5%.2f", d->today_cost / d->today_events);
    } else {
        snprintf(avg_money, sizeof(avg_money), "\xc2\xa5--");
    }
    const int avg_w = ZxDigitWidth(ZxFont::k32, avg_money);
    ZxDrawDigits(c, ZxFont::k32, 380 - avg_w, 72, avg_money);

    char sub[80];
    const char* main_tool = d->tool_count > 0 ? d->tools[0].label : "-";
    snprintf(sub, sizeof(sub), "今日 %d 模型 \xc2\xb7 主力 %s", d->model_count, main_tool);
    char sub_fit[80];
    FitText(ZxFont::k12, sub, 235, sub_fit, sizeof(sub_fit));
    ZxText(c, ZxFont::k12, 20, 81, sub_fit, ZxAlign::kLeft, ZxMode::kInk);
    ZxText(c, ZxFont::k12, 380, 81, "均价 / 次", ZxAlign::kRight, ZxMode::kSub);
    DrawDottedRule(c, 104);

    // 表头 + 图例
    ZxText(c, ZxFont::k12, 20, 110, "模型", ZxAlign::kLeft, ZxMode::kSub);
    ZxFillRoundRectLevel(c, 190, 113, 10, 7, 1, 10);
    ZxText(c, ZxFont::k12, 204, 110, "量", ZxAlign::kLeft, ZxMode::kSub);
    ZxFillRoundRectLevel(c, 224, 113, 10, 7, 1, 0);
    ZxText(c, ZxFont::k12, 238, 110, "费", ZxAlign::kLeft, ZxMode::kSub);
    ZxText(c, ZxFont::k12, 380, 110, "量 / 费 占比", ZxAlign::kRight, ZxMode::kSub);

    struct ModelGroup {
        char name[24];
        double total;
        double cost;
    };
    ModelGroup groups[4] = {};
    int group_count = 0;
    for (int i = 0; i < d->model_count; ++i) {
        const char* label = d->models[i].label;
        char family[24] = {};
        if (strstr(label, "opus")) snprintf(family, sizeof(family), "claude-opus");
        else if (strstr(label, "deepseek")) snprintf(family, sizeof(family), "deepseek-v4.1");
        else if (strstr(label, "codex")) snprintf(family, sizeof(family), "gpt-5-codex");
        else {
            int n = 0;
            while (label[n] != 0 && label[n] != '-' && n < 23) {
                family[n] = label[n];
                ++n;
            }
            family[n] = 0;
            if (family[0] == 0) snprintf(family, sizeof(family), "其他");
        }
        int found = -1;
        for (int j = 0; j < group_count; ++j) {
            if (strcmp(groups[j].name, family) == 0) { found = j; break; }
        }
        if (found >= 0) {
            groups[found].total += d->models[i].total;
            groups[found].cost += d->models[i].cost;
        } else if (group_count < 4) {
            snprintf(groups[group_count].name, sizeof(groups[group_count].name), "%s", family);
            groups[group_count].total = d->models[i].total;
            groups[group_count].cost = d->models[i].cost;
            ++group_count;
        }
    }
    for (int i = 0; i < group_count; ++i) {
        for (int j = i + 1; j < group_count; ++j) {
            if (groups[j].cost > groups[i].cost) {
                const ModelGroup tmp = groups[i];
                groups[i] = groups[j];
                groups[j] = tmp;
            }
        }
    }
    double total_tokens = 0;
    double total_cost = 0;
    for (int i = 0; i < group_count; ++i) {
        total_tokens += groups[i].total;
        total_cost += groups[i].cost;
    }
    const int rows = std::min(group_count, 3);
    for (int i = 0; i < rows; ++i) {
        const int base = 146 + i * 42;
        char name_fit[24];
        FitText(ZxFont::k16, groups[i].name, 195, name_fit, sizeof(name_fit));
        ZxText(c, ZxFont::k16, 20, base - 14, name_fit, ZxAlign::kLeft, ZxMode::kInk);
        char cost_text[24];
        snprintf(cost_text, sizeof(cost_text), "\xc2\xa5%.1f", groups[i].cost);
        ZxText(c, ZxFont::k16, 380, base - 14, cost_text, ZxAlign::kRight, ZxMode::kInk);

        const int pct_t = total_tokens > 0
                              ? static_cast<int>(std::lround(groups[i].total / total_tokens * 100))
                              : 0;
        const int pct_c = total_cost > 0
                              ? static_cast<int>(std::lround(groups[i].cost / total_cost * 100))
                              : 0;
        const int y1 = base + 7;
        const int y2 = base + 15;
        auto draw_track = [&](int y, int pct, uint8_t fill_level) {
            ZxFillRoundRectLevel(c, 20, y, 268, 5, 2, 10);
            ZxFillRoundRectLevel(c, 21, y + 1, 266, 3, 1, 15);
            if (pct > 0) {
                const int w = std::max(3, static_cast<int>(std::lround(pct / 100.0 * 268)));
                ZxFillRoundRectLevel(c, 20, y, w, 5, 2, fill_level);
            }
        };
        draw_track(y1, pct_t, 10);
        draw_track(y2, pct_c, 0);

        char pct_t_text[8];
        char pct_c_text[8];
        snprintf(pct_t_text, sizeof(pct_t_text), "%d%%", pct_t);
        snprintf(pct_c_text, sizeof(pct_c_text), "%d%%", pct_c);
        const int wt = ZxTextWidth(ZxFont::k12, pct_t_text);
        const int ws = ZxTextWidth(ZxFont::k12, " / ");
        const int wc = ZxTextWidth(ZxFont::k12, pct_c_text);
        const int x0 = 380 - wt - ws - wc;
        const int pct_top = base + 7;
        ZxText(c, ZxFont::k12, x0, pct_top, pct_t_text, ZxAlign::kLeft, ZxMode::kSub);
        ZxText(c, ZxFont::k12, x0 + wt, pct_top, " / ", ZxAlign::kLeft, ZxMode::kHair);
        ZxText(c, ZxFont::k12, x0 + wt + ws, pct_top, pct_c_text, ZxAlign::kLeft, ZxMode::kInk);
    }

    DrawDottedRule(c, 258);

    double tool_sum = 0;
    int first_tool = 0;
    for (int i = 0; i < d->tool_count; ++i) {
        tool_sum += d->tools[i].total;
        if (d->tools[i].total > d->tools[first_tool].total) first_tool = i;
    }
    const int p0 = tool_sum > 0
                       ? static_cast<int>(std::lround(d->tools[first_tool].total / tool_sum * 100))
                       : 0;
    char badge[64] = {};
    if (d->tool_count > 0 && tool_sum > 0) {
        snprintf(badge, sizeof(badge), "%s %d%%", d->tools[first_tool].label, p0);
    } else {
        snprintf(badge, sizeof(badge), "-");
    }
    char badge_fit[64];
    FitText(ZxFont::k12, badge, 190, badge_fit, sizeof(badge_fit));
    const int badge_w = ZxTextWidth(ZxFont::k12, badge_fit) + 20;
    ZxFillRoundRectLevel(c, 20, 264, badge_w, 18, 4, 0);
    ZxText(c, ZxFont::k12, 20 + badge_w / 2, 267, badge_fit, ZxAlign::kCenter, ZxMode::kPaper);
    if (d->tool_count > 1 && tool_sum > 0) {
        int second = first_tool == 0 ? 1 : 0;
        const int p1 = static_cast<int>(std::lround(d->tools[second].total / tool_sum * 100));
        char other[64];
        snprintf(other, sizeof(other), "%s %d%%", d->tools[second].label, p1);
        char other_fit[64];
        FitText(ZxFont::k12, other, 380 - (20 + badge_w + 8), other_fit, sizeof(other_fit));
        ZxText(c, ZxFont::k12, 380, 267, other_fit, ZxAlign::kRight, ZxMode::kInk);
    }

    // 底部工具占比条
    const int seg_gap = 3;
    if (d->tool_count > 0 && tool_sum > 0) {
        const int avail = 360 - seg_gap * (std::min(d->tool_count, 2) - 1);
        if (d->tool_count == 1 || avail <= 0) {
            ZxFillRoundRectLevel(c, 20, 287, 360, 6, 2, 0);
        } else {
            const int w0 = std::max(4, static_cast<int>(
                std::lround(d->tools[first_tool].total / tool_sum * avail)));
            const int second = first_tool == 0 ? 1 : 0;
            const int w1 = std::max(0, avail - w0);
            ZxFillRoundRectLevel(c, 20, 287, w0, 6, 2, 0);
            if (w1 > 0) ZxFillRoundRectLevel(c, 20 + w0 + seg_gap, 287, w1, 6, 2, 5);
            if (d->tool_count > 2) {
                // 超过两项时只画前两项，避免底部 6px 条切得太碎
            }
            (void)second;
        }
    }

    DrawSidePills(c);
}
void MonthApp(ZectrixCanvas* c, const UiEnv& env) {
    const ZxSnapshot* d = env.data;
    if (d == nullptr) {
        ZxText(c, ZxFont::k16, W / 2, 120, env.data_error != nullptr ? "取不到数据" : "加载中");
        return;
    }
    DrawPageHeader(c, env, 1);

    int days_in_month = 30;
    int mday = 1;
    if (env.time_valid) {
        static const int kMonthDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        const int mon = env.now.tm_mon;
        const int year = env.now.tm_year + 1900;
        const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
        days_in_month = kMonthDays[mon] + (mon == 1 && leap ? 1 : 0);
        mday = env.now.tm_mday;
    }
    if (mday < 1) mday = 1;
    const int days_left = std::max(0, days_in_month - mday);
    const double daily = d->month_cost / mday;
    const double forecast = daily * days_in_month;
    const double budget = d->month_budget;

    char spent[24];
    FmtMoneyGrouped(d->month_cost, spent, sizeof(spent));
    const int spent_w = ZxDrawDigits(c, ZxFont::k48, 20, 76, spent);
    char budget_text[24];
    if (budget > 0) FmtMoneyGrouped(budget, budget_text, sizeof(budget_text));
    else snprintf(budget_text, sizeof(budget_text), "-");
    char budget_label[40];
    snprintf(budget_label, sizeof(budget_label), "/ %s", budget_text);
    ZxText(c, ZxFont::k12, 20 + spent_w + 6, 65, budget_label, ZxAlign::kLeft, ZxMode::kSub);

    const int budget_pct = budget > 0
                               ? static_cast<int>(std::lround(d->month_cost / budget * 100))
                               : 0;
    char pct_text[16];
    snprintf(pct_text, sizeof(pct_text), "%d%%", budget_pct);
    const int pct_w = ZxDigitWidth(ZxFont::k32, pct_text);
    ZxDrawDigits(c, ZxFont::k32, 380 - pct_w, 76, pct_text);

    char num[32];
    FmtMoneyDec(daily, num, sizeof(num), 1);
    char sub[80];
    snprintf(sub, sizeof(sub), "日均 %s \xc2\xb7 距月底 %d 天", num, days_left);
    ZxText(c, ZxFont::k12, 20, 85, sub, ZxAlign::kLeft, ZxMode::kInk);

    char remain_text[24];
    char remain_line[32];
    if (budget > 0) {
        const double remain = budget - d->month_cost;
        if (remain >= 0) {
            FmtMoneyGrouped(remain, remain_text, sizeof(remain_text));
            snprintf(remain_line, sizeof(remain_line), "余 %s", remain_text);
        } else {
            FmtMoneyGrouped(-remain, remain_text, sizeof(remain_text));
            snprintf(remain_line, sizeof(remain_line), "超 %s", remain_text);
        }
    } else {
        snprintf(remain_line, sizeof(remain_line), "-");
    }
    ZxText(c, ZxFont::k12, 380, 85, remain_line, ZxAlign::kRight, ZxMode::kSub);

    ZxFillRoundRectLevel(c, 20, 106, 360, 7, 2, 10);
    const int fill_w = budget > 0
                           ? std::max(4, std::min(360, static_cast<int>(
                                 std::lround(d->month_cost / budget * 360))))
                           : 0;
    if (fill_w > 0) ZxFillRoundRectLevel(c, 20, 106, fill_w, 7, 2, 0);
    c->FillRectLevel(345, 103, 2, 13, 0);
    DrawDottedRule(c, 126);

    // 近 28 天热力图图例
    ZxText(c, ZxFont::k12, 20, 130, "近 28 天", ZxAlign::kLeft, ZxMode::kSub);
    ZxText(c, ZxFont::k12, 122, 130, "少", ZxAlign::kLeft, ZxMode::kSub);
    ZxFillRoundRectLevel(c, 138, 132, 10, 10, 2, 10);
    ZxFillRoundRectLevel(c, 139, 133, 8, 8, 1, 15);
    ZxFillRoundRectLevel(c, 151, 132, 10, 10, 2, 10);
    ZxFillRoundRectLevel(c, 164, 132, 10, 10, 2, 5);
    ZxFillRoundRectLevel(c, 177, 132, 10, 10, 2, 0);
    ZxText(c, ZxFont::k12, 191, 130, "多", ZxAlign::kLeft, ZxMode::kSub);

    double max_t = 0;
    double sum_t = 0;
    double max_c = 0;
    for (int i = 0; i < d->recent_count; ++i) {
        const ZxRecent& r = d->recent[i];
        sum_t += r.t;
        if (r.t > max_t) max_t = r.t;
        if (r.c > max_c) max_c = r.c;
    }
    int streak = 0;
    for (int i = d->recent_count - 1; i >= 0; --i) {
        if (d->recent[i].t <= 0) break;
        ++streak;
    }
    const int slot0 = std::max(0, 28 - d->recent_count);
    const int today_slot = d->recent_count > 0 ? slot0 + d->recent_count - 1 : -1;
    for (int i = 0; i < d->recent_count; ++i) {
        const ZxRecent& r = d->recent[i];
        int slot = slot0 + i;
        if (slot >= 28) break;
        const int col = slot % 7;
        const int row = slot / 7;
        const int x = 20 + col * 26;
        const int y = 150 + row * 22;
        if (slot == today_slot) {
            ZxFillRoundRectLevel(c, x - 1, y - 1, 24, 20, 4, 0);
        }
        if (r.t <= 0) {
            DrawHeatCell(c, x, y, 0, true);
        } else {
            const double rr = max_t > 0 ? r.t / max_t : 0;
            const uint8_t level = rr >= 0.6 ? 0 : (rr >= 0.25 ? 5 : 10);
            DrawHeatCell(c, x, y, level, false);
        }
    }

    const double avg_t = d->recent_count > 0 ? sum_t / d->recent_count : 0;
    char value[48];
    const int label_x = 218;
    const int label_top[3] = {148, 181, 214};
    const int value_top[3] = {149, 182, 215};
    ZxText(c, ZxFont::k12, label_x, label_top[0], "连续活跃", ZxAlign::kLeft, ZxMode::kSub);
    if (streak > 0) snprintf(value, sizeof(value), "%d 天", streak);
    else snprintf(value, sizeof(value), "-");
    ZxText(c, ZxFont::k16, 380, value_top[0], value, ZxAlign::kRight, ZxMode::kInk);

    ZxText(c, ZxFont::k12, label_x, label_top[1], "28 日均", ZxAlign::kLeft, ZxMode::kSub);
    if (d->recent_count > 0) FmtTokens(avg_t, value, sizeof(value));
    else snprintf(value, sizeof(value), "-");
    ZxText(c, ZxFont::k16, 380, value_top[1], value, ZxAlign::kRight, ZxMode::kInk);

    ZxText(c, ZxFont::k12, label_x, label_top[2], "单日最高", ZxAlign::kLeft, ZxMode::kSub);
    if (max_c > 0) snprintf(value, sizeof(value), "\xc2\xa5%.1f", max_c);
    else snprintf(value, sizeof(value), "-");
    ZxText(c, ZxFont::k16, 380, value_top[2], value, ZxAlign::kRight, ZxMode::kInk);

    DrawDottedRule(c, 248);

    char forecast_text[24];
    FmtMoneyGrouped(forecast, forecast_text, sizeof(forecast_text));
    char badge[64];
    snprintf(badge, sizeof(badge), "预计 %s", forecast_text);
    const int badge_w = ZxTextWidth(ZxFont::k12, badge) + 20;
    ZxFillRoundRectLevel(c, 20, 261, badge_w, 20, 4, 0);
    ZxText(c, ZxFont::k12, 20 + badge_w / 2, 265, badge, ZxAlign::kCenter, ZxMode::kPaper);

    const double saved =
        d->month_total > 0 ? d->month_cost * d->month_cache / d->month_total * 0.85 : 0;
    char saved_text[24];
    FmtMoneyDec(saved, saved_text, sizeof(saved_text), 0);
    char right_line[96];
    if (budget > 0) {
        const double remain = budget - forecast;
        char remain_text[24];
        if (remain >= 0) {
            FmtMoneyGrouped(remain, remain_text, sizeof(remain_text));
            snprintf(right_line, sizeof(right_line), "较预算余 %s \xc2\xb7 缓存省 %s", remain_text,
                     saved_text);
        } else {
            FmtMoneyGrouped(-remain, remain_text, sizeof(remain_text));
            snprintf(right_line, sizeof(right_line), "较预算超 %s \xc2\xb7 缓存省 %s", remain_text,
                     saved_text);
        }
    } else {
        snprintf(right_line, sizeof(right_line), "缓存省 %s", saved_text);
    }
    char fitted[96];
    FitText(ZxFont::k12, right_line, 380 - (20 + badge_w + 8), fitted, sizeof(fitted));
    ZxText(c, ZxFont::k12, 380, 265, fitted, ZxAlign::kRight, ZxMode::kInk);

    DrawSidePills(c);
}
void SettingsApp(ZectrixCanvas* c, const AppState& st, const UiEnv& env) {
    constexpr int kRowsPerPage = 5;
    constexpr int kRowCount = 7;
    const int page_count = (kRowCount + kRowsPerPage - 1) / kRowsPerPage;
    const int page = st.set_cursor / kRowsPerPage;
    const int first = page * kRowsPerPage;
    const int rows = std::min(kRowsPerPage, kRowCount - first);

    ZxText(c, ZxFont::k16, 20, 7, "系统设置", ZxAlign::kLeft, ZxMode::kInk);
    char pager[16];
    snprintf(pager, sizeof(pager), "%d/%d", page + 1, page_count);
    ZxText(c, ZxFont::k12, 92, 10, pager, ZxAlign::kLeft, ZxMode::kSub);
    ZxText(c, ZxFont::k12, 380, 10, "长按返回看板", ZxAlign::kRight, ZxMode::kSub);
    c->FillRectLevel(20, 32, 360, 2, 0);

    // 右侧页位：沿用看板的竖条槽位，1bpp 下用长短区分当前页/其他页
    for (int i = 0; i < page_count; ++i) {
        const int slot_y = 130 + i * 22;
        if (i == page) ZxFillRoundRectLevel(c, 390, slot_y, 3, 18, 2, 0);
        else ZxFillRoundRectLevel(c, 390, slot_y + 6, 3, 6, 1, 0);
    }

    // 每页最多 5 行：行高 44、节距 50，顶部对齐；翻页不拉高行
    constexpr int kRowTop = 39;
    constexpr int kRowPitch = 50;
    constexpr int kRowH = 44;
    const char* labels[kRowCount] = {"刷新频率", "月度预算", "Wi-Fi 网络", "刷新模式",
                                     "深色模式", "关于设备", "电源"};
    char values[kRowCount][48] = {};
    snprintf(values[0], sizeof(values[0]), "%d 分钟", st.sync_min);
    const double budget = env.data != nullptr ? env.data->month_budget : 0;
    if (budget > 0) FmtMoneyGrouped(budget, values[1], sizeof(values[1]));
    else snprintf(values[1], sizeof(values[1]), "未设置");
    snprintf(values[2], sizeof(values[2]), "%s", env.ssid[0] != 0 ? env.ssid : "未配置");
    snprintf(values[3], sizeof(values[3]), "%s",
             st.partial_refresh ? "局刷优先" : "整屏全刷");
    snprintf(values[4], sizeof(values[4]), "%s", st.dark_skin ? "开启" : "关闭");
    snprintf(values[5], sizeof(values[5]), "NOTE 4 \xc2\xb7 %s",
             env.version != nullptr && env.version[0] != 0 ? env.version : "v0.1");
    snprintf(values[6], sizeof(values[6]), "重启 / 关机");

    for (int j = 0; j < rows; ++j) {
        const int i = first + j;
        const int top = kRowTop + j * kRowPitch;
        const bool on = i == st.set_cursor;
        if (on) ZxFillRoundRectLevel(c, 20, top, 360, kRowH, 4, 0);
        const ZxMode label_mode = on ? ZxMode::kPaper : ZxMode::kInk;
        const ZxMode value_mode = on ? ZxMode::kPaper : ZxMode::kSub;
        ZxText(c, ZxFont::k16, 34, top + 14, labels[i], ZxAlign::kLeft, label_mode);
        if (i == 5) {
            ZxText(c, ZxFont::k12, 366, top + 16, values[i], ZxAlign::kRight, value_mode);
        } else {
            char fitted[48];
            FitText(ZxFont::k16, values[i], 260, fitted, sizeof(fitted));
            ZxText(c, ZxFont::k16, 356, top + 14, fitted, ZxAlign::kRight, value_mode);
            Chevron(c, 363, top + 19, false, value_mode);
        }
        if (j + 1 < rows) {
            const int divider_y = top + kRowH + 2;
            for (int x = 20; x < 380; x += 4) c->FillRectLevel(x, divider_y, 1, 1, 0);
        }
    }
}
/** 「＋」不在点阵字库里（画出来是一块乱码），手画一个 9×9 的加号 */
void PlusIcon(ZectrixCanvas* c, int x, int y, bool black) {
    c->FillRect(x, y + 4, 9, 1, black);
    c->FillRect(x + 4, y, 1, 9, black);
}

/**
 * Wi-Fi 管理：已保存的几组 + 最后一行的「添加新网络」。
 * 圆钮打一条的操作菜单（连接 / 删除），不再用「长按删除」这种藏起来的手势。
 */
void WifiListApp(ZectrixCanvas* c, const AppState& st, const UiEnv& env) {
    ZxText(c, ZxFont::k16, 20, 7, "Wi-Fi 网络", ZxAlign::kLeft, ZxMode::kInk);
    ZxText(c, ZxFont::k12, 380, 10, "长按返回设置", ZxAlign::kRight, ZxMode::kSub);
    c->FillRectLevel(20, 32, 360, 2, 0);

    const int rows = st.wifi_count + 1;
    for (int i = 0; i < rows; ++i) {
        const int base = 68 + i * 32;
        const bool on = i == st.wifi_cursor;
        if (on) ZxFillRoundRectLevel(c, 20, base - 21, 360, 28, 3, 0);
        const ZxMode mode = on ? ZxMode::kPaper : ZxMode::kInk;
        if (i == st.wifi_count) {
            int ink_top = 0;
            int ink_bottom = 0;
            ZxTextInkBox(ZxFont::k16, "添加新网络", &ink_top, &ink_bottom);
            PlusIcon(c, 34, base - 14 + (ink_top + ink_bottom) / 2 - 4, !on);
            ZxText(c, ZxFont::k16, 50, base - 14, "添加新网络", ZxAlign::kLeft, mode);
            continue;
        }
        char name[40] = {};
        FitText(ZxFont::k16, st.wifi_ssid[i], 250, name, sizeof(name));
        ZxText(c, ZxFont::k16, 34, base - 14, name, ZxAlign::kLeft, mode);
        if (env.ssid[0] != 0 && strcmp(env.ssid, st.wifi_ssid[i]) == 0) {
            ZxText(c, ZxFont::k12, 366, base - 11, env.wifi ? "当前" : "上次", ZxAlign::kRight,
                   on ? ZxMode::kPaper : ZxMode::kSub);
        }
    }
    if (st.wifi_count == 0) {
        ZxText(c, ZxFont::k16, W / 2, 120, "还没有保存的网络", ZxAlign::kCenter, ZxMode::kInk);
    }

    if (st.wifi_menu_sel >= 0) {
        const char* items[2] = {"连接", "删除"};
        constexpr int kMenuW = 104;
        constexpr int kMenuH = 68;
        const int kMenuX = 380 - kMenuW;
        const int row_base = 68 + st.wifi_cursor * 32;
        int kMenuY = row_base + 8;
        if (kMenuY + kMenuH > 288) kMenuY = row_base - 21 - kMenuH - 4;
        ZxFillRoundRectLevel(c, kMenuX, kMenuY, kMenuW, kMenuH, 4, 15);
        c->FillRectLevel(kMenuX, kMenuY, kMenuW, 1, 0);
        c->FillRectLevel(kMenuX, kMenuY + kMenuH - 1, kMenuW, 1, 0);
        c->FillRectLevel(kMenuX, kMenuY, 1, kMenuH, 0);
        c->FillRectLevel(kMenuX + kMenuW - 1, kMenuY, 1, kMenuH, 0);
        for (int i = 0; i < 2; ++i) {
            const int y = kMenuY + 12 + i * 28;
            if (i == st.wifi_menu_sel) {
                ZxFillRoundRectLevel(c, kMenuX + 6, y - 4, kMenuW - 12, 24, 3, 0);
            }
            ZxText(c, ZxFont::k16, kMenuX + 18, y, items[i], ZxAlign::kLeft,
                   i == st.wifi_menu_sel ? ZxMode::kPaper : ZxMode::kInk);
        }
    }
}
void BlitMaskInk(ZectrixCanvas* c, int x, int y, int w, int h, const uint8_t* bits,
                 bool white) {
    const int row_bytes = (w + 7) / 8;
    for (int row = 0; row < h; ++row) {
        const uint8_t* line = bits + row * row_bytes;
        for (int col = 0; col < w; ++col) {
            if ((line[col >> 3] & (0x80 >> (col & 7))) != 0) {
                c->PixelLevel(x + col, y + row, white ? 15 : 0);
            }
        }
    }
}

void DrawBatteryIcon(ZectrixCanvas* c, int x, int y, const UiEnv& env) {
    BlitMaskInk(c, x, y, 25, 13, zx_menu_masks::kMaskBattery, false);
    const bool plugged = env.charging || env.power_present;
    if (plugged) {
        if (env.charge_full) {
            c->FillRect(x + 2, y + 2, 17, 8, true);
        } else {
            BlitMaskInk(c, x + 7, y + 2, 7, 8, zx_menu_masks::kMaskBolt, false);
        }
        return;
    }
    if (!env.battery_valid || !env.battery_known) return;
    const int pct = std::max(0, std::min(100, env.battery));
    const int fill_w = (17 * pct + 50) / 100;
    if (fill_w > 0) c->FillRect(x + 2, y + 2, fill_w, 8, true);
}

void Drawer(ZectrixCanvas* c, const AppState& st, const UiEnv& env) {
    // 覆盖右侧区域；左缘从 8 的倍数（x=232）开始铺白，避免局刷窗口夹到底下的灰像素
    c->FillRectLevel(232, 0, W - 232, H, 15);
    c->FillRectLevel(236, 0, 2, H, 0);

    const bool online = env.wifi && env.net_ok;
    BlitMaskInk(c, 249, 10, 22, 14,
                online ? zx_menu_masks::kMaskWifi : zx_menu_masks::kMaskWifiOff, false);
    DrawBatteryIcon(c, 364, 11, env);

    // 点线分隔
    for (int x = 248; x < 388; x += 4) {
        c->FillRectLevel(x, 34, 1, 1, 0);
    }

    for (int i = 0; i < 2; ++i) {
        const int card_y = 42 + i * 46;
        const bool on = i == st.cursor;
        if (on) {
            c->FillRect(248, card_y, 140, 40, true);
        }
        if (i == 0) {
            const uint8_t level = on ? 15 : 0;
            ZxFillRoundRectLevel(c, 260, card_y + 22, 4, 7, 2, level);
            ZxFillRoundRectLevel(c, 266, card_y + 11, 4, 18, 2, level);
            ZxFillRoundRectLevel(c, 272, card_y + 16, 4, 13, 2, level);
        } else {
            BlitMaskInk(c, 258, card_y + 10, 20, 20, zx_menu_masks::kMaskGear, on);
        }
        ZxText(c, ZxFont::k16, 293, card_y + 12, i == 0 ? "Token 看板" : "系统设置",
               ZxAlign::kLeft, on ? ZxMode::kPaper : ZxMode::kInk);
    }
}
void TipBar(ZectrixCanvas* c, const char* text) {
    if (text == nullptr) return;
    constexpr int kH = 26;
    const int w = ZxTextWidth(ZxFont::k16, text) + 26;
    const int x = (W - w) / 2;
    const int y = H - 62;
    ZxFillRoundRect(c, x, y, w, kH, 13, true);
    ZxText(c, ZxFont::k16, x + 13, y + 5, text, ZxAlign::kLeft, ZxMode::kPaper);
}


}  // namespace

// 一个 App 里的页。以后加功能就在这里加一行，按键和指示点会自动跟着走。
const UiTab kUiTabs[] = {
    {"今日用量", true},
    {"本月用量", true},
    {"模型与设备", true},
};
const int kUiTabCount = static_cast<int>(sizeof(kUiTabs) / sizeof(kUiTabs[0]));

static void UiDrawRaw(ZectrixCanvas* canvas, const AppState& st, const UiEnv& env) {
    canvas->Clear(true);

    switch (st.view) {
        case AppState::View::kBoot:
            BootScreen(canvas, env);
            return;
        case AppState::View::kProv:
            ProvScreen(canvas, env, st);
            return;
        case AppState::View::kConnecting:
            ConnectingScreen(canvas, env, env.ssid);
            return;
        case AppState::View::kFailed:
            FailedScreen(canvas, env, env.ssid);
            return;
        case AppState::View::kOff:
            ShutdownScreen(canvas);
            return;
        case AppState::View::kApp:
            break;
    }

    if (st.layer == AppState::Layer::kWifiList) {
        WifiListApp(canvas, st, env);
    } else if (st.layer == AppState::Layer::kDetail) {
        // 用量 App 的明细、设置里的「关于设备」都走这一层
        DetailApp(canvas, st, env);
    } else if (st.app == 1) {
        SettingsApp(canvas, st, env);
    } else if (st.tab == 0) {
        // 首页自带的两个反白分区条已经说明了结构，不再另起一行页标题
        BoardApp(canvas, st, env);
    } else if (st.tab == 2) {
        DistApp(canvas, env);
    } else if (st.tab == 1) {
        // V2 版式自带两个反白分区条，不再另起一行页标题
        MonthApp(canvas, env);
    } else {
        PageTitle(canvas, st);
        PlaceholderApp(canvas);
    }

    const char* mid = nullptr;
    if (st.layer == AppState::Layer::kDetail) {
        if (st.detail_style == 1) mid = "构成详情";
        else if (st.detail_style == 2) mid = "逐日账单";
        else if (st.detail_style == 3) mid = "成本真相";
    }
    // 三张主页面、下探页和设置应用的所有层级都自带新顶栏，不再叠加旧状态栏
    (void)mid;
    TipBar(canvas, st.tip);
    if (st.drawer) Drawer(canvas, st, env);
}

void UiDraw(ZectrixCanvas* canvas, const AppState& st, const UiEnv& env) {
    UiDrawRaw(canvas, st, env);
    // 二维码配网页保持白底（扫码器需要高对比），关机画面保持设计稿浅色；
    // 其余界面统一在绘制完成后整幅反相，暗黑皮肤无需逐页改色。
    if (st.dark_skin && st.view != AppState::View::kProv &&
        st.view != AppState::View::kOff) {
        canvas->Invert();
    }
}
