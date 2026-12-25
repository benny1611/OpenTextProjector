#pragma once
#include "UploadType.h"

// One factory function per kind of upload. Register them in main.cpp.
UploadType makeFontUploadType(uint64_t maxBytes);
UploadType makeVideoUploadType(uint64_t maxBytes);
