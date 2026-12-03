/* Piattaforma "host" per i test su PC Linux: nessuna finestra, i fotogrammi vengono salvati
 * come PPM e i tasti arrivano da uno script (variabile SSPI_SCRIPT).
 * Formato script: righe "<fotogramma> <tasti>" es. "10 R1", "20 OK", "30 DOWN", "40 SHOT nome" */
#define _GNU_SOURCE
#include "platform.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/time.h>
#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#else
#include <sys/statvfs.h>
#include <arpa/inet.h>
#endif

static fb_t back;
static int presents, idle_frames;
static int exit_req;
static int frame;
static char data_dir[512], app_dir[512], pkg_dir[512], hdd_dir[512], usb_dir[8][512];

typedef struct { int frame; uint32_t buttons; char shot[128]; int quit; } step_t;
static step_t steps[512];
static int nsteps;

static uint32_t parse_btn(const char *t)
{
    static const struct { const char *n; uint32_t b; } map[] = {
        { "UP", BTN_UP }, { "DOWN", BTN_DOWN }, { "LEFT", BTN_LEFT }, { "RIGHT", BTN_RIGHT },
        { "OK", BTN_OK }, { "BACK", BTN_BACK }, { "SQUARE", BTN_SQUARE }, { "TRIANGLE", BTN_TRIANGLE },
        { "L1", BTN_L1 }, { "R1", BTN_R1 }, { "L2", BTN_L2 }, { "R2", BTN_R2 },
        { "START", BTN_START }, { "SELECT", BTN_SELECT },
    };
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) if (!strcmp(map[i].n, t)) return map[i].b;
    return 0;
}

static void load_script(void)
{
    const char *p = getenv("SSPI_SCRIPT");
    if (!p) return;
    FILE *f = fopen(p, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f) && nsteps < 512) {
        int fr;
        char a[64] = "", b[128] = "";
        if (sscanf(line, "%d %63s %127s", &fr, a, b) < 2) continue;
        step_t *s = &steps[nsteps++];
        memset(s, 0, sizeof(*s));
        s->frame = fr;
        if (!strcmp(a, "SHOT")) str_copy(s->shot, b, sizeof(s->shot));
        else if (!strcmp(a, "QUIT")) s->quit = 1;
        else s->buttons = parse_btn(a);
    }
    fclose(f);
}

int plat_init(void)
{
    const char *root = getenv("SSPI_ROOT");
    if (!root) root = "./host_root";
    str_printf(app_dir, sizeof(app_dir), "%s/game/SSPI00001/USRDIR", root);
    str_printf(data_dir, sizeof(data_dir), "%s/userdata", app_dir);
    str_printf(pkg_dir, sizeof(pkg_dir), "%s/packages", root);
    str_copy(hdd_dir, root, sizeof(hdd_dir));
    for (int i = 0; i < 8; i++) str_printf(usb_dir[i], sizeof(usb_dir[i]), "%s/dev_usb00%d", root, i);
    plat_mkdirs(data_dir);
    back.w = SCREEN_W;
    back.h = SCREEN_H;
    back.px = calloc(SCREEN_W * SCREEN_H, 4);
    load_script();
    return back.px ? 0 : -1;
}

void plat_shutdown(void)
{
    if (getenv("SSPI_STATS")) fprintf(stderr, "frames=%d drawn=%d idle=%d\n", frame, presents, idle_frames);
    free(back.px);
}
fb_t *plat_backbuffer(void) { return &back; }

static void save_ppm(const char *name)
{
    char p[600];
    const char *dir = getenv("SSPI_SHOTS");
    str_printf(p, sizeof(p), "%s/%s.ppm", dir ? dir : ".", name);
    FILE *f = fopen(p, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", back.w, back.h);
    for (int i = 0; i < back.w * back.h; i++) {
        uint32_t c = back.px[i];
        unsigned char rgb[3] = { (c >> 16) & 255, (c >> 8) & 255, c & 255 };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

static uint32_t cur_buttons;

static void host_tick(void)
{
    for (int i = 0; i < nsteps; i++)
        if (steps[i].frame == frame && steps[i].shot[0]) save_ppm(steps[i].shot);
    frame++;
}

void plat_present(void)
{
    host_tick();
    presents++;
    usleep(16000);
}

int plat_host_presents(void) { return presents; }

uint32_t plat_buttons(void)
{
    cur_buttons = 0;
    for (int i = 0; i < nsteps; i++) {
        if (steps[i].frame == frame) {
            cur_buttons |= steps[i].buttons;
            if (steps[i].quit) exit_req = 1;
        }
    }
    if (!nsteps && frame > 120) exit_req = 1;
    return cur_buttons;
}

int plat_enter_is_circle(void) { return 0; }
int plat_should_exit(void) { return exit_req; }
void plat_request_exit(void) { exit_req = 1; }

uint64_t plat_ticks_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

void plat_sleep_ms(int ms) { usleep(ms * 1000); }

void plat_idle(int ms) { host_tick(); usleep(ms * 1000); idle_frames++; }
int plat_host_idle_frames(void) { return idle_frames; }

typedef struct { void (*fn)(void *); void *arg; } tstart_t;
static void *tramp(void *a)
{
    tstart_t t = *(tstart_t *)a;
    free(a);
    t.fn(t.arg);
    return NULL;
}

int plat_thread_start(void (*fn)(void *), void *arg, const char *name, int stack_kb)
{
    (void)name; (void)stack_kb;
    pthread_t th;
    tstart_t *t = malloc(sizeof(tstart_t));
    t->fn = fn;
    t->arg = arg;
    if (pthread_create(&th, NULL, tramp, t) != 0) { free(t); return -1; }
    pthread_detach(th);
    return 0;
}

void plat_mutex_init(plat_mutex_t *m)
{
    pthread_mutex_t *mx = malloc(sizeof(pthread_mutex_t));
    pthread_mutex_init(mx, NULL);
    m->handle = (uint64_t)(uintptr_t)mx;
}
void plat_mutex_lock(plat_mutex_t *m) { pthread_mutex_lock((pthread_mutex_t *)(uintptr_t)m->handle); }
void plat_mutex_unlock(plat_mutex_t *m) { pthread_mutex_unlock((pthread_mutex_t *)(uintptr_t)m->handle); }

static int host_mkdir(const char *path)
{
#ifdef _WIN32
    return _mkdir(path);
#else
    return mkdir(path, 0777);
#endif
}

int plat_mkdir(const char *path) { return host_mkdir(path); }

int plat_mkdirs(const char *path)
{
    char tmp[1024];
    str_copy(tmp, path, sizeof(tmp));
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') { *p = 0; host_mkdir(tmp); *p = '/'; }
    }
    host_mkdir(tmp);
    return plat_is_dir(tmp) ? 0 : -1;
}

int plat_exists(const char *path) { struct stat st; return stat(path, &st) == 0; }
int plat_is_dir(const char *path) { struct stat st; return stat(path, &st) == 0 && S_ISDIR(st.st_mode); }
int64_t plat_file_size(const char *path) { struct stat st; return stat(path, &st) == 0 ? (int64_t)st.st_size : -1; }

int plat_list_dir(const char *path, plat_dir_cb cb, void *ctx)
{
    DIR *d = opendir(path);
    if (!d) return -1;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char full[1024];
        path_join(full, sizeof(full), path, e->d_name);
        struct stat st;
        if (stat(full, &st) != 0) continue;
        cb(e->d_name, S_ISDIR(st.st_mode), (uint64_t)st.st_size, ctx);
    }
    closedir(d);
    return 0;
}

int plat_rename(const char *from, const char *to) { return rename(from, to); }
int plat_unlink(const char *path) { return unlink(path); }
int plat_rmdir(const char *path) { return rmdir(path); }

uint64_t plat_free_space(const char *path)
{
    char p[1024];
    str_copy(p, path, sizeof(p));
    while (!plat_exists(p) && strrchr(p, '/')) *strrchr(p, '/') = 0;
#ifdef _WIN32
    char win[1024];
    str_copy(win, p[0] ? p : ".", sizeof(win));
    for (char *c = win; *c; c++) if (*c == '/') *c = '\\';
    ULARGE_INTEGER avail;
    if (!GetDiskFreeSpaceExA(win, &avail, NULL, NULL)) return 0;
    return (uint64_t)avail.QuadPart;
#else
    struct statvfs s;
    if (statvfs(p[0] ? p : ".", &s) != 0) return 0;
    return (uint64_t)s.f_bavail * s.f_frsize;
#endif
}

const char *plat_data_dir(void) { return data_dir; }
const char *plat_app_dir(void) { return app_dir; }
const char *plat_hdd_root(void) { return hdd_dir; }
const char *plat_packages_dir(void) { return pkg_dir; }
const char *plat_usb_root(int i) { return usb_dir[CLAMP(i, 0, 7)]; }
int plat_usb_count(void) { return 8; }

int plat_net_ready(void) { return 1; }
int plat_local_ip(char *buf, size_t len) { str_copy(buf, "192.168.1.50", len); return 0; }
int plat_firmware(char *buf, size_t len) { str_copy(buf, "4.91", len); return 0; }
