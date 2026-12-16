/* KallistiOS ##version##

   dc/pvr_geometry.h
   Copyright (C) 2026 Joseph Black
*/

/** \file    dc/pvr_geometry.h
    \brief   Checked, caller-owned PVR geometry preparation and output.
    \ingroup pvr_geometry

    This interface prepares complete PVR vertex streams without taking
    ownership of PVR scenes, polygon headers, materials, textures, or memory.
*/

#ifndef __DC_PVR_GEOMETRY_H
#define __DC_PVR_GEOMETRY_H

#include <kos/cdefs.h>
__BEGIN_DECLS

#include <stddef.h>
#include <stdbool.h>

#include <dc/matrix.h>
#include <dc/pvr.h>

/** \addtogroup pvr_geometry
    @{
*/

/** \brief Strided input view over canonical PVR vertices.

    A stride larger than pvr_vertex_t permits positions and attributes to be
    embedded at the start of an application-owned extended vertex structure.
*/
typedef struct pvr_geometry_stream {
    const void *vertices;       /**< First input pvr_vertex_t. */
    size_t vertex_count;        /**< Number of input vertices. */
    size_t stride;              /**< Bytes between vertices. */
} pvr_geometry_stream_t;

/** \brief Progress from one checked projection operation. */
typedef struct pvr_geometry_result {
    size_t consumed_vertices;   /**< Input vertices accepted. */
    size_t produced_vertices;   /**< Valid vertices written to output. */
} pvr_geometry_result_t;

/** Number of canonical vertices in one expanded screen-space line. */
#define PVR_GEOMETRY_LINE_VERTICES 4u

/** \brief Complete PVR vertex layouts supported by format-aware geometry. */
typedef enum pvr_geometry_vertex_format {
    PVR_GEOMETRY_VERTEX_CANONICAL = 0, /**< pvr_vertex_t. */
    PVR_GEOMETRY_VERTEX_TWO_VOLUME_COLOR, /**< pvr_vertex_pcm_t. */
    PVR_GEOMETRY_VERTEX_TWO_VOLUME_TEXTURED, /**< pvr_vertex_tpcm_t. */
    PVR_GEOMETRY_VERTEX_MODIFIER, /**< pvr_modifier_vol_t. */
    PVR_GEOMETRY_VERTEX_SPRITE_TEXTURED /**< pvr_sprite_txr_t. */
} pvr_geometry_vertex_format_t;

/** \brief Strided input over one declared complete PVR vertex layout. */
typedef struct pvr_geometry_vertex_stream {
    const void *vertices;
    size_t vertex_count;
    size_t stride;
    pvr_geometry_vertex_format_t format;
} pvr_geometry_vertex_stream_t;

/** \brief Geometry output destination. */
typedef enum pvr_geometry_sink_kind {
    PVR_GEOMETRY_SINK_MEMORY = 0,       /**< Caller-owned memory. */
    PVR_GEOMETRY_SINK_CURRENT_LIST,     /**< Current direct or buffered list. */
    PVR_GEOMETRY_SINK_BUFFERED_LIST     /**< Explicit buffered PVR list. */
} pvr_geometry_sink_kind_t;

/** \brief Map projected screen pixels to texture coordinates.
    For six repeats across a 640-pixel viewport, use scale_u = 6.0f / 640.
    Offsets include scrolling and any correction for a nonzero viewport origin. */
typedef struct pvr_screen_uv {
    float scale_u, scale_v;
    float offset_u, offset_v;
} pvr_screen_uv_t;

/** \brief Allocation-free geometry output sink.

    Initialize this structure with one of the pvr_geometry_sink_init_*()
    functions. Applications retain ownership of the structure and any memory
    destination. The emitted count changes only after a complete successful
    emission.
*/
typedef struct pvr_geometry_sink {
    pvr_geometry_sink_kind_t kind;
    size_t emitted_vertices;
    union {
        struct {
            pvr_vertex_t *vertices;
            size_t capacity;
        } memory;
        pvr_list_t list;
    } destination;

    /** Optional borrowed mapping for single-volume Compact model draws.
        Applied after clipping and division, including cached draws. Set
        after sink initialization. Raw geometry emissions ignore this. */
    const pvr_screen_uv_t *screen_uv;
} pvr_geometry_sink_t;

/** \brief Format-bound output sink for complete 32-byte or 64-byte vertices.

    Unlike pvr_geometry_sink_t, this sink records the complete vertex layout.
    That makes memory capacity and TA byte counts unambiguous for two-volume
    textured vertices while preserving the established canonical sink ABI.
*/
typedef struct pvr_geometry_vertex_sink {
    pvr_geometry_sink_kind_t kind;
    pvr_geometry_vertex_format_t format;
    size_t emitted_vertices;
    union {
        struct {
            void *vertices;
            size_t capacity;
        } memory;
        pvr_list_t list;
    } destination;
} pvr_geometry_vertex_sink_t;

/** \brief Project a strided vertex stream into caller-owned PVR vertices.

    The explicit column-major matrix transforms each XYZ position with W=1.
    Output X and Y are divided by transformed W, while output Z is 1/W, which
    is the depth convention consumed by the PVR. All other pvr_vertex_t fields
    are preserved byte-for-byte.

    Input vertex commands must be PVR_CMD_VERTEX or PVR_CMD_VERTEX_EOL. This
    function does not clip geometry: a vertex at or behind W=0 is rejected.
    On failure, `[0, result->produced_vertices)` is a valid output prefix and
    all later output vertices remain untouched. Exact in-place projection is
    supported when the input stride is sizeof(pvr_vertex_t); other overlapping
    input and output ranges are rejected.

    The output must be 32-byte aligned and have at least vertex_count entries.
    The matrix must satisfy matrix_t's alignment requirement. No global matrix
    state is read or changed.

    \param output          Caller-owned output vertex array.
    \param output_capacity Capacity of output in vertices.
    \param stream          Strided canonical input stream.
    \param matrix          Complete object-to-screen projection matrix.
    \param result          Optional progress destination, initialized to zero
                           before validation.

    \retval 0  All vertices were projected.
    \retval -1 Error, with errno set to EINVAL, EILSEQ, ENOSPC, EDOM, or
               ERANGE.
*/
int pvr_geometry_project(pvr_vertex_t *output, size_t output_capacity,
                         const pvr_geometry_stream_t *stream,
                         const matrix_t *matrix,
                         pvr_geometry_result_t *result);

/** \brief Expand one projected line segment into a constant-width quad.

    The two endpoints must already contain screen X/Y and reciprocal-W depth.
    A four-vertex triangle strip is generated perpendicular to the segment,
    with endpoint attributes copied to their corresponding vertex pair. Width
    is measured in screen pixels. A zero-length segment is a successful no-op
    with two consumed and zero produced vertices.

    Input and output may overlap. The complete result is staged before output,
    so validation failure leaves output unchanged. The intended polygon header
    must disable culling; textured line policy remains application-owned.

    \retval 0  Quad produced, or a degenerate segment consumed as a no-op.
    \retval -1 Error, with errno set to EINVAL, EILSEQ, EDOM, or ERANGE.
*/
int pvr_geometry_expand_line(
    pvr_vertex_t output[PVR_GEOMETRY_LINE_VERTICES],
    const pvr_vertex_t endpoints[2], float width,
    pvr_geometry_result_t *result);

/** \brief Project a declared complete PVR vertex layout.

    Polygon layouts transform the command-adjacent XYZ position and preserve
    every later attribute byte. Modifier packets transform all three XYZ
    positions and preserve their dummy words. Textured sprite packets transform
    A, B, and C; the omitted D depth is inferred from the planar parallelogram
    relation `A + C - B`, matching the hardware packet. Output is tightly
    packed according to stream::format. Input may use a larger four-byte-
    aligned stride.

    Exact in-place operation is supported when stride equals the declared
    format size. Other overlapping ranges are rejected before output. On a
    per-vertex failure, the result identifies the complete valid output prefix.
    The output and matrix must satisfy their established alignment contracts.

    \retval 0  All vertices projected.
    \retval -1 Error, with errno set to EINVAL, EILSEQ, ENOSPC, EDOM, or
               ERANGE.
*/
int pvr_geometry_project_vertices(
    void *output, size_t output_capacity,
    const pvr_geometry_vertex_stream_t *stream,
    const matrix_t *matrix, pvr_geometry_result_t *result);

/** \brief Linear overlay on a caller-controlled clock. */
typedef struct pvr_fade {
    uint32_t rgb;
    uint32_t duration, elapsed;
    uint8_t from, to;
} pvr_fade_t;

/** \brief Start or restart a fade between two alpha values (0..255).
    Duration zero selects the final alpha immediately. Only RGB is used. */
void pvr_fade_start(pvr_fade_t *fade, uint32_t rgb, uint8_t from,
                    uint8_t to, uint32_t duration);

/** \brief Advance by ticks, saturating at the end. Returns true when done. */
bool pvr_fade_advance(pvr_fade_t *fade, uint32_t ticks);

/** \brief Emit the current full-screen overlay, skipping zero opacity.
    Submit an untextured translucent header with source alpha blending,
    culling off, depth always and no depth writes. Draw last, with a positive
    reciprocal depth in front of other translucent geometry if autosorting.
    The clock is independent of submission and can be retried on failure. */
int pvr_fade_emit(const pvr_fade_t *fade, pvr_geometry_sink_t *sink,
                  float width, float height, float depth);

/** \brief Initialize a caller-owned memory sink.

    \param sink        Sink to initialize.
    \param vertices    32-byte-aligned destination array.
    \param capacity    Capacity in vertices; must be nonzero.

    \retval 0  Success.
    \retval -1 Invalid arguments or address range, with errno set to EINVAL or
               ERANGE.
*/
int pvr_geometry_sink_init_memory(pvr_geometry_sink_t *sink,
                                  pvr_vertex_t *vertices, size_t capacity);

/** \brief Initialize a sink for the currently open PVR list.

    Emission calls pvr_prim(), so the established PVR configuration determines
    whether data goes directly through the store queues or into the current
    list's DMA staging buffer. The active list must be an opaque, translucent,
    or punch-through polygon list; modifier-volume lists use a different vertex
    format. Scene and list ownership remain with the caller.
*/
int pvr_geometry_sink_init_current(pvr_geometry_sink_t *sink);

/** \brief Initialize a sink for an explicit buffered PVR list.

    Emission calls pvr_list_prim(). The caller must own an active DMA scene and
    provide the list's staging allocation through the established PVR API.

    \retval 0  Success.
    \retval -1 Invalid sink or non-polygon list, with errno set to EINVAL.
*/
int pvr_geometry_sink_init_buffered(pvr_geometry_sink_t *sink,
                                    pvr_list_t list);

/** \brief Emit complete canonical vertices to a prepared sink.

    Memory destinations are preflighted and copied with overlap-safe semantics.
    Current and explicit-list destinations retain the all-or-nothing behavior
    of pvr_prim() and pvr_list_prim() for this call. The sink never begins,
    finishes, flushes, or otherwise changes scene ownership.

    \param sink        Initialized output sink.
    \param vertices    32-byte-aligned vertex array.
    \param count       Number of vertices. Zero is a successful no-op.

    \retval 0  Success.
    \retval -1 Error, with errno set appropriately.
*/
int pvr_geometry_sink_emit(pvr_geometry_sink_t *sink,
                           const pvr_vertex_t *vertices, size_t count);

/** \brief Initialize a format-bound caller-owned memory sink.

    The destination must be 32-byte aligned and hold `capacity` complete
    vertices of \p format. No memory is retained or allocated.
*/
int pvr_geometry_vertex_sink_init_memory(
    pvr_geometry_vertex_sink_t *sink,
    pvr_geometry_vertex_format_t format,
    void *vertices, size_t capacity);

/** \brief Initialize a format-bound sink for the current polygon list. */
int pvr_geometry_vertex_sink_init_current(
    pvr_geometry_vertex_sink_t *sink,
    pvr_geometry_vertex_format_t format);

/** \brief Initialize a format-bound explicit buffered polygon-list sink. */
int pvr_geometry_vertex_sink_init_buffered(
    pvr_geometry_vertex_sink_t *sink,
    pvr_geometry_vertex_format_t format, pvr_list_t list);

/** \brief Emit complete vertices matching a format-bound sink.

    Every command is checked before publication. Memory output is overlap-safe;
    current and explicit buffered output retain the all-or-nothing behavior of
    the established PVR primitive calls. The sink does not own scene lifetime.
*/
int pvr_geometry_vertex_sink_emit(
    pvr_geometry_vertex_sink_t *sink,
    const void *vertices, size_t count);

/** @} */

__END_DECLS

#endif /* __DC_PVR_GEOMETRY_H */
