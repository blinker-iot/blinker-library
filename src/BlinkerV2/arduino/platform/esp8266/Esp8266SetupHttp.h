#ifndef BLINKER_ESP8266_SETUP_HTTP_H
#define BLINKER_ESP8266_SETUP_HTTP_H
#include "Esp8266SetupExchange.h"

namespace blinker { namespace esp8266_setup {
// Pull exactly one bounded request. Bodies are Compact JWE only. The caller
// closes each connection, never passes trailing bytes to a second parser.
template<typename NextByte>
size_t readSetupPost(char (&buffer)[Exchange::maxToken], NextByte next) {
    size_t bytes = 0, pos = 0, length = 0;
    bool request = true, contentType = false, body = false;
    for (;;) {
        const int c = next();
        if (c < 0 || c > 255) return 0;
        if (body) {
            buffer[pos++] = char(c);
            if (pos == length) return length;
            continue;
        }
        if (++bytes > 2048U || pos >= sizeof(buffer) - 1 || c == 0) return 0;
        if (c != '\n') {
            if ((c < 32 && c != '\r') || (pos && buffer[pos - 1] == '\r')) return 0;
            buffer[pos++] = char(c);
            continue;
        }
        if (!pos || buffer[pos - 1] != '\r') return 0;
        buffer[--pos] = 0;
        if (request) {
            if (strcmp(buffer, "POST /blinker/esp8266/v1 HTTP/1.1")) return 0;
            request = false;
        } else if (!pos) {
            if (!length || !contentType) return 0;
            body = true;
        } else if (buffer[0] == ' ' || !strchr(buffer, ':')) {
            return 0;
        } else if (!strncasecmp(buffer, "Content-Length:", 15)) {
            if (length) return 0;
            const char* p = buffer + 15;
            while (*p == ' ') ++p;
            for (; *p; ++p) {
                if (*p < '0' || *p > '9') return 0;
                length = length * 10U + size_t(*p - '0');
                if (length > sizeof(buffer)) return 0;
            }
            if (!length) return 0;
        } else if (!strncasecmp(buffer, "Content-Type:", 13)) {
            const char* p = buffer + 13;
            while (*p == ' ') ++p;
            if (contentType || strcasecmp(p, "application/jose")) return 0;
            contentType = true;
        } else if (!strncasecmp(buffer, "Transfer-Encoding:", 18) ||
                   !strncasecmp(buffer, "Content-Encoding:", 17)) return 0;
        pos = 0;
    }
}
}}
#endif
