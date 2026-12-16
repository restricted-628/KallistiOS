/* KallistiOS ##version##
   Optional observer for KOS PVR fault callbacks. */
#ifndef KOS_SH4DER_DIAGNOSTICS_H
#define KOS_SH4DER_DIAGNOSTICS_H

#include <dc/pvr.h>
#include <dc/pvr/pvr_misc.h>
#include <dc/pvr/pvr_regs.h>
#include <sh4der/sh4der_pvrx.h>

typedef struct sh4der_kos_opb_stats {
    volatile uint32_t at_start, after_submission;
} sh4der_kos_opb_stats_t;

/** Register with pvr_event_handler_add(PVR_EVENT_FAULT, ..., &stats).
    Keep zeroed storage alive through removal. Read totals after removal.
    The matching cursors suggest a buffer switch. They cannot establish that
    no polygons were lost. All events remain in the KOS fault counters. */
static inline void sh4der_kos_opb_observe(pvr_event_t event, uint32_t detail, void *data) {
    if(event == PVR_EVENT_FAULT && detail == PVR_FAULT_OPB_OUT_OF_MEMORY) {
        sh4der_kos_opb_stats_t *stats = (sh4der_kos_opb_stats_t *)data;
        const sh4der_pvrx_ta_regs_t sample = {
            PVR_GET(PVR_TA_OPB_POS), PVR_GET(PVR_TA_OPB_INIT),
            PVR_GET(PVR_TA_VERTBUF_POS), PVR_GET(PVR_TA_VERTBUF_START)
        };
        if(sh4der_pvrx_ta_opb_at_switch(&sample))
            stats->at_start++;
        else
            stats->after_submission++;
    }
}
#endif
