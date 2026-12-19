#include <math.h>
#include <stdio.h>
#include <windows.h>

static volatile LONG counter;
static int failures;

static void check(const char *name, int ok) {
  printf("%s: %s\n", name, ok ? "ok" : "FAILED");
  if (!ok)
    failures++;
}

static LONG CALLBACK handler(EXCEPTION_POINTERS *ptrs) {
  switch (ptrs->ExceptionRecord->ExceptionCode) {
  case 0xe0000001:
    return EXCEPTION_CONTINUE_EXECUTION;
  case EXCEPTION_INT_DIVIDE_BY_ZERO:
    ptrs->ContextRecord->Eip += 2;
    ptrs->ContextRecord->Eax = 1234;
    return EXCEPTION_CONTINUE_EXECUTION;
  }
  return EXCEPTION_CONTINUE_SEARCH;
}

static DWORD WINAPI worker(void *arg) {
  for (int i = 0; i < 100000; i++)
    InterlockedIncrement(&counter);
  return 0;
}

int main(void) {
  volatile double x = 2.0;
  HANDLE threads[4];
  int result;
  DWORD start, ms;
  volatile unsigned sum = 0;

  printf("hello from 32-bit x86 code\n");
  check("integer", 6 * 7 == 42);
  check("x87 sqrt", fabs(sqrt(x) - 1.41421356) < 1e-6);
  check("sin", fabs(sin(x) - 0.90929743) < 1e-6);

  AddVectoredExceptionHandler(1, handler);
  RaiseException(0xe0000001, 0, 0, NULL);
  check("RaiseException", 1);
  __asm__ volatile("xor %%ecx, %%ecx\n\tmov $1, %%eax\n\tcltd\n\tidiv %%ecx"
                   : "=a"(result)
                   :
                   : "ecx", "edx");
  check("divide by zero", result == 1234);

  for (int i = 0; i < 4; i++)
    threads[i] = CreateThread(NULL, 0, worker, NULL, 0, NULL);
  WaitForMultipleObjects(4, threads, TRUE, INFINITE);
  check("threads", counter == 400000);

  start = GetTickCount();
  for (unsigned i = 0; i < 10000000; i++)
    sum += i ^ (sum >> 3);
  ms = GetTickCount() - start;
  printf("10M loop iterations: %lu ms\n", ms);

  printf("%s\n", failures ? "FAILED" : "all ok");
  return failures;
}
