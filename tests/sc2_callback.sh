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
    for (int valid = 0; valid < 2; ++valid) {
        cpu.ecx = 0x1000;
        cpu.esi = 0x12345678;
        cpu.ebp = 0x7000;
        cpu.esp = 0x6000;
        uint32_t receiver = valid ? 0x2000 : 8;
        mem_w32(&cpu, cpu.ecx, receiver);
        mem_w32(&cpu, receiver, 0x3000);
        mem_w32(&cpu, 0x3004, valid ? 0x810000 : 1);
        fn_00ee19e0(&cpu, mem);
        assert(cpu.eax == (unsigned)valid && rejected == 1);
        assert(cpu.esi == 0x12345678 && cpu.ebp == 0x7000 && cpu.esp == 0x6018);
    }
    cpu.ecx = 8; cpu.eax = 1;
    cpu.esp = 0x5000; cpu.ebp = cpu.esp + 84;
    mem_w32(&cpu, cpu.esp, 0xee1a61);
    assert(!sc2_reject_invalid_callback(&cpu, 1));
    mem_w32(&cpu, cpu.esp, 0xee1a0c);
    assert(!sc2_reject_invalid_callback(&cpu, 2));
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
