#ifndef ZX_BATTERY_H_
#define ZX_BATTERY_H_

#include <cstdint>

/** 当前电源状态：给电量日志和「电池」页面共用 */
struct ZxPowerView {
    uint16_t mv = 0;
    int percent = -1;  // -1 = 还没有可信百分比（开机就插着电）
    bool charging = false;
    bool full = false;
    bool plugged = false;
};

/** 开机调一次：从 NVS 读回最近 24 小时的电池记录 */
void ZxBatteryLogInit();

/**
 * 每 30 分钟记一条，插拔电时立刻记一条（时间没同步就不记）。
 * 只写 NVS 一个几百字节的 blob，一天 48 次，不影响 Flash 寿命。
 */
void ZxBatteryLogTick(uint32_t now_epoch, const ZxPowerView& power);

struct ZxBatterySummary {
    bool time_valid = false;
    bool has_log = false;
    bool has_unplug = false;
    uint32_t unplug_epoch = 0;
    int unplug_percent = 0;
    double hours_since_unplug = 0;
    int drop_since_unplug = 0;
    double percent_per_hour = 0;
    int min_percent = 0;
    int max_percent = 0;
    int samples = 0;
};

/**
 * 把「上次电池供电时的睡眠占比」写进 NVS。
 * 串口在电池供电时是断的（USB 一睡就掉），所以这是事后唯一能拿到的证据。
 * window_min 是这次统计覆盖了多少分钟。
 */
void ZxBatterySaveSleep(int percent, int window_min);
void ZxBatteryLoadSleep(int* percent, int* window_min);

/** 汇总最近 24 小时：拔电后掉了多少、平均每小时掉多少、最低/最高 */
ZxBatterySummary ZxBatteryLogSummary(uint32_t now_epoch, const ZxPowerView& power);

/**
 * 这次「插上电」的时刻（秒）。重启后还能知道已经充了多久；
 * 传 0 表示已经拔电，清掉记录。
 */
void ZxBatterySaveChargeStart(uint32_t epoch);
uint32_t ZxBatteryLoadChargeStart();

#endif  // ZX_BATTERY_H_