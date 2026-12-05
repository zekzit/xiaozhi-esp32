#include "sdkconfig.h"

#if CONFIG_WAVESHARE_RLCD_DASHBOARD_BLE

#include "dashboard_room.h"

#include <algorithm>
#include <limits>
#include <mutex>

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace dashboard_room {
namespace {

constexpr char kTag[] = "dashboard_room";
constexpr uint8_t kAddress = 0x70;
constexpr int kI2cTimeoutMs = 20;
constexpr int kIntervalSeconds = 10;
constexpr int kCapacity = 24 * 60 * 60 / kIntervalSeconds;
constexpr int16_t kMissing = std::numeric_limits<int16_t>::min();

i2c_master_dev_handle_t sensor = nullptr;
Reading* history = nullptr;
std::mutex sample_mutex;
Sample latest;
int next_sample = 0;
int sample_count = 0;

uint8_t Crc(const uint8_t* data) {
    uint8_t crc = 0xff;
    for (int byte = 0; byte < 2; ++byte) {
        crc ^= data[byte];
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc << 1) ^ ((crc & 0x80) ? 0x31 : 0);
        }
    }
    return crc;
}

esp_err_t Command(uint8_t msb, uint8_t lsb) {
    const uint8_t bytes[] = {msb, lsb};
    return i2c_master_transmit(sensor, bytes, sizeof(bytes), kI2cTimeoutMs);
}

esp_err_t Measure(Reading& reading) {
    auto err = Command(0x35, 0x17);  // Wake.
    if (err != ESP_OK) {
        return err;
    }
    // Round up and allow for starting partway through a tick.
    vTaskDelay(pdMS_TO_TICKS(1) + 2);  // Wake-up takes at most 240 us.
    err = Command(0x78, 0x66);         // Normal power, temperature first, no clock stretching.
    uint8_t bytes[6];
    if (err == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(13) + 2);  // Allow the full 12.1 ms conversion.
        err = i2c_master_receive(sensor, bytes, sizeof(bytes), kI2cTimeoutMs);
    }
    const auto sleep_err = Command(0xb0, 0x98);
    if (sleep_err != ESP_OK) {
        ESP_LOGD(kTag, "SHTC3 sleep: %s", esp_err_to_name(sleep_err));
    }
    if (err != ESP_OK) {
        return err;
    }
    if (Crc(bytes) != bytes[2] || Crc(bytes + 3) != bytes[5]) {
        return ESP_ERR_INVALID_CRC;
    }

    const int raw_temperature = bytes[0] << 8 | bytes[1];
    const int raw_humidity = bytes[3] << 8 | bytes[4];
    reading.temperature = (1750 * raw_temperature + 32768) / 65536 - 450 +
                          CONFIG_WAVESHARE_RLCD_ROOM_TEMP_OFFSET_TENTHS;
    reading.humidity = (1000 * raw_humidity + 32768) / 65536;
    return ESP_OK;
}

void SampleTask(void*) {
    TickType_t scheduled = xTaskGetTickCount();
    esp_err_t previous = ESP_ERR_INVALID_STATE;
    for (;;) {
        Reading reading{};
        const auto err = Measure(reading);
        if (err == ESP_OK && previous != ESP_OK) {
            ESP_LOGI(kTag, "SHTC3 ready: %.1f C, %.1f %%RH (offset %+.1f C)",
                     reading.temperature / 10.0, reading.humidity / 10.0,
                     CONFIG_WAVESHARE_RLCD_ROOM_TEMP_OFFSET_TENTHS / 10.0);
        } else if (err != ESP_OK && err != previous) {
            ESP_LOGW(kTag, "SHTC3 read failed: %s", esp_err_to_name(err));
        }
        previous = err;
        {
            const std::lock_guard lock(sample_mutex);
            latest.reading = err == ESP_OK ? std::optional{reading} : std::nullopt;
            if (latest.reading) {
                latest.last_success_ms = esp_timer_get_time() / 1000;
            }
            ++latest.revision;
            if (history) {
                history[next_sample] = latest.reading.value_or(Reading{kMissing, 0});
                next_sample = (next_sample + 1) % kCapacity;
                sample_count = std::min(sample_count + 1, kCapacity);
            }
        }
        vTaskDelayUntil(&scheduled, pdMS_TO_TICKS(kIntervalSeconds * 1000));
    }
}

}  // namespace

void Start(i2c_master_bus_handle_t bus) {
    i2c_device_config_t config{};
    config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    config.device_address = kAddress;
    config.scl_speed_hz = 100'000;
    const auto err = i2c_master_bus_add_device(bus, &config, &sensor);
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "SHTC3 setup failed: %s", esp_err_to_name(err));
        return;
    }

    constexpr size_t bytes = kCapacity * sizeof(Reading);
    history = static_cast<Reading*>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (history) {
        ESP_LOGI(kTag, "Room history: %d samples in PSRAM (%zu bytes)", kCapacity, bytes);
    } else {
        ESP_LOGW(kTag, "PSRAM unavailable for room history");
    }
    if (xTaskCreate(SampleTask, "dashboard_room", 3072, nullptr, 1, nullptr) != pdPASS) {
        ESP_LOGW(kTag, "Could not start SHTC3 sampling task");
        heap_caps_free(history);
        history = nullptr;
        i2c_master_bus_rm_device(sensor);
    }
}

Sample Latest() {
    const std::lock_guard lock(sample_mutex);
    return latest;
}

Sample ReadHistory(History& result) {
    result.columns.fill(std::nullopt);
    result.min.reset();
    result.max.reset();
    const std::lock_guard lock(sample_mutex);
    // Walk from newest to oldest; the newest interval is always at the right
    // edge, and unrecorded or entirely failed intervals stay blank.
    int age = 0;
    int index = next_sample;
    for (int col = History::kColumns - 1; col >= 0 && age < sample_count; --col) {
        const int end =
            std::min(sample_count, (History::kColumns - col) * kCapacity / History::kColumns);
        int temperature = 0;
        int humidity = 0;
        int count = 0;
        for (; age < end; ++age) {
            index = index == 0 ? kCapacity - 1 : index - 1;
            const auto& reading = history[index];
            if (reading.temperature == kMissing) {
                continue;
            }
            temperature += reading.temperature;
            humidity += reading.humidity;
            ++count;
            const auto min = result.min.value_or(reading);
            const auto max = result.max.value_or(reading);
            result.min = Reading{std::min(min.temperature, reading.temperature),
                                 std::min(min.humidity, reading.humidity)};
            result.max = Reading{std::max(max.temperature, reading.temperature),
                                 std::max(max.humidity, reading.humidity)};
        }
        if (count) {
            result.columns[col] = Reading{static_cast<int16_t>(temperature / count),
                                          static_cast<int16_t>(humidity / count)};
        }
    }
    return latest;
}

}  // namespace dashboard_room

#endif
