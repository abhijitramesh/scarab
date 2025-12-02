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
 * Sandbox Prefetcher
 * Based on: Seth H. Pugsley et al., "Sandbox Prefetching: Safe run-time
 * evaluation of aggressive prefetchers", HPCA 2014
 *
 * This prefetcher evaluates multiple aggressive offset prefetchers at runtime
 * without wasting bandwidth. Instead of issuing prefetches directly, it adds
 * them to a Bloom filter (the "sandbox"). When demand accesses hit in the
 * Bloom filter, the corresponding offset's accuracy is updated. Only offsets
 * exceeding an accuracy threshold issue real prefetches.
 *
 * Key features:
 * - Evaluates multiple offset prefetchers simultaneously in sandbox
 * - Uses dual Bloom filters to track sandboxed prefetch predictions
 * - Tracks accuracy for each offset and promotes high-accuracy offsets
 * - Safe exploration of aggressive prefetching without bandwidth waste
 */

#include "debug/debug_macros.h"
#include "debug/debug_print.h"
#include "globals/assert.h"
#include "globals/global_defs.h"
#include "globals/global_types.h"
#include "globals/utils.h"

#include "prefetcher/pref_sandbox.h"
#include "prefetcher/pref_sandbox.param.h"
#include "prefetcher/pref_common.h"
#include "statistics.h"

/* Global prefetcher state - one per core */
static Pref_Sandbox* sandbox_hwp = NULL;

/**************************************************************************************/
/* Helper Functions */

/* Hash function for Bloom filter 1 */
static inline uns bloom_hash1(Addr line_addr) {
  return (uns)((line_addr ^ (line_addr >> 7)) & (PREF_SANDBOX_BLOOM_SIZE - 1));
}

/* Hash function for Bloom filter 2 */
static inline uns bloom_hash2(Addr line_addr) {
  return (uns)((line_addr ^ (line_addr >> 13)) & (PREF_SANDBOX_BLOOM_SIZE - 1));
}

/* Hash function for Recent Requests table */
static inline uns rr_hash(Addr line_addr) {
  return (uns)((line_addr ^ (line_addr >> 6)) & (PREF_SANDBOX_RR_ENTRIES - 1));
}

/* Insert address into Bloom filter */
static inline void bloom_insert(Pref_Sandbox* sb, Addr line_addr) {
  uns idx1 = bloom_hash1(line_addr);
  uns idx2 = bloom_hash2(line_addr);

  sb->bloom_filter1[idx1].signature = (uns32)line_addr;
  sb->bloom_filter1[idx1].valid = TRUE;

  sb->bloom_filter2[idx2].signature = (uns32)line_addr;
  sb->bloom_filter2[idx2].valid = TRUE;
}

/* Check if address is in Bloom filter (probabilistic hit) */
static inline Flag bloom_check(Pref_Sandbox* sb, Addr line_addr) {
  uns idx1 = bloom_hash1(line_addr);
  uns idx2 = bloom_hash2(line_addr);

  Flag hit1 = sb->bloom_filter1[idx1].valid &&
              (sb->bloom_filter1[idx1].signature == (uns32)line_addr);
  Flag hit2 = sb->bloom_filter2[idx2].valid &&
              (sb->bloom_filter2[idx2].signature == (uns32)line_addr);

  return hit1 && hit2;  /* Both must match for a hit */
}

/* Insert address into Recent Requests table */
static inline void rr_insert(Pref_Sandbox* sb, Addr line_addr) {
  uns idx = rr_hash(line_addr);
  sb->recent_requests[idx].line_addr = line_addr;
  sb->recent_requests[idx].valid = TRUE;
}

/* Check if address is in Recent Requests table */
static inline Flag rr_check(Pref_Sandbox* sb, Addr line_addr) {
  uns idx = rr_hash(line_addr);
  return sb->recent_requests[idx].valid &&
         (sb->recent_requests[idx].line_addr == line_addr);
}

/* Update accuracy for an offset */
static inline void update_accuracy(Sandbox_Offset_State* state) {
  if (state->total_preds > 0) {
    state->accuracy = (float)state->correct_preds / (float)state->total_preds;
  } else {
    state->accuracy = 0.0;
  }
}

/* Evaluate all offsets on a demand access - check sandbox */
static void evaluate_offsets(Pref_Sandbox* sb, Addr line_addr) {
  /* For each offset being evaluated, check if it predicted this access */
  for (uns i = 0; i < sb->num_offsets; i++) {
    Sandbox_Offset_State* state = &sb->offset_states[i];

    /* Calculate what address would have generated this prediction */
    Addr trigger_addr = line_addr - state->offset;

    /* Check if this offset made a prediction (in sandbox) from trigger_addr */
    if (rr_check(sb, trigger_addr)) {
      /* This offset would have made a prediction for current access */
      state->total_preds++;

      /* Check if prediction hit in sandbox */
      if (bloom_check(sb, line_addr)) {
        state->correct_preds++;
      }

      /* Update accuracy */
      update_accuracy(state);

      /* Activate/deactivate based on threshold */
      if (state->accuracy >= PREF_SANDBOX_ACCURACY_THRESHOLD) {
        state->active = TRUE;
      } else if (state->total_preds > 100 &&
                 state->accuracy < PREF_SANDBOX_ACCURACY_THRESHOLD * 0.8) {
        state->active = FALSE;  /* Deactivate poor performers */
      }
    }
  }
}

/* Reset evaluation window */
static void reset_eval_window(Pref_Sandbox* sb) {
  sb->eval_window_accesses = 0;

  /* Partially reset Bloom filters to adapt to phase changes */
  for (uns i = 0; i < PREF_SANDBOX_BLOOM_SIZE; i++) {
    if (i % 4 == 0) {  /* Reset 25% of entries */
      sb->bloom_filter1[i].valid = FALSE;
      sb->bloom_filter2[i].valid = FALSE;
    }
  }
}

/* Check if two addresses are on the same page (assuming 4KB pages) */
#define PAGE_SIZE_BITS 12
static inline Flag same_page(Addr addr1, Addr addr2) {
  return (addr1 >> PAGE_SIZE_BITS) == (addr2 >> PAGE_SIZE_BITS);
}

/* Issue prefetches from active (high-accuracy) offsets */
static void issue_prefetches(Pref_Sandbox* sb, uns8 proc_id, Addr line_addr) {
  /* Iterate through all active offsets */
  for (uns i = 0; i < sb->num_offsets; i++) {
    Sandbox_Offset_State* state = &sb->offset_states[i];

    if (!state->active) {
      continue;  /* Skip inactive offsets */
    }

    /* Generate prefetch(es) based on degree */
    for (uns d = 0; d < PREF_SANDBOX_DEGREE; d++) {
      Addr pref_line_addr = line_addr + (state->offset * (d + 1));

      /* Check page boundary */
      if (!same_page(line_addr, pref_line_addr)) {
        break;
      }

      /* Issue prefetch to L2 cache */
      Flag success = pref_addto_ul1req_queue_set(
        proc_id,
        pref_line_addr,
        sb->hwp_info->id,
        PREF_SANDBOX_DISTANCE,
        0,  /* loadPC */
        0,  /* global_hist */
        FALSE  /* not bw_limited */
      );

      if (success) {
        sb->total_prefetches++;
      } else {
        break;  /* Queue full */
      }
    }
  }
}

/* Add sandboxed prefetches from all offsets */
static void sandbox_prefetch(Pref_Sandbox* sb, Addr line_addr) {
  /* All offsets make predictions into the sandbox (Bloom filter) */
  for (uns i = 0; i < sb->num_offsets; i++) {
    Sandbox_Offset_State* state = &sb->offset_states[i];

    /* Calculate prefetch address for this offset */
    for (uns d = 0; d < PREF_SANDBOX_DEGREE; d++) {
      Addr pref_line_addr = line_addr + (state->offset * (d + 1));

      /* Check page boundary */
      if (!same_page(line_addr, pref_line_addr)) {
        break;
      }

      /* Add to sandbox (Bloom filter) */
      bloom_insert(sb, pref_line_addr);
      sb->sandboxed_prefetches++;
    }
  }
}

/**************************************************************************************/
/* Prefetcher Interface Functions */

/* Initialize Sandbox prefetcher */
void pref_sandbox_init(HWP* hwp) {
  if (!PREF_SANDBOX_ON) {
    return;
  }

  /* Allocate per-core state */
  sandbox_hwp = (Pref_Sandbox*)calloc(NUM_CORES, sizeof(Pref_Sandbox));

  for (uns proc_id = 0; proc_id < NUM_CORES; proc_id++) {
    Pref_Sandbox* sb = &sandbox_hwp[proc_id];

    sb->hwp_info = hwp->hwp_info;

    /* Allocate Bloom filters */
    sb->bloom_filter1 = (Sandbox_Bloom_Entry*)calloc(
      PREF_SANDBOX_BLOOM_SIZE,
      sizeof(Sandbox_Bloom_Entry)
    );

    sb->bloom_filter2 = (Sandbox_Bloom_Entry*)calloc(
      PREF_SANDBOX_BLOOM_SIZE,
      sizeof(Sandbox_Bloom_Entry)
    );

    /* Allocate Recent Requests table */
    sb->recent_requests = (Sandbox_RR_Entry*)calloc(
      PREF_SANDBOX_RR_ENTRIES,
      sizeof(Sandbox_RR_Entry)
    );

    /* Initialize offset states */
    sb->num_offsets = MIN2(PREF_SANDBOX_NUM_OFFSETS, SANDBOX_MAX_OFFSETS);
    sb->offset_states = (Sandbox_Offset_State*)calloc(
      sb->num_offsets,
      sizeof(Sandbox_Offset_State)
    );

    /* Distribute offsets evenly between min and max */
    int offset_range = PREF_SANDBOX_MAX_OFFSET - PREF_SANDBOX_MIN_OFFSET + 1;
    int offset_step = MAX2(1, offset_range / sb->num_offsets);

    for (uns i = 0; i < sb->num_offsets; i++) {
      sb->offset_states[i].offset = PREF_SANDBOX_MIN_OFFSET + (i * offset_step);
      sb->offset_states[i].total_preds = 0;
      sb->offset_states[i].correct_preds = 0;
      sb->offset_states[i].accuracy = 0.0;
      sb->offset_states[i].active = FALSE;  /* Start inactive until proven */
    }

    /* Initialize evaluation window */
    sb->eval_window_accesses = 0;

    /* Initialize statistics */
    sb->total_prefetches = 0;
    sb->useful_prefetches = 0;
    sb->sandboxed_prefetches = 0;
  }

  /* Enable prefetcher */
  hwp->hwp_info->enabled = TRUE;
}

/* Handle L1 cache miss */
void pref_sandbox_ul1_miss(uns8 proc_id, Addr lineAddr, Addr loadPC,
                           uns32 global_hist) {
  if (!PREF_SANDBOX_ON || proc_id >= NUM_CORES) {
    return;
  }

  Pref_Sandbox* sb = &sandbox_hwp[proc_id];

  /* Evaluate all offsets against this demand access */
  evaluate_offsets(sb, lineAddr);

  /* Track this access in Recent Requests table */
  rr_insert(sb, lineAddr);

  /* All offsets add their predictions to sandbox */
  sandbox_prefetch(sb, lineAddr);

  /* Active (high-accuracy) offsets issue real prefetches */
  issue_prefetches(sb, proc_id, lineAddr);

  /* Update evaluation window */
  sb->eval_window_accesses++;
  if (sb->eval_window_accesses >= PREF_SANDBOX_EVAL_WINDOW) {
    reset_eval_window(sb);
  }
}

/* Handle L1 cache hit */
void pref_sandbox_ul1_hit(uns8 proc_id, Addr lineAddr, Addr loadPC,
                          uns32 global_hist) {
  if (!PREF_SANDBOX_ON || proc_id >= NUM_CORES) {
    return;
  }

  Pref_Sandbox* sb = &sandbox_hwp[proc_id];

  /* Evaluate offsets on hits as well */
  evaluate_offsets(sb, lineAddr);

  /* Track in Recent Requests */
  rr_insert(sb, lineAddr);

  /* Update evaluation window */
  sb->eval_window_accesses++;
  if (sb->eval_window_accesses >= PREF_SANDBOX_EVAL_WINDOW) {
    reset_eval_window(sb);
  }
}

/* Handle prefetch hit (useful prefetch) */
void pref_sandbox_ul1_pref_hit(uns8 proc_id, Addr lineAddr, Addr loadPC,
                               uns32 global_hist) {
  if (!PREF_SANDBOX_ON || proc_id >= NUM_CORES) {
    return;
  }

  Pref_Sandbox* sb = &sandbox_hwp[proc_id];
  sb->useful_prefetches++;

  /* Process like a regular hit */
  pref_sandbox_ul1_hit(proc_id, lineAddr, loadPC, global_hist);
}

/* Cleanup per-core state */
void pref_sandbox_per_core_done(uns proc_id) {
  if (!PREF_SANDBOX_ON || !sandbox_hwp) {
    return;
  }

  Pref_Sandbox* sb = &sandbox_hwp[proc_id];

  if (sb->bloom_filter1) {
    free(sb->bloom_filter1);
  }

  if (sb->bloom_filter2) {
    free(sb->bloom_filter2);
  }

  if (sb->recent_requests) {
    free(sb->recent_requests);
  }

  if (sb->offset_states) {
    free(sb->offset_states);
  }
}

/* Cleanup prefetcher */
void pref_sandbox_done(void) {
  if (!PREF_SANDBOX_ON || !sandbox_hwp) {
    return;
  }

  free(sandbox_hwp);
  sandbox_hwp = NULL;
}
