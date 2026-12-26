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
    /* Explicit opt-ins for existing AG controls. All text is copied, never markup.
       Callbacks use the binding generation and require deferred source mutation. */
    enum ag_ui_control_event_kind
    {
        AG_UI_BEGIN = 1,
        AG_UI_PREVIEW = 2,
        AG_UI_COMMIT = 3,
        AG_UI_CANCEL = 4
    };
    typedef struct ag_ui_control_event
    {
        uint32_t size, version, kind;
        int32_t index; /* swatch index; -1 for custom/current value or slider */
        uint64_t control_id, generation;
        double value; /* percent for slider; unused for swatch */
    } ag_ui_control_event;
    typedef void(__cdecl *ag_ui_control_fn)(void *user, const ag_ui_control_event *event);
    /* AG_SLIDER, range 0..100. Step is 1 or 25. label!=NULL displays an imported
       value literally and hides the thumb until deliberate input. Cancellation
       restores that exact presentation. Bind is silent; use it for all refreshes.
       Existing bounds describe the track; reserve 64 DIP to its right for value. */
    AG_API ag_result ag_ui_slider_bind(ag_handle control, double value, uint32_t step, const wchar_t *label,
                                       uint64_t generation, ag_ui_control_fn callback, void *user);
    enum ag_ui_field_flags
    {
        AG_UI_FIELD_UPPERCASE = 1,
        AG_UI_FIELD_ALPHANUMERIC = 2
    };
    /* AG_EDIT only. cells=3/4: one native Rich Edit field with centred glyphs and
       persistent square separators. ALIGN_CENTER/RIGHT place the fixed cell strip,
       independent of text length. B61214: tested outer sizes158x42 (4),116x42 (3) DIP.
       cells=0: ordinary single-line printable ASCII excluding '|', no application
       length cap (native LONG_MAX-1 resource limit). Whole invalid insertion is
       rejected, not truncated. Empty is valid. Native selection/clipboard remain.
       UIA ValuePattern replacement observes the same repertoire/ASCII uppercase.
       Invalid candidates fail before mutation; AG_TEXT_CHANGED sees canonical text
       once. Valid UIA SetValue retains native reset-undo semantics. Unavailable,
       non-text and empty clipboard payloads leave selection/text/undo untouched.
       Programmatic setters are silent and must also meet the configured repertoire. */
    AG_API ag_result ag_ui_field_configure(ag_handle control, uint32_t cells, uint32_t flags);
    enum ag_ui_control_role
    {
        AG_UI_ROLE_NORMAL = 0,
        AG_UI_ROLE_MUTED = 1,
        AG_UI_ROLE_HEADING = 2,
        AG_UI_ROLE_READONLY = 3,
        AG_UI_ROLE_STACK_BUTTON = 4,
        AG_UI_ROLE_SELECTOR_BUTTON = 5
    };
    AG_API ag_result ag_ui_control_role_set(ag_handle control, uint32_t role);
    enum ag_ui_popup_event_kind
    {
        AG_UI_POPUP_CHOSEN = 1,
        AG_UI_POPUP_ACTION = 2,
        AG_UI_POPUP_DISMISSED = 3,
        AG_UI_POPUP_COPY = 4,
        AG_UI_POPUP_PASTE = 5,
        AG_UI_POPUP_DROP = 6,
        AG_UI_POPUP_DRAG_CANCELLED = 7,
        AG_UI_POPUP_EDIT_ACCEPT = 8,
        AG_UI_POPUP_EDIT_CANCEL = 9
    };
    enum ag_ui_popup_flags
    {
        AG_UI_POPUP_BELOW = 8,
        AG_UI_POPUP_CALLER_DOWN = 16 /* retain caller AG_NAV_DOWN instead of auto-open */
    };
    enum ag_ui_popup_dismiss_reason
    {
        AG_UI_DISMISS_CALLER = 1,
        AG_UI_DISMISS_ESCAPE = 2,
        AG_UI_DISMISS_OUTSIDE = 3,
        AG_UI_DISMISS_LEAVE = 4,
        AG_UI_DISMISS_DEACTIVATE = 5,
        AG_UI_DISMISS_SOURCE = 6,
        AG_UI_DISMISS_REBIND = 7
    };
    typedef struct ag_ui_popup_action
    {
        uint64_t id;
        const wchar_t *label;
    } ag_ui_popup_action;
    typedef struct ag_ui_popup_event
    {
        uint32_t size, version, kind, reason;
        uint64_t popup_id, generation, row_id, action_id, before_id;
    } ag_ui_popup_event;
    typedef void(__cdecl *ag_ui_popup_fn)(void *user, const ag_ui_popup_event *event);
    /* One active transient per UI thread. flags=list flags plus BELOW. Anchor is
       an existing library control. Caller owns meanings, selection and mutation.
       Chosen/action does not auto-close. Close explicitly before another dialog.
       Same-generation bind retains the session and scroll; new generation dismisses
       once with the old generation before binding. UI callbacks cannot rebind source. */
    AG_API ag_result ag_ui_popup_create(ag_handle context, ag_handle anchor, uint64_t id, float width,
                                        float row_height, uint32_t flags, ag_ui_popup_fn callback, void *user,
                                        ag_handle *out);
    AG_API ag_result ag_ui_popup_bind(ag_handle popup, const ag_ui_list_row *rows, uint32_t count,
                                      uint64_t selected, uint64_t generation, const wchar_t *header,
                                      const ag_ui_popup_action *actions, uint32_t action_count);
    /* keyboard:0 pointer,1 keyboard,2 latest source activation. Down on anchor
       opens a keyboard session directly; existing native click callbacks remain. */
    AG_API ag_result ag_ui_popup_show(ag_handle popup, uint32_t keyboard);
    AG_API ag_result ag_ui_popup_close(ag_handle popup);
    /* Compact footer edit. Set is silent. The returned editor is BORROWED:
       ordinary text/focus APIs apply, never destroy/release it. Empty is valid;
       caller validates. Hidden editor does not receive keys. */
    AG_API ag_result ag_ui_popup_edit(ag_handle popup, const wchar_t *text, uint32_t visible,
                                      ag_handle *borrowed_editor);
    typedef struct ag_ui_swatch_item
    {
        uint32_t srgb, reserved;
        const wchar_t *name;
    } ag_ui_swatch_item;
    AG_API ag_result ag_ui_swatch_create(ag_handle context, void *parent, ag_rect bounds, uint64_t id,
                                         ag_ui_control_fn callback, void *user, ag_handle *out);
    /* Opaque 0x00RRGGBB, including black; selected=-1 custom. Up to16 copied items.
       Bind is silent and retires an open old palette. Native button/arrow/Space/
       Enter interaction; deliberate same item returns COMMIT, cancellation CANCEL. */
    AG_API ag_result ag_ui_swatch_bind(ag_handle swatch, uint32_t srgb, const wchar_t *current_name,
                                       const ag_ui_swatch_item *items, uint32_t count, int32_t selected,
                                       uint64_t generation, uint32_t disclosure);
#ifdef __cplusplus
}
#endif
