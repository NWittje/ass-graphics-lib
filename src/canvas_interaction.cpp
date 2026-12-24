#include "internal.hpp"
#include "canvas_pointer.hpp"
#include <ass_graphics/canvas_interaction.h>
#include <windowsx.h>
namespace ag
{
namespace
{
constexpr UINT frame_message = WM_APP + 0x3a8;
constexpr wchar_t interaction_property[] = L"ASS.Graphics.CanvasInteraction.1";
thread_local Surface *dispatch_source{};
uint32_t modifiers() noexcept
{
    return (GetKeyState(VK_SHIFT) < 0 ? AG_CANVAS_MOD_SHIFT : 0u) |
           (GetKeyState(VK_CONTROL) < 0 ? AG_CANVAS_MOD_CONTROL : 0u) |
           (GetKeyState(VK_MENU) < 0 ? AG_CANVAS_MOD_ALT : 0u);
}
uint32_t buttons(WPARAM w) noexcept
{
    return (w & MK_LBUTTON ? 1u : 0u) | (w & MK_RBUTTON ? 2u : 0u);
}
} // namespace
struct CanvasInteraction
{
    Surface *source;
    ag_canvas_interaction_desc desc;
    struct Observer
    {
        HWND window, parent;
    };
    std::vector<Observer> observers;
    ag_point last{};
    uint64_t gesture{};
    uint32_t initiating{}, held{}, mods{};
    bool active{}, tracking{}, right_consumed{}, frame_pending{}, terminal_pending{}, frame_deferred{};
    HWND gesture_parent{};
    ag_canvas_event terminal{};
    explicit CanvasInteraction(Surface *s, const ag_canvas_interaction_desc &d) : source(s), desc(d) {}
    ~CanvasInteraction()
    {
        detach();
    }
    ag_canvas_event event(uint32_t kind) const noexcept
    {
        ag_canvas_event e{};
        e.size = sizeof(e);
        e.version = 1;
        e.kind = kind;
        e.button = active && kind<=AG_CANVAS_EVENT_CANCEL ? initiating : 0;
        e.buttons = held;
        e.modifiers = mods;
        e.position = last;
        e.gesture_id = active ? gesture : 0;
        return e;
    }
    void emit(ag_canvas_event e) noexcept
    {
        if (source->pointer_dispatch_depth)
        {
            // Native cancellation may arrive synchronously from a PRESS callback. Only
            // that terminal is deferred; callers must not pump or inject input in callbacks.
            if (e.kind == AG_CANVAS_EVENT_CANCEL || e.kind == AG_CANVAS_EVENT_RELEASE)
            {
                terminal = e;
                terminal_pending = true;
            }
            return;
        }
        ++source->pointer_dispatch_depth;
        auto previous = dispatch_source;
        dispatch_source = source;
        try
        {
            desc.callback(desc.user, &e);
        }
        catch (...)
        {
            source->last_result = E_FAIL;
            finish(AG_CANVAS_EVENT_CANCEL, AG_CANVAS_CANCEL_CALLER);
        }
        dispatch_source = previous;
        --source->pointer_dispatch_depth;
        if (terminal_pending)
        {
            auto pending = terminal;
            terminal_pending = false;
            emit(pending);
        }
        if (frame_deferred)
        {
            frame_deferred = false;
            PostMessageW(source->hwnd, frame_message, WPARAM(source->interaction_serial), 0);
        }
    }
    void detach() noexcept
    {
        for (auto o : observers)
            RemoveWindowSubclass(o.window, observe, reinterpret_cast<UINT_PTR>(this));
        observers.clear();
    }
    bool enabled() const noexcept
    {
        auto hwnd = source->hwnd;
        RECT r{};
        if (!hwnd || !IsWindowVisible(hwnd) || !GetClientRect(hwnd, &r) || r.right <= 0 || r.bottom <= 0 ||
            IsIconic(GetAncestor(hwnd, GA_ROOT)))
            return false;
        for (auto h = hwnd; h; h = GetParent(h))
            if (!IsWindowEnabled(h))
                return false;
        return true;
    }
    bool inside(POINT p) const noexcept
    {
        RECT r{};
        return GetClientRect(source->hwnd, &r) && PtInRect(&r, p);
    }
    void track() noexcept
    {
        if (!tracking)
        {
            TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, source->hwnd, 0};
            tracking = TrackMouseEvent(&t) != FALSE;
        }
    }
    void finish(uint32_t kind, uint32_t reason = 0) noexcept
    {
        if (!active)
            return;
        auto e = event(kind);
        e.reason = reason;
        active = false;
        detach();
        if (GetCapture() == source->hwnd)
            ReleaseCapture();
        emit(e);
    }
    static LRESULT CALLBACK observe(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR raw) noexcept
    {
        auto self = reinterpret_cast<CanvasInteraction *>(raw);
        auto s = self->source;
        // Observer dispatch itself retains teardown exclusion until DefSubclassProc
        // returns, including callbacks caused by ancestor destruction.
        ++s->pointer_dispatch_depth;
        bool cancel = (m == WM_SHOWWINDOW && !w) || (m == WM_ENABLE && !w) || m == WM_CANCELMODE ||
                      m == WM_NCDESTROY || m == WM_KILLFOCUS || m == WM_SIZE || m == WM_DPICHANGED ||
                      (m == WM_ACTIVATE && LOWORD(w) == WA_INACTIVE) || (m == WM_ACTIVATEAPP && !w);
        if (m == WM_WINDOWPOSCHANGING)
        {
            auto pos = reinterpret_cast<WINDOWPOS *>(l);
            cancel = cancel || bool(pos->flags & SWP_HIDEWINDOW);
        }
        if (m == WM_WINDOWPOSCHANGED)
            for (auto o : self->observers)
                if (o.window == h && GetParent(h) != o.parent)
                    cancel = true;
        if (cancel)
            self->finish(AG_CANVAS_EVENT_CANCEL,
                         m == WM_KILLFOCUS ? AG_CANVAS_CANCEL_FOCUS : AG_CANVAS_CANCEL_WINDOW);
        if (m == WM_NCDESTROY)
            RemoveWindowSubclass(h, observe, id);
        auto result = DefSubclassProc(h, m, w, l);
        --s->pointer_dispatch_depth;
        if (!s->pointer_dispatch_depth && self->terminal_pending)
        {
            auto pending = self->terminal;
            self->terminal_pending = false;
            self->emit(pending);
        }
        return result;
    }
    void begin(uint32_t button, POINT p, WPARAM w)
    {
        if (active || source->callback_active() || !enabled() || !inside(p))
            return;
        source->pointer_busy = true;
        try
        {
            auto add = [&](HWND h)
            {
                for (auto o : observers)
                    if (o.window == h)
                        return;
                observers.push_back({h, GetParent(h)});
                wincheck(SetWindowSubclass(h, observe, reinterpret_cast<UINT_PTR>(this),
                                           reinterpret_cast<DWORD_PTR>(this)),
                         L"Canvas gesture observation failed");
            };
            for (auto h = GetParent(source->hwnd); h; h = GetParent(h))
                add(h);
            auto focus = GetFocus();
            if (focus && focus != source->hwnd &&
                GetAncestor(focus, GA_ROOT) == GetAncestor(source->hwnd, GA_ROOT))
                add(focus);
            SetCapture(source->hwnd);
            if (GetCapture() != source->hwnd || !enabled())
            {
                if (GetCapture() == source->hwnd)
                    ReleaseCapture();
                detach();
                source->pointer_busy = false;
                return;
            }
            last = canvas_local_point(p.x, p.y, dpi(source->hwnd));
            mods =
                (w & MK_SHIFT ? 1u : 0u) | (w & MK_CONTROL ? 2u : 0u) | (GetKeyState(VK_MENU) < 0 ? 4u : 0u);
            held = buttons(w) | button;
            initiating = button;
            gesture_parent = GetParent(source->hwnd);
            gesture = ++source->interaction_sequence;
            active = true;
            right_consumed = button == AG_CANVAS_BUTTON_RIGHT;
            track();
            source->pointer_busy = false;
            emit(event(AG_CANVAS_EVENT_PRESS));
        }
        catch (...)
        {
            detach();
            source->pointer_busy = false;
            throw;
        }
    }
    bool key(UINT m, WPARAM w, LPARAM l) noexcept
    {
        if (!active)
            return false;
        bool down = m == WM_KEYDOWN || m == WM_SYSKEYDOWN;
        uint32_t bit = w == VK_SHIFT || w == VK_LSHIFT || w == VK_RSHIFT         ? AG_CANVAS_MOD_SHIFT
                       : w == VK_CONTROL || w == VK_LCONTROL || w == VK_RCONTROL ? AG_CANVAS_MOD_CONTROL
                       : w == VK_MENU || w == VK_LMENU || w == VK_RMENU          ? AG_CANVAS_MOD_ALT
                                                                                 : 0;
        if (w == VK_ESCAPE)
        {
            if (down)
                finish(AG_CANVAS_EVENT_CANCEL, AG_CANVAS_CANCEL_ESCAPE);
            return true;
        }
        if (!bit && w != desc.cycle_key && w != desc.flip_key)
            return false;
        if (!down || !(l & (LPARAM(1) << 30)))
        {
            mods = modifiers();
            if (bit)
            {
                if (down)
                    mods |= bit;
                // On key-up another physical Shift/Ctrl/Alt may still be held;
                // modifiers() already reflects the aggregate queued-key state.
            }
            auto e = event(AG_CANVAS_EVENT_KEY);
            e.key = uint32_t(w);
            e.key_action = down ? 1u : 2u;
            emit(e);
        }
        return true;
    }
    bool message(UINT m, WPARAM w, LPARAM l, LRESULT &result, bool routed = false) noexcept
    {
        result = 0;
        if (m == WM_MOUSEWHEEL && !routed)
        {
            GUITHREADINFO gui{sizeof(gui)};
            if (GetGUIThreadInfo(GetCurrentThreadId(), &gui) &&
                (gui.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE)))
                return false;
            POINT screen{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            if (WindowFromPoint(screen) != source->hwnd)
                return false;
        }
        if (m == frame_message)
        {
            if (uint64_t(w) != source->interaction_serial || !frame_pending)
                return true;
            if (source->pointer_dispatch_depth)
            {
                frame_deferred = true;
                return true;
            }
            frame_pending = false;
            auto e = event(AG_CANVAS_EVENT_FRAME);
            e.button = e.buttons = 0;
            e.gesture_id = 0;
            e.render = {sizeof(e.render), 1};
            if (SUCCEEDED(ag_canvas_state(source, &e.render)))
                emit(e);
            return true;
        }
        if (m == WM_KEYDOWN || m == WM_KEYUP || m == WM_SYSKEYDOWN || m == WM_SYSKEYUP)
            return key(m, w, l);
        const bool down =
            m == WM_LBUTTONDOWN || m == WM_LBUTTONDBLCLK || m == WM_RBUTTONDOWN || m == WM_RBUTTONDBLCLK;
        const bool up = m == WM_LBUTTONUP || m == WM_RBUTTONUP;
        if (down)
        {
            POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            auto button = m == WM_LBUTTONDOWN || m == WM_LBUTTONDBLCLK ? 1u : 2u;
            if (active)
            {
                held = buttons(w) | button;
                return true;
            }
            auto before = source->interaction_sequence;
            auto hr = api([&] { begin(button, p, w); });
            source->record_nonpaint(hr);
            return before != source->interaction_sequence || right_consumed;
        }
        if (up || m == WM_MOUSEMOVE || m == WM_MOUSEWHEEL)
        {
            POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            if (m == WM_MOUSEWHEEL)
                ScreenToClient(source->hwnd, &p);
            last = canvas_local_point(p.x, p.y, dpi(source->hwnd));
            held = buttons(w);
            mods =
                (w & MK_SHIFT ? 1u : 0u) | (w & MK_CONTROL ? 2u : 0u) | (GetKeyState(VK_MENU) < 0 ? 4u : 0u);
            if (active && (!inside(p) || !enabled() || GetCapture() != source->hwnd))
            {
                finish(AG_CANVAS_EVENT_CANCEL, AG_CANVAS_CANCEL_LEAVE);
                return true;
            }
            if (up)
            {
                auto b = m == WM_LBUTTONUP ? 1u : 2u;
                if (active)
                {
                    if (initiating == b)
                        finish(AG_CANVAS_EVENT_RELEASE);
                    return true;
                }
                return b == 2 && right_consumed;
            }
            if (m == WM_MOUSEMOVE)
            {
                if (enabled() && inside(p))
                {
                    track();
                    emit(event(AG_CANVAS_EVENT_MOVE));
                }
                return true;
            }
            if (enabled() && inside(p))
            {
                auto e = event(AG_CANVAS_EVENT_WHEEL);
                e.wheel_delta = GET_WHEEL_DELTA_WPARAM(w);
                emit(e);
                return true;
            }
            return false;
        }
        if (m == WM_MOUSELEAVE)
        {
            tracking = false;
            finish(AG_CANVAS_EVENT_CANCEL, AG_CANVAS_CANCEL_LEAVE);
            emit(event(AG_CANVAS_EVENT_LEAVE));
            return true;
        }
        if (m == WM_CONTEXTMENU && l != -1 && right_consumed)
        {
            right_consumed = false;
            return true;
        }
        if (m == WM_CAPTURECHANGED)
            finish(AG_CANVAS_EVENT_CANCEL, AG_CANVAS_CANCEL_CAPTURE);
        if (m == WM_KILLFOCUS)
            finish(AG_CANVAS_EVENT_CANCEL, AG_CANVAS_CANCEL_FOCUS);
        if (m == WM_CANCELMODE || (m == WM_ENABLE && !w) || (m == WM_SHOWWINDOW && !w) || m == WM_SIZE ||
            m == WM_DPICHANGED || m == WM_NCDESTROY)
            finish(AG_CANVAS_EVENT_CANCEL, AG_CANVAS_CANCEL_WINDOW);
        if (m == WM_WINDOWPOSCHANGED)
        {
            auto p = reinterpret_cast<WINDOWPOS *>(l);
            if (GetParent(source->hwnd) != gesture_parent || !(p->flags & SWP_NOMOVE) ||
                !(p->flags & SWP_NOSIZE) || (p->flags & SWP_HIDEWINDOW))
                finish(AG_CANVAS_EVENT_CANCEL, AG_CANVAS_CANCEL_WINDOW);
        }
        return false;
    }
    void notify() noexcept
    {
        if (!(desc.flags & AG_CANVAS_NOTIFY_FRAME) || frame_pending || !source->hwnd ||
            source->pointer_disposing)
            return;
        frame_pending =
            PostMessageW(source->hwnd, frame_message, WPARAM(source->interaction_serial), 0) != FALSE;
        if (!frame_pending)
            source->last_result = HRESULT_FROM_WIN32(GetLastError());
    }
};
bool Surface::interaction_message(UINT m, WPARAM w, LPARAM l, LRESULT &result) noexcept
{
    auto owner = interaction;
    return owner && owner->message(m, w, l, result);
}
void Surface::interaction_cancel(uint32_t reason) noexcept
{
    auto owner = interaction;
    if (owner)
        owner->finish(AG_CANVAS_EVENT_CANCEL, reason);
}
void Surface::interaction_notify() noexcept
{
    if (interaction)
        interaction->notify();
}
void Surface::interaction_dispose() noexcept
{
    if (!interaction)
        return;
    auto previous = pointer_busy;
    pointer_busy = true;
    interaction_cancel(AG_CANVAS_CANCEL_DISPOSE);
    if (hwnd && GetPropW(hwnd, interaction_property) == this)
        RemovePropW(hwnd, interaction_property);
    interaction.reset();
    ++interaction_serial;
    pointer_busy = previous;
}
bool canvas_interaction_blocks_destroy(Object *p) noexcept
{
    return dispatch_source && (p == dispatch_source || p == dispatch_source->context ||
                               (p->hwnd && dispatch_source->hwnd && IsChild(p->hwnd, dispatch_source->hwnd)));
}
bool canvas_interaction_route(MSG &m) noexcept
{
    if (m.message != WM_MOUSEWHEEL && m.message != WM_KEYDOWN && m.message != WM_KEYUP &&
        m.message != WM_SYSKEYDOWN && m.message != WM_SYSKEYUP)
        return false;
    auto captured = static_cast<Surface *>(GetPropW(GetCapture(), interaction_property));
    if (m.message == WM_MOUSEWHEEL)
    {
        GUITHREADINFO gui{sizeof(gui)};
        if (GetGUIThreadInfo(GetCurrentThreadId(), &gui) &&
            (gui.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE)))
            return false;
        POINT p{GET_X_LPARAM(m.lParam), GET_Y_LPARAM(m.lParam)};
        auto hit = WindowFromPoint(p);
        if (!hit || GetWindowThreadProcessId(hit, nullptr) != GetCurrentThreadId())
            return false;
        auto target = static_cast<Surface *>(GetPropW(hit, interaction_property));
        if (!target || !target->interaction || !target->interaction->enabled() ||
            GetAncestor(hit, GA_ROOT) != GetAncestor(m.hwnd, GA_ROOT))
            return false;
        if (captured && captured != target)
            return false;
        LRESULT result{};
        auto owner = target->interaction;
        return owner->message(m.message, m.wParam, m.lParam, result, true);
    }
    if (captured && captured->interaction &&
        GetAncestor(m.hwnd, GA_ROOT) == GetAncestor(captured->hwnd, GA_ROOT) &&
        (m.message == WM_KEYDOWN || m.message == WM_KEYUP || m.message == WM_SYSKEYDOWN ||
         m.message == WM_SYSKEYUP))
        return captured->interaction->key(m.message, m.wParam, m.lParam);
    return false;
}
static_assert(sizeof(ag_canvas_event) == 112 && sizeof(ag_canvas_interaction_desc) == 40);
} // namespace ag
using namespace ag;
ag_result ag_canvas_interaction_set(ag_handle h, const ag_canvas_interaction_desc *desc)
{
    return api(
        [&]
        {
            auto p = get<Surface>(h, Kind::Canvas);
            p->ui();
            require(!p->callback_active(), L"Canvas interaction is busy", HRESULT_FROM_WIN32(ERROR_BUSY));
            require(IsWindow(p->hwnd), L"Canvas window no longer exists");
            if (desc)
                require(
                    desc->size == sizeof(*desc) && desc->version == 1 &&
                        !(desc->flags & ~AG_CANVAS_NOTIFY_FRAME) && !desc->reserved && desc->callback &&
                        desc->cycle_key <= 255 && desc->flip_key <= 255 &&
                        (!desc->cycle_key || (desc->cycle_key != desc->flip_key &&
                                              desc->cycle_key != VK_ESCAPE && desc->cycle_key != VK_SHIFT &&
                                              desc->cycle_key != VK_CONTROL && desc->cycle_key != VK_MENU)) &&
                        (!desc->flip_key || (desc->flip_key != VK_ESCAPE && desc->flip_key != VK_SHIFT &&
                                             desc->flip_key != VK_CONTROL && desc->flip_key != VK_MENU)),
                    L"Invalid canvas interaction descriptor");
            auto next = desc ? std::make_shared<CanvasInteraction>(p, *desc) : nullptr;
            p->pointer_busy = true;
            p->cancel_pointer();
            p->interaction_cancel(AG_CANVAS_CANCEL_REGISTRATION);
            p->interaction_dispose();
            p->pointer_callback = nullptr;
            p->pointer_user = nullptr;
            p->interaction = std::move(next);
            ++p->interaction_serial;
            p->pointer_busy = false;
            if (p->interaction)
            {
                if (!SetPropW(p->hwnd, interaction_property, p))
                {
                    auto failure = GetLastError();
                    p->interaction_dispose();
                    check(HRESULT_FROM_WIN32(failure), L"Canvas interaction property failed");
                }
                p->interaction_notify();
            }
        });
}
ag_result ag_canvas_interaction_cancel(ag_handle h)
{
    return api(
        [&]
        {
            auto p = get<Surface>(h, Kind::Canvas);
            p->ui();
            p->interaction_cancel(AG_CANVAS_CANCEL_CALLER);
        });
}
