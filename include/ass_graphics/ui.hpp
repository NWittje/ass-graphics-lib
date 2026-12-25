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
} // namespace ass::graphics
