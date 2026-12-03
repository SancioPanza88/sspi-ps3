#ifndef SSPI_COVER_H
#define SSPI_COVER_H

#include "gfx.h"

enum { COVER_NONE, COVER_LOADING, COVER_READY, COVER_ERROR };

void cover_init(void);
void cover_shutdown(void);
/* Chiede la copertina di un titolo. Un URL vuoto/NULL toglie la copertina. */
void cover_request(const char *title_id, const char *url);
/* 0 = nessuna, 1 = in caricamento, 2 = pronta, 3 = non disponibile */
int cover_state(void);
/* Prende un riferimento all'immagine pronta (da rilasciare dopo il disegno). */
const image_t *cover_acquire(void);
void cover_release(void);

#endif
