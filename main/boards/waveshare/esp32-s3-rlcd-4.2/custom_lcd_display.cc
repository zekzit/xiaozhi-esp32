#include "custom_lcd_display.h"
#include <esp_err.h>
#include <esp_heap_caps.h>
#include <esp_lcd_panel_io.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include "assets/lang_config.h"
#include "board.h"
#include "config.h"
#include "dashboard_clock.h"
#include "esp_lvgl_port.h"
#include "lcd_display.h"
#include "settings.h"

namespace {
constexpr uint8_t kFirstPanelColumn = 0x12;
constexpr uint8_t kLastPanelColumn = 0x2A;
constexpr uint8_t kLastPanelPage = 0xC7;
constexpr int kEnterLpmMs = 100;
constexpr int kExitLpmMs = 300;
}  // namespace

#if CONFIG_WAVESHARE_RLCD_DASHBOARD_BLE
#include <esp_app_desc.h>
#include <esp_timer.h>
#include "dashboard_gatt.h"
#include "dashboard_wifi.h"
#include "dashboard_ai.h"
#endif

void CustomLcdDisplay::Lvgl_flush_cb(lv_display_t * disp, const lv_area_t * area, uint8_t * color_p)
{
#if !CONFIG_WAVESHARE_RLCD_DIAGNOSTICS && !CONFIG_WAVESHARE_RLCD_THAI_DIAGNOSTICS && \
    !CONFIG_WAVESHARE_RLCD_GRAPHICS_DIAGNOSTICS && !CONFIG_WAVESHARE_RLCD_DASHBOARD_BLE
    auto* panel = static_cast<CustomLcdDisplay*>(lv_display_get_user_data(disp));
    auto* pixels = reinterpret_cast<const uint16_t*>(color_p);
    for (int y = area->y1; y <= area->y2; ++y) {
        for (int x = area->x1; x <= area->x2; ++x) {
            panel->RLCD_SetPixel(x, y, *pixels++ < 0x7fff ? ColorBlack : ColorWhite);
        }
    }
    panel->RLCD_Display();
#endif
    lv_display_flush_ready(disp);
}

#if CONFIG_WAVESHARE_RLCD_DASHBOARD_BLE
namespace {

using dashboard_pages::Page;
constexpr int kDashboardPeriodMs = 50;
constexpr int kAiFramePeriodMs = 31;
constexpr int64_t kAiAnswerHoldMs = 15'000;
constexpr int64_t kPanelIdleMs = 1'000;

// In landscape the ST7305 column addresses run bottom to top in groups of
// 12 pixels (three bytes). Each page spans two screen X coordinates.
constexpr int kPanelHeight = 300;
constexpr int kBytesPerPage = kPanelHeight / 4;
constexpr auto kClock = dashboard_pages::kHomeClockWindow;
constexpr int kClockColumnStart = (kPanelHeight - kClock.y - kClock.height) / 12;
constexpr int kClockColumnEnd = (kPanelHeight - 1 - kClock.y) / 12;
constexpr int kClockPageStart = kClock.x / 2;
constexpr int kClockPageEnd = (kClock.x + kClock.width - 1) / 2;
constexpr int kClockBytesPerPage = (kClockColumnEnd - kClockColumnStart + 1) * 3;
constexpr size_t kClockTransferSize = (kClockPageEnd - kClockPageStart + 1) * kClockBytesPerPage;

const char* PageName(Page page) {
    switch (page) {
        case Page::Home:
            return "home";
        case Page::Weather:
            return "weather";
        case Page::Calendar:
            return "calendar";
        case Page::Todo:
            return "todo";
        case Page::Room:
            return "room";
        case Page::Ai:
            return "ai";
        case Page::Status:
            return "status";
    }
    return "unknown";
}

const char* ButtonName(dashboard_rotation::ButtonEvent event) {
    switch (event) {
        case dashboard_rotation::ButtonEvent::KeyShort:
            return "key_short";
        case dashboard_rotation::ButtonEvent::KeyLong:
            return "key_long";
        case dashboard_rotation::ButtonEvent::BootShort:
            return "boot_short";
        case dashboard_rotation::ButtonEvent::BootLong:
            return "boot_long";
    }
    return "unknown";
}

std::string_view WifiLabel(dashboard_wifi::State state) {
    switch (state) {
        case dashboard_wifi::State::Off:
            return "ปิด";
        case dashboard_wifi::State::Connecting:
            return "กำลังเชื่อมต่อ";
        case dashboard_wifi::State::Connected:
            return "เชื่อมต่อแล้ว";
        case dashboard_wifi::State::MissingCredentials:
            return "ยังไม่ได้ตั้งค่า";
        case dashboard_wifi::State::Failed:
            return "เชื่อมต่อไม่ได้";
    }
    return {};
}

dashboard_rotation::AiPhase RotationPhase(dashboard_ai::Phase phase) {
    using dashboard_ai::Phase;
    using dashboard_rotation::AiPhase;
    switch (phase) {
        case Phase::Listening:
            return AiPhase::Listening;
        case Phase::Connecting:
        case Phase::Thinking:
            return AiPhase::Thinking;
        case Phase::Speaking:
            return AiPhase::Speaking;
        case Phase::Done:
            return AiPhase::Done;
        default:
            return AiPhase::Idle;
    }
}

}  // namespace

void CustomLcdDisplay::RequestDashboardButton(dashboard_rotation::ButtonEvent event) {
    if (button_queue_ && xQueueSend(button_queue_, &event, 0) != pdTRUE) {
        ESP_LOGW(TAG, "Button queue full; dropped %s", ButtonName(event));
    }
}

void CustomLcdDisplay::DrawDashboard() {
    const int64_t now_ms = esp_timer_get_time() / 1000;
    const Page previous_page = rotation_.CurrentPage();
    const auto clock = dashboard_clock::Read();
    auto wall_time = clock.utc;
    bool night_mode = false;
    if (wall_time) {
        *wall_time += clock.offset_minutes * 60;
        // wall_time is the UTC epoch adjusted to the same local time shown on screen.
        const int hour = (*wall_time / 3600) % 24;
        night_mode = hour >= 22 || hour < 6;
    }
    if (rotation_.SetNightMode(night_mode, now_ms)) {
        ESP_LOGI(TAG, "Night mode %s", night_mode ? "on" : "off");
    }
    Page page = rotation_.CurrentPage();
    bool had_button = false;
    dashboard_rotation::ButtonEvent event;
    dashboard_ai::View ai;
#if !CONFIG_WAVESHARE_RLCD_AUDIO_DIAGNOSTICS
    if (page == Page::Ai) {
        ai = dashboard_ai::Latest();
    }
#endif
    while (button_queue_ && xQueueReceive(button_queue_, &event, 0) == pdTRUE) {
        had_button = true;
        const bool more = event == dashboard_rotation::ButtonEvent::KeyShort &&
                          ai.phase == dashboard_ai::Phase::Done &&
                          dashboard_pages::HasMoreAiPages(ai, ai_answer_page_);
        const auto result = rotation_.HandleButton(event, now_ms, RotationPhase(ai.phase), more);
        page = result.page;
        ESP_LOGI(TAG, "Button %s -> %s", ButtonName(event), PageName(page));
#if !CONFIG_WAVESHARE_RLCD_AUDIO_DIAGNOSTICS
        using dashboard_rotation::AiCommand;
        switch (result.ai) {
            case AiCommand::StartListening:
                ai_answer_page_ = 0;
                ai_page_read_at_ms_ = 0;
                dashboard_ai::Start();
                break;
            case AiCommand::Send:
                dashboard_ai::Submit();
                break;
            case AiCommand::Cancel:
                dashboard_ai::Cancel();
                break;
            case AiCommand::Skip:
                dashboard_ai::Skip();
                break;
            case AiCommand::NextPage:
                ++ai_answer_page_;
                ai_page_read_at_ms_ = now_ms;
                break;
            default:
                break;
        }
        ai = dashboard_ai::Latest();
#endif
        if (event == dashboard_rotation::ButtonEvent::BootLong) {
            dashboard_gatt_request_refresh();
        }
    }
    if (!had_button) {
        if (!night_mode && page == Page::Ai && ai.phase == dashboard_ai::Phase::Done &&
            now_ms - std::max(ai.finished_at_ms, ai_page_read_at_ms_) >= kAiAnswerHoldMs) {
            page = rotation_.Show(Page::Home, now_ms);
        } else {
            page = rotation_.Update(now_ms,
                                    RotationPhase(ai.phase) != dashboard_rotation::AiPhase::Idle);
        }
        if (page != previous_page) {
            ESP_LOGI(TAG, "Rotated to %s", PageName(page));
        }
    }

#if !CONFIG_WAVESHARE_RLCD_AUDIO_DIAGNOSTICS
    if (page != Page::Ai && previous_page == Page::Ai) {
        dashboard_ai::Cancel();
    }
#endif
    const int64_t minute = wall_time ? *wall_time / 60 : -1;
    const auto snapshot = dashboard_snapshot::Latest();
    const bool online = dashboard_gatt_online();
    // Measure offline time with uptime, independent of RTC or PC clock corrections.
    const int64_t offline_minutes =
        online || drawn_online_ ? 0 : (now_ms - offline_since_ms_) / 60'000;
    const int32_t suffix = page == Page::Status ? dashboard_gatt_name_suffix() : -1;
    const auto wifi_state = dashboard_wifi::CurrentState();
    const auto wifi = WifiLabel(wifi_state);
    using dashboard_ai::Phase;
    const bool animate = page == Page::Ai &&
                         (ai.phase == Phase::Connecting || ai.phase == Phase::Listening ||
                          ai.phase == Phase::Thinking || ai.phase == Phase::Speaking);
    if (animate != ai_animated_) {
        lv_timer_set_period(dashboard_timer_, animate ? kAiFramePeriodMs : kDashboardPeriodMs);
        ai_animated_ = animate;
    }

    bool content_changed = false;
    auto room = (page == Page::Home || page == Page::Room || page == Page::Status)
                    ? dashboard_room::Latest()
                    : dashboard_room::Sample{};
    std::optional<int64_t> room_age_minutes;
    if (page == Page::Status && room.last_success_ms) {
        room_age_minutes = (now_ms - *room.last_success_ms) / 60'000;
    }
    switch (page) {
        case Page::Home:
            content_changed =
                drawn_snapshot_.weather != snapshot.weather ||
                drawn_snapshot_.events != snapshot.events ||
                drawn_snapshot_.todos != snapshot.todos ||
                drawn_offline_minutes_ != offline_minutes || drawn_room_.reading != room.reading;
            break;
        case Page::Status:
            content_changed = drawn_minute_ != minute || drawn_snapshot_ != snapshot ||
                              drawn_suffix_ != suffix || drawn_wifi_ != wifi ||
                              drawn_utc_offset_minutes_ != clock.offset_minutes ||
                              drawn_last_sync_ != clock.last_sync ||
                              drawn_room_age_minutes_ != room_age_minutes ||
                              drawn_room_.reading.has_value() != room.reading.has_value();
            break;
        case Page::Calendar:
            content_changed = drawn_minute_ != minute || drawn_snapshot_.events != snapshot.events;
            break;
        case Page::Weather:
            content_changed = drawn_snapshot_.weather != snapshot.weather;
            break;
        case Page::Room:
            content_changed = drawn_snapshot_.weather != snapshot.weather ||
                              drawn_room_.revision != room.revision;
            break;
        case Page::Todo:
            content_changed = drawn_snapshot_.todos != snapshot.todos;
            break;
        case Page::Ai:
            content_changed = animate || had_button || drawn_wifi_ != wifi ||
                              drawn_ai_revision_ != ai.revision ||
                              drawn_ai_answer_page_ != ai_answer_page_;
            break;
    }
    const bool same_view = page == drawn_page_ && online == drawn_online_ && !content_changed;
    if (same_view && (page != Page::Home || drawn_minute_ == minute)) {
        if (!low_power_ && now_ms >= panel_ready_ms_ && now_ms - last_draw_ms_ >= kPanelIdleMs) {
            SetPanelLowPower(true);
            panel_ready_ms_ = esp_timer_get_time() / 1000 + kEnterLpmMs;
        }
        return;
    }

    // Keep processing buttons and snapshots while the controller switches modes.
    if (now_ms < panel_ready_ms_) {
        return;
    }
    if (low_power_) {
        SetPanelLowPower(false);
        panel_ready_ms_ = esp_timer_get_time() / 1000 + kExitLpmMs;
        return;
    }

    if (same_view && page == Page::Home && drawn_wall_time_ && wall_time &&
        dashboard_pages::DrawHomeClockOnly(Graphics(), snapshot, *drawn_wall_time_, *wall_time)) {
        DisplayHomeClock();
        drawn_minute_ = minute;
        drawn_wall_time_ = wall_time;
        last_draw_ms_ = esp_timer_get_time() / 1000;
        return;
    }

    dashboard_pages::SystemStatus status{};
    status.online = online;
    status.offline_minutes = offline_minutes;
    status.wifi = wifi;
    status.ai = &ai;
    status.uptime_ms = now_ms;
    status.ai_page = ai_answer_page_;
    char device[sizeof("Desk-Dash-FFFF")] = {};
    if (suffix >= 0) {
        const unsigned hex_suffix = static_cast<uint16_t>(suffix);
        std::snprintf(device, sizeof(device), "Desk-Dash-%04X", hex_suffix);
        status.device = device;
    }
    if (page == Page::Status) {
        status.version = esp_app_get_description()->version;
        status.utc_offset_minutes = clock.offset_minutes;
        status.last_sync = clock.last_sync;
        status.room_age_minutes = room_age_minutes;
        int8_t rssi;
        if (online && dashboard_gatt_read_rssi(&rssi) && rssi != 127) {
            status.rssi = rssi;
        }
    }
    const dashboard_room::History* history = nullptr;
    if (page == Page::Room) {
        room = dashboard_room::ReadHistory(room_history_);
        history = &room_history_;
    }
    dashboard_pages::Draw(Graphics(), page, snapshot, wall_time, status, room.reading, history);
    RLCD_Display();
    last_draw_ms_ = esp_timer_get_time() / 1000;
    if (online != drawn_online_) {
        if (!online) {
            offline_since_ms_ = now_ms;
        }
        ESP_LOGI(TAG, "Dashboard PC %s", online ? "online" : "offline");
    }
    drawn_page_ = page;
    drawn_minute_ = minute;
    drawn_wall_time_ = wall_time;
    drawn_online_ = online;
    drawn_offline_minutes_ = offline_minutes;
    drawn_suffix_ = suffix;
    drawn_wifi_ = wifi;
    drawn_ai_revision_ = ai.revision;
    drawn_ai_answer_page_ = ai_answer_page_;
    drawn_snapshot_ = snapshot;
    drawn_room_ = room;
    drawn_utc_offset_minutes_ = clock.offset_minutes;
    drawn_last_sync_ = clock.last_sync;
    drawn_room_age_minutes_ = room_age_minutes;
}

void CustomLcdDisplay::DisplayHomeClock() {
    uint8_t* destination = clock_transfer_;
    for (int page = kClockPageStart; page <= kClockPageEnd; ++page) {
        const auto* source = framebuffer_ + page * kBytesPerPage + kClockColumnStart * 3;
        std::memcpy(destination, source, kClockBytesPerPage);
        destination += kClockBytesPerPage;
    }
    WritePanelWindow(kFirstPanelColumn + kClockColumnStart, kFirstPanelColumn + kClockColumnEnd,
                     kClockPageStart, kClockPageEnd, clock_transfer_, kClockTransferSize);
    ESP_LOGD(TAG, "Clock window: %u bytes", static_cast<unsigned>(kClockTransferSize));
}
#endif

CustomLcdDisplay::CustomLcdDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel,
                                   int width, int height, int offset_x, int offset_y, bool mirror_x,
                                   bool mirror_y, bool swap_xy, spi_display_config_t spiconfig,
                                   spi_host_device_t spi_host)
    : LcdDisplay(panel_io, panel, width, height),
      mosi_(spiconfig.mosi),
      scl_(spiconfig.scl),
      dc_(spiconfig.dc),
      cs_(spiconfig.cs),
      rst_(spiconfig.rst),
      width_(width),
      height_(height),
      framebuffer_size_(static_cast<size_t>(width) * height / 8) {
    ESP_LOGI(TAG, "Initialize SPI");
	esp_err_t        ret;
    spi_bus_config_t buscfg   = {};
    int              transfer = width_ * height_;
    buscfg.miso_io_num                   = -1;
    buscfg.mosi_io_num                   = mosi_;
    buscfg.sclk_io_num                   = scl_;
    buscfg.quadwp_io_num                 = -1;
    buscfg.quadhd_io_num                 = -1;
    buscfg.max_transfer_sz = framebuffer_size_;
    ret                                  = spi_bus_initialize(spi_host, &buscfg, SPI_DMA_CH_AUTO);
    ESP_ERROR_CHECK(ret);
    esp_lcd_panel_io_spi_config_t io_config = {};
    io_config.dc_gpio_num = static_cast<gpio_num_t>(dc_);
    io_config.cs_gpio_num = static_cast<gpio_num_t>(cs_);
    io_config.pclk_hz = 24 * 1000 * 1000;  // Waveshare's ST7305 example rate.
    io_config.lcd_cmd_bits = 8;
    io_config.lcd_param_bits = 8;
    io_config.spi_mode = 0;
    io_config.trans_queue_depth = 1;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)spi_host, &io_config, &io_handle));
    transfer_done_ = xSemaphoreCreateBinary();
    assert(transfer_done_);
    const esp_lcd_panel_io_callbacks_t callbacks = {
        .on_color_trans_done =
            [](esp_lcd_panel_io_handle_t, esp_lcd_panel_io_event_data_t*, void* context) {
                BaseType_t woken = pdFALSE;
                xSemaphoreGiveFromISR(static_cast<SemaphoreHandle_t>(context), &woken);
                return woken == pdTRUE;
            },
    };
    ESP_ERROR_CHECK(
        esp_lcd_panel_io_register_event_callbacks(io_handle, &callbacks, transfer_done_));
    gpio_config_t gpio_conf = {};
    gpio_conf.intr_type     = GPIO_INTR_DISABLE;
    gpio_conf.mode          = GPIO_MODE_OUTPUT;
    gpio_conf.pin_bit_mask  = (0x1ULL << rst_);
    gpio_conf.pull_down_en  = GPIO_PULLDOWN_DISABLE;
    gpio_conf.pull_up_en    = GPIO_PULLUP_ENABLE;
    ESP_ERROR_CHECK_WITHOUT_ABORT(gpio_config(&gpio_conf));
    Set_ResetIOLevel(1);

    framebuffer_ = static_cast<uint8_t*>(heap_caps_malloc(framebuffer_size_, MALLOC_CAP_DMA));
    assert(framebuffer_);

    ESP_LOGI(TAG, "Initialize LVGL library");
    lv_init();
    lvgl_port_cfg_t port_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    port_cfg.task_priority   = 2;
    port_cfg.timer_period_ms = 50;
    lvgl_port_init(&port_cfg);
    lvgl_port_lock(0);

    display_ = lv_display_create(width, height); /* 以水平和垂直分辨率（像素）进行基本初始化 */
    lv_display_set_flush_cb(display_, Lvgl_flush_cb);
    lv_display_set_user_data(display_, this);
	size_t lvgl_buffer_size = LV_COLOR_FORMAT_GET_SIZE(LV_COLOR_FORMAT_RGB565) * transfer;
	uint8_t *lvgl_buffer1 = (uint8_t *) heap_caps_malloc(lvgl_buffer_size, MALLOC_CAP_SPIRAM);
    assert(lvgl_buffer1);
	lv_display_set_buffers(display_, lvgl_buffer1, NULL, lvgl_buffer_size, LV_DISPLAY_RENDER_MODE_PARTIAL);

    ESP_LOGI(TAG, "RLCD init");
    RLCD_Init();
#if CONFIG_WAVESHARE_RLCD_DIAGNOSTICS
    StartDiagnostics();
#elif CONFIG_WAVESHARE_RLCD_THAI_DIAGNOSTICS
    ShowThaiFontDiagnostics();
#elif CONFIG_WAVESHARE_RLCD_GRAPHICS_DIAGNOSTICS
    ShowGraphicsDiagnostics();
#elif CONFIG_WAVESHARE_RLCD_DASHBOARD_BLE
    assert(width_ == (kLastPanelPage + 1) * 2 && height_ == kPanelHeight);
    clock_transfer_ = static_cast<uint8_t*>(heap_caps_malloc(kClockTransferSize, MALLOC_CAP_DMA));
    assert(clock_transfer_);
    button_queue_ = xQueueCreateStatic(kButtonQueueDepth, sizeof(dashboard_rotation::ButtonEvent),
                                       button_queue_buffer_, &button_queue_storage_);
    assert(button_queue_);
    // The LVGL task owns the panel here, as it does for the ordinary flush.
    dashboard_timer_ = lv_timer_create(
        [](lv_timer_t* timer) {
            static_cast<CustomLcdDisplay*>(lv_timer_get_user_data(timer))->DrawDashboard();
        },
        kDashboardPeriodMs, this);
    assert(dashboard_timer_);
    lv_timer_ready(dashboard_timer_);
#endif

    lvgl_port_unlock();
    if (display_ == nullptr) {
        ESP_LOGE(TAG, "Failed to add display");
        return;
    }

    // Note: SetupUI() should be called by Application::Initialize(), not in constructor
    // to ensure lvgl objects are created after the display is fully initialized.
}

CustomLcdDisplay::~CustomLcdDisplay() {
#if CONFIG_WAVESHARE_RLCD_DASHBOARD_BLE
    if (dashboard_timer_) {
        lvgl_port_lock(0);
        lv_timer_delete(dashboard_timer_);
        lvgl_port_unlock();
    }
    if (button_queue_) {
        vQueueDelete(button_queue_);
    }
    heap_caps_free(clock_transfer_);
#endif
    ESP_ERROR_CHECK(esp_lcd_panel_io_del(io_handle));
    vSemaphoreDelete(transfer_done_);
    heap_caps_free(framebuffer_);
}

void CustomLcdDisplay::Set_ResetIOLevel(uint8_t level) {
    gpio_set_level((gpio_num_t) rst_, level ? 1 : 0);
}

void CustomLcdDisplay::RLCD_SendCommand(uint8_t Reg) {
    ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(io_handle, Reg, NULL, 0));
}

void CustomLcdDisplay::RLCD_SendData(uint8_t Data) {
    ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(io_handle, -1, &Data, 1));
}

void CustomLcdDisplay::RLCD_Reset(void) {
    Set_ResetIOLevel(1);
    vTaskDelay(pdMS_TO_TICKS(50));
    Set_ResetIOLevel(0);
    vTaskDelay(pdMS_TO_TICKS(20));
    Set_ResetIOLevel(1);
    vTaskDelay(pdMS_TO_TICKS(50));
}

void CustomLcdDisplay::RLCD_ColorClear(uint8_t color) {
    memset(framebuffer_, color ? 0xff : 0, framebuffer_size_);
}

void CustomLcdDisplay::RLCD_Init() {
    RLCD_Reset();

    RLCD_SendCommand(0xD6);  // NVM Load Control
	RLCD_SendData(0x17);
	RLCD_SendData(0x02);

	RLCD_SendCommand(0xD1); //Booster Enable
	RLCD_SendData(0x01);

	RLCD_SendCommand(0xC0); //Gate Voltage Control
	RLCD_SendData(0x11);   
	RLCD_SendData(0x04);   

	RLCD_SendCommand(0xC1); //VSHP Setting
	RLCD_SendData(0x69);
	RLCD_SendData(0x69);
	RLCD_SendData(0x69);
	RLCD_SendData(0x69);

	RLCD_SendCommand(0xC2);
	RLCD_SendData(0x19);
	RLCD_SendData(0x19);
	RLCD_SendData(0x19);
	RLCD_SendData(0x19);

	RLCD_SendCommand(0xC4);
	RLCD_SendData(0x4B);
	RLCD_SendData(0x4B);
	RLCD_SendData(0x4B);
	RLCD_SendData(0x4B);

	RLCD_SendCommand(0xC5);
	RLCD_SendData(0x19);
	RLCD_SendData(0x19);
	RLCD_SendData(0x19);
	RLCD_SendData(0x19);

	RLCD_SendCommand(0xD8);
    RLCD_SendData(0xA6);  // Oscillator setting for 32 Hz HPM.
    RLCD_SendData(0xE9);

	RLCD_SendCommand(0xB2);
    RLCD_SendData(0x12);  // 32 Hz HPM, 1 Hz LPM.

    RLCD_SendCommand(0xB3);
	RLCD_SendData(0xE5);
	RLCD_SendData(0xF6);
	RLCD_SendData(0x05);
	RLCD_SendData(0x46);
	RLCD_SendData(0x77);
	RLCD_SendData(0x77);
	RLCD_SendData(0x77);
	RLCD_SendData(0x77);
	RLCD_SendData(0x76);
	RLCD_SendData(0x45);

	RLCD_SendCommand(0xB4);
	RLCD_SendData(0x05);
	RLCD_SendData(0x46);
	RLCD_SendData(0x77);
	RLCD_SendData(0x77);
	RLCD_SendData(0x77);
	RLCD_SendData(0x77);
	RLCD_SendData(0x76);
	RLCD_SendData(0x45);

	RLCD_SendCommand(0x62);
	RLCD_SendData(0x32);
	RLCD_SendData(0x03);
	RLCD_SendData(0x1F);

	RLCD_SendCommand(0xB7);
	RLCD_SendData(0x13);

	RLCD_SendCommand(0xB0);
	RLCD_SendData(0x64);

	RLCD_SendCommand(0x11); 
	vTaskDelay(pdMS_TO_TICKS(200));     
	RLCD_SendCommand(0xC9);
	RLCD_SendData(0x00);

	RLCD_SendCommand(0x36);
	RLCD_SendData(0x48); 

	RLCD_SendCommand(0x3A);
	RLCD_SendData(0x11); 

	RLCD_SendCommand(0xB9);
	RLCD_SendData(0x20);

	RLCD_SendCommand(0xB8);
	RLCD_SendData(0x29);

	RLCD_SendCommand(0x21);

	RLCD_SendCommand(0x2A); 
	RLCD_SendData(0x12);
	RLCD_SendData(0x2A);

	RLCD_SendCommand(0x2B); 
	RLCD_SendData(0x00);
	RLCD_SendData(0xC7);

	RLCD_SendCommand(0x35);
	RLCD_SendData(0x00);

	RLCD_SendCommand(0xD0);
	RLCD_SendData(0xFF);

	RLCD_SendCommand(0x38);
	RLCD_SendCommand(0x29);

    RLCD_ColorClear(ColorWhite);
}

void CustomLcdDisplay::RLCD_SetPixel(int x, int y, uint8_t color) {
    if (x < 0 || x >= width_ || y < 0 || y >= height_) {
        return;
    }
    size_t index;
    unsigned bit;
    if (width_ == 400) {
        // Landscape: each byte holds a 2x4 tile, with Y running backwards.
        const unsigned inverted_y = height_ - 1 - y;
        index = (x / 2) * (height_ / 4) + inverted_y / 4;
        bit = (inverted_y % 4) * 2 + x % 2;
    } else {
        // Portrait: each byte holds a 4x2 tile.
        index = (y / 2) * (width_ / 4) + x / 4;
        bit = (x % 4) * 2 + y % 2;
    }
    const uint8_t mask = 0x80 >> bit;
    if (color) {
        framebuffer_[index] |= mask;
    } else {
        framebuffer_[index] &= ~mask;
    }
}

void CustomLcdDisplay::RLCD_FillRect(int x, int y, int width, int height, uint8_t color) {
    const int right = std::min<int64_t>(static_cast<int64_t>(x) + std::max(width, 0), width_);
    const int bottom = std::min<int64_t>(static_cast<int64_t>(y) + std::max(height, 0), height_);
    for (int row = std::max(y, 0); row < bottom; ++row) {
        for (int col = std::max(x, 0); col < right; ++col) {
            RLCD_SetPixel(col, row, color);
        }
    }
}

void CustomLcdDisplay::RLCD_SetLowPower(bool enable) {
    if (low_power_ == enable) {
        return;
    }
    SetPanelLowPower(enable);
    vTaskDelay(pdMS_TO_TICKS(enable ? kEnterLpmMs : kExitLpmMs));
}

void CustomLcdDisplay::SetPanelLowPower(bool enable) {
    // The board uses one source-voltage group for both modes (C9 = 0).
    RLCD_SendCommand(enable ? 0x39 : 0x38);
    low_power_ = enable;
    ESP_LOGD(TAG, "Panel %s", enable ? "LPM" : "HPM");
}

int CustomLcdDisplay::RLCD_DrawText(std::string_view text, dashboard_font::Size size, int x,
                                    int baseline, int max_width) {
    return Graphics().Text(text, size, x, baseline, max_width);
}

dashboard_graphics::Canvas CustomLcdDisplay::Graphics() {
    return dashboard_graphics::Canvas(
        width_, height_,
        [](void* context, int x, int y, int w, int h, dashboard_graphics::Ink ink) {
            auto& panel = *static_cast<CustomLcdDisplay*>(context);
            const auto color = ink == dashboard_graphics::Ink::Black ? ColorBlack : ColorWhite;
            if (w == 1 && h == 1) {
                panel.RLCD_SetPixel(x, y, color);
            } else if (x == 0 && y == 0 && w == panel.width_ && h == panel.height_) {
                panel.RLCD_ColorClear(color);
            } else {
                panel.RLCD_FillRect(x, y, w, h, color);
            }
        },
        this);
}

void CustomLcdDisplay::RLCD_Display() {
    RLCD_SetLowPower(false);
    WritePanelWindow(kFirstPanelColumn, kLastPanelColumn, 0, kLastPanelPage, framebuffer_,
                     framebuffer_size_);
}

void CustomLcdDisplay::WritePanelWindow(uint8_t column_start, uint8_t column_end, uint8_t page_start,
                                        uint8_t page_end, const uint8_t* pixels, size_t size) {
    const uint8_t columns[] = {column_start, column_end};
    const uint8_t pages[] = {page_start, page_end};
    ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(io_handle, 0x2A, columns, sizeof(columns)));
    ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(io_handle, 0x2B, pages, sizeof(pages)));
    ESP_ERROR_CHECK(esp_lcd_panel_io_tx_color(io_handle, 0x2C, pixels, size));
    // The next draw may reuse these bytes as soon as this function returns.
    ESP_ERROR_CHECK(
        xSemaphoreTake(transfer_done_, pdMS_TO_TICKS(1000)) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT);
}
