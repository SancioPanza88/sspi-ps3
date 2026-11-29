#include "json.h"
#include "util.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

typedef struct {
    const char *p, *end;
    const char *err;
    int depth;
} parser_t;

static void skip_ws(parser_t *ps)
{
    while (ps->p < ps->end && (*ps->p == ' ' || *ps->p == '\t' || *ps->p == '\n' || *ps->p == '\r')) ps->p++;
    /* BOM UTF-8 */
    if (ps->end - ps->p >= 3 && (unsigned char)ps->p[0] == 0xEF && (unsigned char)ps->p[1] == 0xBB && (unsigned char)ps->p[2] == 0xBF) {
        ps->p += 3;
        skip_ws(ps);
    }
}

static json_t *new_node(json_type_t t)
{
    json_t *j = calloc(1, sizeof(json_t));
    if (j) j->type = t;
    return j;
}

static void put_utf8(sbuf_t *b, unsigned cp)
{
    char t[4]; int n;
    if (cp < 0x80) { t[0] = (char)cp; n = 1; }
    else if (cp < 0x800) { t[0] = 0xC0 | (cp >> 6); t[1] = 0x80 | (cp & 0x3F); n = 2; }
    else if (cp < 0x10000) { t[0] = 0xE0 | (cp >> 12); t[1] = 0x80 | ((cp >> 6) & 0x3F); t[2] = 0x80 | (cp & 0x3F); n = 3; }
    else { t[0] = 0xF0 | (cp >> 18); t[1] = 0x80 | ((cp >> 12) & 0x3F); t[2] = 0x80 | ((cp >> 6) & 0x3F); t[3] = 0x80 | (cp & 0x3F); n = 4; }
    sb_addn(b, t, n);
}

static int hex4(const char *p, unsigned *out)
{
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char c = p[i]; v <<= 4;
        if (c >= '0' && c <= '9') v |= c - '0';
        else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
        else return 0;
    }
    *out = v;
    return 1;
}

static char *parse_string_raw(parser_t *ps)
{
    if (ps->p >= ps->end || *ps->p != '"') { ps->err = "attesa stringa"; return NULL; }
    ps->p++;
    sbuf_t b; sb_init(&b);
    while (ps->p < ps->end && *ps->p != '"') {
        const char *run = ps->p;
        while (ps->p < ps->end && *ps->p != '"' && *ps->p != '\\') ps->p++;
        if (ps->p > run) sb_addn(&b, run, (size_t)(ps->p - run));
        if (ps->p < ps->end && *ps->p == '\\') {
            ps->p++;
            if (ps->p >= ps->end) break;
            char c = *ps->p++;
            switch (c) {
            case 'n': sb_add(&b, "\n"); break;
            case 't': sb_add(&b, "\t"); break;
            case 'r': sb_add(&b, "\r"); break;
            case 'b': sb_add(&b, "\b"); break;
            case 'f': sb_add(&b, "\f"); break;
            case 'u': {
                unsigned cp;
                if (ps->end - ps->p < 4 || !hex4(ps->p, &cp)) { ps->err = "escape \\u non valido"; sb_free(&b); return NULL; }
                ps->p += 4;
                if (cp >= 0xD800 && cp <= 0xDBFF && ps->end - ps->p >= 6 && ps->p[0] == '\\' && ps->p[1] == 'u') {
                    unsigned lo;
                    if (hex4(ps->p + 2, &lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        ps->p += 6;
                    }
                }
                put_utf8(&b, cp);
                break;
            }
            default: sb_addn(&b, &c, 1);
            }
        }
    }
    if (ps->p >= ps->end) { ps->err = "stringa non terminata"; sb_free(&b); return NULL; }
    ps->p++;
    if (!b.data) return str_dup("");
    return b.data;
}

static json_t *parse_value(parser_t *ps);

static json_t *parse_container(parser_t *ps, int is_obj)
{
    json_t *node = new_node(is_obj ? JSON_OBJECT : JSON_ARRAY);
    json_t *last = NULL;
    if (!node) { ps->err = "memoria esaurita"; return NULL; }
    if (++ps->depth > 64) { ps->err = "annidamento eccessivo"; json_free(node); return NULL; }
    ps->p++;
    skip_ws(ps);
    if (ps->p < ps->end && *ps->p == (is_obj ? '}' : ']')) { ps->p++; ps->depth--; return node; }
    for (;;) {
        char *key = NULL;
        skip_ws(ps);
        if (is_obj) {
            key = parse_string_raw(ps);
            if (!key) break;
            skip_ws(ps);
            if (ps->p >= ps->end || *ps->p != ':') { ps->err = "atteso ':'"; free(key); break; }
            ps->p++;
        }
        json_t *v = parse_value(ps);
        if (!v) { free(key); break; }
        v->key = key;
        if (last) last->next = v; else node->child = v;
        last = v;
        node->count++;
        skip_ws(ps);
        if (ps->p < ps->end && *ps->p == ',') { ps->p++; continue; }
        if (ps->p < ps->end && *ps->p == (is_obj ? '}' : ']')) { ps->p++; ps->depth--; return node; }
        ps->err = is_obj ? "atteso ',' o '}'" : "atteso ',' o ']'";
        break;
    }
    if (!ps->err) ps->err = "JSON non valido";
    json_free(node);
    return NULL;
}

static json_t *parse_value(parser_t *ps)
{
    skip_ws(ps);
    if (ps->p >= ps->end) { ps->err = "fine inattesa"; return NULL; }
    char c = *ps->p;
    if (c == '{') return parse_container(ps, 1);
    if (c == '[') return parse_container(ps, 0);
    if (c == '"') {
        char *s = parse_string_raw(ps);
        if (!s) return NULL;
        json_t *j = new_node(JSON_STRING);
        if (!j) { free(s); return NULL; }
        j->str = s;
        return j;
    }
    if (c == 't' && ps->end - ps->p >= 4 && !strncmp(ps->p, "true", 4)) { ps->p += 4; json_t *j = new_node(JSON_BOOL); if (j) j->boolean = 1; return j; }
    if (c == 'f' && ps->end - ps->p >= 5 && !strncmp(ps->p, "false", 5)) { ps->p += 5; return new_node(JSON_BOOL); }
    if (c == 'n' && ps->end - ps->p >= 4 && !strncmp(ps->p, "null", 4)) { ps->p += 4; return new_node(JSON_NULL); }
    if (c == '-' || (c >= '0' && c <= '9')) {
        char tmp[64]; size_t n = 0;
        while (ps->p < ps->end && n < sizeof(tmp) - 1 && strchr("+-0123456789.eE", *ps->p)) tmp[n++] = *ps->p++;
        tmp[n] = 0;
        json_t *j = new_node(JSON_NUMBER);
        if (j) j->num = strtod(tmp, NULL);
        return j;
    }
    ps->err = "carattere inatteso";
    return NULL;
}

json_t *json_parse(const char *text, size_t len, char *err, size_t err_size)
{
    parser_t ps = { text, text + len, NULL, 0 };
    json_t *j = parse_value(&ps);
    if (j) {
        skip_ws(&ps);
        if (ps.p < ps.end && *ps.p) { ps.err = "testo extra dopo il JSON"; json_free(j); j = NULL; }
    }
    if (!j && err) {
        int line = 1;
        for (const char *q = text; q < ps.p && q < ps.end; q++) if (*q == '\n') line++;
        str_printf(err, err_size, "%s (riga %d)", ps.err ? ps.err : "errore", line);
    }
    return j;
}

void json_free(json_t *j)
{
    while (j) {
        json_t *next = j->next;
        json_free(j->child);
        free(j->key);
        free(j->str);
        free(j);
        j = next;
    }
}

json_t *json_get(const json_t *obj, const char *key)
{
    if (!obj || obj->type != JSON_OBJECT) return NULL;
    for (json_t *c = obj->child; c; c = c->next)
        if (c->key && !strcmp(c->key, key)) return c;
    return NULL;
}

json_t *json_at(const json_t *arr, int index)
{
    if (!arr || (arr->type != JSON_ARRAY && arr->type != JSON_OBJECT)) return NULL;
    json_t *c = arr->child;
    while (c && index-- > 0) c = c->next;
    return c;
}

const char *json_str(const json_t *obj, const char *key, const char *def)
{
    json_t *v = json_get(obj, key);
    if (v && v->type == JSON_STRING) return v->str;
    return def;
}

double json_num(const json_t *obj, const char *key, double def)
{
    json_t *v = json_get(obj, key);
    if (v && v->type == JSON_NUMBER) return v->num;
    if (v && v->type == JSON_STRING && v->str[0]) return strtod(v->str, NULL);
    return def;
}

int json_bool(const json_t *obj, const char *key, int def)
{
    json_t *v = json_get(obj, key);
    if (v && v->type == JSON_BOOL) return v->boolean;
    if (v && v->type == JSON_NUMBER) return v->num != 0;
    return def;
}
