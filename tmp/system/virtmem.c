/* virtmem.c - vmalloc, vfree */

#include <xinu.h>

static bool8 page_reserved(const byte *bitmap, uint32 page)
{
    return (bitmap[page / 8U] & (1U << (page % 8U))) != 0;
}

/* Find the first contiguous run of unreserved heap pages. */
static uint32 find_free_run(const byte *bitmap, uint32 npages)
{
    uint32 page;
    uint32 run = 0;

    for (page = 0; page < VHEAP_PAGE_COUNT; page++) {
        if (page_reserved(bitmap, page)) {
            run = 0;
        } else if (++run == npages) {
            return page + 1U - npages;
        }
    }
    return VHEAP_PAGE_COUNT;
}

/* Prepare the page tables before publishing the reservation. */
static status prepare_heap_tables(uint32 pdbr, uint32 first, uint32 npages)
{
    uint32 first_pde = ((XINU_PAGES) + first) / PT_ENTRIES;
    uint32 last_pde = ((XINU_PAGES) + first + npages - 1U) / PT_ENTRIES;
    byte created[PT_ENTRIES / 8U] = {0};
    uint32 previous_pdbr = paging_enter_system();
    pd_t *directory = (pd_t *)pdbr;
    uint32 index;
    uint32 frame;
    status result = OK;

    for (index = first_pde; index <= last_pde; index++) {
        if (directory[index].pd_pres) {
            continue;
        }

        frame = paging_alloc_pt_frame();
        if (frame == 0) {
            result = SYSERR;
            break;
        }

        directory[index].pd_base = frame >> PAGE_SHIFT;
        directory[index].pd_write = 1;
        directory[index].pd_pres = 1;
        created[index / 8U] |= 1U << (index % 8U);
    }

    if (result == SYSERR) {
        /* Give back only the tables created by this request. */
        while (index > first_pde) {
            index--;
            if (page_reserved(created, index)) {
                frame = (uint32)directory[index].pd_base << PAGE_SHIFT;
                memset(&directory[index], 0, sizeof(pd_t));
                if (paging_free_pt_frame(frame) == SYSERR) {
                    panic("Could not roll back a heap page table");
                }
            }
        }
    }

    paging_leave_system(previous_pdbr);
    return result;
}

char *vmalloc(uint32 nbytes)
{
    intmask mask = disable();
    struct procent *prptr = &proctab[currpid];
    byte *bitmap = prptr->prvheap_bitmap;
    uint32 npages, first, page;

    if (bitmap == NULL || nbytes == 0) {
        restore(mask);
        return (char *)SYSERR;
    }

    npages = 1U + (nbytes - 1U) / PAGE_SIZE;
    if (npages > VHEAP_PAGE_COUNT) {
        restore(mask);
        return (char *)SYSERR;
    }

    first = find_free_run(bitmap, npages);
    if (first == VHEAP_PAGE_COUNT ||
        prepare_heap_tables(prptr->prpdbr, first, npages) == SYSERR) {
        restore(mask);
        return (char *)SYSERR;
    }

    /* The fault handler assigns physical frames when these pages are touched. */
    for (page = first; page < first + npages; page++) {
        bitmap[page / 8U] |= 1U << (page % 8U);
    }

    restore(mask);
    return (char *)(VHEAP_BASE + first * PAGE_SIZE);
}

syscall vfree(char *ptr, uint32 nbytes)
{
    intmask mask = disable();
    byte *bitmap = proctab[currpid].prvheap_bitmap;
    uint32 address = (uint32)ptr;
    uint32 npages, first, page;

    if (bitmap == NULL || nbytes == 0 || address < VHEAP_BASE ||
        (address & (PAGE_SIZE - 1U)) != 0) {
        restore(mask);
        return SYSERR;
    }

    first = (address - VHEAP_BASE) / PAGE_SIZE;
    npages = 1U + (nbytes - 1U) / PAGE_SIZE;
    if (first >= VHEAP_PAGE_COUNT || npages > VHEAP_PAGE_COUNT - first) {
        restore(mask);
        return SYSERR;
    }

    /* Check the whole range before releasing any mappings. */
    for (page = first; page < first + npages; page++) {
        if (!page_reserved(bitmap, page)) {
            restore(mask);
            return SYSERR;
        }
    }

    if (paging_release_heap_pages(currpid, first, npages) == SYSERR) {
        restore(mask);
        return SYSERR;
    }
    for (page = first; page < first + npages; page++) {
        bitmap[page / 8U] &= ~(1U << (page % 8U));
    }

    restore(mask);
    return OK;
}
