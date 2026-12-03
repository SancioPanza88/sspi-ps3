/* Sorgenti di pacchetti installate dall'utente (cataloghi JSON o TSV) e ricerca.
 * Porting della logica di PackageSourceEngineStatic/PackageSourceModels di SSPI PS4. */
#ifndef SSPI_SOURCES_H
#define SSPI_SOURCES_H

#include <stdint.h>
#include <stddef.h>

typedef struct {
    char kind[12];   /* base, update, dlc, theme, homebrew, unknown */
    char *label, *url, *password, *version, *fw, *file_name;
    uint64_t size;
    char sha256[65];
} pkg_entry_t;

typedef struct {
    char title_id[12];
    char region[8];
    char *name, *norm, *group, *desc, *cover;
    pkg_entry_t *pkgs;
    int npkgs;
    int source;
} title_t;

typedef struct {
    char id[64], name[96], url[512], file[80], desc[200], error[200];
    int enabled, ntitles, npkgs;
    uint32_t updated;
    title_t *titles;
} source_t;

#define RESULT_MAX_VARIANTS 16

typedef struct {
    title_t *v[RESULT_MAX_VARIANTS];
    int nv, rank, npkgs;
    char regions[32];
} result_t;

void sources_init(void);
void sources_init_registry(void);
int sources_find_id(const char *id);
void sources_catalog_path(int i, char *out, size_t n);
void sources_free_all(void);
int sources_count(void);
source_t *sources_get(int i);
int sources_generation(void);
int sources_total_titles(void);
int sources_enabled_count(void);

/* Lettura del catalogo, sicura da qualsiasi thread (non tocca le sorgenti installate) */
int sources_parse_file(const char *path, source_t *out, char *err, size_t err_size);
void sources_discard(source_t *parsed);
/* Attiva un catalogo letto con sources_parse_file (solo dal thread dell'interfaccia, operazione rapida).
 * move_text: sposta il file di testo invece di copiarlo. */
int sources_commit(source_t *parsed, const char *text_path, int move_text, const char *origin_url, int replace,
                   char *err, size_t err_size);
/* Installa (o aggiorna se replace >= 0) un catalogo già scaricato in un file temporaneo. */
int sources_install_file(const char *tmp_path, const char *origin_url, int replace, char *err, size_t err_size);
void sources_remove(int i);
void sources_toggle(int i);
void sources_save_registry(void);

/* Ricerca: restituisce il numero di risultati; *out va liberato con free() */
int sources_search(const char *query, int region, result_t **out);
int search_rank(const char *norm_id, const char *norm_name, const char *query_norm);

/* Etichetta leggibile del tipo di pacchetto */
const char *pkg_kind_label(const char *kind);

#endif
