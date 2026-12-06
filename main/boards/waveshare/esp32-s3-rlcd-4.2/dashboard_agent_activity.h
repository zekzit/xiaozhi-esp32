#pragma once

#include <cstdint>
#include <string_view>

namespace dashboard_agent_activity {

// Owned by the dashboard task. Serial commands may be split across reads.
class Activity {
public:
    void Read(std::string_view bytes, int64_t now_ms) {
        for (const char byte : bytes) {
            if (byte == '\n') {
                const std::string_view line(line_, length_);
                if (line == "AI 1" || line == "AI 1\r") {
                    expires_at_ms_ = now_ms + 15'000;
                } else if (line == "AI 0" || line == "AI 0\r") {
                    expires_at_ms_ = 0;
                }
                length_ = 0;
            } else if (length_ < sizeof(line_)) {
                line_[length_++] = byte;
            }
        }
    }

    bool Working(int64_t now_ms) const { return now_ms < expires_at_ms_; }

private:
    // One extra byte beyond the longest valid line keeps overlong lines invalid
    // until the next newline, even if their prefix is a valid command.
    char line_[sizeof("AI 1\r")]{};
    size_t length_ = 0;
    int64_t expires_at_ms_ = 0;
};

}  // namespace dashboard_agent_activity
