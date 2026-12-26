// Native control semantics stay in Control/DefSubclassProc. This opt-in layer
// owns presentation, literal rich storage and associated non-tab-stop captions.
namespace ag
{
namespace
{
struct UiFormatting
{
    Control *owner;
    bool old;
    ComPtr<ITextDocument> document;
    explicit UiFormatting(Control *p) : owner(p), old(p->extra().formatting)
    {
        p->extra().formatting = true;
        ++p->silent_text;
        ComPtr<IRichEditOle> ole;
        if (SendMessageW(p->hwnd, EM_GETOLEINTERFACE, 0, reinterpret_cast<LPARAM>(ole.GetAddressOf())) &&
            SUCCEEDED(ole.As(&document)))
            document->Undo(tomSuspend, nullptr);
    }
    ~UiFormatting()
    {
        if (document)
            document->Undo(tomResume, nullptr);
        --owner->silent_text;
        owner->extra().formatting = old;
    }
};
uint32_t ui_control_role(uint32_t type)
{
    switch (type)
    {
    case AG_LABEL:
        return AG_UI_AP_LABEL;
    case AG_EDIT:
    case AG_NUMERIC:
        return AG_UI_AP_FIELD;
    case AG_PANEL:
        return AG_UI_AP_PANEL;
    case AG_SLIDER:
        return AG_UI_AP_SLIDER;
    case AG_CHECKBOX:
        return AG_UI_AP_CHECKBOX;
    default:
        return AG_UI_AP_BUTTON;
    }
}
bool ui_control_supported(uint32_t type)
{
    return type == AG_LABEL || type == AG_BUTTON || type == AG_EDIT || type == AG_NUMERIC ||
           type == AG_PANEL || type == AG_SLIDER || type == AG_CHECKBOX;
}
} // namespace
UiPaint Control::appearance_colors() const
{
    auto p = ui_paint(const_cast<Control *>(this), bool(style_flags & AG_STYLE_SELECTED),
                      (presentation->hot || ((type == AG_BUTTON || type == AG_CHECKBOX) &&
                                             (SendMessageW(hwnd, BM_GETSTATE, 0, 0) & BST_PUSHED))),
                      !IsWindowEnabled(hwnd));
    if ((type == AG_EDIT || type == AG_NUMERIC) && extension && extension->role == AG_UI_ROLE_READONLY)
    {
        auto &a = presentation->profile;
        p.background = a.readonly_surface;
        p.border = a.readonly_border;
        p.text = a.readonly_text;
    }
    else if (extension && extension->role == AG_UI_ROLE_MUTED)
        p.text = p.secondary;
    return p;
}
RECT Control::native_layout_rect(RECT r) const
{
    if (!presentation || type != AG_SLIDER)
        return Object::native_layout_rect(r);
    const auto &n = *presentation;
    const auto d = dpi(parent);
    const auto stopped = n.style.flags & AG_UI_AP_SLIDER_STOPS;
    const int inset = stopped ? MulDiv(int(std::lround(n.profile.slider_stop_inset * 64)), d, 96 * 64) : 0;
    r.left += inset;
    r.right -= inset;
    if (n.style.flags & AG_UI_AP_SLIDER_VALUE)
        r.right -= int(std::lround((n.profile.slider_value_width + n.profile.slider_value_gap) * d / 96.f));
    if (stopped)
        r.bottom -= int(std::lround(n.profile.slider_stop_height * d / 96.f));
    r.right = std::max(r.left + 1, r.right);
    r.bottom = std::max(r.top + 1, r.bottom);
    // Public bounds describe the group, not the native trackbar body. Retain its
    // established height on ordinary placement instead of sizing it twice.
    if (n.slider_geometry && n.slider_dpi == d && n.slider_body_height > 0 &&
        n.slider_area_height == r.bottom - r.top)
    {
        r.top += int(std::lround((r.bottom - r.top) * .5f - n.slider_first.y));
        r.bottom = r.top + n.slider_body_height;
    }
    return r;
}
LRESULT Control::appearance_literal_set(const wchar_t *input)
{
    std::wstring text = input ? input : L"";
    if (extension && extension->field)
    {
        if (!extension->valid(text))
            return FALSE;
        if (extension->field_flags & AG_UI_FIELD_UPPERCASE)
            for (auto &c : text)
                if (c >= L'a' && c <= L'z')
                    c -= 32;
    }
    struct Stream
    {
        const BYTE *bytes;
        size_t length{}, offset{};
    };
    Stream source{reinterpret_cast<const BYTE *>(text.data()), text.size() * sizeof(wchar_t), 0};
    EDITSTREAM stream{};
    stream.dwCookie = reinterpret_cast<DWORD_PTR>(&source);
    stream.pfnCallback = [](DWORD_PTR value, LPBYTE out, LONG count, LONG *copied) -> DWORD
    {
        auto &s = *reinterpret_cast<Stream *>(value);
        auto bytes = std::min(s.length - s.offset, size_t(std::max(0L, count)));
        memcpy(out, s.bytes + s.offset, bytes);
        s.offset += bytes;
        *copied = LONG(bytes);
        return 0;
    };
    {
        UiFormatting guard(this);
        presentation->formatting = true;
        SendMessageW(hwnd, EM_STREAMIN, SF_TEXT | SF_UNICODE, reinterpret_cast<LPARAM>(&stream));
        presentation->formatting = false;
    }
    if (stream.dwError)
        return FALSE;
    appearance_text_layout();
    if (extension && extension->field)
    {
        extension->format_field();
        extension->protect_field();
    }
    presentation->caption = read_text();
    if (!silent_text && (event_flags & AG_CONTROL_NOTIFY_TEXT))
        event(AG_TEXT_CHANGED, 0);
    return TRUE;
}
void Control::appearance_text_layout(bool geometry_only)
{
    if (!presentation || (type != AG_EDIT && type != AG_NUMERIC) || presentation->formatting ||
        presentation->composing)
        return;
    auto &n = *presentation;
    const auto d = dpi(hwnd);
    const float s = d / 96.f;
    RECT client{};
    GetClientRect(hwnd, &client);
    RECT format{LONG(std::lround(n.style.insets.left * s)), LONG(std::lround(n.style.insets.top * s)),
                std::max(LONG(std::lround(n.style.insets.left * s)) + 1,
                         client.right - LONG(std::lround(n.style.insets.right * s))),
                std::max(LONG(std::lround(n.style.insets.top * s)) + 1,
                         client.bottom - LONG(std::lround(n.style.insets.bottom * s)))};
    const bool single = !(GetWindowLongPtrW(hwnd, GWL_STYLE) & ES_MULTILINE) &&
                        !(extension && extension->field && extension->cells);
    if (geometry_only && single && n.edit_geometry && n.edit_dpi == d &&
        n.edit_client.bottom == client.bottom)
    {
        if (!EqualRect(&format, &n.edit_format))
            SendMessageW(hwnd, EM_SETRECTNP, 0, reinterpret_cast<LPARAM>(&format));
        n.edit_client = client;
        n.edit_format = format;
        return;
    }
    n.edit_geometry = false;
    n.formatting = true;
    struct Reset
    {
        bool &b;
        ~Reset()
        {
            b = false;
        }
    } reset{n.formatting};
    UiFormatting guard(this);
    n.caption = read_text();
    const auto &font = ui_font(this, n.style.font_role);
    CHARFORMAT2W cf{};
    cf.cbSize = sizeof(cf);
    cf.dwMask = CFM_FACE | CFM_SIZE | CFM_WEIGHT | CFM_COLOR;
    // WM_SETFONT can replace native default character attributes. Retain the
    // restricted-field preflight on both existing text and future insertions.
    if (extension && extension->field)
    {
        cf.dwMask |= CFM_PROTECTED;
        cf.dwEffects |= CFE_PROTECTED;
        SendMessageW(hwnd, EM_SETEVENTMASK, 0, SendMessageW(hwnd, EM_GETEVENTMASK, 0, 0) | ENM_PROTECTED);
    }
    cf.yHeight = LONG(std::lround(font.metrics.size * 15));
    cf.wWeight = WORD(font.metrics.weight);
    cf.crTextColor = RGB(BYTE(appearance_colors().text.r * 255), BYTE(appearance_colors().text.g * 255),
                         BYTE(appearance_colors().text.b * 255));
    wcsncpy_s(cf.szFaceName, font.metrics.family, _TRUNCATE);
    SendMessageW(hwnd, EM_SETCHARFORMAT, SCF_ALL, reinterpret_cast<LPARAM>(&cf));
    SendMessageW(hwnd, EM_SETCHARFORMAT, SCF_DEFAULT, reinterpret_cast<LPARAM>(&cf));
    auto colors = appearance_colors();
    SendMessageW(hwnd, EM_SETBKGNDCOLOR, FALSE,
                 RGB(BYTE(colors.background.r * 255), BYTE(colors.background.g * 255),
                     BYTE(colors.background.b * 255)));
    if (extension && extension->field && extension->cells)
    {
        extra().formatting = false;
        extension->format_field();
        extra().formatting = true;
        return;
    }
    SendMessageW(hwnd, EM_SETRECTNP, 0, reinterpret_cast<LPARAM>(&format));
    CHARRANGE selection{};
    POINT saved_scroll{};
    SendMessageW(hwnd, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&selection));
    SendMessageW(hwnd, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&saved_scroll));
    CHARRANGE all{0, -1};
    SendMessageW(hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&all));
    CHARFORMAT2W spacing{};
    spacing.cbSize = sizeof(spacing);
    spacing.dwMask = CFM_SPACING;
    SendMessageW(hwnd, EM_SETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&spacing));
    PARAFORMAT2 para{};
    para.cbSize = sizeof(para);
    para.dwMask = PFM_ALIGNMENT | PFM_STARTINDENT | PFM_SPACEBEFORE;
    auto align = n.style.alignment;
    if (align == AG_UI_ALIGN_AUTO)
        align = style_flags & AG_STYLE_ALIGN_RIGHT    ? AG_UI_ALIGN_RIGHT
                : style_flags & AG_STYLE_ALIGN_CENTER ? AG_UI_ALIGN_CENTER
                : type == AG_NUMERIC                  ? AG_UI_ALIGN_RIGHT
                                                      : AG_UI_ALIGN_LEFT;
    para.wAlignment = align == AG_UI_ALIGN_RIGHT    ? PFA_RIGHT
                      : align == AG_UI_ALIGN_CENTER ? PFA_CENTER
                                                    : PFA_LEFT;
    SendMessageW(hwnd, EM_SETPARAFORMAT, 0, reinterpret_cast<LPARAM>(&para));
    if (guard.document)
    {
        ComPtr<ITextRange> range;
        check(guard.document->Range(0, 0, &range), L"Edit line metrics unavailable");
        LONG x{}, top{}, bottom{};
        const LONG flags = tomStart | tomClientCoord | tomAllowOffClient;
        if (range->GetPoint(flags | TA_TOP, &x, &top) == S_OK &&
            range->GetPoint(flags | TA_BOTTOM, &x, &bottom) == S_OK && bottom > top)
        {
            auto desired = format.top + std::max(0L, (format.bottom - format.top - (bottom - top)) / 2);
            para.dwMask = PFM_SPACEBEFORE;
            para.dySpaceBefore = MulDiv(std::max(0L, desired - top), 1440, dpi(hwnd));
            SendMessageW(hwnd, EM_SETPARAFORMAT, 0, reinterpret_cast<LPARAM>(&para));
        }
    }
    if (n.literal_mode && (n.profile.fonts[n.style.font_role].flags & AG_UI_FONT_TABULAR))
    {
        GETTEXTLENGTHEX length{GTL_NUMCHARS | GTL_PRECISE, 1200};
        auto count = SendMessageW(hwnd, EM_GETTEXTLENGTHEX, reinterpret_cast<WPARAM>(&length), 0);
        std::wstring text(size_t(std::max(LRESULT(0), count)) + 1, 0);
        GETTEXTEX get{DWORD(text.size() * 2), GT_DEFAULT, 1200, nullptr, nullptr};
        text.resize(size_t(SendMessageW(hwnd, EM_GETTEXTEX, reinterpret_cast<WPARAM>(&get),
                                        reinterpret_cast<LPARAM>(text.data()))));
        std::vector<std::pair<LONG, SHORT>> tracks;
        for (LONG i = 0; i < LONG(text.size()); ++i)
            if (text[i] >= L'0' && text[i] <= L'9')
            {
                POINTL a{}, b{};
                SendMessageW(hwnd, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&a), i);
                SendMessageW(hwnd, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&b), i + 1);
                const auto pixels =
                    std::max(0L, LONG(std::lround(font.metrics.digit_advance * s)) - (b.x - a.x));
                tracks.push_back({i, SHORT(std::clamp(MulDiv(pixels, 1440, dpi(hwnd)), 0, 32767))});
            }
        for (auto [index, value] : tracks)
        {
            CHARRANGE one{index, index + 1};
            SendMessageW(hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&one));
            spacing.sSpacing = value;
            SendMessageW(hwnd, EM_SETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&spacing));
        }
    }
    SendMessageW(hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&selection));
    SendMessageW(hwnd, EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&saved_scroll));
    n.edit_client = client;
    n.edit_format = format;
    n.edit_dpi = d;
    n.edit_geometry = single;
}
LRESULT CALLBACK Control::appearance_aux_proc(HWND h, UINT message, WPARAM w, LPARAM l, UINT_PTR,
                                              DWORD_PTR data) noexcept
{
    auto n = reinterpret_cast<UiPresentation *>(data);
    if (message == WM_NCDESTROY)
    {
        auto owner = static_cast<Control *>(n->owner);
        if (owner)
            unregister_child(owner->parent, h);
        for (auto &item : n->label_windows)
            if (item == h)
                item = nullptr;
        RemoveWindowSubclass(h, appearance_aux_proc, reinterpret_cast<UINT_PTR>(n));
    }
    return DefSubclassProc(h, message, w, l);
}
void Control::appearance_layout()
{
    if (!presentation || type != AG_SLIDER || !value_label)
        return;
    auto &n = *presentation;
    auto &a = n.profile;
    const auto d = dpi(hwnd);
    const float s = d / 96.f;
    if (n.slider_layout)
        return;
    n.slider_layout = true;
    struct Reset
    {
        bool &value;
        ~Reset()
        {
            value = false;
        }
    } reset{n.slider_layout};
    // Same-generation drag refresh exits before layout. Other captured redraws
    // must not query by changing native position or resize the active trackbar.
    RECT client{};
    GetClientRect(hwnd, &client);
    auto group = pixels(layout_bounds, dpi(parent));
    OffsetRect(&group, 0, -panel_scroll_offset(parent));
    const int stop_height =
        (n.style.flags & AG_UI_AP_SLIDER_STOPS) ? int(std::lround(a.slider_stop_height * s)) : 0;
    const int area_height = std::max(1L, group.bottom - group.top - stop_height);
    if (GetCapture() != hwnd &&
        (!n.slider_geometry || n.slider_dpi != d || n.slider_client.cx != client.right ||
         n.slider_client.cy != client.bottom || n.slider_area_height != area_height))
    {
        auto base = pixels(layout_bounds, dpi(parent));
        const int scroll_offset = panel_scroll_offset(parent);
        OffsetRect(&base, 0, -scroll_offset);
        auto area = native_layout_rect(base);
        RedrawGuard redraw(hwnd, true);
        const auto old_style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        const auto position = SendMessageW(hwnd, TBM_GETPOS, 0, 0);
        struct Restore
        {
            HWND h;
            LONG_PTR style;
            LRESULT position;
            ~Restore()
            {
                SendMessageW(h, TBM_SETPOS, TRUE, position);
                if (style & TBS_NOTHUMB)
                    SetWindowLongPtrW(h, GWL_STYLE, style);
            }
        } restore{hwnd, old_style, position};
        if (old_style & TBS_NOTHUMB)
            SetWindowLongPtrW(hwnd, GWL_STYLE, old_style & ~LONG_PTR(TBS_NOTHUMB));
        const auto low = SendMessageW(hwnd, TBM_GETRANGEMIN, 0, 0),
                   high = SendMessageW(hwnd, TBM_GETRANGEMAX, 0, 0);
        auto probe = [&](LRESULT value)
        {
            SendMessageW(hwnd, TBM_SETPOS, TRUE, value);
            RECT thumb{};
            SendMessageW(hwnd, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&thumb));
            return ag_point{(thumb.left + thumb.right) * .5f, (thumb.top + thumb.bottom) * .5f};
        };
        auto first = probe(low);
        const int available = area.bottom - area.top;
        const int body = std::clamp(int(std::ceil(first.y * 2)), 1, std::max(1, available));
        auto place = [&](float axis)
        {
            const int top = area.top + int(std::lround(available * .5f - axis));
            RECT current{};
            GetWindowRect(hwnd, &current);
            MapWindowPoints(nullptr, parent, reinterpret_cast<POINT *>(&current), 2);
            RECT wanted{area.left, top, area.right, top + body};
            if (!EqualRect(&current, &wanted))
                place_window(hwnd, wanted.left, wanted.top, wanted.right - wanted.left,
                             wanted.bottom - wanted.top);
        };
        place(first.y);
        first = probe(low);
        place(first.y);
        n.slider_first = probe(low);
        n.slider_last = probe(high);
        for (uint32_t i = 0; i < 5; ++i)
        {
            const double fraction =
                n.label_count == 5 && maximum > minimum
                    ? std::clamp((n.label_values[i] - minimum) / (maximum - minimum), 0.0, 1.0)
                    : i / 4.;
            n.slider_stops[i] = probe(low + LRESULT(std::llround((high - low) * fraction)));
        }
        n.slider_geometry = true;
        n.slider_dpi = d;
        GetClientRect(hwnd, &client);
        n.slider_client = {client.right, client.bottom};
        n.slider_body_height = client.bottom;
        n.slider_area_height = area_height;
    }
    RECT r{};
    GetWindowRect(hwnd, &r);
    MapWindowPoints(nullptr, parent, reinterpret_cast<POINT *>(&r), 2);
    const int area_bottom = group.bottom - stop_height;
    const bool visible = (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_VISIBLE) != 0;
    const auto label_style = GetWindowLongPtrW(value_label, GWL_STYLE);
    if ((label_style & SS_TYPEMASK) != SS_OWNERDRAW)
        SetWindowLongPtrW(value_label, GWL_STYLE, (label_style & ~LONG_PTR(SS_TYPEMASK)) | SS_OWNERDRAW);
    const auto value_width = int(std::lround(a.slider_value_width * s));
    place_window(value_label, r.right + int(std::lround(a.slider_value_gap * s)), group.top, value_width,
                 area_bottom - group.top);
    const auto value_font = ui_font(this, AG_UI_FONT_VALUE).font;
    if (n.value_font_cache != value_font)
    {
        SendMessageW(value_label, WM_SETFONT, reinterpret_cast<WPARAM>(value_font), FALSE);
        n.value_font_cache = value_font;
        InvalidateRect(value_label, nullptr, FALSE);
    }
    show_child(value_label, visible && (n.style.flags & AG_UI_AP_SLIDER_VALUE));
    if (extension && extension->compact)
        n.value_text = extension->display_cache;
    else
    {
        std::wstring value(size_t(GetWindowTextLengthW(value_label)) + 1, 0);
        value.resize(GetWindowTextW(value_label, value.data(), int(value.size())));
        n.value_text = std::move(value);
    }
    auto dispatcher = static_cast<ParentDispatcher *>(GetPropW(parent, dispatcher_property));
    for (uint32_t i = 0; i < 5; ++i)
    {
        const bool show = (n.style.flags & AG_UI_AP_SLIDER_STOPS) && i < n.label_count;
        if (show && !n.label_windows[i])
        {
            auto h = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | SS_OWNERDRAW, 0, 0, 1, 1, parent, nullptr,
                                     module(), nullptr);
            wincheck(h != nullptr, L"Slider stop caption creation failed");
            n.label_windows[i] = h;
            if (dispatcher)
                dispatcher->children.emplace(h, this);
            SetWindowSubclass(h, appearance_aux_proc, reinterpret_cast<UINT_PTR>(&n),
                              reinterpret_cast<DWORD_PTR>(&n));
        }
        if (auto h = n.label_windows[i])
        {
            if (show)
            {
                const bool changed_text = n.label_text_cache[i] != n.labels[i];
                if (changed_text)
                {
                    SetWindowTextW(h, n.labels[i].c_str());
                    n.label_text_cache[i] = n.labels[i];
                    InvalidateRect(h, nullptr, FALSE);
                }
                const auto font = ui_font(this, AG_UI_FONT_SECONDARY).font;
                const bool changed_font = n.label_font_cache[i] != font;
                if (changed_font)
                {
                    SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
                    n.label_font_cache[i] = font;
                    InvalidateRect(h, nullptr, FALSE);
                }
                const int x = r.left + int(std::lround(n.slider_stops[i].x));
                if (changed_text || changed_font || !n.label_half_width[i])
                    n.label_half_width[i] =
                        int(std::ceil(ui_text_width(this, n.labels[i], AG_UI_FONT_SECONDARY) * s / 2)) + 2;
                const int half = n.label_half_width[i];
                place_window(h, x - half, area_bottom, 2 * half, int(std::lround(a.slider_stop_height * s)));
            }
            show_child(h, visible && show);
        }
    }
}
void Control::appearance_changed()
{
    require(ui_control_supported(type), L"Control kind has no appearance opt-in");
    auto &n = *presentation;
    n.owner = this;
    n.control_kind = type;
    n.slider_geometry = false;
    if (n.style.role == AG_UI_AP_AUTO)
    {
        n.style.role = ui_control_role(type);
        if (type == AG_LABEL || type == AG_EDIT || type == AG_NUMERIC || type == AG_PANEL)
            n.style.font_role = AG_UI_FONT_DATA;
    }
    if (type == AG_EDIT || type == AG_NUMERIC)
    {
        const auto mode = SendMessageW(hwnd, EM_GETTEXTMODE, 0, 0);
        if ((n.profile.fonts[n.style.font_role].flags & AG_UI_FONT_TABULAR) && (mode & TM_PLAINTEXT))
        {
            require(!GetWindowTextLengthW(hwnd) && !SendMessageW(hwnd, EM_CANUNDO, 0, 0),
                    L"Create tabular editors with UiControl before text/undo exists");
            require(SendMessageW(hwnd, EM_SETTEXTMODE, TM_RICHTEXT | TM_MULTICODEPAGE | TM_MULTILEVELUNDO,
                                 0) == 0,
                    L"Appearance edit mode unavailable");
        }
        n.literal_mode = (SendMessageW(hwnd, EM_GETTEXTMODE, 0, 0) & TM_RICHTEXT) != 0;
    }
    n.caption = read_text();
    auto style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    auto ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (type == AG_BUTTON)
        style = (style & ~LONG_PTR(BS_TYPEMASK)) | BS_OWNERDRAW;
    if (type == AG_LABEL)
        style = (style & ~LONG_PTR(SS_TYPEMASK)) | SS_OWNERDRAW | SS_NOPREFIX;
    if (type == AG_EDIT || type == AG_NUMERIC)
    {
        style &= ~LONG_PTR(WS_BORDER);
        ex &= ~LONG_PTR(WS_EX_CLIENTEDGE);
        if (n.literal_mode)
            style |= ES_NOOLEDRAGDROP;
    }
    if (type == AG_PANEL)
    {
        scroll_page_cache = scroll_extent_cache = -1;
        if (n.style.flags & AG_UI_AP_PANEL_SCROLL)
            style |= WS_VSCROLL;
        else
        {
            if (scroll)
                scroll_to(0);
            style &= ~LONG_PTR(WS_VSCROLL);
            ShowScrollBar(hwnd, SB_VERT, FALSE);
        }
    }
    if (type == AG_SLIDER)
    {
        style = (style & ~LONG_PTR(TBS_AUTOTICKS)) | TBS_NOTICKS | TBS_FIXEDLENGTH;
        SendMessageW(hwnd, TBM_CLEARTICS, FALSE, 0);
        SendMessageW(hwnd, TBM_SETTHUMBLENGTH, int(std::lround(n.profile.slider_thumb * dpi(hwnd) / 96.f)),
                     0);
    }
    SetWindowLongPtrW(hwnd, GWL_STYLE, style);
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex);
    {
        UiFormatting guard(this);
        SendMessageW(hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font(this, n.style.font_role).font), TRUE);
    }
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    if (has_bounds)
        check(ag_bounds_set(this, layout_bounds), L"Appearance group layout failed");
    appearance_text_layout();
    appearance_layout();
    Object::appearance_changed();
}
void ui_present_geometry(Object *object)
{
    Control *control{};
    if (object->kind == Kind::Control)
    {
        control = static_cast<Control *>(object);
        if (control->type == AG_PANEL || (object->presentation && object->presentation->paint_hold))
            return;
    }
    else if (object->kind != Kind::UiList && object->kind != Kind::UiSwatch)
        return; // Data snapshots and GPU/Canvas frame adoption stay queued.
    const auto present = [](HWND window)
    {
        if (!window || !IsWindowVisible(window) || IsIconic(GetAncestor(window, GA_ROOT)) ||
            !GetUpdateRect(window, nullptr, FALSE))
            return;
        RECT visible{};
        if (!GetWindowRect(window, &visible))
            return;
        for (auto parent = GetParent(window); parent; parent = GetParent(parent))
        {
            RECT clip{};
            if (!GetClientRect(parent, &clip))
                return;
            MapWindowPoints(parent, nullptr, reinterpret_cast<POINT *>(&clip), 2);
            if (!IntersectRect(&visible, &visible, &clip))
                return;
            if (!(GetWindowLongPtrW(parent, GWL_STYLE) & WS_CHILD))
                break; // An owned top-level window is not clipped to its owner.
        }
        // Finish only this pending client image. Normal WM_PAINT retains native
        // edit/selection state, uses ready button pixels and owns validation.
        wincheck(UpdateWindow(window), L"Pending UI geometry presentation failed");
    };
    present(object->hwnd);
    if (control)
    {
        present(control->value_label);
        if (object->presentation)
            for (auto window : object->presentation->label_windows)
                present(window);
        if (control->extension)
            for (auto window : control->extension->grid_windows)
                present(window);
    }
}
bool Control::appearance_draw_item(const DRAWITEMSTRUCT &source, bool present)
{
    if (!presentation)
        return false;
    auto &n = *presentation;
    if (source.hwndItem != hwnd && source.hwndItem != value_label &&
        std::find(n.label_windows.begin(), n.label_windows.end(), source.hwndItem) == n.label_windows.end())
        return false;
    if (n.paint_hold || n.slider_layout)
        return true;
    auto &a = n.profile;
    const auto colors = appearance_colors();
    const UINT device_dpi = dpi(hwnd);
    const float s = device_dpi / 96.f;
    const bool selected = style_flags & AG_STYLE_SELECTED;
    const bool focus = source.hwndItem == hwnd && ((source.itemState & ODS_FOCUS) || GetFocus() == hwnd);
    const uint32_t surface = type == AG_BUTTON ? ui_surface(this) : 0;
    const auto outer = surface == AG_UI_SURFACE_WORK          ? a.workspace
                       : surface == AG_UI_SURFACE_INVERSE     ? a.inverse
                       : surface == AG_UI_SURFACE_MENU_HEADER ? a.menu_header
                       : surface == AG_UI_SURFACE_MENU_FOOTER ? a.menu_footer
                                                              : a.surface;
    const bool cacheable = type == AG_BUTTON && outer.a == 1;
    const std::array<ag_color, 5> inks{colors.background, colors.text, colors.secondary, colors.border,
                                       colors.focus};
    const auto same_ink = [](ag_color a, ag_color b)
    { return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a; };
    if (!present && !cacheable)
        return true;
    if (cacheable && n.button_image && EqualRect(&n.button_bounds, &source.rcItem) &&
        n.button_dpi == device_dpi && n.button_surface == surface && n.button_focus == focus &&
        n.button_selected == selected &&
        std::equal(inks.begin(), inks.end(), n.button_colors.begin(), same_ink))
    {
        if (present)
            ui_present(n, source.hDC, source.rcItem);
        return true;
    }
    UiPaintBuffer buffer(this, source.hDC, source.rcItem);
    auto item = source;
    item.hDC = buffer.dc();
    RECT box = item.rcItem;
    if (item.hwndItem == value_label)
    {
        ui_fill(this, item.hDC, box, colors.background);
        ui_text(this, item.hDC, box, n.value_text, AG_UI_FONT_VALUE, colors.text, AG_UI_ALIGN_RIGHT, false,
                false);
        buffer.finish(present);
        return true;
    }
    for (uint32_t i = 0; i < 5; ++i)
        if (item.hwndItem == n.label_windows[i])
        {
            ui_fill(this, item.hDC, box, colors.background);
            const bool current = std::abs(value() - n.label_values[i]) < .000001;
            ui_text(this, item.hDC, box, n.labels[i], AG_UI_FONT_SECONDARY,
                    current ? a.accent : colors.secondary, AG_UI_ALIGN_CENTER, current, false);
            buffer.finish(present);
            return true;
        }
    if (item.hwndItem != hwnd)
        return false;
    if (type == AG_SLIDER)
    {
        RECT thumb{};
        SendMessageW(hwnd, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&thumb));
        UiPaintSession draw(this, item.hDC, box);
        draw.fill(box, colors.background);
        const LONG y = LONG(std::lround(n.slider_first.y));
        POINT left{LONG(std::lround(n.slider_first.x)), y}, right{LONG(std::lround(n.slider_last.x)), y};
        draw.line(left, right, a.track, a.slider_track);
        if (n.style.flags & AG_UI_AP_SLIDER_STOPS)
        {
            for (uint32_t i = 0; i < 5; ++i)
            {
                const LONG x = LONG(std::lround(n.slider_stops[i].x)), radius = LONG(std::lround(3 * s));
                draw.circle({x - radius, y - radius, x + radius, y + radius}, a.progress, a.progress, 0);
            }
        }
        const LONG x = (thumb.left + thumb.right) / 2;
        const bool imported = (GetWindowLongPtrW(hwnd, GWL_STYLE) & TBS_NOTHUMB) != 0;
        if (!imported)
        {
            draw.line(left, {x, y}, IsWindowEnabled(hwnd) ? a.progress : a.disabled_text, a.slider_track);
            const float stroke = focus ? 2.5f : 2.f;
            const LONG radius = std::max(1L, LONG(std::lround((16 - stroke) * s * .5f)));
            draw.circle({x - radius, y - radius, x + radius, y + radius},
                        IsWindowEnabled(hwnd) ? a.thumb : a.disabled,
                        IsWindowEnabled(hwnd) ? a.thumb_border : a.disabled_text, stroke);
        }
        draw.finish();
        buffer.finish(present);
        return true;
    }
    if (type == AG_LABEL && !n.icon && !n.style.disclosure)
    {
        ui_fill(this, item.hDC, box, colors.background);
        RECT content{box.left + LONG(std::lround(n.style.insets.left * s)),
                     box.top + LONG(std::lround(n.style.insets.top * s)),
                     box.right - LONG(std::lround(n.style.insets.right * s)),
                     box.bottom - LONG(std::lround(n.style.insets.bottom * s))};
        const auto alignment = n.style.alignment != AG_UI_ALIGN_AUTO ? n.style.alignment
                               : style_flags & AG_STYLE_ALIGN_RIGHT  ? AG_UI_ALIGN_RIGHT
                               : style_flags & AG_STYLE_ALIGN_CENTER ? AG_UI_ALIGN_CENTER
                                                                     : AG_UI_ALIGN_LEFT;
        ui_text(this, item.hDC, content, n.caption, n.style.font_role, colors.text, alignment, selected,
                n.style.flags & AG_UI_AP_ELLIPSIS, !(n.style.flags & AG_UI_AP_ELLIPSIS));
        buffer.finish(present);
        return true;
    }
    UiPaintSession draw(this, item.hDC, box);
    if (type == AG_LABEL)
        draw.fill(box, colors.background);
    else if (type == AG_CHECKBOX)
    {
        draw.fill(box, colors.background);
        const LONG check_extent = LONG(std::lround(a.checkbox_extent * s));
        RECT check{box.left, box.top + (box.bottom - box.top - check_extent) / 2, box.left + check_extent,
                   box.top + (box.bottom - box.top + check_extent) / 2};
        auto c = colors;
        c.background = IsWindowEnabled(hwnd) ? a.surface : a.disabled;
        const bool on = SendMessageW(hwnd, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (on)
        {
            c.background = IsWindowEnabled(hwnd) ? a.accent : a.disabled;
            c.border = IsWindowEnabled(hwnd) ? a.accent : a.disabled_border;
        }
        draw.box(check, c, focus, false);
        if (on)
        {
            const LONG x = check.left + LONG(4 * s), y = check.top + LONG(9 * s);
            draw.line({x, y}, {x + LONG(4 * s), y + LONG(4 * s)}, a.on_accent, 1.5f);
            draw.line({x + LONG(4 * s), y + LONG(4 * s)}, {x + LONG(11 * s), y - LONG(4 * s)}, a.on_accent,
                      1.5f);
        }
    }
    else
        draw.box(box, colors, focus, true);
    RECT content{box.left + LONG(std::lround(n.style.insets.left * s)),
                 box.top + LONG(std::lround(n.style.insets.top * s)),
                 box.right - LONG(std::lround(n.style.insets.right * s)),
                 box.bottom - LONG(std::lround(n.style.insets.bottom * s))};
    if (type == AG_CHECKBOX)
        content.left += LONG(std::lround((a.checkbox_extent + a.checkbox_gap) * s));
    const bool disclosure = n.style.disclosure && (!(n.style.flags & AG_UI_AP_DISCLOSURE_SELECTED) ||
                                                   selected || n.expanded || n.style.expanded);
    if (disclosure)
    {
        const LONG w = LONG(std::lround(a.disclosure_width * s));
        RECT mark{content.right - w, content.top, content.right, content.bottom};
        draw.mark(mark, selected && n.style.disclosure == AG_UI_DISCLOSURE_RIGHT ? a.stripe : colors.text,
                  n.style.disclosure == AG_UI_DISCLOSURE_RIGHT);
        content.right -= w + LONG(std::lround(a.icon_gap * s));
    }
    if (n.icon && !(n.style.flags & AG_UI_AP_ICON_ONLY) && n.style.alignment == AG_UI_ALIGN_CENTER)
    {
        const LONG total = LONG(std::ceil(
            (n.icon_layout.width + a.icon_gap + ui_text_width(this, n.caption, n.style.font_role, selected)) *
            s));
        if (total < content.right - content.left)
        {
            content.left += (content.right - content.left - total) / 2;
            content.right = content.left + total;
        }
    }
    if (n.icon)
    {
        const LONG w = LONG(std::lround(n.icon_layout.width * s)),
                   h = LONG(std::lround(n.icon_layout.height * s));
        RECT icon{content.left, (content.top + content.bottom - h) / 2, content.left + w,
                  (content.top + content.bottom + h) / 2};
        if (n.style.flags & AG_UI_AP_ICON_ONLY)
        {
            icon.left = (box.left + box.right - w) / 2;
            icon.right = icon.left + w;
        }
        else if (n.icon_layout.placement == AG_UI_ICON_TRAILING)
        {
            icon.right = content.right;
            icon.left = icon.right - w;
            content.right = icon.left - LONG(a.icon_gap * s);
        }
        else
            content.left = icon.right + LONG(a.icon_gap * s);
        draw.icon(icon, colors.text);
    }
    draw.finish();
    if (!(n.style.flags & AG_UI_AP_ICON_ONLY))
    {
        auto alignment = n.style.alignment;
        if (alignment == AG_UI_ALIGN_AUTO)
            alignment = style_flags & AG_STYLE_ALIGN_RIGHT    ? AG_UI_ALIGN_RIGHT
                        : style_flags & AG_STYLE_ALIGN_CENTER ? AG_UI_ALIGN_CENTER
                                                              : AG_UI_ALIGN_LEFT;
        if (n.icon && alignment == AG_UI_ALIGN_CENTER)
            alignment = AG_UI_ALIGN_LEFT;
        ui_text(this, item.hDC, content, n.caption, n.style.font_role, colors.text, alignment, selected,
                n.style.flags & AG_UI_AP_ELLIPSIS, type == AG_LABEL && !(n.style.flags & AG_UI_AP_ELLIPSIS));
    }
    buffer.finish(present);
    if (cacheable)
    {
        n.button_bounds = source.rcItem;
        n.button_colors = inks;
        n.button_dpi = device_dpi;
        n.button_surface = surface;
        n.button_focus = focus;
        n.button_selected = selected;
        n.button_image = true;
    }
    return true;
}
void Control::appearance_metrics(const wchar_t *text, float width, ag_ui_metrics &m)
{
    ui_metrics_base(this, text, width, m);
    auto &n = *presentation;
    m.font = ui_font(this, n.style.font_role, bool(style_flags & AG_STYLE_SELECTED)).metrics;
    const float s = dpi(hwnd) / 96.f;
    if (type == AG_PANEL)
    {
        RECT c{};
        GetClientRect(hwnd, &c);
        m.content = {0, 0, c.right / s, c.bottom / s};
        m.minimum = {0, 0};
        m.preferred = {m.control.right, m.control.bottom};
    }
    if (type == AG_CHECKBOX)
    {
        m.preferred.x += n.profile.checkbox_extent + n.profile.checkbox_gap;
        m.minimum.x += n.profile.checkbox_extent + n.profile.checkbox_gap;
        m.content.left += n.profile.checkbox_extent + n.profile.checkbox_gap;
        m.minimum.y =
            std::max(m.minimum.y, n.profile.checkbox_extent + n.style.insets.top + n.style.insets.bottom);
        m.preferred.y = std::max(m.preferred.y, m.minimum.y);
    }
    if (type == AG_SLIDER)
    {
        RECT r{};
        GetWindowRect(hwnd, &r);
        MapWindowPoints(nullptr, parent, reinterpret_cast<POINT *>(&r), 2);
        const auto base = pixels(layout_bounds, dpi(parent));
        const int off = panel_scroll_offset(parent);
        const float x = (r.left - base.left) / s, y = (r.top - base.top + off) / s;
        m.control = {x, y, x + (r.right - r.left) / s, y + (r.bottom - r.top) / s};
        const float half = n.profile.slider_track * .5f;
        m.channel = {x + n.slider_first.x / s, y + n.slider_first.y / s - half, x + n.slider_last.x / s,
                     y + n.slider_last.y / s + half};
        m.value_reserve = (n.style.flags & AG_UI_AP_SLIDER_VALUE)
                              ? n.profile.slider_value_width + n.profile.slider_value_gap
                              : 0;
        m.value =
            (n.style.flags & AG_UI_AP_SLIDER_VALUE)
                ? ag_rect{m.control.right + n.profile.slider_value_gap, 0, m.control.right + m.value_reserve,
                          (layout_bounds.bottom - layout_bounds.top) -
                              ((n.style.flags & AG_UI_AP_SLIDER_STOPS) ? n.profile.slider_stop_height : 0)}
                : ag_rect{};
        m.content = m.channel;
        m.font = ui_font(this, AG_UI_FONT_VALUE).metrics;
        const float group_height =
            (layout_bounds.bottom - layout_bounds.top) -
            ((n.style.flags & AG_UI_AP_SLIDER_STOPS) ? n.profile.slider_stop_height : 0);
        m.baseline = (group_height - m.font.line_height) / 2 + m.font.ascent;
        m.minimum = {64 + m.value_reserve,
                     std::max({32.f, n.profile.slider_thumb + 4, m.font.line_height + 4}) +
                         ((n.style.flags & AG_UI_AP_SLIDER_STOPS) ? n.profile.slider_stop_height : 0)};
        m.preferred = {m.minimum.x + 64, m.minimum.y};
    }
    if ((type == AG_EDIT || type == AG_NUMERIC) && !n.composing)
    {
        RECT window{};
        GetWindowRect(hwnd, &window);
        POINT origin{};
        ClientToScreen(hwnd, &origin);
        const float frame_x = (origin.x - window.left) / s, frame_y = (origin.y - window.top) / s;
        const float difference = frame_y - m.border;
        m.minimum.y += 2 * difference;
        m.preferred.y += 2 * difference;
        m.minimum.x += 2 * (frame_x - m.border);
        m.preferred.x += 2 * (frame_x - m.border);
        m.border = frame_y;
        ComPtr<IRichEditOle> ole;
        if (SendMessageW(hwnd, EM_GETOLEINTERFACE, 0, reinterpret_cast<LPARAM>(ole.GetAddressOf())))
        {
            ComPtr<ITextDocument> document;
            if (SUCCEEDED(ole.As(&document)))
            {
                ComPtr<ITextRange> range;
                if (SUCCEEDED(document->Range(0, 0, &range)))
                {
                    LONG x{}, y{};
                    if (range->GetPoint(tomStart | tomClientCoord | tomAllowOffClient | TA_BASELINE, &x,
                                        &y) == S_OK)
                        m.baseline = y / s + m.border;
                }
            }
        }
        RECT r{};
        SendMessageW(hwnd, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&r));
        m.content = {r.left / s + m.border, r.top / s + m.border, r.right / s + m.border,
                     r.bottom / s + m.border};
        if (extension && extension->field && extension->cells)
        {
            m.minimum.x = extension->cells * (m.font.line_height + 4);
            m.preferred.x = m.minimum.x;
        }
    }
    if (type == AG_LABEL && !(n.style.flags & AG_UI_AP_ELLIPSIS) && width > 0)
    {
        auto dc = GetDC(hwnd);
        auto old = SelectObject(dc, ui_font(this, n.style.font_role).font);
        RECT r{0, 0,
               std::max(1L, LONG(std::lround((width - n.style.insets.left - n.style.insets.right) * s))), 0};
        const auto &value = text ? std::wstring(text) : n.caption;
        DrawTextW(dc, value.c_str(), int(value.size()), &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(dc, old);
        ReleaseDC(hwnd, dc);
        m.preferred = {std::max(width, r.right / s + n.style.insets.left + n.style.insets.right),
                       r.bottom / s + n.style.insets.top + n.style.insets.bottom};
        m.baseline = n.style.insets.top + m.font.ascent;
    }
}
bool Control::appearance_message(UINT m, WPARAM w, LPARAM l, LRESULT &result)
{
    if (!presentation)
        return false;
    auto &n = *presentation;
    if (type == AG_SLIDER && (m == TBM_SETRANGE || m == TBM_SETRANGEMIN || m == TBM_SETRANGEMAX ||
                              m == TBM_SETTHUMBLENGTH || m == WM_THEMECHANGED))
    {
        n.slider_geometry = false;
        result = DefSubclassProc(hwnd, m, w, l);
        appearance_layout();
        return true;
    }
    if (type == AG_SLIDER && m == WM_WINDOWPOSCHANGED)
    {
        const auto previous = std::exchange(n.slider_position, true);
        struct Reset
        {
            bool &flag;
            bool previous;
            ~Reset()
            {
                flag = previous;
            }
        } reset{n.slider_position, previous};
        // Let the native control process size first. Its nested WM_SIZE belongs
        // to this one layout, never a second endpoint-probing pass.
        result = DefSubclassProc(hwnd, m, w, l);
        if (!previous)
            appearance_layout();
        return true;
    }
    if (m == WM_IME_STARTCOMPOSITION)
        n.composing = true;
    if (m == WM_IME_ENDCOMPOSITION)
    {
        result = DefSubclassProc(hwnd, m, w, l);
        n.composing = false;
        appearance_text_layout();
        return true;
    }
    const bool hot_ink = n.style.role == AG_UI_AP_PRIMARY || n.style.role == AG_UI_AP_ACCENT ||
                         n.style.role == AG_UI_AP_DANGER || n.style.role == AG_UI_AP_BUTTON ||
                         n.style.role == AG_UI_AP_FLAT || n.style.role == AG_UI_AP_CHECKBOX;
    if (hot_ink && m == WM_MOUSEMOVE && !n.hot)
    {
        n.hot = true;
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&track);
        ui_invalidate(this);
    }
    if (m == WM_MOUSELEAVE && n.hot)
    {
        n.hot = false;
        ui_invalidate(this);
    }
    if (m == WM_ENABLE || m == WM_SETFOCUS || m == WM_KILLFOCUS)
    {
        ui_invalidate(this);
        if (type == AG_EDIT || type == AG_NUMERIC)
            appearance_text_layout();
    }
    if ((type == AG_EDIT || type == AG_NUMERIC) && n.literal_mode)
    {
        if (m == WM_SETTEXT && !n.formatting)
        {
            result = appearance_literal_set(reinterpret_cast<const wchar_t *>(l));
            return true;
        }
        if (m == WM_PASTE || m == EM_PASTESPECIAL ||
            (m == WM_KEYDOWN && ((w == 'V' && (GetKeyState(VK_CONTROL) & 0x8000)) ||
                                 (w == VK_INSERT && (GetKeyState(VK_SHIFT) & 0x8000)))))
        {
            paste_literal_clipboard(hwnd);
            result = 0;
            return true;
        }
        if (m == WM_CHAR && w == 22)
        {
            result = 0;
            return true;
        }
        if (m == WM_KEYDOWN && (GetKeyState(VK_CONTROL) & 0x8000) &&
            (w == 'B' || w == 'I' || w == 'U' || w == 'E' || w == 'J' || w == 'L' || w == 'R' ||
             w == VK_OEM_PLUS || w == VK_OEM_COMMA || w == VK_OEM_PERIOD))
        {
            result = 0;
            return true;
        }
    }
    if (m == WM_PAINT && n.paint_hold)
    {
        result = 0;
        return true;
    }
    if (m == WM_SETTEXT)
    {
        struct Restore
        {
            bool &flag;
            bool previous;
            ~Restore()
            {
                flag = previous;
            }
        } restore{n.paint_hold, std::exchange(n.paint_hold, true)};
        // Native classes may draw inline before our literal cache is current.
        // Keep their text/accessibility processing, then queue one final paint.
        result = DefSubclassProc(hwnd, m, w, l);
        n.caption = read_text();
        ui_invalidate(this);
        return true;
    }
    if (m == WM_SETFONT)
    {
        if (type == AG_SLIDER)
            n.slider_geometry = false;
        const auto old = extra().formatting;
        extra().formatting = true;
        result = DefSubclassProc(hwnd, m, reinterpret_cast<WPARAM>(ui_font(this, n.style.font_role).font), l);
        extra().formatting = old;
        appearance_text_layout();
        appearance_layout();
        return true;
    }
    if ((type == AG_EDIT || type == AG_NUMERIC) && m == WM_NCCALCSIZE)
    {
        const int frame = extension && extension->field && extension->cells
                              ? 0
                              : int(std::lround(std::max(n.profile.border_width, n.profile.focus_width) *
                                                dpi(hwnd) / 96.f));
        RECT *r = w ? &reinterpret_cast<NCCALCSIZE_PARAMS *>(l)->rgrc[0] : reinterpret_cast<RECT *>(l);
        InflateRect(r, -frame, -frame);
        result = 0;
        return true;
    }
    if ((type == AG_EDIT || type == AG_NUMERIC) && m == WM_NCPAINT)
    {
        // For a real HRGN GetDCEx takes the documented region ownership. The
        // special value 1 means the entire frame; never delete either here.
        auto dc = w == 1
                      ? GetWindowDC(hwnd)
                      : GetDCEx(hwnd, reinterpret_cast<HRGN>(w), DCX_WINDOW | DCX_CACHE | DCX_INTERSECTRGN);
        if (!dc)
        {
            result = 0;
            return true;
        }
        auto saved = SaveDC(dc);
        RECT window{}, client{};
        GetWindowRect(hwnd, &window);
        GetClientRect(hwnd, &client);
        POINT origin{};
        ClientToScreen(hwnd, &origin);
        ExcludeClipRect(dc, origin.x - window.left, origin.y - window.top,
                        origin.x - window.left + client.right, origin.y - window.top + client.bottom);
        RECT r{0, 0, window.right - window.left, window.bottom - window.top};
        RECT clip{};
        try
        {
            if (GetClipBox(dc, &clip) != NULLREGION && r.right > 0 && r.bottom > 0)
                ui_frame(this, dc, r, appearance_colors(), GetFocus() == hwnd);
        }
        catch (...)
        {
            RestoreDC(dc, saved);
            ReleaseDC(hwnd, dc);
            throw;
        }
        RestoreDC(dc, saved);
        ReleaseDC(hwnd, dc);
        result = 0;
        return true;
    }
    if (m == WM_SIZE)
    {
        if (extension && extension->transaction && !n.slider_layout)
            extension->cancel();
        result = DefSubclassProc(hwnd, m, w, l);
        appearance_text_layout(true);
        if (!n.slider_position)
            appearance_layout();
        if (type == AG_PANEL)
        {
            if (n.style.flags & AG_UI_AP_PANEL_SCROLL)
            {
                extent = int(extent_dip * dpi(hwnd) / 96);
                scroll_to(scroll);
            }
            else
                ShowScrollBar(hwnd, SB_VERT, FALSE);
        }
        return true;
    }
    if (m == WM_SHOWWINDOW && type == AG_SLIDER)
        appearance_layout();
    if (type == AG_PANEL && !(n.style.flags & AG_UI_AP_PANEL_SCROLL) &&
        (m == WM_MOUSEWHEEL || m == WM_VSCROLL))
    {
        result = 0;
        return true;
    }
    if ((type == AG_EDIT || type == AG_NUMERIC) && !IsWindowEnabled(hwnd))
    {
        if (m == WM_ERASEBKGND)
        {
            result = 1;
            return true;
        }
        if (m == WM_PAINT || m == WM_PRINTCLIENT)
        {
            PAINTSTRUCT ps{};
            auto destination = m == WM_PRINTCLIENT ? reinterpret_cast<HDC>(w) : BeginPaint(hwnd, &ps);
            RECT r{};
            GetClientRect(hwnd, &r);
            UiPaintBuffer buffer(this, destination, r);
            const auto dc = buffer.dc();
            auto colors = appearance_colors();
            ui_fill(this, dc, r, colors.background);
            // The HWND/text services stay disabled and retain native buffer,
            // undo, selection and accessibility. Only inert pixels are owned here.
            if (extension && extension->field && extension->cells)
            {
                for (uint32_t i = 0; i < extension->cells && i < n.caption.size(); ++i)
                {
                    RECT cell = extension->grid_bounds;
                    cell.left += int(i) * extension->cell_extent;
                    cell.right = cell.left + extension->cell_extent;
                    ui_text(this, dc, cell, std::wstring_view(n.caption).substr(i, 1), n.style.font_role,
                            colors.text, AG_UI_ALIGN_CENTER, false, false);
                }
                extension->paint_grid(dc);
            }
            else
            {
                RECT format{};
                SendMessageW(hwnd, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&format));
                auto alignment = n.style.alignment;
                if (alignment == AG_UI_ALIGN_AUTO)
                    alignment = style_flags & AG_STYLE_ALIGN_RIGHT    ? AG_UI_ALIGN_RIGHT
                                : style_flags & AG_STYLE_ALIGN_CENTER ? AG_UI_ALIGN_CENTER
                                : type == AG_NUMERIC                  ? AG_UI_ALIGN_RIGHT
                                                                      : AG_UI_ALIGN_LEFT;
                ui_text(this, dc, format, n.caption, n.style.font_role, colors.text, alignment, false, false);
            }
            buffer.finish();
            if (m == WM_PAINT)
                EndPaint(hwnd, &ps);
            result = 0;
            return true;
        }
    }
    if (m == WM_ERASEBKGND && (type == AG_PANEL || type == AG_LABEL || type == AG_BUTTON ||
                               type == AG_SLIDER || type == AG_CHECKBOX))
    {
        if (type == AG_PANEL && w)
        {
            const auto background = appearance_colors().background;
            // A flat opaque parent must erase exposed old child footprints now.
            // Text leaves still compose background+ink in their single image;
            // nonopaque overrides must not be blended twice.
            if (background.a == 1)
            {
                RECT r{};
                GetClientRect(hwnd, &r);
                ui_fill(this, reinterpret_cast<HDC>(w), r, background);
            }
        }
        result = 1;
        return true;
    }
    if ((m == WM_PAINT || m == WM_PRINTCLIENT) &&
        (type == AG_PANEL || type == AG_LABEL || type == AG_BUTTON || type == AG_SLIDER ||
         type == AG_CHECKBOX))
    {
        PAINTSTRUCT ps{};
        HDC dc = m == WM_PRINTCLIENT ? reinterpret_cast<HDC>(w) : BeginPaint(hwnd, &ps);
        RECT r{};
        GetClientRect(hwnd, &r);
        if (type == AG_PANEL)
        {
            ui_fill(this, dc, r, appearance_colors().background);
        }
        else
        {
            DRAWITEMSTRUCT item{};
            item.hwndItem = hwnd;
            item.hDC = dc;
            item.rcItem = r;
            item.itemState =
                (GetFocus() == hwnd ? ODS_FOCUS : 0) | (!IsWindowEnabled(hwnd) ? ODS_DISABLED : 0);
            appearance_draw_item(item);
        }
        if (m == WM_PAINT)
            EndPaint(hwnd, &ps);
        result = 0;
        return true;
    }
    return false;
}
} // namespace ag
ag_result ag_ui_control_create(ag_handle h, void *parent, const ag_control_desc *desc,
                               const ag_ui_appearance *appearance, const ag_ui_presentation *style,
                               ag_event_fn callback, void *user, ag_handle *out)
{
    return api(
        [&]
        {
            output(out);
            auto context = get<Context>(h, Kind::Context);
            context->ui();
            require(desc && ui_control_supported(desc->kind), L"Unsupported styled control kind");
            auto p = std::make_unique<Control>(context, *desc, callback, user);
            p->presentation = ui_copy_presentation(appearance, style);
            p->callback = callback;
            p->user = user;
            auto d = *desc;
            if (d.kind == AG_EDIT)
                d.text = L"";
            p->create(static_cast<HWND>(parent), d);
            p->appearance_changed();
            if (desc->kind == AG_EDIT && desc->text)
            {
                ++p->silent_text;
                auto result = p->appearance_literal_set(desc->text);
                --p->silent_text;
                require(result != FALSE, L"Initial literal editor text failed");
            }
            *out = p.release();
        });
}
