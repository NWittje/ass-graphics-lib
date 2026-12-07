#pragma once
#include "ass_graphics.h"
#ifdef __cplusplus
extern "C"
{
#endif
    /* Independent projection state. Does not change ag_camera layout/semantics.
       Default perspective uses camera.fov_y; orthographic ignores fov_y and uses the
       full vertical_span in world units, horizontal_span=vertical_span*client aspect.
       Both retain camera view/near/far. Size16; mode0/1; reserved0; finite span in
       [1e-6,1e12], including while perspective is selected. Owning UI thread only.
       State survives camera/mesh/resize/reset. Failed validation changes no state. */
    enum ag_scene_projection_mode
    {
        AG_SCENE_PERSPECTIVE = 0,
        AG_SCENE_ORTHOGRAPHIC = 1
    };
    typedef struct ag_scene_projection_options
    {
        uint32_t size, mode;
        float vertical_span;
        uint32_t reserved;
    } ag_scene_projection_options;
    enum ag_scene_project_flags
    {
        AG_SCENE_PROJECT_VALID = 1,    /* finite screen coordinates; may be behind camera */
        AG_SCENE_PROJECT_IN_DEPTH = 2, /* near_z <= signed linear depth <= far_z */
        AG_SCENE_PROJECT_VISIBLE = 4   /* VALID, IN_DEPTH and inside XY frustum */
    };
    typedef struct ag_scene_projected_point
    {
        float x, y, depth;
        uint32_t flags;
    } ag_scene_projected_point;
    AG_API ag_result ag_scene_projection_set(ag_handle scene, const ag_scene_projection_options *options);
    AG_API ag_result ag_scene_projection_get(ag_handle scene, ag_scene_projection_options *options);
    /* Optional asymmetric perspective, in camera-space slopes x/z and y/z.
       Size24, enabled0/1; finite ordered edges within [-1e6,1e6], each span
       >=1e-6, including while disabled. Default disabled, edges -1,1,-1,1.
       Enabled requires PERSPECTIVE; disable before selecting ORTHOGRAPHIC.
       Camera eye/target/up/near/far still apply; fov_y remains valid but is
       ignored while enabled. Edges define the VISIBLE child surface, independent
       of its aspect, so callers update them after resizing. Internal guards are
       expanded by the library; do not expand these visible edges for the guard.
       Shared by mesh, sky, translucent layers, CPU projection and ID readback.
       UI thread; retained across reset/resize; invalid requests change no state.
       Get writes the complete descriptor. No caller buffer is retained. */
    typedef struct ag_scene_frustum_options
    {
        uint32_t size, enabled;
        float left, right, bottom, top;
    } ag_scene_frustum_options;
    AG_API ag_result ag_scene_frustum_set(ag_handle scene, const ag_scene_frustum_options *options);
    AG_API ag_result ag_scene_frustum_get(ag_handle scene, ag_scene_frustum_options *options);
    /* Internal scene/depth overscan, cropped to the unchanged child/swap-chain
       size by the blur pass, before unblurred Direct2D overlays. Size16; pixels
       0..64 physical pixels on EACH edge; reserved0. Default0 preserves legacy
       behavior. For seam-safe five-tap blur use pixels >= ceil(blur_pixels).
       Frustum/CPU projection/visibility/overlay/PNG coordinates remain visible-
       surface coordinates. Supports all projection modes. UI thread; reset and
       resize retain state. Allocation happens on render; target failures remain
       visible via existing diagnostics. Internal extents must fit D3D11 limits. */
    typedef struct ag_scene_guard_options
    {
        uint32_t size, pixels, reserved[2];
    } ag_scene_guard_options;
    AG_API ag_result ag_scene_guard_set(ag_handle scene, const ag_scene_guard_options *options);
    AG_API ag_result ag_scene_guard_get(ag_handle scene, ag_scene_guard_options *options);
    /* Bulk CPU projection for labels/picking; uses the same current view/projection
       as rendering, without creating a device or reading GPU depth. Output x/y are
       Scene-client-local DIPs (+Y down). Depth is dot(world-eye,normalize(target-eye))
       in world units, NOT Euclidean distance or nonlinear device depth. Visibility
       is frustum membership only, not terrain/mesh occlusion. Max65536 points, finite
       input components, disjoint input/output buffers. No pointers retained or per-
       point allocation. Invalid requests leave output untouched. Nonprojectable
       arithmetic (including perspective camera plane) returns x=y=0, VALID cleared;
       depth remains signed if finite, otherwise0. Hidden nonzero-size clients work;
       a zero-size client fails with outputs unchanged. Owning UI thread only. */
    AG_API ag_result ag_scene_project(ag_handle scene, const ag_vec3 *points, uint32_t count,
                                      ag_scene_projected_point *output);
#ifdef __cplusplus
}
#endif
