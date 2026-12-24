/* license:BSD-3-Clause
 * copyright-holders:Andreas Naive, Olivier Galibert, David Haywood */

/*
 * Crypto.h
 *
 * Sega 315-5881, the decryption and decompression chip of the security board.
 */

#ifndef INCLUDED_CRYPTO_H
#define INCLUDED_CRYPTO_H

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CRYPTO_LINE_SIZE 512

/* A word of the board's RAM, which is what gets decrypted */
typedef UINT16 (*crypto_read_t)(void *object, UINT32 addr);

/* The four s-boxes of a round, arranged for lookups */
typedef struct crypto_round
{
   UINT8 inputs[4][256];        /* the box's six inputs out of the round's eight */
   UINT8 outputs[4][64];        /* its two outputs in the places they go to */
} crypto_round_t;

typedef struct crypto
{
   crypto_read_t read;
   void *object;
   UINT32 key;                  /* 0: there is no chip */
   UINT32 game_keys[2][4];      /* what the key adds to each round of both networks */
   UINT32 round_keys[2][4];     /* and the subkey on top of it */
   UINT32 middle_keys[2][256][4];       /* what the first network's result adds to the second */
   crypto_round_t rounds[2][4];

   UINT32 address;
   UINT32 header;               /* of the substream */
   int block_size;              /* its size in bytes, */
   int block_pos;               /* and how much was read (in lines when compressed) */
   int block_lines;
   int buffer_pos;
   int line_pos;
   int line_size;
   unsigned bits_left;          /* in @bits, taken from the top */
   UINT16 bits;
   UINT16 subkey;
   UINT16 history;              /* the last word decrypted */
   bool ready;                  /* the header was read */
   bool lines_done;
   UINT8 line;                  /* which of lines[] is current. The other one is the line before. */
   UINT8 buffer[3];             /* a word, and a byte that is always 0 */
   UINT8 lines[2][CRYPTO_LINE_SIZE + 8];
} crypto_t;

/* @key: the game's, 0 if it has no security board */
void crypto_init(crypto_t *crypto, UINT32 key, void *object, crypto_read_t read);
void crypto_reset(crypto_t *crypto);

void crypto_set_address_low(crypto_t *crypto, UINT16 data);
void crypto_set_address_high(crypto_t *crypto, UINT16 data);
void crypto_set_subkey(crypto_t *crypto, UINT16 data);

/* The next word of the plain text. 0xFFFF without a chip. */
UINT16 crypto_decrypt(crypto_t *crypto);

void crypto_save_state(const crypto_t *crypto, blockfile_t *file);
void crypto_load_state(crypto_t *crypto, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_CRYPTO_H */
