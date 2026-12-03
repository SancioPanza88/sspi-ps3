#ifndef SSPI_I18N_H
#define SSPI_I18N_H

/* Traduzioni dell'interfaccia. La chiave è la stringa inglese passata a L(it, en).
 * Lingue: 0 italiano, 1 inglese, 2 spagnolo, 3 portoghese, 4 russo, 5 francese.
 * Se una traduzione manca, si usa l'inglese. */
const char *loc_lookup(int lang, const char *it, const char *en);

#endif
