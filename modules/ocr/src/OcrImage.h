/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    OcrImage.h

    Qore OCR module: checks images before they are decoded

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#ifndef _QORE_OCR_OCRIMAGE_H
#define _QORE_OCR_OCRIMAGE_H

#include <qore/Qore.h>
#include <qore/QoreSandboxManager.h>

#include <leptonica/allheaders.h>

#include <memory>

namespace QoreOcr {

//! The most pixels that an image can have
constexpr int64 OcrMaxPixels = 256 * 1024 * 1024;

//! The most pixels on each side; Tesseract cannot use more
constexpr int64 OcrMaxSide = 32767;

//! The most pages of a TIFF file that are looked at
constexpr int OcrMaxPages = 65536;

//! The most scans of a JPEG file; libtiff has the same limit
constexpr int OcrMaxJpegScans = 100;

//! Counts memory that a library allocates for the memory limit of the sandbox that governs the calling code
/** Nothing is counted if no sandbox governs it
*/
class OcrMemory {
public:
    DLLLOCAL OcrMemory() = default;

    DLLLOCAL ~OcrMemory() {
        q_sb_free(block);
    }

    OcrMemory(const OcrMemory&) = delete;
    OcrMemory& operator=(const OcrMemory&) = delete;

    //! Counts the given number of bytes instead of the ones before
    /** @return 0, or -1 if an exception was raised
    */
    DLLLOCAL int reserve(double bytes, ExceptionSink* xsink);

private:
    void* block = nullptr;
};

//! Frees an image
struct OcrPixDeleter {
    DLLLOCAL void operator()(Pix* pix) const {
        pixDestroy(&pix);
    }
};

typedef std::unique_ptr<Pix, OcrPixDeleter> OcrPix;

//! An image in one of the supported formats: PNG, JPEG, TIFF, BMP, GIF and PNM
class OcrImage {
public:
    //! The image keeps a pointer to the data
    DLLLOCAL OcrImage(const BinaryNode* data) : data(static_cast<const unsigned char*>(data->getPtr())),
            size(data->size()) {
    }

    //! Returns the number of pages: 1 for all formats but TIFF
    /** @return the number of pages, up to @ref OcrMaxPages; 0 if a TIFF file is not valid
    */
    DLLLOCAL int getPageCount() const;

    //! Checks the size of a page by the header of the image, and counts the memory for the recognition
    /** Nothing is decoded

        @param page the page, starting with 0
        @param memory counts the memory

        @return 0, or -1 if an exception was raised
    */
    DLLLOCAL int check(int page, OcrMemory& memory, ExceptionSink* xsink);

    //! Decodes the page that was checked
    /** @param memory counts more memory if the image needs more than its header says

        @return the image, or nullptr if an exception was raised
    */
    DLLLOCAL OcrPix decode(OcrMemory& memory, ExceptionSink* xsink);

    //! Returns the memory for an image of this size, without what is needed for the text
    DLLLOCAL double getMemory() const {
        return bytes;
    }

private:
    const unsigned char* data;
    size_t size;
    //! The format as Leptonica names it
    l_int32 format = IFF_UNKNOWN;
    int page = 0;
    double bytes = 0;

    //! Returns 0, or -1 if an exception was raised because the size is above the limits
    DLLLOCAL static int checkSize(int64 width, int64 height, ExceptionSink* xsink);

    //! Sets the size and the number of bytes that each pixel needs; returns -1 if the header is not valid
    DLLLOCAL int readHeader(int64& width, int64& height, int& pixel_size);

    //! Returns the number of scans of a JPEG file, up to one more than @ref OcrMaxJpegScans
    DLLLOCAL int getJpegScanCount() const;

    DLLLOCAL int readBmp(int64& width, int64& height, int& pixel_size) const;
    DLLLOCAL int readGif(int64& width, int64& height, int& pixel_size);
    DLLLOCAL int readPng(int64& width, int64& height, int& pixel_size) const;
};

} // namespace QoreOcr

#endif
