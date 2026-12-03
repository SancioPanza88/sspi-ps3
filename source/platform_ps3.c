/* Implementazione PS3 (PSL1GHT) del livello di piattaforma:
 * video RSX con doppio buffer, controller, thread lv2, file system, rete. */
#include "platform.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include <unistd.h>

#include <ppu-types.h>
#include <ppu-lv2.h>
#include <rsx/rsx.h>
#include <sysutil/video.h>
#include <sysutil/sysutil.h>
#include <sysmodule/sysmodule.h>
#include <io/pad.h>
#include <net/net.h>
#include <net/netctl.h>
#include <sys/thread.h>
#include <sys/mutex.h>
#include <sys/file.h>
#include <sys/systime.h>
#include <lv2/systime.h>
#include <lv2/thread.h>

#define APP_ID "SSPI00001"
#define CB_SIZE 0x100000
#define HOST_SIZE (32 * 1024 * 1024)
#define LABEL_INDEX 255

static gcmContextData *ctx;
static void *host_addr;
static u32 *rsx_buf[2];
static u32 rsx_off[2];
static int cur_buf;
static int disp_w, disp_h;
static fb_t back;
static int *xmap;
static volatile int exit_req;
static int enter_circle;
static u32 label_val = 1;
static int net_ok;
static u32 pad_state[8];

/* ---------------- video ---------------- */

static void wait_finish(void)
{
    rsxSetWriteBackendLabel(ctx, LABEL_INDEX, label_val);
    rsxFlushBuffer(ctx);
    while (*(vu32 *)gcmGetLabelAddress(LABEL_INDEX) != label_val) usleep(30);
    label_val++;
}

static void wait_rsx_idle(void)
{
    rsxSetWriteBackendLabel(ctx, LABEL_INDEX, label_val);
    rsxSetWaitLabel(ctx, LABEL_INDEX, label_val);
    label_val++;
    wait_finish();
}

static void do_flip(int id)
{
    /* gcmSetWaitFlip aspetta senza limite che il flip sia completato: quando
     * l'XMB (pulsante PS) prende il video l'attesa non finisce più e
     * l'interfaccia si impunta. Basta accodare il flip: a sincronizzare
     * ci pensa wait_flip, che ha un limite di tempo. */
    if (gcmSetFlip(ctx, (u8)id) == 0) rsxFlushBuffer(ctx);
}

/* Se l'XMB è aperto (pulsante PS) il flip può restare in sospeso a lungo:
 * aspettare senza limite bloccherebbe il thread principale, quindi si tollera
 * al massimo un terzo di secondo e poi si continua a disegnare. */
static void wait_flip(void)
{
    uint64_t start = plat_ticks_ms();
    while (gcmGetFlipStatus() != 0) {
        sysUtilCheckCallback();
        if (plat_ticks_ms() - start > 300) break;
        usleep(500);
    }
    gcmResetFlipStatus();
}

static void sysutil_cb(u64 status, u64 param, void *usr)
{
    (void)param; (void)usr;
    if (status == SYSUTIL_EXIT_GAME) exit_req = 1;
}

static int video_init(void)
{
    host_addr = memalign(1024 * 1024, HOST_SIZE);
    if (!host_addr) return -1;
    if (rsxInit(&ctx, CB_SIZE, HOST_SIZE, host_addr) != 0 || !ctx) return -1;

    videoState state;
    if (videoGetState(VIDEO_PRIMARY, 0, &state) != 0) return -1;
    int res_id = state.displayMode.resolution;
    /* l'interfaccia è pensata per 1280x720: usa il 720p se il televisore lo accetta */
    if (videoGetResolutionAvailability(VIDEO_PRIMARY, VIDEO_RESOLUTION_720, VIDEO_ASPECT_AUTO, 0) == 1)
        res_id = VIDEO_RESOLUTION_720;
    videoResolution res;
    if (videoGetResolution(res_id, &res) != 0) return -1;

    videoConfiguration vc;
    memset(&vc, 0, sizeof(vc));
    vc.resolution = (u8)res_id;
    vc.format = VIDEO_BUFFER_FORMAT_XRGB;
    vc.pitch = res.width * sizeof(u32);
    vc.aspect = VIDEO_ASPECT_AUTO;
    wait_rsx_idle();
    if (videoConfigure(VIDEO_PRIMARY, &vc, NULL, 0) != 0) {
        /* ripiega sulla risoluzione attuale */
        res_id = state.displayMode.resolution;
        videoGetResolution(res_id, &res);
        vc.resolution = (u8)res_id;
        vc.pitch = res.width * sizeof(u32);
        if (videoConfigure(VIDEO_PRIMARY, &vc, NULL, 0) != 0) return -1;
    }
    videoGetState(VIDEO_PRIMARY, 0, &state);
    gcmSetFlipMode(GCM_FLIP_VSYNC);

    disp_w = res.width;
    disp_h = res.height;
    for (int i = 0; i < 2; i++) {
        rsx_buf[i] = rsxMemalign(64, disp_w * disp_h * 4);
        if (!rsx_buf[i]) return -1;
        rsxAddressToOffset(rsx_buf[i], &rsx_off[i]);
        gcmSetDisplayBuffer(i, rsx_off[i], disp_w * 4, disp_w, disp_h);
        memset(rsx_buf[i], 0, disp_w * disp_h * 4);
    }
    back.w = SCREEN_W;
    back.h = SCREEN_H;
    back.px = memalign(128, SCREEN_W * SCREEN_H * 4);
    if (!back.px) return -1;
    memset(back.px, 0, SCREEN_W * SCREEN_H * 4);
    if (disp_w != SCREEN_W || disp_h != SCREEN_H) {
        xmap = malloc(sizeof(int) * disp_w);
        for (int x = 0; x < disp_w; x++) xmap[x] = x * SCREEN_W / disp_w;
    }
    gcmResetFlipStatus();
    do_flip(1);
    cur_buf = 0;
    return 0;
}

fb_t *plat_backbuffer(void) { return &back; }

void plat_present(void)
{
    sysUtilCheckCallback();
    wait_flip();
    u32 *dst = rsx_buf[cur_buf];
    if (!xmap) {
        memcpy(dst, back.px, SCREEN_W * SCREEN_H * 4);
    } else {
        for (int y = 0; y < disp_h; y++) {
            const uint32_t *src = back.px + (y * SCREEN_H / disp_h) * SCREEN_W;
            u32 *row = dst + y * disp_w;
            for (int x = 0; x < disp_w; x++) row[x] = src[xmap[x]];
        }
    }
    do_flip(cur_buf);
    cur_buf ^= 1;
}

/* ---------------- controller ---------------- */

static u32 map_pad(const padData *d)
{
    u32 b = 0;
    if (d->BTN_UP) b |= BTN_UP;
    if (d->BTN_DOWN) b |= BTN_DOWN;
    if (d->BTN_LEFT) b |= BTN_LEFT;
    if (d->BTN_RIGHT) b |= BTN_RIGHT;
    int cross = d->BTN_CROSS, circle = d->BTN_CIRCLE;
    if (enter_circle) { int t = cross; cross = circle; circle = t; }
    if (cross) b |= BTN_OK;
    if (circle) b |= BTN_BACK;
    if (d->BTN_SQUARE) b |= BTN_SQUARE;
    if (d->BTN_TRIANGLE) b |= BTN_TRIANGLE;
    if (d->BTN_L1) b |= BTN_L1;
    if (d->BTN_R1) b |= BTN_R1;
    if (d->BTN_L2) b |= BTN_L2;
    if (d->BTN_R2) b |= BTN_R2;
    if (d->BTN_START) b |= BTN_START;
    if (d->BTN_SELECT) b |= BTN_SELECT;
    if (d->BTN_L3) b |= BTN_L3;
    if (d->BTN_R3) b |= BTN_R3;
    /* levetta sinistra come frecce */
    if (d->ANA_L_V < 40) b |= BTN_UP;
    if (d->ANA_L_V > 215) b |= BTN_DOWN;
    if (d->ANA_L_H < 40) b |= BTN_LEFT;
    if (d->ANA_L_H > 215) b |= BTN_RIGHT;
    return b;
}

uint32_t plat_buttons(void)
{
    padInfo info;
    padData data;
    u32 all = 0;
    if (ioPadGetInfo(&info) != 0) return 0;
    for (int i = 0; i < 7; i++) {
        if (!info.status[i]) { pad_state[i] = 0; continue; }
        if (ioPadGetData(i, &data) == 0 && data.len > 0) pad_state[i] = map_pad(&data);
        all |= pad_state[i];
    }
    return all;
}

int plat_enter_is_circle(void) { return enter_circle; }

/* ---------------- ciclo di vita ---------------- */

int plat_init(void)
{
    sysUtilRegisterCallback(SYSUTIL_EVENT_SLOT0, sysutil_cb, NULL);
    s32 v = 1;
    if (sysUtilGetSystemParamInt(SYSUTIL_SYSTEMPARAM_ID_ENTER_BUTTON_ASSIGN, &v) == 0) enter_circle = (v == 0);
    ioPadInit(7);
    if (video_init() != 0) return -1;
    sysModuleLoad(SYSMODULE_NET);
    sysModuleLoad(SYSMODULE_NETCTL);
    if (netInitialize() == 0) net_ok = 1;
    netCtlInit();
    plat_mkdirs(plat_data_dir());
    return 0;
}

void plat_shutdown(void)
{
    wait_rsx_idle();
    gcmSetWaitFlip(ctx);
    for (int i = 0; i < 2; i++) if (rsx_buf[i]) rsxFree(rsx_buf[i]);
    rsxFinish(ctx, 1);
    free(host_addr);
    free(back.px);
    free(xmap);
    netCtlTerm();
    netDeinitialize();
    sysModuleUnload(SYSMODULE_NETCTL);
    sysModuleUnload(SYSMODULE_NET);
    ioPadEnd();
    sysUtilUnregisterCallback(SYSUTIL_EVENT_SLOT0);
}

int plat_should_exit(void) { return exit_req; }
void plat_request_exit(void) { exit_req = 1; }

uint64_t plat_ticks_ms(void) { return (uint64_t)sysGetSystemTime() / 1000ULL; }
void plat_sleep_ms(int ms) { usleep((useconds_t)ms * 1000); }

void plat_idle(int ms)
{
    sysUtilCheckCallback();
    usleep((useconds_t)ms * 1000);
}

/* ---------------- thread ---------------- */

typedef struct { void (*fn)(void *); void *arg; } tstart_t;

static void thread_tramp(void *a)
{
    tstart_t t = *(tstart_t *)a;
    free(a);
    t.fn(t.arg);
    sysThreadExit(0);
}

int plat_thread_start(void (*fn)(void *), void *arg, const char *name, int stack_kb)
{
    sys_ppu_thread_t id;
    tstart_t *t = malloc(sizeof(tstart_t));
    if (!t) return -1;
    t->fn = fn;
    t->arg = arg;
    char nm[32];
    str_copy(nm, name, sizeof(nm));
    if (sysThreadCreate(&id, thread_tramp, t, 1500, (u64)stack_kb * 1024, 0, nm) != 0) { free(t); return -1; }
    return 0;
}

void plat_mutex_init(plat_mutex_t *m)
{
    sys_mutex_attr_t attr;
    sys_mutex_t mx;
    sysMutexAttrInitialize(attr);
    sysMutexCreate(&mx, &attr);
    m->handle = mx;
}

void plat_mutex_lock(plat_mutex_t *m) { sysMutexLock((sys_mutex_t)m->handle, 0); }
void plat_mutex_unlock(plat_mutex_t *m) { sysMutexUnlock((sys_mutex_t)m->handle); }

/* ---------------- file system ---------------- */

int plat_mkdir(const char *path) { return sysLv2FsMkdir(path, 0777); }

int plat_mkdirs(const char *path)
{
    char tmp[1024];
    str_copy(tmp, path, sizeof(tmp));
    size_t n = strlen(tmp);
    if (n && tmp[n - 1] == '/') tmp[n - 1] = 0;
    /* salta "/dev_xxx" */
    char *start = tmp + 1;
    char *slash = strchr(start, '/');
    while (slash) {
        *slash = 0;
        if (!plat_is_dir(tmp)) sysLv2FsMkdir(tmp, 0777);
        *slash = '/';
        slash = strchr(slash + 1, '/');
    }
    if (!plat_is_dir(tmp)) sysLv2FsMkdir(tmp, 0777);
    return plat_is_dir(tmp) ? 0 : -1;
}

int plat_exists(const char *path)
{
    sysFSStat st;
    return sysLv2FsStat(path, &st) == 0;
}

int plat_is_dir(const char *path)
{
    sysFSStat st;
    if (sysLv2FsStat(path, &st) != 0) return 0;
    return (st.st_mode & 0170000) == 0040000;
}

int64_t plat_file_size(const char *path)
{
    sysFSStat st;
    if (sysLv2FsStat(path, &st) != 0) return -1;
    return (int64_t)st.st_size;
}

int plat_list_dir(const char *path, plat_dir_cb cb, void *ctx_)
{
    s32 fd;
    if (sysLv2FsOpenDir(path, &fd) != 0) return -1;
    sysFSDirent ent;
    u64 read = 0;
    while (sysLv2FsReadDir(fd, &ent, &read) == 0 && read > 0) {
        if (!strcmp(ent.d_name, ".") || !strcmp(ent.d_name, "..")) continue;
        char full[1024];
        path_join(full, sizeof(full), path, ent.d_name);
        sysFSStat st;
        int is_dir = 0;
        uint64_t size = 0;
        if (sysLv2FsStat(full, &st) == 0) {
            is_dir = (st.st_mode & 0170000) == 0040000;
            size = st.st_size;
        } else {
            is_dir = ent.d_type == 1;
        }
        cb(ent.d_name, is_dir, size, ctx_);
    }
    sysLv2FsCloseDir(fd);
    return 0;
}

int plat_rename(const char *from, const char *to) { return sysLv2FsRename(from, to); }
int plat_unlink(const char *path) { return sysLv2FsUnlink(path); }
int plat_rmdir(const char *path) { return sysLv2FsRmdir(path); }

static s32 fs_disk_free(const char *path, u64 *total, u64 *avail)
{
    lv2syscall3(840, (u64)path, (u64)total, (u64)avail);
    return_to_user_prog(s32);
}

uint64_t plat_free_space(const char *path)
{
    char dev[32];
    /* il calcolo si fa sul dispositivo: /dev_hdd0, /dev_usb000 ... */
    str_copy(dev, path, sizeof(dev));
    char *s = strchr(dev + 1, '/');
    if (s) *s = 0;
    u64 total = 0, avail = 0;
    if (fs_disk_free(dev, &total, &avail) != 0) return 0;
    return avail;
}

const char *plat_data_dir(void) { return "/dev_hdd0/game/" APP_ID "/USRDIR/userdata"; }
const char *plat_app_dir(void) { return "/dev_hdd0/game/" APP_ID "/USRDIR"; }
const char *plat_hdd_root(void) { return "/dev_hdd0"; }
const char *plat_packages_dir(void) { return "/dev_hdd0/packages"; }

static const char *usb_roots[] = { "/dev_usb000", "/dev_usb001", "/dev_usb002", "/dev_usb003",
                                   "/dev_usb004", "/dev_usb005", "/dev_usb006", "/dev_usb007" };
const char *plat_usb_root(int i) { return usb_roots[CLAMP(i, 0, 7)]; }
int plat_usb_count(void) { return 8; }

/* ---------------- rete e sistema ---------------- */

int plat_net_ready(void)
{
    s32 st = 0;
    if (!net_ok || netCtlGetState(&st) != 0) return 0;
    return st == NET_CTL_STATE_IPObtained;
}

int plat_local_ip(char *buf, size_t len)
{
    union net_ctl_info info;
    if (!plat_net_ready()) return -1;
    if (netCtlGetInfo(NET_CTL_INFO_IP_ADDRESS, &info) != 0) return -1;
    str_copy(buf, info.ip_address, len);
    return 0;
}

int plat_firmware(char *buf, size_t len)
{
    size_t n;
    char *t = file_read_all("/dev_flash/vsh/etc/version.txt", &n, 4096);
    buf[0] = 0;
    if (!t) return -1;
    char *r = strstr(t, "release:");
    if (r) {
        r += 8;
        char *e = strchr(r, ':');
        if (e) *e = 0;
        /* 04.9000 -> 4.90 */
        double v = atof(r);
        str_printf(buf, len, "%.2f", v);
    }
    free(t);
    return buf[0] ? 0 : -1;
}
