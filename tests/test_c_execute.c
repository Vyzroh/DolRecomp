#include <stdio.h>
#include <math.h>
#include <string.h>

#include "../src/cpu/cpu.h"

void func_80004020(CPUState* ctx);
void func_80004040(CPUState* ctx);
void func_80004060(CPUState* ctx);
void func_80004068(CPUState* ctx);
void func_80004070(CPUState* ctx);
void func_80004078(CPUState* ctx);

static u32 cache_calls;
static u32 last_cache_op;
static u32 last_cache_ea;
static u32 fallback_calls;
static u32 spr_writes[1024];

static void on_cache(CPUState* cpu, u8 operation, u32 ea, u32 cia) {
    (void)cpu;
    (void)cia;
    cache_calls++;
    last_cache_op = operation;
    last_cache_ea = ea;
}

static u32 on_spr_read(CPUState* cpu, u16 spr, u32 cia) {
    (void)cpu;
    (void)cia;
    return 0x1000u + spr;
}

static void on_spr_write(CPUState* cpu, u16 spr, u32 value, u32 cia) {
    (void)cpu;
    (void)cia;
    spr_writes[spr] = value;
}

static void on_fallback(CPUState* cpu, u32 raw, u32 cia) {
    (void)raw;
    fallback_calls++;
    cpu->pc = cia + 4u;
}

static u64 bits_of(f64 value) {
    u64 bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

int main(void) {
    CPUState cpu;
    if (!cpu_init(&cpu))
        return 1;

    cpu.pc = 0x80004020u;
    cpu.lr = 0x81234564u;
    cpu.gpr[3] = 1000;

    u32 calls = 0;
    while (cpu.pc != cpu.lr && calls < 32) {
        cpu.downcount = 0;
        func_80004020(&cpu);
        calls++;
    }

    int integer_ok = cpu.pc == cpu.lr && cpu.gpr[3] == 0 &&
                     (cpu.cr & 0xF0000000u) == 0x20000000u && calls < 20;
    if (!integer_ok) {
        fprintf(stderr, "pc=%08X r3=%u cr=%08X calls=%u\n",
                cpu.pc, cpu.gpr[3], cpu.cr, calls);
    }
    for (u32 i = 0; i < 1000; ++i)
        mem_write32(&cpu, 0x80001000u + i * 4u, i);
    cpu.pc = 0x80004040u;
    cpu.lr = 0x81234564u;
    cpu.gpr[3] = 1000;
    cpu.gpr[5] = 0x80001000u;
    calls = 0;
    while (cpu.pc != cpu.lr && calls < 32) {
        cpu.downcount = 0;
        func_80004040(&cpu);
        calls++;
    }
    int memory_ok = cpu.pc == cpu.lr && cpu.gpr[3] == 0 &&
                    cpu.gpr[4] == 999 && cpu.gpr[5] == 0x80001FA0u &&
                    calls < 24;
    if (!memory_ok) {
        fprintf(stderr, "memory pc=%08X r3=%u r4=%u r5=%08X calls=%u\n",
                cpu.pc, cpu.gpr[3], cpu.gpr[4], cpu.gpr[5], calls);
    }

    cpu.msr = 0x00002000u;
    cpu.lr = 0x81234564u;
    cpu.fpscr = 0;
    cpu.fpr[1] = NAN;
    cpu.fpr[2] = 1.0;
    cpu.pc = 0x80004060u;
    func_80004060(&cpu);
    int compare_ok = (cpu.fpscr & 0x00080000u) != 0 &&
                     ((cpu.fpscr >> 12) & 0xFu) == 1u &&
                     ((cpu.cr >> 20) & 0xFu) == 1u;

    cpu.fpscr = 0xA0000000u;
    cpu.cr = 0;
    cpu.fpr[1] = 1.25;
    cpu.fpr[2] = 2.5;
    cpu.pc = 0x80004068u;
    func_80004068(&cpu);
    int record_ok = cpu.fpr[3] == 3.75 && cpu.ps1[3] == 3.75 &&
                    ((cpu.cr >> 24) & 0xFu) == 0xAu;

    cpu.fpr[1] = 0x1.0000000000001p+0;
    cpu.fpr[2] = -0x1.0000000000001p+0;
    u64 merge_a = bits_of(cpu.fpr[1]);
    u64 merge_b = bits_of(cpu.fpr[2]);
    cpu.pc = 0x80004070u;
    func_80004070(&cpu);
    int merge_ok = bits_of(cpu.fpr[5]) == merge_a &&
                   bits_of(cpu.ps1[5]) == merge_b;

    if (!compare_ok || !record_ok || !merge_ok) {
        fprintf(stderr, "float compare=%d record=%d merge=%d fpscr=%08X cr=%08X\n",
                compare_ok, record_ok, merge_ok, cpu.fpscr, cpu.cr);
    }

    // Cache and system-register instructions go straight to the host hooks.
    cpu.cache_control = on_cache;
    cpu.spr_read = on_spr_read;
    cpu.spr_write = on_spr_write;
    cpu.instruction_fallback = on_fallback;
    cpu.gpr[3] = 0x80002000u;
    cpu.gpr[6] = 0x83900000u;
    cpu.downcount = 0;
    cpu.pc = 0x80004078u;
    func_80004078(&cpu);
    int host_ok = cpu.pc == 0x80004084u && cache_calls == 1 &&
                  last_cache_op == PPC_CACHE_DCBF &&
                  last_cache_ea == 0x80002000u && cpu.gpr[5] == 0x1016u &&
                  spr_writes[22] == 0x1016u && cpu.downcount == -8;
    func_80004078(&cpu);
    host_ok = host_ok && cpu.pc == 0x80004088u && cache_calls == 2 &&
              last_cache_op == PPC_CACHE_ICBI;
    func_80004078(&cpu);
    host_ok = host_ok && cpu.pc == 0x8000408Cu &&
              spr_writes[1011] == 0x83900000u && cpu.exception == 0 &&
              fallback_calls == 0;
    if (!host_ok) {
        fprintf(stderr,
                "host ops pc=%08X cache=%u/%u ea=%08X r5=%08X dec=%08X "
                "hid4=%08X downcount=%lld exc=%u fallback=%u\n",
                cpu.pc, cache_calls, last_cache_op, last_cache_ea, cpu.gpr[5],
                spr_writes[22], spr_writes[1011], (long long)cpu.downcount,
                (unsigned)cpu.exception, fallback_calls);
    }

    cpu_free(&cpu);
    return !(integer_ok && memory_ok && compare_ok && record_ok && merge_ok &&
             host_ok);
}
