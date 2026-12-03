/* SSPI PS3 - Super Simple Package Installer per PlayStation 3
 * Porting di SSPI (https://github.com/Xyhlo/SSPI) per console PS3 con CFW/HEN. */
#include "platform.h"
#include "gfx.h"
#include "ui.h"
#include "settings.h"
#include "sources.h"
#include "queue.h"
#include "http.h"
#include "pair.h"
#include "cover.h"
#include "util.h"

#ifdef SSPI_PS3
#include <sys/process.h>
/* priorità del thread principale e stack da 1 MB (il default di PSL1GHT è piccolo) */
SYS_PROCESS_PARAM(1001, 0x100000);
#endif

int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    if (plat_init() != 0) return 1;
    plat_mkdirs(plat_data_dir());
    settings_load();
    http_global_init();
    sources_init_registry();  /* i cataloghi vengono letti in background dall'interfaccia */
    queue_init();
    queue_start_worker();
    cover_init();
    ui_init();

    uint64_t last_pair_try = 0;
    while (!plat_should_exit()) {
        uint64_t now = plat_ticks_ms();
        /* la pagina per il telefono parte appena la rete ha un indirizzo IP */
        if (g_settings.phone_enabled && !pair_running() && now - last_pair_try > 4000) {
            last_pair_try = now;
            if (plat_net_ready()) pair_start();
        }
        uint32_t held = plat_buttons();
        gfx_begin(plat_backbuffer());
        /* si disegna solo quando qualcosa cambia: la CPU resta libera per i download */
        if (ui_frame(held)) plat_present();
        else plat_idle(16);
    }

    pair_stop();
    cover_shutdown();
    queue_shutdown();
    ui_shutdown();
    sources_free_all();
    plat_shutdown();
    return 0;
}
