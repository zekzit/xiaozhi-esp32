#include "dashboard_rotation.h"

#include "sdkconfig.h"

namespace dashboard_rotation {
namespace {

using dashboard_pages::Page;

#if CONFIG_WAVESHARE_RLCD_AUTO_ROTATE
constexpr bool kAutoRotate = true;
#else
constexpr bool kAutoRotate = false;
#endif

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

bool IsAiActive(AiPhase phase) {
    return phase == AiPhase::Listening || phase == AiPhase::Thinking || phase == AiPhase::Speaking;
}

}  // namespace

bool Rotation::SetNightMode(bool enabled, int64_t now_ms) {
    if (night_mode_ == enabled) {
        return false;
    }
    night_mode_ = enabled;
    page_ = Page::Home;
    holding_ = false;
    page_since_ms_ = now_ms;
    return true;
}

ButtonResult Rotation::HandleButton(ButtonEvent event, int64_t now_ms, AiPhase ai_phase,
                                    bool has_more_ai_pages) {
    if (night_mode_) {
        return {page_, AiCommand::None};
    }
    switch (event) {
        case ButtonEvent::KeyShort:
            if (page_ == Page::Ai) {
                switch (ai_phase) {
                    case AiPhase::Listening:
                        return {Show(Page::Ai, now_ms), AiCommand::Send};
                    case AiPhase::Thinking:
                        return {Show(Page::Ai, now_ms), AiCommand::Cancel};
                    case AiPhase::Speaking:
                        return {Show(Page::Ai, now_ms), AiCommand::Skip};
                    case AiPhase::Done:
                        if (has_more_ai_pages) {
                            return {Show(Page::Ai, now_ms), AiCommand::NextPage};
                        }
                        return {ShowNext(now_ms), AiCommand::Cancel};
                    case AiPhase::Unavailable:
                    case AiPhase::Idle:
                        break;
                }
            }
            return {ShowNext(now_ms), AiCommand::None};
        case ButtonEvent::KeyLong:
            if (page_ == Page::Ai && IsAiActive(ai_phase)) {
                return {Show(Page::Ai, now_ms), AiCommand::Cancel};
            }
            return {Show(Page::Ai, now_ms), AiCommand::StartListening};
        case ButtonEvent::BootShort:
            return {Show(Page::Home, now_ms),
                    IsAiActive(ai_phase) ? AiCommand::Cancel : AiCommand::None};
        case ButtonEvent::BootLong:
            return {Show(Page::Status, now_ms),
                    IsAiActive(ai_phase) ? AiCommand::Cancel : AiCommand::None};
    }
    return {page_, AiCommand::None};
}

Page Rotation::ShowNext(int64_t now_ms) { return Show(Following(page_), now_ms); }

Page Rotation::Show(Page page, int64_t now_ms) {
    page_ = page;
    page_since_ms_ = now_ms;
    last_input_ms_ = now_ms;
    holding_ = true;
    return page_;
}

Page Rotation::Update(int64_t now_ms, bool ai_busy) {
    if (night_mode_) {
        return page_;
    }
    if (kAutoRotate && !started_) {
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
    if (!kAutoRotate) {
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
