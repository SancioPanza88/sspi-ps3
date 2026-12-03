#ifndef SSPI_SETTINGS_H
#define SSPI_SETTINGS_H

#include <stddef.h>

typedef struct {
    int lang;             /* 0 italiano, 1 inglese, 2 spagnolo, 3 portoghese, 4 russo, 5 francese */
    int staging;          /* 0 = HDD interno, 1..8 = /dev_usb000..007 */
    int dest;             /* destinazione: 0 = HDD interno, 1..8 = /dev_usb000..007 */
    int pkg_mode;         /* .pkg su HDD: 0 = installazione automatica dall'XMB, 1 = Package Manager */
    int conns;            /* connessioni parallele per download (1..8) */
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
