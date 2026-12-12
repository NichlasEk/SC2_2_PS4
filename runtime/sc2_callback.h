#pragma once
#include "recomp_cpu.h"

/* Hardware reports for the same optional callback during loading. */
static inline int sc2_bad_loading_receiver(uint32_t receiver) {
    return receiver == 8u || receiver == 5u;
}

/* Base15405, fn_00ee19e0. The optional callback returns a boolean in AL.
 * Its caller immediately pops saved ESI after the callee cleans five
 * arguments. Only recover the invalid receiver/target seen on hardware,
 * after dispatch lookup failed, and only with this exact guest frame. */
static inline int sc2_reject_invalid_callback(RecompCpu *cpu, uint32_t target) {
    const uint32_t callback_bytes = 6u * 4u; /* return PC and five arguments */
    const uint32_t frame_bytes = 0x38u + 4u + callback_bytes;
    if (target != 1u || cpu->eax != target || !sc2_bad_loading_receiver(cpu->ecx) ||
        (uint64_t)cpu->esp + frame_bytes != cpu->ebp ||
        (uint64_t)cpu->ebp + 28u > cpu->mem_size ||
        mem_r32(cpu, cpu->esp) != 0x00ee1a0cu)
        return 0;
    cpu->eax = 0;
    cpu->esp += callback_bytes;
    return 1;
}
