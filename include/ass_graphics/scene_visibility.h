#pragma once
#include "ass_graphics.h"
#ifdef __cplusplus
extern "C"
{
#endif
    enum ag_scene_visibility_limits
    {
        AG_SCENE_VISIBILITY_MAX_DIMENSION = 16384,
        AG_SCENE_VISIBILITY_MAX_PIXELS = 16777216
    };
    /* Synchronous UI-thread GPU visibility image for the current indexed main mesh.
       width/height are PHYSICAL pixels, each1..16384, product<=16777216. Requested
       dimensions set viewport/projection aspect; pass client pixels for screen match.
       output holds capacity uint32 elements (>=width*height); trailing elements stay
       unchanged. Top-left origin, tightly packed row-major IDs: index-triplet k maps
       to k+1, sky0. All main-mesh triangles occlude, regardless of vertex alpha/fog
       or a caller's later owner0 mapping. Same camera, projection, solid/wire fill,
       no-cull raster and strict LESS D24 depth as the opaque pass. No translucent
       layers, sky shader, blur or overlay. No Present, activation, window resize or
       GPU depth readback. Works before first paint and with hidden/zero-size clients.
       Caches one ID/depth/staging extent and shared mesh buffers until reset/resize
       of requested image. Argument validation precedes GPU changes/output writes;
       runtime failures leave output untouched. Caller must supply live writable memory.
       Call once per committed camera/mesh update, not per hover: Map waits for GPU
       completion and copies the IDs synchronously. Inputs/properties are current CPU
       state, not necessarily the last presented frame. No pointer retained. */
    AG_API ag_result ag_scene_read_triangle_ids(ag_handle scene, uint32_t width, uint32_t height,
                                                uint32_t *output, uint32_t capacity);
#ifdef __cplusplus
}
#endif
