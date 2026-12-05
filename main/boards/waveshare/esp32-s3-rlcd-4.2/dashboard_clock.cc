#include "sdkconfig.h"

#if CONFIG_WAVESHARE_RLCD_DASHBOARD_BLE

#include "dashboard_clock.h"

#include <sys/time.h>
#include <array>
#include <cmath>
#include <cstring>
#include <mutex>

#include <esp_log.h>
#include <cJSON.h>
#include <nvs.h>

namespace dashboard_clock {
namespace {

constexpr char kTag[] = "dashboard_clock";
constexpr char kSettings[] = "dashboard";
constexpr char kOffsetKey[] = "utc_offset_min";
constexpr char kLastSyncKey[] = "last_sync_utc";
constexpr int kMaxOffset = 24 * 60 - 1;
constexpr int kUnknownOffset = kMaxOffset + 1;
constexpr time_t kFirstEpoch = 946684800;   // 2000-01-01 UTC
constexpr time_t kEndEpoch = 4102444800LL;  // 2100-01-01 UTC (exclusive)
constexpr uint8_t kRtcAddress = 0x51;
constexpr uint8_t kControl1 = 0x00;
constexpr uint8_t kSeconds = 0x04;
constexpr uint8_t kNonClockMode = 0x80 | 0x20 | 0x02;  // EXT_TEST, STOP, 12_24
constexpr uint8_t kOscillatorStopped = 0x80;
constexpr int kI2cTimeoutMs = 20;

i2c_master_dev_handle_t rtc = nullptr;
int32_t stored_offset = kUnknownOffset;
std::mutex clock_mutex;
int utc_offset = kUnknownOffset;
std::optional<time_t> last_sync;

int FromBcd(uint8_t value) {
    const int units = value & 0x0f;
    const int tens = value >> 4;
    return units <= 9 && tens <= 9 ? tens * 10 + units : -1;
}

uint8_t ToBcd(int value) { return static_cast<uint8_t>((value / 10 << 4) | (value % 10)); }

esp_err_t ReadRtc(time_t& epoch) {
    // Read all seven calendar registers in one transfer for a coherent sample.
    std::array<uint8_t, 11> data;
    const auto err =
        i2c_master_transmit_receive(rtc, &kControl1, 1, data.data(), data.size(), kI2cTimeoutMs);
    if (err != ESP_OK) {
        return err;
    }
    const auto* calendar = data.data() + kSeconds;
    if ((data[kControl1] & kNonClockMode) || (calendar[0] & kOscillatorStopped)) {
        return ESP_ERR_INVALID_STATE;
    }

    std::tm utc{};
    utc.tm_sec = FromBcd(calendar[0] & 0x7f);
    utc.tm_min = FromBcd(calendar[1] & 0x7f);
    utc.tm_hour = FromBcd(calendar[2] & 0x3f);
    utc.tm_mday = FromBcd(calendar[3] & 0x3f);
    utc.tm_mon = FromBcd(calendar[5] & 0x1f) - 1;
    utc.tm_year = FromBcd(calendar[6]) + 100;
    const auto requested = utc;
    epoch = timegm(&utc);
    // timegm normalizes dates such as February 30; reject them on RTC restore.
    if (epoch < kFirstEpoch || epoch >= kEndEpoch || utc.tm_sec != requested.tm_sec ||
        utc.tm_min != requested.tm_min || utc.tm_hour != requested.tm_hour ||
        utc.tm_mday != requested.tm_mday || utc.tm_mon != requested.tm_mon ||
        utc.tm_year != requested.tm_year) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    return ESP_OK;
}

esp_err_t WriteRtc(const std::tm& utc) {
    if (rtc == nullptr) {
        return ESP_ERR_NOT_FOUND;
    }
    uint8_t mode[] = {kControl1, 0};
    auto err = i2c_master_transmit_receive(rtc, mode, 1, &mode[1], 1, kI2cTimeoutMs);
    if (err != ESP_OK) {
        return err;
    }
    if (mode[1] & kNonClockMode) {
        mode[1] &= ~kNonClockMode;
        err = i2c_master_transmit(rtc, mode, sizeof(mode), kI2cTimeoutMs);
        if (err != ESP_OK) {
            return err;
        }
    }
    // Write the whole UTC calendar at once, clearing the oscillator-stop flag.
    const uint8_t calendar[] = {
        kSeconds,           ToBcd(utc.tm_sec),  ToBcd(utc.tm_min),     ToBcd(utc.tm_hour),
        ToBcd(utc.tm_mday), ToBcd(utc.tm_wday), ToBcd(utc.tm_mon + 1), ToBcd(utc.tm_year - 100)};
    return i2c_master_transmit(rtc, calendar, sizeof(calendar), kI2cTimeoutMs);
}

bool SetSystemClock(time_t epoch, int offset, std::optional<time_t> synced_at) {
    const std::lock_guard lock(clock_mutex);
    const timeval now = {.tv_sec = epoch, .tv_usec = 0};
    if (settimeofday(&now, nullptr) != 0) {
        ESP_LOGE(kTag, "Could not set system time");
        return false;
    }
    utc_offset = offset;
    last_sync = synced_at;
    return true;
}

void SaveSync(int32_t offset, time_t epoch) {
    nvs_handle_t handle;
    auto err = nvs_open(kSettings, NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        if (offset != stored_offset) {
            err = nvs_set_i32(handle, kOffsetKey, offset);
        }
        if (err == ESP_OK) {
            err = nvs_set_i64(handle, kLastSyncKey, epoch);
        }
        if (err == ESP_OK) {
            err = nvs_commit(handle);
        }
        nvs_close(handle);
    }
    if (err == ESP_OK) {
        stored_offset = offset;
    } else {
        ESP_LOGW(kTag, "Time sync metadata not saved: %s", esp_err_to_name(err));
    }
}

bool IsIntegerInRange(const cJSON* item, double min, double max) {
    return cJSON_IsNumber(item) && item->valuedouble >= min && item->valuedouble <= max &&
           std::trunc(item->valuedouble) == item->valuedouble;
}

}  // namespace

void Initialize(i2c_master_bus_handle_t bus) {
    i2c_device_config_t config = {};
    config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    config.device_address = kRtcAddress;
    config.scl_speed_hz = 100000;
    auto err = i2c_master_bus_add_device(bus, &config, &rtc);
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "RTC unavailable: %s", esp_err_to_name(err));
        return;
    }

    std::optional<time_t> synced_at;
    nvs_handle_t handle;
    if (nvs_open(kSettings, NVS_READONLY, &handle) == ESP_OK) {
        nvs_get_i32(handle, kOffsetKey, &stored_offset);
        int64_t saved_sync;
        if (nvs_get_i64(handle, kLastSyncKey, &saved_sync) == ESP_OK &&
            saved_sync >= kFirstEpoch && saved_sync < kEndEpoch) {
            synced_at = saved_sync;
        }
        nvs_close(handle);
    }
    time_t epoch;
    err = ReadRtc(epoch);
    if (err != ESP_OK || stored_offset < -kMaxOffset || stored_offset > kMaxOffset) {
        ESP_LOGI(kTag, "Waiting for PC time sync (RTC: %s)", esp_err_to_name(err));
        return;
    }
    if (SetSystemClock(epoch, stored_offset, synced_at)) {
        ESP_LOGI(kTag, "Restored RTC UTC epoch %lld, offset %d min", static_cast<long long>(epoch),
                 static_cast<int>(stored_offset));
    }
}

dashboard_ack_status_t ApplyTimeSync(const cJSON* data) {
    if (!cJSON_IsObject(data)) {
        return DASHBOARD_ACK_BAD_JSON;
    }
    const cJSON* timestamp = nullptr;
    const cJSON* offset = nullptr;
    const cJSON* field;
    cJSON_ArrayForEach (field, data) {
        if (std::strcmp(field->string, "ts") == 0) {
            if (timestamp != nullptr) {
                return DASHBOARD_ACK_BAD_JSON;
            }
            timestamp = field;
        } else if (std::strcmp(field->string, "tz") == 0) {
            if (offset != nullptr) {
                return DASHBOARD_ACK_BAD_JSON;
            }
            offset = field;
        }
    }
    if (!IsIntegerInRange(timestamp, kFirstEpoch, kEndEpoch - 1) ||
        !IsIntegerInRange(offset, -kMaxOffset, kMaxOffset)) {
        return DASHBOARD_ACK_BAD_JSON;
    }

    const auto epoch = static_cast<time_t>(timestamp->valuedouble);
    const auto minutes = static_cast<int>(offset->valuedouble);
    std::tm utc{};
    if (gmtime_r(&epoch, &utc) == nullptr || !SetSystemClock(epoch, minutes, epoch)) {
        return DASHBOARD_ACK_BUSY;
    }
    auto err = WriteRtc(utc);
    if (err == ESP_OK) {
        SaveSync(minutes, epoch);
    } else {
        ESP_LOGW(kTag, "System time set, RTC write failed: %s", esp_err_to_name(err));
    }
    ESP_LOGI(kTag, "Synced PC UTC epoch %lld, offset %d min (RTC: %s)",
             static_cast<long long>(epoch), minutes, esp_err_to_name(err));
    return DASHBOARD_ACK_OK;
}

State Read() {
    const std::lock_guard lock(clock_mutex);
    if (utc_offset == kUnknownOffset) {
        return {};
    }
    // The system and RTC stay in UTC; callers apply the offset for display.
    return {std::time(nullptr), utc_offset, last_sync};
}

}  // namespace dashboard_clock

#endif
