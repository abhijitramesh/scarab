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

#ifndef __PREF_BEST_OFFSET_H__
#define __PREF_BEST_OFFSET_H__

#include "globals/global_types.h"
#include "prefetcher/pref_common.h"

/* Best-Offset Prefetcher Constants */
#define BEST_OFFSET_OFFSETS 80  /* Number of candidate offsets to test (40 pairs: ±1 to ±40) */
#define BEST_OFFSET_MAX_OFFSET 40  /* Maximum offset value */
#define BEST_OFFSET_RR_TAG_BITS 12  /* Tag bits for RR table */

/* Delay Queue Entry */
typedef struct Best_Offset_DQ_Entry_struct {
  Addr line_addr;       /* Cache line address */
  Counter ready_cycle;  /* Cycle when this entry becomes valid */
  Flag valid;           /* Is this entry valid */
} Best_Offset_DQ_Entry;

/* Recent Requests Table Entry (dual-bank design) */
typedef struct Best_Offset_RR_Entry_struct {
  uns tag;  /* 12-bit tag of line address */
} Best_Offset_RR_Entry;

/* Offset Scores Structure */
typedef struct Best_Offset_Scores_struct {
  uns8 scores[BEST_OFFSET_OFFSETS];  /* Score for each offset (5 bits needed, using 8) */
  uns8 best_offset_idx;              /* Index of current best offset */
  uns8 test_offset_idx;              /* Index of offset being tested */
  uns round;                         /* Current learning round */
  Flag enabled;                      /* Is prefetcher enabled (not disabled by bad scores) */
} Best_Offset_Scores;

/* Per-Core Best-Offset Prefetcher State */
typedef struct Pref_Best_Offset_struct {
  HWP_Info* hwp_info;

  /* Recent Requests table - dual bank design */
  Best_Offset_RR_Entry* rr_left_bank;   /* Left bank of RR table */
  Best_Offset_RR_Entry* rr_right_bank;  /* Right bank of RR table */

  /* Delay Queue */
  Best_Offset_DQ_Entry* delay_queue;
  uns dq_head;  /* Head pointer for delay queue (circular) */
  uns dq_tail;  /* Tail pointer for delay queue (circular) */

  /* Offset Learning */
  Best_Offset_Scores offset_scores;

  /* Statistics */
  Counter total_prefetches;
  Counter useful_prefetches;
} Pref_Best_Offset;

/* Function Declarations */
void pref_best_offset_init(HWP* hwp);
void pref_best_offset_ul1_miss(uns8 proc_id, Addr lineAddr, Addr loadPC, uns32 global_hist);
void pref_best_offset_ul1_hit(uns8 proc_id, Addr lineAddr, Addr loadPC, uns32 global_hist);
void pref_best_offset_ul1_pref_hit(uns8 proc_id, Addr lineAddr, Addr loadPC, uns32 global_hist);
void pref_best_offset_done(void);
void pref_best_offset_per_core_done(uns proc_id);

#endif  // __PREF_BEST_OFFSET_H__
