/* Standalone movie example startup and exclusive decode workspace. */
static uint32_t startup_ccr, startup_mcr, startup_bcr1;
enum address_route { ADDRESS_UNSUPPORTED, ADDRESS_PHYSICAL, ADDRESS_TRANSLATED };
static enum address_route oix_route;
/* MCR.SZ=00 is the 64-bit SDRAM bus; AMXEXT is immaterial for AMX2/3/4.
   Read the controller configuration, never infer it from installed RAM size. */
static enum address_route select_address_route(uint32_t mcr) {
    if((mcr >> 7) & 3u) return ADDRESS_UNSUPPORTED;
    switch((mcr >> 3) & 7u) {
        case 2: case 4: return ADDRESS_PHYSICAL;
        case 3: return ADDRESS_TRANSLATED;
        default: return ADDRESS_UNSUPPORTED;
    }
}
/* Size validates the controller profile after AMX selects the route. */
static bool address_profile_supported(uint32_t bcr1, uint32_t mcr, size_t ram) {
    unsigned dram_type = (bcr1 >> 2) & 7u;
    if(dram_type != 2 && dram_type != 3) return false;
    if(select_address_route(mcr) == ADDRESS_UNSUPPORTED) return false;
    if(ram != 0x01000000u && ram != 0x02000000u) return false;
    return ((mcr >> 3) & 7u) != 4 || ram == 0x01000000u;
}
static bool oix_owned, workspace_live;
static int oix_admission;
static void media_mmu_start(void) {
    /* Fresh standalone launch only; not a foreign/inherited MMU owner. */
    bool fresh = !mmu_enabled() && !mmu_cxt_current;
    startup_mcr = *(volatile uint32_t *)0xff800014;
    startup_bcr1 = *(volatile uint32_t *)0xff800000;
    oix_route = select_address_route(startup_mcr);
    if(((startup_bcr1 >> 2) & 7u) != 2 && ((startup_bcr1 >> 2) & 7u) != 3)
        oix_route = ADDRESS_UNSUPPORTED;
    arch_init_mmu();
    startup_ccr = *(volatile uint32_t *)0xff00001c;
    if(oix_route == ADDRESS_UNSUPPORTED || !fresh || !mmu_enabled() || mmu_cxt_current ||
       (*(volatile uint32_t *)0xff000000 & 255) ||
       (startup_ccr & (CCR_ORA | CCR_OIX)) || !(startup_ccr & CCR_OCE)) {
        oix_admission = -1; return;
    }
    /* Before KOS threads/peripherals start; loader must already be quiescent. */
    cache_write_ccr(CCR_OIX, CCR_OIX);
    oix_owned = true;
    oix_admission = 1;
}
static void media_mmu_stop(void) {
    /* Normal KOS shutdown reaches here after device/thread retirement. */
    if(workspace_live) for(;;) {} /* Never force release of a live borrower. */
    arch_shutdown_mmu();
    if(oix_owned) cache_write_ccr(CCR_OIX, startup_ccr & CCR_OIX);
}
static void media_early(void) {
    /* This executes before BSS clearing: initialized pointer assignments only. */
    arch_init_mmu_weak = media_mmu_start;
    arch_shutdown_mmu_weak = media_mmu_stop;
}
KOS_INIT_EARLY(media_early);
struct mapped_workspace { void *backing, *view; size_t bytes; mmucontext_t *context; };
static int workspace_release(struct mapped_workspace *w) {
    int result = 0;
    if(w->context) {
        if(w->view && mmu_page_unmap_ex(w->context,
                (uintptr_t)w->view >> PAGESIZE_BITS, w->bytes >> PAGESIZE_BITS)) result = -1;
        /* Destructor also retires any remaining mapping after an unmap failure.
           Sole table owner; no decoder/callback may still be active here. */
        mmu_context_destroy(w->context);
        w->context = NULL;
    }
    /* The direct A25 view must retire dirty lines before its canonical
       allocation can return to the heap. No borrower survives this point. */
    else if(w->view) {
        for(size_t off = 0; off < w->bytes; off += 16384) {
            size_t span = w->bytes - off;
            if(span > 16384) span = 16384;
            dcache_purge_range((uintptr_t)w->view + off, span);
        }
    }
    w->view = NULL;
    workspace_live = false;
    free(w->backing); w->backing = NULL;
    return result;
}
static int workspace_acquire(struct mapped_workspace *w, size_t needed, size_t alignment) {
    uintptr_t va = 0x0e000000u; /* Reserved P0 range on the translated route. */
    if(oix_admission != 1 || !oix_owned || !mmu_enabled() || mmu_cxt_current ||
       (*(volatile uint32_t *)0xff000000 & 255) ||
       (*(volatile uint32_t *)0xff00001c & (CCR_OIX | CCR_ORA)) != CCR_OIX ||
       needed > SIZE_MAX - (PAGESIZE - 1)) return -1;
    w->bytes = (needed + PAGESIZE - 1) & ~(size_t)(PAGESIZE - 1);
    if(w->bytes > 0x01000000u || va % alignment) return -1;
    w->backing = aligned_alloc(PAGESIZE, w->bytes);
    if(!w->backing) return -1;
    uintptr_t address = (uintptr_t)w->backing;
    uintptr_t pa = address & MEM_AREA_CACHE_MASK;
    if((address & ~MEM_AREA_CACHE_MASK) != MEM_AREA_P1_BASE ||
       pa < 0x0c000000u || pa >= 0x0c000000u + HW_MEMSIZE ||
       w->bytes > 0x0c000000u + HW_MEMSIZE - pa || (pa & 0x02000000u)) goto fail;
    memset(w->backing, 0, w->bytes);
    ((uint32_t *)w->backing)[0] = 0x6d706731;
    ((uint32_t *)w->backing)[1] = 0x92a135ec;
    for(size_t off = 0; off < w->bytes; off += 16384) {
        size_t span = w->bytes - off;
        if(span > 16384) span = 16384;
        dcache_purge_range(address + off, span);
    }
    if(oix_route == ADDRESS_PHYSICAL) {
        /* AMX2/4 do not use physical A25 for the SDRAM bank/row address.
           Canonical backing is no longer accessed until this view retires. */
        va = address | 0x02000000u;
        w->view = (void *)va;
    }
    else {
        w->context = mmu_context_create(0);
        if(!w->context || mmu_page_map_ex(w->context, va >> PAGESIZE_BITS,
                pa >> PAGESIZE_BITS, w->bytes >> PAGESIZE_BITS,
                MMU_KERNEL_RDWR, MMU_CACHE_BACK, false, true)) goto fail;
        int irq = irq_disable();
        mmu_use_table(w->context);
        mmu_switch_context(w->context);
        irq_restore(irq);
        w->view = (void *)va;
        /* Public snapshots only; whole-program ownership provides stability. */
        if(mmu_cxt_current != w->context || w->context->asid != 0 ||
           (*(volatile uint32_t *)0xff000000 & 255)) goto fail;
        unsigned vpn = va >> PAGESIZE_BITS;
        const mmupage_t *entry = &w->context->sub[vpn / MMU_SUB_PAGES]->page[vpn % MMU_SUB_PAGES];
        printf("KOSDEC_SFD_OIX_MAP VA=%08lx PA=%08lx pages=%lu table=%p ASID=%lu MMUCR=%08lx "
               "entry_physical=%05lx valid=%u cache=%u PTEH=%08lx PTEL=%08lx\n",
               (unsigned long)va, (unsigned long)pa, (unsigned long)(w->bytes >> PAGESIZE_BITS),
               (void *)mmu_cxt_current, (unsigned long)(*(volatile uint32_t *)0xff000000 & 255),
               (unsigned long)(*(volatile uint32_t *)0xff000010), (unsigned long)entry->physical,
               (unsigned)entry->valid, (unsigned)entry->cache,
               (unsigned long)entry->pteh, (unsigned long)entry->ptel);
    }
    workspace_live = true;
    /* Check the selected view; actual decode uses this entire span. */
    uint32_t observed0 = ((volatile uint32_t *)va)[0];
    uint32_t observed1 = ((volatile uint32_t *)va)[1];
    if(observed0 != 0x6d706731 || observed1 != 0x92a135ec) {
        printf("KOSDEC_SFD_OIX UNAVAILABLE selected-address probe failed observed=%08lx,%08lx; no fallback\n",
               (unsigned long)observed0, (unsigned long)observed1);
        goto fail;
    }
    printf("KOSDEC_SFD_OIX workspace=%lu align=%lu rounded=%lu pages=%lu CPU_VIEW=%08lx BACKING_PA=%08lx RAM=%lu\n",
           (unsigned long)needed, (unsigned long)alignment,
           (unsigned long)w->bytes, (unsigned long)(w->bytes >> PAGESIZE_BITS),
           (unsigned long)va, (unsigned long)pa, (unsigned long)HW_MEMSIZE);
    return 0;
fail:
    {
        int cleanup = workspace_release(w);
        printf("KOSDEC_SFD_OIX_FAIL_CLEANUP result=%d table=%p ASID=%lu live=%u CCR=%08lx\n",
               cleanup, (void *)mmu_cxt_current, (unsigned long)(*(volatile uint32_t *)0xff000000 & 255),
               (unsigned)workspace_live, (unsigned long)(*(volatile uint32_t *)0xff00001c));
    }
    return -1;
}
