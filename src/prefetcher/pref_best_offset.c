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

/*
 * Best-Offset Prefetcher
 * Based on: Pierre Michaud, "Best-Offset Hardware Prefetching", HPCA 2016
 *
 * This prefetcher learns which fixed offset produces the most timely prefetches
 * by testing candidate offsets and scoring them based on hits in a Recent
 * Requests (RR) table.
 *
 * Key features:
 * - Tests 80 candidate offsets: alternating ±1, ±2, ..., ±40 (symmetric forward/backward)
 * - Dual-bank RR table design with XOR-based hashing to reduce collisions
 * - Delay queue (60 cycles) simulates memory latency for timeliness testing
 * - Left bank: Receives entries after delay (tests "would this prefetch have been timely?")
 * - Right bank: Receives entries immediately on misses (tracks recent accesses)
 * - Continuous learning: Tests one offset per access, selects best after each round
 */

#include "debug/debug_macros.h"
#include "debug/debug_print.h"
#include "globals/assert.h"
#include "globals/global_defs.h"
#include "globals/global_types.h"
#include "globals/utils.h"

#include "prefetcher/pref_best_offset.h"
#include "prefetcher/pref_best_offset.param.h"
#include "prefetcher/pref_common.h"
#include "statistics.h"

/* Global prefetcher state - one per core */
static Pref_Best_Offset* best_offset_hwp = NULL;

/* Candidate offsets to test (80 total: alternating positive/negative from 1 to 40)
 * Pattern: 1, -1, 2, -2, 3, -3, ..., 40, -40
 * This provides symmetric forward/backward prefetching capability as per the paper.
 */
static const int candidate_offsets[BEST_OFFSET_OFFSETS] = {
  1, -1, 2, -2, 3, -3, 4, -4, 5, -5, 6, -6, 7, -7, 8, -8, 9, -9, 10, -10,
  11, -11, 12, -12, 13, -13, 14, -14, 15, -15, 16, -16, 17, -17, 18, -18, 19, -19, 20, -20,
  21, -21, 22, -22, 23, -23, 24, -24, 25, -25, 26, -26, 27, -27, 28, -28, 29, -29, 30, -30,
  31, -31, 32, -32, 33, -33, 34, -34, 35, -35, 36, -36, 37, -37, 38, -38, 39, -39, 40, -40
};

/**************************************************************************************/
/* Helper Functions */

/* Hash function for left bank of RR table
 * Uses XOR-based hashing for better distribution (as per reference implementation)
 */
static inline uns rr_hash_left(Addr line_addr) {
  return (uns)((line_addr ^ (line_addr >> 6)) & (PREF_BEST_OFFSET_RR_ENTRIES - 1));
}

/* Hash function for right bank of RR table
 * Uses different XOR pattern for the second bank to reduce collisions
 */
static inline uns rr_hash_right(Addr line_addr) {
  return (uns)((line_addr ^ (line_addr >> 12)) & (PREF_BEST_OFFSET_RR_ENTRIES - 1));
}

/* Extract tag for RR table entry */
static inline uns rr_get_tag(Addr line_addr) {
  return (uns)(line_addr & ((1 << BEST_OFFSET_RR_TAG_BITS) - 1));
}

/* Check if a line address is in the RR table (either bank) */
static inline Flag rr_hit(Pref_Best_Offset* bo, Addr line_addr) {
  uns tag = rr_get_tag(line_addr);
  uns idx_left = rr_hash_left(line_addr);
  uns idx_right = rr_hash_right(line_addr);

  return (bo->rr_left_bank[idx_left].tag == tag) ||
         (bo->rr_right_bank[idx_right].tag == tag);
}

/* Insert an address into the left bank of RR table */
static inline void rr_insert_left(Pref_Best_Offset* bo, Addr line_addr) {
  uns idx = rr_hash_left(line_addr);
  bo->rr_left_bank[idx].tag = rr_get_tag(line_addr);
}

/* Insert an address into the right bank of RR table */
static inline void rr_insert_right(Pref_Best_Offset* bo, Addr line_addr) {
  uns idx = rr_hash_right(line_addr);
  bo->rr_right_bank[idx].tag = rr_get_tag(line_addr);
}

/* Add address to delay queue */
static inline void dq_enqueue(Pref_Best_Offset* bo, Addr line_addr, Counter cycle) {
  uns next_head = (bo->dq_head + 1) % PREF_BEST_OFFSET_DELAY_QUEUE_SIZE;

  /* Enqueue at head */
  bo->delay_queue[bo->dq_head].line_addr = line_addr;
  bo->delay_queue[bo->dq_head].ready_cycle = cycle + PREF_BEST_OFFSET_DELAY_CYCLES;
  bo->delay_queue[bo->dq_head].valid = TRUE;

  bo->dq_head = next_head;

  /* If queue is full, advance tail (overwrite oldest) */
  if (bo->dq_head == bo->dq_tail) {
    bo->dq_tail = (bo->dq_tail + 1) % PREF_BEST_OFFSET_DELAY_QUEUE_SIZE;
  }
}

/* Process delay queue - move ready entries to RR table left bank */
static inline void dq_process(Pref_Best_Offset* bo, Counter current_cycle) {
  while (bo->dq_tail != bo->dq_head) {
    Best_Offset_DQ_Entry* entry = &bo->delay_queue[bo->dq_tail];

    if (!entry->valid || entry->ready_cycle > current_cycle) {
      break;  /* Entry not ready yet */
    }

    /* Move from delay queue to RR table left bank */
    rr_insert_left(bo, entry->line_addr);
    entry->valid = FALSE;

    /* Advance tail */
    bo->dq_tail = (bo->dq_tail + 1) % PREF_BEST_OFFSET_DELAY_QUEUE_SIZE;
  }
}

/* Get current best offset value */
static inline int get_best_offset(Pref_Best_Offset* bo) {
  return candidate_offsets[bo->offset_scores.best_offset_idx];
}

/* Learn best offset by testing candidates */
static void learn_best_offset(Pref_Best_Offset* bo, Addr line_addr) {
  Best_Offset_Scores* os = &bo->offset_scores;

  /* Test current offset candidate */
  uns8 test_idx = os->test_offset_idx;
  int test_offset = candidate_offsets[test_idx];

  /* Calculate test address: current_line - offset */
  Addr test_addr = line_addr - test_offset;

  /* Check if this offset would have been successful (test_addr in RR table) */
  if (rr_hit(bo, test_addr)) {
    os->scores[test_idx]++;

    /* Cap score at maximum */
    if (os->scores[test_idx] > PREF_BEST_OFFSET_SCORE_MAX) {
      os->scores[test_idx] = PREF_BEST_OFFSET_SCORE_MAX;
    }
  }

  /* Move to next offset */
  os->test_offset_idx++;

  /* If we've tested all offsets, complete this round */
  if (os->test_offset_idx >= BEST_OFFSET_OFFSETS) {
    os->test_offset_idx = 0;
    os->round++;

    /* Find best offset after this round */
    uns8 best_idx = 0;
    uns8 max_score = os->scores[0];

    for (uns8 i = 1; i < BEST_OFFSET_OFFSETS; i++) {
      if (os->scores[i] > max_score) {
        max_score = os->scores[i];
        best_idx = i;
      }
    }

    os->best_offset_idx = best_idx;

    /* Check if we should stop learning or reset */
    if (max_score >= PREF_BEST_OFFSET_SCORE_MAX ||
        os->round >= PREF_BEST_OFFSET_ROUND_MAX) {

      /* Check if best score is too bad - disable prefetcher */
      if (max_score <= PREF_BEST_OFFSET_BAD_SCORE) {
        os->enabled = FALSE;
      }

      /* Reset for next learning phase */
      os->round = 0;
      for (uns8 i = 0; i < BEST_OFFSET_OFFSETS; i++) {
        os->scores[i] = 0;
      }
    }
  }
}

/* Check if two addresses are on the same page (assuming 4KB pages) */
#define PAGE_SIZE_BITS 12  /* 4KB pages = 2^12 bytes */
static inline Flag same_page(Addr addr1, Addr addr2) {
  return (addr1 >> PAGE_SIZE_BITS) == (addr2 >> PAGE_SIZE_BITS);
}

/* Issue prefetch requests using the best offset */
static void issue_prefetches(Pref_Best_Offset* bo, uns8 proc_id, Addr line_addr) {
  if (!bo->offset_scores.enabled) {
    return;  /* Prefetcher disabled */
  }

  int offset = get_best_offset(bo);

  /* Generate prefetch(es) based on degree */
  for (uns i = 0; i < PREF_BEST_OFFSET_DEGREE; i++) {
    Addr pref_line_addr = line_addr + (offset * (i + 1));

    /* Check page boundary - don't prefetch across pages */
    if (!same_page(line_addr, pref_line_addr)) {
      break;
    }

    /* Issue prefetch to L2 cache */
    Flag success = pref_addto_ul1req_queue_set(
      proc_id,
      pref_line_addr,
      bo->hwp_info->id,
      PREF_BEST_OFFSET_DISTANCE,
      0,  /* loadPC - not used for filtering */
      0,  /* global_hist - not used for filtering */
      FALSE  /* not bw_limited */
    );

    if (success) {
      bo->total_prefetches++;
    } else {
      break;  /* Queue full, stop issuing */
    }
  }
}

/**************************************************************************************/
/* Prefetcher Interface Functions */

/* Initialize Best-Offset prefetcher */
void pref_best_offset_init(HWP* hwp) {
  if (!PREF_BEST_OFFSET_ON) {
    return;
  }

  /* Allocate per-core state */
  best_offset_hwp = (Pref_Best_Offset*)calloc(NUM_CORES, sizeof(Pref_Best_Offset));

  for (uns proc_id = 0; proc_id < NUM_CORES; proc_id++) {
    Pref_Best_Offset* bo = &best_offset_hwp[proc_id];

    bo->hwp_info = hwp->hwp_info;

    /* Allocate Recent Requests table (dual bank) */
    bo->rr_left_bank = (Best_Offset_RR_Entry*)calloc(
      PREF_BEST_OFFSET_RR_ENTRIES,
      sizeof(Best_Offset_RR_Entry)
    );

    bo->rr_right_bank = (Best_Offset_RR_Entry*)calloc(
      PREF_BEST_OFFSET_RR_ENTRIES,
      sizeof(Best_Offset_RR_Entry)
    );

    /* Allocate delay queue */
    bo->delay_queue = (Best_Offset_DQ_Entry*)calloc(
      PREF_BEST_OFFSET_DELAY_QUEUE_SIZE,
      sizeof(Best_Offset_DQ_Entry)
    );

    bo->dq_head = 0;
    bo->dq_tail = 0;

    /* Initialize offset learning */
    bo->offset_scores.best_offset_idx = 0;  /* Start with offset 1 */
    bo->offset_scores.test_offset_idx = 0;
    bo->offset_scores.round = 0;
    bo->offset_scores.enabled = TRUE;

    for (uns8 i = 0; i < BEST_OFFSET_OFFSETS; i++) {
      bo->offset_scores.scores[i] = 0;
    }

    /* Initialize statistics */
    bo->total_prefetches = 0;
    bo->useful_prefetches = 0;
  }

  /* Enable prefetcher */
  hwp->hwp_info->enabled = TRUE;
}

/* Handle L1 cache miss
 * This is the main entry point for the prefetcher on cache misses.
 * Updates RR table, performs offset learning, and issues prefetches.
 */
void pref_best_offset_ul1_miss(uns8 proc_id, Addr lineAddr, Addr loadPC,
                               uns32 global_hist) {
  if (!PREF_BEST_OFFSET_ON || proc_id >= NUM_CORES) {
    return;
  }

  Pref_Best_Offset* bo = &best_offset_hwp[proc_id];  /* Process delay queue */
  dq_process(bo, cycle_count);

  /* Add current miss to delay queue (will be added to RR left bank after 60-cycle delay)
   * This simulates memory latency and is used to test prefetch timeliness. */
  dq_enqueue(bo, lineAddr, cycle_count);

  /* Also add immediately to right bank for offset learning
   * The dual-bank design reduces hash collisions and improves learning accuracy. */
  rr_insert_right(bo, lineAddr);

  /* Learn from this miss by testing current candidate offset */
  learn_best_offset(bo, lineAddr);

  /* Issue prefetches */
  issue_prefetches(bo, proc_id, lineAddr);
}

/* Handle L1 cache hit
 * Processes delay queue and continues offset learning.
 * Note: Does not update RR table (only misses/fills update the RR table per the paper).
 */
void pref_best_offset_ul1_hit(uns8 proc_id, Addr lineAddr, Addr loadPC,
                              uns32 global_hist) {
  if (!PREF_BEST_OFFSET_ON || proc_id >= NUM_CORES) {
    return;
  }

  Pref_Best_Offset* bo = &best_offset_hwp[proc_id];

  /* Process delay queue */
  dq_process(bo, cycle_count);

  /* Note: Per the paper, we only update RR table on cache fills (misses), not on hits.
   * Hits don't represent new data arriving in the cache, so they shouldn't be used
   * for timeliness testing. However, we still learn from hits to advance the test offset. */

  /* Learn from this hit to advance offset testing */
  learn_best_offset(bo, lineAddr);
}

/* Handle prefetch hit (useful prefetch) */
void pref_best_offset_ul1_pref_hit(uns8 proc_id, Addr lineAddr, Addr loadPC,
                                   uns32 global_hist) {
  if (!PREF_BEST_OFFSET_ON || proc_id >= NUM_CORES) {
    return;
  }

  Pref_Best_Offset* bo = &best_offset_hwp[proc_id];
  bo->useful_prefetches++;

  /* Process like a regular hit */
  pref_best_offset_ul1_hit(proc_id, lineAddr, loadPC, global_hist);
}

/* Cleanup per-core state */
void pref_best_offset_per_core_done(uns proc_id) {
  if (!PREF_BEST_OFFSET_ON || !best_offset_hwp) {
    return;
  }

  Pref_Best_Offset* bo = &best_offset_hwp[proc_id];

  if (bo->rr_left_bank) {
    free(bo->rr_left_bank);
  }

  if (bo->rr_right_bank) {
    free(bo->rr_right_bank);
  }

  if (bo->delay_queue) {
    free(bo->delay_queue);
  }
}

/* Cleanup prefetcher */
void pref_best_offset_done(void) {
  if (!PREF_BEST_OFFSET_ON || !best_offset_hwp) {
    return;
  }

  /* Note: per_core_done is already called by the framework for each core,
   * so we only need to free the global array here */
  free(best_offset_hwp);
  best_offset_hwp = NULL;
}
