#ifndef WIITUNARR_CONFIG_H
#define WIITUNARR_CONFIG_H

#include <gccore.h>
#include <stdbool.h>

#define CONFIG_PATH "sd:/apps/wiitunarr/config.ini"

/* Channel (WAD) build: title 00010001-TUNR keeps its settings in its own
 * NAND save folder, so it works with no SD card inserted. */
#define WIITUNARR_CHANNEL_TID 0x0001000154554E52ULL /* "TUNR" */
#define CONFIG_NAND_DIR  "/title/00010001/54554e52/data"
#define CONFIG_NAND_PATH CONFIG_NAND_DIR "/config.ini"

typedef enum {
    ASPECT_FIT = 0,
    ASPECT_CROP = 1,
    ASPECT_STRETCH = 2,
    ASPECT_COUNT
} AspectMode;

typedef enum {
    RES_STD = 0,   // Bridge default (448x336)
    RES_LOW = 1,   // Fast (384x288)
    RES_COUNT
} ResMode;

typedef struct {
    u8 ip[4];                  // Bridge IPv4 octets (default 127.0.0.1 for Dolphin)
    u16 port;                  // Bridge TCP port (default 8099)
    AspectMode aspect;         // 4:3 CRT aspect handling
    ResMode res;               // Resolution preset
    bool keep_playing;
    int av_sync_ms;            // Live A/V sync offset in ms (-1000..+1000, default 0)
    char last_channel_id[64];  // Remember last watched channel
    bool sd_available;
    bool nand_available;       // Running as the TUNR channel: settings saved in Wii memory
} AppConfig;

void config_init_defaults(AppConfig *cfg);
bool config_load(AppConfig *cfg);
bool config_save(const AppConfig *cfg);
void config_format_ip(const AppConfig *cfg, char *out, int out_size);
const char *config_aspect_str(AspectMode mode);
const char *config_aspect_label(AspectMode mode);
const char *config_res_str(ResMode mode);
const char *config_res_label(ResMode mode);
const char *config_storage_label(const AppConfig *cfg);

#endif
