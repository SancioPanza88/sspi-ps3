#ifndef SSPI_UI_H
#define SSPI_UI_H

#include <stdint.h>

void ui_init(void);
/* elabora l'input; restituisce 1 se ha disegnato un nuovo fotogramma da mostrare */
int ui_frame(uint32_t held);
void ui_shutdown(void);
void ui_toast(const char *msg, uint32_t color);

#endif
