// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI
// Portions of this file may implement 3GPP specifications, which may be subject to additional licensing requirements.

#include "ocudu/ran/logical_channel/bsr_buffer_size.h"
#include "ocudu/adt/to_array.h"
#include <algorithm>
#include <array>

using namespace ocudu;

/// Buffer size levels in bytes of the 5-bit Buffer Size field, as per TS 38.321, Table 6.1.3.1-1.
static const std::array<uint32_t, 32> buffer_size_levels_5bit = to_array<uint32_t>(
    {/* == */ 0, 10,    14,    20,    28,    38,    53,    74,     102,    142,           198,
     276,        384,   535,   745,   1038,  1446,  2014,  2806,   3909,   5446,          7587,
     10570,      14726, 20516, 28581, 39818, 55474, 77284, 107669, 150000, /* > */ 150000});

/// Buffer size levels in bytes of the 8-bit Buffer Size field, as per TS 38.321, Table 6.1.3.1-2.
static const std::array<uint32_t, 255> buffer_size_levels_8bit =
    to_array<uint32_t>({/* == */ 0, 10,       11,       12,       13,
                        14,         15,       16,       17,       18,
                        19,         20,       22,       23,       25,
                        26,         28,       30,       32,       34,
                        36,         38,       40,       43,       46,
                        49,         52,       55,       59,       62,
                        66,         71,       75,       80,       85,
                        91,         97,       103,      110,      117,
                        124,        132,      141,      150,      160,
                        170,        181,      193,      205,      218,
                        233,        248,      264,      281,      299,
                        318,        339,      361,      384,      409,
                        436,        464,      494,      526,      560,
                        597,        635,      677,      720,      767,
                        817,        870,      926,      987,      1051,
                        1119,       1191,     1269,     1351,     1439,
                        1532,       1631,     1737,     1850,     1970,
                        2098,       2234,     2379,     2533,     2698,
                        2873,       3059,     3258,     3469,     3694,
                        3934,       4189,     4461,     4751,     5059,
                        5387,       5737,     6109,     6506,     6928,
                        7378,       7857,     8367,     8910,     9488,
                        10104,      10760,    11458,    12202,    12994,
                        13838,      14736,    15692,    16711,    17795,
                        18951,      20181,    21491,    22885,    24371,
                        25953,      27638,    29431,    31342,    33376,
                        35543,      37850,    40307,    42923,    45709,
                        48676,      51836,    55200,    58784,    62599,
                        66663,      70990,    75598,    80505,    85730,
                        91295,      97221,    103532,   110252,   117409,
                        125030,     133146,   141789,   150992,   160793,
                        171231,     182345,   194182,   206786,   220209,
                        234503,     249725,   265935,   283197,   301579,
                        321155,     342002,   364202,   387842,   413018,
                        439827,     468377,   498780,   531156,   565634,
                        602350,     641449,   683087,   727427,   774645,
                        824928,     878475,   935498,   996222,   1060888,
                        1129752,    1203085,  1281179,  1364342,  1452903,
                        1547213,    1647644,  1754595,  1868488,  1989774,
                        2118933,    2256475,  2402946,  2558924,  2725027,
                        2901912,    3090279,  3290873,  3504487,  3731968,
                        3974215,    4232186,  4506902,  4799451,  5110989,
                        5442750,    5796046,  6172275,  6572925,  6999582,
                        7453933,    7937777,  8453028,  9001725,  9586039,
                        10208280,   10870913, 11576557, 12328006, 13128233,
                        13980403,   14887889, 15854280, 16883401, 17979324,
                        19146385,   20389201, 21712690, 23122088, 24622972,
                        26221280,   27923336, 29735875, 31666069, 33721553,
                        35910462,   38241455, 40723756, 43367187, 46182206,
                        49179951,   52372284, 55771835, 59392055, 63247269,
                        67352729,   71724679, 76380419, 81338368, /* > */ 81338368});

span<const uint32_t> ocudu::get_buffer_size_levels(bsr_format format)
{
  if (format == bsr_format::SHORT_BSR or format == bsr_format::SHORT_TRUNC_BSR) {
    return buffer_size_levels_5bit;
  }
  return buffer_size_levels_8bit;
}

uint8_t ocudu::bytes_to_buff_size_field(uint32_t nof_bytes, bsr_format format)
{
  const span<const uint32_t> levels = get_buffer_size_levels(format);
  // A number of bytes above the second last level maps to the last index.
  const auto it = std::lower_bound(levels.begin(), levels.end() - 1, nof_bytes);
  return static_cast<uint8_t>(it - levels.begin());
}
