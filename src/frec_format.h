#ifndef FREC_FORMAT_H
#define FREC_FORMAT_H

#include <stdint.h>

#define FREC_MAGIC "FREC"
#define FREC_VERSION 1

#define FREC_PIXFMT_RGB565   1
#define FREC_PIXFMT_XRGB8888 2

#define FREC_FLAG_ZLIB   0x01
#define FREC_FLAG_XOR    0x02
#define FREC_FLAG_REPEAT 0x04

typedef struct __attribute__((packed)) {
    char     magic[4];
    uint16_t version;
    uint16_t width;
    uint16_t height;
    uint8_t  bpp;
    uint8_t  pixfmt;
    uint16_t target_fps;
    uint16_t reserved;
} frec_header_t;

typedef struct __attribute__((packed)) {
    uint32_t timestamp_ms;
    uint16_t width;
    uint16_t height;
    uint8_t  bpp;
    uint8_t  flags;
    uint16_t reserved;
    uint32_t payload_size;
} frec_frame_t;

#endif
