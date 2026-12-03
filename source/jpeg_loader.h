#ifndef SSPI_JPEG_LOADER_H
#define SSPI_JPEG_LOADER_H

#ifdef __cplusplus
extern "C" {
#endif

/* Decodifica una JPEG in RGBA (4 byte per pixel, alpha 255). Restituisce un
 * buffer da liberare con free(), oppure NULL se l'immagine non è valida. */
unsigned char *sspi_jpeg_decode(const unsigned char *data, int len, int *w, int *h);

#ifdef __cplusplus
}
#endif

#endif
