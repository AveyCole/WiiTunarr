#ifndef WIITUNARR_DIRECT_CONFIG_H
#define WIITUNARR_DIRECT_CONFIG_H

#include <gccore.h>
#include <stdbool.h>

#define CONFIG_PATH "sd:/apps/wiitunarr_direct/config.ini"

typedef enum {
    ASPECT_FIT = 0,     // Keep source aspect inside 4:3 (letterbox 16:9)
    ASPECT_CROP = 1,    // Center-crop 16:9 to fill 4:3 CRT edge-to-edge
    ASPECT_STRETCH = 2, // Fill 4:3 directly
    ASPECT_COUNT
} AspectMode;

typedef struct {
    u8 ip[4];                  // Tunarr IPv4 octets (default 127.0.0.1 for Dolphin)
    u16 port;                  // Tunarr port (default 8000)
    AspectMode aspect;         // 4:3 CRT GX display aspect mode
    char last_channel_id[64];
    bool sd_available;
} AppConfig;

void config_init_defaults(AppConfig *cfg);
bool config_load(AppConfig *cfg);
bool config_save(const AppConfig *cfg);
void config_format_ip(const AppConfig *cfg, char *out, int out_size);
const char *config_aspect_label(AspectMode mode);

#endif
