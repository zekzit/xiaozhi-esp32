#include "dashboard_rotation.h"

namespace dashboard_rotation {
namespace {

using dashboard_pages::Page;

// Dwell time of each page in milliseconds. The status page does not rotate.
int64_t DwellMs(Page page) {
    switch (page) {
        case Page::Home:
            return 30'000;
        case Page::Weather:
        case Page::Calendar:
        case Page::Todo:
        case Page::Room:
            return 15'000;
        case Page::Ai:
            return 10'000;
        case Page::Status:
            return 0;
    }
    return 0;
}

// A page opened by a button stays this long without another press.
constexpr int64_t kIdleReturnMs = 120'000;

Page Following(Page page) {
    return page < Page::Ai ? static_cast<Page>(static_cast<int>(page) + 1) : Page::Home;
}

}  // namespace

Page Rotation::ShowNext(int64_t now_ms) { return Show(Following(page_), now_ms); }

Page Rotation::Show(Page page, int64_t now_ms) {
    page_ = page;
    page_since_ms_ = now_ms;
    last_input_ms_ = now_ms;
    holding_ = true;
    return page_;
}

Page Rotation::Update(int64_t now_ms, bool ai_busy) {
    if (!started_) {
        // The first update starts the clock, so a slow boot cannot shorten a page.
        started_ = true;
        page_since_ms_ = now_ms;
    }
    if (holding_) {
        if (now_ms - last_input_ms_ < kIdleReturnMs) {
            return page_;
        }
        holding_ = false;
        page_ = Page::Home;
        page_since_ms_ = now_ms;
        return page_;
    }
    if (ai_busy) {
        // The dwell time counts from the moment the conversation ends.
        page_since_ms_ = now_ms;
        return page_;
    }
    if (now_ms - page_since_ms_ >= DwellMs(page_)) {
        page_ = Following(page_);
        page_since_ms_ = now_ms;
    }
    return page_;
}

}  // namespace dashboard_rotation
