#include "config.h"
#include <fat.h>
#include <malloc.h>
#include <ogc/es.h>
#include <ogc/isfs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

void config_init_defaults(AppConfig *cfg) {
    memset(cfg, 0, sizeof(*cfg));
    // Default 127.0.0.1 works immediately in Dolphin against bridge on same PC;
    // on a real Wii, edit the IP on-screen or in sd:/apps/wiitunarr/config.ini
    cfg->ip[0] = 127;
    cfg->ip[1] = 0;
    cfg->ip[2] = 0;
    cfg->ip[3] = 1;
    cfg->port = 8099;
    cfg->aspect = ASPECT_CROP; // Edge-to-edge 4:3 CRT fill (strips Tunarr 16:9 pillarboxes)
    cfg->res = RES_LOW;        // 384x288: smooth full-speed audio & video on real 729MHz Wii!
    cfg->last_channel_id[0] = '\0';
    cfg->sd_available = false;
}

void config_format_ip(const AppConfig *cfg, char *out, int out_size) {
    snprintf(out, out_size, "%u.%u.%u.%u",
             (unsigned)cfg->ip[0], (unsigned)cfg->ip[1],
             (unsigned)cfg->ip[2], (unsigned)cfg->ip[3]);
}

const char *config_aspect_str(AspectMode mode) {
    switch (mode) {
        case ASPECT_CROP:    return "crop";
        case ASPECT_STRETCH: return "stretch";
        default:             return "fit";
    }
}

const char *config_aspect_label(AspectMode mode) {
    switch (mode) {
        case ASPECT_CROP:    return "4:3 CROP";
        case ASPECT_STRETCH: return "4:3 STRETCH";
        default:             return "4:3 FIT";
    }
}

const char *config_res_str(ResMode mode) {
    return (mode == RES_LOW) ? "low" : "std";
}

const char *config_res_label(ResMode mode) {
    return (mode == RES_LOW) ? "384x288 FAST" : "448x336 STD";
}

static void trim_line(char *s) {
    int len = (int)strlen(s);
    while (len > 0 && (s[len - 1] == '\r' || s[len - 1] == '\n' || s[len - 1] == ' ' || s[len - 1] == '\t')) {
        s[--len] = '\0';
    }
}

static void parse_config_text(AppConfig *cfg, char *text) {
    char *save = NULL;
    for (char *line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        trim_line(line);
        if (line[0] == '\0' || line[0] == '#' || line[0] == ';') continue;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *key = line;
        char *val = eq + 1;

        if (strcmp(key, "host") == 0) {
            unsigned a = 0, b = 0, c = 0, d = 0;
            if (sscanf(val, "%u.%u.%u.%u", &a, &b, &c, &d) == 4 &&
                a <= 255 && b <= 255 && c <= 255 && d <= 255) {
                cfg->ip[0] = (u8)a;
                cfg->ip[1] = (u8)b;
                cfg->ip[2] = (u8)c;
                cfg->ip[3] = (u8)d;
            }
        } else if (strcmp(key, "port") == 0) {
            int p = atoi(val);
            if (p > 0 && p <= 65535) cfg->port = (u16)p;
        } else if (strcmp(key, "aspect") == 0) {
            if (strcmp(val, "crop") == 0) cfg->aspect = ASPECT_CROP;
            else if (strcmp(val, "stretch") == 0) cfg->aspect = ASPECT_STRETCH;
            else cfg->aspect = ASPECT_FIT;
        } else if (strcmp(key, "res") == 0) {
            cfg->res = (strcmp(val, "low") == 0) ? RES_LOW : RES_STD;
        } else if (strcmp(key, "keep_playing") == 0) {
            cfg->keep_playing = atoi(val)==1;
        } else if (strcmp(key, "av_sync_ms") == 0) {
            int ms = atoi(val);
            if (ms >= -1000 && ms <= 1000) cfg->av_sync_ms = ms;
        } else if (strcmp(key, "last_channel") == 0) {
            snprintf(cfg->last_channel_id, sizeof(cfg->last_channel_id), "%s", val);
        }
    }
}

static int format_config_text(const AppConfig *cfg, char *out, int out_size) {
    char ip_str[32];
    config_format_ip(cfg, ip_str, sizeof(ip_str));
    return snprintf(out, out_size,
                    "# WiiTunarr Configuration\n"
                    "host=%s\n"
                    "port=%u\n"
                    "aspect=%s\n"
                    "res=%s\n"
                    "keep_playing=%d\n"
                    "av_sync_ms=%d\n"
                    "last_channel=%s\n",
                    ip_str, (unsigned)cfg->port, config_aspect_str(cfg->aspect),
                    config_res_str(cfg->res), (int)cfg->keep_playing, cfg->av_sync_ms, cfg->last_channel_id);
}

/* ---- Wii NAND (channel save folder) ---------------------------------- */

static bool running_as_channel(void) {
    u64 tid = 0;
    return ES_GetTitleID(&tid) >= 0 && tid == WIITUNARR_CHANNEL_TID;
}

static bool nand_read_text(char *out, int out_size) {
    s32 fd = ISFS_Open(CONFIG_NAND_PATH, ISFS_OPEN_READ);
    if (fd < 0) return false;
    static fstats st __attribute__((aligned(32)));
    bool ok = false;
    if (ISFS_GetFileStats(fd, &st) >= 0 && st.file_length > 0) {
        u32 len = st.file_length;
        if (len > (u32)(out_size - 1)) len = (u32)(out_size - 1);
        u8 *buf = (u8 *)memalign(32, (len + 31) & ~31u);
        if (buf) {
            s32 r = ISFS_Read(fd, buf, len);
            if (r > 0) {
                memcpy(out, buf, (size_t)r);
                out[r] = '\0';
                ok = true;
            }
            free(buf);
        }
    }
    ISFS_Close(fd);
    return ok;
}

static bool nand_write_text(const char *text, int len) {
    ISFS_CreateDir(CONFIG_NAND_DIR, 0, ISFS_OPEN_RW, ISFS_OPEN_RW, 0); /* normally exists already */
    ISFS_Delete(CONFIG_NAND_PATH);
    if (ISFS_CreateFile(CONFIG_NAND_PATH, 0, ISFS_OPEN_RW, ISFS_OPEN_RW, 0) < 0) return false;
    s32 fd = ISFS_Open(CONFIG_NAND_PATH, ISFS_OPEN_WRITE);
    if (fd < 0) return false;
    u8 *buf = (u8 *)memalign(32, ((u32)len + 31) & ~31u);
    bool ok = false;
    if (buf) {
        memcpy(buf, text, (size_t)len);
        ok = ISFS_Write(fd, buf, (u32)len) == len;
        free(buf);
    }
    ISFS_Close(fd);
    return ok;
}

/* ---- SD card ---------------------------------------------------------- */

static bool sd_read_text(char *out, int out_size) {
    FILE *fp = fopen(CONFIG_PATH, "r");
    if (!fp) return false;
    size_t n = fread(out, 1, (size_t)(out_size - 1), fp);
    out[n] = '\0';
    fclose(fp);
    return n > 0;
}

static bool sd_write_text(const char *text, int len) {
    mkdir("sd:/apps", 0777);
    mkdir("sd:/apps/wiitunarr", 0777);
    FILE *fp = fopen(CONFIG_PATH, "w");
    if (!fp) return false;
    bool ok = fwrite(text, 1, (size_t)len, fp) == (size_t)len;
    fclose(fp);
    return ok;
}

const char *config_storage_label(const AppConfig *cfg) {
    if (cfg->nand_available) return "WII MEMORY";
    if (cfg->sd_available) return "SD CARD";
    return "NONE (RAM ONLY)";
}

bool config_load(AppConfig *cfg) {
    config_init_defaults(cfg);
    cfg->sd_available = fatInitDefault();
    cfg->nand_available = running_as_channel() && ISFS_Initialize() >= 0;

    static char text[2048];
    /* Channel: its own NAND copy wins; an SD config.ini is picked up once
     * (e.g. carried over from the Homebrew Channel version). */
    if (cfg->nand_available && nand_read_text(text, sizeof(text))) {
        parse_config_text(cfg, text);
        return true;
    }
    if (cfg->sd_available && sd_read_text(text, sizeof(text))) {
        parse_config_text(cfg, text);
        return true;
    }
    return false;
}

bool config_save(const AppConfig *cfg) {
    static char text[2048];
    int len = format_config_text(cfg, text, sizeof(text));
    if (len <= 0 || len >= (int)sizeof(text)) return false;

    bool ok = false;
    if (cfg->nand_available) ok |= nand_write_text(text, len);
    if (cfg->sd_available)   ok |= sd_write_text(text, len);
    return ok;
}
