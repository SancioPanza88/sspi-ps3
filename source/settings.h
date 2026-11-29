#ifndef SSPI_SETTINGS_H
#define SSPI_SETTINGS_H

#include <stddef.h>

typedef struct {
    int lang;             /* 0 italiano, 1 inglese */
    int staging;          /* 0 = HDD interno, 1..8 = /dev_usb000..007 */
    int webman_install;   /* installa automaticamente tramite webMAN MOD, se presente */
    int verify_tls;       /* verifica i certificati HTTPS */
    int delete_archives;  /* elimina gli archivi dopo l'estrazione */
    int keep_awake;       /* (riservato) */
    int phone_enabled;    /* pagina per il telefono */
    int phone_port;
    char phone_token[12];
    int region;           /* filtro regione: 0 tutte */
    int sound;            /* (riservato) */
} settings_t;

extern settings_t g_settings;

void settings_defaults(void);
void settings_load(void);
void settings_save(void);
/* cartella di lavoro per download ed estrazioni */
void settings_staging_dir(char *out, size_t size);
const char *settings_region_name(int region);
int settings_region_count(void);

#endif
