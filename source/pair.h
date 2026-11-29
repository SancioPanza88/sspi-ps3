/* Pagina web per il telefono (porting di PairServer/PhoneCompanion di SSPI) */
#ifndef SSPI_PAIR_H
#define SSPI_PAIR_H

#include <stddef.h>

void pair_start(void);
void pair_stop(void);
int pair_running(void);
/* URL da mostrare (http://IP:porta/?k=TOKEN) */
int pair_url(char *out, size_t n);
/* Sorgenti aggiunte dal telefono in attesa di essere scaricate dal thread UI */
int pair_take_source(char *url, size_t n);
/* Messaggi da mostrare come notifica */
int pair_take_notice(char *msg, size_t n);

/* Gruppi di link: raggruppa le parti di un RAR multiparte */
int links_group(char **lines, int n, int *group_of);

#endif
