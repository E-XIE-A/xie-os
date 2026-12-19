// XIE Web page engine: HTML parser + CSS subset + layout + painting. NOTHING is ever executed: a page is only turned into
// a list of rectangles, text runs and pictures ("items") that html_draw() paints. Limits (page size, elements, depth,
// picture size) are enforced while parsing, so a hostile page can only make itself look broken.
#ifndef GFX_HTML_H
#define GFX_HTML_H

#define HTML_W 884                    // the width pages are laid out in (client width 900 minus the scroll bar)

struct HtmlPage;                      // opaque: everything about one loaded page (freed by html_free)

struct HtmlInfo {
    char title[64];                   // <title> text (or the URL when there is none)
    int  height;                      // total height of the laid out page in pixels
    int  nscripts;                    // <script> elements found and ignored
    int  nblocked;                    // other things refused: on... handlers, iframes, objects, cross-site pictures, meta refresh ...
    int  nforms;                      // forms shown read-only
    int  nimages;                     // pictures shown
    int  nnodes;                      // elements + text pieces kept
    bool truncated;                   // some limit was hit, the page is shown cut short
    char note[64];                    // which limit ("too many elements" ...), empty when none
    unsigned int canvas;              // page background colour 0x00RRGGBB
};

// Builds a page from bytes. mime is "text/html", "text/plain" or "image/...". url is the address (used to resolve links and pictures).
// Returns 0 only when memory ran out. The bytes are not kept: the caller may free them afterwards.
HtmlPage* html_load(const char* url, const unsigned char* data, unsigned int len, const char* mime);
void html_free(HtmlPage* p);
const HtmlInfo* html_info(const HtmlPage* p);

// Paints the part of the page that starts scroll pixels from the top into the screen rectangle (x,y,w,h). Not flipped.
void html_draw(const HtmlPage* p, int x, int y, int w, int h, int scroll);

// Links: html_link_at gives the number of the link under page position (px,py), or -1. html_link_url gives its absolute URL.
int  html_link_at(const HtmlPage* p, int px, int py);
const char* html_link_url(const HtmlPage* p, int link);

// Find in page. Sets the search text (empty = off), returns how many matches there are. html_find_go(k) scrolls target for the k-th (0-based) one.
int  html_find_set(HtmlPage* p, const char* needle);
int  html_find_go(HtmlPage* p, int k);      // returns the page y position of match k, or -1

// the browser tells us which URLs were visited (so links can be coloured)
extern bool (*html_visited_cb)(const char* url);

#endif
