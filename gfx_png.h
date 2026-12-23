// XIE PNG decoder + encoder (own code, no libraries). See docs/png.md.
#ifndef GFX_PNG_H
#define GFX_PNG_H

#define PNG_MAX_DIM   4096                 // biggest width or height we accept
#define PNG_MAX_BYTES (20u * 1024 * 1024)  // biggest single buffer we ever ask kmalloc for

// Decodes a PNG file held in memory (all colour types 0/2/3/4/6, 1..16 bits, palette, tRNS, Adam7 or not).
// Returns a kmalloc'ed array of w*h pixels, each 0xAARRGGBB (alpha in the top byte), or 0 on any problem
// (bad/hostile file, too big, out of memory). The caller frees it with kfree(). png_error() says what went wrong.
unsigned int* png_decode(const unsigned char* data, unsigned int len, int* w, int* h);
const char* png_error();
unsigned int png_unzip(const unsigned char* in, unsigned int inlen, unsigned char* out, unsigned int outcap);   // zlib data of unknown size (PDF)

// Encodes w*h pixels (0xAARRGGBB) into a PNG file: filters each row, then zlib (LZ77 + fixed Huffman, or "stored").
// Returns a kmalloc'ed buffer (free it with kfree()) and puts its size in *outlen; 0 on failure.
unsigned char* png_encode(const unsigned int* argb, int w, int h, unsigned int* outlen);

unsigned int png_crc32(unsigned int crc, const unsigned char* p, unsigned int n);   // CRC-32 as PNG uses it (start with 0)

#endif
