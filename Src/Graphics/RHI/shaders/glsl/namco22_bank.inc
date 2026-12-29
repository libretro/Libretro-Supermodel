/* What the board of a Namco System 22 has in its memories, in pages of 16-bit values, 2048 in a row:
 *
 *    0-3   texels, two to a value, in tiles of 16 by 16
 *    4     row 0     the tiles of the textures, 256 by 4096
 *          row 512   how each is turned: 4 bits, the first in the high ones of a byte
 *    5     row 0     the text: a pen for each pixel of the screen, or FFFF
 *          row 150   the sprites: a pen for each pixel,
 *          row 300   and the number of the sprite that has it, from 1 on
 *          row 450   the pens: green and blue, red
 *          row 482   looks of polygons, LOOK values each
 *          row 624   namco22_tables_t, then the place of the screen in the picture: its left column, top
 *                    row and size, columns seen at each side of it, the last row, 1 if that is on top
 */
#define ROW_ATTRIBUTES 512
#define ROW_SPRITES    150
#define ROW_NUMBERS    300
#define ROW_PENS       450
#define ROW_LOOKS      482
#define ROW_TABLES     624
#define LOOK           16
#define TABLE_UNDER    1536
#define TABLE_GAMMA    3072
#define TABLE_LIGHT    3840
#define TABLE_BACK     3856
#define TABLE_PLACE    3858

int Word(int index, int page, int row)
{
   return int(BANK_TEXEL(ivec2(index & 2047, row + (index >> 11)), page, 0));
}

ivec3 Pen(int number)
{
   int at    = (number & 0x7FFF) << 1;
   int first = Word(at, 5, ROW_PENS);

   return ivec3(Word(at + 1, 5, ROW_PENS), first >> 8, first & 255);
}

/* What is seen through the text of a pen, or that itself */
ivec3 Text(ivec3 rgb, int table, int pen)
{
   int at      = table + (pen & 255) * 6;
   ivec3 more  = ivec3(Word(at, 5, ROW_TABLES), Word(at + 1, 5, ROW_TABLES), Word(at + 2, 5, ROW_TABLES));
   ivec3 parts = ivec3(Word(at + 3, 5, ROW_TABLES), Word(at + 4, 5, ROW_TABLES), Word(at + 5, 5, ROW_TABLES));

   return min((more + rgb * parts) >> 8, ivec3(255));
}
