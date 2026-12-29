#include "dessen_vm.h"

#include <string.h>

#include "../sdk/dessen_abi.h"

// Guest memory at an address that is a multiple of `n`, said so the compiler
// reads it with one instruction: without it, RISC-V gcc calls memcpy for every
// fetch, load and store, about half the interpreter's instructions. The block
// itself is 4-aligned (dvm_load refuses any other).
#ifdef __GNUC__
#define DVM_ALIGNED(p, n) __builtin_assume_aligned((p), (n))
#else
#define DVM_ALIGNED(p, n) (p)
#endif

int dvm_load(dvm_t *vm, uint8_t *mem, uint32_t len, uint32_t mem_cap) {
  uint32_t h[4]; // magic, mem_size, entry, api_version (| DSN_IMAGE_RVC)
  if (((uintptr_t)mem & 3) || len < DSN_HEADER_SIZE || len > mem_cap) return DVM_LOAD_INVALID;
  memcpy(h, mem, sizeof h);
  if (h[0] != DSN_MAGIC) return DVM_LOAD_INVALID;
  if ((h[3] & ~DSN_IMAGE_RVC) != DSN_API_VERSION) return DVM_LOAD_VERSION;
  if (!DVM_RVC && (h[3] & DSN_IMAGE_RVC)) return DVM_LOAD_RVC;
  if (h[1] < len || h[1] > mem_cap || (h[1] & 15) || h[2] >= len || (h[2] & 3)) return DVM_LOAD_INVALID;
  memset(mem + len, 0, h[1] - len);
  memset(vm, 0, sizeof *vm);
  vm->mem = mem;
  vm->mem_size = h[1];
  vm->pc = h[2];
  vm->x[2] = h[1]; // sp = top of memory
  return DVM_LOAD_OK;
}

// RV32IM, plus the compressed (C) instructions unless DVM_RVC is 0 (see
// dessen_vm.h). An image may mix both freely: an RV32IM image never contains a
// 16-bit instruction, so it runs exactly as before. DVM_RVC=0 leaves the
// decoder out (and pc must then stay 4-aligned, as an RV32IM core requires).
// ponytail: assumes a little-endian host (ESP32, x86, arm64 all are).

#if DVM_RVC
#ifdef __GNUC__
#define DVM_NOINLINE __attribute__((noinline))
#else
#define DVM_NOINLINE
#endif

// RV32C: the 32-bit instruction a 16-bit one stands for, so one execute path
// runs both. 0 (an illegal instruction) for every reserved encoding, the F/D
// forms, the RV64/128-only forms and c.ebreak, which then trap like any
// illegal 32-bit instruction. HINTs expand to their no-op 32-bit forms.
#define BITS(lo, n) ((h >> (lo)) & ((1u << (n)) - 1))
static const uint8_t kPerm[][10] = {{0,0,0,23,22,26,27,28,29,24}, {0,0,0,26,22,0,0,0,23,24}, {0,0,0,26,9,0,0,0,10,11}, {20,21,22,23,24,0,0,0,0,0}, {12,13,14,15,16,0,0,0,0,0}, {25,27,28,26,24,0,0,0,0,0}, {26,27,22,23,24,0,0,0,0,0}, {0,0,0,0,0,26,27,9,10,11}, {25,21,22,23,27,26,30,28,29,24}, {25,8,9,26,27,0,0,0,10,11}};
static const uint32_t kBit12[] = {0x02000000u, 0x02000000u, 0x02000000u, 0xfe000000u, 0xfffe0000u, 0xe0000000u, 0x02000000u, 0x02000000u, 0x801ff000u, 0xf0000080u};
// The 32-bit instruction each form stands for, its register fields holding
// x0, x1, x2 or 3: rd, 4: rd', 5: rs2', 6: rs2 of the 16-bit one; 0: illegal.
static const uint16_t kTpl[36] = {2688, 0, 4753, 0, 0, 0, 45074, 0, 3456, 131, 384, 388, 0, 3, 4101, 4109, 3464, 0, 2449, 0, 0, 0, 51218, 0, 2304, 4648, 4712, 4664, 45638, 45606, 45622, 45630, 3079, 3207, 49542, 52614};
static const uint8_t kOps[8] = {0x13, 0x03, 0x23, 0x6f, 0x37, 0x63, 0x33, 0x67};
static const uint8_t kFmt[18] = {160, 161, 170, 162, 131, 67, 138, 153, 163, 166, 170, 167, 53, 51, 170, 170, 170, 170};
DVM_NOINLINE static uint32_t rvc(uint32_t h) {
  const uint32_t rd = BITS(7, 5), rs2 = BITS(2, 5);
  const uint32_t regs[4] = {rd, 8 + BITS(7, 3), 8 + BITS(2, 3), rs2};
  uint32_t q = (h & 3) << 3 | h >> 13;
  if (q == 013 && rd == 2) q = 24; // c.addi16sp
  if (q == 014) {
    const uint32_t k = BITS(10, 2);
    if (k != 2 && (h & 0x1000)) return 0;
    q = k == 3 ? 28 + BITS(5, 2) : 25 + k;
  }
  if (q == 024) {
    if (!rs2 && !rd) return 0;
    q = 32 + (h >> 12 & 1) + (rs2 ? 2 : 0);
  }
  if ((q == 020 && (h & 0x1000)) || (q == 022 && !rd)) return 0;
  const uint32_t t = kTpl[q];
  const unsigned f = kFmt[q / 2] >> (q & 1) * 4 & 15;
  uint32_t in = kOps[t & 7] | (t >> 3 & 7) << 12 | (t >> 6 & 1) << 30;
  for (unsigned i = 0, at = 7; i < 3; i++, at += i == 1 ? 8 : 5) {
    const uint32_t code = t >> (7 + 3 * i) & 7;
    in |= (code > 2 ? regs[code - 3] : code) << at;
  }
  if (!t) return 0;
  if (f > 9) return in;
  uint32_t imm = h & 0x1000 ? kBit12[f] : 0;
  for (unsigned i = 0; i < 10; i++)
    if (kPerm[f][i] && (h >> (i + 2) & 1)) imm |= 1u << kPerm[f][i];
  if (!imm && (1u << f & (1u << 0 | 1u << 4 | 1u << 5))) return 0; // reserved: a zero immediate
  return in | imm;
}
#endif

void *dvm_ptr(dvm_t *vm, uint32_t addr, uint32_t len) {
  if (len > vm->mem_size || addr > vm->mem_size - len) return 0;
  return vm->mem + addr;
}

int dvm_run(dvm_t *vm, uint32_t budget, dvm_ecall_fn ecall, void *ctx) {
  uint32_t *x = vm->x, pc = vm->pc, n = 0;
  uint8_t *mem = vm->mem;
  const uint32_t msz = vm->mem_size;
  int rc = DVM_BUDGET;

#define FAULT(code, addr) \
  do { vm->fault_addr = (addr); rc = (code); goto out; } while (0)
#define SEXT(v, shift) ((uint32_t)((int32_t)(v) >> (shift)))

  for (; n < budget; n++) {
#if DVM_RVC
    // A 32-bit instruction, or a 16-bit one in its low half. Only in the
    // block's last halfword is there room for nothing but a 16-bit one.
    uint32_t in, len = 4;
    if ((pc & 1) || pc > msz - 4) {
      if ((pc & 1) || pc > msz - 2) FAULT(DVM_FAULT_MEM, pc);
      in = mem[pc] | mem[pc + 1] << 8;
      if ((in & 3) == 3) FAULT(DVM_FAULT_MEM, pc);
    } else {
      memcpy(&in, DVM_ALIGNED(mem + pc, 2), 4);
    }
    if ((in & 3) != 3) {
      in = rvc(in & 0xffff);
      len = 2;
    }
#else
    if ((pc & 3) || pc > msz - 4) FAULT(DVM_FAULT_MEM, pc);
    uint32_t in;
    const uint32_t len = 4;
    memcpy(&in, DVM_ALIGNED(mem + pc, 4), 4);
#endif
    const uint32_t rd = (in >> 7) & 31, f3 = (in >> 12) & 7, rs2 = (in >> 20) & 31, f7 = in >> 25;
    const uint32_t a = x[(in >> 15) & 31], b = x[rs2];
    const uint32_t immI = SEXT(in, 20);
    uint32_t npc = pc + len, v = 0;
    int wr = 1;  // write v to rd

    switch (in & 0x7f) {
      case 0x37: v = in & 0xfffff000; break;        // lui
      case 0x17: v = pc + (in & 0xfffff000); break; // auipc
      case 0x6f:                                    // jal
        v = npc;
        npc = pc + ((SEXT(in, 31) << 20) | (in & 0xff000) | ((in >> 9) & 0x800) | ((in >> 20) & 0x7fe));
        break;
      case 0x67: // jalr
        if (f3) FAULT(DVM_FAULT_INSN, pc);
        v = npc;
        npc = (a + immI) & ~1u;
        break;
      case 0x63: { // branches
        int take;
        switch (f3) {
          case 0: take = a == b; break;
          case 1: take = a != b; break;
          case 4: take = (int32_t)a < (int32_t)b; break;
          case 5: take = (int32_t)a >= (int32_t)b; break;
          case 6: take = a < b; break;
          case 7: take = a >= b; break;
          default: FAULT(DVM_FAULT_INSN, pc);
        }
        if (take) npc = pc + ((SEXT(in, 31) << 12) | ((in << 4) & 0x800) | ((in >> 20) & 0x7e0) | ((in >> 7) & 0x1e));
        wr = 0;
        break;
      }
      case 0x03: { // loads
        const uint32_t addr = a + immI, size = 1u << (f3 & 3);
        if (f3 == 3 || f3 > 5) FAULT(DVM_FAULT_INSN, pc);
        if (addr > msz - size) FAULT(DVM_FAULT_MEM, addr);
        if (size == 1) v = mem[addr];
        else if (size == 4 && !(addr & 3)) memcpy(&v, DVM_ALIGNED(mem + addr, 4), 4);
        else memcpy(&v, mem + addr, size); // halfwords, and misaligned words: rare
        if (f3 == 0) v = (uint32_t)(int8_t)v;
        if (f3 == 1) v = (uint32_t)(int16_t)v;
        break;
      }
      case 0x23: { // stores
        const uint32_t addr = a + ((SEXT(in, 25) << 5) | rd), size = 1u << f3;
        if (f3 > 2) FAULT(DVM_FAULT_INSN, pc);
        if (addr > msz - size) FAULT(DVM_FAULT_MEM, addr);
        if (size == 1) mem[addr] = (uint8_t)b;
        else if (size == 4 && !(addr & 3)) memcpy(DVM_ALIGNED(mem + addr, 4), &b, 4);
        else memcpy(mem + addr, &b, size);
        wr = 0;
        break;
      }
      case 0x13: // op-imm
        switch (f3) {
          case 0: v = a + immI; break;
          case 1:
            if (f7) FAULT(DVM_FAULT_INSN, pc);
            v = a << rs2;
            break;
          case 2: v = (int32_t)a < (int32_t)immI; break;
          case 3: v = a < immI; break;
          case 4: v = a ^ immI; break;
          case 5:
            if (f7 & ~0x20u) FAULT(DVM_FAULT_INSN, pc);
            v = f7 ? SEXT(a, rs2) : a >> rs2;
            break;
          case 6: v = a | immI; break;
          case 7: v = a & immI; break;
        }
        break;
      case 0x33: // op
        if (f7 == 1) { // M extension
          const int32_t sa = (int32_t)a, sb = (int32_t)b;
          const int ovf = a == 0x80000000u && b == 0xffffffffu;
          switch (f3) {
            case 0: v = a * b; break;
            case 1: v = (uint32_t)(((int64_t)sa * (int64_t)sb) >> 32); break;
            case 2: v = (uint32_t)(((int64_t)sa * (int64_t)(uint64_t)b) >> 32); break;
            case 3: v = (uint32_t)(((uint64_t)a * (uint64_t)b) >> 32); break;
            case 4: v = b == 0 ? 0xffffffffu : ovf ? a : (uint32_t)(sa / sb); break;
            case 5: v = b == 0 ? 0xffffffffu : a / b; break;
            case 6: v = b == 0 ? a : ovf ? 0 : (uint32_t)(sa % sb); break;
            case 7: v = b == 0 ? a : a % b; break;
          }
        } else if (f7 == 0 || (f7 == 0x20 && (f3 == 0 || f3 == 5))) {
          const uint32_t sh = b & 31;
          switch (f3) {
            case 0: v = f7 ? a - b : a + b; break;
            case 1: v = a << sh; break;
            case 2: v = (int32_t)a < (int32_t)b; break;
            case 3: v = a < b; break;
            case 4: v = a ^ b; break;
            case 5: v = f7 ? SEXT(a, sh) : a >> sh; break;
            case 6: v = a | b; break;
            case 7: v = a & b; break;
          }
        } else {
          FAULT(DVM_FAULT_INSN, pc);
        }
        break;
      case 0x0f: wr = 0; break; // fence: nop
      case 0x73: {              // ecall only; ebreak and CSRs are illegal
        if (in != 0x73) FAULT(DVM_FAULT_INSN, pc);
        vm->pc = npc;
        const int r = ecall(vm, ctx);
        x[0] = 0;
        if (r) {
          n++;
          pc = npc;
          rc = r;
          goto out;
        }
        wr = 0;
        break;
      }
      default: FAULT(DVM_FAULT_INSN, pc);
    }
    if (wr && rd) x[rd] = v;
    pc = npc;
  }
out:
  vm->pc = pc;
  vm->icount += n;
  return rc;
}
