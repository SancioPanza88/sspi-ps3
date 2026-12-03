#include "pair.h"
#include "queue.h"
#include "sources.h"
#include "settings.h"
#include "platform.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#ifdef SSPI_PS3
#include <unistd.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/time.h>
#else
/* build di test su PC */
#include <winsock2.h>
#include <ws2tcpip.h>
#define SHUT_RDWR SD_BOTH
#define close closesocket
#endif

static volatile int g_run, g_running;
static int g_sock = -1;
static plat_mutex_t g_plock;
static int g_lock_ready;

#define PENDING_MAX 8
static char g_pending[PENDING_MAX][512];
static int g_npending;
static char g_notice[4][200];
static int g_nnotice;

static void lock(void) { if (!g_lock_ready) { plat_mutex_init(&g_plock); g_lock_ready = 1; } plat_mutex_lock(&g_plock); }
static void unlock(void) { plat_mutex_unlock(&g_plock); }

int pair_running(void) { return g_running; }

int pair_url(char *out, size_t n)
{
    char ip[64];
    if (!g_running || plat_local_ip(ip, sizeof(ip)) != 0) { out[0] = 0; return -1; }
    str_printf(out, n, "http://%s:%d/?k=%s", ip, g_settings.phone_port, g_settings.phone_token);
    return 0;
}

int pair_take_source(char *url, size_t n)
{
    int ok = 0;
    lock();
    if (g_npending > 0) {
        str_copy(url, g_pending[0], n);
        memmove(g_pending[0], g_pending[1], sizeof(g_pending[0]) * (size_t)(g_npending - 1));
        g_npending--;
        ok = 1;
    }
    unlock();
    return ok;
}

static void notice(const char *msg)
{
    lock();
    if (g_nnotice < 4) str_copy(g_notice[g_nnotice++], msg, sizeof(g_notice[0]));
    unlock();
}

int pair_take_notice(char *msg, size_t n)
{
    int ok = 0;
    lock();
    if (g_nnotice > 0) {
        str_copy(msg, g_notice[0], n);
        memmove(g_notice[0], g_notice[1], sizeof(g_notice[0]) * (size_t)(g_nnotice - 1));
        g_nnotice--;
        ok = 1;
    }
    unlock();
    return ok;
}

/* ---------------- raggruppamento link ---------------- */

/* chiave del set RAR: nome senza ".partN.rar" */
static int rar_set_key(const char *url, char *key, size_t n)
{
    char name[256];
    url_filename(url, name, sizeof(name));
    const char *p = str_find_ci(name, ".part");
    if (!p || !str_ends_ci(name, ".rar")) return 0;
    const char *d = p + 5;
    if (!isdigit((unsigned char)*d)) return 0;
    while (isdigit((unsigned char)*d)) d++;
    if (!str_eq_ci(d, ".rar")) return 0;
    size_t l = (size_t)(p - name);
    if (l >= n) l = n - 1;
    memcpy(key, name, l);
    key[l] = 0;
    return 1;
}

int links_group(char **lines, int n, int *group_of)
{
    char keys[64][256];
    int groups = 0;
    for (int i = 0; i < n && i < 64; i++) {
        char k[256];
        group_of[i] = -1;
        if (rar_set_key(lines[i], k, sizeof(k))) {
            for (int g = 0; g < i; g++)
                if (keys[g][0] && !strcmp(keys[g], k)) { group_of[i] = group_of[g]; break; }
            str_copy(keys[i], k, sizeof(keys[i]));
        } else {
            keys[i][0] = 0;
        }
        if (group_of[i] < 0) group_of[i] = groups++;
    }
    return groups;
}

/* ---------------- HTTP ---------------- */

static void send_all(int s, const char *data, size_t len)
{
    while (len > 0) {
        ssize_t w = send(s, data, len, 0);
        if (w <= 0) return;
        data += w;
        len -= (size_t)w;
    }
}

static void respond(int s, int code, const char *type, const char *body, size_t len)
{
    char head[256];
    const char *status = code == 200 ? "OK" : code == 403 ? "Forbidden" : code == 404 ? "Not Found" : "Bad Request";
    str_printf(head, sizeof(head),
               "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %u\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
               code, status, type, (unsigned)len);
    send_all(s, head, strlen(head));
    send_all(s, body, len);
}

static void respond_json(int s, int code, const char *json) { respond(s, code, "application/json; charset=utf-8", json, strlen(json)); }

static void get_param(const char *query, const char *key, char *out, size_t n)
{
    out[0] = 0;
    if (!query) return;
    size_t kl = strlen(key);
    const char *p = query;
    while (p && *p) {
        if (!strncmp(p, key, kl) && p[kl] == '=') {
            const char *v = p + kl + 1;
            const char *e = strchr(v, '&');
            size_t l = e ? (size_t)(e - v) : strlen(v);
            char *tmp = str_ndup(v, l);
            if (tmp) { url_decode(tmp); str_copy(out, tmp, n); free(tmp); }
            return;
        }
        p = strchr(p, '&');
        if (p) p++;
    }
}

static const char PAGE[] =
"<!doctype html><html><head><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
"<title>SSPI PS3</title><style>"
"body{margin:0;font:15px system-ui,-apple-system,Segoe UI,Roboto,sans-serif;background:#121213;color:#f2f2f4}"
"header{padding:18px 20px;border-bottom:1px solid #2c2c2e;display:flex;align-items:center;gap:10px}"
"header b{font-size:20px;font-style:italic}header span{color:#5b9dff;font-weight:700}"
"main{max-width:680px;margin:auto;padding:16px}section{background:#1f1f21;border-radius:14px;padding:16px;margin-bottom:16px}"
"h2{font-size:15px;margin:0 0 10px;color:#a4a4aa;font-weight:600;text-transform:uppercase;letter-spacing:.06em}"
"textarea,input{width:100%;box-sizing:border-box;background:#121213;color:#f2f2f4;border:1px solid #38383c;border-radius:10px;padding:10px;font:inherit}"
"textarea{min-height:96px}button{background:#5b9dff;color:#fff;border:0;border-radius:10px;padding:10px 16px;font:inherit;font-weight:600;margin-top:10px}"
"button.s{background:#2b2b2e;padding:6px 10px;margin:6px 6px 0 0;font-size:13px}"
".it{border-top:1px solid #2c2c2e;padding:12px 0}.it:first-child{border:0}.t{font-weight:600}.m{color:#a4a4aa;font-size:13px;margin-top:3px}"
".bar{height:6px;background:#38383c;border-radius:3px;margin-top:8px;overflow:hidden}.bar i{display:block;height:100%;background:#5b9dff}"
".e{color:#e5534b}.ok{color:#4cc38a}#msg{min-height:20px;color:#4cc38a;margin-top:8px}"
"</style></head><body><header><b>SSPI</b><span>PS3</span></header><main>"
"<section><h2 id=h1></h2><textarea id=links placeholder='https://…'></textarea>"
"<input id=pw style='margin-top:8px' placeholder=''><button onclick=add()>OK</button><div id=msg></div></section>"
"<section><h2 id=h2></h2><input id=src placeholder='https://…/catalog.json'><button onclick=src()>OK</button></section>"
"<section><h2 id=h3></h2><div id=q></div></section></main><script>"
"var k=new URLSearchParams(location.search).get('k')||'',L=%LANG%;"
"var T=L?{h1:'Add direct links',h2:'Add a package source',h3:'Download queue',pw:'Archive password (optional)',sent:'Sent to the PS3',empty:'Queue is empty',p:'Pause',r:'Resume',x:'Remove',i:'Install'}"
":{h1:'Aggiungi link diretti',h2:'Aggiungi una sorgente',h3:'Coda dei download',pw:'Password archivio (facoltativa)',sent:'Inviato al PS3',empty:'La coda è vuota',p:'Pausa',r:'Riprendi',x:'Rimuovi',i:'Installa'};"
"h1.textContent=T.h1;h2.textContent=T.h2;h3.textContent=T.h3;pw.placeholder=T.pw;"
"function post(u,b){return fetch(u+'?k='+encodeURIComponent(k),{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:b}).then(r=>r.json())}"
"function e(s){return encodeURIComponent(s)}"
"function add(){post('/api/add','links='+e(links.value)+'&password='+e(pw.value)).then(j=>{msg.textContent=j.message||T.sent;links.value='';load()})}"
"function src(){post('/api/source','url='+e(document.getElementById('src').value)).then(j=>{msg.textContent=j.message||T.sent})}"
"function act(id,op){post('/api/action','id='+id+'&op='+op).then(load)}"
"function sz(b){var u=['B','KB','MB','GB'],i=0;while(b>=1024&&i<3){b/=1024;i++}return b.toFixed(i?1:0)+' '+u[i]}"
"function h(s){return String(s).replace(/[&<>\"']/g,c=>'&#'+c.charCodeAt(0)+';')}"
"function load(){fetch('/api/queue?k='+encodeURIComponent(k)).then(r=>r.json()).then(j=>{var o='';"
"j.items.forEach(x=>{var p=x.total?Math.min(100,x.done*100/x.total):0;"
"o+='<div class=it><div class=t>'+h(x.title)+'</div><div class=m>'+h(x.state)+(x.total?' · '+sz(x.done)+' / '+sz(x.total):'')+(x.speed?' · '+sz(x.speed)+'/s':'')+'</div>'"
"+(x.error?'<div class=\"m e\">'+h(x.error)+'</div>':'')+(x.note?'<div class=m>'+h(x.note)+'</div>':'')"
"+(x.active?'<div class=bar><i style=\"width:'+p+'%\"></i></div>':'')"
"+(x.canPause?'<button class=s onclick=act('+x.id+',\"pause\")>'+T.p+'</button>':'')"
"+(x.canResume?'<button class=s onclick=act('+x.id+',\"resume\")>'+T.r+'</button>':'')"
"+(x.canInstall?'<button class=s onclick=act('+x.id+',\"install\")>'+T.i+'</button>':'')"
"+'<button class=s onclick=act('+x.id+',\"remove\")>'+T.x+'</button></div>'});"
"q.innerHTML=o||'<div class=m>'+T.empty+'</div>'}).catch(()=>{})}"
"load();setInterval(load,2000);</script></body></html>";

static const char LOGIN[] =
"<!doctype html><html><head><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'><title>SSPI PS3</title>"
"<style>body{font:16px system-ui;background:#121213;color:#f2f2f4;display:flex;min-height:90vh;align-items:center;justify-content:center}"
"form{background:#1f1f21;padding:24px;border-radius:14px}input,button{font:inherit;padding:10px;border-radius:10px;border:1px solid #38383c;background:#121213;color:#fff}"
"button{background:#5b9dff;border:0;margin-left:8px}</style></head><body><form><p>Code / Codice</p><input name=k autofocus><button>OK</button></form></body></html>";

static void handle_queue(int s)
{
    qview_t *v = malloc(sizeof(qview_t) * 256);
    if (!v) { respond_json(s, 500, "{}"); return; }
    int n = queue_snapshot(v, 256);
    sbuf_t b; sb_init(&b);
    sb_add(&b, "{\"items\":[");
    for (int i = 0; i < n; i++) {
        qview_t *x = &v[i];
        int active = x->state == Q_DOWNLOADING || x->state == Q_EXTRACTING || x->state == Q_VERIFYING || x->state == Q_INSTALLING;
        sb_printf(&b, "%s{\"id\":%u,\"done\":%llu,\"total\":%llu,\"speed\":%.0f,\"active\":%s,\"canPause\":%s,\"canResume\":%s,\"canInstall\":%s,\"title\":",
                  i ? "," : "", (unsigned)x->id, (unsigned long long)x->done, (unsigned long long)x->total, x->speed,
                  active ? "true" : "false",
                  (x->state == Q_DOWNLOADING || x->state == Q_QUEUED) ? "true" : "false",
                  (x->state == Q_PAUSED || x->state == Q_ERROR) ? "true" : "false",
                  (x->state == Q_READY) ? "true" : "false");
        sb_json_str(&b, x->title);
        sb_add(&b, ",\"state\":"); sb_json_str(&b, queue_state_label(x->state));
        sb_add(&b, ",\"error\":"); sb_json_str(&b, x->state == Q_ERROR ? x->error : "");
        sb_add(&b, ",\"note\":"); sb_json_str(&b, (x->state == Q_READY || x->state == Q_DONE) ? x->note : "");
        sb_add(&b, "}");
    }
    sb_add(&b, "]}");
    respond_json(s, 200, b.data);
    sb_free(&b);
    free(v);
}

static void handle_add(int s, const char *body)
{
    char *links = malloc(16384), pw[128];
    if (!links) { respond_json(s, 500, "{}"); return; }
    get_param(body, "links", links, 16384);
    get_param(body, "password", pw, sizeof(pw));
    char *lines[64];
    int n = 0;
    char *save = NULL;
    for (char *l = strtok_r(links, "\r\n \t", &save); l && n < 64; l = strtok_r(NULL, "\r\n \t", &save)) {
        if (str_starts(l, "http://") || str_starts(l, "https://")) lines[n++] = l;
    }
    if (!n) {
        respond_json(s, 200, g_lang ? "{\"message\":\"No valid http(s) link\"}" : "{\"message\":\"Nessun link http(s) valido\"}");
        free(links);
        return;
    }
    int group_of[64];
    int groups = links_group(lines, n, group_of);
    int added = 0;
    for (int g = 0; g < groups; g++) {
        qrequest_t r;
        memset(&r, 0, sizeof(r));
        r.dest = -1;
        for (int i = 0; i < n; i++) if (group_of[i] == g && r.nurls < Q_MAX_PARTS) r.urls[r.nurls++] = lines[i];
        if (!r.nurls) continue;
        char name[256];
        url_filename(r.urls[0], name, sizeof(name));
        r.title = name;
        r.kind = "file";
        r.label = r.nurls > 1 ? L("RAR multiparte", "Multi-part RAR") : "";
        r.password = pw;
        if (r.nurls > 1) {
            /* titolo senza .partN.rar */
            char *p = (char *)str_find_ci(name, ".part");
            if (p) *p = 0;
        } else if (str_ends_ci(name, ".zip") || str_ends_ci(name, ".rar") || str_ends_ci(name, ".7z")) {
            char *dot = strrchr(name, '.');
            if (dot && dot != name) *dot = 0;
        }
        if (queue_add(&r)) added++;
    }
    char msg[200], json[300];
    str_printf(msg, sizeof(msg), L("%d download aggiunti alla coda", "%d downloads added to the queue"), added);
    notice(msg);
    sbuf_t b; sb_init(&b);
    sb_add(&b, "{\"message\":"); sb_json_str(&b, msg); sb_add(&b, "}");
    str_copy(json, b.data, sizeof(json));
    sb_free(&b);
    respond_json(s, 200, json);
    free(links);
}

static void handle_source(int s, const char *body)
{
    char url[512];
    get_param(body, "url", url, sizeof(url));
    str_trim(url);
    if (!str_starts(url, "http://") && !str_starts(url, "https://")) {
        respond_json(s, 200, g_lang ? "{\"message\":\"Invalid URL\"}" : "{\"message\":\"URL non valido\"}");
        return;
    }
    lock();
    if (g_npending < PENDING_MAX) str_copy(g_pending[g_npending++], url, sizeof(g_pending[0]));
    unlock();
    respond_json(s, 200, g_lang ? "{\"message\":\"Source sent: the PS3 is downloading it\"}"
                                : "{\"message\":\"Sorgente inviata: il PS3 la sta scaricando\"}");
}

static void handle_action(int s, const char *body)
{
    char id_s[16], op[16];
    get_param(body, "id", id_s, sizeof(id_s));
    get_param(body, "op", op, sizeof(op));
    uint32_t id = (uint32_t)strtoul(id_s, NULL, 10);
    if (!strcmp(op, "pause")) queue_pause(id);
    else if (!strcmp(op, "resume")) queue_resume(id);
    else if (!strcmp(op, "remove")) queue_remove(id);
    else if (!strcmp(op, "install")) queue_install(id);
    respond_json(s, 200, "{\"ok\":true}");
}

static void handle_client(int c)
{
    char *req = malloc(70000);
    if (!req) return;
    size_t len = 0;
    int header_end = -1;
    size_t content_len = 0;
    uint64_t start = plat_ticks_ms();
    while (len < 69999 && plat_ticks_ms() - start < 5000) {
        ssize_t r = recv(c, req + len, 69999 - len, 0);
        if (r <= 0) break;
        len += (size_t)r;
        req[len] = 0;
        if (header_end < 0) {
            char *e = strstr(req, "\r\n\r\n");
            if (e) {
                header_end = (int)(e - req) + 4;
                const char *cl = str_find_ci(req, "Content-Length:");
                if (cl && cl < e) content_len = (size_t)strtoul(cl + 15, NULL, 10);
            }
        }
        if (header_end >= 0 && len >= (size_t)header_end + content_len) break;
    }
    req[len] = 0;
    if (header_end < 0) { free(req); return; }

    char method[8] = { 0 }, target[1024] = { 0 };
    sscanf(req, "%7s %1023s", method, target);
    char *query = strchr(target, '?');
    if (query) *query++ = 0;
    const char *body = req + header_end;

    char key[32];
    get_param(query, "k", key, sizeof(key));
    int authorized = key[0] && !strcmp(key, g_settings.phone_token);

    if (!strcmp(target, "/") || !strcmp(target, "/index.html")) {
        if (!authorized) {
            respond(c, 200, "text/html; charset=utf-8", LOGIN, strlen(LOGIN));
        } else {
            sbuf_t b; sb_init(&b);
            const char *mark = strstr(PAGE, "%LANG%");
            sb_addn(&b, PAGE, (size_t)(mark - PAGE));
            sb_add(&b, g_lang ? "1" : "0");
            sb_add(&b, mark + 6);
            respond(c, 200, "text/html; charset=utf-8", b.data, b.len);
            sb_free(&b);
        }
    } else if (str_starts(target, "/api/")) {
        if (!authorized) respond_json(c, 403, "{\"error\":\"pairing code required\"}");
        else if (!strcmp(target, "/api/queue")) handle_queue(c);
        else if (!strcmp(target, "/api/add") && !strcmp(method, "POST")) handle_add(c, body);
        else if (!strcmp(target, "/api/source") && !strcmp(method, "POST")) handle_source(c, body);
        else if (!strcmp(target, "/api/action") && !strcmp(method, "POST")) handle_action(c, body);
        else respond_json(c, 404, "{\"error\":\"not found\"}");
    } else {
        respond(c, 404, "text/plain", "not found", 9);
    }
    free(req);
}

static void server(void *arg)
{
    int ls = (int)(intptr_t)arg;
    g_running = 1;
    while (g_run) {
        struct sockaddr_in a;
        socklen_t al = sizeof(a);
        int c = accept(ls, (struct sockaddr *)&a, &al);
        if (c < 0) {
            if (!g_run) break;
            plat_sleep_ms(100);
            continue;
        }
        struct timeval tv = { 5, 0 };
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
        setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv));
        handle_client(c);
        shutdown(c, SHUT_RDWR);
        close(c);
    }
    lock();
    if (g_sock == ls) { close(ls); g_sock = -1; }
    unlock();
    g_running = 0;
}

void pair_start(void)
{
    if (g_running || !g_settings.phone_enabled) return;
    lock(); unlock();
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return;
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof(one));
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)g_settings.phone_port);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(s, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(s, 4) != 0) { close(s); return; }
    g_sock = s;
    g_run = 1;
    if (plat_thread_start(server, (void *)(intptr_t)s, "sspi_phone", 256) != 0) {
        close(s);
        g_sock = -1;
        g_run = 0;
    }
}

void pair_stop(void)
{
    g_run = 0;
    lock();
    int s = g_sock;
    g_sock = -1;
    unlock();
    /* chiudere il socket sblocca accept() nel thread del server */
    if (s >= 0) { shutdown(s, SHUT_RDWR); close(s); }
    for (int i = 0; i < 40 && g_running; i++) plat_sleep_ms(50);
}
