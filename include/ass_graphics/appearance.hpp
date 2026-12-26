#pragma once
#include "ui.hpp"
#include "appearance.h"
namespace ass::graphics
{
class UiAppearance
{
    ag_ui_appearance value_{};

  public:
    UiAppearance()
    {
        check(ag_ui_appearance_defaults(&value_));
    }
    ag_ui_appearance &data() noexcept
    {
        return value_;
    }
    const ag_ui_appearance &data() const noexcept
    {
        return value_;
    }
    static ag_ui_presentation presentation(uint32_t role = AG_UI_AP_AUTO)
    {
        ag_ui_presentation p{};
        check(ag_ui_presentation_defaults(role, &p));
        return p;
    }
    void apply(Object &target, const ag_ui_presentation &style) const
    {
        check(ag_ui_presentation_set(target.handle(), &value_, &style));
    }
    static ag_ui_metrics measure(const Object &target, float width = 0, const wchar_t *text = nullptr)
    {
        ag_ui_metrics m{sizeof(m)};
        check(ag_ui_metrics_get(target.handle(), text, width, &m));
        return m;
    }
};
class UiControl : public Control
{
  public:
    UiControl(Context &context, const Object &parent, const ag_control_desc &desc,
              const UiAppearance &appearance, const ag_ui_presentation &presentation,
              ag_event_fn callback = nullptr, void *user = nullptr)
    {
        ag_handle h{};
        check(ag_ui_control_create(context.handle(), parent.hwnd(), &desc, &appearance.data(), &presentation,
                                   callback, user, &h));
        own(h, &context, &parent);
    }
    void stop_labels(std::span<const ag_ui_slider_label> labels)
    {
        check(ag_ui_slider_labels_set(handle(), labels.data(), uint32_t(labels.size())));
    }
};
inline void ui_icon(Object &target, const Object &path, ag_ui_icon_layout layout)
{
    check(ag_ui_icon_set(target.handle(), path.handle(), &layout));
}
inline void ui_popup_content(UiPopup &popup, const ag_ui_popup_content &content)
{
    check(ag_ui_popup_bind_ex(popup.handle(), &content));
}
} // namespace ass::graphics
