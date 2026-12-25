#pragma once
#include "ass_graphics.h"
#ifdef __cplusplus
extern "C"
{
#endif
    /* ABI1 additions. UI operations require the creating thread except wake_signal.
       IDs/generations are caller identities, never HWNDs or pointers. Callbacks may
       submit data/post work, but must not pump messages or destroy/rebind their source. */
    typedef void(__cdecl *ag_ui_wake_fn)(void *user, uint64_t id);
    /* A token remains safe to signal after unbind/window destruction: signals then
       fail. Coalescing clears before callback entry; a concurrent signal posts a new
       delivery. The caller publishes its queue before signalling, drains it on wake,
       and handles signal failure. Unbind on UI thread before freeing callback state. */
    AG_API ag_result ag_ui_wake_bind(ag_handle window, uint64_t id, ag_ui_wake_fn callback, void *user,
                                     uint64_t *token);
    AG_API ag_result ag_ui_wake_signal(uint64_t token);
    AG_API ag_result ag_ui_wake_unbind(uint64_t token);
    /* Normal Window APIs and the owner's Window::run apply. Owner stays enabled.
       Owned z-order is local to owner; no system-global topmost style. Destroy child
       handles before owner/context. Native owner teardown retires their HWNDs/wakes. */
    AG_API ag_result ag_ui_modeless_create(ag_handle owner, const wchar_t *title, uint32_t width,
                                           uint32_t height, ag_event_fn callback, void *user, ag_handle *out);
    enum ag_ui_list_flags
    {
        AG_UI_LIST_CLIPBOARD = 1,
        AG_UI_LIST_POINTER_PASTE = 2,
        AG_UI_LIST_REORDER = 4
    };
    enum ag_ui_list_event_kind
    {
        AG_UI_LIST_SELECTED = 1,
        AG_UI_LIST_HOVER = 2,
        AG_UI_LIST_ACTIVATED = 3,
        AG_UI_LIST_COPY = 4,
        AG_UI_LIST_PASTE = 5,
        AG_UI_LIST_DROP = 6,
        AG_UI_LIST_DRAG_CANCELLED = 7
    };
    typedef struct ag_ui_list_row
    {
        uint64_t id;                        /* nonzero, unique within binding; zero means no row/end */
        const wchar_t *primary, *secondary; /* copied, full accessible text */
        uint32_t state, reserved;           /* 0 normal,1 muted,2 warning,3 error; selectable */
    } ag_ui_list_row;
    typedef struct ag_ui_list_event
    {
        uint32_t size, version, kind, reserved;
        uint64_t list_id, generation, row_id, before_id;
    } ag_ui_list_event;
    typedef void(__cdecl *ag_ui_list_fn)(void *user, const ag_ui_list_event *event);
    AG_API ag_result ag_ui_list_create(ag_handle context, void *parent, ag_rect bounds, float row_height,
                                       uint64_t list_id, uint32_t flags, ag_ui_list_fn callback, void *user,
                                       ag_handle *out);
    /* <=65535 rows, <=4096 units/string, <=16MiB text. Same-generation refresh
       retains scroll; new generation silently retires hover/press. No user selection
       event from bind. Resource failure may leave an empty list. selected_id=0 none. */
    AG_API ag_result ag_ui_list_bind(ag_handle list, const ag_ui_list_row *rows, uint32_t count,
                                     uint64_t selected_id, uint64_t generation);
    AG_API ag_result ag_ui_list_selection(ag_handle list, uint64_t *selected_id);
#ifdef __cplusplus
}
#endif
