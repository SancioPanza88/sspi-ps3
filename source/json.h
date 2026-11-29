/* Parser JSON minimale (DOM). Nessuna dipendenza esterna. */
#ifndef SSPI_JSON_H
#define SSPI_JSON_H

#include <stddef.h>

typedef enum { JSON_NULL, JSON_BOOL, JSON_NUMBER, JSON_STRING, JSON_ARRAY, JSON_OBJECT } json_type_t;

typedef struct json_s {
    json_type_t type;
    char *key;            /* chiave se figlio di un oggetto */
    char *str;            /* valore stringa */
    double num;
    int boolean;
    struct json_s *child; /* primo figlio (array/oggetto) */
    struct json_s *next;  /* fratello successivo */
    int count;            /* numero di figli */
} json_t;

/* Restituisce NULL in caso di errore; err (se non NULL) riceve un messaggio */
json_t *json_parse(const char *text, size_t len, char *err, size_t err_size);
void json_free(json_t *j);

json_t *json_get(const json_t *obj, const char *key);
json_t *json_at(const json_t *arr, int index);
const char *json_str(const json_t *obj, const char *key, const char *def);
double json_num(const json_t *obj, const char *key, double def);
int json_bool(const json_t *obj, const char *key, int def);

#endif
