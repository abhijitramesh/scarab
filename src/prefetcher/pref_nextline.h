/* Copyright 2020 HPS/SAFARI Research Groups
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of
 * this software and associated documentation files (the "Software"), to deal in
 * the Software without restriction, including without limitation the rights to
 * use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
 * of the Software, and to permit persons to whom the Software is furnished to do
 * so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#ifndef __PREF_NEXTLINE_H__
#define __PREF_NEXTLINE_H__

#include "globals/global_types.h"
#include "prefetcher/pref_common.h"

/* Per-Core Next-Line Prefetcher State */
typedef struct Pref_Nextline_struct {
  HWP_Info* hwp_info;

  /* Statistics */
  Counter total_prefetches;
  Counter useful_prefetches;
} Pref_Nextline;

/* Function Declarations */
void pref_nextline_init(HWP* hwp);
void pref_nextline_ul1_miss(uns8 proc_id, Addr lineAddr, Addr loadPC, uns32 global_hist);
void pref_nextline_ul1_hit(uns8 proc_id, Addr lineAddr, Addr loadPC, uns32 global_hist);
void pref_nextline_ul1_pref_hit(uns8 proc_id, Addr lineAddr, Addr loadPC, uns32 global_hist);
void pref_nextline_done(void);
void pref_nextline_per_core_done(uns proc_id);

#endif  // __PREF_NEXTLINE_H__
