// Forced into every file of AMD's FidelityFX source we build (tools/ffx/CMakeLists.txt), so the same files
// build with GCC and Clang on Linux and the Mac. MSVC and clang-cl on Windows need none of it.
#pragma once

// FFX_TRACE_ERRORS builds (prepare.py --trace): each error return in AMD's code goes through this.
#ifdef __cplusplus
#include <cstdio>
template <typename T>
inline T ffx_trace_err(T v, const char* file, int line)
{
    fprintf(stderr, "ffx: error %d at %s:%d\n", (int)v, file, line);
    return v;
}
#define FFX_TRACE_ERR(v) ffx_trace_err((v), __FILE__, __LINE__)
#endif

#if !defined(_WIN32)
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#include <stdio.h>

#ifdef __cplusplus
#include <cwchar>
#include <cstring>
#include <cmath>
#include <codecvt>
#include <locale>
#include <string>
#include <type_traits>
#endif

// The exported entry points: AMD marks them __declspec(dllexport).
#define __declspec(x) __attribute__((visibility("default")))

#define UNREFERENCED_PARAMETER(x) ((void)(x))
// AMD's own definition (ffx_util.h), which some files use without including it.
#define FFX_UNUSED(x)               ((void)(x))

// MSVC's checked string calls, as AMD uses them (always with a destination array or its size).
#ifdef __cplusplus
template <typename T, size_t N>
constexpr size_t ffx_compat_countof(T (&)[N]) { return N; }
#define _countof(a) ffx_compat_countof(a)

template <size_t N>
inline int wcscpy_s(wchar_t (&dst)[N], const wchar_t* src) { wcsncpy(dst, src, N - 1); dst[N - 1] = 0; return 0; }
inline int wcscpy_s(wchar_t* dst, size_t n, const wchar_t* src) { if (n) { wcsncpy(dst, src, n - 1); dst[n - 1] = 0; } return 0; }
template <size_t N>
inline int strcpy_s(char (&dst)[N], const char* src) { strncpy(dst, src, N - 1); dst[N - 1] = 0; return 0; }
inline int strcpy_s(char* dst, size_t n, const char* src) { if (n) { strncpy(dst, src, n - 1); dst[n - 1] = 0; } return 0; }
template <size_t N>
inline int wcscat_s(wchar_t (&dst)[N], const wchar_t* src) { size_t l = wcslen(dst); if (l < N - 1) { wcsncpy(dst + l, src, N - 1 - l); } dst[N - 1] = 0; return 0; }
#define _TRUNCATE ((size_t)-1)
inline int strncpy_s(char* dst, size_t n, const char* src, size_t count)
{
    if (!n) return 0;
    size_t m = count < n - 1 ? count : n - 1;
    strncpy(dst, src, m);
    dst[m] = 0;
    return 0;
}
// Same arguments as swprintf. (A %s there means a wide string on Windows, a narrow one here: AMD uses it
// in one debug message only.)
#define swprintf_s swprintf
#endif

#endif  // !_WIN32
