// Included after the native Control definition. These opt-ins reuse its HWND,
// parent routing, font cache and silent setters; no second editing model exists.
namespace ag
{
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
    auto text = imported ? imported_label : numeric_text(owner->value(), 0) + L"%";
    if (!label_cached || text != display_cache)
    {
        wincheck(SetWindowTextW(owner->value_label, text.c_str()), L"Slider label update failed");
        display_cache = std::move(text);
        label_cached = true;
    }
}
void ControlExtension::layout()
{
    RECT r{};
    GetWindowRect(owner->hwnd, &r);
    MapWindowPoints(nullptr, owner->parent, reinterpret_cast<POINT *>(&r), 2);
    MoveWindow(owner->value_label, r.right + MulDiv(4, dpi(owner->hwnd), 96), r.top,
               MulDiv(60, dpi(owner->hwnd), 96), r.bottom - r.top, TRUE);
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
    const int cell = std::max(1, int(client.bottom - client.top));
    wchar_t text[5]{};
    GetWindowTextW(owner->hwnd, text, 5);
    CHARRANGE all{0, -1};
    SendMessageW(owner->hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&all));
    CHARFORMAT2W reset_spacing{};
    reset_spacing.cbSize = sizeof(reset_spacing);
    reset_spacing.dwMask = CFM_SPACING;
    SendMessageW(owner->hwnd, EM_SETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&reset_spacing));
    std::array<POINTL, 5> positions{};
    for (LONG i = 0; i <= LONG(wcslen(text)); ++i)
        SendMessageW(owner->hwnd, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&positions[i]), i);
    // Native glyph advances include Rich Edit's actual typography and fallback.
    // GDI's WM_GETFONT metrics do not necessarily describe that same advance.
    for (LONG i = 0; text[i]; ++i)
    {
        const auto advance = positions[i + 1].x - positions[i].x;
        CHARRANGE character{i, i + 1};
        SendMessageW(owner->hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&character));
        CHARFORMAT2W format{};
        format.cbSize = sizeof(format);
        format.dwMask = CFM_SPACING;
        format.sSpacing = SHORT(std::clamp(MulDiv(cell - advance, 1440, dpi(owner->hwnd)), -32768, 32767));
        SendMessageW(owner->hwnd, EM_SETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&format));
    }
    SendMessageW(owner->hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&selection));
    SendMessageW(owner->hwnd, EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&scroll));
    InvalidateRect(owner->hwnd, nullptr, TRUE);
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
        const auto color = owner->context->theme.foreground;
        SetDCPenColor(dc, RGB(BYTE(color.r * 255), BYTE(color.g * 255), BYTE(color.b * 255)));
        SelectObject(dc, GetStockObject(DC_PEN));
        int x = item.rcItem.right - MulDiv(12, scale, 96), y = (item.rcItem.top + item.rcItem.bottom) / 2;
        MoveToEx(dc, x - 4, y - 2, nullptr);
        LineTo(dc, x, y + 2);
        LineTo(dc, x + 4, y - 2);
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
    if (m == WM_SETFONT && role == AG_UI_ROLE_HEADING)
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
            std::wstring text;
            if (OpenClipboard(h))
            {
                const auto data = GetClipboardData(CF_UNICODETEXT);
                if (data)
                {
                    auto ptr = static_cast<const wchar_t *>(GlobalLock(data));
                    if (ptr)
                    {
                        const auto capacity = GlobalSize(data) / sizeof(wchar_t);
                        const auto length = wcsnlen_s(ptr, capacity);
                        if (length < capacity)
                            text.assign(ptr, length);
                        GlobalUnlock(data);
                    }
                }
                CloseClipboard();
                if (insertion(text))
                    SendMessageW(h, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(text.c_str()));
            }
            result = 0;
            return true;
        }
        if (m == WM_SIZE || m == WM_SETFONT)
        {
            result = DefSubclassProc(h, m, w, l);
            format_field();
            return true;
        }
        if ((m == WM_PAINT || m == WM_PRINTCLIENT) && cells)
        {
            result = DefSubclassProc(h, m, w, l);
            auto dc = m == WM_PRINTCLIENT ? reinterpret_cast<HDC>(w) : GetDC(h);
            auto saved = SaveDC(dc);
            RECT client{};
            GetClientRect(h, &client);
            auto c = owner->context->theme.muted;
            SetDCPenColor(dc, RGB(BYTE(c.r * 255), BYTE(c.g * 255), BYTE(c.b * 255)));
            SelectObject(dc, GetStockObject(DC_PEN));
            int cell = client.bottom - client.top;
            POINTL origin{};
            SendMessageW(h, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&origin), 0);
            for (uint32_t i = 1; i < cells; ++i)
            {
                MoveToEx(dc, origin.x + int(i) * cell, 0, nullptr);
                LineTo(dc, origin.x + int(i) * cell, cell);
            }
            RestoreDC(dc, saved);
            if (m == WM_PAINT)
                ReleaseDC(h, dc);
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
            auto mode = cells ? TM_RICHTEXT : TM_PLAINTEXT;
            const auto changed = SendMessageW(p->hwnd, EM_SETTEXTMODE, mode, 0);
            if (changed)
            {
                SetWindowTextW(p->hwnd, text.c_str());
                --p->silent_text;
                require(false, L"Native field mode unavailable");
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
            if (p->type == AG_BUTTON)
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
