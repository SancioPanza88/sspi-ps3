/* Giochi/app installati sul PS3 (/dev_hdd0/game/<TITLE_ID>/PARAM.SFO) */
#ifndef SSPI_LIBRARY_H
#define SSPI_LIBRARY_H

typedef struct {
    char title_id[16];
    char title[128];
    char version[16];   /* APP_VER */
    char category[4];   /* HG, GD, ... */
    char path[256];
} lib_entry_t;

typedef struct {
    char title[128], title_id[16], version[16], app_ver[16], category[4], sys_ver[16];
} sfo_info_t;

int sfo_parse(const unsigned char *data, unsigned len, sfo_info_t *out);
int sfo_read(const char *path, sfo_info_t *out);

void library_scan(void);
void library_scan_async(void);   /* aggiorna in background */
int library_poll(void);          /* dal thread UI: applica il risultato, 1 se cambiato */
int library_busy(void);
int library_count(void);
const lib_entry_t *library_get(int i);
const lib_entry_t *library_find(const char *title_id);
const char *library_category_label(const char *cat);

#endif
