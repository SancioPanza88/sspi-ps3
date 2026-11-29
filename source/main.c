/* Scheletro temporaneo: verifica che toolchain e librerie si colleghino in CI. */
#include <stdio.h>
#include <string.h>
#include <malloc.h>
#include <unistd.h>
#include <ppu-types.h>
#include <rsx/rsx.h>
#include <sysutil/video.h>
#include <sysutil/sysutil.h>
#include <sysmodule/sysmodule.h>
#include <io/pad.h>
#include <net/net.h>
#include <sys/thread.h>
#include <sys/mutex.h>
#include <sys/file.h>
#include <curl/curl.h>
#include <zip.h>
#include <unrar.h>
#include <un7zip.h>

static volatile int probe = 0;

int main(int argc, char **argv)
{
    gcmContextData *ctx = NULL;
    void *host = memalign(1024 * 1024, 1024 * 1024);
    rsxInit(&ctx, 0x80000, 1024 * 1024, host);
    sysModuleLoad(SYSMODULE_NET);
    netInitialize();
    ioPadInit(7);
    curl_global_init(CURL_GLOBAL_ALL);
    if (probe) {
        CURL *c = curl_easy_init();
        curl_easy_cleanup(c);
        int err = 0;
        struct zip *z = zip_open("/dev_hdd0/tmp/x.zip", 0, &err);
        if (z) zip_close(z);
        struct RAROpenArchiveDataEx d; memset(&d, 0, sizeof(d));
        void *h = RAROpenArchiveEx(&d); if (h) RARCloseArchive(h);
        Extract7zFile("/dev_hdd0/tmp/x.7z", "/dev_hdd0/tmp/");
        sys_mutex_t m; sys_mutex_attr_t a; sysMutexAttrInitialize(a); sysMutexCreate(&m, &a);
    }
    ioPadEnd();
    return 0;
}
