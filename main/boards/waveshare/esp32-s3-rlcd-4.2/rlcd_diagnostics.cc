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

#elif CONFIG_WAVESHARE_RLCD_GRAPHICS_DIAGNOSTICS

#include <esp_log.h>

#include "dashboard_icons.h"

void CustomLcdDisplay::ShowGraphicsDiagnostics() {
    using dashboard_font::Size;
    using namespace dashboard_graphics;
    const auto canvas = Graphics();
    constexpr TextStyle centered{.align = Align::Center};
    constexpr TextStyle inverse{.ink = Ink::White, .align = Align::Center};
    constexpr Icon weather[] = {Icon::Sun,  Icon::Cloud, Icon::Partly,
                                Icon::Rain, Icon::Storm, Icon::Moon};
    constexpr const char* weather_names[] = {"Sun", "Cloud", "Partly", "Rain", "Storm", "Moon"};
    constexpr Icon utility[] = {Icon::Thermometer, Icon::Drop, Icon::Calendar, Icon::Todo,
                                Icon::Mic};
    constexpr const char* utility_names[] = {"Temp", "Humid", "Cal", "Task", "Mic"};

    canvas.Clear();
    canvas.Text("ไอคอนและรูปทรง 1 บิต", Size::Px20, 200, 25, 368, centered);
    canvas.Rect(16, 32, 368, 1);
    for (int i = 0; i < 6; ++i) {
        const int center = 40 + i * 64;
        DrawIcon(canvas, weather[i], center - 22, 38, 44);
        canvas.Text(weather_names[i], Size::Px16, center, 98, 62, centered);
        DrawIcon(canvas, weather[i], center - 10, 104, 20);
    }
    canvas.Rect(16, 127, 368, 1);
    for (int i = 0; i < 5; ++i) {
        const int center = 40 + i * 64;
        DrawIcon(canvas, utility[i], center - 18, 138, 36);
        canvas.Text(utility_names[i], Size::Px16, center, 192, 62, centered);
    }
    DrawBluetooth(canvas, 344, 147);
    DrawBluetooth(canvas, 366, 147, false);
    canvas.Text("BT", Size::Px16, 360, 192, 62, centered);
    DrawPageDots(canvas, 3, 6, 206);
    canvas.Rect(16, 216, 368, 1);

    canvas.Frame(22, 230, 35, 23, 2);
    canvas.Line(85, 253, 122, 231, 3);
    canvas.Ring(168, 241, 13, 3);
    canvas.Arc(232, 241, 12, -1.6, 2.2, 3);
    for (int i = 0; i < 3; ++i) {
        canvas.Dither(274 + i * 16, 231, 14, 22, (i + 1) * 4);
    }
    DrawIcon(canvas, Icon::CloudFilled, 339, 229, 40);

    canvas.RoundedRect(16, 267, 368, 23, 4);
    canvas.Text("พื้นดำ ตัวอักษรขาว", Size::Px16, 200, 283, 348, inverse);
    RLCD_Display();
    RLCD_SetLowPower(true);
    ESP_LOGI("rlcd_graphics",
             "Chart sent: weather icons at 20/44 px, utility icons, primitives and text");
}

#endif
