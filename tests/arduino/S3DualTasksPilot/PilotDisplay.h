#pragma once
#include <stdio.h>

// Optional software display. Keep the choices in stable UTF-8 storage even
// when a host compiler uses a different source code page.
namespace pilot_panel {
constexpr blinker::StringView displayChoices[] = {
    "\xe6\xa6\x82\xe8\xa7\x88", // overview
    "\xe4\xba\xae\xe5\xba\xa6", // level
    "\xe8\xae\xa1\xe6\x95\xb0"  // count
};
constexpr size_t displayChoiceCount = sizeof(displayChoices) / sizeof(displayChoices[0]);
BLINKER_PROPERTY(displayMode, blinker::StringView, blinker::enumTextProperty(
    blinker::PropertyMode::ReadWrite, displayChoices, displayChoiceCount, 6));
BLINKER_PROPERTY(displayLine, blinker::StringView, blinker::textProperty(
    blinker::PropertyMode::ReadOnly, 18));
size_t selectedDisplay = 0;

// Maximum "100% / #4294967295". Report copies the line before this frame ends.
struct DisplayLine {
    char bytes[19];
    DisplayLine(size_t mode, int32_t brightness, uint32_t counter) {
        if (mode == 1) snprintf(bytes, sizeof(bytes), "%ld%%", long(brightness));
        else if (mode == 2) snprintf(bytes, sizeof(bytes), "#%lu", static_cast<unsigned long>(counter));
        else snprintf(bytes, sizeof(bytes), "%ld%% / #%lu", long(brightness), static_cast<unsigned long>(counter));
    }
    blinker::StringView value() const { return blinker::StringView(bytes, strlen(bytes)); }
};
} // namespace pilot_panel
