#include "sdkconfig.h"

#if CONFIG_WAVESHARE_RLCD_DASHBOARD_BLE && !CONFIG_WAVESHARE_RLCD_AUDIO_DIAGNOSTICS

#include "dashboard_ai.h"

#include <algorithm>
#include <atomic>
#include <mutex>

#include <esp_log.h>
#include <esp_timer.h>

#include "application.h"
#include "dashboard_ai_provider.h"
#include "dashboard_gatt.h"
#include "dashboard_wifi.h"

namespace dashboard_ai {
namespace {

constexpr char kTag[] = "dashboard_ai";
constexpr int64_t kTurnTimeoutUs = 30'000'000;
constexpr int64_t kInputTailUs = 120'000;
constexpr int64_t kSilenceTimeoutUs = 3'000'000;
constexpr size_t kMaxTextBytes = 384;
constexpr size_t kMaxReplyBytes = 1024;

AudioService* audio_service = nullptr;
std::atomic<TaskHandle_t> worker{nullptr};
std::atomic<bool> requested{false};
std::atomic<bool> submit{false};
std::atomic<bool> failed{false};
std::atomic<bool> reply_ended{false};
std::atomic<uint32_t> received_frames{0};
std::atomic<uint32_t> queued_playback_ms{0};
std::atomic<int64_t> last_reply_at{0};
std::mutex view_mutex;
View view;
enum class EndAction { None, Cancel, Skip };
// Protected by view_mutex, including during cancellation.
EndAction end_action = EndAction::None;
uint32_t playback_origin_ms = 0;
bool session_pending = false;

void SetPhase(Phase phase) {
    std::lock_guard lock(view_mutex);
    view.phase = phase;
    ++view.revision;
    ESP_LOGI(kTag, "Phase: %d", static_cast<int>(phase));
}

Phase CurrentPhase() {
    std::lock_guard lock(view_mutex);
    return view.phase;
}

void ReceiveEvent(ProviderEvent event, std::string_view text) {
    if (!requested.load()) {
        return;
    }
    switch (event) {
        case ProviderEvent::Pairing:
        case ProviderEvent::Transcript:
        case ProviderEvent::ReplyText: {
            std::lock_guard lock(view_mutex);
            if (text.empty()) {
                break;
            }
            const auto available = event == ProviderEvent::ReplyText
                                       ? kMaxReplyBytes - view.reply.size()
                                       : kMaxTextBytes;
            const size_t separator = event == ProviderEvent::ReplyText && !view.reply.empty();
            if (available <= separator) {
                break;
            }
            size_t length = std::min(text.size(), available - separator);
            while (length < text.size() && (text[length] & 0xc0) == 0x80) {
                --length;
            }
            if (length == 0) {
                break;
            }
            if (event == ProviderEvent::Pairing) {
                view.phase = Phase::Pairing;
                view.pairing.assign(text.substr(0, length));
            } else if (event == ProviderEvent::Transcript) {
                if (view.transcript.empty() || !text.starts_with(view.transcript)) {
                    view.transcript_at_ms = esp_timer_get_time() / 1000;
                }
                view.transcript.assign(text.substr(0, length));
            } else {
                if (separator) {
                    view.reply += ' ';
                }
                if (view.caption_count < view.captions.size()) {
                    view.captions[view.caption_count++] = {view.reply.size(),
                                                           queued_playback_ms.load()};
                }
                view.reply.append(text.substr(0, length));
            }
            ++view.revision;
            break;
        }
        case ProviderEvent::ReplyStarted:
            last_reply_at.store(esp_timer_get_time());
            SetPhase(Phase::Speaking);
            break;
        case ProviderEvent::ReplyEnded:
            reply_ended.store(true);
            break;
        case ProviderEvent::Disconnected:
            if (!reply_ended.load()) {
                failed.store(true);
            }
            break;
    }
    xTaskNotifyGive(worker);
}

void DrainCapture(AudioService& audio) {
    while (audio.PopPacketFromSendQueue()) {
    }
}

Phase Converse(Provider& provider, AudioService& audio, uint32_t& sent_frames) {
    if (!dashboard_wifi::Start()) {
        return Phase::Failed;
    }
    while (requested.load() &&
           dashboard_wifi::CurrentState() == dashboard_wifi::State::Connecting) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(50));
    }
    if (!requested.load() || dashboard_wifi::CurrentState() != dashboard_wifi::State::Connected) {
        return Phase::Idle;  // The Wi-Fi worker retains its own error state.
    }

    const Provider::Callbacks callbacks{
        .event = ReceiveEvent,
        .audio =
            [&audio](std::unique_ptr<AudioStreamPacket> packet) {
                if (requested.load() && !reply_ended.load() && CurrentPhase() == Phase::Speaking) {
                    const auto duration = packet->frame_duration;
                    if (audio.PushPacketToDecodeQueue(std::move(packet))) {
                        queued_playback_ms.fetch_add(duration);
                        ++received_frames;
                        last_reply_at.store(esp_timer_get_time());
                    }
                }
            },
        .cancelled = [] { return !requested.load(); },
    };
    if (!provider.Start(callbacks)) {
        return CurrentPhase() == Phase::Pairing ? Phase::Pairing : Phase::Failed;
    }
    if (!requested.load() || failed.load()) {
        return Phase::Failed;
    }

    audio.EnableDeviceAec(true);
    audio.EnableVoiceProcessing(true);
    if (!audio.IsAudioProcessorRunning()) {
        return Phase::Failed;
    }
    SetPhase(Phase::Listening);
    provider.BeginInput();
    bool capturing = true;
    int64_t flush_until = 0;
    int64_t last_voice_at = 0;
    int64_t deadline = esp_timer_get_time() + kTurnTimeoutUs;
    while (requested.load() && !failed.load() &&
           dashboard_wifi::CurrentState() == dashboard_wifi::State::Connected) {
        const auto now = esp_timer_get_time();
        const auto phase = CurrentPhase();
        if (reply_ended.load() && audio.IsPlaybackIdle()) {
            return Phase::Done;
        }
        if (capturing && audio.IsVoiceDetected()) {
            last_voice_at = now;
        }
        const bool silence = last_voice_at != 0 && now - last_voice_at >= kSilenceTimeoutUs;
        if (capturing &&
            (submit.exchange(false) || silence || now >= deadline || phase == Phase::Speaking)) {
            audio.EnableVoiceProcessing(false);
            capturing = false;
            if (phase != Phase::Speaking) {
                flush_until = now + kInputTailUs;
            }
            deadline = now + kTurnTimeoutUs;
        }
        while (auto packet = audio.PopPacketFromSendQueue()) {
            if (!requested.load()) {
                return Phase::Idle;
            }
            if (CurrentPhase() != Phase::Speaking && (capturing || flush_until != 0)) {
                if (!provider.SendAudio(std::move(packet))) {
                    return Phase::Failed;
                }
                ++sent_frames;
            }
        }
        if (flush_until != 0 && now >= flush_until) {
            flush_until = 0;
            // A TTS start received during the send must not be overwritten by Thinking.
            {
                std::lock_guard lock(view_mutex);
                if (view.phase == Phase::Listening) {
                    view.phase = Phase::Thinking;
                    ++view.revision;
                }
            }
            if (CurrentPhase() == Phase::Thinking) {
                provider.FinishInput();
            }
        }
        if (now >= std::max(deadline, last_reply_at.load() + kTurnTimeoutUs)) {
            return Phase::Failed;
        }
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(20));
    }
    return Phase::Failed;
}

void Run(void* context) {
    auto& audio = *static_cast<AudioService*>(context);
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        DrainCapture(audio);
        {
            std::lock_guard lock(view_mutex);
            if (!session_pending) {
                continue;
            }
        }
        failed.store(false);
        reply_ended.store(false);
        received_frames.store(0);
        queued_playback_ms.store(0);
        last_reply_at.store(0);
        auto provider = CreateXiaozhiProvider();
        uint32_t sent_frames = 0;
        auto result = requested.load() ? Converse(*provider, audio, sent_frames) : Phase::Idle;
        requested.store(false);
        audio.EnableVoiceProcessing(false);
        provider->Close();
        audio.ResetDecoder();
        DrainCapture(audio);
        const auto wifi = dashboard_wifi::CurrentState();
        if (wifi == dashboard_wifi::State::Connected || wifi == dashboard_wifi::State::Connecting) {
            dashboard_wifi::Stop();
        }
        {
            std::lock_guard lock(view_mutex);
            if (end_action != EndAction::None) {
                result = end_action == EndAction::Skip ? Phase::Done : Phase::Idle;
            }
            session_pending = false;
            if (result == Phase::Idle || result == Phase::Failed) {
                view.transcript.clear();
                view.reply.clear();
            }
            view.finished_at_ms = esp_timer_get_time() / 1000;
            view.phase = result;
            ++view.revision;
        }
        ESP_LOGI(kTag, "Session ended: %d (Opus frames: sent %lu, queued for playback %lu)",
                 static_cast<int>(result), static_cast<unsigned long>(sent_frames),
                 static_cast<unsigned long>(received_frames.load()));
    }
}

}  // namespace

void Initialize(Application& app) {
    audio_service = &app.GetAudioService();
    audio_service->EnableLevelMeter();
    TaskHandle_t task = nullptr;
    if (xTaskCreate(Run, "dashboard_ai", 8192, &app.GetAudioService(), tskIDLE_PRIORITY + 2,
                    &task) != pdPASS) {
        ESP_LOGE(kTag, "Could not start conversation task");
        return;
    }
    worker.store(task);
    app.SetAudioSendReadyHandler([] { xTaskNotifyGive(worker); });
}

void Start() {
    std::lock_guard lock(view_mutex);
    if (worker == nullptr) {
        view.phase = Phase::Failed;
        ++view.revision;
        return;
    }
    if (session_pending) {
        return;
    }
    view = {.phase = Phase::Connecting, .revision = view.revision + 1};
    playback_origin_ms = audio_service->PlaybackMeterMs();
    session_pending = true;
    submit.store(false);
    end_action = EndAction::None;
    requested.store(true);
    dashboard_gatt_report_ai_started();
    xTaskNotifyGive(worker);
}

void Submit() {
    submit.store(true);
    if (worker != nullptr) {
        xTaskNotifyGive(worker);
    }
}

void Cancel() {
    std::lock_guard lock(view_mutex);
    end_action = EndAction::Cancel;
    if (!session_pending && view.phase == Phase::Done) {
        view = {.revision = view.revision + 1};
    }
    if (worker != nullptr) {
        requested.store(false);
        xTaskNotifyGive(worker);
    }
}

void Skip() {
    std::lock_guard lock(view_mutex);
    if (view.phase == Phase::Speaking && requested.exchange(false)) {
        end_action = EndAction::Skip;
        xTaskNotifyGive(worker);
    }
}

View Latest() {
    std::lock_guard lock(view_mutex);
    auto latest = view;
    if (latest.phase == Phase::Listening) {
        latest.level = audio_service->InputLevel();
    } else if (latest.phase == Phase::Speaking) {
        latest.level = audio_service->OutputLevel();
        latest.playback_ms = audio_service->PlaybackMeterMs() - playback_origin_ms;
    }
    return latest;
}

}  // namespace dashboard_ai

#endif
