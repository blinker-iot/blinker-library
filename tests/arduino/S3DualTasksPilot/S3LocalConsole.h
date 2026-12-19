#pragma once

#include <stdint.h>
#include <string.h>

// CDC input is local to the board. Only two complete ASCII lines are accepted.
// Drop partial or bad lines through the next newline, including oversized input.
class S3LocalConsole {
public:
    enum class Action { None, Report, Arm };

    Action consume(int byte, uint32_t now) {
        if (byte < 0) return Action::None;
        if (used_ && uint32_t(now - first_) >= 3000U) discard_ = true;
        if (byte == '\n') {
            if (used_ && line_[used_ - 1] == '\r') --used_;
            Action action = Action::None;
            if (!discard_) {
                if (used_ == 8 && memcmp(line_, "S3 BOOT?", 8) == 0) action = Action::Report;
                if (used_ == 11 && memcmp(line_, "S3 OTA OPEN", 11) == 0) action = Action::Arm;
            }
            used_ = 0;
            discard_ = false;
            return action;
        }
        if (!used_) first_ = now;
        if (used_ >= sizeof(line_) || byte > 126 || (byte < 32 && byte != '\r')) discard_ = true;
        if (!discard_) line_[used_++] = static_cast<char>(byte);
        return Action::None;
    }

private:
    char line_[12] = {};
    uint32_t first_ = 0;
    unsigned used_ = 0;
    bool discard_ = false;
};
