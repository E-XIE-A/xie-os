// XIE Web fetch layer: strict URL parser, about: pages, file: pages and the (not yet wired) network stub.
// Written for beginners: every function has a plain-English comment. No libc: everything is done by hand.
#pragma GCC optimize("Os")
#include "gfx_web.h"
#include "gfx_fat.h"
#include "gfx_net.h"

void* kmalloc(unsigned int size);
void kfree(void* p);

// ---------------------------------------------------------------- tiny string helpers
static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }                         // length of a text
static int scmp(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return (unsigned char)*a - (unsigned char)*b; }
static char lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }                    // lower-case letter
static bool is_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static bool is_digit(char c) { return c >= '0' && c <= '9'; }
static bool is_hex(char c) { return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
// copy at most n-1 characters and always end with 0 (so a copy can never overflow its buffer)
static void scpy(char* d, const char* s, int n) { int i = 0; for (; i < n - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; }
static bool starts(const char* s, const char* p) { while (*p) { if (lc(*s) != *p) return false; s++; p++; } return true; }   // p must be lower case
static bool same(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static bool has_ext(const char* n, const char* e) { int a = slen(n), b = slen(e); if (a < b) return false; for (int i = 0; i < b; i++) if (lc(n[a - b + i]) != e[i]) return false; return true; }

// ---------------------------------------------------------------- memory with a hard cap
static unsigned int mem_used = 0;
struct MemHdr { unsigned int magic, size; };
// Allocates n zeroed bytes, or returns 0 if the browser would use more than WEB_MEM_CAP bytes in total.
void* web_alloc(unsigned int n) {
    if (n > WEB_MEM_CAP || mem_used + n + 8 > WEB_MEM_CAP) return 0;
    MemHdr* h = (MemHdr*)kmalloc(n + 8);
    if (!h) return 0;
    h->magic = 0x57454231; h->size = n + 8; mem_used += n + 8;
    unsigned char* p = (unsigned char*)(h + 1);
    for (unsigned int i = 0; i < n; i++) p[i] = 0;
    return p;
}
// Gives memory from web_alloc back (a pointer that did not come from web_alloc is ignored).
void web_free(void* p) {
    if (!p) return;
    MemHdr* h = (MemHdr*)p - 1;
    if (h->magic != 0x57454231) return;
    h->magic = 0; mem_used -= h->size;
    kfree(h);
}
unsigned int web_mem_used() { return mem_used; }

// ---------------------------------------------------------------- growing text buffer
// Starts a buffer that can hold cap bytes. Returns false if there was no memory.
bool wb_init(WebBuf* b, unsigned int cap) { b->p = (char*)web_alloc(cap); b->n = 0; b->cap = cap; b->bad = (b->p == 0); return !b->bad; }
// Adds n characters (stops quietly when the buffer is full: the page is then cut short, nothing overflows).
void wb_addn(WebBuf* b, const char* s, unsigned int n) {
    if (b->bad) return;
    for (unsigned int i = 0; i < n; i++) { if (b->n + 1 >= b->cap) { b->bad = true; break; } b->p[b->n++] = s[i]; }
    b->p[b->n] = 0;
}
void wb_add(WebBuf* b, const char* s) { wb_addn(b, s, (unsigned)slen(s)); }
// Adds text for display: < > & " become &lt; &gt; &amp; &quot; so page text can never turn into tags.
void wb_escn(WebBuf* b, const char* s, unsigned int n) {
    for (unsigned int i = 0; i < n && !b->bad; i++) {
        char c = s[i];
        if (c == '<') wb_add(b, "&lt;"); else if (c == '>') wb_add(b, "&gt;"); else if (c == '&') wb_add(b, "&amp;");
        else if (c == '"') wb_add(b, "&quot;"); else wb_addn(b, &c, 1);
    }
}
void wb_esc(WebBuf* b, const char* s) { wb_escn(b, s, (unsigned)slen(s)); }
// Adds a decimal number.
void wb_num(WebBuf* b, unsigned int v) { char t[12]; int n = 0; if (!v) t[n++] = '0'; while (v) { t[n++] = (char)('0' + v % 10); v /= 10; } while (n) wb_addn(b, &t[--n], 1); }

// ---------------------------------------------------------------- the strict URL parser
// Cleans the path part (everything before ? or #): removes "." and ".." segments, so "/a/../b" becomes "/b".
// ".." can never climb above the root. Works in place (the result is never longer than the input).
static void norm_path(char* p) {
    int o = 0, i = 0;
    while (p[i]) {
        i++;                                           // skip the "/"
        int s = i;
        while (p[i] && p[i] != '/' && p[i] != '?') i++;
        int l = i - s;
        bool dot = (l == 1 && p[s] == '.') || (l == 3 && p[s] == '%' && p[s + 1] == '2' && (p[s + 2] == 'e' || p[s + 2] == 'E'));
        bool dd = (l == 2 && p[s] == '.' && p[s + 1] == '.') || (l == 4 && p[s] == '.' && p[s + 1] == '%' && p[s + 2] == '2' && (p[s + 3] == 'e' || p[s + 3] == 'E'));
        if (dot || dd) {
            if (dd && o > 0) { o--; while (o > 0 && p[o] != '/') o--; }       // remove the last segment
            if (!p[i]) p[o++] = '/';                   // "/a/b/.." ends with a slash
            if (p[i] == '?') { if (o == 0) p[o++] = '/'; while (p[i]) p[o++] = p[i++]; break; }
            continue;
        }
        p[o++] = '/';
        for (int k = 0; k < l; k++) p[o++] = p[s + k];
        if (p[i] == '?') { while (p[i]) p[o++] = p[i++]; break; }
    }
    if (o == 0) p[o++] = '/';
    p[o] = 0;
}

static char tmp_in[WEB_MAX_URL + 8];                   // working copy used by web_parse_url (single threaded, so one is enough)

// Strict absolute-URL parser. Accepts only http, https, file and about. Refuses: control characters, backslashes, user:password@,
// IPv6 brackets, non-ASCII host names (type the punycode "xn--..." form instead: we show it raw and never decode it), bad ports.
bool web_parse_url(const char* in, WebUrl* u) {
    u->scheme[0] = u->host[0] = u->path[0] = u->frag[0] = 0; u->port = 0; u->punycode = false;
    while (*in && (unsigned char)*in <= ' ') in++;                                // spaces around the URL are fine
    int n = slen(in);
    while (n > 0 && (unsigned char)in[n - 1] <= ' ') n--;
    if (n == 0 || n > WEB_MAX_URL) return false;
    for (int i = 0; i < n; i++) { unsigned char c = (unsigned char)in[i]; if (c < 0x20 || c == 0x7f || c == '\\') return false; tmp_in[i] = in[i]; }
    tmp_in[n] = 0;
    const char* s = tmp_in;
    int i = 0;
    if (!is_alpha(s[0])) return false;
    while (i < 7 && (is_alpha(s[i]) || is_digit(s[i]) || s[i] == '+' || s[i] == '-' || s[i] == '.')) { u->scheme[i] = lc(s[i]); i++; }
    u->scheme[i] = 0;
    if (s[i] != ':') return false;
    i++;
    bool web = same(u->scheme, "http") || same(u->scheme, "https"), file = same(u->scheme, "file"), about = same(u->scheme, "about");
    if (!web && !file && !about) return false;                                    // javascript: data: ftp: blob: mailto: ... all refused
    const char* rest = s + i;
    if (about) {                                                                  // about:name  (letters, digits, - _ and ? = & for the search page)
        int k = 0;
        for (; rest[k] && rest[k] != '#' && k < 60; k++) { char c = rest[k]; if (!(is_alpha(c) || is_digit(c) || c == '-' || c == '_' || c == '?' || c == '=' || c == '&' || c == '.')) return false; u->path[k] = lc(c); }
        u->path[k] = 0;
        if (rest[k] == '#') scpy(u->frag, rest + k + 1, 48);
        return k > 0;
    }
    if (rest[0] != '/' || rest[1] != '/') return false;                           // "http:foo" and "http:/foo" are refused
    rest += 2;
    int a = 0;
    while (rest[a] && rest[a] != '/' && rest[a] != '?' && rest[a] != '#') a++;    // the authority is rest[0..a)
    if (file) {
        if (!(a == 0 || (a == 9 && starts(rest, "localhost")))) return false;     // file://host/ is not allowed
    } else {
        if (a == 0 || a > 127 + 6) return false;
        int h = 0, port = -1;
        for (int k = 0; k < a; k++) {
            char c = rest[k];
            if (c == '@' || c == '[' || c == ']') return false;                    // user:pass@host tricks and IPv6 are refused
            if (c == ':') { if (port >= 0 || k == 0) return false; port = 0; if (k + 1 >= a) return false; continue; }
            if (port >= 0) { if (!is_digit(c)) return false; port = port * 10 + (c - '0'); if (port > 65535) return false; continue; }
            if ((unsigned char)c >= 0x80) return false;                            // IDN shown raw: no UTF-8 in host names
            if (!(is_alpha(c) || is_digit(c) || c == '-' || c == '.')) return false;
            if (h >= 127) return false;
            u->host[h++] = lc(c);
        }
        u->host[h] = 0;
        if (port == 0) return false;
        bool defp = (port == 80 && same(u->scheme, "http")) || (port == 443 && same(u->scheme, "https"));
        u->port = (port < 0 || defp) ? 0 : port;
        int ll = 0;                                                               // check every label of the host name
        for (int k = 0; k <= h; k++) {
            if (k == h || u->host[k] == '.') {
                if (ll == 0 || ll > 63 || u->host[k - ll] == '-' || u->host[k - 1] == '-') return false;
                if (ll >= 4 && u->host[k - ll] == 'x' && u->host[k - ll + 1] == 'n' && u->host[k - ll + 2] == '-' && u->host[k - ll + 3] == '-') u->punycode = true;
                ll = 0;
            } else ll++;
        }
    }
    // path + query: copy, percent-encoding anything unsafe
    const char* p = rest + a;
    int o = 0;
    if (*p != '/') u->path[o++] = '/';
    for (; *p && *p != '#'; p++) {
        unsigned char c = (unsigned char)*p;
        bool bad = c <= ' ' || c >= 0x7f || c == '"' || c == '<' || c == '>' || c == '^' || c == '`' || c == '{' || c == '|' || c == '}';
        if (c == '%' && is_hex(p[1]) && is_hex(p[2])) bad = false;
        else if (c == '%') bad = true;
        if (o + 4 >= (int)sizeof(u->path)) return false;
        if (bad) { u->path[o++] = '%'; u->path[o++] = "0123456789ABCDEF"[c >> 4]; u->path[o++] = "0123456789ABCDEF"[c & 15]; }
        else u->path[o++] = (char)c;
    }
    u->path[o] = 0;
    norm_path(u->path);
    if (*p == '#') { p++; int f = 0; for (; *p && f < 47; p++) if ((unsigned char)*p > ' ' && (unsigned char)*p < 0x7f) u->frag[f++] = *p; u->frag[f] = 0; }
    return true;
}

// Writes a parsed URL back as text, e.g. "https://example.com:8443/a/b?x=1#top".
void web_url_string(const WebUrl* u, char* out, int max) {
    int o = 0;
    #define PUT(str) { const char* q_ = (str); while (*q_ && o < max - 1) out[o++] = *q_++; }
    PUT(u->scheme); PUT(":");
    if (!same(u->scheme, "about")) {
        PUT("//"); PUT(u->host);
        if (u->port) { char t[8]; int n = 0, v = u->port; while (v) { t[n++] = (char)('0' + v % 10); v /= 10; } PUT(":"); while (n && o < max - 1) out[o++] = t[--n]; }
    }
    PUT(u->path);
    if (u->frag[0]) { PUT("#"); PUT(u->frag); }
    #undef PUT
    out[o] = 0;
}

static char res_buf[WEB_MAX_URL * 2 + 64];            // scratch for web_resolve

// Turns a link found on page "base" into a full, checked URL. "rel" may be absolute, //host/x, /path, ?query, #frag or a relative path.
bool web_resolve(const char* base, const char* rel, char* out, int max) {
    static char r[WEB_MAX_URL + 8];
    int n = 0;
    while (*rel && (unsigned char)*rel <= ' ') rel++;                              // browsers ignore spaces at the ends and tabs/newlines inside
    for (; *rel; rel++) {
        unsigned char c = (unsigned char)*rel;
        if (c == '\t' || c == '\n' || c == '\r') continue;
        if (c < 0x20 || c == 0x7f) return false;
        if (n >= WEB_MAX_URL) return false;
        r[n++] = (char)c;
    }
    while (n > 0 && r[n - 1] == ' ') n--;
    r[n] = 0;
    WebUrl u;
    int i = 0;
    if (is_alpha(r[0])) { while (is_alpha(r[i]) || is_digit(r[i]) || r[i] == '+' || r[i] == '-' || r[i] == '.') i++; }
    if (i > 0 && r[i] == ':') {                                                   // has its own scheme: parse it as it is
        if (!web_parse_url(r, &u)) return false;
        web_url_string(&u, out, max); return true;
    }
    WebUrl b;
    if (!web_parse_url(base, &b)) return false;
    if (same(b.scheme, "about") && r[0] != '#') return false;                    // about: pages have no folder to be relative to
    int o = 0;
    #define PUT(str) { const char* q_ = (str); while (*q_ && o < (int)sizeof(res_buf) - 2) res_buf[o++] = *q_++; }
    PUT(b.scheme); PUT(":");
    if (r[0] == '/' && r[1] == '/') { PUT(r); }
    else {
        if (!same(b.scheme, "about")) { PUT("//"); PUT(b.host); if (b.port) { char t[8]; int k = 0, v = b.port; while (v) { t[k++] = (char)('0' + v % 10); v /= 10; } PUT(":"); while (k) res_buf[o++] = t[--k]; } }
        if (r[0] == '/') { PUT(r); }
        else if (r[0] == '#') { PUT(b.path); PUT(r); }
        else if (r[0] == '?') { const char* q = b.path; while (*q && *q != '?') { if (o < (int)sizeof(res_buf) - 2) res_buf[o++] = *q; q++; } PUT(r); }
        else if (r[0] == 0) { PUT(b.path); }
        else {                                                                    // relative path: replace the file name part of the base path
            int last = 0;
            for (int k = 0; b.path[k] && b.path[k] != '?'; k++) if (b.path[k] == '/') last = k;
            for (int k = 0; k <= last && o < (int)sizeof(res_buf) - 2; k++) res_buf[o++] = b.path[k];
            PUT(r);
        }
    }
    #undef PUT
    res_buf[o] = 0;
    if (!web_parse_url(res_buf, &u)) return false;
    web_url_string(&u, out, max);
    return true;
}

// Turns what the user typed in the address bar into a URL. "example.com" becomes https://example.com/ (HTTPS first!).
// "/Documents/x.html" is a file on the drive. Text with spaces and no dots looks like a search: returns 1 (there is no search engine).
int web_normalize_input(const char* typed, char* out, int max) {
    while (*typed && (unsigned char)*typed <= ' ') typed++;
    int n = slen(typed);
    if (n == 0) { scpy(out, "about:home", max); return 0; }
    bool scheme = false, dot = false, space = false;
    for (int i = 0; i < n; i++) { if (typed[i] == ' ') space = true; if (typed[i] == '.') dot = true; }
    for (int i = 0; typed[i] && (is_alpha(typed[i]) || is_digit(typed[i]) || typed[i] == '+' || typed[i] == '-'); i++) if (typed[i + 1] == ':' ) scheme = true;
    WebUrl u;
    if (scheme) { if (web_parse_url(typed, &u)) { web_url_string(&u, out, max); return 0; } scpy(out, "about:blank", max); return 1; }
    if (typed[0] == '/') {                                                        // a path on the drive
        static char t[WEB_MAX_URL + 16]; scpy(t, "file://", sizeof(t)); int l = 7; for (int i = 0; typed[i] && l < (int)sizeof(t) - 2; i++) t[l++] = typed[i]; t[l] = 0;
        if (web_parse_url(t, &u)) { web_url_string(&u, out, max); return 0; }
    }
    if (!space && dot) {                                                          // looks like a host name: https first
        static char t[WEB_MAX_URL + 16]; scpy(t, "https://", sizeof(t)); int l = 8; for (int i = 0; typed[i] && l < (int)sizeof(t) - 2; i++) t[l++] = typed[i]; t[l] = 0;
        if (web_parse_url(t, &u)) { web_url_string(&u, out, max); return 0; }
    }
    scpy(out, "about:nosearch", max);
    return 1;
}

static const char* scheme_of(const char* url) { return starts(url, "https:") ? "https" : starts(url, "http:") ? "http" : starts(url, "file:") ? "file" : starts(url, "about:") ? "about" : ""; }
static bool same_host(const char* a, const char* b) { WebUrl x, y; if (!web_parse_url(a, &x) || !web_parse_url(b, &y)) return false; return same(x.scheme, y.scheme) && same(x.host, y.host) && x.port == y.port; }
static bool remote(const char* url) { const char* s = scheme_of(url); return same(s, "http") || same(s, "https"); }

// A remote (http/https) page may NOT link to file: or about: (that would let a web page poke at your drive or at the browser's own pages).
bool web_nav_allowed(const char* from_url, const char* to_url) {
    if (remote(from_url) && !remote(to_url)) return false;
    return scheme_of(to_url)[0] != 0;
}
// Pictures and style sheets may only come from the same site as the page (no trackers, no third-party loads), and a secure page never loads plain http.
bool web_subresource_ok(const char* page_url, const char* res_url) {
    if (remote(page_url)) return same_host(page_url, res_url) && (!starts(page_url, "https:") || starts(res_url, "https:"));
    const char* ps = scheme_of(page_url);
    if (same(ps, "file")) return same(scheme_of(res_url), "file");
    return false;
}
// A server may send us to another page of the same kind. Never from https to http, never to file:/about:, and the browser stops after 5 hops.
bool web_redirect_ok(const char* from_url, const char* to_url) {
    if (!remote(to_url)) return false;
    if (starts(from_url, "https:") && !starts(to_url, "https:")) return false;
    return true;
}
// true for pages that were not fetched over an unencrypted network connection
bool web_is_secure(const char* url) { return !starts(url, "http:"); }

const char* web_error_text(int c) {
    switch (c) {
        case WEB_E_NONET: return "Network not available (no card, no link, or the server did not answer)";
        case WEB_E_BADURL: return "This address is not valid";
        case WEB_E_SCHEME: return "This kind of address is blocked";
        case WEB_E_NOTFOUND: return "File not found";
        case WEB_E_TOOBIG: return "The page is too big";
        case WEB_E_MEM: return "Out of memory";
        case WEB_E_INSECURE: return "Not encrypted";
        case WEB_E_BLOCKED: return "This content type is blocked";
        case WEB_E_REDIRECT: return "Unsafe redirect refused";
        case WEB_E_NOTLS: return "https:// needs TLS, which XIE does not have yet. Nothing was sent.";
        case WEB_E_TLS: return "Secure connection failed";
        case WEB_E_TRUNC: return "The page was cut off";
    }
    return "Error";
}

// ---------------------------------------------------------------- the network (NOT wired yet)
// WIRING GUIDE (see docs/browser.md "How the network will be wired"):
//   1. https: net_up() -> dns_resolve(u->host,&ip) -> tcp_open(ip, u->port ? u->port : 443) -> TLS handshake (certificate MUST be checked
//      against the host name, no click-through for bad certificates) -> send "GET path HTTP/1.1\r\nHost: ...\r\nConnection: close\r\n
//      Accept-Encoding: identity\r\nUser-Agent: XIE-Web\r\n\r\n" (no Cookie header, ever, no Referer).
//   2. http:  same without TLS and port 80. The browser only gets here after the user clicked through the warning page.
//   3. Read at most maxlen bytes (stop and return WEB_E_TOOBIG beyond that), parse the status line + headers, copy the Content-Type into mime.
//   4. 301/302/303/307/308: put the Location header into redirect_to and return WEB_REDIRECT (web_fetch checks web_redirect_ok and counts hops).
//   5. Return the body in memory from web_alloc(), with a 0 byte after it, *len = body size, and return 0.
// Wired for plain http (port 80 or the URL port) and for https (TLS 1.3, port 443 or the URL port, certificate always checked).
static int net_fetch_stub_inner(const WebUrl* u, unsigned char** data, unsigned int* len, char* mime, int mimemax,
                   unsigned int maxlen, char* redirect_to, int redirmax);
int net_fetch_stub(const WebUrl* u, unsigned char** data, unsigned int* len, char* mime, int mimemax,
                   unsigned int maxlen, char* redirect_to, int redirmax) {
    net_set_caller("Browser");                          // the connection log shows who asked; the rules treat the Browser as untrusted
    int r = net_fetch_stub_inner(u, data, len, mime, mimemax, maxlen, redirect_to, redirmax);
    net_set_caller(0);
    return r;
}
static int net_fetch_stub_inner(const WebUrl* u, unsigned char** data, unsigned int* len, char* mime, int mimemax,
                   unsigned int maxlen, char* redirect_to, int redirmax) {
    *data = 0; *len = 0;
    // https goes through TLS 1.3 (gfx_tls.cpp) with the certificate checked. It never falls back to plain http.
    const bool tls = (u->scheme[0] == 'h' && u->scheme[4] == 's');
    if (!net_present() || !net_wait_up(300)) return WEB_E_NONET;
    unsigned int cap = maxlen + 8192;                       // headers + body + the 0 byte
    char* buf = (char*)web_alloc(cap);
    if (!buf) return WEB_E_MEM;
    int r = tls ? net_fetch_https_port(u->host, u->path, (unsigned int)(u->port ? u->port : 443), buf, (int)cap - 1)
                : net_fetch_http_port(u->host, u->path, (unsigned int)(u->port ? u->port : 80), buf, (int)cap - 1);
    if (r < 0) { web_free(buf); return (tls && r == -5) ? WEB_E_TLS : WEB_E_NONET; }
    // ---- status line: "HTTP/1.x 200 OK" ----
    int status = 0;
    if (r < 12 || buf[0] != 'H' || buf[1] != 'T' || buf[2] != 'T' || buf[3] != 'P') { web_free(buf); return WEB_E_NOTFOUND; }
    int p = 0; while (p < r && buf[p] != ' ') p++;
    while (p < r && buf[p] == ' ') p++;
    for (int k = 0; k < 3 && p < r && buf[p] >= '0' && buf[p] <= '9'; k++, p++) status = status * 10 + (buf[p] - '0');
    // ---- headers end at the blank line ----
    int body = -1;
    for (int i = 0; i + 3 < r; i++) if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') { body = i + 4; break; }
    if (body < 0) { web_free(buf); return WEB_E_NOTFOUND; }
    mime[0] = 0; if (redirect_to) redirect_to[0] = 0;
    long clen = -1;                                          // Content-Length, if the server sent one
    for (int i = 0; i < body; ) {                            // walk the header lines (case-insensitive names)
        int ls = i; while (i < body && buf[i] != '\n') i++;
        int le = i; i++;
        while (le > ls && buf[le - 1] == '\r') le--;
        int c = ls; while (c < le && buf[c] != ':') c++;
        if (c >= le) continue;
        int vs = c + 1; while (vs < le && buf[vs] == ' ') vs++;
        char nm[16]; int nl = 0; for (int k = ls; k < c && nl < 15; k++) nm[nl++] = lc(buf[k]); nm[nl] = 0;
        if (!scmp(nm, "content-type")) { int m = 0; while (vs < le && m < mimemax - 1) mime[m++] = buf[vs++]; mime[m] = 0; }
        else if (!scmp(nm, "content-length")) { long v = 0; int k = vs; if (k < le) { for (; k < le && buf[k] >= '0' && buf[k] <= '9' && v < 100000000; k++) v = v * 10 + (buf[k] - '0'); if (k == le) clen = v; } }
        else if (!scmp(nm, "location") && redirect_to) { int m = 0; while (vs < le && m < redirmax - 1) redirect_to[m++] = buf[vs++]; redirect_to[m] = 0; }
    }
    if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) { web_free(buf); return redirect_to && redirect_to[0] ? WEB_REDIRECT : WEB_E_REDIRECT; }
    if (status != 200) { web_free(buf); return status == 404 ? WEB_E_NOTFOUND : WEB_E_NONET; }
    if (!mime[0]) scpy(mime, "text/html", mimemax);
    unsigned int n = (unsigned int)(r - body);
    if (n > maxlen) { web_free(buf); return WEB_E_TOOBIG; }
    // Over TLS an attacker can cut a connection short. A page is complete if the server said "close_notify" or if its Content-Length matches.
    if (tls && ((clen >= 0 && (unsigned long)clen != n) || (clen < 0 && !net_https_clean))) { web_free(buf); return WEB_E_TRUNC; }
    for (unsigned int i = 0; i < n; i++) buf[i] = buf[body + i];     // slide the body to the front of the buffer
    buf[n] = 0;
    *data = (unsigned char*)buf; *len = n;
    return 0;
}

// ---------------------------------------------------------------- bookmarks
// Fills the list when /System/bookmarks.txt is missing.
static int bm_defaults(WebBm* o) {
    static const char* const d[][2] = { {"file:///Documents/www/index.html", "Demo pages"}, {"about:home", "Start page"}, {"about:security", "Security"}, {"about:version", "About Web"} };
    for (int i = 0; i < 4; i++) { scpy(o[i].url, d[i][0], 128); scpy(o[i].title, d[i][1], 28); }
    return 4;
}
// Reads /System/bookmarks.txt: each line is "URL Title". Bad lines are skipped. Returns how many bookmarks were read.
int web_bm_load(WebBm* out, int max) {
    if (max > WEB_MAX_BM) max = WEB_MAX_BM;
    if (!fat_ok()) return bm_defaults(out);
    FatEntry e;
    if (!fat_resolve("/System/bookmarks.txt", &e) || (e.attr & FAT_DIR) || e.size > 8192) return bm_defaults(out);
    char* t = (char*)web_alloc(e.size + 2);
    if (!t) return bm_defaults(out);
    unsigned int got = 0;
    int n = 0;
    if (fat_read_file("/System/bookmarks.txt", t, e.size, &got)) {
        t[got] = 0;
        char* p = t;
        while (*p && n < max) {
            char* ls = p; while (*p && *p != '\n') p++;
            char* le = p; if (*p) p++;
            while (le > ls && (le[-1] == '\r' || le[-1] == ' ')) le--;
            *le = 0;
            if (le == ls || ls[0] == '#') continue;
            int u = 0; while (ls[u] && ls[u] != ' ') u++;
            char sv = ls[u]; ls[u] = 0;
            WebUrl w;
            if (u < 127 && web_parse_url(ls, &w)) {
                scpy(out[n].url, ls, 128);
                scpy(out[n].title, sv ? ls + u + 1 : ls, 28);
                n++;
            }
        }
    }
    web_free(t);
    return n;
}
// Writes the bookmark list back to /System/bookmarks.txt.
bool web_bm_save(const WebBm* in, int n) {
    if (!fat_ok()) return false;
    WebBuf b;
    if (!wb_init(&b, 4096)) return false;
    for (int i = 0; i < n && i < WEB_MAX_BM; i++) { wb_add(&b, in[i].url); wb_add(&b, " "); wb_add(&b, in[i].title); wb_add(&b, "\n"); }
    unsigned int c; fat_mkdir(fat_root(), "System", &c);
    bool ok = fat_write_file("/System/bookmarks.txt", b.p, b.n);
    web_free(b.p);
    return ok;
}

// ---------------------------------------------------------------- built-in pages and error pages
static const char* const STYLE =
    "<style>body{background-color:#e8f0fa;color:#1b3552}h1{color:#1f5fa8;font-size:32px}h2{color:#1f5fa8;font-size:18px}"
    "a{color:#1f5fa8}.card{margin:12px 0;padding:12px;background-color:#ffffff;border:1px solid #9bb3d0}.warn{background-color:#fff4d6;border:1px solid #d9a400;padding:8px}"
    ".mid{text-align:center}.bad{color:#a01010}</style>";

// The home page: title, a search box that explains there is no search engine, and the bookmarks.
static void page_home(WebBuf* b) {
    wb_add(b, "<html><head><title>Start page</title>"); wb_add(b, STYLE); wb_add(b, "</head><body>");
    wb_add(b, "<h1 class=mid>Web</h1><p class=mid>A small browser with no JavaScript, no cookies and no tracking.</p>");
    wb_add(b, "<div class=card><form><input type=text size=40 value=\"Search the web\"> <input type=submit value=Search></form>"
              "<p>There is no search engine in XIE yet. Type an address (like example.com) in the bar at the top. Web adds https:// for you.</p></div>");
    wb_add(b, "<div class=card><h2>Bookmarks</h2><ul>");
    WebBm* bm = (WebBm*)web_alloc(sizeof(WebBm) * WEB_MAX_BM);
    int n = bm ? web_bm_load(bm, WEB_MAX_BM) : 0;
    for (int i = 0; i < n; i++) { wb_add(b, "<li><a href=\""); wb_esc(b, bm[i].url); wb_add(b, "\">"); wb_esc(b, bm[i].title); wb_add(b, "</a> <small>"); wb_esc(b, bm[i].url); wb_add(b, "</small>"); }
    web_free(bm);
    wb_add(b, "</ul><p><a href=\"about:history\">History</a></p></div>");
    wb_add(b, "<div class=card><h2>Safe by design</h2><p>Pages are only ever drawn, never run. <a href=\"about:security\">Read what is blocked and why.</a></p></div></body></html>");
}
// about:security: what this browser defends against.
static void page_security(WebBuf* b) {
    wb_add(b, "<html><head><title>Security</title>"); wb_add(b, STYLE); wb_add(b, "</head><body><h1>Security</h1>");
    wb_add(b, "<div class=card><h2>Never executed</h2><ul><li>No JavaScript engine: script tags and on... handlers are counted and ignored."
              "<li>No plugins, no iframes, no embedded objects, no video or audio.<li>javascript:, data: and other schemes are refused by the address parser."
              "<li>meta refresh is ignored: a page cannot send you somewhere else by itself.</ul></div>");
    wb_add(b, "<div class=card><h2>Private by default</h2><ul><li>No cookies, no cache, no referrer, no tracking.<li>Pictures and style sheets load only from the page's own site."
              "<li>https only. A plain http:// address first shows a warning that you must click through, once per site.<li>Web addresses are shown raw: names with xn-- (punycode) are never decoded, "
              "so look-alike letters cannot fool you.<li>user:password@ addresses are refused.<li>A web page can never open file: or about: pages.</ul></div>");
    wb_add(b, "<div class=card><h2>Limits (so a hostile page cannot crash XIE)</h2><ul><li>Pages up to 2 MB, 6000 elements, 48 levels deep, 1000-character attributes."
              "<li>Pictures up to 1 million pixels, 16 per page.<li>All memory is counted: at 14 MB in total the browser refuses to load more.</ul></div>");
    wb_add(b, "<p><a href=\"about:home\">Back to the start page</a></p></body></html>");
}
// about:version
static void page_version(WebBuf* b) {
    wb_add(b, "<html><head><title>About Web</title>"); wb_add(b, STYLE); wb_add(b, "</head><body><h1>Web 1.0</h1><div class=card><p>The XIE web browser.</p><ul>"
              "<li>HTML5-style forgiving parser, small CSS subset<li>Fonts: 8x16 bitmap, 1x and 2x<li>Pictures: BMP and JPEG (PNG when the decoder is built in)"
              "<li>Schemes: https, http (with warning), file, about<li>Network: <b>https (TLS 1.3), plain http after a warning</b></ul><p>Memory used right now: ");
    wb_num(b, mem_used / 1024); wb_add(b, " KB</p></div></body></html>");
}
// about:nosearch
static void page_nosearch(WebBuf* b) {
    wb_add(b, "<html><head><title>No search engine</title>"); wb_add(b, STYLE); wb_add(b, "</head><body><h1>No search engine</h1><div class=warn><p>What you typed is not a web address, and XIE has no search engine yet "
              "(a search engine would also need to know what you look for).</p></div><p>Type an address such as example.com, or go to the <a href=\"about:home\">start page</a>.</p></body></html>");
}
// A page that says what went wrong (and, for the network stub, how to test with local files).
static void page_error(WebBuf* b, int code, const char* url) {
    wb_add(b, "<html><head><title>"); wb_add(b, web_error_text(code)); wb_add(b, "</title>"); wb_add(b, STYLE); wb_add(b, "</head><body><h1 class=bad>");
    wb_add(b, web_error_text(code)); wb_add(b, "</h1><div class=card><p>Address: <b>"); wb_esc(b, url); wb_add(b, "</b></p>");
    if (code == WEB_E_NONET) wb_add(b, "<p>The page could not be loaded: there is no network card or link, no IP address yet, or the server did not answer. Try the Terminal command net to see the status.</p>"
                                        "<p>You can try the demo pages stored on this computer: <a href=\"file:///Documents/www/index.html\">file:///Documents/www/index.html</a></p>");
    else if (code == WEB_E_SCHEME) wb_add(b, "<p>Only https, http, file and about addresses are allowed. Scripts (javascript:), data: and other kinds can never be opened.</p>");
    else if (code == WEB_E_BADURL) wb_add(b, "<p>The address could not be understood. Addresses with user:password@, brackets, spaces, or non-English letters in the host are refused. For international names type the xn-- form.</p>");
    else if (code == WEB_E_NOTFOUND) wb_add(b, "<p>There is no such file on the drive (or the drive is not mounted).</p>");
    else if (code == WEB_E_TOOBIG) wb_add(b, "<p>Pages bigger than 2 MB are not loaded.</p>");
    else if (code == WEB_E_TLS) { wb_add(b, "<p>"); wb_esc(b, net_tls_error_text()); wb_add(b, "</p><p>XIE never lets you click through a bad certificate or a broken secure connection: the page is simply not loaded. "
                                   "Nothing was sent to the site except the secure handshake.</p>"); }
    else if (code == WEB_E_TRUNC) wb_add(b, "<p>The secure connection ended before the whole page arrived. This can be a network problem, or someone cutting the connection on purpose, so XIE does not show half a page.</p>");
    else if (code == WEB_E_BLOCKED) wb_add(b, "<p>Only web pages, text, style sheets and pictures (BMP, JPEG, PNG) can be shown. Nothing is downloaded or run.</p>");
    else if (code == WEB_E_REDIRECT) wb_add(b, "<p>The site tried to send you somewhere that is not allowed (another kind of address, an unencrypted page, or too many hops).</p>");
    else wb_add(b, "<p>Try again later.</p>");
    wb_add(b, "</div><p><a href=\"about:home\">Start page</a></p></body></html>");
}

// Hands a finished WebBuf to the caller as the result of web_fetch.
static int give(WebBuf* b, int code, unsigned char** data, unsigned int* len, char* mime, int mimemax) {
    if (b->bad && !b->p) { *data = 0; *len = 0; return WEB_E_MEM; }
    *data = (unsigned char*)b->p; *len = b->n; scpy(mime, "text/html", mimemax);
    return code;
}
static int error_result(int code, const char* url, unsigned char** data, unsigned int* len, char* mime, int mimemax) {
    WebBuf b;
    if (!wb_init(&b, 4096)) { *data = 0; *len = 0; return code; }
    page_error(&b, code, url);
    give(&b, code, data, len, mime, mimemax);
    return code;
}

// ---------------------------------------------------------------- file: pages
// Decodes %XX in a path. Refuses control characters, backslashes and ".." (so a path can never leave the drive's tree).
static bool file_path(const char* p, char* out, int max) {
    int o = 0;
    for (int i = 0; p[i] && p[i] != '?'; i++) {
        unsigned char c = (unsigned char)p[i];
        if (c == '%' && is_hex(p[i + 1]) && is_hex(p[i + 2])) { int h = is_digit(p[i + 1]) ? p[i + 1] - '0' : (lc(p[i + 1]) - 'a' + 10), l = is_digit(p[i + 2]) ? p[i + 2] - '0' : (lc(p[i + 2]) - 'a' + 10); c = (unsigned char)(h * 16 + l); i += 2; }
        if (c < 0x20 || c == 0x7f || c == '\\' || c == 0) return false;
        if (o >= max - 1) return false;
        out[o++] = (char)c;
    }
    out[o] = 0;
    for (int i = 0; out[i]; i++) if (out[i] == '/' && out[i + 1] == '.' && out[i + 2] == '.' && (out[i + 3] == '/' || out[i + 3] == 0)) return false;
    return o > 0;
}
// Looks at the file name and says what it is. Unknown kinds give "" and are never shown.
static const char* mime_of(const char* n) {
    if (has_ext(n, ".html") || has_ext(n, ".htm")) return "text/html";
    if (has_ext(n, ".css")) return "text/css";
    if (has_ext(n, ".txt") || has_ext(n, ".md") || has_ext(n, ".log") || has_ext(n, ".c") || has_ext(n, ".cpp") || has_ext(n, ".h") || has_ext(n, ".csv") || has_ext(n, ".ini")) return "text/plain";
    if (has_ext(n, ".jpg") || has_ext(n, ".jpeg")) return "image/jpeg";
    if (has_ext(n, ".bmp")) return "image/bmp";
    if (has_ext(n, ".png")) return "image/png";
    return "";
}
// A page listing the files of a folder (used when the folder has no index.html).
static int dir_listing(const char* path, unsigned int cluster, unsigned char** data, unsigned int* len, char* mime, int mimemax) {
    WebBuf b;
    if (!wb_init(&b, 24 * 1024)) { *data = 0; return WEB_E_MEM; }
    FatEntry* list = (FatEntry*)web_alloc(sizeof(FatEntry) * 100);
    int n = list ? fat_list(cluster, list, 100) : 0;
    wb_add(&b, "<html><head><title>Folder "); wb_esc(&b, path); wb_add(&b, "</title>"); wb_add(&b, STYLE); wb_add(&b, "</head><body><h1>Folder ");
    wb_esc(&b, path); wb_add(&b, "</h1><ul>");
    for (int i = 0; i < n; i++) {
        wb_add(&b, "<li><a href=\"");
        for (const char* q = list[i].name; *q; q++) { if (*q == ' ') wb_add(&b, "%20"); else if (*q == '"' || *q == '<' || *q == '>' || *q == '%' || *q == '#' || *q == '?') { char t[4] = {'%', "0123456789ABCDEF"[(unsigned char)*q >> 4], "0123456789ABCDEF"[*q & 15], 0}; wb_add(&b, t); } else wb_addn(&b, q, 1); }
        if (list[i].attr & FAT_DIR) wb_add(&b, "/");
        wb_add(&b, "\">"); wb_esc(&b, list[i].name); if (list[i].attr & FAT_DIR) wb_add(&b, "/"); wb_add(&b, "</a>");
    }
    wb_add(&b, "</ul></body></html>");
    web_free(list);
    return give(&b, 0, data, len, mime, mimemax);
}
// Reads a file from the FAT drive (never more than maxlen bytes).
static int file_fetch(const WebUrl* u, const char* url, unsigned char** data, unsigned int* len, char* mime, int mimemax, unsigned int maxlen) {
    static char path[256];
    if (!file_path(u->path, path, sizeof(path))) return error_result(WEB_E_BADURL, url, data, len, mime, mimemax);
    FatEntry e;
    if (!fat_ok() || !fat_resolve(path, &e)) return error_result(WEB_E_NOTFOUND, url, data, len, mime, mimemax);
    if (e.attr & FAT_DIR) {
        static char idx[280];
        int l = slen(path);
        scpy(idx, path, sizeof(idx)); if (l && idx[l - 1] != '/') idx[l++] = '/'; scpy(idx + l, "index.html", 11);
        FatEntry ie;
        if (fat_resolve(idx, &ie) && !(ie.attr & FAT_DIR)) e = ie; else return dir_listing(path, e.cluster, data, len, mime, mimemax);
        scpy(path, idx, sizeof(path));
    }
    const char* m = mime_of(e.name);
    if (!m[0]) return error_result(WEB_E_BLOCKED, url, data, len, mime, mimemax);
    if (e.size > maxlen) return error_result(WEB_E_TOOBIG, url, data, len, mime, mimemax);
    unsigned char* buf = (unsigned char*)web_alloc(e.size + 2);
    if (!buf) return error_result(WEB_E_MEM, url, data, len, mime, mimemax);
    unsigned int got = 0;
    if (e.size && (!fat_read_file(path, buf, e.size, &got) || got != e.size)) { web_free(buf); return error_result(WEB_E_NOTFOUND, url, data, len, mime, mimemax); }
    *data = buf; *len = e.size; scpy(mime, m, mimemax);
    return WEB_OK;
}

// ---------------------------------------------------------------- web_fetch
// A content type we are willing to show. Everything else (zip, exe, pdf, scripts ...) is refused: nothing is ever downloaded.
static bool mime_ok(const char* m) { return same(m, "text/html") || same(m, "text/plain") || same(m, "text/css") || same(m, "image/jpeg") || same(m, "image/bmp") || same(m, "image/png"); }

int web_fetch_ex(const char* url, unsigned char** data, unsigned int* len, char* mime, int mimemax, unsigned int maxlen) {
    *data = 0; *len = 0; mime[0] = 0;
    if (maxlen > WEB_MAX_PAGE) maxlen = WEB_MAX_PAGE;
    static WebUrl u;                                       // static: it is big, and the browser calls us from one place at a time
    if (!web_parse_url(url, &u)) return error_result(starts(url, "javascript:") || starts(url, "data:") ? WEB_E_SCHEME : WEB_E_BADURL, url, data, len, mime, mimemax);
    if (same(u.scheme, "file")) return file_fetch(&u, url, data, len, mime, mimemax, maxlen);
    if (same(u.scheme, "about")) {
        WebBuf b;
        if (!wb_init(&b, 12 * 1024)) return WEB_E_MEM;
        if (same(u.path, "home")) page_home(&b);
        else if (same(u.path, "security")) page_security(&b);
        else if (same(u.path, "version")) page_version(&b);
        else if (same(u.path, "nosearch")) page_nosearch(&b);
        else if (same(u.path, "blank")) wb_add(&b, "<html><head><title>New tab</title></head><body></body></html>");
        else { web_free(b.p); return error_result(WEB_E_NOTFOUND, url, data, len, mime, mimemax); }
        return give(&b, 0, data, len, mime, mimemax);
    }
    // http / https: ask the network layer; follow at most 5 redirects, each one checked
    static char cur[WEB_MAX_URL + 8], next[WEB_MAX_URL + 8];
    scpy(cur, url, sizeof(cur));
    for (int hop = 0; hop < 6; hop++) {
        next[0] = 0;
        int rc = net_fetch_stub(&u, data, len, mime, mimemax, maxlen, next, sizeof(next));
        if (rc == WEB_REDIRECT) {
            char ab[WEB_MAX_URL + 8];
            if (hop == 5 || !web_resolve(cur, next, ab, sizeof(ab)) || !web_redirect_ok(cur, ab) || !web_parse_url(ab, &u)) return error_result(WEB_E_REDIRECT, url, data, len, mime, mimemax);
            scpy(cur, ab, sizeof(cur));
            continue;
        }
        if (rc != 0) { if (*data) web_free(*data); return error_result(rc, url, data, len, mime, mimemax); }
        char* semi = mime; while (*semi && *semi != ';' && *semi != ' ') semi++;       // "text/html; charset=utf-8" -> "text/html"
        *semi = 0; for (char* q = mime; *q; q++) *q = lc(*q);
        if (!mime_ok(mime) || *len > maxlen) { web_free(*data); return error_result(*len > maxlen ? WEB_E_TOOBIG : WEB_E_BLOCKED, url, data, len, mime, mimemax); }
        return WEB_OK;
    }
    return error_result(WEB_E_REDIRECT, url, data, len, mime, mimemax);
}

// Loads a page with the normal 2 MB limit. See gfx_web.h.
int web_fetch(const char* url, unsigned char** data, unsigned int* len, char* mime, int mimemax) {
    return web_fetch_ex(url, data, len, mime, mimemax, WEB_MAX_PAGE);
}
