#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef bool (*patch_excluded_fn)(uint16_t patch);

typedef struct {
    const uint16_t   *list;
    uint16_t          count;
    uint16_t          full_max;
    patch_excluded_fn excluded;
} patch_domain_t;

static inline bool patch_domain_is_full_range(const patch_domain_t *domain)
{
    return domain->list == NULL;
}

static inline int patch_domain_size(const patch_domain_t *domain)
{
    return patch_domain_is_full_range(domain) ? domain->full_max + 1 : domain->count;
}

static inline uint16_t patch_domain_at(const patch_domain_t *domain, int index)
{
    return patch_domain_is_full_range(domain) ? (uint16_t)index : domain->list[index];
}

static inline int patch_domain_index_or_first(const patch_domain_t *domain, uint16_t patch)
{
    if (patch_domain_is_full_range(domain)) {
        return patch <= domain->full_max ? patch : 0;
    }
    for (int i = 0; i < domain->count; i++) {
        if (domain->list[i] == patch) return i;
    }
    return 0;
}

static inline bool patch_domain_allows(const patch_domain_t *domain, uint16_t patch)
{
    return domain->excluded == NULL || !domain->excluded(patch);
}

static inline uint16_t patch_domain_step(const patch_domain_t *domain,
                                         uint16_t current, int direction)
{
    const int step = direction > 0 ? 1 : -1;
    const int size = patch_domain_size(domain);
    int index = patch_domain_index_or_first(domain, current);

    for (int tried = 0; tried < size; tried++) {
        index = (index + step + size) % size;
        const uint16_t candidate = patch_domain_at(domain, index);
        if (patch_domain_allows(domain, candidate)) return candidate;
    }
    return current;
}
