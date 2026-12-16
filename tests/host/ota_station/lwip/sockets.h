#pragma once
#include <stddef.h>
enum { MSG_DONTWAIT = 1 };
inline int send(int, const char*, size_t, int) { return 0; }
