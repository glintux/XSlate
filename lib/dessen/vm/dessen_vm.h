// dessen VM: a sandboxed RV32IM interpreter, which also runs RV32IMC (the
// compressed instructions) when built with DVM_RVC=1. The guest sees one flat
// block of memory at address 0 and talks to the host only through ECALL.
#pragma once
#include <stdint.h>

// DVM_RVC: 0 (the default) is the smallest VM, RV32IM only: pc must stay
// 4-aligned, and dvm_load refuses an image whose header says it uses
// compressed code (DVM_LOAD_RVC), so it never starts. Built with -DDVM_RVC=1
// (every file that includes this header), it also decodes the 16-bit
// compressed (C) instructions, so it runs both rv32im and rv32imc images, for
// about 700 bytes more.
#ifndef DVM_RVC
#define DVM_RVC 0
#endif
#ifdef __cplusplus
extern "C" {
#endif

typedef struct dvm {
  uint32_t x[32];      // registers; x[0] stays 0
  uint32_t pc;
  uint8_t *mem;        // guest memory, host-owned
  uint32_t mem_size;   // must be >= 4
  uint64_t icount;     // instructions executed so far
  uint32_t fault_addr; // pc or data address of the last fault
} dvm_t;

enum {
  DVM_BUDGET = 0,      // budget used up; call dvm_run again to continue
  DVM_FAULT_MEM = -1,  // fetch/load/store outside guest memory
  DVM_FAULT_INSN = -2, // illegal or unsupported instruction
};

// Called on ECALL with pc already past it, so the VM is resumable. Read args
// from vm->x[10..15] (a0-a5), the call number from vm->x[17] (a7), write the
// result to vm->x[10]. Return 0 to keep running, or a positive host-defined
// code (exit, yield, ...) to make dvm_run return it.
typedef int (*dvm_ecall_fn)(dvm_t *vm, void *ctx);

// Run up to `budget` instructions. Returns DVM_BUDGET, a DVM_FAULT_*, or the
// positive code from the ecall handler.
int dvm_run(dvm_t *vm, uint32_t budget, dvm_ecall_fn ecall, void *ctx);

// Validate an app image already read into mem[0..len) and prepare `vm` to run
// it; the rest of the block up to the size the app asked for is zeroed. `mem`
// must hold mem_cap bytes and be 4-aligned, as new and malloc give it. Returns
// DVM_LOAD_OK, or why it refuses the image (one that is invalid or wants more
// than mem_cap), leaving `vm` and the block past the image as they were.
int dvm_load(dvm_t *vm, uint8_t *mem, uint32_t len, uint32_t mem_cap);

enum {
  DVM_LOAD_OK = 0,
  DVM_LOAD_INVALID = -1, // not a dessen image, its size or entry out of range, or `mem` not 4-aligned
  DVM_LOAD_VERSION = -2, // built against another DSN_API_VERSION
  DVM_LOAD_RVC = -3,     // uses compressed instructions, and this VM has DVM_RVC=0
};

// Host-side pointer to guest [addr, addr+len), or NULL if out of range.
// Every guest pointer passed to a syscall must go through this.
void *dvm_ptr(dvm_t *vm, uint32_t addr, uint32_t len);

#ifdef __cplusplus
}
#endif
