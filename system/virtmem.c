#include <xinu.h>

#define SYS_PDBR (XINU_PAGES * PAGE_SIZE)

// Page Table/Directory flag masking (top-bottom -> right-left)
uint32 mask_avail     = ((1 << 3) - 1) << 9;
uint32 mask_base      = 0xFFFFFFFF << 12;

// Page index masking (top-bottom -> right-left)
uint32 mask_offset    = (1 << 12) - 1;
uint32 mask_pte_idx   = ((1 << 10) - 1) << 12;
uint32 mask_pde_idx   = ((1 << 10) - 1) << 22;

char* vmalloc(uint32 nbytes){
    pd_t *pd, *pde;
    pt_t *pt_fm, *pte;
    int pde_idx, pte_idx;
    char* alloc_head;
    uint32 page_count = (nbytes + PAGE_SIZE - 1) / PAGE_SIZE;

    /* Search resuable PDE frames */
    pd = (pd_t*)proctab[currpid].prpdbr;
    for(pde_idx = 0; pde_idx < MAX_PT_SIZE; pde_idx++){ 
        pde = pd + pde_idx;
        if(pde->pd_avail == 1 && pde->pd_pres == 1){
            pt_fm = (pde->pd_base << 12);
            for(pte_idx = 0; pte_idx < MAX_PT_SIZE; pte_idx++){
                pte = (pt_t*)(pt_fm + pte_idx);
                if(pte->pd_avail != 1){
                    if(page_count == page_count){ 
                        alloc_head = (pde & mask_pde_idx) + (pte & mask_pte_idx);
                    }
                    pte->pd_avail = 1;
                    pte->pd_write = 1;
                    pte->pd_pres = 0;
                    page_count--;
                    break;
                }
            }
        }
        if(page_count == 0){
            break;
        }
    }

    /* If not enough resuable PDEs available, make new ones */
    if(page_count > 0){ 
        for(pde_idx = 0; pde_idx < MAX_PT_SIZE; pde_idx++){
            pde = pd + pde_idx;
            if(pde->pd_avail != 1){ // PDE frame doesn't exist and is not used 
                pde->pd_base = paging_alloc_pt_frame() >> 12;
                pde->pd_avail = 1;
                pde->pd_write = 1;
                pde->pd_pres = 1;
                pt_fm = (pde->pd_base << 12);
                for(pte_idx = 0; pte_idx < MAX_PT_SIZE; pte_idx++){
                    pte = (pt_t*)(pt_fm + pte_idx);
                    if(pte->pd_avail != 1){
                        if(page_count == page_count){ 
                            alloc_head = (pde & mask_pde_idx) + (pte & mask_pte_idx);
                        }
                        pte->pd_avail = 1;
                        pte->pd_write = 1;
                        pte->pd_pres = 0;
                        page_count--;
                        break;
                    }
                }
            }
            if(page_count == 0){
                break;
            }
        }
    }

    return alloc_head;
}

syscall vfree(char* ptr, uint32 nbytes){
    pd_t *pd;
    pt_t *pt_fm, *pte;
    uint32 pde_idx, pte_idx, vpn;
    uint32 curr_pde = 0xFFFFFFFF;
    uint32 first = (uint32)ptr >> 12;
    uint32 last = first + ((nbytes + 3) / 4);

    for(vpn = first; vpn < last; vpn++){
        uint32 pde_idx = vpn >> 10;
        if(pde_idx != curr_pde){
            curr_pde = pde_idx;
            pt_fm = (pt_t*)(pd[pde_idx].pd_base << 12);
        }
        pt_t* pte = &pt_fm[vpn & mask_pte_idx];
        pte->avail = 0;
        if(pte->pt_pres){
            dealloc_ffs_block(pte->pt_base);
        }
        memset(pte, 0, sizeof(*pte));
    }

    return OK;
}

/* ######### HELPERS ######### */

static syscall dealloc_ffs_block(uint32 pfn){
    intmask mask = disable();
    uint32 addr = pfn << 12;

    if(addr < (uint32)ffs_owner || addr >= (uint32)ffs_owner + MAX_FFS_SIZE * PAGE_SIZE){
        restore(mask);
        return SYSERR;
    }

    uint32 idx = (addr - (uint32)ffs_owner) / PAGE_SIZE;

    if(ffs_owner[idx] != currpid){
        restore(mask);
        return SYSERR;
    }

    ffs_owner[idx] = 0;
    restore(mask);
    return OK;
}

static void set_pde(
        pd_t* pde,
        uint32 pfn, 
        uint32 valid, 
        uint32 global, 
        uint32 fmb,
        uint32 acc, 
        uint32 pcd, 
        uint32 pwt, 
        uint32 user, 
        uint32 write, 
        uint32 pres
        ){
    pde->pd_base = pfn;
    pde->pd_avail = valid;
    pde->pd_global = global;
    pde->pd_fmb = fmb;
    pde->pd_mbz = 0;
    pde->pd_acc = acc;
    pde->pd_pcd = pcd;
    pde->pd_pwt = pwt;
    pde->pd_user = user;
    pde->pd_write = write;
    pde->pd_pres = pres;
}

static void set_pte(
        pt_t* pte, 
        uint32 pfn, 
        uint32 valid, 
        uint32 global, 
        uint32 dirty, 
        uint32 acc, 
        uint32 pcd, 
        uint32 pwt, 
        uint32 user, 
        uint32 write, 
        uint32 pres
        ){
    pte->pt_base = pfn;
    pte->pt_avail = valid;
    pte->pt_global = global;
    pte->pt_mbz = 0;
    pte->pt_dirty = dirty;
    pte->pt_acc = acc;
    pte->pt_pcd = pcd;
    pte->pt_pwt = pwt;
    pte->pt_user = user;
    pte->pt_write = write;
    pte->pt_pres = pres;
}

//static virt_addr_t set_virt_addr(uint32 address){
//    virt_addr_t vaddr = {0};
//    vaddr.pg_offset = address & mask_offset;
//    vaddr.pt_offset = address & mask_pte_idx;
//    vaddr.pd_offset = address & mask_pde_idx;
//
//    return vaddr;
//}
//
//static phy_addr_t set_phy_addr(uint32 address){
//    phy_addr_t phaddr = {0};
//    phaddr.fm_offset = address & mask_offset;
//    phaddr.fm_num    = (address & mask_pte_idx) + (address & mask_pde_idx);
//
//    return phaddr;
//}

syscall sys_pt_init(){
    pd_t* pd = (pd_t*)SYS_PDBR; // Page Directory base
    pt_t* pt; // Page Table base
    uint32 tot_pde = XINU_PAGES / MAX_PT_SIZE; 
    int i, pte_idx; // Loop iterators: i for iterating thorugh PDEs, pte_idx for iterating through PTEs
    int k = 0;
    memset(pd, 0, PAGE_SIZE);

    for(i = 0; i < tot_pde; i++){
        pt = (pt_t*)(SYS_PDBR + PAGE_SIZE * (i + 1));
        memset(pt, 0, PAGE_SIZE);
        set_pde(pd + i, (uint32)pt >> 12, 1, 0, 0, 0, 0, 0, 0, 1, 1);
        for(pte_idx = 0; pte_idx < MAX_PT_SIZE; pte_idx++){
            set_pte(pt + pte_idx, k++, 1, 0, 0, 0, 0, 0, 0, 1, 1);
        }
    }

    write_cr3(SYS_PDBR);

    return OK;
}
