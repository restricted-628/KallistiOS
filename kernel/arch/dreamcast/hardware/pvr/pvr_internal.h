/* KallistiOS ##version##

   pvr_internal.h
   Copyright (C) 2002, 2003, 2004 Megan Potter
   Copyright (C) 2026 Joseph Black
   Copyright (C) 2026 Daniel Fairchild (mixed-group and overflow state)

 */

#ifndef __PVR_INTERNAL_H
#define __PVR_INTERNAL_H

/* Various implementation details are contained in here; this should only ever
   be included by modules in this directory.

   Everything from here down is considered internal to the implementation
   and may change without notice. So please don't rely on it in your
   code. If something is needed from this, an external interface should
   be added to dc/pvr.h. */

#include <stdbool.h>
#include <kos/sem.h>

#include "pvr_multipass_layout.h"

/**** State stuff ***************************************************/

/* The internal workings of the PVR2 are quite complex, and thank goodness
   we have the TA to help us with this setup process for each frame, or
   it'd be a LOT more work!

   Basically you have three different sets of buffers while registering
   scene data:

   1) Vertex buffer: this is a PVR RAM buffer that holds processed vertex
      data as it is fed to the TA
   2) Object pointer buffer: this is essentially an array of lists which
      holds data about which objects appear may appear in which tiles; for
      some odd reason, it grows down (probably so you don't have to pre-size
      vertex and OPB buffers, kinda like heap and stack)
   3) Tile matrix: this has a fixed-size entry for each tile on that will
      be rendered to; each active list must have a pointer into the OPB,
      or an "end of list" marker to mark it as have no OPB space

   As the TA collects data, the buffers may start to overflow if you have
   a lot of polygons, and that's what the grow space is about. It is
   initially using a fairly small amount of PVR RAM to hold the data
   structures, but as it overflows the bins for each tile, it must
   allocate a new block.

   3D processing proceeds in a pipeline fashion. There are four functional
   units we have to consider in this process: the main CPU, the tile
   accelerator, the ISP/TSP, and the visual output.

   If vertex DMA is enabled, then the TA may optionally be fed by the CPU,
   which will free it up from stalls that may happen with certain polygons
   when feeding the TA, as well as enabling other benefits.

   So in an ideal situation with no DMA enabled, it looks like this:

   VBlanks  SH4-to-TA   ISP/TSP         View
   0        ->T0        -           -
   1        ->T1        T0->F0          -
   2        ->T0        T1->F1          F0
   3        ->T1        T0->F0          F1
   ...

   When vertex DMA is enabled, we go into a naive 3-stage setup. This can
   be improved later, but it's a start for now.

   In this mode, we augment the timing diagram above:

   VBlanks  SH4-to-RAM  DMA-to-TA   ISP/TSP         View
   0        ->R0        -       -           -
   1        ->R1        R0->T0      -           -
   2        ->R0        R1->T1      T0->F0          -
   3        ->R1        R0->T0      T1->F1          F0
   4        ->R0        R1->T1      T0->F0          F1
   ...

   In the current naive implementation, everything is timed off of vblank
   interrupts. So the program can write vertices to the RAM buffers as long
   as it wants. On the first vblank where the current RAM buffers are filled
   up, DMA proceeds from the filled buffer to the TA. On the first vblank
   where all the TA transfers have completed, ISP/TSP rendering is started.
   On the first vblank where a frame has been completed, the view is switched
   to the frame. Thus everything sort of cascades in natural order when it's
   ready. This also solves the issue in previous versions where one would
   write a single frame and it'd never show up unless you push through
   several more frames. For example, a single frame written would look
   like this:

   VBlanks  SH4-to-RAM  DMA-to-TA   ISP/TSP         View
   0        ->R0        -       -           -
   1        -       R0->T0      -           -
   2        -       -       T0->F0          -
   3        -       -       -           F0

   Another example, if the CPU spent more than 16msec generating data in the
   SH4-to-RAM phase, it might look like this at 30fps:

   VBlanks  SH4-to-RAM  DMA-to-TA   ISP/TSP         View
   0        ->R0        -       -           -
   1        -       R0->T0      -           -
   2        ->R1        -       T0->F0          -
   3        -       R1->T1      -           F0
   4        ->R0        -       T1->F1          F0
   5        -       R0->T0      -           F1
   6        ->R1        -       T0->F0          F1
   ...

   Note that in the case where the potentially bigger frames cause the DMA-to-TA
   or ISP/TSP phases to take longer than one frame, they are allowed to expand
   into the next slot gracefully.

 */

/* Total number of OPBs. Matches the count of pvr_list_t elements */
#define PVR_OPB_COUNT   5

// TA buffers structure: we have two sets of these
typedef struct {
    uint32_t  vertex, vertex_size;            /* Vertex buffer */
    uint32_t  opb, opb_size;                  /* Object pointer buffers, size */
    uint32_t  opb_addresses[PVR_OPB_COUNT];        /* Object pointer buffers (of each type) */
    uint32_t  tile_matrix, tile_matrix_size;  /* Tile matrix, size */
    uint32_t  opb_end;                        /* Exclusive end of allocated initial and overflow bins */
} pvr_ta_buffers_t;

// DMA buffers structure: we have two sets of these
typedef struct {
    uint8_t     *base[PVR_OPB_COUNT];  // DMA buffers, if assigned
    uint32_t    ptr[PVR_OPB_COUNT];    // DMA buffer write pointer, if used
    uint32_t    size[PVR_OPB_COUNT];   // DMA buffer sizes, or zero if none
    uint32_t    flushed;               // Lists already transferred to the TA
    uint32_t    sealed;                // Staging already contains its delimiter
    int         ready;                 // >0 if these buffers are ready to be DMAed
} pvr_dma_buffers_t;

bool pvr_flush_blocks_transfer(pvr_dma_callback_t callback);
bool pvr_flush_borrowed(void);
void pvr_flush_reset_scene(void);

// Frame buffers structure: we have two sets of these
typedef struct {
    uint32_t  frame, frame_size;      // Output frame buffer, size
} pvr_frame_buffers_t;

/* Per-use multipass state. The fixed one-pass API leaves this unallocated. */
typedef struct {
    pvr_ta_layout_t layout;
    bool largest_overflow;
    pvr_ta_pass_layout_t passes[PVR_MULTIPASS_MAX_PASSES];
    pvr_dma_buffers_t *dma_buffers;
    uint32_t lists_enabled[PVR_MULTIPASS_MAX_PASSES];
    uint32_t list_reg_mask[PVR_MULTIPASS_MAX_PASSES];
    size_t pass_count;
    size_t build_pass;
    size_t ta_pass;
    int dma_frame;
    bool dma_chain_active;
    bool dma_pass_fed;
    bool dma_hybrid_active;
    uint32_t fault_sequence;
} pvr_multipass_state_t;

/* A registration may overlap the preceding render. Only register values
   that need restoration survive after the renderer starts. */
typedef struct pvr_scene_output {
    bool defer_flip, filter;
    uint8_t background_skip;
    bool dither;
    uint16_t taps;
    uint8_t pack, alpha_threshold;
    uint32_t background[24];
} pvr_scene_output_t;

/* PVR status structure; not only will this hold status information,
   but it will also server as the wait object for the frame-complete
   genwaits. */
typedef struct {
    // If this is zero, then this state isn't valid
    int     valid;

    // General configuration
    uint32_t  lists_enabled;            // opb_completed's value when we're ready to render
    uint32_t  list_reg_mask;            // Active lists register mask
    int       dma_mode;                 // 1 if we are using DMA to transfer vertices
    int       opb_size[PVR_OPB_COUNT];  // opb size flags
    pvr_multipass_state_t *multipass;    // Optional pass control and layout

    // Pipeline state
    int     ram_target;                 // RAM buffer we're writing into
                                        // (^1 == RAM buffer we're DMAing from)
    int     ta_target;                  // TA buffer we're writing (or DMAing) into
                                        // (^1 == TA buffer we're rendering from)
    int     view_target;                // Frame buffer we're viewing
                                        // (^1 == frame buffer we're rendering to)

    pvr_list_t  list_reg_open;          // Which list is open for registration, if any? (non-DMA only)
    uint32_t  lists_closed;             // (1 << idx) for each list which the SH4 has lost interest in
    uint32_t  lists_transferred;        // (1 << idx) for each list which has completely transferred to the TA
    uint32_t  lists_dmaed;              // (1 << idx) for each list which has been DMA'd (DMA mode only)

    semaphore_t         dma_lock;       // Locked if a DMA is in progress (vertex or texture)
    int     ta_checked_ready;           // >0 if the TA has been checked to be ready for the new scene
    int     ta_busy;                    // >0 if a scene is ongoing and the TA hasn't signaled completion
    int     render_busy;                // >0 if a render is in progress
    int     render_completed;           // >1 if a render has recently finished
    bool    scene_active;               // Scene accepts list data until finish
    bool    readback_busy;              // Holly owns the maintenance interval
    uint32_t status_sequence;           // Software-visible pipeline transitions
    pvr_fault_status_t fault_status;    // Persistent interrupt fault record

    // Stable render identities; zero is reserved for inactive pipeline slots.
    pvr_render_id_t next_render_id;
    pvr_render_id_t scene_render_id;
    pvr_render_id_t queued_render_id;
    pvr_render_id_t registration_render_id;
    pvr_render_id_t registered_render_id;
    pvr_render_id_t render_started_id;
    pvr_render_id_t active_render_id;
    pvr_render_id_t completed_render_id;
    pvr_render_id_t pending_display_render_id;
    pvr_render_id_t displayed_render_id;

    // Memory pointers / buffers
    pvr_dma_buffers_t   dma_buffers[2];     // DMA buffers (if any)
    pvr_ta_buffers_t    ta_buffers[2];      // TA buffers
    pvr_frame_buffers_t frame_buffers[2];   // Frame buffers
    uint32_t            texture_base;       // Start of texture RAM

    // Screen size / clipping constants
    int       w, h;                       // Screen width, height
    int       tw, th;                     // Screen tile width, height
    uint32_t  tsize_const;                // Screen tile size constant
    float     zclip;                      // Z clip plane
    uint32_t  pclip_left, pclip_right;    // X pixel clip constants
    uint32_t  pclip_top, pclip_bottom;    // Y pixel clip constants
    uint32_t  pclip_x, pclip_y;           // Composited clip constants
    uint32_t  next_pclip_left, next_pclip_right;
    uint32_t  next_pclip_top, next_pclip_bottom;
    uint32_t  next_pclip_x, next_pclip_y;
    uint32_t  curr_pclip_x, curr_pclip_y;
    uint32_t  bg_color;                   // Background color in ARGB format
    pvr_background_plane_t next_background;
    pvr_background_plane_t curr_background;

    /* Running statistics on the PVR system. All vars are in terms
       of nanoseconds. */
    uint64_t frame_last_time;            // When did the last frame completion occur?
    uint64_t buf_start_time;             // When did the last DMA buffer fill begin?
    uint64_t reg_start_time;             // When did the last registration begin?
    uint64_t rnd_start_time;             // When did the last render begin?
    uint64_t frame_last_len;             // VBlank-to-VBlank length for the last frame (1.0/FrameRate)
    uint64_t buf_last_len;               // Cumulative buffer fill time for the last frame
    uint64_t reg_last_len;               // Registration time for the last frame
    uint64_t rnd_last_len;               // Render time for the last frame
    size_t   vbl_count;                  // VBlank counter for animations and such
    size_t   frame_count;                // Total number of viewed frames
    size_t   vtx_buf_used;               // Vertex buffer used size for the last frame
    size_t   vtx_buf_used_max;           // Maximum used vertex buffer size
    size_t   opb_ovf_used;               // OPB overflow space used for the last frame
    size_t   opb_ovf_used_max;           // Maximum used OPB overflow space

    // Handle for the vblank interrupt
    int     vbl_handle;

    // Non-zero if FSAA was enabled at init time.
    int     fsaa;

    // Non-zero if using double-buffering for the vertex buffer.
    int     vbuf_doublebuf;

    // True if the next frame is rendered to a texture
    bool    next_to_texture;

    // True if the frame processed by the TA is rendered to a texture
    bool    curr_to_texture;

    // True if the frame processed by the CORE is rendered to a texture
    bool    was_to_texture;

    // Display pack mode temporarily replaced by RGB565 during RTT, or zero.
    uint32_t rtt_saved_pack_mode;

    // Render pitch for to-texture mode for the current frame
    int     to_txr_rp;

    // Render pitch for to-texture mode for the next frame
    int     next_to_txr_rp;

    // Render target dimensions for to-texture mode for the current frame
    uint32_t  to_txr_w;
    uint32_t  to_txr_h;
    uint32_t  to_txr_stride_px;

    // Render target dimensions for to-texture mode for the next frame
    uint32_t  next_to_txr_w;
    uint32_t  next_to_txr_h;
    uint32_t  next_to_txr_stride_px;

    // Output address for to-texture mode for the current frame
    uint32_t  to_txr_addr;

    // Output address for to-texture mode for the next frame
    uint32_t  next_to_txr_addr;

    pvr_scene_output_t next_output, curr_output;
    pvr_region_window_t window, bank_window[2];
    bool bank_presort[2];
    bool filter_active, saved_dither, defer_flip;
    uint32_t saved_taps;
    unsigned interval, next_interval, curr_interval, active_interval;
    unsigned pending_interval, last_flip;
    unsigned strip_lines;
    uint32_t scanout_lines, saved_fb_size, saved_bitmap_y, saved_fb_ctrl;
    uint32_t saved_scaler, rtt_scaler;
    uint32_t rtt_pack_mask;
    bool pal_expanded;
    bool strip_ignore_first, strip_halted, strip_retry;
} pvr_state_t;

/* There will be exactly one of these in KOS (in pvr_globals.c) */
extern volatile pvr_state_t pvr_state;

/* Background plane structure */
typedef struct pvr_bkg_poly {
    uint32_t    flags1, flags2;
    uint32_t    dummy;
    float       x1, y1, z1;
    uint32_t    argb1;
    float       x2, y2, z2;
    uint32_t    argb2;
    float       x3, y3, z3;
    uint32_t    argb3;
} pvr_bkg_poly_t;

/**** pvr_buffers.c ***************************************************/

/* Initialize buffers for TA/ISP/TSP usage */
/* Validate the complete one-pass VRAM layout without changing driver state. */
int pvr_buffers_validate(const pvr_init_params_t *params,
                         pvr_multipass_state_t *multipass, uint32_t lines);

/* Allocate the prevalidated one-pass TA/ISP/TSP buffers. */
int pvr_allocate_buffers(const pvr_init_params_t *params,
                         pvr_multipass_state_t *multipass);

/* Fill the tile matrices (after it's initialized) */
void pvr_init_tile_matrices(bool presort);
void pvr_prepare_window(void);

/* Select one pass's enabled lists and OPB allocation register value. */
void pvr_activate_pass(size_t pass);

/* True when the active TA pass is permitted to release the renderer. */
bool pvr_registration_is_final(void);

/* Return one frame/pass DMA staging record. */
volatile pvr_dma_buffers_t *pvr_pass_dma_buffer(int frame, size_t pass);


/**** pvr_misc.c ******************************************************/

/* What event is happening (for pvr_sync_stats)? */
#define PVR_SYNC_VBLANK     1   /* VBlank IRQ */
#define PVR_SYNC_BUFSTART   2   /* DMA buffer fill started */
#define PVR_SYNC_BUFDONE    3   /* DMA buffer fill complete */
#define PVR_SYNC_REGSTART   4   /* Registration started */
#define PVR_SYNC_REGDONE    5   /* Registration complete */
#define PVR_SYNC_RNDSTART   6   /* Render started */
#define PVR_SYNC_RNDDONE    7   /* Render complete IRQ */
#define PVR_SYNC_PAGEFLIP   8   /* View page was flipped */

/* Update statistical counters */
void pvr_sync_stats(int event);

/* Advance the public pipeline-state sequence without losing IRQ transitions. */
void pvr_status_advance(void);

/* Latch a PVR fault and the diagnostic register state observed with it. */
void pvr_fault_record(pvr_fault_t fault, uint32_t event);

/* Initialize, dispatch, and destroy optional IRQ-context event handlers. */
void pvr_event_init(void);
void pvr_event_shutdown(void);
void pvr_event_dispatch(pvr_event_t event, uint32_t detail);

/* Completion observations consumed by checked texture requests. */
size_t pvr_dma_completion_remaining(void);
bool pvr_dma_ch2_idle(void);
uint32_t pvr_dma_completion_detail(void);

/* Complete or cancel the optional per-use texture request object. */
void pvr_txr_yuv_complete(void);
void pvr_txr_request_shutdown(void);

/* Synchronize the viewed page with what's in pvr_state */
void pvr_sync_view(void);

/* Synchronize the registration buffer with what's in pvr_state */
void pvr_sync_reg_buffer(void);

/* Continue the active TA bank to a prevalidated next pass. IRQs must be off. */
void pvr_continue_ta_pass(size_t next_pass);

/* Begin a render operation that has been queued completely */
void pvr_begin_queued_render(void);
void pvr_rtt_restore_pack_mode(void);

/* Generate synthetic polygon headers for the given list type (to submit
   blank lists that the user forgot) */
void pvr_blank_polyhdr(int type);

/* Same as above, but generates into a buffer instead of submitting. */
void pvr_blank_polyhdr_buf(int type, pvr_poly_hdr_t * buf);


/**** pvr_irq.c *******************************************************/

/* Interrupt handlers for PVR events */
void pvr_int_handler(uint32_t code, void *data);
void pvr_vblank_handler(uint32_t code, void *data);

void pvr_start_dma(void);

#endif
