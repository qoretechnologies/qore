/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    TesseractEngine.h

    Qore OCR module — Tesseract engine C++ wrapper

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#ifndef _QORE_OCR_TESSERACTENGINE_H
#define _QORE_OCR_TESSERACTENGINE_H

#include "qore/Qore.h"

#include "OcrImage.h"

#include <tesseract/baseapi.h>
#include <leptonica/allheaders.h>

#include <memory>
#include <string>
#include <vector>

namespace QoreOcr {

class QoreTesseractEngine : public AbstractPrivateData {
public:
    //! Initialize Tesseract with the given data path and language(s)
    /** @param datapath path to tessdata directory (or empty for default)
        @param language language code(s) (e.g., "eng", "deu+fra")
        @param xsink exception sink
    */
    QoreTesseractEngine(const QoreStringNode* datapath, const QoreStringNode* language,
        ExceptionSink* xsink);

    ~QoreTesseractEngine();

    //! Extract text from image binary data
    /** @param data raw image bytes (PNG, JPEG, TIFF, BMP, GIF)
        @param page the page of a TIFF file, starting with 0
        @param xsink exception sink
        @return extracted text string
    */
    QoreStringNode* extractText(const BinaryNode* data, int64 page, ExceptionSink* xsink);

    //! Extract text with metadata (text, confidence, blocks)
    /** @param data raw image bytes
        @param page the page of a TIFF file, starting with 0
        @param xsink exception sink
        @return hash with text, confidence, blocks
    */
    QoreHashNode* extractTextWithMetadata(const BinaryNode* data, int64 page, ExceptionSink* xsink);

    //! Returns the number of pages of an image
    static int getPageCount(const BinaryNode* data);

    //! Get engine capabilities
    /** @return hash with has_tesseract, languages, version
    */
    QoreHashNode* getCapabilities() const;

private:
    class Use;

    std::unique_ptr<tesseract::TessBaseAPI> api;
    //! The available languages; with a sandbox and a data directory, the loaded ones
    std::vector<std::string> languages;
    bool initialized = false;

    //! For "used"
    QoreThreadLock lock;
    //! Signaled when a call is done
    QoreCondition done;
    //! True while a call uses the engine
    bool used = false;

    //! Returns the text, and also the other results if "metadata" is true
    QoreHashNode* extract(const BinaryNode* data, int64 page, bool metadata, ExceptionSink* xsink);

    //! Recognizes the text of an image
    /** @param bytes the memory that is counted for the image already

        @return 0, or -1 if an exception was raised
    */
    int recognize(const Pix* pix, double bytes, OcrMemory& memory, ExceptionSink* xsink);
};

} // namespace QoreOcr

#endif // _QORE_OCR_TESSERACTENGINE_H
