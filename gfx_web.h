// XIE Web: the "fetch" layer of the browser. It knows how to turn a URL into bytes, and nothing else:
// no HTML, no drawing. The browser app (gapp_browser.cpp) and the page renderer (gfx_html.cpp) sit on top of it.
//
// Schemes:   about:    built-in pages (about:home, about:security, about:version, about:blank)
//            file:///  reads from the FAT drive, e.g. file:///Documents/www/index.html
//            https://  and  http://   go to net_fetch_stub() below. That is the ONE place the network gets wired in later.
// Everything else (javascript:, data:, ftp:, blob: ...) is refused by the strict URL parser.
// Details and threat model: docs/browser.md
#ifndef GFX_WEB_H
#define GFX_WEB_H

#define WEB_MAX_URL   1000                 // longest URL we accept (characters)
#define WEB_MAX_PAGE  (2u * 1024 * 1024)   // biggest page we load (bytes)
#define WEB_MEM_CAP   (14u * 1024 * 1024)  // all browser memory together (pages, pictures, buffers)
#define WEB_MAX_BM    16                   // bookmarks

// result codes of web_fetch(). 0 = fine, everything else is an error (and *data then holds a ready-made HTML error page)
enum { WEB_OK = 0, WEB_E_NONET = -1, WEB_E_BADURL = -2, WEB_E_SCHEME = -3, WEB_E_NOTFOUND = -4, WEB_E_TOOBIG = -5,
       WEB_E_MEM = -6, WEB_E_INSECURE = -7, WEB_E_BLOCKED = -8, WEB_E_REDIRECT = -9, WEB_E_NOTLS = -10, WEB_E_TLS = -11, WEB_E_TRUNC = -12 };
#define WEB_REDIRECT 1                     // returned by net_fetch_stub() when the server answered with a redirect

// A parsed, normalised URL. path includes the "?query" but not the "#fragment".
struct WebUrl {
    char scheme[8];                        // "http" "https" "file" "about"
    char host[128];                        // lower case, letters digits . - only. Empty for file: and about:
    int  port;                             // 0 = the default port of the scheme
    char path[720];                        // starts with "/" (for about: it is the page name, e.g. "home")
    char frag[48];                         // text after "#" (may be empty)
    bool punycode;                         // some label of the host starts with "xn--" (shown raw, never decoded)
};

// ---- URLs ----
bool web_parse_url(const char* in, WebUrl* u);                       // strict parser. false = refuse
void web_url_string(const WebUrl* u, char* out, int max);            // back to text (the normal form)
bool web_resolve(const char* base, const char* rel, char* out, int max);   // link on page "base" -> absolute normal URL. false = refuse
int  web_normalize_input(const char* typed, char* out, int max);     // address bar text -> URL. returns 0 = URL, 1 = looks like a search (no engine!)
bool web_nav_allowed(const char* from_url, const char* to_url);      // may a LINK on page from_url lead to to_url? (remote pages may never open file: or about:)
bool web_subresource_ok(const char* page_url, const char* res_url);  // may page_url load res_url (picture / style sheet)? same site only
bool web_redirect_ok(const char* from_url, const char* to_url);      // may a server redirect from_url to to_url? (never to another scheme, never https -> http)
bool web_is_secure(const char* url);                                 // https:, file: and about: are "not exposed to the network"; plain http is not
const char* web_error_text(int code);

// ---- fetching ----
// Loads the page. *data = memory (web_alloc) holding the bytes + a 0 byte, *len = size without that 0, mime = "text/html" ...
// Returns 0 on success, or a WEB_E_* code. On error *data is a small HTML error page (so you can always show *data).
// Free with web_free(). *data is 0 only when memory ran out completely.
int  web_fetch(const char* url, unsigned char** data, unsigned int* len, char* mime, int mimemax);
int  web_fetch_ex(const char* url, unsigned char** data, unsigned int* len, char* mime, int mimemax, unsigned int maxlen);

// THE PLACE TO WIRE THE NETWORK IN: see the comment above the function in gfx_web.cpp.
int  net_fetch_stub(const WebUrl* u, unsigned char** data, unsigned int* len, char* mime, int mimemax,
                    unsigned int maxlen, char* redirect_to, int redirmax);

// ---- memory (counts everything so a hostile page cannot eat the whole heap) ----
void* web_alloc(unsigned int n);           // zero-filled, or 0 when the browser's memory cap is reached
void  web_free(void* p);
unsigned int web_mem_used();

// ---- a growing text buffer (to build HTML pages) ----
struct WebBuf { char* p; unsigned int n, cap; bool bad; };
bool wb_init(WebBuf* b, unsigned int cap);     // allocates cap bytes. b->bad is set when it fails or fills up
void wb_add(WebBuf* b, const char* s);
void wb_addn(WebBuf* b, const char* s, unsigned int n);
void wb_esc(WebBuf* b, const char* s);         // adds s with < > & " made harmless
void wb_escn(WebBuf* b, const char* s, unsigned int n);
void wb_num(WebBuf* b, unsigned int v);

// ---- bookmarks: /System/bookmarks.txt, one "URL Title" per line ----
struct WebBm { char url[128]; char title[28]; };
int  web_bm_load(WebBm* out, int max);         // returns how many (the built-in defaults when the file does not exist yet)
bool web_bm_save(const WebBm* in, int n);

#endif
