/* license:BSD-3-Clause
 * copyright-holders:Andreas Naive, Olivier Galibert, David Haywood */

/*
 * Crypto.c
 *
 * Sega 315-5881, the decryption and decompression chip of the security board.
 *
 * The same chip is on Naomi M2 cartridges, and in Tecmo World Cup '98 for the
 * ST-V. On Model 3 it comes with a Lattice ispLSI2032 (Sega part 315-6050).
 */

#include <string.h>

#include "Crypto.h"
#include "OSD/Logger.h"

#define BIT(x, n) (((x) >> (n)) & 1)

#define FN1_GAME_BITS   38
#define FN2_GAME_BITS   32
#define BUFFER_SIZE     2
#define FLAG_COMPRESSED 0x20000
#define CRYPTO_STREAM_BLOCK "Sega 315-5881 Stream"

typedef struct crypto_sbox
{
   UINT8 table[64];
   UINT8 inputs[6];             /* positions of the input bits, 0xFF where only the key goes in */
   UINT8 outputs[2];            /* positions of the output bits */
} crypto_sbox_t;

/*
    ------------------------------------------------------------------------
    DECRYPTION EMULATION

By convention, we label the three known cart protection methods this way (using Deunan Knute's wording):
M1: DMA read of protected ROM area
M2: special read of ROM area which supplies decryption key first
M3: normal read followed by write to cart's decryption buffer (up to 64kB), followed by M2 but from buffer area

Notes below refer to M2 & M3.

The encryption is done by a stream cipher operating in counter mode, which use a 16-bits internal block cipher.

Every stream can be composed by several substreams; there are 18 header bits at the start of every substream, with
a 1+9+8 format; the highest bit control the mode of operation: set to 1 means that the substream needs to be decompressed
after being decrypted. The other two blocks (A||B) encode the length of the substream, as (A+1)*(B+1). When a
substream end, the header of the next one, if existing, follows inmediatly.

The next 16-bits are part of the header (they don't belong to the plaintext), but his meaning is unclear. It has been
conjectured that it could stablish when to "reset" the process and start processing a new stream (based on some tests
on WWFROYAL, in which the decryption's output doesn't seem to be valid for more than some dozens of words), but some
more testing would be needed for clarifying that.

After those 18 heading bits, we find the proper plaintext. It must be noted that, due to the initial 2 special bits,
the 16-bits words of the plaintext are shifted 2 bits respect to the word-boundaries of the output stream of the
internal block-cipher. So, at a given step, the internal block cipher will output 16-bits, 14 of which will go to a
given plaintext word, and the remaining 2 to the next plaintext word.

The underlying block cipher consists of two 4-round Feistel Networks (FN): the first one takes the counter (16 bits),
the game-key (>=30 bits; probably 64) and the sequence-key (16 bits) and output a middle result (16 bits) which will act
as another key for the second one. The second FN will take the encrypted word (16 bits), the game-key, the sequence-key
and the result from the first FN and will output the decrypted word (16 bits).

Each round of the Feistel Networks use four substitution sboxes, each having 6 inputs and 2 outputs. The input is the
XOR of at most one bit from the previous round and at most one bit from the different keys.

The underlying block cipher has the same structure than the one used by the CPS-2 (Capcom Play System 2) and,
indeed, some of the used sboxes are exactly the same and appear in the same FN/round in both systems (this is not evident,
as you need to apply a bitswapping and some XORs to the input & output of the sboxes to get the same values due).

Note that this implementation considers that the counter initialization for ram decryption is 0 simply because the ram is
mapped to multiples of 128K.

Due to the nature of the cipher, there are some degrees of freedom when choosing the s-boxes and keys values; by example,
you could apply a fixed bitswapping and XOR to the keys and the decryption would remain the same as long as you change
accordingly the s-boxes' definitions. So the order of the bits in the keys is arbitrary, and the s-boxes values have been
chosen so as to make the key for CAPSNK equal to 0.

It can be observed that a couple of sboxes have incomplete tables (a 255 value indicate an unknown value). The recovered keys
as of january/2015 show small randomness and big correlations, making possible that some unseen bits could make the
decryption need those incomplete parts.

SEGA apparently used his security part label (317-xxxx-yyy) as part of the key; the mapping of the current keys to the chip label
is given by the following function:

void key2label(uint32_t key)
{
    int bcd0 = ((BIT(key,17)<<3)|(BIT(key,7)<<2)|(BIT(key,14)<<1)|BIT(key,19))^9;
    int bcd1 = ((BIT(key,20)<<3)|(BIT(key,1)<<2)|(BIT(key,4)<<1)|BIT(key,13))^5;
    int bcd2 = (BIT(key,9)<<1)|BIT(key,22);
    int bcd3 = ((BIT(key,9)<<2)|BIT(key,9))^5;

    char chiplabel[13];
    sprintf(chiplabel, "317-%d%d%d%d-%s", bcd3, bcd2, bcd1, bcd0, (BIT(key,5)?"JPN":"COM"));

    printf("%s", chiplabel);
}

Given the use of the BCD-encoded security module labels, it's expected that at least other 6 additional bits be present in the
real keys but undetected in the current implementation (due to them being set to fixed values on all the known 315-5881 chip labels).
That would rise the bit count at least to 35.

Other key bits not directly related to the 315-5881 label still show low entropies, making possible that
they be derived from other non-random sources.

In the second Feistel Network, every key bit seem to be used at most once (the various uses of current bit #9 are fictitious, as
that bit really represent various bits in the real key; see comments on the use of the labels above). Given that, it seems probable
that the real key is 64 bits long, exactly as in the related CPS-2 scheme, and the designers tried to cover all 96 input bits with
the bits provening from the game key, the sequence key and the result from the first feistel network (64+16+16=96). In the first
Feistel Network, as only 80 bits are available, some bits would be used twice (as can be partially seen in the current implementation).
The fact that only 30 bits out of the expected 64 have been observed till now would be due to the generation of the key by composing
low-entropy sources.

*/

static const crypto_sbox_t fn1_sboxes[4][4] = {
   {   /* 1st round */
      {
         {
            0,3,2,2,1,3,1,2,3,2,1,2,1,2,3,1,3,2,2,0,2,1,3,0,0,3,2,3,2,1,2,0,
            2,3,1,1,2,2,1,1,1,0,2,3,3,0,2,1,1,1,1,1,3,0,3,2,1,0,1,2,0,3,1,3
         },
         {3,4,5,7,0xFF,0xFF},
         {0,4}
      },
      {
         {
            2,2,2,0,3,3,0,1,2,2,3,2,3,0,2,2,1,1,0,3,3,2,0,2,0,1,0,1,2,3,1,1,
            0,1,3,3,1,3,3,1,2,3,2,0,0,0,2,2,0,3,1,3,0,3,2,2,0,3,0,3,1,1,0,2
         },
         {0,1,2,5,6,7},
         {1,6}
      },
      {
         {
            0,1,3,0,3,1,1,1,1,2,3,1,3,0,2,3,3,2,0,2,1,1,2,1,1,3,1,0,0,2,0,1,
            1,3,1,0,0,3,2,3,2,0,3,3,0,0,0,0,1,2,3,3,2,0,3,2,1,0,0,0,2,2,3,3
         },
         {0,2,5,6,7,0xFF},
         {2,3}
      },
      {
         {
            3,2,1,2,1,2,3,2,0,3,2,2,3,1,3,3,0,2,3,0,3,3,2,1,1,1,2,0,2,2,0,1,
            1,3,3,0,0,3,0,3,0,2,1,3,2,1,0,0,0,1,1,2,0,1,0,0,0,1,3,3,2,0,3,3
         },
         {1,2,3,4,6,7},
         {5,7}
      }
   },
   {   /* 2nd round */
      {
         {
            3,3,1,2,0,0,2,2,2,1,2,1,3,1,1,3,3,0,0,3,0,3,3,2,1,1,3,2,3,2,1,3,
            2,3,0,1,3,2,0,1,2,1,3,1,2,2,3,3,3,1,2,2,0,3,1,2,2,1,3,0,3,0,1,3
         },
         {0,1,3,4,5,7},
         {0,4}
      },
      {
         {
            2,0,1,0,0,3,2,0,3,3,1,2,1,3,0,2,0,2,0,0,0,2,3,1,3,1,1,2,3,0,3,0,
            3,0,2,0,0,2,2,1,0,2,3,3,1,3,1,0,1,3,3,0,0,1,3,1,0,2,0,3,2,1,0,1
         },
         {0,1,3,4,6,0xFF},
         {1,5}
      },
      {
         {
            2,2,2,3,1,1,0,1,3,3,1,1,2,2,2,0,0,3,2,3,3,0,2,1,2,2,3,0,1,3,0,0,
            3,2,0,3,2,0,1,0,0,1,2,2,3,3,0,2,2,1,3,1,1,1,1,2,0,3,1,0,0,2,3,2
         },
         {1,2,5,6,7,6},
         {2,7}
      },
      {
         {
            0,1,3,3,3,1,3,3,1,0,2,0,2,0,0,3,1,2,1,3,1,2,3,2,2,0,1,3,0,3,3,3,
            0,0,0,2,1,1,2,3,2,2,3,1,1,2,0,2,0,2,1,3,1,1,3,3,1,1,3,0,2,3,0,0
         },
         {2,3,4,5,6,7},
         {3,6}
      }
   },
   {   /* 3rd round */
      {
         {
            0,0,1,0,1,0,0,3,2,0,0,3,0,1,0,2,0,3,0,0,2,0,3,2,2,1,3,2,2,1,1,2,
            0,0,0,3,0,1,1,0,0,2,1,0,3,1,2,2,2,0,3,1,3,0,1,2,2,1,1,1,0,2,3,1
         },
         {1,2,3,4,5,7},
         {0,5}
      },
      {
         {
            1,2,1,0,3,1,1,2,0,0,2,3,2,3,1,3,2,0,3,2,2,3,1,1,1,1,0,3,2,0,0,1,
            1,0,0,1,3,1,2,3,0,0,2,3,3,0,1,0,0,2,3,0,1,2,0,1,3,3,3,1,2,0,2,1
         },
         {0,2,4,5,6,7},
         {1,6}
      },
      {
         {
            0,3,0,2,1,2,0,0,1,1,0,0,3,1,1,0,0,3,0,0,2,3,3,2,3,1,2,0,0,2,3,0,
            /* unused? */
            255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255
         },
         {0,2,4,6,7,0xFF},
         {2,3}
      },
      {
         {
            0,0,1,0,0,1,0,2,3,3,0,3,3,2,3,0,2,2,2,0,3,2,0,3,1,0,0,3,3,0,0,0,
            2,2,1,0,2,0,3,2,0,0,3,1,3,3,0,0,2,1,1,2,1,0,1,1,0,3,1,2,0,2,0,3
         },
         {0,1,2,3,6,0xFF},
         {4,7}
      }
   },
   {   /* 4th round */
      {
         {
            0,3,3,3,3,3,2,0,0,1,2,0,2,2,2,2,1,1,0,2,2,1,3,2,3,2,0,1,2,3,2,1,
            3,2,2,3,1,0,1,0,0,2,0,1,2,1,2,3,1,2,1,1,2,2,1,0,1,3,2,3,2,0,3,1
         },
         {0,1,3,4,5,6},
         {0,5}
      },
      {
         {
            0,3,0,0,2,0,3,1,1,1,2,2,2,1,3,1,2,2,1,3,2,2,3,3,0,3,1,0,3,2,0,1,
            3,0,2,0,1,0,2,1,3,3,1,2,2,0,2,3,3,2,3,0,1,1,3,3,0,2,1,3,0,2,2,3
         },
         {0,1,2,3,5,7},
         {1,7}
      },
      {
         {
            0,1,2,3,3,3,3,1,2,0,2,3,2,1,0,1,2,2,1,2,0,3,2,0,1,1,0,1,3,1,3,1,
            3,1,0,0,1,0,0,0,0,1,2,2,1,1,3,3,1,2,3,3,3,2,3,0,2,2,1,3,3,0,2,0
         },
         {2,3,4,5,6,7},
         {2,3}
      },
      {
         {
            0,2,1,1,3,2,0,3,1,0,1,0,3,2,1,1,2,2,0,3,1,0,1,2,2,2,3,3,0,0,0,0,
            1,2,1,0,2,1,2,2,2,3,2,3,0,1,3,0,0,1,3,0,0,1,1,0,1,0,0,0,0,2,0,1
         },
         {0,1,2,4,6,7},
         {4,6}
      }
   }
};

static const crypto_sbox_t fn2_sboxes[4][4] = {
   {   /* 1st round */
      {
         {
            3,3,0,1,0,1,0,0,0,3,0,0,1,3,1,2,0,3,3,3,2,1,0,1,1,1,2,2,2,3,2,2,
            2,1,3,3,1,3,1,1,0,0,1,2,0,2,2,1,1,2,3,1,2,1,3,1,2,2,0,1,3,0,2,2
         },
         {1,3,4,5,6,7},
         {0,7}
      },
      {
         {
            0,1,3,0,1,1,2,3,2,0,0,3,2,1,3,1,3,3,0,0,1,0,0,3,0,3,3,2,3,2,0,1,
            3,2,3,2,2,1,3,1,1,1,0,3,3,2,2,1,1,2,0,2,0,1,1,0,1,0,1,1,2,0,3,0
         },
         {0,3,5,6,5,0},
         {1,2}
      },
      {
         {
            0,2,2,1,0,1,2,1,2,0,1,2,3,3,0,1,3,1,1,2,1,2,1,3,3,2,3,3,2,1,0,1,
            0,1,0,2,0,1,1,3,2,0,3,2,1,1,1,3,2,3,0,2,3,0,2,2,1,3,0,1,1,2,2,2
         },
         {0,2,3,4,7,0xFF},
         {3,4}
      },
      {
         {
            2,3,1,3,2,0,1,2,0,0,3,3,3,3,3,1,2,0,2,1,2,3,0,2,0,1,0,3,0,2,1,0,
            2,3,0,1,3,0,3,2,3,1,2,0,3,1,1,2,0,3,0,0,2,0,2,1,2,2,3,2,1,2,3,1
         },
         {1,2,5,6,0xFF,0xFF},
         {5,6}
      }
   },
   {   /* 2nd round */
      {
         {
            2,3,1,3,1,0,3,3,3,2,3,3,2,0,0,3,2,3,0,3,1,1,2,3,1,1,2,2,0,1,0,0,
            2,1,0,1,2,0,1,2,0,3,1,1,2,3,1,2,0,2,0,1,3,0,1,0,2,2,3,0,3,2,3,0
         },
         {0,1,4,5,6,7},
         {0,7}
      },
      {
         {
            0,2,2,0,2,2,0,3,2,3,2,1,3,2,3,3,1,1,0,0,3,0,2,1,1,3,3,2,3,2,0,1,
            1,2,3,0,1,0,3,0,3,1,0,2,1,2,0,3,2,3,1,2,2,0,3,2,3,0,0,1,2,3,3,3
         },
         {0,2,3,6,7,0xFF},
         {1,5}
      },
      {
         {
            1,0,3,0,0,1,2,1,0,0,1,0,0,0,2,3,2,2,0,2,0,1,3,0,2,0,1,3,2,3,0,1,
            1,2,2,2,1,3,0,3,0,1,1,0,3,2,3,3,2,0,0,3,1,2,1,3,3,2,1,0,2,1,2,3
         },
         {2,3,4,6,7,2},
         {2,3}
      },
      {
         {
            2,3,1,3,1,1,2,3,3,1,1,0,1,0,2,3,2,1,0,0,2,2,0,1,0,2,2,2,0,2,1,0,
            3,1,2,3,1,3,0,2,1,0,1,0,0,1,2,2,3,2,3,1,3,2,1,1,2,0,2,1,3,3,1,0
         },
         {1,2,3,4,5,6},
         {4,6}
      }
   },
   {   /* 3rd round */
      {
         {
            0,3,0,1,3,0,0,2,1,0,1,3,2,2,2,0,3,3,3,0,2,2,0,3,0,0,2,3,0,3,2,1,
            3,3,0,3,0,2,3,3,1,1,1,0,2,2,1,1,3,0,3,1,2,0,2,0,0,0,3,2,1,1,0,0
         },
         {1,4,5,6,7,5},
         {0,5}
      },
      {
         {
            0,3,0,1,3,0,3,1,3,2,2,2,3,0,3,2,2,1,2,2,0,3,2,2,0,0,2,1,1,3,2,3,
            2,3,3,1,2,0,1,2,2,1,0,0,0,0,2,3,1,2,0,3,1,3,1,2,3,2,1,0,3,0,0,2
         },
         {0,2,3,4,6,7},
         {1,7}
      },
      {
         {
            2,2,0,3,0,3,1,0,1,1,2,3,2,3,1,0,0,0,3,2,2,0,2,3,1,3,2,0,3,3,1,3,
            /* unused? */
            255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255
         },
         {1,2,4,7,2,0xFF},
         {2,4}
      },
      {
         {
            0,2,3,1,3,1,1,0,0,1,3,0,2,1,3,3,2,0,2,1,1,2,3,3,0,0,0,2,0,2,3,0,
            3,3,3,3,2,3,3,2,3,0,1,0,2,3,3,2,0,1,3,1,0,1,2,3,3,0,2,0,3,0,3,3
         },
         {0,1,2,3,5,7},
         {3,6}
      }
   },
   {   /* 4th round */
      {
         {
            0,1,1,0,0,1,0,2,3,3,0,1,2,3,0,2,1,0,3,3,2,0,3,0,0,2,1,0,1,0,1,3,
            0,3,3,1,2,0,3,0,1,3,2,0,3,3,1,3,0,2,3,3,2,1,1,2,2,1,2,1,2,0,1,1
         },
         {0,1,2,4,7,0xFF},
         {0,5}
      },
      {
         {
            2,0,0,2,3,0,2,3,3,1,1,1,2,1,1,0,0,2,1,0,0,3,1,0,0,3,3,0,1,0,1,2,
            0,2,0,2,0,1,2,3,2,1,1,0,3,3,3,3,3,3,1,0,3,0,0,2,0,3,2,0,2,2,0,1
         },
         {0,1,3,5,6,0xFF},
         {1,3}
      },
      {
         {
            0,1,1,2,1,3,1,1,0,0,3,1,1,1,2,0,3,2,0,1,1,2,3,3,3,0,3,0,0,2,0,3,
            3,2,0,0,3,2,3,1,2,3,0,3,2,0,1,2,2,2,0,2,0,1,2,2,3,1,2,2,1,1,1,1
         },
         {0,2,3,4,5,7},
         {2,7}
      },
      {
         {
            0,1,2,0,3,3,0,3,2,1,3,3,0,3,1,1,3,2,3,2,3,0,0,0,3,0,2,2,3,2,2,3,
            2,2,3,1,2,3,1,2,0,3,0,2,3,1,0,0,3,2,1,2,1,2,1,3,1,0,2,3,3,1,3,2
         },
         {2,3,4,5,6,7},
         {4,6}
      }
   }
};

static const UINT8 fn1_game_key_scheduling[FN1_GAME_BITS][2] = {
   {1,29},  {1,71},  {2,4},   {2,54},  {3,8},   {4,56},  {4,73},  {5,11},
   {6,51},  {7,92},  {8,89},  {9,9},   {9,39},  {9,58},  {10,90}, {11,6},
   {12,64}, {13,49}, {14,44}, {15,40}, {16,69}, {17,15}, {18,23}, {18,43},
   {19,82}, {20,81}, {21,32}, {22,5},  {23,66}, {24,13}, {24,45}, {25,12},
   {25,35}, {26,61}, {27,10}, {27,59}, {28,25}, {29,86}
};

static const UINT8 fn2_game_key_scheduling[FN2_GAME_BITS][2] = {
   {0,0},   {1,3},   {2,11},  {3,20},  {4,22},  {5,23},  {6,29},  {7,38},
   {8,39},  {9,55},  {9,86},  {9,87},  {10,50}, {11,57}, {12,59}, {13,61},
   {14,63}, {15,67}, {16,72}, {17,83}, {18,88}, {19,94}, {20,35}, {21,17},
   {22,6},  {23,85}, {24,16}, {25,25}, {26,92}, {27,47}, {28,28}, {29,90}
};

static const UINT8 fn1_sequence_key_scheduling[20][2] = {
   {0,52},  {1,34},  {2,17},  {3,36}, {4,84},  {4,88},  {5,57},  {6,48},
   {6,68},  {7,76},  {8,83},  {9,30}, {10,22}, {10,41}, {11,38}, {12,55},
   {13,74}, {14,19}, {14,80}, {15,26}
};

static const UINT8 fn2_sequence_key_scheduling[16] = {77,34,8,42,36,27,69,66,13,9,79,31,49,7,24,64};

static const UINT8 fn2_middle_result_scheduling[16] = {1,10,44,68,74,78,81,95,2,4,30,40,41,51,53,58};

static const UINT8 trees[9][2][32] = {
   {
      {0x01,0x10,0x0f,0x05,0xc4,0x13,0x87,0x0a,0xcc,0x81,0xce,0x0c,0x86,0x0e,0x84,0xc2,
         0x11,0xc1,0xc3,0xcf,0x15,0xc8,0xcd,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff},
      {0xc7,0x02,0x03,0x04,0x80,0x06,0x07,0x08,0x09,0xc9,0x0b,0x0d,0x82,0x83,0x85,0xc0,
         0x12,0xc6,0xc5,0x14,0x16,0xca,0xcb,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff}
   },
   {
      {0x02,0x80,0x05,0x04,0x81,0x10,0x15,0x82,0x09,0x83,0x0b,0x0c,0x0d,0xdc,0x0f,0xde,
         0x1c,0xcf,0xc5,0xdd,0x86,0x16,0x87,0x18,0x19,0x1a,0xda,0xca,0xc9,0x1e,0xce,0xff},
      {0x01,0x17,0x03,0x0a,0x08,0x06,0x07,0xc2,0xd9,0xc4,0xd8,0xc8,0x0e,0x84,0xcb,0x85,
         0x11,0x12,0x13,0x14,0xcd,0x1b,0xdb,0xc7,0xc0,0xc1,0x1d,0xdf,0xc3,0xc6,0xcc,0xff}
   },
   {
      {0xc6,0x80,0x03,0x0b,0x05,0x07,0x82,0x08,0x15,0xdc,0xdd,0x0c,0xd9,0xc2,0x14,0x10,
         0x85,0x86,0x18,0x16,0xc5,0xc4,0xc8,0xc9,0xc0,0xcc,0xff,0xff,0xff,0xff,0xff,0xff},
      {0x01,0x02,0x12,0x04,0x81,0x06,0x83,0xc3,0x09,0x0a,0x84,0x11,0x0d,0x0e,0x0f,0x19,
         0xca,0xc1,0x13,0xd8,0xda,0xdb,0x17,0xde,0xcd,0xcb,0xff,0xff,0xff,0xff,0xff,0xff}
   },
   {
      {0x01,0x80,0x0d,0x04,0x05,0x15,0x83,0x08,0xd9,0x10,0x0b,0x0c,0x84,0x0e,0xc0,0x14,
         0x12,0xcb,0x13,0xca,0xc8,0xc2,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff},
      {0xc5,0x02,0x03,0x07,0x81,0x06,0x82,0xcc,0x09,0x0a,0xc9,0x11,0xc4,0x0f,0x85,0xd8,
         0xda,0xdb,0xc3,0xdc,0xdd,0xc1,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff}
   },
   {
      {0x01,0x80,0x06,0x0c,0x05,0x81,0xd8,0x84,0x09,0xdc,0x0b,0x0f,0x0d,0x0e,0x10,0xdb,
         0x11,0xca,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff},
      {0xc4,0x02,0x03,0x04,0xcb,0x0a,0x07,0x08,0xd9,0x82,0xc8,0x83,0xc0,0xc1,0xda,0xc2,
         0xc9,0xc3,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff}
   },
   {
      {0x01,0x02,0x06,0x0a,0x83,0x0b,0x07,0x08,0x09,0x82,0xd8,0x0c,0xd9,0xda,0xff,0xff,
         0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff},
      {0xc3,0x80,0x03,0x04,0x05,0x81,0xca,0xc8,0xdb,0xc9,0xc0,0xc1,0x0d,0xc2,0xff,0xff,
         0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff}
   },
   {
      {0x01,0x02,0x03,0x04,0x81,0x07,0x08,0xd8,0xda,0xd9,0xff,0xff,0xff,0xff,0xff,0xff,
         0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff},
      {0xc2,0x80,0x05,0xc9,0xc8,0x06,0x82,0xc0,0x09,0xc1,0xff,0xff,0xff,0xff,0xff,0xff,
         0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff}
   },
   {
      {0x01,0x80,0x04,0xc8,0xc0,0xd9,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,
         0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff},
      {0xc1,0x02,0x03,0x81,0x05,0xd8,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,
         0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff}
   },
   {
      {0x01,0xd8,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,
         0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff},
      {0xc0,0x80,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,
         0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff}
   }
};

/* --- the cipher --- */

/* @keys: four words of 24 bits, six for each s-box */
static void crypto_add_key(UINT32 *keys, unsigned position)
{
   keys[position / 24] ^= (UINT32)1 << (position % 24);
}

static void crypto_make_round(crypto_round_t *round, const crypto_sbox_t *boxes)
{
   unsigned m, i, k;

   for (m = 0; m < 4; m++)
   {
      const crypto_sbox_t *box = &boxes[m];

      for (i = 0; i < 256; i++)
      {
         unsigned bits = 0;

         for (k = 0; k < 6; k++)
         {
            if (box->inputs[k] != 0xFF)
               bits |= BIT(i, box->inputs[k]) << k;
         }
         round->inputs[m][i] = (UINT8)bits;
      }
      for (i = 0; i < 64; i++)
         round->outputs[m][i] = (UINT8)((BIT(box->table[i], 0) << box->outputs[0]) | (BIT(box->table[i], 1) << box->outputs[1]));
   }
}

#define CRYPTO_ROUND(r, in, key) \
   ((r)->outputs[0][(r)->inputs[0][in] ^ ((key) & 0x3F)] \
    | (r)->outputs[1][(r)->inputs[1][in] ^ (((key) >> 6) & 0x3F)] \
    | (r)->outputs[2][(r)->inputs[2][in] ^ (((key) >> 12) & 0x3F)] \
    | (r)->outputs[3][(r)->inputs[3][in] ^ (((key) >> 18) & 0x3F)])

/* Four rounds of a Feistel network */
#define CRYPTO_NETWORK(rounds, in, k0, k1, k2, k3) \
   b  = (in) >> 8; \
   a  = ((in) & 0xFF) ^ CRYPTO_ROUND(&(rounds)[0], b, k0); \
   b ^= CRYPTO_ROUND(&(rounds)[1], a, k1); \
   a ^= CRYPTO_ROUND(&(rounds)[2], b, k2); \
   b ^= CRYPTO_ROUND(&(rounds)[3], a, k3)

static UINT16 crypto_block(const crypto_t *crypto, unsigned counter, unsigned data)
{
   const UINT32 *k = crypto->round_keys[0];
   const UINT32 *low, *high;
   unsigned a, b, in;

   in = BIT(counter, 2)         | (BIT(counter, 10) << 1)  | (BIT(counter, 7) << 2)   | (BIT(counter, 0) << 3)
      | (BIT(counter, 11) << 4) | (BIT(counter, 15) << 5)  | (BIT(counter, 1) << 6)   | (BIT(counter, 8) << 7)
      | (BIT(counter, 4) << 8)  | (BIT(counter, 6) << 9)   | (BIT(counter, 3) << 10)  | (BIT(counter, 9) << 11)
      | (BIT(counter, 13) << 12) | (BIT(counter, 14) << 13) | (BIT(counter, 12) << 14) | (BIT(counter, 5) << 15);
   CRYPTO_NETWORK(crypto->rounds[0], in, k[0], k[1], k[2], k[3]);

   /* the first network's result is part of the second one's key */
   low  = crypto->middle_keys[0][a];
   high = crypto->middle_keys[1][b];
   k    = crypto->round_keys[1];
   in   = BIT(data, 10)       | (BIT(data, 1) << 1)   | (BIT(data, 0) << 2)   | (BIT(data, 11) << 3)
      | (BIT(data, 5) << 4)   | (BIT(data, 9) << 5)   | (BIT(data, 2) << 6)   | (BIT(data, 6) << 7)
      | (BIT(data, 4) << 8)   | (BIT(data, 15) << 9)  | (BIT(data, 7) << 10)  | (BIT(data, 13) << 11)
      | (BIT(data, 12) << 12) | (BIT(data, 8) << 13)  | (BIT(data, 3) << 14)  | (BIT(data, 14) << 15);
   CRYPTO_NETWORK(crypto->rounds[1], in, k[0] ^ low[0] ^ high[0], k[1] ^ low[1] ^ high[1],
         k[2] ^ low[2] ^ high[2], k[3] ^ low[3] ^ high[3]);

   in = (b << 8) | a;
   return (UINT16)(BIT(in, 8) | (BIT(in, 0) << 1)     | (BIT(in, 1) << 2)   | (BIT(in, 9) << 3)
      | (BIT(in, 10) << 4)    | (BIT(in, 11) << 5)    | (BIT(in, 2) << 6)   | (BIT(in, 3) << 7)
      | (BIT(in, 4) << 8)     | (BIT(in, 5) << 9)     | (BIT(in, 12) << 10) | (BIT(in, 13) << 11)
      | (BIT(in, 14) << 12)   | (BIT(in, 6) << 13)    | (BIT(in, 7) << 14)  | (BIT(in, 15) << 15));
}

static void crypto_schedule_subkey(crypto_t *crypto)
{
   unsigned i;

   memcpy(crypto->round_keys, crypto->game_keys, sizeof(crypto->round_keys));
   for (i = 0; i < 20; i++)
   {
      if (BIT(crypto->subkey, fn1_sequence_key_scheduling[i][0]))
         crypto_add_key(crypto->round_keys[0], fn1_sequence_key_scheduling[i][1]);
   }
   for (i = 0; i < 16; i++)
   {
      if (BIT(crypto->subkey, i))
         crypto_add_key(crypto->round_keys[1], fn2_sequence_key_scheduling[i]);
   }
}

static void crypto_schedule_game(crypto_t *crypto)
{
   unsigned i, j;

   memset(crypto->game_keys, 0, sizeof(crypto->game_keys));
   memset(crypto->middle_keys, 0, sizeof(crypto->middle_keys));
   for (i = 0; i < FN1_GAME_BITS; i++)
   {
      if (BIT(crypto->key, fn1_game_key_scheduling[i][0]))
         crypto_add_key(crypto->game_keys[0], fn1_game_key_scheduling[i][1]);
   }
   for (i = 0; i < FN2_GAME_BITS; i++)
   {
      if (BIT(crypto->key, fn2_game_key_scheduling[i][0]))
         crypto_add_key(crypto->game_keys[1], fn2_game_key_scheduling[i][1]);
   }
   for (i = 0; i < 256; i++)
   {
      for (j = 0; j < 8; j++)
      {
         if (!BIT(i, j))
            continue;
         crypto_add_key(crypto->middle_keys[0][i], fn2_middle_result_scheduling[j]);
         crypto_add_key(crypto->middle_keys[1][i], fn2_middle_result_scheduling[8 + j]);
      }
   }
   for (i = 0; i < 4; i++)
   {
      crypto_make_round(&crypto->rounds[0][i], fn1_sboxes[i]);
      crypto_make_round(&crypto->rounds[1][i], fn2_sboxes[i]);
   }
}

/* --- the stream --- */

static UINT16 crypto_next(crypto_t *crypto)
{
   const UINT16 word = crypto_block(crypto, crypto->address & 0xFFFF, crypto->read(crypto->object, crypto->address));
   const UINT16 text = (UINT16)((word & 3) | (crypto->history & 0xFFFC));

   crypto->history = word;
   crypto->address++;
   return text;
}

/* A substream starts with two numbers which together make its length, and a
 * flag that says whether it is compressed. Then the first is the size of a
 * line and the second how many there are. */
static void crypto_start(crypto_t *crypto)
{
   int size;

   crypto->block_pos  = 0;
   crypto->lines_done = false;
   crypto->buffer_pos = BUFFER_SIZE;

   if (crypto->bits_left)
      crypto->header = (UINT32)(crypto->bits & 3) << 16;        /* what the decompressor left over */
   else
   {
      crypto->history = 0;      /* streams do not depend on the one before */
      crypto->header  = (UINT32)crypto_next(crypto) << 16;
   }
   crypto->header     |= crypto_next(crypto);
   crypto->block_lines = (int)(crypto->header & 0xFF) + 1;
   size                = (int)((crypto->header >> 8) & 0x1FF) + 1;
   crypto->block_size  = crypto->block_lines * size;
   if (crypto->header & FLAG_COMPRESSED)
   {
      crypto->line_size = size;
      crypto->line_pos  = size;
      crypto->bits_left = 0;
   }
   crypto->ready = true;
}

static void crypto_fill(crypto_t *crypto)
{
   const UINT16 word = crypto_next(crypto);

   crypto->buffer[0]  = (UINT8)word;
   crypto->buffer[1]  = (UINT8)(word >> 8);
   crypto->block_pos += 2;
   if (!(crypto->header & FLAG_COMPRESSED) && crypto->block_pos == crypto->block_size)
      crypto_start(crypto);
   crypto->buffer_pos = 0;
}

static unsigned crypto_bit(crypto_t *crypto)
{
   if (!crypto->bits_left)
   {
      crypto->bits      = crypto_next(crypto);
      crypto->bits_left = 16;
   }
   crypto->bits_left--;
   return BIT(crypto->bits, crypto->bits_left);
}

static void crypto_fill_line(crypto_t *crypto)
{
   const UINT8 *before = crypto->lines[crypto->line];
   const int size      = crypto->line_size;
   UINT8 *line;
   int i               = 0;

   crypto->line    ^= 1;
   crypto->line_pos = 0;
   line             = crypto->lines[crypto->line];

   while (i < size)
   {
      /* the codes depend on the place: the start of a line, its interior, and
       * the last seven bytes one by one */
      const unsigned slot = !i ? 0 : i < size - 7 ? 1 : (unsigned)(i & 7) + 1;
      unsigned code       = 0;
      int count;

      while (!(code & 0x80))
         code = trees[slot][crypto_bit(crypto)][code];
      if (code == 0xFF)
         continue;
      count = (int)(code & 7) + 1;
      if (code & 0x40)
      {
         /* from the line before, or a byte to the side of that */
         static const signed char offsets[4] = { 0, 1, 0, -1 };
         const int offset = offsets[(code >> 3) & 3];

         for (; count; count--, i++)
            line[i ^ 1] = before[((i + offset + size) % size) ^ 1];
      }
      else
      {
         unsigned byte = 0;
         unsigned bit;

         for (bit = 0; bit < 8; bit++)
            byte = (byte << 1) | crypto_bit(crypto);
         for (; count; count--, i++)
            line[i ^ 1] = (UINT8)byte;
      }
   }
   crypto->buffer_pos = (int)(16 - crypto->bits_left) / 8;      /* bytes used of the last word */
   crypto->block_pos++;
   if (crypto->block_lines == crypto->block_pos)
      crypto->lines_done = true;
}

UINT16 crypto_decrypt(crypto_t *crypto)
{
   const UINT8 *text;

   if (!crypto->key)
      return 0xFFFF;
   if (!crypto->ready)
      crypto_start(crypto);
   if (crypto->header & FLAG_COMPRESSED)
   {
      if (crypto->line_pos >= crypto->line_size)
      {
         if (crypto->lines_done)
            crypto_start(crypto);
         crypto_fill_line(crypto);
      }
      text              = &crypto->lines[crypto->line][crypto->line_pos];
      crypto->line_pos += 2;
   }
   else
   {
      if (crypto->buffer_pos >= BUFFER_SIZE)
         crypto_fill(crypto);
      text                = &crypto->buffer[crypto->buffer_pos];
      crypto->buffer_pos += 2;
   }
   return (UINT16)((text[0] << 8) | text[1]);
}

/* --- registers and state --- */

void crypto_set_address_low(crypto_t *crypto, UINT16 data)
{
   crypto->address = (crypto->address & 0xFFFF0000) | data;
   crypto->ready   = false;
}

void crypto_set_address_high(crypto_t *crypto, UINT16 data)
{
   crypto->address   = (crypto->address & 0xFFFF) | ((UINT32)data << 16);
   crypto->ready     = false;
   crypto->bits_left = 0;
}

void crypto_set_subkey(crypto_t *crypto, UINT16 data)
{
   crypto->subkey = data;
   crypto->ready  = false;
   crypto_schedule_subkey(crypto);
}

void crypto_reset(crypto_t *crypto)
{
   crypto->address     = 0;
   crypto->header      = 0;
   crypto->block_size  = 0;
   crypto->block_pos   = 0;
   crypto->block_lines = 0;
   crypto->buffer_pos  = 0;
   crypto->line_pos    = 0;
   crypto->line_size   = 0;
   crypto->bits_left   = 0;
   crypto->bits        = 0;
   crypto->history     = 0;
   crypto->ready       = false;
   crypto->lines_done  = false;
   crypto->line        = 0;
   memset(crypto->buffer, 0, sizeof(crypto->buffer));
   memset(crypto->lines, 0, sizeof(crypto->lines));
   crypto_set_subkey(crypto, 0);
}

void crypto_init(crypto_t *crypto, UINT32 key, void *object, crypto_read_t read)
{
   crypto->key    = key;
   crypto->object = object;
   crypto->read   = read;
   crypto_schedule_game(crypto);
   crypto_reset(crypto);
}

void crypto_save_state(const crypto_t *crypto, blockfile_t *file)
{
   if (!crypto->key)
      return;
   blockfile_new_block(file, "Sega 315-5881", "Src/Model3/Crypto.cpp");
   blockfile_write(file, crypto->buffer, BUFFER_SIZE);
   blockfile_write(file, crypto->lines[crypto->line], CRYPTO_LINE_SIZE);
   blockfile_write(file, crypto->lines[crypto->line ^ 1], CRYPTO_LINE_SIZE);
   blockfile_write(file, &crypto->address, sizeof(crypto->address));
   blockfile_write(file, &crypto->subkey, sizeof(crypto->subkey));
   blockfile_write(file, &crypto->ready, 1);
   blockfile_write(file, &crypto->history, sizeof(crypto->history));
   blockfile_write(file, &crypto->header, sizeof(crypto->header));
   blockfile_write(file, &crypto->buffer_pos, sizeof(crypto->buffer_pos));
   blockfile_write(file, &crypto->line_pos, sizeof(crypto->line_pos));
   blockfile_write(file, &crypto->line_size, sizeof(crypto->line_size));
   blockfile_new_block(file, CRYPTO_STREAM_BLOCK, "Src/Model3/Crypto.c");
   blockfile_write(file, &crypto->block_pos, sizeof(crypto->block_pos));
   blockfile_write(file, &crypto->bits_left, sizeof(crypto->bits_left));
   blockfile_write(file, &crypto->bits, sizeof(crypto->bits));
   blockfile_write(file, &crypto->lines_done, 1);
}

void crypto_load_state(crypto_t *crypto, blockfile_t *file)
{
   if (!crypto->key)
      return;
   if (!blockfile_find_block(file, "Sega 315-5881"))
   {
      ErrorLog("Unable to load security board encryption device state. Save state file is corrupt.");
      return;
   }
   blockfile_read(file, crypto->buffer, BUFFER_SIZE);
   blockfile_read(file, crypto->lines[crypto->line], CRYPTO_LINE_SIZE);
   blockfile_read(file, crypto->lines[crypto->line ^ 1], CRYPTO_LINE_SIZE);
   blockfile_read(file, &crypto->address, sizeof(crypto->address));
   blockfile_read(file, &crypto->subkey, sizeof(crypto->subkey));
   blockfile_read_bool(file, &crypto->ready);
   blockfile_read(file, &crypto->history, sizeof(crypto->history));
   blockfile_read(file, &crypto->header, sizeof(crypto->header));
   blockfile_read(file, &crypto->buffer_pos, sizeof(crypto->buffer_pos));
   blockfile_read(file, &crypto->line_pos, sizeof(crypto->line_pos));
   blockfile_read(file, &crypto->line_size, sizeof(crypto->line_size));
   if (crypto->line_size < 0 || crypto->line_size > CRYPTO_LINE_SIZE)
      crypto->line_size = 0;
   if (crypto->line_pos < 0 || crypto->line_pos > crypto->line_size)
      crypto->line_pos = crypto->line_size;
   if (crypto->buffer_pos < 0)
      crypto->buffer_pos = 0;

   /* Where it is in the substream, whose size the header has */
   crypto->block_lines = (int)(crypto->header & 0xFF) + 1;
   crypto->block_size  = crypto->block_lines * ((int)((crypto->header >> 8) & 0x1FF) + 1);
   crypto->block_pos   = 0;
   crypto->bits_left   = 0;
   crypto->lines_done  = false;
   if (blockfile_find_block(file, CRYPTO_STREAM_BLOCK))
   {
      blockfile_read(file, &crypto->block_pos, sizeof(crypto->block_pos));
      blockfile_read(file, &crypto->bits_left, sizeof(crypto->bits_left));
      blockfile_read(file, &crypto->bits, sizeof(crypto->bits));
      blockfile_read_bool(file, &crypto->lines_done);
      crypto->bits_left &= 15;
      if (crypto->block_pos < 0 || crypto->block_pos > crypto->block_size)
         crypto->block_pos = 0;
   }
   crypto_schedule_subkey(crypto);
}
