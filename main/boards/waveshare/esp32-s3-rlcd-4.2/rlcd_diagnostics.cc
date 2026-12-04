#include "custom_lcd_display.h"

#if CONFIG_WAVESHARE_RLCD_DIAGNOSTICS

#include <esp_err.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/task.h>

#include "config.h"

namespace {

constexpr char kTag[] = "rlcd_diagnostics";

void CountFrame(void* context) {
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR(static_cast<TaskHandle_t>(context), &woken);
    if (woken == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

void MeasureRefresh(const char* mode, int duration_ms) {
    ulTaskNotifyTake(pdTRUE, 0);
    const int64_t start = esp_timer_get_time();
    vTaskDelay(pdMS_TO_TICKS(duration_ms));
    const unsigned frames = ulTaskNotifyTake(pdTRUE, 0);
    const double hz = frames * 1000000.0 / (esp_timer_get_time() - start);
    ESP_LOGI(kTag, "%s: %u TE edges, %.1f Hz", mode, frames, hz);
}

void DrawPattern(CustomLcdDisplay& panel) {
    constexpr int inset = 12;
    constexpr int stroke = 3;
    constexpr int width = RLCD_WIDTH - 2 * inset;
    constexpr int height = RLCD_HEIGHT - 2 * inset;
    // Keep a white margin between the test frame and the black bezel.
    panel.RLCD_FillRect(inset, inset, width, stroke, ColorBlack);
    panel.RLCD_FillRect(inset, inset + height - stroke, width, stroke, ColorBlack);
    panel.RLCD_FillRect(inset, inset, stroke, height, ColorBlack);
    panel.RLCD_FillRect(inset + width - stroke, inset, stroke, height, ColorBlack);
    panel.RLCD_FillRect(36, 44, 100, 70, ColorBlack);
    panel.RLCD_FillRect(240, 172, 124, 82, ColorBlack);
    panel.RLCD_FillRect(248, 180, 108, 66, ColorWhite);
}

void RunDiagnostics(void* context) {
    auto& panel = *static_cast<CustomLcdDisplay*>(context);
    const gpio_config_t te_config = {
        .pin_bit_mask = 1ULL << RLCD_TE_PIN,
        .mode = GPIO_MODE_INPUT,
        .intr_type = GPIO_INTR_POSEDGE,
    };
    ESP_ERROR_CHECK(gpio_config(&te_config));
    const esp_err_t result = gpio_install_isr_service(0);
    if (result != ESP_ERR_INVALID_STATE) {
        ESP_ERROR_CHECK(result);
    }
    ESP_ERROR_CHECK(gpio_isr_handler_add(RLCD_TE_PIN, CountFrame, xTaskGetCurrentTaskHandle()));

    panel.RLCD_ColorClear(ColorWhite);
    panel.RLCD_Display();
    ESP_LOGI(kTag, "Cleared 400x300 panel");
    vTaskDelay(pdMS_TO_TICKS(1500));

    DrawPattern(panel);
    panel.RLCD_Display();
    MeasureRefresh("HPM", 2000);
    panel.RLCD_SetLowPower(true);
    MeasureRefresh("LPM (retained pattern)", 4000);

    panel.RLCD_ColorClear(ColorWhite);
    panel.RLCD_Display();
    MeasureRefresh("HPM (cleared again)", 2000);

    DrawPattern(panel);
    panel.RLCD_FillRect(60, 64, 52, 30, ColorWhite);
    panel.RLCD_Display();
    panel.RLCD_SetLowPower(true);
    ESP_ERROR_CHECK(gpio_isr_handler_remove(RLCD_TE_PIN));
    ESP_LOGI(kTag, "Revised pattern sent; panel left in LPM");
    vTaskDelete(nullptr);
}

}  // namespace

void CustomLcdDisplay::StartDiagnostics() {
    ESP_ERROR_CHECK(xTaskCreate(RunDiagnostics, "rlcd_diag", 4096, this, 3, nullptr) == pdPASS
                        ? ESP_OK
                        : ESP_ERR_NO_MEM);
}

#elif CONFIG_WAVESHARE_RLCD_THAI_DIAGNOSTICS

#include <esp_log.h>

void CustomLcdDisplay::ShowThaiFontDiagnostics() {
    using dashboard_font::Size;
    constexpr std::string_view kSample = "ที่ ผู้ นี้ น้ำ เก่ง ปู่ 08:30";
    constexpr std::string_view kTitle = "ประชุมทีม: เตรียมเอกสารสำหรับผู้เข้าร่วมพรุ่งนี้ 14:30";
    constexpr Size kSizes[] = {Size::Px16, Size::Px18, Size::Px20, Size::Px22};
    constexpr const char* kLabels[] = {"16 px", "18 px", "20 px", "22 px"};

    RLCD_ColorClear(ColorWhite);
    for (int row = 0; row < 4; ++row) {
        const int baseline = 36 + row * 46;
        RLCD_DrawText(kLabels[row], Size::Px16, 16, baseline, 50);
        RLCD_DrawText(kSample, kSizes[row], 74, baseline, 312);
    }

    constexpr int kLimits[] = {160, 310};
    for (int row = 0; row < 2; ++row) {
        const int top = 201 + row * 43;
        const int limit = kLimits[row];
        RLCD_FillRect(15, top, limit + 2, 1, ColorBlack);
        RLCD_FillRect(15, top + 38, limit + 2, 1, ColorBlack);
        RLCD_FillRect(15, top, 1, 39, ColorBlack);
        RLCD_FillRect(16 + limit, top, 1, 39, ColorBlack);
        const auto fit = dashboard_font::Fit(kTitle, Size::Px20, limit);
        const int drawn = RLCD_DrawText(kTitle, Size::Px20, 16, top + 27, limit);
        ESP_LOGI("thai_font", "Label: limit=%d, width=%d, fitted=%d, ellipsis=%s", limit,
                 dashboard_font::Measure(kTitle, Size::Px20), drawn, fit.ellipsis ? "yes" : "no");
    }
    RLCD_Display();
    RLCD_SetLowPower(true);
    ESP_LOGI("thai_font", "Chart sent: 16/18/20/22 px; two UTF-8 labels fitted");
}

#endif
