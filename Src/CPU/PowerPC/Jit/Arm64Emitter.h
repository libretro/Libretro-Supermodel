#ifndef INCLUDED_ARM64EMITTER_H
#define INCLUDED_ARM64EMITTER_H

#include <stddef.h>
#include <stdint.h>

#include <retro_inline.h>

/* ARM64 special register aliases */
#define A64_WZR 31
#define A64_XZR 31
#define A64_SP 31

/* Condition codes */
#define A64_EQ 0   /* Equal (Z=1) */
#define A64_NE 1   /* Not equal */
#define A64_CS 2   /* Carry set (unsigned >=) */
#define A64_CC 3   /* Carry clear (unsigned <) */
#define A64_MI 4   /* Minus / negative */
#define A64_PL 5   /* Plus / positive or zero */
#define A64_VS 6   /* Overflow set */
#define A64_VC 7   /* Overflow clear */
#define A64_HI 8   /* Unsigned higher */
#define A64_LS 9   /* Unsigned lower or same */
#define A64_GE 10  /* Signed >= */
#define A64_LT 11  /* Signed < */
#define A64_GT 12  /* Signed > */
#define A64_LE 13  /* Signed <= */

/* ---------------------------------------------------------------------------
 * Minimal ARM64 instruction emitter
 * All offsets/immediates are in bytes unless noted otherwise.
 * --------------------------------------------------------------------------- */
#ifdef __SWITCH__
/* Code is written through another mapping than it is run through; all
 * addresses here are of the latter */
static ptrdiff_t a64_write_diff;
#define A64_AT(p) (*(uint32_t *)((char *)(p) + a64_write_diff))
#else
#define A64_AT(p) (*(p))
#endif

typedef struct
{
    uint32_t *buf;
    size_t pos;         /* in words; what does not fit is dropped */
    size_t cap;
} a64_t;

static INLINE uint32_t *a64_ptr(const a64_t *e) { return e->buf + e->pos; }
static INLINE int a64_full(const a64_t *e) { return e->pos >= e->cap; }

static INLINE void a64_emit(a64_t *e, uint32_t w)
{
    if (e->pos < e->cap)
        A64_AT(&e->buf[e->pos++]) = w;
}

/* --- Stack pairs (64-bit) ---
 * STP Xt1, Xt2, [Xn, #off]! (pre-index)  off must be multiple of 8, -512..504 */
static INLINE void a64_STP_pre(a64_t *e, int Xt1, int Xt2, int Xn, int off)
{
    int imm7 = (off / 8) & 0x7F;
    a64_emit(e, 0xA9800000 | (imm7 << 15) | (Xt2 << 10) | (Xn << 5) | Xt1);
}
/* LDP Xt1, Xt2, [Xn], #off (post-index) */
static INLINE void a64_LDP_post(a64_t *e, int Xt1, int Xt2, int Xn, int off)
{
    int imm7 = (off / 8) & 0x7F;
    a64_emit(e, 0xA8C00000 | (imm7 << 15) | (Xt2 << 10) | (Xn << 5) | Xt1);
}
/* STP Wt1, Wt2, [Xn, #off] (signed offset)  off must be multiple of 4, -256..252 */
static INLINE void a64_STP_W(a64_t *e, int Wt1, int Wt2, int Xn, int off)
{
    int imm7 = (off / 4) & 0x7F;
    a64_emit(e, 0x29000000 | (imm7 << 15) | (Wt2 << 10) | (Xn << 5) | Wt1);
}

/* --- Load / Store 32-bit (unsigned scaled offset, off multiple of 4, 0..16380) --- */
static INLINE void a64_LDR_W(a64_t *e, int Wt, int Xn, uint32_t byte_off)
{
    a64_emit(e, 0xB9400000 | ((byte_off / 4) << 10) | (Xn << 5) | Wt);
}
static INLINE void a64_STR_W(a64_t *e, int Wt, int Xn, uint32_t byte_off)
{
    a64_emit(e, 0xB9000000 | ((byte_off / 4) << 10) | (Xn << 5) | Wt);
}
/* Unscaled offset, -256..255 */
static INLINE void a64_LDUR_W(a64_t *e, int Wt, int Xn, int simm9)
{
    a64_emit(e, 0xB8400000 | ((simm9 & 0x1FF) << 12) | (Xn << 5) | Wt);
}
static INLINE void a64_STUR_W(a64_t *e, int Wt, int Xn, int simm9)
{
    a64_emit(e, 0xB8000000 | ((simm9 & 0x1FF) << 12) | (Xn << 5) | Wt);
}
/* Byte load/store (unsigned scaled, off 0..4095) */
static INLINE void a64_LDRB(a64_t *e, int Wt, int Xn, uint32_t byte_off)
{
    a64_emit(e, 0x39400000 | (byte_off << 10) | (Xn << 5) | Wt);
}
static INLINE void a64_STRB(a64_t *e, int Wt, int Xn, uint32_t byte_off)
{
    a64_emit(e, 0x39000000 | (byte_off << 10) | (Xn << 5) | Wt);
}
static INLINE void a64_LDURB(a64_t *e, int Wt, int Xn, int simm9)
{
    a64_emit(e, 0x38400000 | ((simm9 & 0x1FF) << 12) | (Xn << 5) | Wt);
}
static INLINE void a64_STURB(a64_t *e, int Wt, int Xn, int simm9)
{
    a64_emit(e, 0x38000000 | ((simm9 & 0x1FF) << 12) | (Xn << 5) | Wt);
}
/* Halfword load/store (unsigned scaled offset, byte_off must be multiple of 2) */
static INLINE void a64_LDRH(a64_t *e, int Wt, int Xn, uint32_t byte_off)
{
    a64_emit(e, 0x79400000 | ((byte_off / 2) << 10) | (Xn << 5) | Wt);
}
static INLINE void a64_STRH(a64_t *e, int Wt, int Xn, uint32_t byte_off)
{
    a64_emit(e, 0x79000000 | ((byte_off / 2) << 10) | (Xn << 5) | Wt);
}

/* --- Move immediates ---
 * MOVZ Xd, #imm16 [, LSL #hw*16]  (zeros other bits) */
static INLINE void a64_MOVZ_X(a64_t *e, int Xd, uint16_t imm16, int hw)
{
    a64_emit(e, 0xD2800000 | (hw << 21) | ((uint32_t)imm16 << 5) | Xd);
}
/* MOVK Xd, #imm16 [, LSL #hw*16]  (keeps other bits) */
static INLINE void a64_MOVK_X(a64_t *e, int Xd, uint16_t imm16, int hw)
{
    a64_emit(e, 0xF2800000 | (hw << 21) | ((uint32_t)imm16 << 5) | Xd);
}
/* MOVZ Wd, #imm16 */
static INLINE void a64_MOVZ_W(a64_t *e, int Wd, uint16_t imm16)
{
    a64_emit(e, 0x52800000 | ((uint32_t)imm16 << 5) | Wd);
}
/* MOVZ Wd, #imm16, LSL #16  (load upper halfword, zero lower) */
static INLINE void a64_MOVZ_W_hi(a64_t *e, int Wd, uint16_t imm16)
{
    a64_emit(e, 0x52A00000 | ((uint32_t)imm16 << 5) | Wd);
}
/* MOVK Wd, #imm16, LSL #16 */
static INLINE void a64_MOVK_W_hi(a64_t *e, int Wd, uint16_t imm16)
{
    a64_emit(e, 0x72A00000 | ((uint32_t)imm16 << 5) | Wd);
}
/* MOVN Wd, #imm16  (Wd = ~imm16; for negative 32-bit values) */
static INLINE void a64_MOVN_W(a64_t *e, int Wd, uint16_t imm16)
{
    a64_emit(e, 0x12800000 | ((uint32_t)imm16 << 5) | Wd);
}

/* Load a 64-bit address/constant into Xd (2-4 instructions) */
static INLINE void a64_MOV_X64(a64_t *e, int Xd, uint64_t v)
{
    a64_MOVZ_X(e, Xd, (uint16_t)(v), 0);
    if ((v >> 16) & 0xFFFF) a64_MOVK_X(e, Xd, (uint16_t)(v >> 16), 1);
    if ((v >> 32) & 0xFFFF) a64_MOVK_X(e, Xd, (uint16_t)(v >> 32), 2);
    if ((v >> 48) & 0xFFFF) a64_MOVK_X(e, Xd, (uint16_t)(v >> 48), 3);
}

/* Load a 32-bit constant into Wd (1-2 instructions) */
static INLINE void a64_MOV_W32(a64_t *e, int Wd, uint32_t v)
{
    uint16_t lo = (uint16_t)v;
    uint16_t hi = (uint16_t)(v >> 16);
    if (lo == 0) {
        /* Upper-half-only: single MOVZ with LSL#16 (covers 0, positive, and negative) */
        a64_MOVZ_W_hi(e, Wd, hi);
    } else if ((int32_t)v < 0) {
        /* Negative with non-zero lo: MOVN encodes ~v in upper bits */
        if (hi == 0xFFFF) {
            a64_MOVN_W(e, Wd, (uint16_t)(~lo));   /* MOVN Wd, ~lo = (0xFFFF0000 | lo) */
        } else {
            a64_MOVZ_W(e, Wd, lo);
            a64_MOVK_W_hi(e, Wd, hi);
        }
    } else {
        a64_MOVZ_W(e, Wd, lo);
        if (hi) a64_MOVK_W_hi(e, Wd, hi);
    }
}

/* MOV register (32-bit via ORR Wd, WZR, Wm) */
static INLINE void a64_MOV_W(a64_t *e, int Wd, int Wn)
{
    a64_emit(e, 0x2A0003E0 | (Wn << 16) | Wd);
}
/* MOV register (64-bit) */
static INLINE void a64_MOV_X(a64_t *e, int Xd, int Xn)
{
    a64_emit(e, 0xAA0003E0 | (Xn << 16) | Xd);
}

/* --- Integer ALU (register, 32-bit) --- */
static INLINE void a64_ADD_W(a64_t *e, int Wd, int Wn, int Wm)   { a64_emit(e, 0x0B000000 | (Wm << 16) | (Wn << 5) | Wd); }
static INLINE void a64_ADDS_W(a64_t *e, int Wd, int Wn, int Wm)  { a64_emit(e, 0x2B000000 | (Wm << 16) | (Wn << 5) | Wd); }
static INLINE void a64_SUB_W(a64_t *e, int Wd, int Wn, int Wm)   { a64_emit(e, 0x4B000000 | (Wm << 16) | (Wn << 5) | Wd); }
static INLINE void a64_SUBS_W(a64_t *e, int Wd, int Wn, int Wm)  { a64_emit(e, 0x6B000000 | (Wm << 16) | (Wn << 5) | Wd); }
static INLINE void a64_AND_W(a64_t *e, int Wd, int Wn, int Wm)   { a64_emit(e, 0x0A000000 | (Wm << 16) | (Wn << 5) | Wd); }
static INLINE void a64_ANDS_W(a64_t *e, int Wd, int Wn, int Wm)  { a64_emit(e, 0x6A000000 | (Wm << 16) | (Wn << 5) | Wd); }
/* AND/ANDS with bitmask immediate (N=0, 32-bit element): encodes any single contiguous run of 1-bits.
 * immr = (32 - run_start) & 31, imms = run_width - 1.  Cannot encode all-zeros or all-ones. */
static INLINE void a64_AND_W_BITMASK(a64_t *e, int Wd, int Wn, int immr, int imms)
{
    a64_emit(e, 0x12000000 | ((immr & 0x3F) << 16) | ((imms & 0x3F) << 10) | (Wn << 5) | Wd);
}
static INLINE void a64_ANDS_W_BITMASK(a64_t *e, int Wd, int Wn, int immr, int imms)
{
    a64_emit(e, 0x72000000 | ((immr & 0x3F) << 16) | ((imms & 0x3F) << 10) | (Wn << 5) | Wd);
}
static INLINE void a64_TST_W_BITMASK(a64_t *e, int Wn, int immr, int imms) { a64_ANDS_W_BITMASK(e, A64_WZR, Wn, immr, imms); }
static INLINE void a64_ORR_W_BITMASK(a64_t *e, int Wd, int Wn, int immr, int imms)
{
    a64_emit(e, 0x32000000 | ((immr & 0x3F) << 16) | ((imms & 0x3F) << 10) | (Wn << 5) | Wd);
}
static INLINE void a64_EOR_W_BITMASK(a64_t *e, int Wd, int Wn, int immr, int imms)
{
    a64_emit(e, 0x52000000 | ((immr & 0x3F) << 16) | ((imms & 0x3F) << 10) | (Wn << 5) | Wd);
}
static INLINE void a64_ORR_W(a64_t *e, int Wd, int Wn, int Wm)   { a64_emit(e, 0x2A000000 | (Wm << 16) | (Wn << 5) | Wd); }
static INLINE void a64_ORN_W(a64_t *e, int Wd, int Wn, int Wm)   { a64_emit(e, 0x2A200000 | (Wm << 16) | (Wn << 5) | Wd); }
static INLINE void a64_EOR_W(a64_t *e, int Wd, int Wn, int Wm)   { a64_emit(e, 0x4A000000 | (Wm << 16) | (Wn << 5) | Wd); }
static INLINE void a64_BIC_W(a64_t *e, int Wd, int Wn, int Wm)   { a64_emit(e, 0x0A200000 | (Wm << 16) | (Wn << 5) | Wd); }
static INLINE void a64_BICS_W(a64_t *e, int Wd, int Wn, int Wm)  { a64_emit(e, 0x6A200000 | (Wm << 16) | (Wn << 5) | Wd); }
static INLINE void a64_MVN_W(a64_t *e, int Wd, int Wm)            { a64_ORN_W(e, Wd, A64_WZR, Wm); }
static INLINE void a64_NEG_W(a64_t *e, int Wd, int Wm)            { a64_SUB_W(e, Wd, A64_WZR, Wm); }
static INLINE void a64_MUL_W(a64_t *e, int Wd, int Wn, int Wm)   { a64_emit(e, 0x1B007C00 | (Wm << 16) | (Wn << 5) | Wd); }
static INLINE void a64_SDIV_W(a64_t *e, int Wd, int Wn, int Wm)  { a64_emit(e, 0x1AC00C00 | (Wm << 16) | (Wn << 5) | Wd); }
static INLINE void a64_UDIV_W(a64_t *e, int Wd, int Wn, int Wm)  { a64_emit(e, 0x1AC00800 | (Wm << 16) | (Wn << 5) | Wd); }
/* Multiply-high signed (returns upper 32 bits of 64-bit product) */
static INLINE void a64_SMULH_W(a64_t *e, int Wd, int Wn, int Wm) { a64_emit(e, 0x1B400000 | (Wm << 16) | (A64_WZR << 10) | (Wn << 5) | Wd); }
/* Shift by register */
static INLINE void a64_LSL_W(a64_t *e, int Wd, int Wn, int Wm)   { a64_emit(e, 0x1AC02000 | (Wm << 16) | (Wn << 5) | Wd); }
static INLINE void a64_LSR_W(a64_t *e, int Wd, int Wn, int Wm)   { a64_emit(e, 0x1AC02400 | (Wm << 16) | (Wn << 5) | Wd); }
static INLINE void a64_ASR_W(a64_t *e, int Wd, int Wn, int Wm)   { a64_emit(e, 0x1AC02800 | (Wm << 16) | (Wn << 5) | Wd); }
static INLINE void a64_ROR_W(a64_t *e, int Wd, int Wn, int Wm)   { a64_emit(e, 0x1AC02C00 | (Wm << 16) | (Wn << 5) | Wd); }
/* CLZ (count leading zeros) */
static INLINE void a64_CLZ_W(a64_t *e, int Wd, int Wn)            { a64_emit(e, 0x5AC01000 | (Wn << 5) | Wd); }
/* Byte-reverse */
static INLINE void a64_REV_W(a64_t *e, int Wd, int Wn)            { a64_emit(e, 0x5AC00800 | (Wn << 5) | Wd); }  /* reverse 4 bytes */
static INLINE void a64_REV16_W(a64_t *e, int Wd, int Wn)          { a64_emit(e, 0x5AC00400 | (Wn << 5) | Wd); }  /* reverse bytes within each 16-bit half */
/* Negate with flags */
static INLINE void a64_NEGS_W(a64_t *e, int Wd, int Wm)           { a64_SUBS_W(e, Wd, A64_WZR, Wm); }
/* Add/subtract with carry (reads ARM C flag as carry-in) */
static INLINE void a64_ADCS_W(a64_t *e, int Wd, int Wn, int Wm)  { a64_emit(e, 0x3A000000 | (Wm << 16) | (Wn << 5) | Wd); }
static INLINE void a64_SBC_W(a64_t *e, int Wd, int Wn, int Wm)   { a64_emit(e, 0x5A000000 | (Wm << 16) | (Wn << 5) | Wd); }
static INLINE void a64_SBCS_W(a64_t *e, int Wd, int Wn, int Wm)  { a64_emit(e, 0x7A000000 | (Wm << 16) | (Wn << 5) | Wd); }

/* ADD with shifted register: ADD Wd, Wn, Wm, LSL #imm  (Wd = Wn + (Wm << imm)) */
static INLINE void a64_ADD_W_LSL(a64_t *e, int Wd, int Wn, int Wm, int imm)
{
    a64_emit(e, 0x0B000000 | (Wm << 16) | (imm << 10) | (Wn << 5) | Wd);
}
/* ORR with shifted register: ORR Wd, Wn, Wm, LSL #imm */
static INLINE void a64_ORR_W_LSL(a64_t *e, int Wd, int Wn, int Wm, int imm)
{
    a64_emit(e, 0x2A000000 | (Wm << 16) | (imm << 10) | (Wn << 5) | Wd);
}
static INLINE void a64_ORR_W_LSR(a64_t *e, int Wd, int Wn, int Wm, int imm)
{
    a64_emit(e, 0x2A400000 | (Wm << 16) | (imm << 10) | (Wn << 5) | Wd);
}
/* SUB with shifted register: SUB Wd, Wn, Wm, LSL #imm  (Wd = Wn - (Wm << imm)) */
static INLINE void a64_SUB_W_LSL(a64_t *e, int Wd, int Wn, int Wm, int imm)
{
    a64_emit(e, 0x4B000000 | (Wm << 16) | (imm << 10) | (Wn << 5) | Wd);
}
/* AND with ASR-shifted register: AND Wd, Wn, Wm, ASR #imm  (Wd = Wn & (Wm >> imm) signed) */
static INLINE void a64_AND_W_ASR(a64_t *e, int Wd, int Wn, int Wm, int imm)
{
    a64_emit(e, 0x0A800000 | (Wm << 16) | (imm << 10) | (Wn << 5) | Wd);
}

/* --- Integer ALU (immediate, 32-bit) ---
 * imm12 must fit in 12 bits (0..4095); sh=1 shifts imm left by 12 */
static INLINE void a64_ADD_W_IMM(a64_t *e, int Wd, int Wn, uint32_t imm12, int sh)
{
    a64_emit(e, 0x11000000 | (sh << 22) | ((imm12 & 0xFFF) << 10) | (Wn << 5) | Wd);
}
static INLINE void a64_ADDS_W_IMM(a64_t *e, int Wd, int Wn, uint32_t imm12, int sh)
{
    a64_emit(e, 0x31000000 | (sh << 22) | ((imm12 & 0xFFF) << 10) | (Wn << 5) | Wd);
}
static INLINE void a64_SUB_W_IMM(a64_t *e, int Wd, int Wn, uint32_t imm12, int sh)
{
    a64_emit(e, 0x51000000 | (sh << 22) | ((imm12 & 0xFFF) << 10) | (Wn << 5) | Wd);
}
static INLINE void a64_SUBS_W_IMM(a64_t *e, int Wd, int Wn, uint32_t imm12, int sh)
{
    a64_emit(e, 0x71000000 | (sh << 22) | ((imm12 & 0xFFF) << 10) | (Wn << 5) | Wd);
}
static INLINE void a64_CMP_W_IMM(a64_t *e, int Wn, uint32_t imm12, int sh) { a64_SUBS_W_IMM(e, A64_WZR, Wn, imm12, sh); }
static INLINE void a64_CMN_W_IMM(a64_t *e, int Wn, uint32_t imm12, int sh) { a64_ADDS_W_IMM(e, A64_WZR, Wn, imm12, sh); }
static INLINE void a64_CMP_W(a64_t *e, int Wn, int Wm)             { a64_SUBS_W(e, A64_WZR, Wn, Wm); }
static INLINE void a64_CMN_W(a64_t *e, int Wn, int Wm)             { a64_ADDS_W(e, A64_WZR, Wn, Wm); }
static INLINE void a64_TST_W(a64_t *e, int Wn, int Wm)             { a64_ANDS_W(e, A64_WZR, Wn, Wm); }
/* Conditional compare (immediate): if cond, set NZCV from Wn-imm5; else NZCV = nzcv_const */
static INLINE void a64_CCMP_W_IMM(a64_t *e, int Wn, int imm5, int nzcv_const, int cond)
{
    a64_emit(e, 0x7A400800 | ((imm5 & 0x1F) << 16) | ((cond & 0xF) << 12) | (Wn << 5) | (nzcv_const & 0xF));
}
/* ORR with a single-bit logical immediate: Wd = Wn | (1 << bitpos) */
static INLINE void a64_ORR_W_SET_BIT(a64_t *e, int Wd, int Wn, int bitpos)
{
    int immr = (32 - bitpos) & 0x1F;
    a64_emit(e, 0x32000000 | (immr << 16) | (Wn << 5) | Wd);
}
/* EOR Wd, Wn, #(1<<bitpos)  - flip a single bit */
static INLINE void a64_EOR_W_FLIP_BIT(a64_t *e, int Wd, int Wn, int bitpos)
{
    int immr = (32 - bitpos) & 0x1F;
    a64_emit(e, 0x52000000 | (immr << 16) | (Wn << 5) | Wd);
}

/* --- Bitfield (32-bit) ---
 * UBFM Wd, Wn, #immr, #imms  (unsigned bitfield move) */
static INLINE void a64_UBFM_W(a64_t *e, int Wd, int Wn, int immr, int imms)
{
    a64_emit(e, 0x53000000 | ((immr & 0x1F) << 16) | ((imms & 0x1F) << 10) | (Wn << 5) | Wd);
}
/* SBFM Wd, Wn, #immr, #imms  (signed bitfield move) */
static INLINE void a64_SBFM_W(a64_t *e, int Wd, int Wn, int immr, int imms)
{
    a64_emit(e, 0x13000000 | ((immr & 0x1F) << 16) | ((imms & 0x1F) << 10) | (Wn << 5) | Wd);
}
/* LSL/LSR/ASR by immediate */
static INLINE void a64_LSL_W_IMM(a64_t *e, int Wd, int Wn, int imm) { a64_UBFM_W(e, Wd, Wn, (32 - imm) & 31, 31 - imm); }
static INLINE void a64_LSR_W_IMM(a64_t *e, int Wd, int Wn, int imm) { a64_UBFM_W(e, Wd, Wn, imm, 31); }
static INLINE void a64_ASR_W_IMM(a64_t *e, int Wd, int Wn, int imm) { a64_SBFM_W(e, Wd, Wn, imm, 31); }
/* ROR by immediate via EXTR Wd, Wn, Wn, #imm */
static INLINE void a64_ROR_W_IMM(a64_t *e, int Wd, int Wn, int imm)
{
    a64_emit(e, 0x13800000 | (Wn << 16) | ((imm & 0x1F) << 10) | (Wn << 5) | Wd);
}
/* Sign/zero extend */
static INLINE void a64_SXTB_W(a64_t *e, int Wd, int Wn) { a64_SBFM_W(e, Wd, Wn, 0, 7); }
static INLINE void a64_SXTH_W(a64_t *e, int Wd, int Wn) { a64_SBFM_W(e, Wd, Wn, 0, 15); }
static INLINE void a64_UXTB_W(a64_t *e, int Wd, int Wn) { a64_UBFM_W(e, Wd, Wn, 0, 7); }
static INLINE void a64_UXTH_W(a64_t *e, int Wd, int Wn) { a64_UBFM_W(e, Wd, Wn, 0, 15); }
/* BFM Wd, Wn, #immr, #imms  (bitfield move - insert) */
static INLINE void a64_BFM_W(a64_t *e, int Wd, int Wn, int immr, int imms)
{
    a64_emit(e, 0x33000000 | ((immr & 0x1F) << 16) | ((imms & 0x1F) << 10) | (Wn << 5) | Wd);
}
/* BFI Wd, Wn, #lsb, #width - insert Wn[0..width-1] into Wd[lsb..lsb+width-1] */
static INLINE void a64_BFI_W(a64_t *e, int Wd, int Wn, int lsb, int width) { a64_BFM_W(e, Wd, Wn, (32 - lsb) & 31, width - 1); }
/* AND Wd, Wn, #~3 - clear low 2 bits (4-byte align): AND Wd, Wn, #0xFFFFFFFC */
static INLINE void a64_AND_W_ALIGN4(a64_t *e, int Wd, int Wn) { a64_emit(e, 0x121E7400 | (Wn << 5) | Wd); }

/* ADD Xd, Xn, Wm, UXTW  (zero-extend Wm to 64-bit, add to Xn - used for dynamic struct offsets)
 * Encoding: sf=1, op=0, S=0, extended-reg form (bit21=1), option=010 (UXTW), shift=0 */
static INLINE void a64_ADD_X_UXTW(a64_t *e, int Xd, int Xn, int Wm)
{
    a64_emit(e, 0x8B204000 | ((Wm & 0x1F) << 16) | ((Xn & 0x1F) << 5) | (Xd & 0x1F));
}

/* --- 64-bit ops --- */
static INLINE void a64_SUB_X_IMM(a64_t *e, int Xd, int Xn, uint32_t imm12)
{
    a64_emit(e, 0xD1000000 | ((imm12 & 0xFFF) << 10) | (Xn << 5) | Xd);
}
static INLINE void a64_ADD_X_IMM(a64_t *e, int Xd, int Xn, uint32_t imm12)
{
    a64_emit(e, 0x91000000 | ((imm12 & 0xFFF) << 10) | (Xn << 5) | Xd);
}
static INLINE void a64_LDR_X(a64_t *e, int Xt, int Xn, uint32_t byte_off)
{
    a64_emit(e, 0xF9400000 | ((byte_off / 8) << 10) | (Xn << 5) | Xt);
}
static INLINE void a64_STR_X(a64_t *e, int Xt, int Xn, uint32_t byte_off)
{
    a64_emit(e, 0xF9000000 | ((byte_off / 8) << 10) | (Xn << 5) | Xt);
}
/* LSR Xd, Xn, #imm  (logical shift right immediate, 64-bit) */
static INLINE void a64_LSR_X_IMM(a64_t *e, int Xd, int Xn, int imm)
{
    a64_emit(e, 0xD3400000 | ((imm & 0x3F) << 16) | (63 << 10) | (Xn << 5) | Xd);
}
/* SMULL Xd, Wn, Wm  (signed multiply long: Xd = (int64)Wn * (int64)Wm) */
static INLINE void a64_SMULL_X(a64_t *e, int Xd, int Wn, int Wm) { a64_emit(e, 0x9B207C00 | (Wm << 16) | (Wn << 5) | Xd); }
/* UMULL Xd, Wn, Wm  (unsigned multiply long: Xd = (uint64)Wn * (uint64)Wm) */
static INLINE void a64_UMULL_X(a64_t *e, int Xd, int Wn, int Wm) { a64_emit(e, 0x9BA07C00 | (Wm << 16) | (Wn << 5) | Xd); }

/* --- Conditional selects ---
 * CSET Wd, cond  (= CSINC Wd, WZR, WZR, !cond) */
static INLINE void a64_CSET_W(a64_t *e, int Wd, int cond)
{
    int inv = (cond ^ 1) & 0xF;
    a64_emit(e, 0x1A9F07E0 | (inv << 12) | Wd);
}
/* CSEL Wd, Wn, Wm, cond  (Wd = cond ? Wn : Wm) */
static INLINE void a64_CSEL_W(a64_t *e, int Wd, int Wn, int Wm, int cond)
{
    a64_emit(e, 0x1A800000 | (Wm << 16) | (cond << 12) | (Wn << 5) | Wd);
}

/* --- Branches --- */
static INLINE void a64_B(a64_t *e, int off_bytes)
{
    a64_emit(e, 0x14000000 | ((off_bytes / 4) & 0x3FFFFFF));
}
static INLINE void a64_BL(a64_t *e, int64_t off_bytes)
{
    a64_emit(e, 0x94000000 | ((int32_t)(off_bytes / 4) & 0x3FFFFFF));
}
static INLINE void a64_BLR(a64_t *e, int Xn)  { a64_emit(e, 0xD63F0000 | (Xn << 5)); }
static INLINE void a64_BR(a64_t *e, int Xn)   { a64_emit(e, 0xD61F0000 | (Xn << 5)); }
static INLINE void a64_RET(a64_t *e)        { a64_emit(e, 0xD65F03C0); }
static INLINE void a64_NOP(a64_t *e)        { a64_emit(e, 0xD503201F); }

/* B.cond #off (off in bytes, +-1MB range) */
static INLINE void a64_B_COND(a64_t *e, int cond, int off_bytes)
{
    a64_emit(e, 0x54000000 | (((off_bytes / 4) & 0x7FFFF) << 5) | cond);
}
static INLINE void a64_CBZ_W(a64_t *e, int Wn, int off_bytes)
{
    a64_emit(e, 0x34000000 | (((off_bytes / 4) & 0x7FFFF) << 5) | Wn);
}
static INLINE void a64_CBNZ_W(a64_t *e, int Wn, int off_bytes)
{
    a64_emit(e, 0x35000000 | (((off_bytes / 4) & 0x7FFFF) << 5) | Wn);
}
/* TBZ/TBNZ: test bit b (0-31) and branch if zero/non-zero (+-32 KB range) */
static INLINE void a64_TBZ_W(a64_t *e, int Wt, int b, int off_bytes)
{
    a64_emit(e, 0x36000000 | ((b & 0x1F) << 19) | (((off_bytes / 4) & 0x3FFF) << 5) | Wt);
}
static INLINE void a64_TBNZ_W(a64_t *e, int Wt, int b, int off_bytes)
{
    a64_emit(e, 0x37000000 | ((b & 0x1F) << 19) | (((off_bytes / 4) & 0x3FFF) << 5) | Wt);
}

/* Emit a branch with 0 offset (to be patched later), return address of instruction */
static INLINE uint32_t *a64_emit_B_placeholder(a64_t *e)
{
    uint32_t* p = a64_ptr(e);
    a64_B(e, 0);
    return p;
}
static INLINE uint32_t *a64_emit_B_COND_placeholder(a64_t *e, int cond)
{
    uint32_t* p = a64_ptr(e);
    a64_B_COND(e, cond, 0);
    return p;
}
static INLINE uint32_t *a64_emit_CBZ_W_placeholder(a64_t *e, int Wn)
{
    uint32_t* p = a64_ptr(e);
    a64_CBZ_W(e, Wn, 0);
    return p;
}
static INLINE uint32_t *a64_emit_CBNZ_W_placeholder(a64_t *e, int Wn)
{
    uint32_t* p = a64_ptr(e);
    a64_CBNZ_W(e, Wn, 0);
    return p;
}
static INLINE uint32_t *a64_emit_TBZ_W_placeholder(a64_t *e, int Wt, int b)
{
    uint32_t* p = a64_ptr(e);
    a64_TBZ_W(e, Wt, b, 0);
    return p;
}
static INLINE uint32_t *a64_emit_TBNZ_W_placeholder(a64_t *e, int Wt, int b)
{
    uint32_t* p = a64_ptr(e);
    a64_TBNZ_W(e, Wt, b, 0);
    return p;
}

static INLINE void a64_patch_B(a64_t *e, uint32_t* at, uint32_t* target)
{
    int off = (int)((target - at) * 4);
    A64_AT(at) = 0x14000000 | ((off / 4) & 0x3FFFFFF);
}
static INLINE void a64_patch_B_COND(a64_t *e, uint32_t* at, uint32_t* target)
{
    int off = (int)((target - at) * 4);
    A64_AT(at) = (A64_AT(at) & 0xFF00001F) | (((off / 4) & 0x7FFFF) << 5);
}
static INLINE void a64_patch_CBZ(a64_t *e, uint32_t* at, uint32_t* target)
{
    int off = (int)((target - at) * 4);
    A64_AT(at) = (A64_AT(at) & 0xFF00001F) | (((off / 4) & 0x7FFFF) << 5);
}
/* patch_TBZ: update imm14 field in bits [18:5]; preserves b5, opcode, b[4:0], Rt */
static INLINE void a64_patch_TBZ(a64_t *e, uint32_t* at, uint32_t* target)
{
    int off = (int)((target - at) * 4);
    A64_AT(at) = (A64_AT(at) & 0xFFF8001F) | (((off / 4) & 0x3FFF) << 5);
}

/* --- Floating-point load/store (scaled unsigned offset) ---
 * LDR Dd, [Xn, #byte_off]  byte_off multiple of 8, 0..32760 */
static INLINE void a64_LDR_D(a64_t *e, int Dd, int Xn, uint32_t byte_off)
{
    a64_emit(e, 0xFD400000 | ((byte_off / 8) << 10) | (Xn << 5) | Dd);
}
static INLINE void a64_STR_D(a64_t *e, int Dd, int Xn, uint32_t byte_off)
{
    a64_emit(e, 0xFD000000 | ((byte_off / 8) << 10) | (Xn << 5) | Dd);
}
/* LDR Sd, [Xn, #byte_off]  byte_off multiple of 4, 0..16380 */
static INLINE void a64_LDR_S(a64_t *e, int Sd, int Xn, uint32_t byte_off)
{
    a64_emit(e, 0xBD400000 | ((byte_off / 4) << 10) | (Xn << 5) | Sd);
}
static INLINE void a64_STR_S(a64_t *e, int Sd, int Xn, uint32_t byte_off)
{
    a64_emit(e, 0xBD000000 | ((byte_off / 4) << 10) | (Xn << 5) | Sd);
}

/* --- FP <-> integer register moves --- */
static INLINE void a64_FMOV_S_W(a64_t *e, int Sd, int Wn) { a64_emit(e, 0x1E270000 | (Wn << 5) | Sd); }  /* S = W (reinterpret bits) */
static INLINE void a64_FMOV_W_S(a64_t *e, int Wt, int Sn) { a64_emit(e, 0x1E260000 | (Sn << 5) | Wt); }  /* W = S (reinterpret bits) */

/* --- FP conversion --- */
static INLINE void a64_FCVT_D_S(a64_t *e, int Dd, int Sn) { a64_emit(e, 0x1E22C000 | (Sn << 5) | Dd); }  /* D = (double)S */
static INLINE void a64_FCVT_S_D(a64_t *e, int Sd, int Dn) { a64_emit(e, 0x1E624000 | (Dn << 5) | Sd); }  /* S = (float)D */
static INLINE void a64_FCVTZS_W_D(a64_t *e, int Wt, int Dn) { a64_emit(e, 0x1E780000 | (Dn << 5) | Wt); } /* W = (int32)D (truncate) */
static INLINE void a64_FCVTZS_X_D(a64_t *e, int Xt, int Dn) { a64_emit(e, 0x9E780000 | (Dn << 5) | Xt); } /* X = sign_extend((int32)D) */

/* --- FP arithmetic (double precision) --- */
static INLINE void a64_FADD_D(a64_t *e, int Dd, int Dn, int Dm)  { a64_emit(e, 0x1E602800 | (Dm<<16) | (Dn<<5) | Dd); }
static INLINE void a64_FSUB_D(a64_t *e, int Dd, int Dn, int Dm)  { a64_emit(e, 0x1E603800 | (Dm<<16) | (Dn<<5) | Dd); }
static INLINE void a64_FMUL_D(a64_t *e, int Dd, int Dn, int Dm)  { a64_emit(e, 0x1E600800 | (Dm<<16) | (Dn<<5) | Dd); }
static INLINE void a64_FDIV_D(a64_t *e, int Dd, int Dn, int Dm)  { a64_emit(e, 0x1E601800 | (Dm<<16) | (Dn<<5) | Dd); }
static INLINE void a64_FSQRT_D(a64_t *e, int Dd, int Dn)         { a64_emit(e, 0x1E61C000 | (Dn<<5) | Dd); }
static INLINE void a64_FMOV_D(a64_t *e, int Dd, int Dn)          { a64_emit(e, 0x1E604000 | (Dn<<5) | Dd); }
static INLINE void a64_FNEG_D(a64_t *e, int Dd, int Dn)          { a64_emit(e, 0x1E614000 | (Dn<<5) | Dd); }
static INLINE void a64_FABS_D(a64_t *e, int Dd, int Dn)          { a64_emit(e, 0x1E60C000 | (Dn<<5) | Dd); }
static INLINE void a64_FCMP_D(a64_t *e, int Dn, int Dm)          { a64_emit(e, 0x1E602000 | (Dm<<16) | (Dn<<5)); }
static INLINE void a64_FCMP_D_ZERO(a64_t *e, int Dn)             { a64_emit(e, 0x1E602008 | (Dn<<5)); }               /* FCMP Dn, #0.0 */
static INLINE void a64_FCSEL_D(a64_t *e, int Dd, int Dn, int Dm, int cond) { a64_emit(e, 0x1E600C00 | (Dm<<16) | (cond<<12) | (Dn<<5) | Dd); }
/* Fused multiply-accumulate family (double precision): Dd = Da +- Dn*Dm */
static INLINE void a64_FMADD_D(a64_t *e, int Dd, int Dn, int Dm, int Da)  { a64_emit(e, 0x1F400000 | (Dm<<16) | (Da<<10) | (Dn<<5) | Dd); } /* Da + Dn*Dm */
static INLINE void a64_FMSUB_D(a64_t *e, int Dd, int Dn, int Dm, int Da)  { a64_emit(e, 0x1F408000 | (Dm<<16) | (Da<<10) | (Dn<<5) | Dd); } /* Da - Dn*Dm */
static INLINE void a64_FNMADD_D(a64_t *e, int Dd, int Dn, int Dm, int Da) { a64_emit(e, 0x1F600000 | (Dm<<16) | (Da<<10) | (Dn<<5) | Dd); } /* -(Da + Dn*Dm) */
static INLINE void a64_FNMSUB_D(a64_t *e, int Dd, int Dn, int Dm, int Da) { a64_emit(e, 0x1F608000 | (Dm<<16) | (Da<<10) | (Dn<<5) | Dd); } /* -(Da - Dn*Dm) */

/* FMOV between 64-bit integer and double FP registers (bit-cast) */
static INLINE void a64_FMOV_D_X(a64_t *e, int Dd, int Xn) { a64_emit(e, 0x9E670000 | (Xn<<5) | Dd); }  /* Dd = Xn (reinterpret bits) */
static INLINE void a64_FMOV_X_D(a64_t *e, int Xd, int Dn) { a64_emit(e, 0x9E660000 | (Dn<<5) | Xd); }  /* Xd = Dn (reinterpret bits) */

/* ADRP Xd, #page_off_bytes  (page_off_bytes must be page-aligned, +-4 GB)
 * Sets Xd = (PC & ~0xFFF) + page_off_bytes */
static INLINE void a64_ADRP(a64_t *e, int Xd, int64_t page_off_bytes)
{
    int64_t imm21 = page_off_bytes / 4096;
    uint32_t immlo = (uint32_t)(imm21 & 3) << 29;
    uint32_t immhi = (uint32_t)((imm21 >> 2) & 0x7FFFF) << 5;
    a64_emit(e, 0x90000000 | immlo | immhi | (uint32_t)Xd);
}

/* DSB + ISB (data/instruction sync) for I-cache invalidation */
static INLINE void a64_DSB_ISH(a64_t *e) { a64_emit(e, 0xD5033BBF); }
static INLINE void a64_ISB(a64_t *e)     { a64_emit(e, 0xD5033FDF); }

#endif
