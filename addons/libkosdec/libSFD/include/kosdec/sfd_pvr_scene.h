/* Copyright (C) 2026 Joseph Black */
/* Buffered Dreamcast framebuffer composition for native libSFD presenters. */
#ifndef KOSDEC_SFD_PVR_SCENE_H
#define KOSDEC_SFD_PVR_SCENE_H
#include <dc/pvr.h>
#include <kosdec/sfd_workspace.h>

#ifdef __cplusplus
extern "C" {
#endif

struct kosdec_sfd_pvr_scene;

/* Read the count of consecutive equal nonzero picture selections across
   titles sharing this buffered renderer. Selecting zero resets the count;
   selecting a different nonzero index leaves it unchanged. The uint32_t
   count can wrap. Query on the same serialized owner as scene service. */
uint32_t kosdec_sfd_pvr_scene_get_repeat_count(const struct kosdec_sfd_pvr_scene *scene);

enum kosdec_sfd_blend {
    KOSDEC_SFD_BLEND_OPAQUE,
    KOSDEC_SFD_BLEND_TRANSLUCENT,
    KOSDEC_SFD_BLEND_ADDITIVE,
    KOSDEC_SFD_BLEND_LUMA,
    KOSDEC_SFD_BLEND_ALPHA3,
    KOSDEC_SFD_BLEND_ALPHA5,
    KOSDEC_SFD_BLEND_ALPHA256,
    KOSDEC_SFD_BLEND_MATTE,
    KOSDEC_SFD_BLEND_HELD_MASK
};

/* Caller-owned state. Start the scene at zero and keep each bound title and
   slot array alive until checked presenter stop. Access via the API below. */
struct kosdec_sfd_pvr_slot {
    pvr_render_ticket_t ticket;
    enum kosdec_sfd_blend uploaded_blend;
    bool pending, incomplete, effect_bound;
};

struct kosdec_sfd_pvr_scene {
    struct kosdec_sfd_pvr_slot *pending[KOSDEC_SFD_PRESENT_DRAW_SLOTS];
    struct kosdec_sfd_pvr_slot *sampled[KOSDEC_SFD_PRESENT_DRAW_SLOTS];
    size_t count, sample_count;
    size_t last_picture_index;
    uint32_t repeat_count;
    bool open, finishing;
    bool luma_enabled;
    uint8_t luma_bank;
};

struct kosdec_sfd_pvr_title {
    struct kosdec_sfd_pvr_scene *scene;
    const pvr_ptr_t *textures;
    const pvr_ptr_t *masks;
    struct kosdec_sfd_pvr_slot *slots;
    size_t count;
    struct kosdec_sfd_pvr_slot sample;
    struct kosdec_sfd_present *sample_owner;
    enum kosdec_sfd_blend blend;
    enum kosdec_sfd_picture_profile profile;
    void *upload_context;
    enum kosdec_sfd_render_event (*upload)(void *, size_t,
        const struct kosdec_sfd_mpeg_frame *);
};

/* Initialize once and fill the renderer descriptor for bind_renderer.
   Textures are separate 512x256 linear RGB565 allocations, one per
   presenter slot, disjoint across titles. The synchronous upload fills
   that slot, including any padding sampled by the selected filter. */
bool kosdec_sfd_pvr_title_init(struct kosdec_sfd_pvr_title *title,
    struct kosdec_sfd_pvr_scene *scene, const pvr_ptr_t *textures,
    struct kosdec_sfd_pvr_slot *slots, size_t count,
    enum kosdec_sfd_render_event (*upload)(void *, size_t,
        const struct kosdec_sfd_mpeg_frame *), void *upload_context,
    struct kosdec_sfd_render_backend *backend);

/* Select blending for this title. Vertex alpha applies to translucent,
   additive and masked draws. Masked modes require managed masks. Changes
   into or out of packed alpha, matte or held-mask blending take effect on the
   next upload, keeping each picture's mask and color paired through redraw.
   A caller-provided uploader must supply a matching mask for each upload
   in a masked mode. */
bool kosdec_sfd_pvr_set_blend(struct kosdec_sfd_pvr_title *title,
    enum kosdec_sfd_blend blend);

/* Set or clear a synchronous per-picture effect on the bound PVR
   presenter. Runs once before the first upload attempt for each
   acquired picture. Set blend, window brightness and offset here.
   They are held for this picture's retry, draw and redraw. Other
   display settings continue to apply at draw time. Queue,
   playback and lifetime operations may not reenter the same title
   from the callback. Callback context stays caller-owned until
   unregistered or destroyed. Registration survives render restart. */
bool kosdec_sfd_pvr_set_frame_effect(struct kosdec_sfd_present *present,
    kosdec_sfd_frame_effect_fn effect, void *context);

/* Managed textures for a profiled video title. Measure before allocating
   the CPU workspace. The optional separate decoder region is unchanged. */
struct kosdec_sfd_pvr_movie;
bool kosdec_sfd_pvr_movie_measure(const struct kosdec_sfd_title_config *config,
    struct kosdec_sfd_workspace_requirements *requirements);

/* Requires initialized PVR and a caller-owned buffered scene. Allocate one
   linear RGB565 surface per picture slot. A full-alpha title requires an
   alpha-enabled scene and uses 256x256 backing for both color and mask.
   It starts in ALPHA256 mode. reserve_matte requires the same scene
   provisioning and reserves space for an authored mask. reserve_held_mask
   requires an alpha-enabled scene and reserves a separate CPU mask.
   Failure rolls back VRAM and leaves out unchanged. The normal title storage disjointness rules
   include the scene. Keep the scene and storage alive until destroy
   succeeds. Call on the same serialized owner as PVR and title service. */
int kosdec_sfd_pvr_movie_create(const struct kosdec_sfd_title_storage *storage,
    const struct kosdec_sfd_title_config *config, struct kosdec_sfd_pvr_scene *scene,
    struct kosdec_sfd_pvr_movie **out);

/* Borrow the player and presenter for source and draw service. Destroy the
   movie through its owner, which also releases the textures. */
const struct kosdec_sfd_title_parts *kosdec_sfd_pvr_movie_parts(
    const struct kosdec_sfd_pvr_movie *movie);
/* HELD_MASK requires reserve_held_mask and an initialized mask. A successful
   masked upload saves the picture's effective opacity for future color
   pictures. Explicitly selecting opaque, translucent or additive clears the
   saved opacity to zero. The mask state survives checked render restart. */
bool kosdec_sfd_pvr_movie_set_blend(struct kosdec_sfd_pvr_movie *movie,
    enum kosdec_sfd_blend blend);

/* Copy 256 normalized finite alpha values. NULL selects the default ramp.
   The table affects future mask uploads. Already uploaded textures retain
   their alpha, even across redraws. Requires a managed title with masks. */
bool kosdec_sfd_pvr_movie_set_luma_table(struct kosdec_sfd_pvr_movie *movie,
    const float *alpha);

/* Replace one of the three packed-alpha opacity banks (0..2). This uses
   the same normalized 256-entry input as the luma table. NULL restores
   that bank only. Affects future ALPHA3 uploads. */
bool kosdec_sfd_pvr_movie_set_alpha3_table(struct kosdec_sfd_pvr_movie *movie,
    unsigned bank, const float *alpha);

/* Size in bytes of a square twiddled PAL8 matte. Each side is the
   smallest power of two covering both display dimensions. Returns zero
   if both dimensions are zero or the result cannot fit in size_t. */
size_t kosdec_sfd_pvr_matte_bytes(unsigned width, unsigned height);

/* Copy an already twiddled PAL8 matte to a title created with reserve_matte.
   Supply exactly the measured bytes for the title's display dimensions.
   The caller may reuse the input after return. Select MATTE separately
   after the first successful copy. Replacement applies to future uploads
   and preserves staged pictures and outstanding draw/sampler receipts. */
bool kosdec_sfd_pvr_movie_set_matte(struct kosdec_sfd_pvr_movie *movie,
    const void *pixels, size_t bytes);

/* Like title_destroy, BUSY or ERROR keeps the owner and all VRAM allocations
   alive for a retry. Finish scenes and retire draw and custom-surface
   receipts with the borrowed presenter. Success expires the parts and
   frees VRAM. Repeated destroy succeeds while the CPU workspace is alive. */
enum kosdec_sfd_player_result kosdec_sfd_pvr_movie_destroy(struct kosdec_sfd_pvr_movie *movie);

enum kosdec_sfd_pvr_plane {
    KOSDEC_SFD_PVR_IMAGE,
    KOSDEC_SFD_PVR_MASK
};

/* A non-owning renderer view. Treat its fields as read-only. The view
   keeps its plane identity across render stop/restart and expires when
   the caller destroys or reinitializes the presenter or its PVR title. */
struct kosdec_sfd_pvr_renderer {
    struct kosdec_sfd_present *present;
    const void *binding;
    enum kosdec_sfd_pvr_plane plane;
};

struct kosdec_sfd_pvr_renderer_info {
    size_t slots;
    uint16_t width, height, texture_width, texture_height;
    uint32_t format;
};

/* Look up a renderer on the bound PVR title, even before first output or
   after ordinary render stop. The mask exists when its backing surfaces
   were provisioned. Discovery and layout queries leave out unchanged on
   failure and acquire no frame or device ownership. */
bool kosdec_sfd_pvr_get_renderer(struct kosdec_sfd_present *present,
    enum kosdec_sfd_pvr_plane plane, struct kosdec_sfd_pvr_renderer *out);
bool kosdec_sfd_pvr_renderer_get_info(const struct kosdec_sfd_pvr_renderer *renderer,
    struct kosdec_sfd_pvr_renderer_info *out);

/* Read-only texture view. Normalize U/V by the backing extent and use
   active width/height for the movie image. Offset zero can be valid. */
struct kosdec_sfd_pvr_surface {
    pvr_ptr_t texture;
    size_t picture_index;
    uint16_t width, height, texture_width, texture_height;
    uint32_t format;
};

/* After draw service has selected a picture, borrow its uploaded texture
   for custom geometry in the presenter's open buffered scene. A hidden
   movie can still be selected. Use the view only in this scene and leave
   the backing allocation alone. One borrow per presenter and up to eight
   per scene. EMPTY clears the output when no picture has been selected.
   Finish that scene through the adapter even if no geometry uses the view. */
enum kosdec_sfd_present_result kosdec_sfd_pvr_borrow_surface(
    struct kosdec_sfd_present *present, struct kosdec_sfd_pvr_surface *out);

/* Borrow the selected movie picture's matching alpha mask and optionally
   its color texture. mask is required. Both views share one scene loan
   and one retire_surface call. An ordinary title returns EMPTY. */
enum kosdec_sfd_present_result kosdec_sfd_pvr_borrow_mask(
    struct kosdec_sfd_present *present, struct kosdec_sfd_pvr_surface *mask,
    struct kosdec_sfd_pvr_surface *color);

/* Borrow the view's current surface in the open scene. Uses the same
   per-presenter loan as borrow_surface and borrow_mask. Retire it via
   kosdec_sfd_pvr_retire_surface after the scene completes. */
enum kosdec_sfd_present_result kosdec_sfd_pvr_renderer_borrow(
    const struct kosdec_sfd_pvr_renderer *renderer, struct kosdec_sfd_pvr_surface *out);

/* Install a black, 8-bit alpha ramp in one caller-reserved PAL8 bank
   before creating managed titles. The caller initializes PVR with a
   presorted translucent list, selects ARGB8888 palette format and keeps
   both the format and bank stable through all scenes that read them.
   Use a bank with no outstanding readers on admission. A managed title
   created with this scene reserves one additional PAL8 surface per
   picture and can select LUMA, ALPHA3 or ALPHA5 with ordinary geometry.
   The alpha profile selects ALPHA256. Budget two translucent
   quads per drawn surface for any masked mode. */
int kosdec_sfd_pvr_scene_enable_luma(struct kosdec_sfd_pvr_scene *scene, unsigned bank);

/* Poll the borrow's matching scene through render completion. RETRY or
   RENDER_ERROR keeps it pinned. Once OK, discard the view. A pending
   borrow holds checked presenter stop even when the built-in plane is
   hidden. It does not count as a presentation of that plane. */
enum kosdec_sfd_present_result kosdec_sfd_pvr_retire_surface(
    struct kosdec_sfd_present *present);

/* Bind caller-owned RAM staging for one opaque or translucent polygon list
   of the buffered PVR scene. Use initialized PVR with vertex DMA and the
   chosen list enabled. The 32-byte-aligned allocation is split into two
   equal banks. Supply at least 128 bytes in a multiple of 64. Budget each
   bank for all scene geometry and its list terminator.
   Serialize this call with PVR scene operations. Returns 0 on success or
   -1 with errno on failure. If requested, previous receives the replaced
   allocation on success only. A live scene or queued vertex DMA refuses
   replacement. Keep the buffer alive until checked replacement or PVR
   shutdown. The adapter's texture receipts are a separate lifetime. */
int kosdec_sfd_pvr_set_vertex_buffer(pvr_list_t list, void *buffer, size_t bytes,
    void **previous);

/* Open tracking immediately after the owner starts a normal single-pass
   framebuffer scene. Serialize scene and presenter calls. Enable buffered
   DMA OP and TR polygon lists and budget space for all geometry plus PVR
   list terminators. The owner may append other geometry and should draw
   movies via present_draw_pass. Up to eight movie draws share the scene.
   The owner must set the clip plane below the movie's reciprocal depth
   (1.0f / depth). For the default depth of 65536, a dedicated movie
   scene can use pvr_set_zclip(0x1p-17f) between scenes.
   The owner must exclusively finish through this adapter. Keep the scene
   open and call finish again on a recoverable failure of that same PVR
   scene. On a lost/abandoned scene, all unresolved leases stay pinned. */
bool kosdec_sfd_pvr_scene_open(struct kosdec_sfd_pvr_scene *scene);
int kosdec_sfd_pvr_scene_finish(struct kosdec_sfd_pvr_scene *scene);

#ifdef __cplusplus
}
#endif
#endif
