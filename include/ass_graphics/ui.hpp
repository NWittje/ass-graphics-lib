#pragma once
#include "graphics.hpp"
#include "ui.h"
namespace ass::graphics
{
class ModelessWindow final : public Window
{
  public:
    ModelessWindow(Window &owner, const wchar_t *title, uint32_t width, uint32_t height,
                   ag_event_fn callback = nullptr, void *user = nullptr)
    {
        ag_handle h{};
        check(ag_ui_modeless_create(owner.handle(), title, width, height, callback, user, &h));
        own(h, &owner);
    }
};
/* UI-owned binding; copy token(), not this object, to workers. The token can be
   signalled safely after native owner teardown and then reports retirement. */
class UiWake final
{
    uint64_t token_{};

  public:
    UiWake(Window &window, uint64_t id, ag_ui_wake_fn callback, void *user = nullptr)
    {
        check(ag_ui_wake_bind(window.handle(), id, callback, user, &token_));
    }
    UiWake(const UiWake &) = delete;
    UiWake &operator=(const UiWake &) = delete;
    UiWake(UiWake &&other) noexcept : token_(std::exchange(other.token_, 0)) {}
    ~UiWake()
    {
        if (token_)
            ag_ui_wake_unbind(token_);
    }
    uint64_t token() const noexcept
    {
        return token_;
    }
    void unbind()
    {
        check(ag_ui_wake_unbind(token_));
        token_ = 0;
    }
    static ag_result signal(uint64_t token) noexcept
    {
        return ag_ui_wake_signal(token);
    }
};
class UiList final : public Object
{
  public:
    UiList(Context &context, const Object &parent, ag_rect bounds, float row_height, uint64_t id,
           uint32_t flags, ag_ui_list_fn callback, void *user = nullptr)
    {
        ag_handle h{};
        check(ag_ui_list_create(context.handle(), parent.hwnd(), bounds, row_height, id, flags, callback,
                                user, &h));
        own(h, &context, &parent);
    }
    void bind(std::span<const ag_ui_list_row> rows, uint64_t selected, uint64_t generation)
    {
        check(ag_ui_list_bind(handle(), rows.data(), uint32_t(rows.size()), selected, generation));
    }
    uint64_t selection() const
    {
        uint64_t id{};
        check(ag_ui_list_selection(handle(), &id));
        return id;
    }
};
inline void compact_slider(Control &control, double value, uint32_t step, const wchar_t *imported_label,
                           uint64_t generation, ag_ui_control_fn callback, void *user = nullptr)
{
    check(ag_ui_slider_bind(control.handle(), value, step, imported_label, generation, callback, user));
}
inline void literal_field(Control &control, uint32_t cells = 0, uint32_t flags = 0)
{
    check(ag_ui_field_configure(control.handle(), cells, flags));
}
inline void control_role(Control &control, uint32_t role)
{
    check(ag_ui_control_role_set(control.handle(), role));
}
class UiPopup final : public Object
{
  public:
    UiPopup(Context &context, const Object &anchor, uint64_t id, float width, float row_height,
            uint32_t flags, ag_ui_popup_fn callback, void *user = nullptr)
    {
        ag_handle h{};
        check(ag_ui_popup_create(context.handle(), anchor.handle(), id, width, row_height, flags, callback,
                                 user, &h));
        own(h, &context, &anchor);
    }
    void bind(std::span<const ag_ui_list_row> rows, uint64_t selected, uint64_t generation,
              const wchar_t *header = L"", std::span<const ag_ui_popup_action> actions = {})
    {
        check(ag_ui_popup_bind(handle(), rows.data(), uint32_t(rows.size()), selected, generation, header,
                               actions.data(), uint32_t(actions.size())));
    }
    void show(bool keyboard = false)
    {
        check(ag_ui_popup_show(handle(), keyboard));
    }
    void show_from_activation()
    {
        check(ag_ui_popup_show(handle(), 2));
    }
    void close()
    {
        check(ag_ui_popup_close(handle()));
    }
    ag_handle editor(const wchar_t *text, bool visible = true)
    {
        ag_handle h{};
        check(ag_ui_popup_edit(handle(), text, visible, &h));
        return h;
    }
};
class UiSwatch final : public Object
{
  public:
    void visible(bool value)
    {
        check(ag_visible(handle(), value));
    }
    void enabled(bool value)
    {
        check(ag_control_enabled(handle(), value));
    }
    void tooltip(const wchar_t *text)
    {
        check(ag_tooltip_set(handle(), text));
    }
    UiSwatch(Context &context, const Object &parent, ag_rect bounds, uint64_t id, ag_ui_control_fn callback,
             void *user = nullptr)
    {
        ag_handle h{};
        check(ag_ui_swatch_create(context.handle(), parent.hwnd(), bounds, id, callback, user, &h));
        own(h, &context, &parent);
    }
    void bind(uint32_t srgb, const wchar_t *name, std::span<const ag_ui_swatch_item> items, int32_t selected,
              uint64_t generation, bool disclosure = true)
    {
        check(ag_ui_swatch_bind(handle(), srgb, name, items.data(), uint32_t(items.size()), selected,
                                generation, disclosure));
    }
};
} // namespace ass::graphics
