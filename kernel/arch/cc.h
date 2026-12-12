#pragma once
#include <stdint.h>
#include <string.h>
void logk(const char *, ...);
void panic(const char *, ...) __attribute__((noreturn));
uint64_t random64(void);
#define LWIP_PLATFORM_DIAG(x) logk x
#define LWIP_PLATFORM_ASSERT(x) panic("IP: %s %s:%d", x, __FILE__, __LINE__)
#define LWIP_RAND() ((uint32_t)random64())
#define LWIP_DONT_PROVIDE_BYTEORDER_FUNCTIONS 1
#define LWIP_NO_CTYPE_H 1
