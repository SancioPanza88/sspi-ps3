#include "settings.h"
#include "platform.h"
#include "util.h"
#include "json.h"

#include <stdlib.h>
#include <string.h>

settings_t g_settings;

static const char *regions[] = { "", "US", "EU", "JP", "ASIA" };

const char *settings_region_name(int r)
{
    if (r <= 0 || r >= (int)ARRAY_LEN(regions)) return L("Tutte", "All");
    return regions[r];
}

int settings_region_count(void) { return (int)ARRAY_LEN(regions); }

void settings_defaults(void)
{
    memset(&g_settings, 0, sizeof(g_settings));
    g_settings.lang = 1; /* predefinito: inglese */
    g_settings.staging = 0;
    g_settings.dest = 0;
    g_settings.pkg_mode = 0;
    g_settings.conns = 8;
    g_settings.verify_tls = 1;
    g_settings.delete_archives = 1;
    g_settings.phone_enabled = 1;
    g_settings.phone_port = 8333;
    g_settings.sound = 0;
    random_token(g_settings.phone_token, 6);
}

static void path(char *out, size_t size)
{
    path_join(out, size, plat_data_dir(), "settings.json");
}

void settings_load(void)
{
    char p[512];
    settings_defaults();
    path(p, sizeof(p));
    size_t len;
    char *text = file_read_all(p, &len, 256 * 1024);
    if (!text) { settings_save(); return; }
    json_t *j = json_parse(text, len, NULL, 0);
    free(text);
    if (!j) return;
    int ver = (int)json_num(j, "settingsVersion", 0);
    g_settings.lang = CLAMP((int)json_num(j, "language", 1), 0, 5);
    /* Dai file della 1.1.0 (senza settingsVersion) si parte in inglese e con 8 connessioni. */
    if (ver < 2) { g_settings.lang = 1; g_settings.conns = 8; }
    g_settings.staging = CLAMP((int)json_num(j, "staging", 0), 0, 8);
    g_settings.dest = CLAMP((int)json_num(j, "destination", 0), 0, 8);
    g_settings.pkg_mode = CLAMP((int)json_num(j, "pkgMode", 0), 0, 1);
    g_settings.conns = CLAMP((int)json_num(j, "connections", 8), 1, 8);
    if (ver < 2) g_settings.conns = 8;
    g_settings.verify_tls = json_bool(j, "verifyTls", 1);
    g_settings.delete_archives = json_bool(j, "deleteArchives", 1);
    g_settings.phone_enabled = json_bool(j, "phoneEnabled", 1);
    g_settings.phone_port = CLAMP((int)json_num(j, "phonePort", 8333), 1024, 65535);
    g_settings.region = CLAMP((int)json_num(j, "region", 0), 0, settings_region_count() - 1);
    g_settings.sound = json_bool(j, "sound", 0);
    const char *tok = json_str(j, "phoneToken", "");
    if (strlen(tok) >= 4 && strlen(tok) < sizeof(g_settings.phone_token))
        str_copy(g_settings.phone_token, tok, sizeof(g_settings.phone_token));
    json_free(j);
    g_lang = g_settings.lang;
    if (ver < 2) settings_save();
}

void settings_save(void)
{
    char p[512];
    sbuf_t b;
    sb_init(&b);
    sb_printf(&b, "{\n  \"settingsVersion\": 2,\n  \"language\": %d,\n  \"staging\": %d,\n  \"destination\": %d,\n  \"pkgMode\": %d,\n  \"connections\": %d,\n  \"verifyTls\": %s,\n"
                  "  \"deleteArchives\": %s,\n  \"phoneEnabled\": %s,\n  \"phonePort\": %d,\n  \"region\": %d,\n"
                  "  \"sound\": %s,\n  \"phoneToken\": ",
              g_settings.lang, g_settings.staging, g_settings.dest, g_settings.pkg_mode, g_settings.conns,
              g_settings.verify_tls ? "true" : "false", g_settings.delete_archives ? "true" : "false",
              g_settings.phone_enabled ? "true" : "false", g_settings.phone_port, g_settings.region,
              g_settings.sound ? "true" : "false");
    sb_json_str(&b, g_settings.phone_token);
    sb_add(&b, "\n}\n");
    path(p, sizeof(p));
    if (b.data) file_write_atomic(p, b.data, b.len);
    sb_free(&b);
    g_lang = g_settings.lang;
}

void settings_staging_dir(char *out, size_t size)
{
    if (g_settings.staging > 0 && g_settings.staging <= plat_usb_count()) {
        const char *usb = plat_usb_root(g_settings.staging - 1);
        if (plat_is_dir(usb)) {
            path_join(out, size, usb, "SSPI/staging");
            return;
        }
    }
    path_join(out, size, plat_data_dir(), "staging");
}
