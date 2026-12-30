#include "zectrix_board.h"

#include <algorithm>
#include <array>
#include <new>

#include "audio_codec.h"
#include "driver/gpio.h"
#include "hal/gpio_ll.h"
#include "soc/gpio_struct.h"
#include "es8311_audio_codec.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/task.h"
#include "rtc_pcf8563.h"
#include "zectrix_board_config.h"
#include "zectrix_nfc.h"

namespace {

constexpr char kTag[] = "zectrix_board";
// 按键轮询是整机最勤的唤醒源：20ms 一次等于每秒把 CPU 叫醒 50 次。
// 40ms 对手感没有可感知差别（消抖窗口本来就是 40ms），唤醒次数直接减半。
constexpr TickType_t kButtonPoll = pdMS_TO_TICKS(40);
constexpr TickType_t kButtonDebounce = pdMS_TO_TICKS(40);
// 原厂固件用的是乐鑫 iot_button 组件（备份里能看到 iot_button_* 和
// btn_up_long / btn_down_long / btn_confirm_long 事件名），
// 那个组件的长按默认就是 1.5 秒；原厂还给确认键做了二阶长按（long_ext）。
// 这里统一成 1.5 秒，和原厂、和我们自己的确认键一致。
constexpr TickType_t kLongPress = pdMS_TO_TICKS(1500);
// 按键被压住超过这个时间就认为「卡住 / 接触不良」，把 40ms 采样降成 500ms。
constexpr TickType_t kStuckHoldMax = pdMS_TO_TICKS(10000);
constexpr TickType_t kStuckPoll = pdMS_TO_TICKS(500);
constexpr adc_channel_t kBatteryAdcChannel = ADC_CHANNEL_3;

struct ButtonDefinition {
    gpio_num_t gpio;
    ZectrixButton button;
};

constexpr std::array<ButtonDefinition, 3> kButtons = {{
    {ZECTRIX_BUTTON_UP, ZectrixButton::kUp},
    {ZECTRIX_BUTTON_DOWN, ZectrixButton::kDown},
    {ZECTRIX_BUTTON_OK, ZectrixButton::kOk},
}};

TickType_t LongPressTicks(ZectrixButton button) {
    // 上、下、确认都能长按；上键原来没有长按，导致「长按上」只会变成一次点击
    if (button == ZectrixButton::kUp || button == ZectrixButton::kDown ||
        button == ZectrixButton::kOk) {
        return kLongPress;
    }
    return portMAX_DELAY;
}

}  // namespace

namespace {

// 音频电源轨（GPIO42）同时给 ES8311 编解码器和 I2C 上拉供电。
// 以前开机就一直开着，等于让一颗用不到的编解码器整天待机 —— 这是
// 「放着也掉电」最可疑的一笔。改成「按需租赁」：I2C 要访问时抬起来，
// 3 秒没人用就自动放下。
constexpr int64_t kAudioRailLeaseMs = 3000;
int64_t g_audio_rail_deadline_ms = 0;

void AudioRailSet(bool on) {
    gpio_hold_dis(ZECTRIX_AUDIO_POWER);
    gpio_set_level(ZECTRIX_AUDIO_POWER, on ? 1 : 0);
    gpio_hold_en(ZECTRIX_AUDIO_POWER);
}

}  // namespace

extern "C" void BoardI2cForcePowerOn() {
    AudioRailSet(true);
    g_audio_rail_deadline_ms = esp_timer_get_time() / 1000 + kAudioRailLeaseMs;
}

// GPIO 中断服务是全局唯一的，本组件里 board 和 NFC 都要用。
// 谁先装谁置位，后来者直接跳过 —— 否则 IDF 会打一条 E 级「already installed」。
bool g_zectrix_gpio_isr_ready = false;

ZectrixBoard::ZectrixBoard() = default;

ZectrixBoard::~ZectrixBoard() {
    if (button_task_ != nullptr) {
        vTaskDelete(button_task_);
        button_task_ = nullptr;
    }
    audio_.reset();
    nfc_.reset();
    rtc_.reset();
    if (i2c_bus_ != nullptr) {
        i2c_del_master_bus(i2c_bus_);
        i2c_bus_ = nullptr;
    }
    if (adc_cali_ != nullptr) {
        adc_cali_delete_scheme_curve_fitting(adc_cali_);
        adc_cali_ = nullptr;
    }
    if (adc_handle_ != nullptr) {
        adc_oneshot_del_unit(adc_handle_);
        adc_handle_ = nullptr;
    }
    if (button_queue_ != nullptr) {
        vQueueDelete(button_queue_);
        button_queue_ = nullptr;
    }
}

esp_err_t ZectrixBoard::InitPowerAndGpio() {
    gpio_hold_dis(ZECTRIX_VBAT_LATCH);
    gpio_set_level(ZECTRIX_VBAT_LATCH, 1);

    gpio_config_t outputs = {};
    outputs.pin_bit_mask = (1ULL << ZECTRIX_VBAT_LATCH) |
                           (1ULL << ZECTRIX_AUDIO_POWER) |
                           (1ULL << ZECTRIX_POWER_LED);
    outputs.mode = GPIO_MODE_OUTPUT;
    outputs.pull_up_en = GPIO_PULLUP_DISABLE;
    outputs.pull_down_en = GPIO_PULLDOWN_DISABLE;
    outputs.intr_type = GPIO_INTR_DISABLE;
    esp_err_t err = gpio_config(&outputs);
    if (err != ESP_OK) {
        return err;
    }

    gpio_set_level(ZECTRIX_VBAT_LATCH, 1);
    gpio_hold_en(ZECTRIX_VBAT_LATCH);
    SetAudioPower(false);
    SetPowerLed(false);

    gpio_config_t inputs = {};
    inputs.pin_bit_mask = (1ULL << ZECTRIX_BUTTON_UP) |
                          (1ULL << ZECTRIX_BUTTON_DOWN) |
                          (1ULL << ZECTRIX_BUTTON_OK);
    inputs.mode = GPIO_MODE_INPUT;
    inputs.pull_up_en = GPIO_PULLUP_ENABLE;
    inputs.pull_down_en = GPIO_PULLDOWN_DISABLE;
    // 按下是低电平。中断必须用「电平」而不是「下降沿」：
// 轻睡眠的 gpio_wakeup_enable 会把同一个 int_type 寄存器改成电平，
// 用下降沿挂的中断会被它覆盖掉（之前按键全失效就是这么来的）。
    inputs.intr_type = GPIO_INTR_LOW_LEVEL;
    err = gpio_config(&inputs);
    if (err != ESP_OK) {
        return err;
    }

    if (!g_zectrix_gpio_isr_ready) {
        const esp_err_t isr_ret = gpio_install_isr_service(0);
        if (isr_ret == ESP_OK || isr_ret == ESP_ERR_INVALID_STATE) {
            g_zectrix_gpio_isr_ready = true;
        } else {
            ESP_LOGW(kTag, "GPIO ISR 安装失败：%s", esp_err_to_name(isr_ret));
        }
    }
    for (const auto& button : kButtons) {
        const esp_err_t add =
            gpio_isr_handler_add(button.gpio, &ZectrixBoard::ButtonIsrEntry, this);
        if (add != ESP_OK) {
            ESP_LOGW(kTag, "按键 GPIO%d 挂中断失败：%s", button.gpio, esp_err_to_name(add));
        }
    }
    return ESP_OK;
}

esp_err_t ZectrixBoard::InitI2c() {
    i2c_master_bus_config_t config = {};
    config.i2c_port = I2C_NUM_0;
    config.sda_io_num = ZECTRIX_I2C_SDA;
    config.scl_io_num = ZECTRIX_I2C_SCL;
    config.clk_source = I2C_CLK_SRC_DEFAULT;
    config.glitch_ignore_cnt = 7;
    config.intr_priority = 0;
    config.trans_queue_depth = 0;
    config.flags.enable_internal_pullup = 1;
    return i2c_new_master_bus(&config, &i2c_bus_);
}

void ZectrixBoard::InitBatteryAdc() {
    adc_oneshot_unit_init_cfg_t unit_config = {};
    unit_config.unit_id = ADC_UNIT_1;
    if (adc_oneshot_new_unit(&unit_config, &adc_handle_) != ESP_OK) {
        adc_handle_ = nullptr;
        ESP_LOGW(kTag, "battery ADC unit initialization failed");
        return;
    }

    adc_oneshot_chan_cfg_t channel_config = {};
    channel_config.atten = ADC_ATTEN_DB_12;
    channel_config.bitwidth = ADC_BITWIDTH_12;
    if (adc_oneshot_config_channel(adc_handle_, kBatteryAdcChannel,
                                   &channel_config) != ESP_OK) {
        ESP_LOGW(kTag, "battery ADC channel configuration failed");
        return;
    }

    adc_cali_curve_fitting_config_t calibration_config = {};
    calibration_config.unit_id = ADC_UNIT_1;
    calibration_config.atten = ADC_ATTEN_DB_12;
    calibration_config.bitwidth = ADC_BITWIDTH_12;
    if (adc_cali_create_scheme_curve_fitting(&calibration_config,
                                              &adc_cali_) != ESP_OK) {
        adc_cali_ = nullptr;
        ESP_LOGW(kTag, "battery ADC calibration is unavailable");
    }
}

esp_err_t ZectrixBoard::Init() {
    esp_err_t err = InitPowerAndGpio();
    if (err != ESP_OK) {
        return err;
    }

    button_queue_ = xQueueCreate(16, sizeof(ZectrixButtonEvent));
    if (button_queue_ == nullptr) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(ButtonTaskEntry, "zectrix_buttons", 3072, this, 5,
                    &button_task_) != pdPASS) {
        button_task_ = nullptr;
        return ESP_ERR_NO_MEM;
    }

    InitBatteryAdc();
    const int64_t now_ms = esp_timer_get_time() / 1000;
    charge_status_.Init(CHARGE_DETECT_GPIO, CHARGE_FULL_GPIO, now_ms);
    ReadPowerSnapshot();

    err = InitI2c();
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "I2C initialization failed: %s", esp_err_to_name(err));
        return err;
    }

    rtc_ = std::make_unique<RtcPcf8563>(i2c_bus_, ZECTRIX_RTC_ADDR);
    if (!rtc_->Init(ZECTRIX_RTC_INT) ||
        i2c_master_probe(i2c_bus_, ZECTRIX_RTC_ADDR, 200) != ESP_OK) {
        ESP_LOGW(kTag, "RTC is unavailable");
        rtc_.reset();
    }

    nfc_ = std::make_unique<ZectrixNfc>(
        i2c_bus_, ZECTRIX_NFC_ADDR, ZECTRIX_NFC_POWER,
        ZECTRIX_NFC_FD, ZECTRIX_NFC_FD_ACTIVE_LEVEL);
    if (!nfc_->Init()) {
        ESP_LOGW(kTag, "NFC is unavailable");
        nfc_.reset();
    }

    ESP_LOGI(kTag, "board initialized rtc=%d nfc=%d",
             rtc_ != nullptr, nfc_ != nullptr);
    return ESP_OK;
}

void ZectrixBoard::ButtonTaskEntry(void* arg) {
    static_cast<ZectrixBoard*>(arg)->ButtonTask();
}

/**
 * 电平中断：按住期间会一直触发，所以进来第一件事是把「正被按住」那几个脚的
 * 中断关掉（直接写寄存器，ISR 里不能用 gpio_intr_disable 的临界区），
 * 松手后由任务重新打开。判定逻辑仍然全在任务里。
 */
void IRAM_ATTR ZectrixBoard::ButtonIsrEntry(void* arg) {
    auto* self = static_cast<ZectrixBoard*>(arg);
    if (self == nullptr || self->button_task_ == nullptr) {
        return;
    }
    for (const auto& button : kButtons) {
        if (gpio_ll_get_level(&GPIO, button.gpio) == 0) {
            gpio_ll_intr_disable(&GPIO, button.gpio);
        }
    }
    BaseType_t high_task_woken = pdFALSE;
    vTaskNotifyGiveFromISR(self->button_task_, &high_task_woken);
    if (high_task_woken == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

void ZectrixBoard::ButtonTask() {
    std::array<ButtonState, kButtons.size()> states = {};
    const TickType_t start = xTaskGetTickCount();
    for (size_t i = 0; i < kButtons.size(); ++i) {
        const int level = gpio_get_level(kButtons[i].gpio);
        states[i].stable_level = level;
        states[i].sampled_level = level;
        states[i].sampled_at = start;
        states[i].armed = level != 0;
    }

    while (true) {
        // 没键按着就等电平中断来叫；1 秒兜底一次，万一中断失效按键也不会彻底没反应。
        bool active = false;
        for (size_t i = 0; i < kButtons.size(); ++i) {
            if (gpio_get_level(kButtons[i].gpio) == 0) {
                active = true;
            } else {
                // 已经松手：把 ISR 里关掉的中断重新打开
                gpio_intr_enable(kButtons[i].gpio);
            }
        }
        if (!active) {
            ulTaskNotifyTake(pdTRUE, 0);  // 清掉可能积压的通知
            // 兜底 250ms：主循环本来就每 250ms 醒一次，这个节拍不额外增加唤醒；
            // 中断和「睡眠醒来补通知」正常时，按键是立即响应的。
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(250));
        }

        const TickType_t now = xTaskGetTickCount();
        for (size_t i = 0; i < kButtons.size(); ++i) {
            ButtonState& state = states[i];
            const ButtonDefinition& definition = kButtons[i];
            const int sampled = gpio_get_level(definition.gpio);
            if (sampled != state.sampled_level) {
                state.sampled_level = sampled;
                state.sampled_at = now;
            }

            if (sampled != state.stable_level &&
                now - state.sampled_at >= kButtonDebounce) {
                state.stable_level = sampled;
                if (sampled == 0) {
                    if (state.armed) {
                        state.pressed_at = now;
                        state.long_sent = false;
                    }
                } else if (!state.armed) {
                    state.armed = true;
                } else if (!state.long_sent) {
                    // 松手才算是「点击」：按住不放的走下面的长按分支，
                    // 这样长按不会先触发一次点击（之前「长按上」变成翻页就是这个原因）
                    const ZectrixButtonEvent event = {
                        definition.button, ZectrixButtonAction::kClick};
                    xQueueSend(button_queue_, &event, 0);
                }
            }

            if (state.armed && state.stable_level == 0 &&
                !state.long_sent) {
                const TickType_t threshold = LongPressTicks(definition.button);
                if (threshold != portMAX_DELAY &&
                    now - state.pressed_at >= threshold) {
                    state.long_sent = true;
                    const ZectrixButtonEvent event = {
                        definition.button, ZectrixButtonAction::kLongPress};
                    xQueueSend(button_queue_, &event, 0);
                }
            }
        }

        // 卡键保护：某个键被压住（或接触不良）超过 10 秒，就不再高频空转，
        // 降成 500ms 慢采样——松手照样能收到，但不会一直烧 CPU。
        bool held = false;
        TickType_t held_ms = 0;
        for (size_t i = 0; i < kButtons.size(); ++i) {
            if (states[i].stable_level != 0) continue;
            held = true;
            const TickType_t since = now - states[i].pressed_at;
            if (since > held_ms) held_ms = since;
        }
        if (held && held_ms > kStuckHoldMax) {
            static bool warned = false;
            if (!warned) {
                warned = true;
                ESP_LOGW(kTag, "按键疑似卡住，降为 500ms 慢采样");
            }
            vTaskDelay(kStuckPoll);
        } else {
            vTaskDelay(kButtonPoll);
        }
    }
}

void ZectrixBoard::NotifyIfButtonPressed() {
    if (button_task_ == nullptr) {
        return;
    }
    for (const auto& button : kButtons) {
        if (gpio_get_level(button.gpio) == 0) {
            xTaskNotifyGive(button_task_);
            return;
        }
    }
}

bool ZectrixBoard::WaitButton(ZectrixButtonEvent* event,
                              TickType_t timeout) {
    return event != nullptr && button_queue_ != nullptr &&
           xQueueReceive(button_queue_, event, timeout) == pdTRUE;
}

void ZectrixBoard::DrainButtons() {
    if (button_queue_ == nullptr) {
        return;
    }
    ZectrixButtonEvent event;
    while (xQueueReceive(button_queue_, &event, 0) == pdTRUE) {
    }
}

AudioCodec* ZectrixBoard::PrepareAudio() {
    SetAudioPower(true);  // 出声期间轨道常开，别在放音时被租约收走
    if (audio_ == nullptr) {
        // esp_codec_dev expects the 8 bit shifted address and right shifts it
        // itself, so the library constant (0x30) must be used rather than the
        // 7 bit address 0x18 that the other devices on this bus use.
        audio_ = std::make_unique<Es8311AudioCodec>(
            i2c_bus_, I2C_NUM_0, ZECTRIX_AUDIO_SAMPLE_RATE,
            ZECTRIX_AUDIO_SAMPLE_RATE, ZECTRIX_AUDIO_MCLK,
            ZECTRIX_AUDIO_BCLK, ZECTRIX_AUDIO_WS, ZECTRIX_AUDIO_DOUT,
            ZECTRIX_AUDIO_DIN, ZECTRIX_AUDIO_PA, ES8311_CODEC_DEFAULT_ADDR);
    }
    if (!audio_started_) {
        audio_->Start();
        audio_->SetOutputVolume(80);
        audio_started_ = true;
    }
    return audio_.get();
}

bool ZectrixBoard::ReadBattery(uint16_t* voltage_mv, uint8_t* percent) {
    if (voltage_mv == nullptr || percent == nullptr || adc_handle_ == nullptr ||
        adc_cali_ == nullptr) {
        return false;
    }

    int voltage_sum = 0;
    for (int i = 0; i < 10; ++i) {
        int raw = 0;
        int pin_mv = 0;
        if (adc_oneshot_read(adc_handle_, kBatteryAdcChannel, &raw) != ESP_OK ||
            adc_cali_raw_to_voltage(adc_cali_, raw, &pin_mv) != ESP_OK) {
            return false;
        }
        voltage_sum += pin_mv * 2;
    }

    const int average_mv = voltage_sum / 10;
    const int calculated =
        (-average_mv * average_mv + 9016 * average_mv - 19189000) / 10000;
    *voltage_mv = static_cast<uint16_t>(std::max(0, average_mv));
    *percent = static_cast<uint8_t>(std::clamp(calculated, 0, 100));
    return average_mv > 0;
}

int ZectrixBoard::PercentFromMv(uint16_t mv) {
    // 原厂给的经验曲线（二次拟合），保留它：没有库仑计，换一条自己编的曲线
    // 只会让绝对值更没依据。这里只负责「别在充电时乱跳」。
    const int calculated = (-mv * mv + 9016 * mv - 19189000) / 10000;
    return std::clamp(calculated, 0, 100);
}

void ZectrixBoard::UpdateBatteryGauge(uint16_t mv, bool valid, int64_t now_ms,
                                      const ChargeStatus::Snapshot& charge) {
    if (!valid || mv < 2500 || mv > 4500) return;

    // 最近 5 次采样取中位数：滤掉刷屏瞬间的负载塌陷和偶发 ADC 毛刺。
    // 索引必须一直转圈：以前写满 5 个就停在那，只有第 0 格在更新，
    // 充电时采到的 4 个 4.2V 永远留在窗口里，中位数一直是满电 ——
    // 这就是「一直 100%」的真凶（串口账本里 3.47V 还记着 100%）。
    battery_samples_[battery_sample_index_] = mv;
    battery_sample_index_ = (battery_sample_index_ + 1) % 5;
    if (battery_sample_count_ < 5) ++battery_sample_count_;

    const bool plugged = charge.power_present || charge.charging;
    if (plugged) {
        // 插着电：端电压是充电器抬上去的（4.1V 就被读成 99%），
        // 这时候绝不能更新百分比。保持上一次放电估算，界面写「充电中」。
        battery_was_plugged_ = true;
        battery_unplug_ms_ = -1;
        return;
    }
    if (battery_was_plugged_) {
        // 刚拔电：表面电荷要几分钟才回落，先等 20 秒再量；
        // 同时把充电期间的采样窗和百分比一起作废 —— 否则会拿着
        // 「刚充满的 100%」慢慢往下爬，几十公里内都看不到真实电量。
        battery_was_plugged_ = false;
        battery_unplug_ms_ = now_ms;
        battery_sample_count_ = 0;
        battery_sample_index_ = 0;
        battery_percent_ = -1;
        return;
    }
    if (battery_unplug_ms_ >= 0 && now_ms - battery_unplug_ms_ < 20000) return;
    // 5 秒算一次就够：主循环 2 秒采一次，没必要每轮都改数字
    if (battery_percent_ >= 0 && now_ms - battery_last_update_ms_ < 5000) return;

    uint16_t sorted[5] = {};
    const int n = battery_sample_count_ > 0 ? battery_sample_count_ : 1;
    for (int i = 0; i < n; ++i) sorted[i] = battery_samples_[i];
    std::sort(sorted, sorted + n);
    const uint16_t median = sorted[n / 2];

    const int pct = PercentFromMv(median);
    if (battery_percent_ < 0) {
        // 第一次量到（含刚拔电）：直接认，别从旧值慢慢爬
        battery_percent_ = pct;
    } else if (pct < battery_percent_) {
        // 往下掉：一次最多 3%，约 36%/分钟，能跟上真实放电，
        // 又不会被一次 Wi-Fi 发射的电压塌陷直接打到 0
        battery_percent_ = std::max(pct, battery_percent_ - 3);
    } else if (pct > battery_percent_) {
        // 往上回弹（负载撤掉后电压恢复）：同样限 3%，避免数字来回跳
        battery_percent_ = std::min(pct, battery_percent_ + 3);
    }
    battery_last_update_ms_ = now_ms;
}

ZectrixPowerSnapshot ZectrixBoard::ReadPowerSnapshot() {
    ZectrixPowerSnapshot result;
    result.battery_valid = ReadBattery(&result.battery_mv,
                                       &result.battery_percent);
    const int64_t now_ms = esp_timer_get_time() / 1000;
    charge_status_.Tick(now_ms, result.battery_mv, result.battery_valid);
    result.charge = charge_status_.Get();
    UpdateBatteryGauge(result.battery_mv, result.battery_valid, now_ms, result.charge);
    result.battery_percent_known = battery_percent_ >= 0;
    result.battery_percent = static_cast<uint8_t>(battery_percent_ >= 0 ? battery_percent_ : 0);
    return result;
}

void ZectrixBoard::SetPowerLed(bool on) {
    gpio_hold_dis(ZECTRIX_POWER_LED);
    gpio_set_level(ZECTRIX_POWER_LED, on ? 0 : 1);
    gpio_hold_en(ZECTRIX_POWER_LED);
}

void ZectrixBoard::SetAudioPower(bool on) {
    AudioRailSet(on);
    g_audio_rail_deadline_ms = on ? INT64_MAX : 0;
}

void ZectrixBoard::ServicePowerRail() {
    if (g_audio_rail_deadline_ms == 0) return;
    if (g_audio_rail_deadline_ms == INT64_MAX) return;  // 正在用音频
    if (esp_timer_get_time() / 1000 < g_audio_rail_deadline_ms) return;
    AudioRailSet(false);
    g_audio_rail_deadline_ms = 0;
}

void ZectrixBoard::CutBatteryPower() {
    gpio_hold_dis(ZECTRIX_VBAT_LATCH);
    gpio_set_level(ZECTRIX_VBAT_LATCH, 0);
    gpio_hold_en(ZECTRIX_VBAT_LATCH);
}
