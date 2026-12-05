#include "dashboard_wifi.h"
#include "sdkconfig.h"

#if CONFIG_WAVESHARE_RLCD_DASHBOARD_BLE

#include <algorithm>
#include <atomic>
#include <cstring>
#include <string_view>

#include <esp_event.h>
#include <esp_log.h>
#include <esp_netif.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <cJSON.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <nvs.h>
#include <ssid_manager.h>

#include "dashboard_gatt.h"

namespace dashboard_wifi {
namespace {

constexpr char kTag[] = "dashboard_wifi";
constexpr char kNamespace[] = "wifi";
constexpr char kKey[] = "desk_network";
constexpr int64_t kTimeoutUs = 10'000'000;

struct Credentials {
    char ssid[33] = {};
    char password[65] = {};
};

enum class Command { None, Start, Stop };

struct Request {
    Credentials credentials = {};
    uint32_t stream = 0;
    uint8_t id = 0;
};

QueueHandle_t requests = nullptr;
SemaphoreHandle_t start_accepted = nullptr;
TaskHandle_t worker = nullptr;
std::atomic<Command> pending{Command::None};
std::atomic<State> state{State::Off};

bool ValidCredentials(std::string_view ssid, std::string_view password) {
    if (ssid.empty() || ssid.size() > 32) {
        return false;
    }
    if (password.size() == 64) {
        return std::all_of(password.begin(), password.end(), [](char ch) {
            return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F');
        });
    }
    return password.empty() || (password.size() >= 8 && password.size() <= 63);
}

bool ReadSaved(Credentials& credentials) {
    nvs_handle_t handle;
    if (nvs_open(kNamespace, NVS_READONLY, &handle) == ESP_OK) {
        size_t size = sizeof(credentials);
        const auto result = nvs_get_blob(handle, kKey, &credentials, &size);
        nvs_close(handle);
        if (result == ESP_OK && size == sizeof(credentials) && credentials.ssid[32] == '\0' &&
            credentials.password[64] == '\0' &&
            ValidCredentials(credentials.ssid, credentials.password)) {
            return true;
        }
    }
    // Older hotspot firmware saved its network list in the same NVS namespace.
    const auto& networks = SsidManager::GetInstance().GetSsidList();
    for (const auto& network : networks) {
        if (ValidCredentials(network.ssid, network.password)) {
            credentials = {};
            std::memcpy(credentials.ssid, network.ssid.data(), network.ssid.size());
            std::memcpy(credentials.password, network.password.data(), network.password.size());
            return true;
        }
    }
    return false;
}

void Store(const Request& request) {
    nvs_handle_t handle;
    auto result = nvs_open(kNamespace, NVS_READWRITE, &handle);
    if (result == ESP_OK) {
        // Store SSID and password together so a partial update cannot mix two networks.
        result = nvs_set_blob(handle, kKey, &request.credentials, sizeof(request.credentials));
        if (result == ESP_OK) {
            result = nvs_commit(handle);
        }
        nvs_close(handle);
    }
    if (result != ESP_OK) {
        ESP_LOGW(kTag, "Could not save Wi-Fi credentials: %s", esp_err_to_name(result));
    } else {
        ESP_LOGI(kTag, "Saved Wi-Fi credentials");
    }
    dashboard_gatt_ack(request.stream, request.id,
                       result == ESP_OK ? DASHBOARD_ACK_OK : DASHBOARD_ACK_BUSY);
}

esp_err_t InitializeStation(esp_netif_t*& station) {
    auto result = esp_netif_init();
    if (result != ESP_OK && result != ESP_ERR_INVALID_STATE) {
        return result;
    }
    result = esp_event_loop_create_default();
    if (result != ESP_OK && result != ESP_ERR_INVALID_STATE) {
        return result;
    }
    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    config.nvs_enable = false;
    result = esp_wifi_init(&config);
    if (result == ESP_OK) {
        station = esp_netif_create_default_wifi_sta();
    }
    return result;
}

esp_err_t StartStation(const Credentials& credentials, esp_netif_t*& station, bool& started) {
    if (station == nullptr) {
        const auto result = InitializeStation(station);
        if (result != ESP_OK) {
            return result;
        }
    }
    auto result = esp_wifi_set_mode(WIFI_MODE_STA);
    if (result != ESP_OK) {
        return result;
    }
    wifi_config_t config = {};
    std::memcpy(config.sta.ssid, credentials.ssid, sizeof(config.sta.ssid));
    std::memcpy(config.sta.password, credentials.password, sizeof(config.sta.password));
    // ESP-IDF defaults the threshold to WPA2 when a password is present.
    result = esp_wifi_set_config(WIFI_IF_STA, &config);
    if (result != ESP_OK) {
        return result;
    }
    result = esp_wifi_start();
    if (result != ESP_OK) {
        return result;
    }
    started = true;
    return esp_wifi_connect();
}

bool HasConnection(esp_netif_t* station) {
    wifi_ap_record_t ap;
    esp_netif_ip_info_t ip;
    return esp_wifi_sta_get_ap_info(&ap) == ESP_OK && esp_netif_is_netif_up(station) &&
           esp_netif_get_ip_info(station, &ip) == ESP_OK && ip.ip.addr != 0;
}

void Run(void*) {
    esp_netif_t* station = nullptr;
    bool started = false;
    int64_t requested_at = 0;
    auto shut_down = [&](State next) {
        if (started) {
            const auto result = esp_wifi_stop();
            if (result != ESP_OK) {
                ESP_LOGW(kTag, "Could not stop Wi-Fi: %s", esp_err_to_name(result));
                state.store(State::Failed);
                return;
            }
            started = false;
            ESP_LOGI(kTag, "Wi-Fi stopped");
        }
        state.store(next);
    };

    for (;;) {
        Request request{};
        const auto wait = started ? pdMS_TO_TICKS(100) : portMAX_DELAY;
        ulTaskNotifyTake(pdTRUE, wait);
        if (xQueueReceive(requests, &request, 0) == pdTRUE) {
            Store(request);
        }
        const auto command = pending.exchange(Command::None);
        if (command == Command::Stop) {
            shut_down(State::Off);
        } else if (command == Command::Start) {
            if (started) {
                shut_down(State::Off);
                if (started) {
                    xSemaphoreGive(start_accepted);
                    continue;
                }
            }
            state.store(State::Connecting);
            xSemaphoreGive(start_accepted);
            Credentials credentials;
            requested_at = esp_timer_get_time();
            if (!ReadSaved(credentials)) {
                state.store(State::MissingCredentials);
                ESP_LOGI(kTag, "Wi-Fi credentials not set");
                continue;
            }
            ESP_LOGI(kTag, "Connecting to Wi-Fi");
            const auto result = StartStation(credentials, station, started);
            if (result != ESP_OK) {
                ESP_LOGW(kTag, "Could not start Wi-Fi: %s", esp_err_to_name(result));
                shut_down(State::Failed);
            }
        }
        if (!started) {
            continue;
        }
        const auto elapsed = esp_timer_get_time() - requested_at;
        switch (state.load()) {
            case State::Connecting:
                if (elapsed >= kTimeoutUs) {
                    ESP_LOGW(kTag, "Wi-Fi connection timed out");
                    shut_down(State::Failed);
                } else if (HasConnection(station)) {
                    ESP_LOGI(kTag, "Wi-Fi connected in %lld ms",
                             static_cast<long long>(elapsed / 1000));
                    state.store(State::Connected);
                }
                break;
            case State::Connected:
                if (!HasConnection(station)) {
                    ESP_LOGW(kTag, "Wi-Fi connection lost");
                    shut_down(State::Failed);
                }
                break;
            default:
                // Retry if the driver previously failed to stop.
                shut_down(State::Failed);
                break;
        }
    }
}

void Send(Command command) {
    if (worker != nullptr) {
        pending.store(command);
        xTaskNotifyGive(worker);
    }
}

}  // namespace

void Initialize() {
    requests = xQueueCreate(1, sizeof(Request));
    start_accepted = xSemaphoreCreateBinary();
    if (requests != nullptr && start_accepted != nullptr &&
        xTaskCreate(Run, "dashboard_wifi", 4096, nullptr, tskIDLE_PRIORITY + 1, &worker) ==
            pdPASS) {
        return;
    }
    if (requests != nullptr) {
        vQueueDelete(requests);
        requests = nullptr;
    }
    if (start_accepted != nullptr) {
        vSemaphoreDelete(start_accepted);
        start_accepted = nullptr;
    }
    state.store(State::Failed);
    ESP_LOGE(kTag, "Could not start Wi-Fi worker");
}

bool Start() {
    if (worker == nullptr) {
        return false;
    }
    Send(Command::Start);
    xSemaphoreTake(start_accepted, portMAX_DELAY);
    return true;
}

void Stop() { Send(Command::Stop); }

State CurrentState() { return state.load(); }

std::optional<dashboard_ack_status_t> Provision(const cJSON* data, uint32_t stream, uint8_t id) {
    if (!cJSON_IsObject(data)) {
        return DASHBOARD_ACK_BAD_JSON;
    }
    const char* ssid = nullptr;
    const char* password = nullptr;
    const cJSON* field;
    cJSON_ArrayForEach (field, data) {
        const char** value = nullptr;
        if (std::strcmp(field->string, "ssid") == 0) {
            value = &ssid;
        } else if (std::strcmp(field->string, "pass") == 0) {
            value = &password;
        }
        if (value != nullptr) {
            if (*value != nullptr || !cJSON_IsString(field)) {
                return DASHBOARD_ACK_BAD_JSON;
            }
            *value = field->valuestring;
        }
    }
    if (ssid == nullptr || password == nullptr || !ValidCredentials(ssid, password)) {
        return DASHBOARD_ACK_BAD_JSON;
    }
    Request request{.stream = stream, .id = id};
    std::strcpy(request.credentials.ssid, ssid);
    std::strcpy(request.credentials.password, password);
    if (requests == nullptr || xQueueSend(requests, &request, 0) != pdTRUE) {
        return DASHBOARD_ACK_BUSY;
    }
    xTaskNotifyGive(worker);
    return std::nullopt;
}

}  // namespace dashboard_wifi

#endif
