#ifndef CR_ARB_INVENTORY_H
#define CR_ARB_INVENTORY_H

#include "config.h"
#include "shared.h"

namespace cr_arb {

// Slot convention in cr::Inventory::slots[]:
//   -1                       = empty cell
//   0..cr::config::kWeaponCount-1 = weapon id; a weapon of size N occupies
//                                   N contiguous cells, all marked with the
//                                   same id.
//
// All helpers operate on a Inventory that the caller has already locked.
// (Per-Inventory mutex lives at gs->players[i].inventory.mtx; arbiter is
// the sole mutator, but HIP/ASP read the inventory under that mutex too.)

inline int weapon_slot_size(int weapon_id) {
    if (weapon_id < 0 || weapon_id >= cr::config::kWeaponCount) return 0;
    return cr::config::kWeapons[weapon_id].slot_size;
}

inline int alloc_first_fit(const int* slots, int cap, int size) {
    int run = 0;
    for (int i = 0; i < cap; ++i) {
        if (slots[i] == -1) {
            ++run;
            if (run >= size) return i - size + 1;
        } else {
            run = 0;
        }
    }
    return -1;
}

inline void place_weapon(int* slots, int start, int weapon_id) {
    int size = weapon_slot_size(weapon_id);
    for (int i = 0; i < size; ++i) slots[start + i] = weapon_id;
}

inline void free_weapon(int* slots, int start) {
    int wid = slots[start];
    if (wid < 0) return;
    int size = weapon_slot_size(wid);
    for (int i = 0; i < size; ++i) slots[start + i] = -1;
}

inline int find_leftmost_weapon(const int* slots, int cap) {
    for (int i = 0; i < cap; ++i) {
        if (slots[i] >= 0) return i;
    }
    return -1;
}

// Try to place weapon_id in inventory. On out-of-space, evict the
// leftmost weapon to long-term storage and retry. Returns the starting
// slot index, or -1 if even an empty inventory wouldn't fit (size too
// large) or long-term storage is full.
inline int allocate_or_swap(cr::Inventory* inv, int weapon_id) {
    int size = weapon_slot_size(weapon_id);
    if (size <= 0 || size > cr::config::kInventorySlots) return -1;

    for (;;) {
        int idx = alloc_first_fit(inv->slots,
                                  cr::config::kInventorySlots, size);
        if (idx >= 0) {
            place_weapon(inv->slots, idx, weapon_id);
            return idx;
        }
        int leftmost = find_leftmost_weapon(inv->slots,
                                            cr::config::kInventorySlots);
        if (leftmost < 0) return -1;  // weapon too big for empty inv

        if (inv->long_term_count >= cr::config::kLongTermSlots) return -1;
        int evicted = inv->slots[leftmost];
        inv->long_term[inv->long_term_count++] = evicted;
        free_weapon(inv->slots, leftmost);
    }
}

// Pull weapon at long_term[lt_idx] back into primary inventory.
// Compacts long_term[] on success. Returns the new primary slot index,
// or -1 on failure (lt_idx invalid or no room even after eviction).
inline int swap_in_from_long_term(cr::Inventory* inv, int lt_idx) {
    if (lt_idx < 0 || lt_idx >= inv->long_term_count) return -1;
    int wid = inv->long_term[lt_idx];

    // Compact long_term[] by removing lt_idx
    for (int i = lt_idx; i < inv->long_term_count - 1; ++i) {
        inv->long_term[i] = inv->long_term[i + 1];
    }
    inv->long_term_count--;

    int slot = allocate_or_swap(inv, wid);
    if (slot < 0) {
        // Roll back: re-append to long-term so the player doesn't lose it.
        if (inv->long_term_count < cr::config::kLongTermSlots) {
            inv->long_term[inv->long_term_count++] = wid;
        }
        return -1;
    }
    return slot;
}

// Initialize an Inventory POD: all primary slots empty, long-term empty.
// Caller must already hold inv->mtx (or own the memory exclusively).
inline void inventory_init(cr::Inventory* inv) {
    for (int i = 0; i < cr::config::kInventorySlots; ++i) inv->slots[i] = -1;
    for (int i = 0; i < cr::config::kLongTermSlots;  ++i) inv->long_term[i] = -1;
    inv->long_term_count = 0;
}

}  // namespace cr_arb

#endif
