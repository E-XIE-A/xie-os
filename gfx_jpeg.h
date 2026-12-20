// XIE baseline JPEG decoder (used by the Media Player for video frames: a video is a list of JPEG pictures).
#ifndef GFX_JPEG_H
#define GFX_JPEG_H

// Decodes a baseline (sequential, Huffman) JPEG: grayscale or YCbCr with 1x1 / 2x1 / 2x2 chroma subsampling.
// Writes pixels as 0x00RRGGBB into out (a picture max_w wide, max_h tall, "stride" pixels per row).
// Returns false when the data is not a supported JPEG or is bigger than max_w x max_h. *w and *h get the picture size.
bool jpeg_decode(const unsigned char* data, unsigned int len, unsigned int* out, int stride, int max_w, int max_h, int* w, int* h);

#endif
