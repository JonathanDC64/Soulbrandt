// Stand-in for miniz, which AMD's Vulkan backend includes for compressed shader blobs. The blobs
// gen_permutations.py makes are never compressed, so decompression is never reached.
#pragma once
#include <stddef.h>
typedef unsigned char mz_uint8;
typedef unsigned long mz_ulong;
#define MZ_OK 0
#define MZ_DATA_ERROR (-3)
static inline int mz_uncompress(unsigned char*, mz_ulong*, const unsigned char*, mz_ulong) { return MZ_DATA_ERROR; }
