#pragma once
#include "scene_translucent.h"
#ifdef __cplusplus
extern "C"
{
#endif
    /* Independent optional vertex fog for translucent slot0..3 (water uses0).
       Default disabled, white fog. Size24; enabled0/1; finite RGBA channels [0,1],
       fog_color.a validated but ignored. When enabled, vertex color.a is an
       interpolated fog WEIGHT [0,1], not material opacity. Shader uses:
       RGB=lerp(materialRGB,fogRGB,f), A=materialFresnelAlpha*(1-f).
       f0 preserves existing pixels; f1 is fully transparent, revealing the scene.
       Disabled retains all existing translucent/material/alpha acceptance semantics.
       Enabling validates stored weights; later mesh updates validate before commit.
       Each layer remains independent of terrain fog and the other three layers.
       CPU settings survive mesh replacement/clear, camera, resize and device reset.
       UI thread only; failed validation changes no state. No input pointer retained. */
    typedef struct ag_scene_translucent_fog_options
    {
        uint32_t size, enabled;
        ag_color fog_color;
    } ag_scene_translucent_fog_options;
    AG_API ag_result ag_scene_translucent_fog_get(ag_handle scene, uint32_t layer,
                                                  ag_scene_translucent_fog_options *options);
    AG_API ag_result ag_scene_translucent_fog_set(ag_handle scene, uint32_t layer,
                                                  const ag_scene_translucent_fog_options *options);
#ifdef __cplusplus
}
#endif
