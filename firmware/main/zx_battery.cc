#include "zx_battery.h"

#include <algorithm>
#include <cstring>

#include "esp_log.h"
#include "nvs.h"

namespace {

constexpr const char* kTag = "zxbatt";
constexpr const char* kNamespace = "zxbatt";
constexpr const char* kKey = "log";
constexpr const char* kSleepKey = "slp";
constexpr const char* kChargeKey = "chg0";

// 30 分钟一条 × 48 条 = 24 小时。只留一天，够回答「昨晚掉了多少」。
constexpr int kMaxPoints = 48;
constexpr uint32_t kLogIntervalSec = 30u * 60u;

struct Point {
    uint32_t epoch;  // 秒；0 = 未知
    uint16_t mv;
    uint8_t percent;
    uint8_t flags;  // bit0 插电，bit1 正在充，bit2 已充满
};

struct LogBlob {
    uint16_t count = 0;
    uint16_t next = 0;  // 环形缓冲区下一个写入位置
    Point pts[kMaxPoints] = {};
};

LogBlob g_log;
uint32_t g_last_epoch = 0;
int g_last_flags = -1;
// 刚拔电时电量还没量出来（插着电算不了），等第一次量到再补记这条事件
bool g_pending_unplug = false;

int IndexOf(int i) {
    if (g_log.count == 0) return 0;
    return (g_log.next + kMaxPoints - g_log.count + i) % kMaxPoints;
}

void Save() {
    nvs_handle_t h = 0;
    if (nvs_open(kNamespace, NVS_READWRITE, &h) != ESP_OK) return;
    const esp_err_t err = nvs_set_blob(h, kKey, &g_log, sizeof(g_log));
    if (err == ESP_OK) nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) ESP_LOGW(kTag, "电池记录写入失败：%s", esp_err_to_name(err));
}

void Append(uint32_t epoch, const ZxPowerView& power, int flags) {
    Point& p = g_log.pts[g_log.next];
    p.epoch = epoch;
    p.mv = power.mv;
    p.percent = static_cast<uint8_t>(power.percent >= 0 ? power.percent : 0);
    p.flags = static_cast<uint8_t>(flags);
    g_log.next = static_cast<uint16_t>((g_log.next + 1) % kMaxPoints);
    if (g_log.count < kMaxPoints) ++g_log.count;
    g_last_epoch = epoch;
    g_last_flags = flags;
    Save();
}

int FlagsOf(const ZxPowerView& power) {
    return (power.plugged ? 1 : 0) | (power.charging ? 2 : 0) | (power.full ? 4 : 0);
}

}  // namespace

void ZxBatterySaveSleep(int percent, int window_min) {
    nvs_handle_t h = 0;
    if (nvs_open(kNamespace, NVS_READWRITE, &h) != ESP_OK) return;
    const uint16_t packed = static_cast<uint16_t>((std::clamp(percent, 0, 100) & 0x7F) |
                                                  ((std::clamp(window_min, 0, 500) & 0x1FF) << 7));
    if (nvs_set_u16(h, kSleepKey, packed) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

void ZxBatteryLoadSleep(int* percent, int* window_min) {
    if (percent != nullptr) *percent = -1;
    if (window_min != nullptr) *window_min = 0;
    nvs_handle_t h = 0;
    if (nvs_open(kNamespace, NVS_READONLY, &h) != ESP_OK) return;
    uint16_t packed = 0;
    const esp_err_t err = nvs_get_u16(h, kSleepKey, &packed);
    nvs_close(h);
    if (err != ESP_OK) return;
    if (percent != nullptr) *percent = packed & 0x7F;
    if (window_min != nullptr) *window_min = (packed >> 7) & 0x1FF;
}

void ZxBatterySaveChargeStart(uint32_t epoch) {
    nvs_handle_t h = 0;
    if (nvs_open(kNamespace, NVS_READWRITE, &h) != ESP_OK) return;
    esp_err_t err;
    if (epoch == 0) {
        err = nvs_erase_key(h, kChargeKey);
        if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    } else {
        err = nvs_set_u32(h, kChargeKey, epoch);
    }
    if (err == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

uint32_t ZxBatteryLoadChargeStart() {
    nvs_handle_t h = 0;
    if (nvs_open(kNamespace, NVS_READONLY, &h) != ESP_OK) return 0;
    uint32_t epoch = 0;
    const esp_err_t err = nvs_get_u32(h, kChargeKey, &epoch);
    nvs_close(h);
    if (err != ESP_OK || epoch < 1700000000u) return 0;
    return epoch;
}

void ZxBatteryLogInit() {
    nvs_handle_t h = 0;
    if (nvs_open(kNamespace, NVS_READONLY, &h) != ESP_OK) return;
    LogBlob blob;
    size_t len = sizeof(blob);
    const esp_err_t err = nvs_get_blob(h, kKey, &blob, &len);
    nvs_close(h);
    if (err != ESP_OK || len != sizeof(blob) || blob.count > kMaxPoints ||
        blob.next >= kMaxPoints) {
        return;
    }
    g_log = blob;
    // 从最后一条恢复节流状态：重启后不会马上重复写一条
    if (g_log.count > 0) {
        const Point& last = g_log.pts[IndexOf(g_log.count - 1)];
        g_last_epoch = last.epoch;
        g_last_flags = last.flags;
    }
    ESP_LOGI(kTag, "电池记录 %d 条（最多 24 小时）", g_log.count);
}

void ZxBatteryLogTick(uint32_t now_epoch, const ZxPowerView& power) {
    // 时间没同步就无从算「掉了多少」，先不记（RTC 正常时离线也有时间）
    if (now_epoch < 1700000000u) return;
    if (now_epoch + 60u < g_last_epoch) {
        // 时间被往回拨过：把记录作废，免得算出负的小时数
        g_log = LogBlob{};
        g_last_epoch = 0;
        g_last_flags = -1;
    }

    const int flags = FlagsOf(power);
    const bool plugged = (flags & 1) != 0;
    const bool transition = g_last_flags >= 0 && ((flags ^ g_last_flags) & 1) != 0;
    if (transition) {
        // 先把状态切换消费掉：否则每 2 秒都会重新判定成「刚切换」
        g_last_flags = flags;
        if (!plugged && power.percent < 0) {
            // 刚拔电、电量还没量出来：等下一次带着可信电量再记，
            // 不能把 0% 当成「拔电时是 0%」写进历史。
            g_pending_unplug = true;
            return;
        }
        Append(now_epoch, power, flags);
        g_pending_unplug = false;
        return;
    }
    if (g_pending_unplug && !plugged && power.percent >= 0) {
        Append(now_epoch, power, flags);
        g_pending_unplug = false;
        return;
    }

    const bool due = g_last_epoch == 0 || now_epoch - g_last_epoch >= kLogIntervalSec;
    if (!due) return;
    // 正在充电时电压被抬高，记下来的「百分比」是假的：只在拔电、电量可信时记数值。
    if (power.percent < 0) return;

    Append(now_epoch, power, flags);
}

ZxBatterySummary ZxBatteryLogSummary(uint32_t now_epoch, const ZxPowerView& power) {
    ZxBatterySummary out;
    out.time_valid = now_epoch >= 1700000000u;
    out.samples = g_log.count;
    out.has_log = g_log.count > 0;
    if (!out.time_valid) return out;

    // 24 小时窗口内的放电点：算最低/最高，顺便找最后一次「拔电」
    const uint32_t since = now_epoch > 86400u ? now_epoch - 86400u : 0;
    bool have_range = false;
    int prev_flags = -1;
    for (int i = 0; i < g_log.count; ++i) {
        const Point& p = g_log.pts[IndexOf(i)];
        if (p.epoch > now_epoch + 60u) continue;
        const bool plugged = (p.flags & 1) != 0;
        // percent == 0 表示当时还不知道电量（比如开机就插着电），不能当事件用
        if (prev_flags >= 0 && (prev_flags & 1) != 0 && !plugged && p.percent > 0) {
            out.has_unplug = true;
            out.unplug_epoch = p.epoch;
            out.unplug_percent = p.percent;
        }
        prev_flags = p.flags;

        if (plugged || p.epoch < since || p.percent == 0) continue;
        if (!have_range) {
            out.min_percent = out.max_percent = p.percent;
            have_range = true;
        } else {
            if (p.percent < out.min_percent) out.min_percent = p.percent;
            if (p.percent > out.max_percent) out.max_percent = p.percent;
        }
    }

    // 当前读数也算进区间（拔电时才可信）
    if (!power.plugged && power.percent >= 0) {
        if (!have_range) {
            out.min_percent = out.max_percent = power.percent;
            have_range = true;
        } else {
            if (power.percent < out.min_percent) out.min_percent = power.percent;
            if (power.percent > out.max_percent) out.max_percent = power.percent;
        }
    }
    out.has_log = have_range;

    if (out.has_unplug && out.unplug_epoch <= now_epoch && power.percent >= 0 &&
        !power.plugged) {
        out.hours_since_unplug = static_cast<double>(now_epoch - out.unplug_epoch) / 3600.0;
        // 修正：拔电时记的是「插电前最后一次可信值」，现在的值可能略高/略低，
        // 掉电只按正数报，回升就写 0，避免出现「掉了 -2%」这种怪话。
        const int drop = out.unplug_percent - power.percent;
        out.drop_since_unplug = drop > 0 ? drop : 0;
        if (out.hours_since_unplug >= 0.25) {
            out.percent_per_hour = out.drop_since_unplug / out.hours_since_unplug;
        }
    }
    return out;
}