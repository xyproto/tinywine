#define USE_FAST
#define cpui386_step tiny386_step
#define cpui386_reset tiny386_reset
#define cpui386_exec tiny386_exec
#include "i386.c"
#undef cpui386_step
#undef cpui386_reset
#undef cpui386_exec

static const u8 *volatile note_ins;
static volatile uword note_sp;
#define FAST_NOTE (note_ins = ins, note_sp = REGi(4))
#define FAST_NOTE_SLOW (note_ins = NULL)
#define FAST_SLOW_BATCH 8
#include "fast/fast.h"

static void sync_ip(CPUI386 *cpu) {
  if (note_ins)
    cpu->ip = (uword)(uintptr_t)note_ins - cpu->seg[SEG_CS].base;
  note_ins = NULL;
}

void cpui386_sync(CPUI386 *cpu) {
  if (note_ins)
    REGi(4) = note_sp;
  sync_ip(cpu);
}

bool cpui386_exec(CPUI386 *cpu, int stepcount) {
  if (ftlb_mem != cpu->phys_mem || ftlb_cr0 != (cpu->cr0 & FTLB_CR0))
    ftlb_flush(cpu);
  ftlb_gen = tlb_gen;
  bool ret = fast_exec(cpu, stepcount);
  cpu->ifetch.paddr = 0;
  if (ret) {
    cpu->ip = cpu->next_ip;
    note_ins = NULL;
  } else {
    sync_ip(cpu);
    cpu->next_ip = cpu->ip;
  }
  return ret;
}
