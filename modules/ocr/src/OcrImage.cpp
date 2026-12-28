/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    OcrImage.cpp

    Qore OCR module: checks images before they are decoded

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#include "OcrImage.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>

namespace QoreOcr {

// what Tesseract needs for each pixel of a page with text, by the kind of image: measured, with a reserve
constexpr int PixelSizeBlack = 4;
constexpr int PixelSizeGray = 10;
constexpr int PixelSizeColor = 20;

static int get16(const unsigned char* p) {
    return p[0] | (p[1] << 8);
}

static int32_t get32(const unsigned char* p) {
    return static_cast<int32_t>(static_cast<uint32_t>(get16(p)) | (static_cast<uint32_t>(get16(p + 2)) << 16));
}

// for the formats that begin with the highest byte
static uint32_t get32high(const unsigned char* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16)
        | (static_cast<uint32_t>(p[2]) << 8) | p[3];
}

int OcrMemory::reserve(double bytes, ExceptionSink* xsink) {
    q_sb_free(block);
    block = nullptr;
    if (!QoreSandboxManagerHelper(QoreSandboxManagerHelper::All)) {
        return 0;
    }
    // the number is limited by the largest image, so it always fits
    size_t size = static_cast<size_t>(bytes);
    // q_sb_malloc() ends the process if the system has no memory, so this is tried before; volatile: a compiler can
    // remove an allocation that nothing uses
    void* volatile p = malloc(size);
    free(p);
    if (!p) {
        xsink->raiseException("OCR-LIMIT-ERROR", "the recognition of the image needs %.0f bytes of memory, which the "
            "system does not have", bytes);
        return -1;
    }
    block = q_sb_malloc(size, xsink);
    return block ? 0 : -1;
}

int OcrImage::getPageCount() const {
    l_int32 fmt;
    if (size < 16 || findFileFormatBuffer(data, &fmt) || !L_FORMAT_IS_TIFF(fmt)) {
        return 1;
    }
    // each page has a directory with the place of the next one; the numbers are as large as the version says
    bool little = data[0] == 'I';
    auto get = [this, little](size_t offset, int length, uint64_t& value) -> int {
        if (offset > size || static_cast<size_t>(length) > size - offset) {
            return -1;
        }
        value = 0;
        for (int i = 0; i < length; ++i) {
            value |= static_cast<uint64_t>(data[offset + i]) << (8 * (little ? i : length - 1 - i));
        }
        return 0;
    };
    uint64_t version;
    get(2, 2, version);
    bool big = version == 43;
    int number = big ? 8 : 4;
    uint64_t offset;
    get(big ? 8 : 4, number, offset);
    int rv = 0;
    while (offset && rv < OcrMaxPages) {
        uint64_t entries;
        if (get(offset, big ? 8 : 2, entries) || entries > size / 12) {
            break;
        }
        ++rv;
        if (get(offset + (big ? 8 : 2) + entries * (big ? 20 : 12), number, offset)) {
            break;
        }
    }
    return rv;
}

int OcrImage::readBmp(int64& width, int64& height, int& pixel_size) const {
    if (size < 54) {
        return -1;
    }
    width = get32(data + 18);
    height = get32(data + 22);
    if (height < 0) {
        height = -height;
    }
    int bits = get16(data + 28);
    pixel_size = bits == 1 ? PixelSizeGray : PixelSizeColor;
    return 0;
}

int OcrImage::readGif(int64& width, int64& height, int& pixel_size) {
    if (size < 13) {
        return -1;
    }
    width = get16(data + 6);
    height = get16(data + 8);
    pixel_size = PixelSizeColor;
    // all pictures in the file are decoded, although only the first one is used, and all other parts are kept, too
    int64 pixels = 0;
    size_t pos = 13 + (data[10] & 0x80 ? static_cast<size_t>(3) << ((data[10] & 7) + 1) : 0);
    bool first = true;
    while (pos < size) {
        unsigned char type = data[pos++];
        // what the library keeps for each picture
        bytes += 200;
        if (type == 0x2c) {
            if (size - pos < 10) {
                break;
            }
            int64 w = get16(data + pos + 4);
            int64 h = get16(data + pos + 6);
            if (first) {
                first = false;
                width = std::max(width, w);
                height = std::max(height, h);
            }
            pixels += w * h;
            unsigned char flags = data[pos + 8];
            pos += 10 + (flags & 0x80 ? static_cast<size_t>(3) << ((flags & 7) + 1) : 0);
        } else if (type == 0x21) {
            ++pos;
        } else {
            break;
        }
        // the parts of the data, each with its length
        while (pos < size && data[pos]) {
            if (type == 0x21) {
                bytes += 64 + data[pos];
            }
            pos += static_cast<size_t>(data[pos]) + 1;
        }
        ++pos;
    }
    bytes += static_cast<double>(pixels);
    return pixels > OcrMaxPixels ? 1 : 0;
}

// Calls a function with the type, the start and the length of each complete part of a PNG file
template <typename T>
static void for_each_png_part(const unsigned char* data, size_t size, T func) {
    size_t pos = 8;
    while (size - pos >= 12) {
        // the length of the part, its type, its data and a checksum
        size_t length = static_cast<size_t>(get32high(data + pos)) + 12;
        if (length > size - pos) {
            break;
        }
        func(data + pos + 4, data + pos, length);
        pos += length;
    }
}

static bool is_png_transparency(const unsigned char* type) {
    return !memcmp(type, "tRNS", 4);
}

int OcrImage::readPng(int64& width, int64& height, int& pixel_size) const {
    static const unsigned char start[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
    if (size < 33 || memcmp(data, start, sizeof(start))) {
        return -1;
    }
    width = get32high(data + 16);
    height = get32high(data + 20);
    int bits = data[24];
    int type = data[25];
    // a gray picture with a transparent color is decoded to a color picture
    bool color = type != 0;
    for_each_png_part(data, size, [&color](const unsigned char* type, const unsigned char*, size_t) {
        color = color || is_png_transparency(type);
    });
    // with 16 bits for a color, more is needed to decode it
    pixel_size = color ? PixelSizeColor : bits == 1 ? PixelSizeBlack : PixelSizeGray;
    if (bits == 16) {
        pixel_size += 8;
    }
    return 0;
}

int OcrImage::getJpegScanCount() const {
    int rv = 0;
    size_t pos = 2;
    while (pos < size) {
        // the library looks for the next marker in the same way, in the data of a scan as well as after it: 0xff with
        // another byte than 0, and any number of 0xff between the two
        const void* p = memchr(data + pos, 0xff, size - pos);
        if (!p) {
            break;
        }
        pos = static_cast<const unsigned char*>(p) - data;
        while (pos < size && data[pos] == 0xff) {
            ++pos;
        }
        if (pos == size) {
            break;
        }
        unsigned char marker = data[pos++];
        // a byte of the data, or a marker without a length: those below 0xc0, the restarts, and the start
        if (marker < 0xc0 || (marker >= 0xd0 && marker <= 0xd8)) {
            continue;
        }
        // the end of the picture; more scans than that are not counted
        if (marker == 0xd9 || (marker == 0xda && ++rv > OcrMaxJpegScans) || size - pos < 2) {
            break;
        }
        // a part that is longer than the rest of the data ends the loop
        size_t length = (static_cast<size_t>(data[pos]) << 8) | data[pos + 1];
        pos += std::max(length, static_cast<size_t>(2));
    }
    return rv;
}

int OcrImage::readHeader(int64& width, int64& height, int& pixel_size) {
    l_int32 w = 0, h = 0, bits = 8, colors = 3, other, other2, map = 0;
    switch (format) {
        case IFF_PNG:
            return readPng(width, height, pixel_size);
        case IFF_BMP:
            return readBmp(width, height, pixel_size);
        case IFF_GIF:
            return readGif(width, height, pixel_size);
        case IFF_JFIF_JPEG:
            if (readHeaderMemJpeg(data, size, &w, &h, &colors, &other, &other2)) {
                return -1;
            }
            break;
        case IFF_PNM:
            if (readHeaderMemPnm(data, size, &w, &h, &other, &other2, &bits, &colors)) {
                return -1;
            }
            break;
        default:
            if (readHeaderMemTiff(data, size, page, &w, &h, &bits, &colors, &other, &map, &other2)) {
                return -1;
            }
            break;
    }
    width = w;
    height = h;
    pixel_size = colors > 1 || map ? PixelSizeColor : bits == 1 ? PixelSizeBlack : PixelSizeGray;
    if (bits > 8) {
        pixel_size += 8;
    }
    return 0;
}

int OcrImage::checkSize(int64 width, int64 height, ExceptionSink* xsink) {
    if (width > OcrMaxSide || height > OcrMaxSide || width * height > OcrMaxPixels) {
        xsink->raiseException("OCR-LIMIT-ERROR", "an image can have up to " QLLD " pixels on each side and " QLLD
            " in all, not " QLLD " x " QLLD, +OcrMaxSide, +OcrMaxPixels, width, height);
        return -1;
    }
    return 0;
}

int OcrImage::check(int page, OcrMemory& memory, ExceptionSink* xsink) {
    if (!size) {
        xsink->raiseException("OCR-ERROR", "empty image data");
        return -1;
    }
    // the format is known by the first bytes; the library reads up to 12 of them
    if (size < 16 || findFileFormatBuffer(data, &format)) {
        format = IFF_UNKNOWN;
    }
    if (format != IFF_PNG && format != IFF_JFIF_JPEG && format != IFF_BMP && format != IFF_GIF && format != IFF_PNM
        && !L_FORMAT_IS_TIFF(format)) {
        xsink->raiseException("OCR-ERROR", "failed to decode image data (%zu bytes); supported formats: PNG, JPEG, "
            "TIFF, BMP, GIF", size);
        return -1;
    }
    int pages = getPageCount();
    if (page < 0 || page >= std::max(pages, 1)) {
        xsink->raiseException("OCR-ERROR", "the image has no page %d; it has %d page%s, and the first one is 0", page,
            pages, pages == 1 ? "" : "s");
        return -1;
    }
    this->page = page;
    bytes = 0;
    int64 width = 0, height = 0;
    int pixel_size = 0;
    int rc = readHeader(width, height, pixel_size);
    if (rc < 0 || width <= 0 || height <= 0) {
        xsink->raiseException("OCR-ERROR", "failed to decode image data (%zu bytes): the header is not valid", size);
        return -1;
    }
    if (checkSize(width, height, xsink)) {
        return -1;
    }
    if (rc) {
        xsink->raiseException("OCR-LIMIT-ERROR", "the pictures in a GIF file can have up to " QLLD " pixels in all",
            +OcrMaxPixels);
        return -1;
    }
    // each scan goes over the whole picture, however little data it has, and the decoder cannot be stopped
    if (format == IFF_JFIF_JPEG && getJpegScanCount() > OcrMaxJpegScans) {
        xsink->raiseException("OCR-LIMIT-ERROR", "a JPEG file can have up to %d scans", +OcrMaxJpegScans);
        return -1;
    }
    bytes += static_cast<double>(width * height) * pixel_size;
    return memory.reserve(bytes, xsink);
}

// Returns a PNG file with the parts that belong to the picture: texts, color profiles and the like can need much more
// memory than they have in the file
static std::string get_picture_parts(const unsigned char* data, size_t size) {
    std::string rv(reinterpret_cast<const char*>(data), 8);
    for_each_png_part(data, size, [&rv](const unsigned char* type, const unsigned char* part, size_t length) {
        // a lower-case letter: the picture can be read without this part; Tesseract uses the resolution
        if (!(type[0] & 0x20) || is_png_transparency(type) || !memcmp(type, "pHYs", 4)) {
            rv.append(reinterpret_cast<const char*>(part), length);
        }
    });
    return rv;
}

// Returns the number of bytes that each pixel of a decoded picture needs
static int get_pixel_size(const Pix* pix) {
    int bits = pixGetDepth(pix);
    l_int32 color = bits > 16;
    PixColormap* map = pixGetColormap(const_cast<Pix*>(pix));
    if (map) {
        pixcmapHasColor(map, &color);
    }
    return color ? PixelSizeColor : bits == 1 && !map ? PixelSizeBlack : PixelSizeGray + (bits == 16 ? 8 : 0);
}

OcrPix OcrImage::decode(OcrMemory& memory, ExceptionSink* xsink) {
    OcrPix rv;
    if (format == IFF_PNG) {
        try {
            std::string png = get_picture_parts(data, size);
            rv.reset(pixReadMemPng(reinterpret_cast<const unsigned char*>(png.data()), png.size()));
        } catch (const std::bad_alloc&) {
            xsink->raiseException("OCR-LIMIT-ERROR", "the image needs %zu bytes of memory for a copy of its data, "
                "which the system does not have", size);
            return rv;
        }
    } else if (L_FORMAT_IS_TIFF(format)) {
        rv.reset(pixReadMemTiff(data, size, page));
    } else {
        rv.reset(pixReadMem(data, size));
    }
    if (!rv) {
        xsink->raiseException("OCR-ERROR", "failed to decode image data (%zu bytes)", size);
        return rv;
    }
    // the limits are for the picture that is used, also if the header was not the one of this picture
    if (checkSize(pixGetWidth(rv.get()), pixGetHeight(rv.get()), xsink)) {
        rv.reset();
        return rv;
    }
    double needed = static_cast<double>(pixGetWidth(rv.get())) * pixGetHeight(rv.get()) * get_pixel_size(rv.get());
    if (needed > bytes) {
        bytes = needed;
        if (memory.reserve(bytes, xsink)) {
            rv.reset();
        }
    }
    return rv;
}

} // namespace QoreOcr
