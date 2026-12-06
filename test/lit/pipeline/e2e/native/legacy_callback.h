#pragma once
// legacy_callback.h - existing C API taking a function pointer.
#include <cstdint>
extern "C" inline int32_t apply_cb(int32_t (*cb)(int32_t), int32_t v) { return cb(v); }
