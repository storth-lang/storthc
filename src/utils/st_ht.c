#include <math.h>
#include <string.h>

#include "st_ht.h"

#define ST_MAX_LVL (sizeof(u32) * 8)
#define ST_MIN_LVL (sizeof(u32))

#define ST_TOMBSTONE ((ST_ht_generic_t *)1)
#define ST_DELTA 0.05
#define ST_MAX_LOAD 0.75

static u32 ST_build_levels_(u32 cap, ST_ht_level_t lvls[ST_MAX_LVL]) {
    u32 n = 0;
    u32 rem = cap;
    u32 start = 0;
    if (cap == 0)
        return 0;

    while (rem > 0 && n < ST_MAX_LVL - 1) {
        u32 size = rem - (rem / 2);
        lvls[n].start = start;
        lvls[n].size = size;
        lvls[n].used = 0;
        lvls[n].span = 0;

        start += size;
        rem -= size;

        n++;
        if (size <= ST_MAX_LVL || rem <= ST_MIN_LVL) {
            if (rem > 0) {
                lvls[n - 1].size += rem;
                rem = 0;
            }
            break;
        }
    }
    return n;
}

static void ST_ht_set_levels(ST_ht_t *ht) {
    ST_ht_level_t tmp[ST_MAX_LVL];
    u32 n = ST_build_levels_(ht->capacity, tmp);
    ht->levels = ST_arena_push(ht->arena, sizeof(*ht->levels) * (n ? n : 1));
    memcpy(ht->levels, tmp, sizeof(*ht->levels) * n);
    ht->nlevels = n;
}

void ST_ht_init(ST_arena_t *arena, ST_ht_t *ht, u32 init_cap) {
    ST_assert(ht != NULL);
    ST_assert(arena != NULL);

    u32 capacity = init_cap < 8 ? 8 : init_cap;
    ht->arena = arena;
    ht->slots = ST_arena_push_zeroed(arena, sizeof(*ht->slots) * capacity);
    ht->capacity = capacity;
    ht->count = 0;
    ht->tombs = 0;
    ST_ht_set_levels(ht);
}

static inline u64 ST_mix64(u64 x) {
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return x;
}

static u32 ST_hash_key(const ST_ht_generic_t *key) {
    const u8 *p = (const u8 *)key->tag;
    u32 len = key->size;
    u64 h = 0x9E3779B97F4A7C15ULL ^ ((u64)len * 0xff51afd7ed558ccdULL);
    while (len >= 8) {
        u64 w;
        memcpy(&w, p, 8);
        h = (h ^ w) * 0x9FB21C651E98DF25ULL;
        h ^= h >> 32;
        p += 8;
        len -= 8;
    }
    if (len) {
        u64 w = 0;
        memcpy(&w, p, len);
        h = (h ^ w) * 0x9FB21C651E98DF25ULL;
        h ^= h >> 32;
    }
    h = ST_mix64(h);
    return (u32)(h ^ (h >> 32));
}

static b8 ST_key_equal(const ST_ht_generic_t *key1, const ST_ht_generic_t *key2) {
    if (key1 == key2)
        return 1;
    if (key1->size != key2->size)
        return 0;
    if (key1->size == 0)
        return 1;
    return (memcmp(key1->tag, key2->tag, key1->size) == 0);
}

static inline u32 ST_probe_slot(u32 hash, u32 level, u32 probe, u32 level_size) {
    u64 x = ((u64)hash + (u64)(level + 1) * 0x9E3779B97F4A7C15ULL +
             (u64)(probe + 1) * 0xC2B2AE3D27D4EB4FULL) *
            0xD6E8FEB86659FD93ULL;
    x ^= x >> 32;
    x *= 0xD6E8FEB86659FD93ULL;
    return (u32)(((x >> 32) * (u64)level_size) >> 32);
}

static inline b8 ST_slot_free(const ST_ht_generic_t *key) {
    return key == NULL || key == ST_TOMBSTONE;
}

static u32 ST_probe_budget(f64 eps) {
    const f64 c = 4.0;
    f64 e = eps > 1e-9 ? eps : 1e-9;
    f64 log2_inv_eps = log2(1.0 / e);
    f64 log2_inv_delta = log2(1.0 / ST_DELTA);

    f64 f = c * (log2_inv_eps < log2_inv_delta ? log2_inv_eps : log2_inv_delta);
    if (f < 1.0)
        f = 1.0;

    return (u32)(f + 0.999);
}

static b8 ST_find_slot(ST_ht_t *ht, const ST_ht_generic_t *key, u32 hash, u32 *slot_out,
                       u32 *level_out) {
    for (u32 i = 0; i < ht->nlevels; i++) {
        ST_ht_level_t *lv = &ht->levels[i];
        u32 limit = lv->span < lv->size ? lv->span : lv->size;
        for (u32 j = 0; j < limit; j++) {
            u32 slot = lv->start + ST_probe_slot(hash, i, j, lv->size);
            ST_ht_slots_t *s = &ht->slots[slot];
            if (s->key == NULL)
                break;
            if (s->key == ST_TOMBSTONE)
                continue;
            if (s->hash == hash && ST_key_equal(s->key, key)) {
                *slot_out = slot;
                *level_out = i;
                return 1;
            }
        }
    }
    return 0;
}

static b8 ST_try_place(ST_ht_t *ht, u32 level_index, ST_ht_generic_t *key, u32 hash,
                       ST_ht_generic_t *vptr, ST_ht_generic_t value, u32 budget) {
    ST_ht_level_t *lv = &ht->levels[level_index];
    if (budget > lv->size)
        budget = lv->size;

    for (u32 i = 0; i < budget; i++) {
        u32 slot = lv->start + ST_probe_slot(hash, level_index, i, lv->size);
        ST_ht_slots_t *s = &ht->slots[slot];
        if (ST_slot_free(s->key)) {
            if (s->key == ST_TOMBSTONE)
                ht->tombs--;
            if (!vptr) {
                vptr = ST_arena_push(ht->arena, sizeof(*vptr));
                *vptr = value;
            }
            s->key = key;
            s->value = vptr;
            s->hash = hash;
            if (i + 1 > lv->span)
                lv->span = i + 1;
            lv->used++;
            ht->count++;
            return 1;
        }
    }
    return 0;
}

static inline f64 ST_level_eps(const ST_ht_level_t *lv) {
    return (f64)(lv->size - lv->used) / (f64)lv->size;
}

static b8 ST_ht_insert(ST_ht_t *ht, ST_ht_generic_t *key, u32 hash, ST_ht_generic_t *vptr,
                       ST_ht_generic_t value) {
    for (u32 i = 0; i < ht->nlevels; i++) {
        b8 has_next = (i + 1 < ht->nlevels);
        f64 eps1 = ST_level_eps(&ht->levels[i]);
        f64 eps2 = has_next ? ST_level_eps(&ht->levels[i + 1]) : 0.0;

        if (has_next && eps1 > ST_DELTA / 2.0 && eps2 > 0.25) {
            u32 budget = ST_probe_budget(eps1);
            if (ST_try_place(ht, i, key, hash, vptr, value, budget))
                return 1;
            if (ST_try_place(ht, i + 1, key, hash, vptr, value, ht->levels[i + 1].size))
                return 1;
        } else if (!has_next || eps1 <= ST_DELTA / 2.0) {
            if (has_next) {
                if (ST_try_place(ht, i + 1, key, hash, vptr, value, ht->levels[i + 1].size))
                    return 1;
            } else {
                if (ST_try_place(ht, i, key, hash, vptr, value, ht->levels[i].size))
                    return 1;
            }
        } else {
            if (ST_try_place(ht, i, key, hash, vptr, value, ht->levels[i].size))
                return 1;
        }
    }
    return 0;
}

static void ST_ht_rehash(ST_ht_t *ht, u32 new_cap) {
    u32 old_cap = ht->capacity;
    ST_ht_slots_t *old_slots = ht->slots;

    for (;;) {
        ht->slots = ST_arena_push_zeroed(ht->arena, sizeof(*ht->slots) * new_cap);
        ht->capacity = new_cap;
        ht->count = 0;
        ht->tombs = 0;
        ST_ht_set_levels(ht);

        b8 ok = 1;
        if (old_slots) {
            for (u32 i = 0; i < old_cap; i++) {
                ST_ht_slots_t *s = &old_slots[i];
                if (s->key == NULL || s->key == ST_TOMBSTONE)
                    continue;
                if (!ST_ht_insert(ht, s->key, s->hash, s->value, *s->value)) {
                    ok = 0;
                    break;
                }
            }
        }
        if (ok)
            return;
        new_cap *= 2;
    }
}

static void ST_ht_grow(ST_ht_t *ht) {
    ST_ht_rehash(ht, ht->capacity < 8 ? 8 : ht->capacity * 2);
}

void ST_ht_set(ST_ht_t *ht, ST_ht_generic_t *key, ST_ht_generic_t value) {
    ST_assert(ht != NULL && ht->arena != NULL && "ST_ht_init must be called before ST_ht_set");
    if (!key)
        return;

    u32 hash = ST_hash_key(key);
    u32 slot, level;
    if (ST_find_slot(ht, key, hash, &slot, &level)) {
        *ht->slots[slot].value = value;
        return;
    }
    if ((f64)(ht->count + ht->tombs + 1) > (f64)ht->capacity * ST_MAX_LOAD) {
        if ((f64)(ht->count + 1) > (f64)ht->capacity * ST_MAX_LOAD * 0.5)
            ST_ht_grow(ht);
        else
            ST_ht_rehash(ht, ht->capacity);
    }

    while (!ST_ht_insert(ht, key, hash, NULL, value))
        ST_ht_grow(ht);
}

ST_ht_generic_t ST_ht_get(ST_ht_t *ht, ST_ht_generic_t key) {
    ST_ht_generic_t not_found = {0};

    if (!ht || !ht->slots)
        return not_found;
    u32 slot, level;
    if (ST_find_slot(ht, &key, ST_hash_key(&key), &slot, &level))
        return *ht->slots[slot].value;

    return not_found;
}

ST_ht_generic_t ST_ht_delete(ST_ht_t *ht, ST_ht_generic_t key) {
    ST_ht_generic_t removed = {0};
    if (!ht || !ht->slots)
        return removed;
    u32 slot, level;
    if (ST_find_slot(ht, &key, ST_hash_key(&key), &slot, &level)) {
        removed = *ht->slots[slot].value;
        ht->slots[slot].key = ST_TOMBSTONE;
        ht->levels[level].used--;
        ht->count--;
        ht->tombs++;
    }

    return removed;
}
