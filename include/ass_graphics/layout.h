#pragma once
#include "ass_graphics.h"
#ifdef __cplusplus
extern "C"
{
#endif
    typedef struct ag_placement
    {
        ag_handle object;
        ag_rect bounds;
    } ag_placement;
    /* UI-thread sibling geometry commit. All targets must be live child HWNDs
       with the same immediate parent. Bounds use the scalar setter's DIP/group
       conventions; duplicate targets use the last bounds. Hidden stays hidden.
       Commit containers before measuring/placing their children. No borrowed
       array survives the call. Defer participant/ancestor destruction, rebinding
       and recursive layout until return. Native failure is not a rollback.
       Ordinary content paint stays queued; existing parent background erasure
       may run synchronously. This is not an atomic DC/DWM frame snapshot. */
    AG_API ag_result ag_bounds_set_many(const ag_placement *placements, uint32_t count);
#ifdef __cplusplus
}
#endif
