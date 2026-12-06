/* Copyright (C) 2026 Qore Technologies, s.r.o.
 *
 * A library that depends on ONNX Runtime and libgomp, as the ml and ocr binary modules do (qore#8693): main.c loads it
 * with dlopen(), so that both libraries are loaded only as its dependencies.
 */
#include <omp.h>

extern const void* OrtGetApiBase(void);

int dep_use(void) {
    return OrtGetApiBase() != 0 && omp_get_max_threads() > 0;
}
