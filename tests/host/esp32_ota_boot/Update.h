#pragma once
enum { U_FLASH = 0 };
struct UpdateFixture {
    unsigned starts = 0;
    bool running = false;
    bool isRunning() const { return running; }
    bool begin(size_t, int) { ++starts; running = true; return true; }
    size_t write(uint8_t*, size_t);
    bool hasError() const;
    void abort();
    bool end(bool);
};
extern UpdateFixture Update;
