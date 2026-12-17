#pragma once

#include <sstream>
#include <string>

// The sketch-facing types only. Device, registry, codec and dispatch are real.
class String {
public:
    String(const char* value = "") : value_(value) {}
    const char* c_str() const { return value_.c_str(); }
    size_t length() const { return value_.size(); }
    String& operator+=(char value) { value_ += value; return *this; }
    String& operator+=(const char* value) { value_ += value; return *this; }
    bool operator==(const char* value) const { return value_ == value; }
private:
    std::string value_;
};

class Print {
public:
    std::ostringstream output;
    void print(const String& value) { output << value.c_str(); }
    template <typename T> void print(const T& value) { output << value; }
    void println() { output << '\n'; }
    template <typename T> void println(const T& value) { print(value); println(); }
};

static Print Serial;
