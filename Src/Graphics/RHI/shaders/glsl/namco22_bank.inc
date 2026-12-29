/* What the board of a Namco System 21, 22 or 23 has in its memories, in pages of 16-bit values, 2048 in a row:
 *
 *    0     row 0     the text, or the sprites of a System 21: a pen for each pixel of the screen, or FFFF
 *          row 150   the sprites: a pen for each pixel,
 *          row 300   and the number of the sprite that has it, from 1 on
 *          row 450   the pens: green and blue, red
 *          row 482   tables_t of Namco22RenderCore.h, whose last are the place of the screen in the picture: its
 *                    left column, top row and size, columns seen at each side of it, the last row, bit 0 if that is on
 *                    top, bit 1 for a System 21, 2 to 4 how that mixes, and of a System 23 which bits of a row of its textures there are
 *          row 486   looks of polygons, LOOK values each, or half of it on a System 23
 *          row 645   the stencil of that: a bit for each texel, the first in the high ones
 *          row 709   how each tile of the textures is turned: 4 bits, the first in the high ones of a byte
 *    1               the tiles of the textures, 256 by 4096, or 8192 on a System 23
 *    2-5   texels, two to a value, in tiles of 16 by 16. On a System 23 2 to 9.
 */
#define PAGE_FRAME     0
#define PAGE_TILES     1
#define PAGE_TEXELS    2
#define ROW_SPRITES    150
#define ROW_NUMBERS    300
#define ROW_PENS       450
#define ROW_TABLES     482
#define ROW_LOOKS      486
#define ROW_STENCIL    645
#define ROW_TURNS      709
#define LOOK           16
#define TABLE_UNDER    1536
#define TABLE_GAMMA    3072
#define TABLE_LIGHT    3840
#define TABLE_BACK     3856
#define TABLE_PLACE    3858
/* of a System 21: how far its sprites of layer 0 are */
#define TABLE_FAR      TABLE_LIGHT

#ifdef METAL
/* Eight pages below each other, and the next ones beside them: a sheet can't be higher everywhere */
#define PAGE_TEXEL(at, page) \
   uint(texelFetch(textureBank, (at) + ivec2(((page) >> 3) * 2048, ((page) & 7) * 1024), 0).r * 65535.0 + 0.5)
#else
#define PAGE_TEXEL(at, page) BANK_TEXEL(at, page, 0)
#endif

int Word(int index, int page, int row)
{
   return int(PAGE_TEXEL(ivec2(index & 2047, row + (index >> 11)), page));
}

ivec3 Pen(int number)
{
   int at    = (number & 0x7FFF) << 1;
   int first = Word(at, PAGE_FRAME, ROW_PENS);

   return ivec3(Word(at + 1, PAGE_FRAME, ROW_PENS), first >> 8, first & 255);
}

/* What is seen through the text of a pen, or that itself */
ivec3 Text(ivec3 rgb, int table, int pen)
{
   int at      = table + (pen & 255) * 6;
   ivec3 more  = ivec3(Word(at, PAGE_FRAME, ROW_TABLES), Word(at + 1, PAGE_FRAME, ROW_TABLES), Word(at + 2, PAGE_FRAME, ROW_TABLES));
   ivec3 parts = ivec3(Word(at + 3, PAGE_FRAME, ROW_TABLES), Word(at + 4, PAGE_FRAME, ROW_TABLES), Word(at + 5, PAGE_FRAME, ROW_TABLES));

   return min((more + rgb * parts) >> 8, ivec3(255));
}
