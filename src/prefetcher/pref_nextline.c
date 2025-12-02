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
 * Next-Line Prefetcher
 * Based on: Alan Jay Smith, "Sequential Program Prefetching in Memory Hierarchies", 1978
 *
 * This is the simplest form of prefetching - it prefetches the next sequential
 * cache line(s) after each cache access. This serves as a baseline for comparing
 * more sophisticated prefetching algorithms.
 *
 * Key features:
 * - Prefetches N next sequential lines (configurable degree)
 * - No learning or training required
 * - Works well for sequential access patterns
 * - Page-aware: stops at page boundaries
 * - Extremely simple and efficient
 */

#include "debug/debug_macros.h"
#include "debug/debug_print.h"
#include "globals/assert.h"
#include "globals/global_defs.h"
#include "globals/global_types.h"
#include "globals/utils.h"

#include "prefetcher/pref_nextline.h"
#include "prefetcher/pref_nextline.param.h"
#include "prefetcher/pref_common.h"
#include "statistics.h"

/* Global prefetcher state - one per core */
static Pref_Nextline* nextline_hwp = NULL;

/**************************************************************************************/
/* Helper Functions */

/* Check if two addresses are on the same page (assuming 4KB pages) */
#define PAGE_SIZE_BITS 12
static inline Flag same_page(Addr addr1, Addr addr2) {
  return (addr1 >> PAGE_SIZE_BITS) == (addr2 >> PAGE_SIZE_BITS);
}

/* Issue next-line prefetch requests */
static void issue_nextline_prefetches(Pref_Nextline* nl, uns8 proc_id, Addr line_addr) {
  /* Generate prefetch(es) for next N lines based on degree */
  for (uns i = 0; i < PREF_NEXTLINE_DEGREE; i++) {
    Addr pref_line_addr = line_addr + (i + 1);

    /* Check page boundary - don't prefetch across pages */
    if (!same_page(line_addr, pref_line_addr)) {
      break;
    }

    /* Issue prefetch to L2 cache */
    Flag success = pref_addto_ul1req_queue_set(
      proc_id,
      pref_line_addr,
      nl->hwp_info->id,
      PREF_NEXTLINE_DISTANCE,
      0,  /* loadPC - not used */
      0,  /* global_hist - not used */
      FALSE  /* not bw_limited */
    );

    if (success) {
      nl->total_prefetches++;
    } else {
      break;  /* Queue full, stop issuing */
    }
  }
}

/**************************************************************************************/
/* Prefetcher Interface Functions */

/* Initialize Next-Line prefetcher */
void pref_nextline_init(HWP* hwp) {
  if (!PREF_NEXTLINE_ON) {
    return;
  }

  /* Allocate per-core state */
  nextline_hwp = (Pref_Nextline*)calloc(NUM_CORES, sizeof(Pref_Nextline));

  for (uns proc_id = 0; proc_id < NUM_CORES; proc_id++) {
    Pref_Nextline* nl = &nextline_hwp[proc_id];

    nl->hwp_info = hwp->hwp_info;

    /* Initialize statistics */
    nl->total_prefetches = 0;
    nl->useful_prefetches = 0;
  }

  /* Enable prefetcher */
  hwp->hwp_info->enabled = TRUE;
}

/* Handle L1 cache miss - issue next-line prefetches */
void pref_nextline_ul1_miss(uns8 proc_id, Addr lineAddr, Addr loadPC,
                            uns32 global_hist) {
  if (!PREF_NEXTLINE_ON || proc_id >= NUM_CORES) {
    return;
  }

  Pref_Nextline* nl = &nextline_hwp[proc_id];

  /* Issue next-line prefetch(es) */
  issue_nextline_prefetches(nl, proc_id, lineAddr);
}

/* Handle L1 cache hit - can also trigger prefetches */
void pref_nextline_ul1_hit(uns8 proc_id, Addr lineAddr, Addr loadPC,
                           uns32 global_hist) {
  if (!PREF_NEXTLINE_ON || proc_id >= NUM_CORES) {
    return;
  }

  Pref_Nextline* nl = &nextline_hwp[proc_id];

  /* Issue next-line prefetch(es) on hits too */
  issue_nextline_prefetches(nl, proc_id, lineAddr);
}

/* Handle prefetch hit (useful prefetch) */
void pref_nextline_ul1_pref_hit(uns8 proc_id, Addr lineAddr, Addr loadPC,
                                uns32 global_hist) {
  if (!PREF_NEXTLINE_ON || proc_id >= NUM_CORES) {
    return;
  }

  Pref_Nextline* nl = &nextline_hwp[proc_id];
  nl->useful_prefetches++;

  /* Process like a regular hit */
  pref_nextline_ul1_hit(proc_id, lineAddr, loadPC, global_hist);
}

/* Cleanup per-core state */
void pref_nextline_per_core_done(uns proc_id) {
  if (!PREF_NEXTLINE_ON || !nextline_hwp) {
    return;
  }
}

/* Cleanup prefetcher */
void pref_nextline_done(void) {
  if (!PREF_NEXTLINE_ON || !nextline_hwp) {
    return;
  }

  free(nextline_hwp);
  nextline_hwp = NULL;
}
