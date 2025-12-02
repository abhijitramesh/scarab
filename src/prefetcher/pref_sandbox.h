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

#ifndef __PREF_SANDBOX_H__
#define __PREF_SANDBOX_H__

#include "globals/global_types.h"
#include "prefetcher/pref_common.h"

/* Sandbox Prefetcher Constants */
#define SANDBOX_MAX_OFFSETS 16  /* Maximum number of offset prefetchers to evaluate */

/* Bloom Filter Entry for Sandbox Evaluation */
typedef struct Sandbox_Bloom_Entry_struct {
  uns32 signature;  /* Hash signature for Bloom filter */
  Flag valid;       /* Is this entry valid */
} Sandbox_Bloom_Entry;

/* Offset Prefetcher Evaluation State */
typedef struct Sandbox_Offset_State_struct {
  int offset;                /* The offset value for this prefetcher */
  Counter total_preds;       /* Total predictions made */
  Counter correct_preds;     /* Correct predictions (hit in demand stream) */
  float accuracy;            /* Current accuracy (correct/total) */
  Flag active;               /* Is this offset currently active (issuing real prefetches) */
} Sandbox_Offset_State;

/* Recent Requests Table Entry */
typedef struct Sandbox_RR_Entry_struct {
  Addr line_addr;  /* Cache line address */
  Flag valid;      /* Is this entry valid */
} Sandbox_RR_Entry;

/* Per-Core Sandbox Prefetcher State */
typedef struct Pref_Sandbox_struct {
  HWP_Info* hwp_info;

  /* Bloom filter for sandboxed prefetch tracking */
  Sandbox_Bloom_Entry* bloom_filter1;
  Sandbox_Bloom_Entry* bloom_filter2;

  /* Offset prefetchers being evaluated */
  Sandbox_Offset_State* offset_states;
  uns num_offsets;

  /* Recent requests table for tracking demand accesses */
  Sandbox_RR_Entry* recent_requests;

  /* Evaluation window */
  Counter eval_window_accesses;  /* Accesses in current evaluation window */

  /* Statistics */
  Counter total_prefetches;
  Counter useful_prefetches;
  Counter sandboxed_prefetches;
} Pref_Sandbox;

/* Function Declarations */
void pref_sandbox_init(HWP* hwp);
void pref_sandbox_ul1_miss(uns8 proc_id, Addr lineAddr, Addr loadPC, uns32 global_hist);
void pref_sandbox_ul1_hit(uns8 proc_id, Addr lineAddr, Addr loadPC, uns32 global_hist);
void pref_sandbox_ul1_pref_hit(uns8 proc_id, Addr lineAddr, Addr loadPC, uns32 global_hist);
void pref_sandbox_done(void);
void pref_sandbox_per_core_done(uns proc_id);

#endif  // __PREF_SANDBOX_H__
