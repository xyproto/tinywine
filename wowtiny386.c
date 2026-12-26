#include <stdarg.h>
#include <stdlib.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "wine/debug.h"
#include "winternl.h"

#include "i386.h"

WINE_DEFAULT_DEBUG_CHANNEL(wowtiny386);

void cpui386_sync(CPUI386 *cpu);

enum { SEG_ES, SEG_CS, SEG_SS, SEG_DS, SEG_FS, SEG_GS, SEG_LDT };
enum { EX_DB = 1, EX_BP = 3, EX_GP = 13 };

#define TLS_THREAD 15
#define BATCH 4096
#define SEL_CS 0x23
#define SEL_DS 0x2b
#define SEL_FS 0x53
#define SEL_LDT 0x60
#define LDT_SIZE 8192
#define GDT_ENTRIES 16
#define GUEST_FLAGS 0x00244fd5

struct thread {
  CPUI386 *cpu;
  UINT64 *gdt;
  BOOL in_guest;
};

static BYTE *bop;
static NTSTATUS(WINAPI *unix_call_dispatcher)(UINT64, unsigned int, void *);
static RTL_SRWLOCK gil = RTL_SRWLOCK_INIT;
static volatile LONG waiting;

static void *low_alloc(SIZE_T size, ULONG protect) {
  void *addr = NULL;
  if (NtAllocateVirtualMemory(NtCurrentProcess(), &addr, 0x7fffffff, &size,
                              MEM_COMMIT | MEM_RESERVE, protect))
    return NULL;
  return addr;
}

static void low_free(void *addr) {
  SIZE_T size = 0;
  NtFreeVirtualMemory(NtCurrentProcess(), &addr, &size, MEM_RELEASE);
}

static UINT64 descriptor(UINT32 base, UINT32 limit, UINT32 access,
                         UINT32 flags) {
  return (limit & 0xffff) | ((UINT64)(base & 0xffffff) << 16) |
         ((UINT64)access << 40) | ((UINT64)((limit >> 16) & 0xf) << 48) |
         ((UINT64)flags << 52) | ((UINT64)(base >> 24) << 56);
}

static I386_CONTEXT *guest_context(void) {
  USHORT machine;
  void *ctx = NULL;
  RtlWow64GetCurrentCpuArea(&machine, &ctx, NULL);
  return ctx;
}

static WOW64_CPURESERVED *cpu_reserved(void) {
  return NtCurrentTeb()->TlsSlots[WOW64_TLS_CPURESERVED];
}

static struct thread *current_thread(void) {
  struct thread *t = NtCurrentTeb()->TlsSlots[TLS_THREAD];
  ULONG teb32;

  if (t)
    return t;
  if (!(t = calloc(1, sizeof(*t))))
    return NULL;
  if (!(t->gdt = low_alloc(GDT_ENTRIES * sizeof(UINT64), PAGE_READWRITE))) {
    free(t);
    return NULL;
  }
  teb32 = PtrToUlong(NtCurrentTeb()) + NtCurrentTeb()->WowTebOffset;
  t->gdt[SEL_CS >> 3] = descriptor(0, 0xfffff, 0xfb, 0xc);
  t->gdt[SEL_DS >> 3] = descriptor(0, 0xfffff, 0xf3, 0xc);
  t->gdt[SEL_FS >> 3] = descriptor(teb32, 0xfff, 0xf3, 0x4);
  t->cpu = cpui386_new(6, NULL, 0x100000000ll, NULL);
  cpui386_enable_fpu(t->cpu);
  NtCurrentTeb()->TlsSlots[TLS_THREAD] = t;
  return t;
}

static ULONG ldt_table(void) {
  TEB32 *teb32 =
      (TEB32 *)((char *)NtCurrentTeb() + NtCurrentTeb()->WowTebOffset);
  PEB32 *peb32 = ULongToPtr(teb32->Peb);

  return peb32->SpareUlongs[0] ? peb32->SpareUlongs[0] + LDT_SIZE * 8 : 0;
}

static void load_segment(CPUI386 *cpu, int seg, DWORD sel, int fallback) {
  if (!sel || !cpui386_load_seg(cpu, seg, sel))
    cpui386_load_seg(cpu, seg, fallback);
}

static void load_state(struct thread *t, const I386_CONTEXT *ctx) {
  CPUI386_State s = {0};
  ULONG ldt;

  s.gpr[0] = ctx->Eax;
  s.gpr[1] = ctx->Ecx;
  s.gpr[2] = ctx->Edx;
  s.gpr[3] = ctx->Ebx;
  s.gpr[4] = ctx->Esp;
  s.gpr[5] = ctx->Ebp;
  s.gpr[6] = ctx->Esi;
  s.gpr[7] = ctx->Edi;
  s.ip = ctx->Eip;
  s.flags = (ctx->EFlags & GUEST_FLAGS) | 0x202;
  s.seg[SEG_CS] = SEL_CS | 3;
  s.gdt_base = PtrToUlong(t->gdt);
  s.gdt_limit = GDT_ENTRIES * sizeof(UINT64) - 1;
  s.cr0 = 0x33;
  cpui386_set_state(t->cpu, &s);
  if ((ldt = ldt_table())) {
    t->gdt[SEL_LDT >> 3] = descriptor(ldt, LDT_SIZE * 8 - 1, 0x82, 0);
    cpui386_load_seg(t->cpu, SEG_LDT, SEL_LDT);
  }
  load_segment(t->cpu, SEG_CS, ctx->SegCs, SEL_CS);
  load_segment(t->cpu, SEG_SS, ctx->SegSs, SEL_DS);
  load_segment(t->cpu, SEG_DS, ctx->SegDs, SEL_DS);
  load_segment(t->cpu, SEG_ES, ctx->SegEs, SEL_DS);
  load_segment(t->cpu, SEG_FS, ctx->SegFs, SEL_FS);
  load_segment(t->cpu, SEG_GS, ctx->SegGs, SEL_DS);
}

static void save_state(struct thread *t, I386_CONTEXT *ctx) {
  CPUI386_State s;

  cpui386_get_state(t->cpu, &s);
  ctx->Eax = s.gpr[0];
  ctx->Ecx = s.gpr[1];
  ctx->Edx = s.gpr[2];
  ctx->Ebx = s.gpr[3];
  ctx->Esp = s.gpr[4];
  ctx->Ebp = s.gpr[5];
  ctx->Esi = s.gpr[6];
  ctx->Edi = s.gpr[7];
  ctx->Eip = s.ip;
  ctx->EFlags = s.flags & (GUEST_FLAGS | 0x202);
  ctx->SegCs = s.seg[SEG_CS];
  ctx->SegSs = s.seg[SEG_SS];
  ctx->SegDs = s.seg[SEG_DS];
  ctx->SegEs = s.seg[SEG_ES];
  ctx->SegFs = s.seg[SEG_FS];
  ctx->SegGs = s.seg[SEG_GS];
  ctx->ContextFlags |= CONTEXT_I386_FULL;
}

static void enter_guest(struct thread *t) {
  InterlockedIncrement(&waiting);
  RtlAcquireSRWLockExclusive(&gil);
  InterlockedDecrement(&waiting);
  t->in_guest = TRUE;
}

static void leave_guest(struct thread *t) {
  t->in_guest = FALSE;
  RtlReleaseSRWLockExclusive(&gil);
}

static void guest_syscall(I386_CONTEXT *ctx) {
  ULONG esp = ctx->Esp;

  ctx->Eip = *(ULONG *)ULongToPtr(esp);
  ctx->Esp = esp + 4;
  TRACE("syscall %04lx from %08lx\n", ctx->Eax, ctx->Eip);
  ctx->Eax = Wow64SystemServiceEx(ctx->Eax, ULongToPtr(esp + 8));
  TRACE("syscall returned %08lx\n", ctx->Eax);
}

static void guest_unix_call(I386_CONTEXT *ctx) {
  ULONG esp = ctx->Esp;
  UINT64 handle = *(UINT64 *)ULongToPtr(esp + 4);
  unsigned int code = *(ULONG *)ULongToPtr(esp + 12);
  ULONG args = *(ULONG *)ULongToPtr(esp + 16);

  ctx->Eip = *(ULONG *)ULongToPtr(esp);
  ctx->Esp = esp + 20;
  ctx->Eax = unix_call_dispatcher(handle, code, ULongToPtr(args));
}

static void guest_exception(I386_CONTEXT *ctx, int vector) {
  EXCEPTION_RECORD rec;

  TRACE("exception %d at %08lx\n", vector, ctx->Eip);
  Wow64RaiseException(vector, &rec);
}

static void fault(struct thread *t, I386_CONTEXT *ctx) {
  int excno = cpui386_get_excno(t->cpu);
  ULONG err = cpui386_get_excerr(t->cpu);
  ULONG ip = ctx->Eip;

  if (excno == EX_GP && (err & 2)) {
    if (ip == PtrToUlong(bop))
      guest_syscall(ctx);
    else if (ip == PtrToUlong(bop + 16))
      guest_unix_call(ctx);
    else if ((err >> 3) == 0x29 || (err >> 3) == 0x2d)
      guest_exception(ctx, err >> 3);
    else
      guest_exception(ctx, 0x100);
    return;
  }
  guest_exception(ctx, excno);
}

void WINAPI BTCpuSimulate(void) {
  struct thread *t = current_thread();
  WOW64_CPURESERVED *cpu = cpu_reserved();
  I386_CONTEXT *ctx = guest_context();

  if (!t || !ctx) {
    ERR("no CPU state for this thread\n");
    NtTerminateProcess(NtCurrentProcess(), STATUS_NO_MEMORY);
  }
  for (;;) {
    cpu->Flags &= ~WOW64_CPURESERVED_FLAG_RESET_STATE;
    load_state(t, ctx);
    enter_guest(t);
    while (cpui386_exec(t->cpu, BATCH)) {
      if (!waiting)
        continue;
      leave_guest(t);
      NtYieldExecution();
      enter_guest(t);
    }
    save_state(t, ctx);
    leave_guest(t);
    fault(t, ctx);
  }
}

NTSTATUS WINAPI BTCpuProcessInit(void) {
  static const UNICODE_STRING ntdll = RTL_CONSTANT_STRING(L"ntdll.dll");
  WOW64INFO *info = NtCurrentTeb()->TlsSlots[WOW64_TLS_WOW64INFO];
  HMODULE module;
  void **dispatcher;

  if (!(bop = low_alloc(0x1000, PAGE_EXECUTE_READWRITE)))
    return STATUS_NO_MEMORY;
  bop[0] = bop[16] = 0xcd;
  bop[1] = bop[17] = 0x2e;
  info->CpuFlags |= WOW64_CPUFLAGS_SOFTWARE;
  LdrGetDllHandle(NULL, 0, &ntdll, &module);
  dispatcher =
      RtlFindExportedRoutineByName(module, "__wine_unix_call_dispatcher");
  unix_call_dispatcher = *dispatcher;
  return STATUS_SUCCESS;
}

void WINAPI BTCpuThreadInit(void) { current_thread(); }

void WINAPI BTCpuThreadTerm(HANDLE thread, LONG status) {
  struct thread *t = NtCurrentTeb()->TlsSlots[TLS_THREAD];

  if (!t || (thread && thread != NtCurrentThread()))
    return;
  NtCurrentTeb()->TlsSlots[TLS_THREAD] = NULL;
  cpui386_delete(t->cpu);
  low_free(t->gdt);
  free(t);
}

void *WINAPI BTCpuGetBopCode(void) { return bop; }

void *WINAPI __wine_get_unix_opcode(void) { return bop + 16; }

NTSTATUS WINAPI BTCpuGetContext(HANDLE thread, HANDLE process, void *unknown,
                                I386_CONTEXT *ctx) {
  return RtlWow64GetThreadContext(thread, ctx);
}

NTSTATUS WINAPI BTCpuSetContext(HANDLE thread, HANDLE process, void *unknown,
                                I386_CONTEXT *ctx) {
  return RtlWow64SetThreadContext(thread, ctx);
}

NTSTATUS WINAPI BTCpuResetToConsistentState(EXCEPTION_POINTERS *ptrs) {
  struct thread *t = NtCurrentTeb()->TlsSlots[TLS_THREAD];
  EXCEPTION_RECORD *rec = ptrs->ExceptionRecord;
  I386_CONTEXT *ctx;

  if (!t || !t->in_guest)
    return STATUS_SUCCESS;
  ctx = guest_context();
  cpui386_sync(t->cpu);
  save_state(t, ctx);
  leave_guest(t);
  TRACE("host exception %08lx in guest code at %08lx\n", rec->ExceptionCode,
        ctx->Eip);
  rec->ExceptionAddress = ULongToPtr(ctx->Eip);
  return STATUS_SUCCESS;
}

BOOLEAN WINAPI BTCpuIsProcessorFeaturePresent(UINT feature) {
  switch (feature) {
  case PF_COMPARE_EXCHANGE_DOUBLE:
  case PF_MMX_INSTRUCTIONS_AVAILABLE:
  case PF_XMMI_INSTRUCTIONS_AVAILABLE:
  case PF_RDTSC_INSTRUCTION_AVAILABLE:
  case PF_XMMI64_INSTRUCTIONS_AVAILABLE:
  case PF_SSE3_INSTRUCTIONS_AVAILABLE:
  case PF_SSSE3_INSTRUCTIONS_AVAILABLE:
    return TRUE;
  }
  return FALSE;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, void *reserved) {
  return TRUE;
}
