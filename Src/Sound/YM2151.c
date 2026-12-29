/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2011 Bart Trzynadlowski, Nik Henson 
 **
 ** This file is part of Supermodel.
 **
 ** Supermodel is free software: you can redistribute it and/or modify it under
 ** the terms of the GNU General Public License as published by the Free 
 ** Software Foundation, either version 3 of the License, or (at your option)
 ** any later version.
 **
 ** Supermodel is distributed in the hope that it will be useful, but WITHOUT
 ** ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 ** FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
 ** more details.
 **
 ** You should have received a copy of the GNU General Public License along
 ** with Supermodel.  If not, see <http://www.gnu.org/licenses/>.
 **/

/*
 * YM2151.c
 *
 * Yamaha YM2151: see YM2151.h.
 *
 * Registers. A channel has one of eight that follow each other, and an operator bits 3 and 4 as well.
 *
 *    01       test: bit 1 holds the LFO
 *    08       keys: an operator each in bits 3-6, the channel in 0-2
 *    0F       noise: bit 7 has it in place of the last operator of channel 7, 0-4 how fast it is
 *    10-12    the timers' periods: 10 bits of A, high ones first, 8 of B
 *    14       bit 7: timer A presses all keys, bits 4-5 reset the timers, 2-3 have them seen in the status, 0-1
 *             run them
 *    18       how fast the LFO is
 *    19       how much it modulates: the amplitude, or with bit 7 the phase, which is kept in 1A here
 *    1B       bits 0-1: its wave
 *    20       right, left, feedback, algorithm
 *    28, 30   the note, and 6 bits between that and the next one
 *    38       how much the LFO modulates phase and amplitude
 *    40       detune, multiple
 *    60       total level
 *    80       key scaling, attack rate
 *    A0       whether the LFO modulates the amplitude, decay rate
 *    C0       more detune, sustain rate
 *    E0       sustain level, release rate
 */

#include <string.h>

#include <retro_inline.h>
#include <retro_miscellaneous.h>

#include "OSD/Logger.h"
#include "YM2151.h"

#define REG_TEST       0x01
#define REG_KEYS       0x08
#define REG_NOISE      0x0F
#define REG_TIMER_A    0x10
#define REG_TIMER_B    0x12
#define REG_MODE       0x14
#define REG_LFO        0x18
#define REG_TREMOLO    0x19
#define REG_VIBRATO    0x1A
#define REG_WAVE       0x1B

#define STATUS_BUSY    0x80
#define PREPARE_AFTER  4096            /* samples, to notice that a channel has faded */
#define NEVER          (~(UINT64)0)

#define KEY_WRITTEN    1               /* key_sources */
#define KEY_TIMER      4

#define NOTES          (12 * 64)       /* in an octave, with what is between them */

/* The registers of the operators, in the order that they are connected in */
static const UINT8 operator_offsets[YM2151_OPERATORS] = { 0, 16, 8, 24 };

/* The phase steps of the highest octave, of 32: from a real chip, by David Viens */
static const UINT16 note_steps[NOTES] =
{
   1299, 1300, 1301, 1302, 1303, 1304, 1305, 1306, 1308, 1309, 1310, 1311, 1313, 1314, 1315, 1316,
   1318, 1319, 1320, 1321, 1322, 1323, 1324, 1325, 1327, 1328, 1329, 1330, 1332, 1333, 1334, 1335,
   1337, 1338, 1339, 1340, 1341, 1342, 1343, 1344, 1346, 1347, 1348, 1349, 1351, 1352, 1353, 1354,
   1356, 1357, 1358, 1359, 1361, 1362, 1363, 1364, 1366, 1367, 1368, 1369, 1371, 1372, 1373, 1374,
   1376, 1377, 1378, 1379, 1381, 1382, 1383, 1384, 1386, 1387, 1388, 1389, 1391, 1392, 1393, 1394,
   1396, 1397, 1398, 1399, 1401, 1402, 1403, 1404, 1406, 1407, 1408, 1409, 1411, 1412, 1413, 1414,
   1416, 1417, 1418, 1419, 1421, 1422, 1423, 1424, 1426, 1427, 1429, 1430, 1431, 1432, 1434, 1435,
   1437, 1438, 1439, 1440, 1442, 1443, 1444, 1445, 1447, 1448, 1449, 1450, 1452, 1453, 1454, 1455,
   1458, 1459, 1460, 1461, 1463, 1464, 1465, 1466, 1468, 1469, 1471, 1472, 1473, 1474, 1476, 1477,
   1479, 1480, 1481, 1482, 1484, 1485, 1486, 1487, 1489, 1490, 1492, 1493, 1494, 1495, 1497, 1498,
   1501, 1502, 1503, 1504, 1506, 1507, 1509, 1510, 1512, 1513, 1514, 1515, 1517, 1518, 1520, 1521,
   1523, 1524, 1525, 1526, 1528, 1529, 1531, 1532, 1534, 1535, 1536, 1537, 1539, 1540, 1542, 1543,
   1545, 1546, 1547, 1548, 1550, 1551, 1553, 1554, 1556, 1557, 1558, 1559, 1561, 1562, 1564, 1565,
   1567, 1568, 1569, 1570, 1572, 1573, 1575, 1576, 1578, 1579, 1580, 1581, 1583, 1584, 1586, 1587,
   1590, 1591, 1592, 1593, 1595, 1596, 1598, 1599, 1601, 1602, 1604, 1605, 1607, 1608, 1609, 1610,
   1613, 1614, 1615, 1616, 1618, 1619, 1621, 1622, 1624, 1625, 1627, 1628, 1630, 1631, 1632, 1633,
   1637, 1638, 1639, 1640, 1642, 1643, 1645, 1646, 1648, 1649, 1651, 1652, 1654, 1655, 1656, 1657,
   1660, 1661, 1663, 1664, 1666, 1667, 1669, 1670, 1672, 1673, 1675, 1676, 1678, 1679, 1681, 1682,
   1685, 1686, 1688, 1689, 1691, 1692, 1694, 1695, 1697, 1698, 1700, 1701, 1703, 1704, 1706, 1707,
   1709, 1710, 1712, 1713, 1715, 1716, 1718, 1719, 1721, 1722, 1724, 1725, 1727, 1728, 1730, 1731,
   1734, 1735, 1737, 1738, 1740, 1741, 1743, 1744, 1746, 1748, 1749, 1751, 1752, 1754, 1755, 1757,
   1759, 1760, 1762, 1763, 1765, 1766, 1768, 1769, 1771, 1773, 1774, 1776, 1777, 1779, 1780, 1782,
   1785, 1786, 1788, 1789, 1791, 1793, 1794, 1796, 1798, 1799, 1801, 1802, 1804, 1806, 1807, 1809,
   1811, 1812, 1814, 1815, 1817, 1819, 1820, 1822, 1824, 1825, 1827, 1828, 1830, 1832, 1833, 1835,
   1837, 1838, 1840, 1841, 1843, 1845, 1846, 1848, 1850, 1851, 1853, 1854, 1856, 1858, 1859, 1861,
   1864, 1865, 1867, 1868, 1870, 1872, 1873, 1875, 1877, 1879, 1880, 1882, 1884, 1885, 1887, 1888,
   1891, 1892, 1894, 1895, 1897, 1899, 1900, 1902, 1904, 1906, 1907, 1909, 1911, 1912, 1914, 1915,
   1918, 1919, 1921, 1923, 1925, 1926, 1928, 1930, 1932, 1933, 1935, 1937, 1939, 1940, 1942, 1944,
   1946, 1947, 1949, 1951, 1953, 1954, 1956, 1958, 1960, 1961, 1963, 1965, 1967, 1968, 1970, 1972,
   1975, 1976, 1978, 1980, 1982, 1983, 1985, 1987, 1989, 1990, 1992, 1994, 1996, 1997, 1999, 2001,
   2003, 2004, 2006, 2008, 2010, 2011, 2013, 2015, 2017, 2019, 2021, 2022, 2024, 2026, 2028, 2029,
   2032, 2033, 2035, 2037, 2039, 2041, 2043, 2044, 2047, 2048, 2050, 2052, 2054, 2056, 2058, 2059,
   2062, 2063, 2065, 2067, 2069, 2071, 2073, 2074, 2077, 2078, 2080, 2082, 2084, 2086, 2088, 2089,
   2092, 2093, 2095, 2097, 2099, 2101, 2103, 2104, 2107, 2108, 2110, 2112, 2114, 2116, 2118, 2119,
   2122, 2123, 2125, 2127, 2129, 2131, 2133, 2134, 2137, 2139, 2141, 2142, 2145, 2146, 2148, 2150,
   2153, 2154, 2156, 2158, 2160, 2162, 2164, 2165, 2168, 2170, 2172, 2173, 2176, 2177, 2179, 2181,
   2185, 2186, 2188, 2190, 2192, 2194, 2196, 2197, 2200, 2202, 2204, 2205, 2208, 2209, 2211, 2213,
   2216, 2218, 2220, 2222, 2223, 2226, 2227, 2230, 2232, 2234, 2236, 2238, 2239, 2242, 2243, 2246,
   2249, 2251, 2253, 2255, 2256, 2259, 2260, 2263, 2265, 2267, 2269, 2271, 2272, 2275, 2276, 2279,
   2281, 2283, 2285, 2287, 2288, 2291, 2292, 2295, 2297, 2299, 2301, 2303, 2304, 2307, 2308, 2311,
   2315, 2317, 2319, 2321, 2322, 2325, 2326, 2329, 2331, 2333, 2335, 2337, 2338, 2341, 2342, 2345,
   2348, 2350, 2352, 2354, 2355, 2358, 2359, 2362, 2364, 2366, 2368, 2370, 2371, 2374, 2375, 2378,
   2382, 2384, 2386, 2388, 2389, 2392, 2393, 2396, 2398, 2400, 2402, 2404, 2407, 2410, 2411, 2414,
   2417, 2419, 2421, 2423, 2424, 2427, 2428, 2431, 2433, 2435, 2437, 2439, 2442, 2445, 2446, 2449,
   2452, 2454, 2456, 2458, 2459, 2462, 2463, 2466, 2468, 2470, 2472, 2474, 2477, 2480, 2481, 2484,
   2488, 2490, 2492, 2494, 2495, 2498, 2499, 2502, 2504, 2506, 2508, 2510, 2513, 2516, 2517, 2520,
   2524, 2526, 2528, 2530, 2531, 2534, 2535, 2538, 2540, 2542, 2544, 2546, 2549, 2552, 2553, 2556,
   2561, 2563, 2565, 2567, 2568, 2571, 2572, 2575, 2577, 2579, 2581, 2583, 2586, 2589, 2590, 2593
};

/******************************************************************************
 What the registers say
******************************************************************************/

/* @more: 64ths of a semitone */
static UINT32 note_step(UINT32 note, INT32 more)
{
   UINT32 octave = note >> 10 & 7;
   /* Of 16 keys in an octave every fourth is none */
   INT32 at      = (INT32)(((note >> 6 & 15) - (note >> 8 & 3)) << 6 | (note & 63)) + more;

   if (at < 0)
   {
      if (!octave)
         return note_steps[0] * 32u >> 7;
      at += NOTES;
      octave--;
   }
   else
      while (at >= NOTES)
      {
         if (octave == 7)
            return note_steps[NOTES - 1] * 32u;
         at -= NOTES;
         octave++;
      }
   return note_steps[at] * 32u >> (7 - octave);
}

/* @lfo: -128 to 127 */
static UINT32 phase_step(const ym2151_setting_t *o, unsigned depth, INT32 lfo)
{
   INT32 more = o->detune_more;

   if (depth > 5)
      more += lfo * (1 << (depth - 5));
   else if (depth)
      more += lfo >> (6 - depth);
   return ((note_step(o->note, more) + (UINT32)o->detune) * o->multiple) >> 1;
}

static void set_up(ym2151_t *chip, unsigned channel, unsigned index)
{
   static const INT16 more[4] = { 0, 384, 500, 608 };
   const UINT8 *regs    = chip->state.regs;
   const UINT8 *r       = &regs[channel + operator_offsets[index]];
   ym2151_setting_t *o  = &chip->settings[channel][index];
   unsigned key, scaling;

   o->note              = (regs[0x28 + channel] & 0x7Fu) << 6 | regs[0x30 + channel] >> 2;
   key                  = o->note >> 8;
   o->detune            = ym_detune(r[0x40] >> 4 & 7, key);
   o->detune_more       = more[r[0xC0] >> 6];
   o->multiple          = (r[0x40] & 15) ? (r[0x40] & 15) * 2u : 1;
   o->modulated         = (regs[REG_VIBRATO] & 0x7F) && (regs[0x38 + channel] & 0x70);
   if (!o->modulated)
      o->step           = phase_step(o, 0, 0);
   o->tremolo           = (r[0xA0] & 0x80) != 0;
   o->total_level       = (r[0x60] & 0x7Fu) << 3;
   o->sustain           = r[0xE0] >> 4;
   o->sustain           = (o->sustain | ((o->sustain + 1) & 0x10)) << 5;
   scaling              = key >> ((r[0x80] >> 6) ^ 3);
   o->rates[YM_ATTACK]  = ym_envelope_rate((r[0x80] & 31) * 2u, scaling);
   o->rates[YM_DECAY]   = ym_envelope_rate((r[0xA0] & 31) * 2u, scaling);
   o->rates[YM_SUSTAIN] = ym_envelope_rate((r[0xC0] & 31) * 2u, scaling);
   o->rates[YM_RELEASE] = ym_envelope_rate((r[0xE0] & 15) * 4u + 2, scaling);
}

/* Keys are only seen here, and whether a channel can be heard */
static void prepare(ym2151_t *chip)
{
   ym2151_state_t *s = &chip->state;
   unsigned channel, i;

   s->active         = 0;
   for (channel = 0; channel < YM2151_CHANNELS; channel++)
      for (i = 0; i < YM2151_OPERATORS; i++)
      {
         ym_operator_t *op = &s->operators[channel][i];

         set_up(chip, channel, i);
         if ((op->key_sources != 0) != op->key)
         {
            op->key       ^= 1;
            if (!op->key)
               op->envelope = YM_RELEASE;
            else if (op->envelope != YM_ATTACK)
            {
               op->envelope = YM_ATTACK;
               op->phase    = 0;
               if (chip->settings[channel][i].rates[YM_ATTACK] >= 62)
                  op->attenuation = 0;
            }
         }
         op->key_sources   &= (UINT8)~KEY_TIMER;
         if (op->envelope != YM_RELEASE || op->attenuation < YM_SILENT)
            s->active      |= 1 << channel;
      }
   s->modified       = 0;
   s->since_prepared = 0;
}

/******************************************************************************
 Samples
******************************************************************************/

static void clock_noise(ym2151_state_t *s)
{
   const unsigned period = (s->regs[REG_NOISE] & 31) ^ 31;
   int i;

   for (i = 0; i < 2; i++)
   {
      s->noise = s->noise << 1 | ((s->noise >> 16 ^ s->noise >> 13 ^ 1) & 1);
      if (s->noise_clock++ >= period)
      {
         s->noise_clock = 0;
         s->noise_out   = s->noise >> 17 & 1;
      }
   }
}

/* Returns what modulates the phase, -128 to 127 */
static INT32 clock_lfo(ym2151_state_t *s)
{
   const unsigned rate = s->regs[REG_LFO];
   unsigned at, tremolo, vibrato;

   s->lfo_clock += (UINT32)(0x10 | (rate & 15)) << (rate >> 4);
   if (s->regs[REG_TEST] & 2)
      s->lfo_clock = 0;
   at = s->lfo_clock >> 22 & 0xFF;
   s->lfo_noise[(at + 1) & 0xFF] = (UINT8)(s->noise >> 17);
   switch (s->regs[REG_WAVE] & 3)
   {
      case 0:                          /* a saw, */
         tremolo = at ^ 0xFF;
         vibrato = at;
         break;
      case 1:                          /* a square, */
         tremolo = at & 0x80 ? 0 : 0xFF;
         vibrato = tremolo ^ 0x80;
         break;
      case 2:                          /* a triangle */
         tremolo = (at & 0x80 ? at << 1 : (at ^ 0xFF) << 1) & 0xFF;
         vibrato = at & 0x40 ? tremolo : tremolo ^ 0xFF;
         break;
      default:
         tremolo = s->lfo_noise[at];
         vibrato = tremolo;
         break;
   }
   s->lfo_level = tremolo * (s->regs[REG_TREMOLO] & 0x7Fu) >> 7;
   return (((INT32)vibrato ^ 0x80) - 0x80) * (s->regs[REG_VIBRATO] & 0x7F) >> 7;
}

static void clock_operators(ym2151_t *chip, INT32 lfo)
{
   ym2151_state_t *s = &chip->state;
   unsigned channel, i;

   for (channel = 0; channel < YM2151_CHANNELS; channel++)
   {
      s->feedback[channel][0] = s->feedback[channel][1];
      s->feedback[channel][1] = s->feedback[channel][2];
      for (i = 0; i < YM2151_OPERATORS; i++)
      {
         ym_operator_t *op         = &s->operators[channel][i];
         const ym2151_setting_t *o = &chip->settings[channel][i];

         if (!(s->envelope_clock & 3))
            ym_clock_envelope(op, o->rates, o->sustain, s->envelope_clock >> 2, false);
         op->phase += o->modulated ? phase_step(o, s->regs[0x38 + channel] >> 4 & 7, lfo) : o->step;
      }
   }
}

static INLINE UINT32 level_of(const ym_operator_t *op, const ym2151_setting_t *o, UINT32 tremolo)
{
   const UINT32 level = op->attenuation + o->total_level + (o->tremolo ? tremolo : 0);
   return level > YM_ATTENUATION ? YM_ATTENUATION : level;
}

/* 14 bits. @input is what modulates the phase. */
static INLINE INT32 output_of(const ym_operator_t *op, const ym2151_setting_t *o, INT32 input, UINT32 tremolo)
{
   if (op->attenuation > YM_SILENT)
      return 0;
   return ym_volume((op->phase >> 10) + (UINT32)input, level_of(op, o, tremolo));
}

static INT32 output_of_channel(ym2151_t *chip, unsigned channel)
{
   /* What goes into operators 1, 2 and 3, by the algorithm, and which of the first three are
    * heard. The inputs: 0 nothing, 1 to 3 an operator, 5 the first two, 6 the first and the
    * third, 7 the second and the third. */
   static const UINT8 algorithms[8][4] =
   {
      { 1, 2, 3, 0 }, { 0, 5, 3, 0 }, { 0, 2, 6, 0 }, { 1, 0, 7, 0 },
      { 1, 0, 3, 2 }, { 1, 1, 1, 6 }, { 1, 0, 0, 6 }, { 0, 0, 0, 7 }
   };
   const ym2151_state_t *s     = &chip->state;
   const unsigned control      = s->regs[0x20 + channel];
   const ym_operator_t *op     = s->operators[channel];
   const ym2151_setting_t *o   = chip->settings[channel];
   INT16 *feedback             = chip->state.feedback[channel];
   const UINT8 *algorithm      = algorithms[control & 7];
   const unsigned amount       = control >> 3 & 7;
   const unsigned depth        = s->regs[0x38 + channel] & 3;
   const UINT32 tremolo        = depth ? s->lfo_level << (depth - 1) : 0;
   INT32 inputs[8];
   INT32 value;
   unsigned i;

   inputs[0]   = 0;
   inputs[1]   = output_of(&op[0], &o[0], amount ? (feedback[0] + feedback[1]) >> (10 - amount) : 0, tremolo);
   feedback[2] = (INT16)inputs[1];
   if (!(control & 0xC0))
      return 0;
   inputs[2]   = output_of(&op[1], &o[1], inputs[algorithm[0]] >> 1, tremolo);
   inputs[5]   = inputs[1] + inputs[2];
   inputs[3]   = output_of(&op[2], &o[2], inputs[algorithm[1]] >> 1, tremolo);
   inputs[6]   = inputs[1] + inputs[3];
   inputs[7]   = inputs[2] + inputs[3];
   if (channel == 7 && (s->regs[REG_NOISE] & 0x80))
   {
      value    = (INT32)((level_of(&op[3], &o[3], tremolo) ^ YM_ATTENUATION) << 1);
      if (s->noise_out)
         value = -value;
   }
   else
      value    = output_of(&op[3], &o[3], inputs[algorithm[2]] >> 1, tremolo);
   for (i = 0; i < 3; i++)
      if (algorithm[3] & (1 << i))
         value += inputs[i + 1];
   return value;
}

/* The YM3012 gets 10 bits, and which of 7 places they have */
static INT16 convert(INT32 value)
{
   INT32 size;
   INT32 lost = 0;

   value = MAX(-32768, MIN(32767, value));
   for (size = value < 0 ? ~value : value; size >= 0x200; size >>= 1)
      lost = lost << 1 | 1;
   return (INT16)(value & ~lost);
}

void ym2151_generate(ym2151_t *chip, INT16 *out, unsigned count)
{
   ym2151_state_t *s = &chip->state;
   unsigned n, channel;

   for (n = 0; n < count; n++)
   {
      INT32 left = 0, right = 0;

      s->clocks++;
      if (s->modified || s->since_prepared++ >= PREPARE_AFTER)
         prepare(chip);
      /* Three samples to a clock of the envelopes */
      if ((++s->envelope_clock & 3) == 3)
         s->envelope_clock++;
      clock_noise(s);
      clock_operators(chip, clock_lfo(s));
      for (channel = 0; channel < YM2151_CHANNELS; channel++)
         if (s->active & (1 << channel))
         {
            const INT32 value    = output_of_channel(chip, channel);
            const unsigned sides = s->regs[0x20 + channel];

            if (sides & 0x40)
               left  += value;
            if (sides & 0x80)
               right += value;
         }
      out[n * 2]     = convert(left);
      out[n * 2 + 1] = convert(right);
   }
}

/******************************************************************************
 Timers and Registers
******************************************************************************/

static void set_timer(ym2151_state_t *s, unsigned timer, bool running, UINT32 less, UINT64 now)
{
   if (running && !s->timer_running[timer])
   {
      const UINT32 period = timer ? 16u * (256 - s->regs[REG_TIMER_B])
            : 1024u - ((UINT32)s->regs[REG_TIMER_A] << 2 | (s->regs[REG_TIMER_A + 1] & 3));

      s->timer_end[timer] = now + (UINT64)(period - less) * YM2151_CLOCKS;
   }
   else if (!running)
      s->timer_end[timer] = NEVER;
   s->timer_running[timer] = running;
}

void ym2151_run_timers(ym2151_t *chip, UINT64 now)
{
   ym2151_state_t *s = &chip->state;

   for (;;)
   {
      const unsigned timer = s->timer_end[0] <= s->timer_end[1] ? 0 : 1;
      const UINT64 end     = s->timer_end[timer];
      const UINT8 mode     = s->regs[REG_MODE];

      if (end == NEVER || end > now)
         return;
      if (mode & (4 << timer))
         s->status        |= 1 << timer;
      if (!timer && (mode & 0x80))
      {
         unsigned channel, i;
         for (channel = 0; channel < YM2151_CHANNELS; channel++)
            for (i = 0; i < YM2151_OPERATORS; i++)
               s->operators[channel][i].key_sources |= KEY_TIMER;
         s->modified       = 1;
      }
      s->timer_running[timer] = 0;
      set_timer(s, timer, true, 0, end);
   }
}

UINT8 ym2151_read(const ym2151_t *chip, unsigned port, UINT64 now)
{
   if (!(port & 1))
      return 0xFF;
   return (UINT8)(chip->state.status | (now < chip->state.busy_end ? STATUS_BUSY : 0));
}

void ym2151_write(ym2151_t *chip, unsigned port, UINT8 data, UINT64 now)
{
   ym2151_state_t *s = &chip->state;
   unsigned i;

   if (!(port & 1))
   {
      s->address     = data;
      return;
   }
   s->modified       = 1;
   s->busy_end       = now + YM2151_CLOCKS;
   switch (s->address)
   {
      case REG_TREMOLO:
         s->regs[data & 0x80 ? REG_VIBRATO : REG_TREMOLO] = data;
         break;
      case REG_VIBRATO:                /* there is none */
         break;
      case REG_MODE:
         s->regs[REG_MODE] = data;
         s->status        &= (UINT8)~(data >> 4 & 3);
         /* What timer B counts goes on all the time */
         set_timer(s, 1, (data & 2) != 0, s->clocks & 15, now);
         set_timer(s, 0, (data & 1) != 0, 0, now);
         break;
      case REG_KEYS:
         for (i = 0; i < YM2151_OPERATORS; i++)
         {
            UINT8 *sources = &s->operators[data & 7][i].key_sources;
            *sources       = (UINT8)((*sources & ~KEY_WRITTEN) | (data >> (3 + i) & 1));
         }
         /* fall through */
      default:
         s->regs[s->address] = data;
         break;
   }
}

/******************************************************************************
 Setup and States
******************************************************************************/

void ym2151_reset(ym2151_t *chip)
{
   ym2151_state_t *s = &chip->state;
   unsigned channel, i;

   memset(s, 0, sizeof(*s));
   memset(&s->regs[0x20], 0xC0, YM2151_CHANNELS);
   s->noise          = 1;
   s->timer_end[0]   = NEVER;
   s->timer_end[1]   = NEVER;
   s->modified       = 1;
   for (channel = 0; channel < YM2151_CHANNELS; channel++)
      for (i = 0; i < YM2151_OPERATORS; i++)
      {
         s->operators[channel][i].attenuation = YM_ATTENUATION;
         s->operators[channel][i].envelope    = YM_RELEASE;
      }
}

void ym2151_init(ym2151_t *chip)
{
   memset(chip, 0, sizeof(*chip));
   ym2151_reset(chip);
}

void ym2151_save_state(const ym2151_t *chip, blockfile_t *file, const char *name)
{
   blockfile_new_block(file, name, "");
   blockfile_write(file, &chip->state, sizeof(chip->state));
}

void ym2151_load_state(ym2151_t *chip, blockfile_t *file, const char *name)
{
   unsigned channel, i;

   if (!blockfile_find_block(file, name) || !blockfile_read(file, &chip->state, sizeof(chip->state)))
   {
      ErrorLog("Unable to load YM2151 state. Save state file is corrupt.");
      return;
   }
   for (channel = 0; channel < YM2151_CHANNELS; channel++)
      for (i = 0; i < YM2151_OPERATORS; i++)
      {
         chip->state.operators[channel][i].envelope &= 3;
         chip->state.operators[channel][i].key      &= 1;
         set_up(chip, channel, i);
      }
}
