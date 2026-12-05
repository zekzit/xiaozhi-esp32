#pragma once

#include <cstdint>

#include "dashboard_pages.h"

namespace dashboard_rotation {

// Decides which page is on screen. A page opened by a button stays until two
// minutes pass without another press; then the home page returns and the
// rotation resumes with the dwell times of DESIGN.md section 3. The status
// page is shown on request only.
class Rotation {
public:
    // Short KEY press: show the page after the current one and hold it.
    dashboard_pages::Page ShowNext(int64_t now_ms);

    // BOOT press: show the requested page and hold it.
    dashboard_pages::Page Show(dashboard_pages::Page page, int64_t now_ms);

    // The page to display at now_ms. Rotation pauses while ai_busy.
    dashboard_pages::Page Update(int64_t now_ms, bool ai_busy);

private:
    dashboard_pages::Page page_ = dashboard_pages::Page::Home;
    int64_t page_since_ms_ = 0;
    int64_t last_input_ms_ = 0;
    bool holding_ = false;
    bool started_ = false;
};

}  // namespace dashboard_rotation
