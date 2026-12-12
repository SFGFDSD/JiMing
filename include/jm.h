#pragma once
#include <stdint.h>

/* Native device ABI shared by the desktop, the audio plugin and the kernel. */
struct jm_info {
    uint32_t width, height, pitch, ram_mib, used_mib, tasks, files;
    uint32_t ip, gateway, dns, link, rx, tx, audio, underruns;
    uint64_t samples, uptime_ms, disk_bytes, free_bytes;
    uint32_t volume;
};

struct jm_event {
    int32_t type, code, a, b;
};

enum { JM_MOUSE = 1, JM_KEY, JM_WHEEL };

#define JM_INFO 0x4a01
#define JM_VOLUME 0x4a02
#define JM_AUDIO_DELAY 0x4a03
#define JM_AUDIO_FLUSH 0x4a04
#define JM_POWER 0x4a05
#define JM_RESTART 0x4a06
