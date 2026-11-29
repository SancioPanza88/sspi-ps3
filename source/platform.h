/* Livello di piattaforma: tutto ciò che è specifico del PS3 (PSL1GHT) passa da qui.
 * platform_ps3.c lo implementa per la console, platform_host.c per i test su PC. */
#ifndef SSPI_PLATFORM_H
#define SSPI_PLATFORM_H

#include <stdint.h>
#include <stddef.h>

#define SCREEN_W 1280
#define SCREEN_H 720

typedef struct {
    int w, h;
    uint32_t *px; /* 0x00RRGGBB */
} fb_t;

/* Pulsanti logici (già scambiati Croce/Cerchio se la console usa Cerchio per confermare) */
enum {
    BTN_UP = 1 << 0, BTN_DOWN = 1 << 1, BTN_LEFT = 1 << 2, BTN_RIGHT = 1 << 3,
    BTN_OK = 1 << 4,      /* Croce (o Cerchio su console giapponesi) */
    BTN_BACK = 1 << 5,    /* Cerchio */
    BTN_SQUARE = 1 << 6, BTN_TRIANGLE = 1 << 7,
    BTN_L1 = 1 << 8, BTN_R1 = 1 << 9, BTN_L2 = 1 << 10, BTN_R2 = 1 << 11,
    BTN_START = 1 << 12, BTN_SELECT = 1 << 13, BTN_L3 = 1 << 14, BTN_R3 = 1 << 15,
};

int plat_init(void);
void plat_shutdown(void);
fb_t *plat_backbuffer(void);
void plat_present(void);
uint32_t plat_buttons(void);     /* stato attuale (tenuti premuti) */
int plat_enter_is_circle(void);  /* 1 se la console usa Cerchio per confermare */
int plat_should_exit(void);
void plat_request_exit(void);
uint64_t plat_ticks_ms(void);
void plat_sleep_ms(int ms);
/* attesa breve senza disegnare (gestisce comunque gli eventi di sistema) */
void plat_idle(int ms);

/* Thread e mutex */
typedef struct { uint64_t handle; } plat_mutex_t;
int plat_thread_start(void (*fn)(void *), void *arg, const char *name, int stack_kb);
void plat_mutex_init(plat_mutex_t *m);
void plat_mutex_lock(plat_mutex_t *m);
void plat_mutex_unlock(plat_mutex_t *m);

/* File system */
typedef void (*plat_dir_cb)(const char *name, int is_dir, uint64_t size, void *ctx);
int plat_mkdir(const char *path);
int plat_mkdirs(const char *path);
int plat_exists(const char *path);
int plat_is_dir(const char *path);
int64_t plat_file_size(const char *path);
int plat_list_dir(const char *path, plat_dir_cb cb, void *ctx);
int plat_rename(const char *from, const char *to);
int plat_unlink(const char *path);
int plat_rmdir(const char *path);
uint64_t plat_free_space(const char *path);

/* Percorsi */
const char *plat_data_dir(void);      /* dati dell'app (impostazioni, coda, sorgenti) */
const char *plat_app_dir(void);       /* USRDIR dell'app (file inclusi nel pkg) */
const char *plat_hdd_root(void);      /* /dev_hdd0 */
const char *plat_packages_dir(void);  /* dove il Package Manager cerca i .pkg */
const char *plat_usb_root(int index); /* /dev_usb000 ... */
int plat_usb_count(void);

/* Rete */
int plat_net_ready(void);
int plat_local_ip(char *buf, size_t len);

/* Info di sistema */
int plat_firmware(char *buf, size_t len);

#endif
