/* Copyright (C) 2026 Qore Technologies, s.r.o. — MIT License */
#ifndef _QORE_TOKENIZER_ERROR_H
#define _QORE_TOKENIZER_ERROR_H

#include <qore/Qore.h>

#include <memory>
#include <stdexcept>
#include <string>

namespace QoreTokenizer {

//! Component error translated into a Qore exception at an encode or decode entry point
class TokenizerError : public std::runtime_error {
public:
    const char* const err;

    TokenizerError(const char* err, const std::string& desc) : std::runtime_error(desc), err(err) {
    }

    //! Raises the Qore exception
    virtual void raise(ExceptionSink* xsink) const {
        xsink->raiseException(err, "%s", what());
    }
};

//! The thread was cancelled or the program interrupted; raise() gives the exception that the library raised for it
class TokenizerCancelled : public TokenizerError {
public:
    explicit TokenizerCancelled(std::shared_ptr<ExceptionSink> cancelled)
            : TokenizerError("THREAD-CANCELLED", "the operation was cancelled"), cancelled(std::move(cancelled)) {
    }

    void raise(ExceptionSink* xsink) const override {
        xsink->assimilate(*cancelled);
    }

private:
    std::shared_ptr<ExceptionSink> cancelled;
};

} // namespace QoreTokenizer

#endif
