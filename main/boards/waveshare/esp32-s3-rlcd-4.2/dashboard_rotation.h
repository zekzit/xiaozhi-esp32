#pragma once

#include <cstdint>

#include "dashboard_pages.h"

namespace dashboard_rotation {

enum class ButtonEvent {
    KeyShort,
    KeyLong,
    BootShort,
    BootLong,
};

// AI button states from DESIGN.md section 4.6.
enum class AiPhase {
    Unavailable,
    Idle,
    Listening,
    Thinking,
    Speaking,
    Done,
};

enum class AiCommand {
    None,
    StartListening,
    Send,
    Skip,
    NextPage,
    Cancel,
};

struct ButtonResult {
    dashboard_pages::Page page;
    AiCommand ai = AiCommand::None;
};

// Decides which page is on screen. A page opened by a button stays until two
// minutes pass without another press; then the home page returns. If enabled,
// rotation resumes with the dwell times of DESIGN.md section 3. The status page
// is shown on request only.
class Rotation {
public:
    // Lock to Home at night. Returns true when the mode changes.
    bool SetNightMode(bool enabled, int64_t now_ms);

    // Apply a KEY or BOOT short/long press according to DESIGN.md section 5.
    ButtonResult HandleButton(ButtonEvent event, int64_t now_ms,
                              AiPhase ai_phase = AiPhase::Unavailable,
                              bool has_more_ai_pages = false);

    // Short KEY press: show the page after the current one and hold it.
    dashboard_pages::Page ShowNext(int64_t now_ms);

    // BOOT press: show the requested page and hold it.
    dashboard_pages::Page Show(dashboard_pages::Page page, int64_t now_ms);

    // The page to display at now_ms. Rotation pauses while ai_busy.
    dashboard_pages::Page Update(int64_t now_ms, bool ai_busy);
    dashboard_pages::Page CurrentPage() const { return page_; }

private:
    dashboard_pages::Page page_ = dashboard_pages::Page::Home;
    int64_t page_since_ms_ = 0;
    int64_t last_input_ms_ = 0;
    bool holding_ = false;
    bool started_ = false;
    bool night_mode_ = false;
};

}  // namespace dashboard_rotation
