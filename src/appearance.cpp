#include "internal.hpp"
#include <cwctype>
namespace ag
{
namespace
{
ag_color hex(uint32_t c)
{
    return {float(c >> 16 & 255) / 255, float(c >> 8 & 255) / 255, float(c & 255) / 255, 1};
}
COLORREF rgb(ag_color c)
{
    return RGB(BYTE(c.r * 255), BYTE(c.g * 255), BYTE(c.b * 255));
}
float scale(Object *o)
{
    return dpi(o->hwnd) / 96.f;
}
std::wstring caption(Object *o, const wchar_t *text)
{
    if (text)
        return text;
    if (o->presentation)
        return o->presentation->caption;
    std::wstring value(size_t(GetWindowTextLengthW(o->hwnd)) + 1, 0);
    value.resize(GetWindowTextW(o->hwnd, value.data(), int(value.size())));
    return value;
}
} // namespace
UiFrameImage::~UiFrameImage()
{
    if (dc)
    {
        if (original)
            SelectObject(dc, original);
        if (bitmap)
            DeleteObject(bitmap);
        DeleteDC(dc);
    }
}
void ui_frame(Object *owner, HDC destination, RECT bounds, const UiPaint &paint, bool focus)
{
    auto &n = *owner->presentation;
    auto &a = n.profile;
    const auto surface = ui_surface(owner);
    const auto outer = surface == AG_UI_SURFACE_WORK          ? a.workspace
                       : surface == AG_UI_SURFACE_INVERSE     ? a.inverse
                       : surface == AG_UI_SURFACE_MENU_HEADER ? a.menu_header
                       : surface == AG_UI_SURFACE_MENU_FOOTER ? a.menu_footer
                                                              : a.surface;
    if (outer.a != 1)
    {
        ui_box(owner, destination, bounds, paint, focus, false);
        return;
    }
    // Rectangular edit edges are translation-invariant at integer pixel
    // boundaries. Keep exact D2D corner/edge samples rather than rerendering a
    // full-width image for every one-pixel resize. Tiny/non-field frames retain
    // the full raster path; no calculated approximation of fractional strokes.
    const int edge = int(std::ceil(std::max(a.border_width, a.focus_width) * scale(owner))) + 2;
    const bool tiled =
        n.style.role == AG_UI_AP_FIELD && bounds.right >= 2 * edge + 1 && bounds.bottom >= 2 * edge + 1;
    const RECT raster{0, 0, tiled ? 2 * edge + 1 : bounds.right, tiled ? 2 * edge + 1 : bounds.bottom};
    auto &image = n.frame;
    const std::array<ag_color, 6> colors{paint.background, paint.text,  paint.secondary,
                                         paint.border,     paint.focus, outer};
    const auto same = [](ag_color a, ag_color b)
    { return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a; };
    const auto d = dpi(owner->hwnd);
    if (!image.valid || !EqualRect(&image.bounds, &raster) || image.dpi != d || image.focus != focus ||
        !std::equal(colors.begin(), colors.end(), image.colors.begin(), same))
    {
        image.valid = false;
        if (!image.dc)
        {
            image.dc = CreateCompatibleDC(destination);
            wincheck(image.dc != nullptr, L"Edit frame DC unavailable");
        }
        if (!image.bitmap || !EqualRect(&image.bounds, &raster))
        {
            BITMAPINFO info{};
            info.bmiHeader = {sizeof(BITMAPINFOHEADER), raster.right, -raster.bottom, 1, 32, BI_RGB};
            void *pixels{};
            auto bitmap = CreateDIBSection(image.dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
            wincheck(bitmap != nullptr, L"Edit frame bitmap unavailable");
            auto old = static_cast<HBITMAP>(SelectObject(image.dc, bitmap));
            if (image.bitmap)
                DeleteObject(image.bitmap);
            else
                image.original = old;
            image.bitmap = bitmap;
            image.bounds = raster;
        }
        // SaveDC drains earlier GDI copies before D2D writes this same DIB.
        auto saved = SaveDC(image.dc);
        wincheck(saved != 0, L"Edit frame state unavailable");
        try
        {
            ui_box(owner, image.dc, raster, paint, focus, false);
        }
        catch (...)
        {
            RestoreDC(image.dc, saved);
            throw;
        }
        RestoreDC(image.dc, saved);
        image.colors = colors;
        image.dpi = d;
        image.focus = focus;
        image.valid = true;
    }
    if (!tiled)
    {
        wincheck(BitBlt(destination, 0, 0, bounds.right, bounds.bottom, image.dc, 0, 0, SRCCOPY),
                 L"Edit frame copy failed");
        return;
    }
    const int right = bounds.right - edge, bottom = bounds.bottom - edge, source = edge + 1;
    const auto previous = SetStretchBltMode(destination, COLORONCOLOR);
    BOOL copied = BitBlt(destination, 0, 0, edge, edge, image.dc, 0, 0, SRCCOPY);
    copied &= BitBlt(destination, right, 0, edge, edge, image.dc, source, 0, SRCCOPY);
    copied &= BitBlt(destination, 0, bottom, edge, edge, image.dc, 0, source, SRCCOPY);
    copied &= BitBlt(destination, right, bottom, edge, edge, image.dc, source, source, SRCCOPY);
    copied &= StretchBlt(destination, edge, 0, right - edge, edge, image.dc, edge, 0, 1, edge, SRCCOPY);
    copied &=
        StretchBlt(destination, edge, bottom, right - edge, edge, image.dc, edge, source, 1, edge, SRCCOPY);
    copied &= StretchBlt(destination, 0, edge, edge, bottom - edge, image.dc, 0, edge, edge, 1, SRCCOPY);
    copied &=
        StretchBlt(destination, right, edge, edge, bottom - edge, image.dc, source, edge, edge, 1, SRCCOPY);
    SetStretchBltMode(destination, previous);
    wincheck(copied, L"Edit frame edge copy failed");
}
UiPresentation::~UiPresentation()
{
    for (auto h : label_windows)
        if (IsWindow(h))
            DestroyWindow(h);
    if (paint_dc)
    {
        if (paint_original)
            SelectObject(paint_dc, paint_original);
        if (paint_bitmap)
            DeleteObject(paint_bitmap);
        DeleteDC(paint_dc);
    }
}
UiPaintBuffer::UiPaintBuffer(Object *o, HDC destination, RECT r)
    : state(*o->presentation), destination(destination), bounds(r)
{
    state.button_image = false;
    if (!state.paint_dc)
    {
        state.paint_dc = CreateCompatibleDC(destination);
        wincheck(state.paint_dc != nullptr, L"Control paint DC unavailable");
    }
    if (r.right > state.paint_width || r.bottom > state.paint_height || !state.paint_bitmap)
    {
        const int width = r.right > state.paint_width ? std::max(r.right, LONG(state.paint_width * 2))
                                                      : std::max(1, state.paint_width);
        const int height = r.bottom > state.paint_height ? std::max(r.bottom, LONG(state.paint_height * 2))
                                                         : std::max(1, state.paint_height);
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB};
        void *pixels{};
        auto bitmap = CreateDIBSection(state.paint_dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
        wincheck(bitmap != nullptr, L"Control paint bitmap unavailable");
        auto previous = static_cast<HBITMAP>(SelectObject(state.paint_dc, bitmap));
        if (state.paint_bitmap)
            DeleteObject(state.paint_bitmap);
        else
            state.paint_original = previous;
        state.paint_bitmap = bitmap;
        state.paint_width = width;
        state.paint_height = height;
    }
    // SaveDC also drains the thread's prior GDI copy before D2D reuses this DIB.
    saved = SaveDC(state.paint_dc);
    wincheck(saved != 0, L"Control paint state unavailable");
    IntersectClipRect(state.paint_dc, r.left, r.top, r.right, r.bottom);
}
UiPaintBuffer::~UiPaintBuffer()
{
    if (saved)
        RestoreDC(state.paint_dc, saved);
}
void UiPaintBuffer::finish(bool present)
{
    RestoreDC(state.paint_dc, saved);
    saved = 0;
    if (present)
        ui_present(state, destination, bounds);
}
void ui_present(UiPresentation &state, HDC destination, RECT bounds)
{
    const LONG left = std::max(0L, bounds.left), top = std::max(0L, bounds.top);
    if (bounds.right > left && bounds.bottom > top)
        wincheck(BitBlt(destination, left, top, bounds.right - left, bounds.bottom - top, state.paint_dc,
                        left, top, SRCCOPY),
                 L"Control paint copy failed");
}
void ui_fill(Object *owner, HDC dc, RECT r, ag_color color)
{
    if (color.a != 1)
    {
        UiPaintSession draw(owner, dc, r);
        draw.fill(r, color);
        draw.finish();
        return;
    }
    const auto previous = SetDCBrushColor(dc, rgb(color));
    FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    SetDCBrushColor(dc, previous);
}
std::shared_ptr<UiPresentation> ui_copy_presentation(const ag_ui_appearance *a, const ag_ui_presentation *p)
{
    require(a && p && a->size == sizeof(*a) && a->version == 1 && p->size == sizeof(*p) && p->version == 1,
            L"Invalid appearance descriptor");
    require(p->role <= AG_UI_AP_DANGER && p->surface <= AG_UI_SURFACE_MENU_FOOTER &&
                p->font_role < AG_UI_FONT_ROLE_COUNT && p->alignment <= AG_UI_ALIGN_RIGHT &&
                p->segment <= AG_UI_SEGMENT_ONLY && p->disclosure <= AG_UI_DISCLOSURE_RIGHT &&
                !(p->flags & ~127u) && p->expanded <= 1,
            L"Invalid presentation options");
    for (auto f : a->fonts)
        require(finite(f.size) && f.size > 0 && f.size <= 1000 && f.weight >= 100 && f.weight <= 900 &&
                    !(f.flags & ~1u) && !f.reserved,
                L"Invalid appearance font");
    for (auto v : {p->insets.left, p->insets.top, p->insets.right, p->insets.bottom})
        require(finite(v) && v >= 0 && v <= 1000, L"Invalid content inset");
    require(wcsnlen_s(a->font_family, 64) < 64 && a->selected_weight >= 100 && a->selected_weight <= 900,
            L"Invalid appearance family/weight");
    require(finite(p->radius) && p->radius >= -1 && p->radius <= 1000 && !p->reserved && !a->reserved,
            L"Invalid presentation radius/reserved fields");
    for (auto v : {a->radius, a->border_width, a->focus_width, a->icon_gap, a->icon_size, a->disclosure_width,
                   a->row_padding, a->row_rule, a->row_stripe, a->hatch_spacing, a->slider_value_width,
                   a->slider_value_gap, a->slider_stop_height, a->slider_stop_inset, a->slider_thumb,
                   a->slider_track, a->checkbox_extent, a->checkbox_gap})
        require(finite(v) && v >= 0 && v <= 1000, L"Invalid appearance geometry");
    auto n = std::make_shared<UiPresentation>();
    n->profile = *a;
    n->style = *p;
    return n;
}
uint32_t ui_surface(Object *o)
{
    if (!o->presentation)
        return AG_UI_SURFACE_WORK;
    auto role = o->presentation->style.surface;
    if (role)
        return role;
    for (auto h = GetParent(o->hwnd); h; h = GetParent(h))
        if (auto parent = static_cast<Object *>(GetPropW(h, L"ASS.Graphics.Appearance"));
            parent && parent != o && parent->presentation)
            return ui_surface(parent);
    return AG_UI_SURFACE_WORK;
}
UiPaint ui_paint(Object *o, bool selected, bool hot, bool disabled)
{
    auto &n = *o->presentation;
    auto &a = n.profile;
    auto role = n.style.role;
    auto surface = ui_surface(o);
    UiPaint p{surface == AG_UI_SURFACE_WORK          ? a.workspace
              : surface == AG_UI_SURFACE_INVERSE     ? a.inverse
              : surface == AG_UI_SURFACE_MENU_HEADER ? a.menu_header
              : surface == AG_UI_SURFACE_MENU_FOOTER ? a.menu_footer
                                                     : a.surface,
              a.text, a.secondary, a.border, a.focus};
    if (surface == AG_UI_SURFACE_INVERSE)
    {
        p.text = a.inverse_text;
        p.secondary = a.inverse_secondary;
        p.border = a.inverse_border;
        p.focus = a.inverse_focus;
    }
    if (role == AG_UI_AP_PRIMARY)
    {
        p.background = hot ? a.primary_hover : a.accent;
        p.text = a.on_accent;
        p.border = a.accent;
    }
    else if (role == AG_UI_AP_ACCENT)
    {
        p.text = a.accent;
        p.border = a.accent;
        if (hot)
            p.background = a.hover;
    }
    else if (role == AG_UI_AP_DANGER)
    {
        p.text = a.danger;
        p.border = a.danger_border;
        if (hot)
            p.background = a.danger_hover;
    }
    else if (role == AG_UI_AP_BUTTON || role == AG_UI_AP_SWATCH || role == AG_UI_AP_FLAT)
    {
        p.background = role == AG_UI_AP_FLAT              ? (hot ? a.hover : p.background)
                       : surface == AG_UI_SURFACE_INVERSE ? (hot ? a.inverse_hover : a.inverse_button)
                                                          : (hot ? a.hover : a.surface);
        if (hot && surface != AG_UI_SURFACE_INVERSE)
            p.border = a.hover_border;
    }
    if (role == AG_UI_AP_CHECKBOX && hot)
        p.border = a.accent;
    if (selected)
    {
        p.background = surface == AG_UI_SURFACE_INVERSE ? a.inverse_selected : a.selected;
        p.text = surface == AG_UI_SURFACE_INVERSE ? a.inverse_selected_text : a.on_selected;
        p.secondary = a.selected_secondary;
        p.border = surface == AG_UI_SURFACE_INVERSE ? a.inverse_selected_border : a.selected;
    }
    if (n.expanded || n.style.expanded)
    {
        p.background = a.expanded;
        p.text = a.on_expanded;
        p.border = a.expanded;
    }
    if (disabled)
    {
        p.background = a.disabled;
        p.text = a.disabled_text;
        p.secondary = a.disabled_text;
        p.border = a.disabled_border;
    }
    return p;
}
const UiFontData &ui_font(Object *o, uint32_t role, bool selected)
{
    auto &node = *o->presentation;
    auto &a = node.profile;
    role = std::min(role, uint32_t(AG_UI_FONT_ROLE_COUNT - 1));
    const auto device_dpi = dpi(o->hwnd);
    if (node.font_dpi != device_dpi)
    {
        node.font_cache.fill(nullptr);
        node.font_dpi = device_dpi;
    }
    auto &slot = node.font_cache[role * 2 + uint32_t(selected)];
    if (slot)
        return *slot;
    auto f = a.fonts[role];
    const auto wanted = std::wstring(*a.font_family ? a.font_family
                                                    : (!o->context->requested_font_family.empty()
                                                           ? o->context->requested_font_family.c_str()
                                                           : o->context->theme.font_family));
    auto weight = selected ? a.selected_weight : f.weight;
    const auto d = dpi(o->hwnd);
    auto key = std::make_tuple(wanted, uint32_t(std::lround(f.size * 64)), weight, d);
    auto &cache = o->context->ui_fonts;
    if (auto it = cache.find(key); it != cache.end())
    {
        slot = &it->second;
        return *slot;
    }
    auto make = [&](const wchar_t *family, uint32_t w)
    {
        return CreateFontW(-std::max(1, int(std::lround(f.size * d / 96))), 0, 0, 0, int(w), FALSE, FALSE,
                           FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           DEFAULT_PITCH, family);
    };
    std::wstring native_family = wanted;
    bool fallback = false;
    if (_wcsicmp(wanted.c_str(), L"B612") == 0)
        weight = weight >= 550 ? 700 : 400;
    else
    {
        ComPtr<IDWriteFontCollection> system;
        check(static_cast<IDWriteFactory *>(o->context->write.Get())->GetSystemFontCollection(&system, FALSE),
              L"System font collection unavailable");
        UINT32 index{};
        BOOL exists{};
        check(system->FindFamilyName(wanted.c_str(), &index, &exists), L"Font family lookup failed");
        if (exists)
        {
            ComPtr<IDWriteFontFamily> family;
            ComPtr<IDWriteFont> match;
            check(system->GetFontFamily(index, &family), L"Font family unavailable");
            check(family->GetFirstMatchingFont(DWRITE_FONT_WEIGHT(weight), DWRITE_FONT_STRETCH_NORMAL,
                                               DWRITE_FONT_STYLE_NORMAL, &match),
                  L"Font weight unavailable");
            weight = match->GetWeight();
            ComPtr<IDWriteLocalizedStrings> names;
            BOOL found{};
            check(match->GetInformationalStrings(DWRITE_INFORMATIONAL_STRING_WIN32_FAMILY_NAMES, &names,
                                                 &found),
                  L"Native font name unavailable");
            if (found && names)
            {
                UINT32 length{};
                names->GetStringLength(0, &length);
                std::wstring value(length + 1, 0);
                check(names->GetString(0, value.data(), length + 1), L"Native font name failed");
                value.resize(length);
                native_family = std::move(value);
            }
        }
        else
        {
            native_family = L"B612";
            weight = weight >= 550 ? 700 : 400;
            fallback = true;
        }
    }
    HFONT font = make(native_family.c_str(), weight);
    wincheck(font != nullptr, L"Appearance font creation failed");
    auto dc = GetDC(o->hwnd);
    auto old = SelectObject(dc, font);
    wchar_t face[64]{};
    GetTextFaceW(dc, 64, face);
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    UiFontData data{};
    data.font = font;
    data.metrics = {f.size,
                    tm.tmAscent * 96.f / d,
                    tm.tmDescent * 96.f / d,
                    tm.tmExternalLeading * 96.f / d,
                    tm.tmHeight * 96.f / d,
                    0,
                    uint32_t(tm.tmWeight),
                    uint32_t(fallback)};
    wcsncpy_s(data.metrics.family, face, _TRUNCATE);
    for (int i = 0; i < 10; ++i)
    {
        wchar_t c = wchar_t(L'0' + i);
        SIZE v{};
        GetTextExtentPoint32W(dc, &c, 1, &v);
        data.digits[i] = v.cx;
        data.metrics.digit_advance = std::max(data.metrics.digit_advance, v.cx * 96.f / d);
    }
    SelectObject(dc, old);
    ReleaseDC(o->hwnd, dc);
    slot = &cache.emplace(std::move(key), data).first->second;
    return *slot;
}
float ui_text_width(Object *o, std::wstring_view text, uint32_t role, bool selected)
{
    auto &font = ui_font(o, role, selected);
    auto dc = GetDC(o->hwnd);
    auto old = SelectObject(dc, font.font);
    float result{};
    const bool tabular = o->presentation->profile.fonts[role].flags & AG_UI_FONT_TABULAR;
    for (size_t i = 0; i < text.size();)
    {
        if (tabular && text[i] >= L'0' && text[i] <= L'9')
        {
            result += font.metrics.digit_advance;
            ++i;
        }
        else
        {
            size_t end = i + 1;
            while (end < text.size() && !(tabular && text[end] >= L'0' && text[end] <= L'9'))
                ++end;
            SIZE v{};
            GetTextExtentPoint32W(dc, text.data() + i, int(end - i), &v);
            result += v.cx / scale(o);
            i = end;
        }
    }
    SelectObject(dc, old);
    ReleaseDC(o->hwnd, dc);
    return result;
}
void ui_text(Object *o, HDC dc, RECT box, std::wstring_view text, uint32_t role, ag_color ink,
             uint32_t alignment, bool selected, bool ellipsis, bool wrap)
{
    auto &font = ui_font(o, role, selected);
    const auto saved = SaveDC(dc);
    SelectObject(dc, font.font);
    // Owner/print DCs may carry a prior control's alignment/current position.
    SetTextAlign(dc, TA_LEFT | TA_TOP | TA_NOUPDATECP);
    SetTextColor(dc, rgb(ink));
    SetBkMode(dc, TRANSPARENT);
    IntersectClipRect(dc, box.left, box.top, box.right, box.bottom);
    const auto &f = o->presentation->profile.fonts[role];
    const float s = scale(o);
    const auto width = ui_text_width(o, text, role, selected) * s;
    if (wrap || !(f.flags & AG_UI_FONT_TABULAR) || (ellipsis && width > box.right - box.left))
    {
        const UINT align = alignment == AG_UI_ALIGN_RIGHT    ? DT_RIGHT
                           : alignment == AG_UI_ALIGN_CENTER ? DT_CENTER
                                                             : DT_LEFT;
        DrawTextW(dc, text.data(), int(text.size()), &box,
                  (wrap ? DT_WORDBREAK : DT_SINGLELINE | DT_VCENTER) | DT_NOPREFIX | align |
                      (ellipsis ? DT_END_ELLIPSIS : 0));
    }
    else
    {
        float x = float(box.left) + (alignment == AG_UI_ALIGN_RIGHT    ? box.right - box.left - width
                                     : alignment == AG_UI_ALIGN_CENTER ? (box.right - box.left - width) / 2
                                                                       : 0);
        const int y = box.top + int(std::lround((box.bottom - box.top - font.metrics.line_height * s) / 2));
        for (size_t i = 0; i < text.size();)
        {
            if (text[i] >= L'0' && text[i] <= L'9')
            {
                const auto cell = font.metrics.digit_advance * s;
                const auto glyph = font.digits[text[i] - L'0'];
                TextOutW(dc, int(std::lround(x + (cell - glyph) / 2)), y, text.data() + i, 1);
                x += cell;
                ++i;
            }
            else
            {
                size_t end = i + 1;
                while (end < text.size() && !(text[end] >= L'0' && text[end] <= L'9'))
                    ++end;
                SIZE v{};
                GetTextExtentPoint32W(dc, text.data() + i, int(end - i), &v);
                TextOutW(dc, int(std::lround(x)), y, text.data() + i, int(end - i));
                x += v.cx;
                i = end;
            }
        }
    }
    RestoreDC(dc, saved);
}
D2D1_RECT_F UiPaintSession::rect(RECT r) const
{
    return {float(r.left - bounds.left), float(r.top - bounds.top), float(r.right - bounds.left),
            float(r.bottom - bounds.top)};
}
UiPaintSession::UiPaintSession(Object *o, HDC dc, RECT r) : owner(o), context(o->context), bounds(r)
{
    if (!context->control_dc)
    {
        auto p = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96, 96);
        check(context->d2d->CreateDCRenderTarget(&p, &context->control_dc), L"Control DC target failed");
        check(context->control_dc->CreateSolidColorBrush(D2D1::ColorF(0, 0), &context->control_brush),
              L"Control brush failed");
    }
    target = context->control_dc.Get();
    check(target->BindDC(dc, &r), L"Control DC binding failed");
    target->SetTransform(D2D1::Matrix3x2F::Identity());
    target->BeginDraw();
    active = true;
}
UiPaintSession::~UiPaintSession()
{
    if (active)
    {
        auto hr = target->EndDraw();
        if (FAILED(hr))
        {
            context->control_brush.Reset();
            context->control_dc.Reset();
        }
    }
}
void UiPaintSession::finish()
{
    if (!active)
        return;
    active = false;
    auto hr = target->EndDraw();
    if (FAILED(hr))
    {
        context->control_brush.Reset();
        context->control_dc.Reset();
        check(hr, L"Control painting failed");
    }
}
void UiPaintSession::fill(RECT r, ag_color c)
{
    context->control_brush->SetColor(color(c));
    target->FillRectangle(rect(r), context->control_brush.Get());
}
void UiPaintSession::line(POINT a, POINT b, ag_color c, float width)
{
    context->control_brush->SetColor(color(c));
    target->DrawLine({float(a.x - bounds.left), float(a.y - bounds.top)},
                     {float(b.x - bounds.left), float(b.y - bounds.top)}, context->control_brush.Get(),
                     width * scale(owner));
}
void UiPaintSession::box(RECT r, const UiPaint &p, bool focus, bool joined)
{
    auto &n = *owner->presentation;
    const float s = scale(owner), border = n.profile.border_width * s;
    auto surface = ui_surface(owner);
    auto &a = n.profile;
    fill(r, surface == AG_UI_SURFACE_WORK          ? a.workspace
            : surface == AG_UI_SURFACE_INVERSE     ? a.inverse
            : surface == AG_UI_SURFACE_MENU_HEADER ? a.menu_header
            : surface == AG_UI_SURFACE_MENU_FOOTER ? a.menu_footer
                                                   : a.surface);
    auto original = rect(r);
    target->PushAxisAlignedClip(original, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    auto area = original;
    float radius = (n.style.role == AG_UI_AP_FIELD || n.style.role == AG_UI_AP_PANEL ||
                    n.style.role == AG_UI_AP_LABEL || n.style.role == AG_UI_AP_LIST)
                       ? 0
                       : (n.style.radius >= 0 ? n.style.radius : n.profile.radius) * s;
    if (n.style.role == AG_UI_AP_CHECKBOX)
        radius = std::min(2.f, n.profile.radius) * s;
    auto segment = joined ? n.style.segment : AG_UI_SEGMENT_NONE;
    if (segment == AG_UI_SEGMENT_FIRST || segment == AG_UI_SEGMENT_MIDDLE)
        area.right += radius;
    if (segment == AG_UI_SEGMENT_LAST || segment == AG_UI_SEGMENT_MIDDLE)
        area.left -= radius;
    area.left += border / 2;
    area.top += border / 2;
    area.right -= border / 2;
    area.bottom -= border / 2;
    context->control_brush->SetColor(color(p.background));
    target->FillRoundedRectangle({area, radius, radius}, context->control_brush.Get());
    if (n.style.role != AG_UI_AP_LABEL && n.style.role != AG_UI_AP_PANEL && n.style.role != AG_UI_AP_FLAT)
    {
        context->control_brush->SetColor(color(focus ? p.focus : p.border));
        target->DrawRoundedRectangle({area, radius, radius}, context->control_brush.Get(),
                                     focus ? n.profile.focus_width * s : border);
    }
    if (segment == AG_UI_SEGMENT_MIDDLE || segment == AG_UI_SEGMENT_LAST)
        line({r.left + LONG(std::ceil(border / 2)), r.top}, {r.left + LONG(std::ceil(border / 2)), r.bottom},
             p.border, n.profile.border_width);
    if (focus && (n.style.role == AG_UI_AP_FLAT || n.style.role == AG_UI_AP_PANEL))
    {
        context->control_brush->SetColor(color(p.focus));
        target->DrawRectangle(original, context->control_brush.Get(), n.profile.focus_width * s);
    }
    target->PopAxisAlignedClip();
}
void UiPaintSession::circle(RECT r, ag_color fill_color, ag_color stroke, float width)
{
    auto a = rect(r);
    auto e = D2D1::Ellipse(D2D1::Point2F((a.left + a.right) / 2, (a.top + a.bottom) / 2),
                           (a.right - a.left) / 2, (a.bottom - a.top) / 2);
    context->control_brush->SetColor(color(fill_color));
    target->FillEllipse(e, context->control_brush.Get());
    context->control_brush->SetColor(color(stroke));
    target->DrawEllipse(e, context->control_brush.Get(), width * scale(owner));
}
void UiPaintSession::mark(RECT r, ag_color ink, bool right)
{
    auto a = rect(r);
    const auto cx = (a.left + a.right) / 2, cy = (a.top + a.bottom) / 2;
    const auto s = std::min(scale(owner), std::max(0.f, (a.right - a.left) / 10.f));
    context->control_brush->SetColor(color(ink));
    if (right)
    {
        target->DrawLine({cx - 2 * s, cy - 4 * s}, {cx + 2 * s, cy}, context->control_brush.Get(), 1.5f * s);
        target->DrawLine({cx + 2 * s, cy}, {cx - 2 * s, cy + 4 * s}, context->control_brush.Get(), 1.5f * s);
    }
    else
    {
        target->DrawLine({cx - 5 * s, cy - 3 * s}, {cx, cy + 3 * s}, context->control_brush.Get(), 1.5f * s);
        target->DrawLine({cx, cy + 3 * s}, {cx + 5 * s, cy - 3 * s}, context->control_brush.Get(), 1.5f * s);
    }
}
void UiPaintSession::icon(RECT r, ag_color ink)
{
    auto &n = *owner->presentation;
    if (!n.icon)
        return;
    auto b = n.icon_layout.view_box;
    auto a = rect(r);
    const float factor =
        std::min((a.right - a.left) / (b.right - b.left), (a.bottom - a.top) / (b.bottom - b.top));
    auto m = D2D1::Matrix3x2F::Translation(-b.left, -b.top) * D2D1::Matrix3x2F::Scale(factor, factor) *
             D2D1::Matrix3x2F::Translation((a.left + a.right - (b.right - b.left) * factor) / 2,
                                           (a.top + a.bottom - (b.bottom - b.top) * factor) / 2);
    target->SetTransform(m);
    context->control_brush->SetColor(color(ink));
    if (n.icon_layout.fill)
        target->FillGeometry(n.icon.Get(), context->control_brush.Get());
    if (n.icon_layout.stroke_width > 0)
        target->DrawGeometry(n.icon.Get(), context->control_brush.Get(),
                             n.icon_layout.stroke_width * scale(owner) / factor);
    target->SetTransform(D2D1::Matrix3x2F::Identity());
}
void ui_box(Object *o, HDC dc, RECT r, const UiPaint &p, bool focus, bool joined)
{
    UiPaintSession draw(o, dc, r);
    draw.box(r, p, focus, joined);
    draw.finish();
}
void ui_mark(Object *o, HDC dc, RECT r, ag_color c, bool right)
{
    UiPaintSession draw(o, dc, r);
    draw.mark(r, c, right);
    draw.finish();
}
void ui_icon_draw(Object *o, HDC dc, RECT r, ag_color c)
{
    UiPaintSession draw(o, dc, r);
    draw.icon(r, c);
    draw.finish();
}
void ui_line(Object *o, HDC dc, POINT a, POINT b, ag_color c, float w)
{
    RECT r{std::min(a.x, b.x) - 4, std::min(a.y, b.y) - 4, std::max(a.x, b.x) + 4, std::max(a.y, b.y) + 4};
    UiPaintSession draw(o, dc, r);
    draw.line(a, b, c, w);
    draw.finish();
}
void ui_circle(Object *o, HDC dc, RECT r, ag_color a, ag_color b, float w)
{
    UiPaintSession draw(o, dc, r);
    draw.circle(r, a, b, w);
    draw.finish();
}
void ui_invalidate(Object *o, bool descendants)
{
    if (o->presentation)
        o->presentation->button_image = false;
    if (o->hwnd)
    {
        const bool frame = descendants || (o->presentation && (o->presentation->control_kind == AG_EDIT ||
                                                               o->presentation->control_kind == AG_NUMERIC));
        RedrawWindow(o->hwnd, nullptr, nullptr,
                     RDW_INVALIDATE | (frame ? RDW_FRAME : 0) |
                         (descendants ? RDW_ALLCHILDREN : RDW_NOCHILDREN));
    }
}
void Object::appearance_changed()
{
    if (hwnd)
        wincheck(SetPropW(hwnd, L"ASS.Graphics.Appearance", this), L"Appearance identity unavailable");
    ui_invalidate(this, true);
}
void ui_metrics_base(Object *o, const wchar_t *text, float width, ag_ui_metrics &m)
{
    auto &n = *o->presentation;
    auto &a = n.profile;
    auto s = scale(o);
    RECT r{};
    GetClientRect(o->hwnd, &r);
    const auto w =
        width > 0 ? width : (o->has_bounds ? o->layout_bounds.right - o->layout_bounds.left : r.right / s);
    const float h = o->has_bounds ? o->layout_bounds.bottom - o->layout_bounds.top : r.bottom / s;
    m = {};
    m.size = sizeof(m);
    m.version = 1;
    m.dpi = dpi(o->hwnd);
    m.font = ui_font(o, n.style.font_role).metrics;
    m.secondary = ui_font(o, AG_UI_FONT_SECONDARY).metrics;
    m.border = n.style.role == AG_UI_AP_LABEL || n.style.role == AG_UI_AP_PANEL ? 0 : a.border_width;
    m.icon_reserve =
        n.icon ? n.icon_layout.width + ((n.style.flags & AG_UI_AP_ICON_ONLY) ? 0 : a.icon_gap) : 0;
    m.disclosure_reserve = n.style.disclosure ? a.disclosure_width + a.icon_gap : 0;
    auto label = (n.style.flags & AG_UI_AP_ICON_ONLY) ? std::wstring{} : caption(o, text);
    auto natural = std::max(ui_text_width(o, label, n.style.font_role),
                            ui_text_width(o, label, n.style.font_role, true));
    const auto chrome =
        n.style.insets.left + n.style.insets.right + 2 * m.border + m.icon_reserve + m.disclosure_reserve;
    const float content_height =
        std::max({m.font.line_height, ui_font(o, n.style.font_role, true).metrics.line_height,
                  n.icon ? n.icon_layout.height : 0.f, n.style.disclosure ? 8.f : 0.f});
    m.minimum = {chrome + std::min(natural, m.font.size * 2),
                 content_height + n.style.insets.top + n.style.insets.bottom + 2 * m.border};
    m.preferred = {chrome + natural, m.minimum.y};
    m.control = {0, 0, w, h};
    const float leading = n.icon && n.icon_layout.placement == AG_UI_ICON_LEADING ? m.icon_reserve : 0;
    const float trailing = n.icon && n.icon_layout.placement == AG_UI_ICON_TRAILING ? m.icon_reserve : 0;
    const float left = m.border + n.style.insets.left + leading, top = m.border + n.style.insets.top;
    m.content = {left, top,
                 std::max(left, w - m.border - n.style.insets.right - m.disclosure_reserve - trailing),
                 std::max(top, h - m.border - n.style.insets.bottom)};
    if (n.icon && (n.style.flags & AG_UI_AP_ICON_ONLY))
        m.content = {(w - n.icon_layout.width) / 2, (h - n.icon_layout.height) / 2,
                     (w + n.icon_layout.width) / 2, (h + n.icon_layout.height) / 2};
    m.baseline = (m.content.top + m.content.bottom - m.font.line_height) / 2 + m.font.ascent;
    if (GetWindowLongPtrW(o->hwnd, GWL_STYLE) & WS_VSCROLL)
        m.scrollbar = GetSystemMetricsForDpi(SM_CXVSCROLL, m.dpi) / s;
}
void Object::appearance_metrics(const wchar_t *text, float width, ag_ui_metrics &m)
{
    ui_metrics_base(this, text, width, m);
}
} // namespace ag
using namespace ag;
ag_result ag_ui_appearance_defaults(ag_ui_appearance *out)
{
    return api(
        [&]
        {
            require(out, L"Null appearance output");
            ag_ui_appearance a{};
            a.size = sizeof(a);
            a.version = 1;
            const float sizes[]{22, 19, 17, 16, 15, 14, 13, 15, 16};
            const uint32_t weights[]{600, 600, 500, 500, 500, 400, 500, 500, 600};
            for (unsigned i = 0; i < AG_UI_FONT_ROLE_COUNT; ++i)
                a.fonts[i] = {sizes[i], weights[i], i == AG_UI_FONT_DATA || i == AG_UI_FONT_VALUE ? 1u : 0u,
                              0};
            a.selected_weight = 600;
            a.workspace = hex(0xf3f6f8);
            a.surface = hex(0xffffff);
            a.inverse = hex(0x163440);
            a.text = hex(0x192e3d);
            a.secondary = hex(0x4d6272);
            a.border = hex(0x9baeba);
            a.rule = hex(0xd3dfe4);
            a.accent = hex(0x006a65);
            a.on_accent = hex(0xffffff);
            a.primary_hover = hex(0x005651);
            a.hover = hex(0xe4f3f0);
            a.hover_border = hex(0x6d9c98);
            a.focus = hex(0x21aa8d);
            a.selected = hex(0x24495a);
            a.on_selected = hex(0xffffff);
            a.selected_secondary = hex(0xd6e7ed);
            a.stripe = hex(0x49d9ab);
            a.expanded = a.accent;
            a.on_expanded = a.on_accent;
            a.inverse_button = hex(0x1f3c4b);
            a.inverse_border = hex(0x537280);
            a.inverse_text = hex(0xf3fbff);
            a.inverse_secondary = hex(0xbbd7e0);
            a.inverse_hover = hex(0x335667);
            a.inverse_selected = hex(0x27564f);
            a.inverse_selected_border = hex(0x53d8ae);
            a.inverse_selected_text = hex(0x96f1d6);
            a.inverse_focus = hex(0xbbf8e7);
            a.disabled = hex(0xe5ebef);
            a.disabled_border = hex(0xc7d1d8);
            a.disabled_text = hex(0x718390);
            a.readonly_surface = a.disabled;
            a.readonly_border = a.disabled_border;
            a.readonly_text = hex(0x5c6e7c);
            a.menu_header = hex(0xf3f8f9);
            a.menu_footer = hex(0xf4f7f9);
            a.inactive = hex(0xeef2f4);
            a.inactive_hatch = hex(0xd6e0e5);
            a.selected_hatch = hex(0x305668);
            a.danger = hex(0x933c35);
            a.danger_hover = hex(0xfff2ef);
            a.danger_border = hex(0xbf807b);
            a.track = hex(0xbfcfd6);
            a.progress = a.accent;
            a.thumb = a.surface;
            a.thumb_border = a.accent;
            a.radius = 7;
            a.border_width = 1;
            a.focus_width = 2;
            a.icon_gap = 7;
            a.icon_size = 18;
            a.disclosure_width = 10;
            a.row_padding = 14;
            a.row_rule = 1;
            a.row_stripe = 4;
            a.hatch_spacing = 6;
            a.slider_value_width = 56;
            a.slider_value_gap = 8;
            a.slider_stop_height = 20;
            a.slider_stop_inset = 14;
            a.slider_thumb = 28;
            a.slider_track = 4;
            a.checkbox_extent = 18;
            a.checkbox_gap = 9;
            *out = a;
        });
}
ag_result ag_ui_presentation_defaults(uint32_t role, ag_ui_presentation *out)
{
    return api(
        [&]
        {
            require(out && role <= AG_UI_AP_DANGER, L"Invalid presentation defaults");
            ag_ui_presentation p{};
            p.size = sizeof(p);
            p.version = 1;
            p.role = role;
            p.surface = AG_UI_SURFACE_INHERIT;
            p.font_role = AG_UI_FONT_ACTION;
            p.alignment = AG_UI_ALIGN_CENTER;
            p.flags = AG_UI_AP_ELLIPSIS;
            p.insets = {11, 5, 11, 5};
            p.radius = -1;
            if (role == AG_UI_AP_LABEL)
            {
                p.font_role = AG_UI_FONT_DATA;
                p.alignment = AG_UI_ALIGN_LEFT;
                p.insets = {};
            }
            if (role == AG_UI_AP_FIELD)
            {
                p.font_role = AG_UI_FONT_DATA;
                p.surface = AG_UI_SURFACE_FIELD;
                p.alignment = AG_UI_ALIGN_AUTO;
            }
            if (role == AG_UI_AP_PANEL)
            {
                p.insets = {};
                p.font_role = AG_UI_FONT_DATA;
            }
            if (role == AG_UI_AP_LIST)
            {
                p.surface = AG_UI_SURFACE_WHITE;
                p.font_role = AG_UI_FONT_DATA;
                p.flags |= AG_UI_AP_HATCH_MUTED;
                p.insets = {14, 8, 14, 8};
            }
            if (role == AG_UI_AP_SWATCH)
            {
                p.surface = AG_UI_SURFACE_WHITE;
                p.font_role = AG_UI_FONT_ACTION;
                p.alignment = AG_UI_ALIGN_LEFT;
                p.disclosure = AG_UI_DISCLOSURE_DOWN;
            }
            if (role == AG_UI_AP_SLIDER)
            {
                p.font_role = AG_UI_FONT_VALUE;
                p.flags = AG_UI_AP_SLIDER_VALUE;
                p.insets = {};
            }
            if (role == AG_UI_AP_CHECKBOX)
            {
                p.alignment = AG_UI_ALIGN_LEFT;
                p.insets = {};
            }
            *out = p;
        });
}
ag_result ag_ui_presentation_set(ag_handle h, const ag_ui_appearance *a, const ag_ui_presentation *p)
{
    return api(
        [&]
        {
            auto o = object(h);
            o->ui();
            require(!ui_blocks_destroy(o), L"Defer appearance source mutation",
                    HRESULT_FROM_WIN32(ERROR_BUSY));
            require(o->kind == Kind::Control || o->kind == Kind::UiList || o->kind == Kind::UiPopup ||
                        o->kind == Kind::UiSwatch,
                    L"Unsupported appearance target");
            auto next = ui_copy_presentation(a, p);
            auto old = o->presentation;
            if (old)
            {
                next->icon = old->icon;
                next->icon_layout = old->icon_layout;
                next->labels = old->labels;
                next->label_values = old->label_values;
                next->label_count = old->label_count;
                next->caption = old->caption;
                next->value_text = old->value_text;
                next->expanded = old->expanded;
            }
            o->presentation = next;
            try
            {
                o->appearance_changed();
            }
            catch (...)
            {
                o->presentation = old;
                throw;
            }
        });
}
ag_result ag_ui_metrics_get(ag_handle h, const wchar_t *text, float width, ag_ui_metrics *out)
{
    return api(
        [&]
        {
            auto o = object(h);
            o->ui();
            require(out && out->size == sizeof(*out) && o->presentation && finite(width) && width >= 0,
                    L"Invalid metrics request");
            o->appearance_metrics(text, width, *out);
        });
}
ag_result ag_ui_icon_set(ag_handle h, ag_handle path, const ag_ui_icon_layout *layout)
{
    return api(
        [&]
        {
            auto o = object(h);
            o->ui();
            require(o->presentation && o->kind == Kind::Control &&
                        (o->presentation->control_kind == AG_BUTTON ||
                         o->presentation->control_kind == AG_LABEL ||
                         o->presentation->control_kind == AG_CHECKBOX) &&
                        !ui_blocks_destroy(o),
                    L"Icon target unavailable/busy");
            if (!path)
            {
                o->presentation->icon.Reset();
                ui_invalidate(o);
                return;
            }
            require(layout && layout->size == sizeof(*layout) && layout->version == 1 &&
                        layout->placement >= 1 && layout->placement <= 2 &&
                        layout->view_box.right > layout->view_box.left &&
                        layout->view_box.bottom > layout->view_box.top && layout->width > 0 &&
                        layout->height > 0 && layout->stroke_width >= 0,
                    L"Invalid icon layout");
            o->presentation->icon = ui_path_geometry(path, o->context);
            o->presentation->icon_layout = *layout;
            ui_invalidate(o);
        });
}
ag_result ag_ui_slider_labels_set(ag_handle h, const ag_ui_slider_label *labels, uint32_t count)
{
    return api(
        [&]
        {
            auto o = object(h);
            o->ui();
            require(o->presentation && o->presentation->control_kind == AG_SLIDER &&
                        (!count || (count == 5 && labels)) && !ui_blocks_destroy(o),
                    L"Invalid slider label binding");
            for (uint32_t i = 0; i < count; ++i)
            {
                require(labels[i].label && std::isfinite(labels[i].value), L"Invalid slider label");
                o->presentation->labels[i] = labels[i].label;
                o->presentation->label_values[i] = labels[i].value;
            }
            o->presentation->label_count = count;
            o->appearance_changed();
        });
}
