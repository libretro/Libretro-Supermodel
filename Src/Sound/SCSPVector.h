/*
 * SCSPVector.h
 *
 * The kernels with vectors of a kind, for SCSPKernels.c. It has defined:
 *
 * KERNEL(name)         the name of a function, TARGET what it needs before that
 * V, WIDTH             the vector and how many 32 bit integers it has
 * LOAD, STORE          at any address
 * LOAD16, LOAD16U      16 bit integers, made 32 bits; STORE16 the lower halves
 * SET, SET16           the same in each; the latter is for MUL16
 * MUL16                the product of 16 bit integers in the lower halves, whatever else is there
 * SHL, SHR, SAR        by a constant; SAR_BY by any number; SHL_EACH by one for each
 * LOG2                 of positive numbers below 2^24
 * DONE                 at the end
 */

/* (y * x) >> 12, where the product has 37 bits: with the lower 12 bits of x and the others */
#define PRODUCT(x, y)   ADD(MUL16(SAR(x, 12), y), SAR(MUL16(AND(x, low), y), 12))
#define HOLD(v, least, most)  MIN_S(MAX_S(v, least), most)

TARGET static void KERNEL(sum)(UINT32 *to, const INT32 *base, const scsp_term_t *terms, int num_terms, int count)
{
   const V low = SET(0xFFF);
   int i, k;

   for (i = 0; i < count; i += WIDTH)
   {
      V sum = base ? LOAD(base + i) : SET(0);
      for (k = 0; k < num_terms; k++)
      {
         const V x = LOAD(terms[k].x + i);
         const V y = SET16(terms[k].y);
         sum       = ADD(sum, PRODUCT(x, y));
      }
      STORE(to + i, sum);
   }
   DONE();
}

TARGET static void KERNEL(hold)(INT32 *to, const UINT32 *sum, int mode, int count)
{
   const V least = SET(-0x800000);
   const V most  = SET(0x7FFFFF);
   int i;

   switch (mode)
   {
      case SCSP_HOLD:
         for (i = 0; i < count; i += WIDTH)
         {
            const V v = SAR(SHL(LOAD(sum + i), 6), 6);
            STORE(to + i, HOLD(v, least, most));
         }
         break;
      case SCSP_HOLD_DOUBLE:
         for (i = 0; i < count; i += WIDTH)
         {
            const V v = SAR(SHL(LOAD(sum + i), 6), 5);
            STORE(to + i, HOLD(v, least, most));
         }
         break;
      case SCSP_WRAP_DOUBLE:
         for (i = 0; i < count; i += WIDTH)
            STORE(to + i, SAR(SHL(LOAD(sum + i), 9), 8));
         break;
      default:
         for (i = 0; i < count; i += WIDTH)
            STORE(to + i, SAR(SHL(LOAD(sum + i), 8), 8));
         break;
   }
   DONE();
}

TARGET static void KERNEL(unpack)(INT32 *to, const UINT16 *from, int count)
{
   const V eleven = SET(11);
   int i;

   for (i = 0; i < count; i += WIDTH)
   {
      const V raw      = LOAD16U(from + i);
      const V exponent = AND(SHR(raw, 11), SET(15));
      const V hidden   = AND(GREATER(SET(12), exponent), SET(0x800));
      const V sign     = SAR(SHL(raw, 16), 31);
      /* 13 bits: the sign, that bit turned around if it is negative, and the mantissa */
      const V number   = XOR(OR(AND(raw, SET(0x7FF)), hidden), AND(sign, SET(0x1800)));
      STORE(to + i, SHL_EACH(SAR(SHL(number, 19), 19), SUB(eleven, MIN_S(exponent, eleven))));
   }
   DONE();
}

TARGET static void KERNEL(pack)(UINT16 *to, const INT32 *from, int count)
{
   const V eleven = SET(11);
   int i;

   for (i = 0; i < count; i += WIDTH)
   {
      const V x        = LOAD(from + i);
      const V exponent = SUB(SET(22), LOG2(OR(XOR(x, SAR(x, 31)), SET(0x400))));
      const V number   = SAR(SHL_EACH(x, MIN_S(exponent, eleven)), 11);
      STORE16(to + i, OR(AND(number, SET(0x87FF)), SHL(exponent, 11)));
   }
   DONE();
}

TARGET static void KERNEL(effect)(INT32 *left, INT32 *right, const INT32 *from, const INT32 *volume, int count)
{
   const V to_left  = SET16(volume[0]);
   const V to_right = SET16(volume[1]);
   int i;

   for (i = 0; i < count; i += WIDTH)
   {
      const V x = SAR(LOAD(from + i), 8);
      STORE(left + i, ADD(LOAD(left + i), SAR(MUL16(x, to_left), 14)));
      STORE(right + i, ADD(LOAD(right + i), SAR(MUL16(x, to_right), 14)));
   }
   DONE();
}

TARGET static void KERNEL(mix)(INT32 *to, const INT16 *from, INT32 volume, int count)
{
   const V by = SET16(volume);
   int i;

   for (i = 0; i + WIDTH <= count; i += WIDTH)
      STORE(to + i, ADD(LOAD(to + i), SAR(MUL16(LOAD16(from + i), by), 14)));
   DONE();
   for (; i < count; i++)
      to[i] += (from[i] * volume) >> 14;
}

TARGET static void KERNEL(send)(INT32 *to, const INT16 *from, int shift, int count)
{
   int i;

   for (i = 0; i + WIDTH <= count; i += WIDTH)
      STORE(to + i, ADD(LOAD(to + i), SAR_BY(SHL(LOAD16(from + i), 4), shift)));
   DONE();
   for (; i < count; i++)
      to[i] += (from[i] * 16) >> shift;
}

TARGET static void KERNEL(finish)(INT16 *out, const INT32 *left, const INT32 *right, const INT32 *added, int count)
{
   const V least     = SET(-32768);
   const V most      = SET(32767);
   const V add_left  = SET(added[0]);
   const V add_right = SET(added[1]);
   int i;

   for (i = 0; i + WIDTH <= count; i += WIDTH)
   {
      const V l = HOLD(ADD(LOAD(left + i), add_left), least, most);
      const V r = HOLD(ADD(LOAD(right + i), add_right), least, most);
      STORE(out + 2 * i, STEREO(l, r));
   }
   DONE();
   finish_c(out + 2 * i, left + i, right + i, added, count - i);
}

static const scsp_kernels_t KERNEL(kernels) =
{
   KERNEL_NAME, KERNEL(sum), KERNEL(hold), KERNEL(unpack), KERNEL(pack), KERNEL(effect), KERNEL(mix),
   KERNEL(send), KERNEL(finish), WAVE
};

#undef WAVE
#undef PRODUCT
#undef HOLD
#undef KERNEL
#undef KERNEL_NAME
#undef TARGET
#undef V
#undef WIDTH
#undef LOAD
#undef STORE
#undef LOAD16
#undef LOAD16U
#undef STORE16
#undef SET
#undef SET16
#undef MUL16
#undef ADD
#undef SUB
#undef AND
#undef OR
#undef XOR
#undef SHL
#undef SHR
#undef SAR
#undef SAR_BY
#undef SHL_EACH
#undef GREATER
#undef MIN_S
#undef MAX_S
#undef LOG2
#undef STEREO
#undef DONE
