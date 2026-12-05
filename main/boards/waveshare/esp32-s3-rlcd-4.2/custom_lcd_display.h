#ifndef __CUSTOM_LCD_DISPLAY_H__
#define __CUSTOM_LCD_DISPLAY_H__

#include <driver/gpio.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/queue.h>
#include "dashboard_canvas.h"
#include "lcd_display.h"
#include "sdkconfig.h"

#if CONFIG_WAVESHARE_RLCD_DASHBOARD_BLE
#include "dashboard_pages.h"
#include "dashboard_rotation.h"
#endif

enum ColorSelection {
    ColorBlack = 0,    
    ColorWhite = 0xff
};

typedef struct {
    uint8_t mosi;
    uint8_t scl;
    uint8_t dc;
    uint8_t cs;
    uint8_t rst;
} spi_display_config_t;

class CustomLcdDisplay : public LcdDisplay {
private:
    esp_lcd_panel_io_handle_t io_handle = NULL;
    const char         *TAG                 = "CustomDisplay";
    int                 mosi_;
    int                 scl_;
    int                 dc_;
    int                 cs_;
    int                 rst_;
    int                 width_;
    int                 height_;
    uint8_t* framebuffer_ = nullptr;
    size_t framebuffer_size_;
    SemaphoreHandle_t transfer_done_ = nullptr;
    bool low_power_ = false;
    void Set_ResetIOLevel(uint8_t level);
    void RLCD_SendCommand(uint8_t Reg);
    void RLCD_SendData(uint8_t Data);
    void RLCD_Reset(void);
    void RLCD_Init();
    void SetPanelLowPower(bool enable);
    void WritePanelWindow(uint8_t column_start, uint8_t column_end, uint8_t page_start,
                          uint8_t page_end, const uint8_t* pixels, size_t size);
    static void Lvgl_flush_cb(lv_display_t * disp, const lv_area_t * area, uint8_t * color_p);

#if CONFIG_WAVESHARE_RLCD_DASHBOARD_BLE
    static constexpr size_t kButtonQueueDepth = 8;
    lv_timer_t* dashboard_timer_ = nullptr;
    // Button callbacks run on the timer task, so they enqueue events for the LVGL task.
    StaticQueue_t button_queue_storage_{};
    uint8_t button_queue_buffer_[kButtonQueueDepth * sizeof(dashboard_rotation::ButtonEvent)]{};
    QueueHandle_t button_queue_ = nullptr;
    dashboard_rotation::Rotation rotation_;
    dashboard_pages::Page drawn_page_ = dashboard_pages::Page::Home;
    int64_t drawn_minute_ = -2;
    std::optional<time_t> drawn_wall_time_;
    uint8_t* clock_transfer_ = nullptr;
    int64_t last_draw_ms_ = 0;
    int64_t panel_ready_ms_ = 0;
    int64_t offline_since_ms_ = 0;
    int64_t drawn_offline_minutes_ = -1;
    int32_t drawn_suffix_ = -1;
    bool drawn_online_ = false;
    std::string_view drawn_wifi_;
    uint32_t drawn_ai_revision_ = 0;
    size_t ai_answer_page_ = 0;
    size_t drawn_ai_answer_page_ = 0;
    int64_t ai_page_read_at_ms_ = 0;
    bool ai_animated_ = false;
    dashboard_snapshot::Snapshot drawn_snapshot_;
    dashboard_room::Sample drawn_room_;
    int drawn_utc_offset_minutes_ = 0;
    std::optional<time_t> drawn_last_sync_;
    std::optional<int64_t> drawn_room_age_minutes_;
    dashboard_room::History room_history_;
    void DrawDashboard();
    void DisplayHomeClock();
#endif

public:
    CustomLcdDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel,
                  int width, int height, int offset_x, int offset_y,
                  bool mirror_x, bool mirror_y, bool swap_xy,spi_display_config_t spiconfig,spi_host_device_t spi_host = SPI3_HOST);
    ~CustomLcdDisplay();
    // Call drawing and power operations from the same owner as the panel flush.
    void RLCD_ColorClear(uint8_t color);
    void RLCD_Display();
    void RLCD_SetPixel(int x, int y, uint8_t color);
    void RLCD_FillRect(int x, int y, int width, int height, uint8_t color);
    void RLCD_SetLowPower(bool enable);
    int RLCD_DrawText(std::string_view text, dashboard_font::Size size, int x, int baseline,
                      int max_width);
    dashboard_graphics::Canvas Graphics();

#if CONFIG_WAVESHARE_RLCD_DASHBOARD_BLE
    // Safe to call from a button callback; the LVGL task applies the request.
    void RequestDashboardButton(dashboard_rotation::ButtonEvent event);
#endif

#if CONFIG_WAVESHARE_RLCD_DIAGNOSTICS
    void StartDiagnostics();
#elif CONFIG_WAVESHARE_RLCD_THAI_DIAGNOSTICS
    void ShowThaiFontDiagnostics();
#elif CONFIG_WAVESHARE_RLCD_GRAPHICS_DIAGNOSTICS
    void ShowGraphicsDiagnostics();
#endif
};

#endif
