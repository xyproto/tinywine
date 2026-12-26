#include <windows.h>
#include <stdio.h>
static char *area;
static int hits, wrong;
DWORD want_ip, want_sp;
extern char at_load[], at_store[], at_push[], at_pop[], at_rmw[], at_fld[], at_movs[];
static LONG CALLBACK handler(EXCEPTION_POINTERS *e)
{
	if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
	hits++;
	if (e->ContextRecord->Eip != want_ip || (want_sp && e->ContextRecord->Esp != want_sp)) {
		wrong++;
		printf("  eip %08lx want %08lx, esp %08lx want %08lx\n", e->ContextRecord->Eip, want_ip, e->ContextRecord->Esp, want_sp);
	}
	VirtualAlloc((void *)(e->ExceptionRecord->ExceptionInformation[1] & ~4095), 4096, MEM_COMMIT, PAGE_READWRITE);
	return EXCEPTION_CONTINUE_EXECUTION;
}
#define CHECK(name, cond) printf("%s: %s (faults %d, wrong state %d)\n", name, (cond) && hits == 1 && !wrong ? "ok" : "FAILED", hits, wrong); hits = wrong = 0; want_sp = 0; area += 65536; fflush(stdout)
int main(void)
{
	unsigned v = 7, sp, f = 0;
	double d = 1.0;
	area = VirtualAlloc(NULL, 16 * 65536, MEM_RESERVE, PAGE_READWRITE);
	AddVectoredExceptionHandler(1, handler);
	want_ip = (DWORD)at_load;
	__asm__ volatile("_at_load: movl (%1),%0" : "=r"(v) : "r"(area));
	CHECK("load", v == 0);
	want_ip = (DWORD)at_store;
	__asm__ volatile("_at_store: movl $1234,(%0)" : : "r"(area) : "memory");
	CHECK("store", *(int *)area == 1234);
	want_ip = (DWORD)at_push;
	{ DWORD s0, s1; __asm__ volatile("movl %%esp,%0\n movl %%esp,_want_sp\n _at_push: pushl (%2)\n movl %%esp,%1\n popl %3" : "=&r"(s0), "=&r"(s1), "+r"(area), "=&r"(v) : : "memory");
	sp = s0 - s1; }
	CHECK("push from memory", sp == 4 && v == 0);
	want_ip = (DWORD)at_pop;
	__asm__ volatile("pushl $77\n movl %%esp,_want_sp\n _at_pop: popl (%0)" : : "r"(area) : "memory");
	CHECK("pop to memory", *(int *)area == 77);
	want_ip = (DWORD)at_rmw;
	__asm__ volatile("stc\n _at_rmw: adcl $5,(%1)\n setc %b0" : "+q"(f) : "r"(area) : "memory", "cc");
	CHECK("adc to memory", *(int *)area == 6);
	want_ip = (DWORD)at_fld;
	__asm__ volatile("_at_fld: fldl (%1)" : "=t"(d) : "r"(area));
	CHECK("floating point load", d == 0.0);
	want_ip = (DWORD)at_movs;
	static char src[600]; memset(src, 'x', sizeof src);
	{ char *s = src, *t = area + 4096 - 300; int n = 600; VirtualAlloc(area, 4096, MEM_COMMIT, PAGE_READWRITE);
	__asm__ volatile("cld\n _at_movs: rep movsb" : "+S"(s), "+D"(t), "+c"(n) : : "memory");
	CHECK("string copy over the edge", n == 0 && !memcmp(area + 4096 - 300, src, 600) && t == area + 4096 + 300); }
	hits = 0;
	for (int i = 0; i < 100000; i++) d += i * 0.5;
	printf("sum %s\n", d == 2499975000.0 ? "ok" : "FAILED");
	return 0;
}
