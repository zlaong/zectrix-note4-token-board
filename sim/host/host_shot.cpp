/**
 * 主机端界面截图：把 ui.cc 里的版式在 Mac 上渲染成图片，不用刷机。
 *
 *   python3 sim/host/gen_snapshot.py /tmp/device.json sim/host/host_snapshot.h
 *   clang++ ... sim/host/host_shot.cpp  → ./host_shot
 *   python3 sim/host/pnm2png.py
 *
 * 为什么值得单独做：改 1 像素的位移如果要「改代码 → 刷机 30 秒 → 拍照」，
 * 一天只能试几次；在主机上渲染一次 20 毫秒，还能一屏一屏对齐着看。
 * 渲染用的是和固件同一份 ui.cc / zx_draw.cc / 字模，像素级一致。
 *
 * 每个界面出两张图：
 *   <名字>.pgm     灰阶（看板页才有灰，其它页是白底）
 *   <名字>.bw.pgm  1bpp（电子墨水屏真机上看到的样子）
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "lvgl.h"
#include "host_snapshot.h"
#include "ui.h"

extern "C" {
extern const lv_font_t SourceHanSansSC_Regular_slim;
const lv_font_t SourceHanSansSC_Regular_slim = {};
}

bool lv_font_get_glyph_dsc(const lv_font_t*, lv_font_glyph_dsc_t*, uint32_t, uint32_t) {
    return false;  // 主机端没有原厂兜底字库：缺字就空着，正好能暴露漏字
}

namespace {

uint8_t g_gray[ZECTRIX_EPD_4BPP_FRAME_BYTES];

/** 灰阶缓冲 → PGM（灰度图）。0=黑，15=纸白 */
void WritePgmGray(const char* path) {
    FILE* f = fopen(path, "wb");
    if (f == nullptr) {
        perror(path);
        return;
    }
    fprintf(f, "P5\n%d %d\n255\n", ZectrixCanvas::kWidth, ZectrixCanvas::kHeight);
    for (int y = 0; y < ZectrixCanvas::kHeight; ++y) {
        for (int x = 0; x < ZectrixCanvas::kWidth; ++x) {
            const uint8_t pair = g_gray[y * (ZectrixCanvas::kWidth / 2) + x / 2];
            const uint8_t level = (x & 1) ? pair & 0x0F : pair >> 4;
            const uint8_t v = static_cast<uint8_t>(level * 17);  // 0=黑 15=纸白
            fputc(v, f);
        }
    }
    fclose(f);
}

/** 1bpp 缓冲 → PGM：给不走灰阶的页面用，顺便对照「黑白下长什么样」 */
void WritePgmInk(const char* path, const ZectrixCanvas& c) {
    FILE* f = fopen(path, "wb");
    if (f == nullptr) {
        perror(path);
        return;
    }
    fprintf(f, "P5\n%d %d\n255\n", ZectrixCanvas::kWidth, ZectrixCanvas::kHeight);
    for (int y = 0; y < ZectrixCanvas::kHeight; ++y) {
        for (int x = 0; x < ZectrixCanvas::kWidth; ++x) {
            const uint8_t b = c.data()[y * ZectrixCanvas::kStride + (x >> 3)];
            fputc((b & (0x80 >> (x & 7))) != 0 ? 255 : 0, f);
        }
    }
    fclose(f);
}

}  // namespace

int main(int argc, char** argv) {
    const char* out_dir = argc > 1 ? argv[1] : "sim/host/out";

    ZxSnapshot snap;
    FillSnapshot(&snap);

    UiEnv env;
    env.data = &snap;
    env.wifi = true;
    env.net_ok = true;
    env.battery = 86;
    env.battery_valid = true;
    env.battery_known = true;
    env.battery_mv = 3990;
    env.power_present = false;
    env.ssid = "home-wifi";
    env.now.tm_year = 126;
    env.now.tm_mon = 10;
    env.now.tm_mday = 20;
    env.now.tm_wday = 5;
    env.now.tm_hour = 17;
    env.now.tm_min = 20;
    env.time_valid = true;
    env.version = "2b7d656";

    // 一屏一屏地过：名字（也是文件名） + 状态 + 环境；同时输出一套暗黑（-dark）预览
    const auto render_one = [&](const char* name, const AppState& st, const UiEnv& e) {
        ZectrixCanvas canvas;
        canvas.SetGrayBuffer(g_gray);
        canvas.Clear(true);
        UiDraw(&canvas, st, e);

        char path[256];
        snprintf(path, sizeof(path), "%s/%s.pgm", out_dir, name);
        WritePgmGray(path);
        snprintf(path, sizeof(path), "%s/%s.bw.pgm", out_dir, name);
        WritePgmInk(path, canvas);
        printf("✓ %s\n", name);
    };
    const auto render = [&](const char* name, const AppState& st, const UiEnv& e) {
        render_one(name, st, e);
        char dark_name[128];
        snprintf(dark_name, sizeof(dark_name), "%s-dark", name);
        AppState dark = st;
        dark.dark_skin = true;
        render_one(dark_name, dark, e);
    };

    // ---------- 开机 / 看板三页 / 三个明细 ----------
    {
        AppState boot;
        boot.view = AppState::View::kBoot;
        render("01-boot", boot, env);
    }

    const struct {
        const char* name;
        int tab;
        int detail_style;  // 0 = 一级页
    } pages[] = {
        {"02-today", 0, 0},
        {"03-today-detail", 0, 1},
        {"04-month", 1, 0},
        {"05-month-detail", 1, 2},
        {"06-models", 2, 0},
        {"07-models-detail", 2, 3},
    };
    for (const auto& p : pages) {
        AppState st;
        st.view = AppState::View::kApp;
        st.tab = p.tab;
        st.layer = p.detail_style == 0 ? AppState::Layer::kPage : AppState::Layer::kDetail;
        st.detail_style = p.detail_style;
        render(p.name, st, env);
    }

    // ---------- 设置 / Wi-Fi 管理 / 菜单 / 抽屉 ----------
    {
        AppState set;
        set.view = AppState::View::kApp;
        set.app = 1;
        set.set_cursor = 0;
        render("08-settings", set, env);

        AppState set2 = set;
        set2.set_cursor = 5;
        render("08b-settings-page2", set2, env);

        const char* ssids[3] = {"home-wifi", "Studio-WiFi", "ZECTRIX-OFFICE"};
        AppState list = set;
        list.layer = AppState::Layer::kWifiList;
        list.wifi_count = 3;
        for (int i = 0; i < 3; ++i) {
            snprintf(list.wifi_ssid[i], sizeof(list.wifi_ssid[i]), "%s", ssids[i]);
        }
        render("09-wifi-list", list, env);

        AppState menu = list;
        menu.wifi_cursor = 1;
        menu.wifi_menu_sel = 1;
        render("10-wifi-menu", menu, env);

        AppState drawer;
        drawer.view = AppState::View::kApp;
        drawer.drawer = true;
        drawer.cursor = 0;
        render("11-drawer", drawer, env);

        AppState tip;
        tip.view = AppState::View::kApp;
        tip.tip = "已连接";
        render("12-tip", tip, env);

        AppState about;
        about.view = AppState::View::kApp;
        about.app = 1;
        about.layer = AppState::Layer::kDetail;
        snprintf(about.detail_title, sizeof(about.detail_title), "关于设备");
        const char* labels[6] = {"固件", "屏幕", "电量", "Wi-Fi", "内存", "设备"};
        const char* values[6] = {"2b7d656", "400 x 300 1bpp", "86% · 3.99V", "已连接",
                                 "118K 低 96K", "zectrix-note4"};
        for (int i = 0; i < 6; ++i) {
            snprintf(about.detail_label[i], sizeof(about.detail_label[i]), "%s", labels[i]);
            snprintf(about.detail_value[i], sizeof(about.detail_value[i]), "%s", values[i]);
        }
        about.detail_count = 6;
        render("13-about", about, env);

        // 电池页：最近 24 小时的掉电账
        AppState batt;
        batt.view = AppState::View::kApp;
        batt.app = 1;
        batt.layer = AppState::Layer::kDetail;
        snprintf(batt.detail_title, sizeof(batt.detail_title), "电池");
        const char* batt_labels[6] = {"当前", "上次拔电", "之后", "平均", "24h 区间", "低功耗"};
        const char* batt_values[6] = {"86% · 3.99V", "11/21 22:10 · 88%", "14 小时 20 分 · 掉 2%",
                                      "0.1% / 小时", "84% ~ 88%", "已睡 97% · 醒 3%"};
        for (int i = 0; i < 6; ++i) {
            snprintf(batt.detail_label[i], sizeof(batt.detail_label[i]), "%s", batt_labels[i]);
            snprintf(batt.detail_value[i], sizeof(batt.detail_value[i]), "%s", batt_values[i]);
        }
        batt.detail_count = 6;
        render("19-battery", batt, env);

        AppState power;
        power.view = AppState::View::kApp;
        power.app = 1;
        power.layer = AppState::Layer::kDetail;
        snprintf(power.detail_title, sizeof(power.detail_title), "电源");
        power.power_cursor = 0;
        render("20-power", power, env);

        AppState off;
        off.view = AppState::View::kOff;
        render("21-shutdown", off, env);
    }

    // ---------- 离线：断网也照样看缓存，图标改成划掉的 Wi-Fi ----------
    {
        UiEnv offline = env;
        offline.wifi = false;
        offline.net_ok = false;

        AppState st;
        st.view = AppState::View::kApp;
        render("14-offline", st, offline);
    }

    // ---------- 配网链路：二维码 / 连接中 / 连不上 ----------
    {
        AppState prov;
        prov.view = AppState::View::kProv;
        UiEnv prov_env = env;
        prov_env.ap_ssid = "ZECTRIX-1A2B";
        prov_env.wifi = false;
        prov_env.net_ok = false;
        render("15-prov", prov, prov_env);

        AppState prov_failed = prov;
        prov_failed.prov_failed = true;
        UiEnv prov_fail_env = prov_env;
        prov_fail_env.net_hint = "密码不对，请重新输入";
        render("16-prov-failed", prov_failed, prov_fail_env);

        AppState connecting;
        connecting.view = AppState::View::kConnecting;
        UiEnv connect_env = env;
        connect_env.ssid = "home-wifi";
        connect_env.connect_seconds = 4;
        connect_env.connect_timeout = 15;
        render("17-connecting", connecting, connect_env);

        AppState failed;
        failed.view = AppState::View::kFailed;
        UiEnv fail_env = env;
        fail_env.ssid = "home-wifi";
        fail_env.wifi = false;
        fail_env.net_ok = false;
        fail_env.net_hint = "密码不对，请重新输入";
        render("18-failed", failed, fail_env);
    }

    return 0;
}