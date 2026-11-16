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
