#include "config.h"
#include <fat.h>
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

bool config_load(AppConfig *cfg) {
    config_init_defaults(cfg);
    cfg->sd_available = fatInitDefault();
    if (!cfg->sd_available) {
        return false;
    }

    FILE *fp = fopen(CONFIG_PATH, "r");
    if (!fp) {
        return false;
    }

    char line[256];
    while (fgets(line, sizeof(line), fp)) {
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
        } else if (strcmp(key, "av_sync_ms") == 0) {
            int ms = atoi(val);
            if (ms >= -1000 && ms <= 1000) cfg->av_sync_ms = ms;
        } else if (strcmp(key, "last_channel") == 0) {
            snprintf(cfg->last_channel_id, sizeof(cfg->last_channel_id), "%s", val);
        }
    }

    fclose(fp);
    return true;
}

bool config_save(const AppConfig *cfg) {
    if (!cfg->sd_available) return false;

    mkdir("sd:/apps", 0777);
    mkdir("sd:/apps/wiitunarr", 0777);

    FILE *fp = fopen(CONFIG_PATH, "w");
    if (!fp) return false;

    char ip_str[32];
    config_format_ip(cfg, ip_str, sizeof(ip_str));

    fprintf(fp, "# WiiTunarr Configuration\n");
    fprintf(fp, "host=%s\n", ip_str);
    fprintf(fp, "port=%u\n", (unsigned)cfg->port);
    fprintf(fp, "aspect=%s\n", config_aspect_str(cfg->aspect));
    fprintf(fp, "res=%s\n", config_res_str(cfg->res));
    fprintf(fp, "av_sync_ms=%d\n", cfg->av_sync_ms);
    fprintf(fp, "last_channel=%s\n", cfg->last_channel_id);

    fclose(fp);
    return true;
}
