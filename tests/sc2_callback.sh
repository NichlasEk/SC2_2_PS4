#!/bin/sh
# Exercise the locally generated Base15405 caller without distributing game code.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cat > "$tmp/test.c" <<'C'
#include <assert.h>
#include "sc2_callback.h"
static int rejected;
void recomp_call(RecompCpu *cpu, uint32_t target) {
    if (sc2_reject_invalid_callback(cpu, target)) {
        rejected++;
        return;
    }
    assert(target == 0x810000);
    cpu->esp += 24;
    cpu->eax = 1;
}
static void inl_fn_00f00800(RecompCpu *cpu, uint8_t *mem) {
    (void)cpu; (void)mem; abort();
}
C
sed -n '/^void fn_00ee19e0(/,/^}/p' generated/chunk_37.c >> "$tmp/test.c"
cat >> "$tmp/test.c" <<'C'
int main(void) {
    static uint8_t mem[65536];
    RecompCpu cpu = {.mem = mem, .mem_size = sizeof(mem)};
    for (int i = 0; i < 3; ++i) {
        int valid = i == 2;
        cpu.ecx = 0x1000;
        cpu.esi = 0x12345678;
        cpu.ebp = 0x7000;
        cpu.esp = 0x6000;
        uint32_t receiver = valid ? 0x2000 : (i ? 5 : 8);
        mem_w32(&cpu, cpu.ecx, receiver);
        mem_w32(&cpu, receiver, 0x3000);
        mem_w32(&cpu, 0x3004, valid ? 0x810000 : 1);
        fn_00ee19e0(&cpu, mem);
        assert(cpu.eax == (unsigned)valid && rejected == (i ? 2 : 1));
        assert(cpu.esi == 0x12345678 && cpu.ebp == 0x7000 && cpu.esp == 0x6018);
    }
    cpu.ecx = 8; cpu.eax = 1;
    cpu.esp = 0x5000; cpu.ebp = cpu.esp + 84;
    mem_w32(&cpu, cpu.esp, 0xee1a61);
    assert(!sc2_reject_invalid_callback(&cpu, 1));
    mem_w32(&cpu, cpu.esp, 0xee1a0c);
    assert(!sc2_reject_invalid_callback(&cpu, 2));
    cpu.ecx = 6;
    assert(!sc2_reject_invalid_callback(&cpu, 1));
    cpu.ecx = 5;
    assert(!sc2_reject_invalid_callback(&cpu, 0));
    cpu.ecx = 0x2000;
    assert(!sc2_reject_invalid_callback(&cpu, 1));
    cpu.ecx = 8; cpu.ebp++;
    assert(!sc2_reject_invalid_callback(&cpu, 1));
    assert(cpu.esp == 0x5000 && cpu.eax == 1);
    cpu.esp = 0xfffffff0; cpu.ebp = cpu.esp + 84;
    assert(!sc2_reject_invalid_callback(&cpu, 1));
    return 0;
}
C
${CC:-cc} -std=gnu11 -O2 -Iruntime "$tmp/test.c" -lm -o "$tmp/test"
"$tmp/test"
echo 'Guest callback rejection, normal dispatch and stack restoration OK'

# Exercise the PS4 link wrapper and both passes of the generated list walker.
cat > "$tmp/list.c" <<'C'
#include <assert.h>
#include "recomp_cpu.h"
int calls;
static void inl_fn_00f01370(RecompCpu *cpu, uint8_t *mem) {
    cpu->eax = 0;
    cpu->esp += 4;
}
static void fn_00f198b0(RecompCpu *cpu, uint8_t *mem) { abort(); }
void recomp_call(RecompCpu *cpu, uint32_t target) {
    assert(target == (calls ? 0x810100 : 0x810000));
    cpu->esp += calls ? 8 : 4;
    cpu->eax = 1;
    calls++;
}
C
sed -n '/^void fn_00f19900(/,/^}/p' generated/chunk_38.c >> "$tmp/list.c"
cat > "$tmp/wrap.c" <<'C'
#include <assert.h>
#include <stdio.h>
#include "sc2_callback.h"
extern int calls;
extern void fn_00f19900(RecompCpu *, uint8_t *);
static int reports;
static void ps4_fault(const char *msg) { reports++; }
C
sed -n '/^extern void __real_fn_00f19900/,/^}/p' runtime/recomp_runtime.c >> "$tmp/wrap.c"
cat >> "$tmp/wrap.c" <<'C'
int main(void) {
    static uint8_t mem[65536];
    RecompCpu cpu = {.mem = mem, .mem_size = sizeof(mem)};
    for (int i = 0; i < 3; ++i) {
        int valid = i == 2;
        cpu.ecx = valid ? 0x2000 : (i ? 5 : 8);
        cpu.esp = 0x6000; cpu.ebp = 0x7000; cpu.eax = 1;
        cpu.esi = 123; cpu.edi = 456;
        mem_w32(&cpu, 0x2000, 0x3000);
        mem_w32(&cpu, 0x3020, 0x810000);
        mem_w32(&cpu, 0x301c, 0x810100);
        fn_00f19900(&cpu, mem);
        assert(reports == (i ? 2 : 1) && calls == valid * 2);
        assert((cpu.eax & 255) == valid && cpu.esp == 0x6004);
        assert(cpu.ebp == 0x7000 && cpu.esi == 123 && cpu.edi == 456);
    }
}
C
${CC:-cc} -std=gnu11 -O2 -Iruntime "$tmp/list.c" "$tmp/wrap.c" -Wl,--wrap=fn_00f19900 -lm -o "$tmp/list"
"$tmp/list"
echo 'PS4 list rejection, valid callbacks and stack restoration OK'
