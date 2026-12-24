#pragma once
#include "ass_graphics.h"
#ifdef __cplusplus
extern "C"
{
#endif
    /* Opt-in ABI1 input. Replaces legacy input registration; NULL unregisters.
       UI thread. Callbacks never nest; do not pump messages, destroy source/ancestors,
       or replace registration from a callback. Submit snapshots and post app work.
       Window::run routes pointer-wheel/gesture keys without changing text focus. */
    enum ag_canvas_event_kind
    {
        AG_CANVAS_EVENT_PRESS = 1,
        AG_CANVAS_EVENT_RELEASE = 2,
        AG_CANVAS_EVENT_CANCEL = 3,
        AG_CANVAS_EVENT_MOVE = 4,
        AG_CANVAS_EVENT_LEAVE = 5,
        AG_CANVAS_EVENT_WHEEL = 6,
        AG_CANVAS_EVENT_KEY = 7,
        AG_CANVAS_EVENT_FRAME = 8
    };
    enum ag_canvas_button
    {
        AG_CANVAS_BUTTON_NONE = 0,
        AG_CANVAS_BUTTON_LEFT = 1,
        AG_CANVAS_BUTTON_RIGHT = 2
    };
    enum ag_canvas_modifier
    {
        AG_CANVAS_MOD_SHIFT = 1,
        AG_CANVAS_MOD_CONTROL = 2,
        AG_CANVAS_MOD_ALT = 4
    };
    enum ag_canvas_cancel_reason
    {
        AG_CANVAS_CANCEL_CALLER = 1,
        AG_CANVAS_CANCEL_LEAVE = 2,
        AG_CANVAS_CANCEL_CAPTURE = 3,
        AG_CANVAS_CANCEL_FOCUS = 4,
        AG_CANVAS_CANCEL_ESCAPE = 5,
        AG_CANVAS_CANCEL_WINDOW = 6,
        AG_CANVAS_CANCEL_TARGET = 7,
        AG_CANVAS_CANCEL_REGISTRATION = 8,
        AG_CANVAS_CANCEL_DISPOSE = 9
    };
    enum ag_canvas_interaction_flags
    {
        AG_CANVAS_NOTIFY_FRAME = 1
    };
    typedef struct ag_canvas_event
    {
        uint32_t size, version, kind, button, buttons, modifiers; /* button changes for PRESS/RELEASE; initiating button for CANCEL; otherwise0 */
        ag_point position;                /* signed canvas-client DIPs; no drawing transform applied */
        int32_t wheel_delta;              /* signed native raw delta, including partial +/-30 detents */
        uint32_t key, key_action, reason; /* virtual key; 1=down,2=up; cancel reason */
        uint64_t gesture_id;              /* monotonically increasing per canvas; 0 outside gesture */
        ag_canvas_render_state render;    /* populated only for FRAME */
    } ag_canvas_event;
    typedef void(__cdecl *ag_canvas_interaction_fn)(void *user, const ag_canvas_event *event);
    typedef struct ag_canvas_interaction_desc
    {
        uint32_t size, version, flags, cycle_key, flip_key, reserved; /* keys 0=disabled, otherwise VK */
        ag_canvas_interaction_fn callback;
        void *user;
    } ag_canvas_interaction_desc;
    /* First initiating button wins; other-button transitions never create another
       gesture. Leave/outside cancels with no rearm until a fresh press. Capture
       acquisition failure emits no press. Hover/leave never capture or take focus.
       Escape and modifier changes are routed only while captured. Configured cycle/
       flip key downs suppress repeats; normal traversal/shortcuts remain outside it.
       FRAME is posted/coalesced, carries latest snapshot/generation/error evidence,
       and is not physical-display proof. No idle polling or timer is introduced. */
    AG_API ag_result ag_canvas_interaction_set(ag_handle canvas, const ag_canvas_interaction_desc *desc);
    AG_API ag_result ag_canvas_interaction_cancel(ag_handle canvas);
#ifdef __cplusplus
}
#endif
