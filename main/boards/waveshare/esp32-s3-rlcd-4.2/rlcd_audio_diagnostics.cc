#include "rlcd_audio_diagnostics.h"

#include <sdkconfig.h>

#if CONFIG_WAVESHARE_RLCD_AUDIO_DIAGNOSTICS

#include <esp_log.h>

#include "assets/lang_config.h"
#include "audio_service.h"
#include "button.h"

namespace rlcd_audio_diagnostics {
namespace {

constexpr char kTag[] = "rlcd_audio_test";
constexpr int kRecordMs = 4200;
constexpr int kProbeAtMs = 1800;
constexpr int kPlaybackTimeoutMs = 6000;
constexpr int kPollMs = 50;

bool RunLoopback(AudioService& audio, bool aec) {
    audio.EnableDeviceAec(aec);
    if (!audio.EnableAudioTesting(true, true)) {
        ESP_LOGE(kTag, "Could not start processed recording");
        return false;
    }
    ESP_LOGI(kTag, "Recording: speak now (AEC %s)", aec ? "on" : "off");
    vTaskDelay(pdMS_TO_TICKS(kProbeAtMs));
    // Play a short reference signal while the microphone is still recording.
    audio.PlaySound(Lang::Sounds::OGG_POPUP);
    vTaskDelay(pdMS_TO_TICKS(kRecordMs - kProbeAtMs));
    if (!audio.EnableAudioTesting(false)) {
        ESP_LOGE(kTag, "No audio recorded");
        return false;
    }

    ESP_LOGI(kTag, "Playing recording (AEC %s)", aec ? "on" : "off");
    const auto start = xTaskGetTickCount();
    while (!audio.IsPlaybackIdle()) {
        if (xTaskGetTickCount() - start >= pdMS_TO_TICKS(kPlaybackTimeoutMs)) {
            audio.ResetDecoder();
            ESP_LOGE(kTag, "Playback timed out");
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(kPollMs));
    }
    return true;
}

void TestTask(void* context) {
    auto& audio = *static_cast<AudioService*>(context);
    bool aec = true;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (RunLoopback(audio, aec)) {
            aec = !aec;
        }
        audio.EnableDeviceAec(true);
        ulTaskNotifyTake(pdTRUE, 0);  // Discard presses during recording or playback.
        ESP_LOGI(kTag, "Ready: hold KEY to record (AEC %s)", aec ? "on" : "off");
    }
}

}  // namespace

void Start(Button& key, AudioService& audio) {
    TaskHandle_t task = nullptr;
    if (xTaskCreate(TestTask, "rlcd_audio_test", 4096, &audio, 3, &task) != pdPASS) {
        ESP_LOGE(kTag, "Could not start audio diagnostic task");
        return;
    }
    key.OnLongPress([task]() { xTaskNotifyGive(task); });
    ESP_LOGI(kTag, "Ready: hold KEY to record (AEC on)");
}

}  // namespace rlcd_audio_diagnostics

#endif
