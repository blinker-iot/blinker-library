#pragma once
enum { U_FLASH = 0 };
struct UpdateFixture {
    unsigned starts = 0;
    bool isRunning() const { return false; }
    bool begin(size_t, int) { ++starts; return true; }
    size_t write(uint8_t*, size_t);
    bool hasError() const;
    void abort();
    bool end(bool);
};
extern UpdateFixture Update;
