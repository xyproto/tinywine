#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winternl.h"

#include "compat.h"

static HANDLE heap(void) { return NtCurrentTeb()->Peb->ProcessHeap; }

void *malloc(size_t size) {
  return RtlAllocateHeap(heap(), 0, size ? size : 1);
}

void *calloc(size_t count, size_t size) {
  if (size && count > (size_t)-1 / size)
    return NULL;
  return RtlAllocateHeap(heap(), HEAP_ZERO_MEMORY,
                         count * size ? count * size : 1);
}

void free(void *ptr) {
  if (ptr)
    RtlFreeHeap(heap(), 0, ptr);
}

void abort(void) {
  NtTerminateProcess(NtCurrentProcess(), STATUS_UNHANDLED_EXCEPTION);
  for (;;)
    ;
}

void __cdecl _assert(const char *expr, const char *file, unsigned int line) {
  abort();
}

static FILE iob[3];

FILE *__cdecl __acrt_iob_func(unsigned index) {
  return &iob[index < 3 ? index : 2];
}

FILE *__cdecl __iob_func(void) { return iob; }

int __cdecl __stdio_common_vfprintf(unsigned __int64 options, FILE *file,
                                    const char *format, _locale_t locale,
                                    va_list args) {
  return 0;
}

int __cdecl fputc(int c, FILE *file) { return c; }

size_t __cdecl fwrite(const void *ptr, size_t size, size_t count, FILE *file) {
  return count;
}

int clock_gettime(int clock, struct timespec *ts) {
  LARGE_INTEGER counter, freq;
  NtQueryPerformanceCounter(&counter, &freq);
  ts->tv_sec = counter.QuadPart / freq.QuadPart;
  ts->tv_nsec =
      (long)((counter.QuadPart % freq.QuadPart) * 1000000000 / freq.QuadPart);
  return 0;
}

int usleep(unsigned int usec) {
  LARGE_INTEGER timeout;
  timeout.QuadPart = -(LONGLONG)usec * 10;
  NtDelayExecution(FALSE, &timeout);
  return 0;
}

double trunc(double x) {
  if (!(fabs(x) < 4503599627370496.0))
    return x;
  double t = (double)(long long)x;
  return t == 0 ? copysign(0.0, x) : t;
}

double nearbyint(double x) {
  if (!(fabs(x) < 4503599627370496.0))
    return x;
  volatile double big = copysign(4503599627370496.0, x);
  double r = (x + big) - big;
  return r == 0 ? copysign(0.0, x) : r;
}

float nearbyintf(float x) {
  if (!(fabsf(x) < 8388608.0f))
    return x;
  volatile float big = copysignf(8388608.0f, x);
  float r = (x + big) - big;
  return r == 0 ? copysignf(0.0f, x) : r;
}

float sqrtf(float x) { return (float)sqrt(x); }

double log2(double x) { return log(x) * 1.4426950408889634074; }

double exp2(double x) { return pow(2.0, x); }

double frexp(double x, int *exp) {
  union {
    double d;
    unsigned long long u;
  } v = {x};
  int e = (int)(v.u >> 52 & 0x7ff);
  if (!e) {
    if (x == 0) {
      *exp = 0;
      return x;
    }
    v.d = x * 18446744073709551616.0;
    e = (int)(v.u >> 52 & 0x7ff) - 64;
  } else if (e == 0x7ff) {
    *exp = 0;
    return x;
  }
  *exp = e - 1022;
  v.u = (v.u & 0x800fffffffffffffull) | 0x3fe0000000000000ull;
  return v.d;
}

extern int(__cdecl *ntdll_vsnprintf)(char *buf, size_t size, const char *format,
                                     va_list args) __asm__("__imp__vsnprintf");

int __cdecl __stdio_common_vsprintf(unsigned __int64 options, char *buf,
                                    size_t size, const char *format,
                                    _locale_t locale, va_list args) {
  int ret = ntdll_vsnprintf(buf, size, format, args);
  if (buf && size && (ret < 0 || (size_t)ret >= size))
    buf[size - 1] = 0;
  return ret;
}

int __cdecl _dsign(double x) {
  union {
    double d;
    unsigned long long u;
  } v = {x};
  return (int)(v.u >> 63);
}

int __cdecl _fdsign(float x) {
  union {
    float f;
    unsigned int u;
  } v = {x};
  return (int)(v.u >> 31);
}

short __cdecl _dclass(double x) {
  union {
    double d;
    unsigned long long u;
  } v = {x};
  unsigned int e = v.u >> 52 & 0x7ff;
  unsigned long long m = v.u & 0xfffffffffffffull;
  if (e == 0x7ff)
    return m ? FP_NAN : FP_INFINITE;
  if (!e)
    return m ? FP_SUBNORMAL : FP_ZERO;
  return FP_NORMAL;
}

short __cdecl _fdclass(float x) {
  union {
    float f;
    unsigned int u;
  } v = {x};
  unsigned int e = v.u >> 23 & 0xff, m = v.u & 0x7fffff;
  if (e == 0xff)
    return m ? FP_NAN : FP_INFINITE;
  if (!e)
    return m ? FP_SUBNORMAL : FP_ZERO;
  return FP_NORMAL;
}
