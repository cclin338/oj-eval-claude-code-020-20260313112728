#include "buddy.h"
#define NULL ((void *)0)

#define MAXRANK 16
#define PAGE_SIZE 4096
#define MAX_PAGES 65536

// Free list structure - doubly linked for O(1) removal
typedef struct free_block {
    struct free_block *next;
    struct free_block *prev;
} free_block_t;

// Global state
static void *base_addr = NULL;
static int total_pages = 0;
static free_block_t *free_lists[MAXRANK + 1]; // free_lists[1] to free_lists[16]
static int allocated_ranks[MAX_PAGES]; // Track allocated pages and their ranks
static int free_ranks[MAX_PAGES]; // Track free pages and their maximum rank
static free_block_t *block_pointers[MAX_PAGES]; // Direct pointer to free block for O(1) removal

// Helper: Get the size in pages for a given rank
static inline int rank_to_pages(int rank) {
    return 1 << (rank - 1);
}

// Helper: Get the page index from address
static inline int addr_to_page_idx(void *p) {
    return ((char*)p - (char*)base_addr) / PAGE_SIZE;
}

// Helper: Get address from page index
static inline void* page_idx_to_addr(int idx) {
    return (char*)base_addr + idx * PAGE_SIZE;
}

// Helper: Check if address is valid
static inline int is_valid_addr(void *p) {
    if (p < base_addr) return 0;
    long offset = (char*)p - (char*)base_addr;
    if (offset < 0 || offset >= (long)total_pages * PAGE_SIZE) return 0;
    if (offset % PAGE_SIZE != 0) return 0;
    return 1;
}

// Helper: Get buddy page index
static inline int get_buddy_idx(int page_idx, int rank) {
    int pages = rank_to_pages(rank);
    return page_idx ^ pages;
}

// Helper: Mark pages as free with a specific rank
static inline void mark_free_pages(int page_idx, int rank, free_block_t *block) {
    int pages = rank_to_pages(rank);
    int i;
    for (i = 0; i < pages; i++) {
        free_ranks[page_idx + i] = rank;
        block_pointers[page_idx + i] = block;
    }
}

// Helper: Clear free pages mark
static inline void clear_free_pages(int page_idx, int rank) {
    int pages = rank_to_pages(rank);
    int i;
    for (i = 0; i < pages; i++) {
        free_ranks[page_idx + i] = 0;
        block_pointers[page_idx + i] = NULL;
    }
}

// Helper: Mark pages as allocated with a specific rank
static inline void mark_allocated_pages(int page_idx, int rank) {
    allocated_ranks[page_idx] = rank;
}

// Helper: Clear allocated mark
static inline void clear_allocated_pages(int page_idx) {
    allocated_ranks[page_idx] = 0;
}

// Helper: Add to doubly-linked free list
static inline void add_to_free_list(int rank, int page_idx, void *p) {
    free_block_t *block = (free_block_t*)p;
    block->next = free_lists[rank];
    block->prev = NULL;
    if (free_lists[rank]) {
        free_lists[rank]->prev = block;
    }
    free_lists[rank] = block;
    mark_free_pages(page_idx, rank, block);
}

// Helper: Remove from doubly-linked free list - O(1)
static inline void remove_from_free_list(int rank, int page_idx, free_block_t *block) {
    if (block->prev) {
        block->prev->next = block->next;
    } else {
        free_lists[rank] = block->next;
    }
    if (block->next) {
        block->next->prev = block->prev;
    }
    clear_free_pages(page_idx, rank);
}

int init_page(void *p, int pgcount) {
    int i;
    base_addr = p;
    total_pages = pgcount;

    // Initialize free lists
    for (i = 0; i <= MAXRANK; i++) {
        free_lists[i] = NULL;
    }

    // Initialize tracking arrays
    for (i = 0; i < MAX_PAGES; i++) {
        allocated_ranks[i] = 0;
        free_ranks[i] = 0;
        block_pointers[i] = NULL;
    }

    // Find the maximum rank that fits
    int max_rank = 1;
    while (max_rank <= MAXRANK && rank_to_pages(max_rank) <= pgcount) {
        max_rank++;
    }
    max_rank--;

    // Add blocks to free lists starting from largest
    int remaining = pgcount;
    int current_page = 0;

    while (remaining > 0 && max_rank >= 1) {
        int pages_needed = rank_to_pages(max_rank);
        if (pages_needed <= remaining) {
            void *block = page_idx_to_addr(current_page);
            add_to_free_list(max_rank, current_page, block);
            current_page += pages_needed;
            remaining -= pages_needed;
        } else {
            max_rank--;
        }
    }

    return OK;
}

void *alloc_pages(int rank) {
    // Check if rank is valid
    if (rank < 1 || rank > MAXRANK) {
        return ERR_PTR(-EINVAL);
    }

    // Find the smallest available rank >= requested rank
    int avail_rank = rank;
    while (avail_rank <= MAXRANK && free_lists[avail_rank] == NULL) {
        avail_rank++;
    }

    // No space available
    if (avail_rank > MAXRANK) {
        return ERR_PTR(-ENOSPC);
    }

    // Take a block from the free list
    free_block_t *block = free_lists[avail_rank];
    int page_idx = addr_to_page_idx(block);
    remove_from_free_list(avail_rank, page_idx, block);

    // Split the block if needed
    while (avail_rank > rank) {
        avail_rank--;
        int pages = rank_to_pages(avail_rank);
        int buddy_idx = page_idx + pages;
        void *buddy = page_idx_to_addr(buddy_idx);
        add_to_free_list(avail_rank, buddy_idx, buddy);
    }

    // Mark as allocated
    mark_allocated_pages(page_idx, rank);

    return block;
}

int return_pages(void *p) {
    // Check if address is valid
    if (!is_valid_addr(p)) {
        return -EINVAL;
    }

    int page_idx = addr_to_page_idx(p);
    int rank = allocated_ranks[page_idx];

    // Check if page was allocated
    if (rank == 0) {
        return -EINVAL;
    }

    // Clear allocated mark
    clear_allocated_pages(page_idx);

    // Try to merge with buddy
    while (rank < MAXRANK) {
        int buddy_idx = get_buddy_idx(page_idx, rank);

        // Check if buddy is valid
        if (buddy_idx < 0 || buddy_idx >= total_pages) break;

        // Check if buddy is free and of the same rank
        if (allocated_ranks[buddy_idx] != 0) break;
        if (free_ranks[buddy_idx] != rank) break;

        // Get buddy block pointer - O(1) lookup
        free_block_t *buddy_block = block_pointers[buddy_idx];
        if (!buddy_block) break;

        // Remove buddy from free list - O(1) operation
        remove_from_free_list(rank, buddy_idx, buddy_block);

        // Merge: use the lower address
        if (buddy_idx < page_idx) {
            page_idx = buddy_idx;
            p = page_idx_to_addr(buddy_idx);
        }
        rank++;
    }

    // Add the merged block to free list
    add_to_free_list(rank, page_idx, p);

    return OK;
}

int query_ranks(void *p) {
    // Check if address is valid
    if (!is_valid_addr(p)) {
        return -EINVAL;
    }

    int page_idx = addr_to_page_idx(p);

    // If allocated, return its rank
    if (allocated_ranks[page_idx] > 0) {
        return allocated_ranks[page_idx];
    }

    // If not allocated, return the free rank
    return free_ranks[page_idx];
}

int query_page_counts(int rank) {
    // Check if rank is valid
    if (rank < 1 || rank > MAXRANK) {
        return -EINVAL;
    }

    // Count blocks in the free list
    int count = 0;
    free_block_t *curr = free_lists[rank];
    while (curr) {
        count++;
        curr = curr->next;
    }

    return count;
}
