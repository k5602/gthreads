/*
 * Schedule Fuzzing Module
 *
 * Deterministic xorshift128+ PRNG (seeded via SplitMix64) for controlled
 * schedule perturbation.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "runtime_state.h"

#define GTH_FUZZ_DEFAULT_PERTURBATION_RATE 10U
#define GTH_FUZZ_WARMUP_DECISIONS 5U

static uint64_t gth_splitmix64(uint64_t *x)
{
    uint64_t z = (*x += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

static void gth_fuzz_seed(gth_fuzz_state_t *fuzz, uint64_t seed)
{
    uint64_t s = seed;
    fuzz->state[0] = gth_splitmix64(&s);
    fuzz->state[1] = gth_splitmix64(&s);
    if (fuzz->state[0] == 0ULL && fuzz->state[1] == 0ULL)
    {
        fuzz->state[0] = 0x9E3779B97F4A7C15ULL;
    }
}

/* Standard Vigna xorshift128+ */
static uint64_t gth_fuzz_xorshift128plus(gth_fuzz_state_t *fuzz)
{
    uint64_t s1 = fuzz->state[0];
    const uint64_t s0 = fuzz->state[1];
    fuzz->state[0] = s0;
    s1 ^= s1 << 23;
    fuzz->state[1] = s1 ^ s0 ^ (s1 >> 18) ^ (s0 >> 5);
    return fuzz->state[1] + s0;
}

gth_status_t gth_fuzz_init(uint64_t seed)
{
    gth_runtime_state_t *state = gth_runtime_state();

    if (!state->initialized)
    {
        return GTH_ESTATE;
    }

    if (state->fuzz != NULL)
    {
        return GTH_ESTATE;
    }

    state->fuzz = (gth_fuzz_state_t *)malloc(sizeof(gth_fuzz_state_t));
    if (state->fuzz == NULL)
    {
        return GTH_ENOMEM;
    }

    state->fuzz->seed = seed;
    state->fuzz->decision_count = 0U;
    state->fuzz->perturbation_rate = GTH_FUZZ_DEFAULT_PERTURBATION_RATE;
    gth_fuzz_seed(state->fuzz, seed);

    return GTH_OK;
}

void gth_fuzz_cleanup(void)
{
    gth_runtime_state_t *state = gth_runtime_state();

    if (state == NULL || state->fuzz == NULL)
    {
        return;
    }

    free(state->fuzz);
    state->fuzz = NULL;
}

uint64_t gth_fuzz_random(void)
{
    gth_runtime_state_t *state = gth_runtime_state();

    if (state == NULL || state->fuzz == NULL)
    {
        return 0U;
    }

    return gth_fuzz_xorshift128plus(state->fuzz);
}

/* Unbiased random value in [0, max) via rejection sampling. */
static uint64_t gth_fuzz_random_range(gth_fuzz_state_t *fuzz, uint64_t max)
{
    if (fuzz == NULL || max <= 1U)
    {
        return 0U;
    }

    uint64_t mask = max - 1U;
    mask |= mask >> 1;
    mask |= mask >> 2;
    mask |= mask >> 4;
    mask |= mask >> 8;
    mask |= mask >> 16;
    mask |= mask >> 32;

    uint64_t result;
    do
    {
        result = gth_fuzz_xorshift128plus(fuzz) & mask;
    } while (result >= max);

    return result;
}

int gth_fuzz_should_perturb(void)
{
    gth_runtime_state_t *state = gth_runtime_state();

    if (state == NULL || state->fuzz == NULL)
    {
        return 0;
    }

    gth_fuzz_state_t *fuzz = state->fuzz;
    fuzz->decision_count += 1U;

    if (fuzz->decision_count <= GTH_FUZZ_WARMUP_DECISIONS || fuzz->perturbation_rate == 0U)
    {
        return 0;
    }

    return gth_fuzz_random_range(fuzz, 100U) < fuzz->perturbation_rate;
}

static size_t gth_fuzz_count_ready_threads(gth_runtime_state_t *state)
{
    size_t count = 0U;

    for (size_t i = 0; i < GTH_MAX_THREADS; ++i)
    {
        if (state->threads[i].state == GTH_THREAD_READY)
        {
            count += 1U;
        }
    }

    return count;
}

static gth_thread_record_t *gth_fuzz_pick_alternative(gth_runtime_state_t *state,
                                                      gth_thread_record_t *exclude)
{
    size_t ready_count = gth_fuzz_count_ready_threads(state);

    if (ready_count <= 1U)
    {
        return exclude;
    }

    size_t target_idx = (size_t)gth_fuzz_random_range(state->fuzz, (uint64_t)(ready_count - 1U));
    size_t current_idx = 0U;

    for (size_t i = 0; i < GTH_MAX_THREADS; ++i)
    {
        if (state->threads[i].state != GTH_THREAD_READY || &state->threads[i] == exclude)
        {
            continue;
        }

        if (current_idx == target_idx)
        {
            return &state->threads[i];
        }

        current_idx += 1U;
    }

    return exclude;
}

gth_status_t gth_fuzz_get_stats(gth_fuzz_stats_t *out_stats)
{
    gth_runtime_state_t *state = gth_runtime_state();

    if (out_stats == NULL)
    {
        return GTH_EINVAL;
    }

    if (state == NULL || !state->initialized || state->fuzz == NULL)
    {
        return GTH_ESTATE;
    }

    out_stats->decision_count = state->fuzz->decision_count;
    out_stats->perturbation_rate = state->fuzz->perturbation_rate;
    return GTH_OK;
}

gth_status_t gth_fuzz_set_rate(uint32_t rate)
{
    gth_runtime_state_t *state = gth_runtime_state();

    if (state == NULL || !state->initialized || state->fuzz == NULL)
    {
        return GTH_ESTATE;
    }

    if (rate > 100U)
    {
        return GTH_EINVAL;
    }

    state->fuzz->perturbation_rate = rate;
    return GTH_OK;
}

gth_thread_record_t *gth_fuzz_pick_thread(gth_runtime_state_t *state,
                                          gth_thread_record_t *normal_choice)
{
    if (state == NULL || normal_choice == NULL)
    {
        return NULL;
    }

    if (state->fuzz == NULL || !gth_fuzz_should_perturb())
    {
        return normal_choice;
    }

    return gth_fuzz_pick_alternative(state, normal_choice);
}
