// Included after the native Control definition. These opt-ins reuse its HWND,
// parent routing, font cache and silent setters; no second editing model exists.
namespace ag
{
ControlExtension::~ControlExtension()
{
    for (auto window : grid_windows)
        if (IsWindow(window))
            DestroyWindow(window);
}
void paste_literal_clipboard(HWND hwnd, const ClipboardApi &api)
{
    std::wstring text;
    if (!api.open(hwnd))
        return;
    {
        struct Close
        {
            const ClipboardApi &api;
            ~Close()
            {
                api.close();
            }
        } close{api};
        const auto data = api.data(CF_UNICODETEXT);
        if (!data)
            return;
        const auto capacity = api.size(data) / sizeof(wchar_t);
        if (!capacity)
            return;
        auto ptr = static_cast<const wchar_t *>(api.lock(data));
        if (!ptr)
            return;
        struct Unlock
        {
            const ClipboardApi &api;
            HGLOBAL data;
            ~Unlock()
            {
                api.unlock(data);
            }
        } unlock{api, data};
        const auto length = wcsnlen_s(ptr, capacity);
        if (!length || length == capacity)
            return;
        text.assign(ptr, length);
    }
    // Only a real, nonempty Unicode payload reaches the existing whole-candidate
    // validation gate. Clipboard failure must never become selection deletion.
    SendMessageW(hwnd, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(text.c_str()));
}
void ControlExtension::emit(uint32_t kind)
{
    if (!callback || busy)
        return;
    ag_ui_control_event event{sizeof(event), 1, kind, -1, owner->id, generation, owner->value()};
    UiCallbackScope source(owner);
    busy = true;
    struct Reset
    {
        bool &value;
        ~Reset()
        {
            value = false;
        }
    } reset{busy};
    callback(user, &event);
}
void ControlExtension::label()
{
    auto text = imported ? imported_label : std::to_wstring(std::lround(owner->value())) + L"%";
    if (!label_cached || text != display_cache)
    {
        wincheck(SetWindowTextW(owner->value_label, text.c_str()), L"Slider label update failed");
        display_cache = std::move(text);
        if (owner->presentation)
            owner->presentation->value_text = display_cache;
        label_cached = true;
    }
}
void ControlExtension::layout()
{
    if (owner->presentation)
    {
        owner->appearance_layout();
        return;
    }
    RECT r{};
    GetWindowRect(owner->hwnd, &r);
    MapWindowPoints(nullptr, owner->parent, reinterpret_cast<POINT *>(&r), 2);
    place_window(owner->value_label, r.right + MulDiv(4, dpi(owner->hwnd), 96), r.top,
                 MulDiv(60, dpi(owner->hwnd), 96), r.bottom - r.top);
    SendMessageW(owner->value_label, WM_SETFONT,
                 reinterpret_cast<WPARAM>(owner->context->font(0, false, dpi(owner->hwnd))), TRUE);
}
void ControlExtension::begin()
{
    if (transaction)
        return;
    original = owner->value();
    original_imported = imported;
    original_label = imported_label;
    transaction = true;
    has_preview = false;
    emit(AG_UI_BEGIN);
    imported = false;
    SetWindowLongPtrW(owner->hwnd, GWL_STYLE,
                      GetWindowLongPtrW(owner->hwnd, GWL_STYLE) & ~LONG_PTR(TBS_NOTHUMB));
    owner->set_value(original);
    label();
    if (owner->tooltip)
        SendMessageW(owner->tooltip, TTM_ACTIVATE, FALSE, 0);
}
void ControlExtension::preview()
{
    if (transaction)
    {
        label();
        const auto value = owner->value();
        if (!has_preview || value != last_preview)
        {
            has_preview = true;
            last_preview = value;
            emit(AG_UI_PREVIEW);
        }
    }
}
void ControlExtension::commit()
{
    if (!transaction)
        return;
    transaction = false;
    label();
    emit(AG_UI_COMMIT);
    if (owner->tooltip)
        SendMessageW(owner->tooltip, TTM_ACTIVATE, !ui_tooltips_suppressed(owner), 0);
}
void ControlExtension::cancel()
{
    if (!transaction || ending)
        return;
    ending = true;
    owner->set_value(original);
    exact = original;
    imported = original_imported;
    imported_label = original_label;
    auto style = GetWindowLongPtrW(owner->hwnd, GWL_STYLE);
    SetWindowLongPtrW(owner->hwnd, GWL_STYLE,
                      imported ? style | TBS_NOTHUMB : style & ~LONG_PTR(TBS_NOTHUMB));
    if (GetCapture() == owner->hwnd)
        ReleaseCapture();
    transaction = false;
    label();
    emit(AG_UI_CANCEL);
    if (owner->tooltip)
        SendMessageW(owner->tooltip, TTM_ACTIVATE, !ui_tooltips_suppressed(owner), 0);
    ending = false;
}
bool ControlExtension::valid(std::wstring_view text) const
{
    if (cells && text.size() > cells)
        return false;
    for (auto c : text)
    {
        if (c < 32 || c > 126 || (!cells && c == L'|'))
            return false;
        if ((field_flags & AG_UI_FIELD_ALPHANUMERIC) &&
            !((c >= L'0' && c <= L'9') || (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z')))
            return false;
    }
    return text.size() < LONG_MAX;
}
bool ControlExtension::insertion(std::wstring_view text) const
{
    if (!valid(text))
        return false;
    CHARRANGE selection{};
    SendMessageW(owner->hwnd, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&selection));
    const auto length = GetWindowTextLengthW(owner->hwnd);
    const auto total =
        uint64_t(length) - std::min<uint64_t>(length, selection.cpMax - selection.cpMin) + text.size();
    return total < LONG_MAX && (!cells || total <= cells);
}
void ControlExtension::protect_field()
{
    // UIA writes through Rich Edit's text services, bypassing HWND message gates.
    // Native protected-range notifications still run before that mutation.
    formatting = true;
    struct Reset
    {
        bool &value;
        ~Reset()
        {
            value = false;
        }
    } reset{formatting};
    ComPtr<IRichEditOle> ole;
    require(SendMessageW(owner->hwnd, EM_GETOLEINTERFACE, 0, reinterpret_cast<LPARAM>(ole.GetAddressOf())) !=
                0,
            L"Field text object unavailable");
    ComPtr<ITextDocument> document;
    check(ole.As(&document), L"Field text document unavailable");
    check(document->Undo(tomSuspend, nullptr), L"Cannot suspend field setup undo");
    struct Resume
    {
        ITextDocument *document;
        ~Resume()
        {
            document->Undo(tomResume, nullptr);
        }
    } resume{document.Get()};
    CHARFORMAT2W format{};
    format.cbSize = sizeof(format);
    format.dwMask = CFM_PROTECTED;
    format.dwEffects = CFE_PROTECTED;
    SendMessageW(owner->hwnd, EM_SETEVENTMASK, 0,
                 SendMessageW(owner->hwnd, EM_GETEVENTMASK, 0, 0) | ENM_PROTECTED);
    SendMessageW(owner->hwnd, EM_SETCHARFORMAT, SCF_ALL, reinterpret_cast<LPARAM>(&format));
    SendMessageW(owner->hwnd, EM_SETCHARFORMAT, SCF_DEFAULT, reinterpret_cast<LPARAM>(&format));
}
LRESULT ControlExtension::protected_edit(const ENPROTECTED &edit)
{
    if (formatting)
        return 0;
    if (edit.msg == WM_SETTEXT || edit.msg == EM_REPLACESEL)
    {
        const auto text = edit.lParam ? reinterpret_cast<const wchar_t *>(edit.lParam) : L"";
        return (edit.msg == WM_SETTEXT ? valid(text) : insertion(text)) ? 0 : 1;
    }
    // Keyboard/paste are validated by message(); formatting, deletion and native
    // undo keep their native semantics. Rich-text streaming is not a field API.
    return edit.msg == EM_STREAMIN ? 1 : 0;
}
void ControlExtension::normalize_field()
{
    if (!(field_flags & AG_UI_FIELD_UPPERCASE))
        return;
    const auto text = owner->read_text();
    if (text.find_first_of(L"abcdefghijklmnopqrstuvwxyz") == std::wstring::npos)
        return;
    // Preflight has accepted ASCII. Case conversion preserves UTF-16 positions;
    // it joins the initiating edit semantically without an extra undo record or
    // recursive AG_TEXT_CHANGED. UIA's native SetValue undo policy is retained.
    formatting = true;
    struct Reset
    {
        bool &value;
        ~Reset()
        {
            value = false;
        }
    } reset{formatting};
    ComPtr<IRichEditOle> ole;
    require(SendMessageW(owner->hwnd, EM_GETOLEINTERFACE, 0, reinterpret_cast<LPARAM>(ole.GetAddressOf())) !=
                0,
            L"Field text object unavailable");
    ComPtr<ITextDocument> document;
    check(ole.As(&document), L"Field text document unavailable");
    check(document->Undo(tomSuspend, nullptr), L"Cannot suspend field normalization undo");
    struct Resume
    {
        ITextDocument *document;
        ~Resume()
        {
            document->Undo(tomResume, nullptr);
        }
    } resume{document.Get()};
    CHARRANGE selection{};
    SendMessageW(owner->hwnd, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&selection));
    ComPtr<ITextRange> range;
    check(document->Range(0, LONG(text.size()), &range), L"Field normalization range unavailable");
    check(range->ChangeCase(tomUpperCase), L"Field normalization failed");
    SendMessageW(owner->hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&selection));
}
LRESULT CALLBACK ControlExtension::grid_proc(HWND h, UINT message, WPARAM w, LPARAM l) noexcept
{
    auto self = reinterpret_cast<ControlExtension *>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (message == WM_NCCREATE)
    {
        self = static_cast<ControlExtension *>(reinterpret_cast<CREATESTRUCTW *>(l)->lpCreateParams);
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (message == WM_NCHITTEST)
        return HTTRANSPARENT;
    if (message == WM_NCDESTROY && self)
    {
        for (auto &window : self->grid_windows)
            if (window == h)
                window = nullptr;
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
    }
    if (message == WM_ERASEBKGND)
        return 1;
    if (message == WM_GETDLGCODE)
        return DLGC_STATIC;
    if (message == WM_PAINT && self)
    {
        PAINTSTRUCT paint{};
        const auto dc = BeginPaint(h, &paint);
        RECT r{};
        GetClientRect(h, &r);
        const auto color = self->owner->presentation ? self->owner->appearance_colors().border
                                                     : self->owner->context->theme.muted;
        SetDCBrushColor(dc, RGB(BYTE(color.r * 255), BYTE(color.g * 255), BYTE(color.b * 255)));
        FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        EndPaint(h, &paint);
        return 0;
    }
    return DefWindowProcW(h, message, w, l);
}
void ControlExtension::layout_grid()
{
    // Thin non-interactive child strips survive Rich Edit's direct selection/
    // caret repainting. Painting dividers only after WM_PAINT is insufficient.
    if (!cells)
    {
        for (auto &h : grid_windows)
        {
            if (IsWindow(h))
                DestroyWindow(h);
            h = nullptr;
        }
        return;
    }
    static const bool registered = []
    {
        WNDCLASSW wc{};
        wc.hInstance = module();
        wc.lpfnWndProc = grid_proc;
        wc.lpszClassName = L"AssGraphics.FieldGrid.1";
        wc.hCursor = LoadCursorW(nullptr, IDC_IBEAM);
        return RegisterClassW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }();
    require(registered, L"Native field grid class unavailable");
    auto style = GetWindowLongPtrW(owner->hwnd, GWL_STYLE);
    if (!(style & WS_CLIPCHILDREN))
        SetWindowLongPtrW(owner->hwnd, GWL_STYLE, style | WS_CLIPCHILDREN);
    const auto thickness = std::max(1, MulDiv(1, dpi(owner->hwnd), 96));
    for (size_t i = 0; i < grid_windows.size(); ++i)
    {
        const bool active = i < cells + 1 || i >= 5;
        if (!active)
        {
            if (grid_windows[i])
                ShowWindow(grid_windows[i], SW_HIDE);
            continue;
        }
        if (!grid_windows[i])
        {
            grid_windows[i] =
                CreateWindowExW(0, L"AssGraphics.FieldGrid.1", L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
                                0, 0, 1, 1, owner->hwnd, nullptr, module(), this);
            wincheck(grid_windows[i] != nullptr, L"Native field grid creation failed");
        }
        RECT r = grid_bounds;
        if (i < 5)
        {
            r.left = std::min(grid_bounds.right - thickness, grid_bounds.left + int(i) * cell_extent);
            r.right = r.left + thickness;
        }
        else
        {
            r.top = i == 5 ? grid_bounds.top : grid_bounds.bottom - thickness;
            r.bottom = r.top + thickness;
        }
        RECT old{};
        GetWindowRect(grid_windows[i], &old);
        MapWindowPoints(nullptr, owner->hwnd, reinterpret_cast<POINT *>(&old), 2);
        if (!EqualRect(&r, &old))
            place_window(grid_windows[i], r.left, r.top, r.right - r.left, r.bottom - r.top);
        ShowWindow(grid_windows[i], SW_SHOWNA);
    }
}
void ControlExtension::paint_grid(HDC dc)
{
    if (!cells)
        return;
    const auto saved = SaveDC(dc);
    const auto color = owner->presentation ? owner->appearance_colors().border : owner->context->theme.muted;
    SetDCBrushColor(dc, RGB(BYTE(color.r * 255), BYTE(color.g * 255), BYTE(color.b * 255)));
    const auto thickness = std::max(1, MulDiv(1, dpi(owner->hwnd), 96));
    for (uint32_t i = 0; i <= cells; ++i)
    {
        const auto x = std::min(grid_bounds.right - thickness, grid_bounds.left + int(i) * cell_extent);
        RECT r{x, grid_bounds.top, x + thickness, grid_bounds.bottom};
        FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    }
    RECT top = grid_bounds, bottom = grid_bounds;
    top.bottom = top.top + thickness;
    bottom.top = bottom.bottom - thickness;
    FillRect(dc, &top, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    FillRect(dc, &bottom, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    RestoreDC(dc, saved);
}
void ControlExtension::format_field()
{
    if (!cells || formatting || !IsWindow(owner->hwnd))
        return;
    formatting = true;
    struct Reset
    {
        bool &b;
        ~Reset()
        {
            b = false;
        }
    } reset{formatting};
    CHARRANGE selection{};
    POINT scroll{};
    SendMessageW(owner->hwnd, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&selection));
    SendMessageW(owner->hwnd, EM_GETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&scroll));
    ComPtr<IRichEditOle> ole;
    require(SendMessageW(owner->hwnd, EM_GETOLEINTERFACE, 0, reinterpret_cast<LPARAM>(ole.GetAddressOf())) !=
                0,
            L"Native field text object unavailable");
    ComPtr<ITextDocument> document;
    check(ole.As(&document), L"Native field text formatting unavailable");
    check(document->Undo(tomSuspend, nullptr), L"Cannot suspend formatting undo");
    struct Resume
    {
        ITextDocument *p;
        ~Resume()
        {
            p->Undo(tomResume, nullptr);
        }
    } resume{document.Get()};
    RECT client{};
    GetClientRect(owner->hwnd, &client);
    const int cell =
        std::max(1, std::min(int(client.bottom - client.top), int(client.right - client.left) / int(cells)));
    cell_extent = cell;
    const int spare = std::max(0, int(client.right) - int(cells) * cell);
    const int left = owner->style_flags & AG_STYLE_ALIGN_RIGHT    ? spare
                     : owner->style_flags & AG_STYLE_ALIGN_CENTER ? spare / 2
                                                                  : 0;
    const int top = (int(client.bottom) - cell) / 2;
    grid_bounds = {left, top, left + int(cells) * cell, top + cell};
    wchar_t text[5]{};
    GetWindowTextW(owner->hwnd, text, 5);
    CHARRANGE all{0, -1};
    SendMessageW(owner->hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&all));
    PARAFORMAT2 paragraph{};
    paragraph.cbSize = sizeof(paragraph);
    paragraph.dwMask = PFM_ALIGNMENT | PFM_STARTINDENT | PFM_SPACEBEFORE;
    paragraph.wAlignment = PFA_LEFT;
    SendMessageW(owner->hwnd, EM_SETPARAFORMAT, 0, reinterpret_cast<LPARAM>(&paragraph));
    CHARFORMAT2W reset_spacing{};
    reset_spacing.cbSize = sizeof(reset_spacing);
    reset_spacing.dwMask = CFM_SPACING;
    SendMessageW(owner->hwnd, EM_SETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&reset_spacing));
    std::array<POINTL, 5> positions{};
    for (LONG i = 0; i <= LONG(wcslen(text)); ++i)
        SendMessageW(owner->hwnd, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&positions[i]), i);
    const auto length = LONG(wcslen(text));
    std::array<LONG, 4> widths{};
    for (LONG i = 0; i < length; ++i)
        widths[i] = positions[i + 1].x - positions[i].x;
    ComPtr<ITextRange> range;
    check(document->Range(0, 0, &range), L"Field metrics range unavailable");
    LONG unused{}, native_top{}, native_bottom{};
    const auto point_flags = tomStart | tomClientCoord | tomAllowOffClient;
    auto top_hr = range->GetPoint(point_flags | TA_TOP, &unused, &native_top);
    auto bottom_hr = range->GetPoint(point_flags | TA_BOTTOM, &unused, &native_bottom);
    int line_height = native_bottom - native_top;
    if (top_hr != S_OK || bottom_hr != S_OK || line_height <= 0)
    {
        auto dc = GetDC(owner->hwnd);
        auto font = SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(owner->hwnd, WM_GETFONT, 0, 0)));
        TEXTMETRICW metrics{};
        GetTextMetricsW(dc, &metrics);
        line_height = metrics.tmHeight;
        SelectObject(dc, font);
        ReleaseDC(owner->hwnd, dc);
        native_top = positions[0].y;
    }
    // Indent the first glyph, then track between glyph centres. Equal advances
    // alone put every glyph against the left divider of a proportional-font cell.
    const auto desired_left = left + (cell - (length ? widths[0] : 0)) / 2;
    const auto desired_top = top + std::max(0, (cell - line_height) / 2);
    paragraph.dxStartIndent = MulDiv(desired_left - positions[0].x, 1440, dpi(owner->hwnd));
    paragraph.dySpaceBefore = MulDiv(std::max(0, int(desired_top - native_top)), 1440, dpi(owner->hwnd));
    SendMessageW(owner->hwnd, EM_SETPARAFORMAT, 0, reinterpret_cast<LPARAM>(&paragraph));
    // Native glyph advances include Rich Edit's actual typography and fallback.
    // GDI's WM_GETFONT metrics do not necessarily describe that same advance.
    for (LONG i = 0; text[i]; ++i)
    {
        const auto origin = left + int(i) * cell + (cell - widths[i]) / 2;
        const auto next = i + 1 < length         ? left + int(i + 1) * cell + (cell - widths[i + 1]) / 2
                          : length < LONG(cells) ? left + int(i + 1) * cell + cell / 2
                                                 : origin + widths[i];
        CHARRANGE character{i, i + 1};
        SendMessageW(owner->hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&character));
        CHARFORMAT2W format{};
        format.cbSize = sizeof(format);
        format.dwMask = CFM_SPACING;
        format.sSpacing =
            SHORT(std::clamp(MulDiv(next - origin - widths[i], 1440, dpi(owner->hwnd)), -32768, 32767));
        SendMessageW(owner->hwnd, EM_SETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&format));
    }
    SendMessageW(owner->hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&selection));
    POINT fixed_scroll{};
    SendMessageW(owner->hwnd, EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&fixed_scroll));
    layout_grid();
    RedrawWindow(owner->hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}
void ControlExtension::hover_end()
{
    if (!hover)
        return;
    hover = false;
    UiCallbackScope source(owner);
    owner->event(AG_POINTER_LEAVE, 0);
}
void ControlExtension::draw_icon(DRAWITEMSTRUCT &item)
{
    owner->draw_button(item);
    const auto dc = item.hDC;
    const int saved = SaveDC(dc), scale = dpi(owner->hwnd);
    if (role == AG_UI_ROLE_STACK_BUTTON)
    {
        SetDCBrushColor(dc, RGB(65, 170, 95));
        SetDCPenColor(dc, RGB(18, 70, 30));
        SelectObject(dc, GetStockObject(DC_BRUSH));
        SelectObject(dc, GetStockObject(DC_PEN));
        const int x = (item.rcItem.left + item.rcItem.right) / 2,
                  y = (item.rcItem.top + item.rcItem.bottom) / 2;
        for (int i = 1; i >= -1; --i)
        {
            int cy = y + i * MulDiv(5, scale, 96);
            POINT p[4]{{x - MulDiv(9, scale, 96), cy},
                       {x, cy - MulDiv(4, scale, 96)},
                       {x + MulDiv(9, scale, 96), cy},
                       {x, cy + MulDiv(4, scale, 96)}};
            Polygon(dc, p, 4);
        }
    }
    else
    {
        const auto color =
            item.itemState & ODS_DISABLED ? owner->context->theme.muted : owner->context->theme.foreground;
        const auto rgb = RGB(BYTE(color.r * 255), BYTE(color.g * 255), BYTE(color.b * 255));
        const int x = item.rcItem.right - MulDiv(12, scale, 96);
        const int y = (item.rcItem.top + item.rcItem.bottom) / 2;
        disclosure_mark.draw(dc, x, y, scale, rgb);
    }
    RestoreDC(dc, saved);
}
bool ControlExtension::message(UINT m, WPARAM w, LPARAM l, LRESULT &result)
{
    const auto h = owner->hwnd;
    if ((m == WM_CANCELMODE) || (m == WM_SHOWWINDOW && !w) || (m == WM_ENABLE && !w) || m == WM_DESTROY)
    {
        hover_end();
        cancel();
    }
    if ((owner->event_flags & AG_CONTROL_NOTIFY_HOVER) && m == WM_MOUSEMOVE &&
        (GetMessageExtraInfo() & 0xffffff00) != 0xff515700 && IsWindowVisible(h) && IsWindowEnabled(h))
    {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, h, 0};
        TrackMouseEvent(&track);
        if (!hover)
        {
            hover = true;
            UiCallbackScope source(owner);
            owner->event(AG_POINTER_ENTER, 0);
        }
    }
    if (m == WM_MOUSELEAVE)
        hover_end();
    if (m == WM_SETFONT && role == AG_UI_ROLE_HEADING && !owner->presentation)
    {
        result = DefSubclassProc(h, m,
                                 reinterpret_cast<WPARAM>(owner->context->font(
                                     owner->context->theme.font_size * .75f * 1.15f, true, dpi(h))),
                                 l);
        return true;
    }
    if (field && !formatting)
    {
        if (m == WM_UNICHAR)
        {
            if (w == UNICODE_NOCHAR)
            {
                result = TRUE;
                return true;
            }
            if (w >= 32 && w <= 126)
                SendMessageW(h, WM_CHAR, w, l);
            result = 0;
            return true;
        }
        if (m == WM_KEYDOWN && ((w == 'V' && (GetKeyState(VK_CONTROL) & 0x8000)) ||
                                (w == VK_INSERT && (GetKeyState(VK_SHIFT) & 0x8000))))
        {
            SendMessageW(h, WM_PASTE, 0, 0);
            result = 0;
            return true;
        }
        if (m == WM_CHAR && w == 22)
        {
            result = 0;
            return true;
        }
        if (m == WM_SETTEXT || m == EM_REPLACESEL)
        {
            const auto text = l ? reinterpret_cast<const wchar_t *>(l) : L"";
            if (!(m == WM_SETTEXT ? valid(text) : insertion(text)))
            {
                result = FALSE;
                return true;
            }
            if (field_flags & AG_UI_FIELD_UPPERCASE)
            {
                std::wstring copy(text);
                for (auto &c : copy)
                    if (c >= L'a' && c <= L'z')
                        c -= L'a' - L'A';
                result = DefSubclassProc(h, m, w, reinterpret_cast<LPARAM>(copy.c_str()));
                return true;
            }
        }
        if (m == WM_CHAR && w >= 32 && w != 127)
        {
            wchar_t c = wchar_t(w);
            if ((field_flags & AG_UI_FIELD_UPPERCASE) && c >= L'a' && c <= L'z')
                c -= 32;
            if (!insertion(std::wstring_view(&c, 1)))
            {
                result = 0;
                return true;
            }
            result = DefSubclassProc(h, m, c, l);
            return true;
        }
        if (m == WM_PASTE || m == EM_PASTESPECIAL)
        {
            paste_literal_clipboard(h);
            result = 0;
            return true;
        }
        if (m == WM_SIZE || m == WM_SETFONT)
        {
            result = DefSubclassProc(h, m, w, l);
            format_field();
            return true;
        }
        if (m == WM_PRINTCLIENT && cells)
        {
            result = DefSubclassProc(h, m, w, l);
            paint_grid(reinterpret_cast<HDC>(w));
            return true;
        }
    }
    if (!compact)
        return false;
    if (m == WM_KILLFOCUS || m == WM_SIZE || (m == WM_CAPTURECHANGED && reinterpret_cast<HWND>(l) != h))
        cancel();
    if (m == WM_KEYDOWN && w == VK_ESCAPE && transaction)
    {
        cancel();
        result = 0;
        return true;
    }
    if (m == WM_LBUTTONDOWN || m == WM_LBUTTONDBLCLK)
    {
        begin();
        result = DefSubclassProc(h, m, w, l);
        if (GetCapture() != h)
            cancel();
        return true;
    }
    if (m == WM_LBUTTONUP && transaction)
    {
        ending = true;
        result = DefSubclassProc(h, m, w, l);
        ending = false;
        commit();
        return true;
    }
    if ((m == WM_KEYDOWN && (w == VK_LEFT || w == VK_RIGHT || w == VK_UP || w == VK_DOWN || w == VK_PRIOR ||
                             w == VK_NEXT || w == VK_HOME || w == VK_END)) ||
        m == WM_MOUSEWHEEL)
    {
        int delta{};
        if (m == WM_MOUSEWHEEL)
        {
            owner->wheel_remainder += GET_WHEEL_DELTA_WPARAM(w);
            delta = owner->wheel_remainder / 120;
            owner->wheel_remainder %= 120;
            if (!delta)
            {
                result = 0;
                return true;
            }
        }
        else
            delta = (w == VK_RIGHT || w == VK_UP || w == VK_PRIOR) ? 1 : -1;
        begin();
        auto value = owner->value();
        value = (m == WM_KEYDOWN && w == VK_HOME)  ? 0
                : (m == WM_KEYDOWN && w == VK_END) ? 100
                                                   : std::clamp(value + delta * slider_step, 0., 100.);
        owner->set_value(value);
        preview();
        commit();
        result = 0;
        return true;
    }
    return false;
}
} // namespace ag
ag_result ag_ui_slider_bind(ag_handle h, double value, uint32_t step, const wchar_t *label,
                            uint64_t generation, ag_ui_control_fn callback, void *user)
{
    return api(
        [&]
        {
            auto p = get<Control>(h, Kind::Control);
            p->ui();
            require(p->type == AG_SLIDER && p->minimum == 0 && p->maximum == 100 && std::isfinite(value) &&
                        value >= 0 && value <= 100 && (step == 1 || step == 25),
                    L"Invalid compact percent slider");
            auto &x = p->extra();
            require(!x.busy, L"Defer slider binding", HRESULT_FROM_WIN32(ERROR_BUSY));
            if (x.transaction && x.generation == generation && x.slider_step == step)
            {
                // Refreshing this owner must not end its active undo gesture.
                // The native preview wins until commit/cancel; new owner/config
                // uses a new generation (or changed step) to retire it silently.
                x.callback = callback;
                x.user = user;
                return;
            }
            if (x.compact && x.generation == generation && x.slider_step == step && x.exact == value &&
                x.imported == (label != nullptr) && (!label || x.imported_label == label) &&
                std::min(p->maximum, p->minimum + SendMessageW(p->hwnd, TBM_GETPOS, 0, 0) * p->step) ==
                    ag_slider_quantize(value, 0, 100, step))
            {
                x.callback = callback;
                x.user = user;
                return;
            }
            if (x.generation != generation)
                p->wheel_remainder = 0;
            std::wstring text = label ? label : L"";
            x.callback = nullptr;
            x.cancel();
            x.compact = true;
            x.slider_step = step;
            p->step = step;
            SendMessageW(p->hwnd, TBM_SETRANGEMAX, FALSE, 100 / step);
            x.imported = false;
            p->set_value(value);
            x.exact = value;
            x.imported = label != nullptr;
            x.imported_label = std::move(text);
            x.generation = generation;
            x.callback = callback;
            x.user = user;
            auto style = GetWindowLongPtrW(p->hwnd, GWL_STYLE);
            SetWindowLongPtrW(p->hwnd, GWL_STYLE,
                              x.imported ? style | TBS_NOTHUMB : style & ~LONG_PTR(TBS_NOTHUMB));
            SetPropW(p->hwnd, button_edges_property, p);
            x.label();
            x.layout();
            InvalidateRect(p->hwnd, nullptr, TRUE);
        });
}
ag_result ag_ui_field_configure(ag_handle h, uint32_t cells, uint32_t flags)
{
    return api(
        [&]
        {
            auto p = get<Control>(h, Kind::Control);
            p->ui();
            require(p->type == AG_EDIT && (cells == 0 || cells == 3 || cells == 4) && !(flags & ~3u) &&
                        (cells || !flags),
                    L"Invalid literal field options");
            auto &x = p->extra();
            require(!x.busy, L"Field busy", HRESULT_FROM_WIN32(ERROR_BUSY));
            const auto length = GetWindowTextLengthW(p->hwnd);
            std::wstring text(size_t(length) + 1, L'\0');
            GetWindowTextW(p->hwnd, text.data(), length + 1);
            text.resize(length);
            auto old_cells = x.cells, old_flags = x.field_flags;
            x.cells = cells;
            x.field_flags = flags;
            if (!x.valid(text))
            {
                x.cells = old_cells;
                x.field_flags = old_flags;
                require(false, L"Existing text violates field options");
            }
            // Rich text is used only for character tracking. All insertion endpoints
            // above remain literal; OLE drag/drop and auto-link recognition are off.
            ++p->silent_text;
            SetWindowTextW(p->hwnd, L"");
            auto mode = (cells || p->presentation) ? TM_RICHTEXT : TM_PLAINTEXT;
            const auto changed = SendMessageW(p->hwnd, EM_SETTEXTMODE, mode, 0);
            if (changed)
            {
                SetWindowTextW(p->hwnd, text.c_str());
                --p->silent_text;
                require(false, L"Native field mode unavailable");
            }
            if (!cells)
            {
                x.layout_grid();
                PARAFORMAT2 reset{};
                reset.cbSize = sizeof(reset);
                reset.dwMask = PFM_STARTINDENT | PFM_SPACEBEFORE;
                reset.dxStartIndent = 0;
                reset.dySpaceBefore = 0;
                SendMessageW(p->hwnd, EM_SETPARAFORMAT, 0, reinterpret_cast<LPARAM>(&reset));
                p->text_alignment(p->style_flags);
            }
            x.field = true;
            SendMessageW(p->hwnd, EM_AUTOURLDETECT, FALSE, 0);
            // Restricted ASCII fields do not host IME/TSF composition. Ordinary
            // Unicode AG_EDIT controls retain their existing input integration.
            SendMessageW(p->hwnd, EM_SETEDITSTYLE, SES_NOIME, SES_NOIME | SES_USECTF);
            SetWindowLongPtrW(p->hwnd, GWL_STYLE, GetWindowLongPtrW(p->hwnd, GWL_STYLE) | ES_NOOLEDRAGDROP);
            SendMessageW(p->hwnd, EM_EXLIMITTEXT, 0, LONG_MAX - 1);
            SendMessageW(p->hwnd, EM_SETTYPOGRAPHYOPTIONS, TO_ADVANCEDTYPOGRAPHY, TO_ADVANCEDTYPOGRAPHY);
            SetWindowTextW(p->hwnd, text.c_str());
            --p->silent_text;
            x.format_field();
            x.protect_field();
            if (p->presentation)
                p->appearance_changed();
        });
}
ag_result ag_ui_control_role_set(ag_handle h, uint32_t role)
{
    return api(
        [&]
        {
            auto p = get<Control>(h, Kind::Control);
            p->ui();
            require(role <= AG_UI_ROLE_SELECTOR_BUTTON, L"Unknown control role");
            const bool field = p->type == AG_EDIT || p->type == AG_NUMERIC;
            const bool label = p->type == AG_LABEL || p->type == AG_INDICATOR;
            require((role == AG_UI_ROLE_NORMAL && (field || label || p->type == AG_BUTTON)) ||
                        (role == AG_UI_ROLE_MUTED && (field || label)) ||
                        (role == AG_UI_ROLE_HEADING && label) || (role == AG_UI_ROLE_READONLY && field) ||
                        (role >= AG_UI_ROLE_STACK_BUTTON && p->type == AG_BUTTON),
                    L"Role is not supported for this control kind");
            auto &x = p->extra();
            require(!x.busy, L"Role callback busy", HRESULT_FROM_WIN32(ERROR_BUSY));
            x.role = role;
            if (p->text_control())
            {
                SendMessageW(p->hwnd, EM_SETREADONLY, role == AG_UI_ROLE_READONLY, 0);
                p->text_color();
            }
            if (p->type == AG_BUTTON && !p->presentation)
            {
                auto flags = p->style_flags;
                check(ag_control_style(p, role >= AG_UI_ROLE_STACK_BUTTON ? flags | AG_STYLE_FLAT : flags),
                      L"Button role style failed");
            }
            SendMessageW(p->hwnd, WM_SETFONT,
                         reinterpret_cast<WPARAM>(p->context->font(0, false, dpi(p->hwnd))), TRUE);
            InvalidateRect(p->hwnd, nullptr, TRUE);
        });
}
