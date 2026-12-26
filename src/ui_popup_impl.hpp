// Private transient host; Window::run routes only event traffic to the active
// session. Native list/edit/button children own editing and accessibility.
namespace ag
{
namespace
{
thread_local std::vector<Popup *> popup_bindings;
struct Popup final : Object
{
    Object *anchor_object{};
    HWND anchor{}, previous_focus{}, header{}, header_secondary{}, destination{};
    std::wstring header_text, secondary_text, destination_text;
    float palette_column_width{};
    std::vector<HWND> ancestors;
    std::unique_ptr<List> list;
    ag_handle editor{};
    std::array<ag_handle, 3> buttons{};
    std::array<uint64_t, 3> action_ids{};
    uint32_t action_count{}, flags{};
    uint64_t id{}, generation{};
    float width{}, row_height{};
    ag_ui_popup_fn callback{};
    void *user{};
    bool open{}, keyboard{}, busy{}, positioning{}, entered{}, transit{}, editing{}, horizontal{},
        disposing{}, last_keyboard{};
    POINT transit_origin{};
    LONG distance{};
    RECT source_rect{}, panel_rect{}, bridge{};
    Popup(Context *c) : Object(Kind::UiPopup, c) {}
    ~Popup()
    {
        disposing = true;
        std::erase(popup_bindings, this);
        callback = nullptr;
        close(AG_UI_DISMISS_SOURCE, false);
        for (auto h : ancestors)
            if (IsWindow(h))
                RemoveWindowSubclass(h, source_proc, reinterpret_cast<UINT_PTR>(this));
        for (auto h : buttons)
            if (h)
                ag_destroy(h);
        if (editor)
            ag_destroy(editor);
        list.reset();
        if (IsWindow(hwnd))
            DestroyWindow(hwnd);
    }
    bool callback_active() const override
    {
        return busy;
    }
    void mutable_session()
    {
        ui();
        require(!busy, L"Defer popup source mutation", HRESULT_FROM_WIN32(ERROR_BUSY));
    }
    void emit(uint32_t event_kind, uint32_t reason = 0, uint64_t row = 0, uint64_t action = 0,
              uint64_t before = 0)
    {
        if (!callback || busy || disposing)
            return;
        ag_ui_popup_event e{sizeof(e), 1, event_kind, reason, id, generation, row, action, before};
        UiCallbackScope source(anchor_object ? anchor_object : this);
        busy = true;
        struct Reset
        {
            bool &b;
            ~Reset()
            {
                b = false;
            }
        } reset{busy};
        callback(user, &e);
    }
    void close(uint32_t reason, bool restore)
    {
        if (!open)
            return;
        open = false;
        if (anchor_object && anchor_object->presentation)
        {
            anchor_object->presentation->expanded = false;
            ui_invalidate(anchor_object);
        }
        if (active_popup == this)
            active_popup = nullptr;
        if (list)
            list->cancel();
        ShowWindow(hwnd, SW_HIDE);
        for (auto object : context->objects)
            if (object->tooltip)
                SendMessageW(object->tooltip, TTM_ACTIVATE, !control_tooltip_suppressed(object), 0);
        if (restore && IsWindow(previous_focus) && IsWindowVisible(previous_focus) &&
            IsWindowEnabled(previous_focus))
            SetFocus(previous_focus);
        emit(AG_UI_POPUP_DISMISSED, reason);
    }
    static void __cdecl list_event(void *user, const ag_ui_list_event *e)
    {
        auto p = static_cast<Popup *>(user);
        if (!p->open || e->generation != p->generation)
            return;
        switch (e->kind)
        {
        case 8:
            p->emit(AG_UI_POPUP_CHOSEN, 0, e->row_id);
            break;
        case AG_UI_LIST_COPY:
            p->emit(AG_UI_POPUP_COPY, 0, e->row_id);
            break;
        case AG_UI_LIST_PASTE:
            p->emit(AG_UI_POPUP_PASTE, 0, e->row_id);
            break;
        case AG_UI_LIST_DROP:
            p->emit(AG_UI_POPUP_DROP, 0, e->row_id, 0, e->before_id);
            break;
        case AG_UI_LIST_DRAG_CANCELLED:
            p->emit(AG_UI_POPUP_DRAG_CANCELLED, 0, e->row_id);
            break;
        }
    }
    static void __cdecl button_event(void *user, uint32_t index, uint32_t kind, double)
    {
        auto p = static_cast<Popup *>(user);
        if (p->open && kind == AG_CLICK && index < p->action_count &&
            IsWindowEnabled(object(p->buttons[index])->hwnd))
            p->emit(AG_UI_POPUP_ACTION, 0, 0, p->action_ids[index]);
    }
    bool source_visible()
    {
        if (!IsWindow(anchor) || !IsWindowVisible(anchor) || !IsWindowEnabled(anchor))
            return false;
        if (!GetWindowRect(anchor, &source_rect))
            return false;
        RECT visible = source_rect;
        for (auto parent = GetParent(anchor); parent; parent = GetParent(parent))
        {
            if (!IsWindowVisible(parent) || !IsWindowEnabled(parent) || IsIconic(parent))
                return false;
            RECT r{};
            GetClientRect(parent, &r);
            MapWindowPoints(parent, nullptr, reinterpret_cast<POINT *>(&r), 2);
            if (!IntersectRect(&visible, &visible, &r))
                return false;
            // GetParent returns an owner for WS_POPUP. Owners constrain
            // lifetime/z-order, not the owned window's physical client clip.
            if (!(GetWindowLongPtrW(parent, GWL_STYLE) & WS_CHILD))
                break;
        }
        return true;
    }
    void position(bool use_popup_dpi = false)
    {
        if (positioning || !IsWindow(hwnd) || !list)
            return;
        positioning = true;
        struct Reset
        {
            bool &b;
            ~Reset()
            {
                b = false;
            }
        } reset{positioning};
        if (!source_visible())
        {
            close(AG_UI_DISMISS_SOURCE, false);
            return;
        }
        MONITORINFO monitor{sizeof(monitor)};
        wincheck(GetMonitorInfoW(MonitorFromRect(&source_rect, MONITOR_DEFAULTTONEAREST), &monitor),
                 L"Popup work area unavailable");
        const auto scale = use_popup_dpi ? dpi(hwnd) : dpi(anchor);
        const int frame =
            presentation ? std::max(0, int(std::lround(presentation->profile.border_width * scale / 96.f)))
                         : 0;
        const int gap = MulDiv(6, scale, 96),
                  padding = frame + (presentation && !horizontal ? 0 : MulDiv(4, scale, 96));
        const int head = presentation
                             ? (!header_text.empty() || !secondary_text.empty() ? MulDiv(44, scale, 96) : 0)
                         : GetWindowTextLengthW(header) ? MulDiv(28, scale, 96)
                                                        : 0;
        const int destination_height = presentation && !destination_text.empty() ? MulDiv(26, scale, 96) : 0;
        const int action_height = (action_count || editing) ? MulDiv(presentation ? 53 : 34, scale, 96) : 0;
        const int footer = destination_height + action_height;
        const int row = std::max(1, int(std::lround(row_height * scale / 96.f)));
        const int w =
            std::min(int(std::lround(width * scale / 96.f)), int(monitor.rcWork.right - monitor.rcWork.left));
        const int desired = horizontal ? row : row * std::clamp(int(list->rows.size()), 1, 12);
        const int height =
            std::min(desired + head + footer + 2 * padding, int(monitor.rcWork.bottom - monitor.rcWork.top));
        int x = source_rect.right + gap, y = source_rect.top;
        if (flags & AG_UI_POPUP_BELOW)
        {
            x = source_rect.left;
            y = source_rect.bottom + gap;
        }
        else if (x + w > monitor.rcWork.right)
            x = source_rect.left - gap - w;
        x = std::clamp(x, int(monitor.rcWork.left), int(monitor.rcWork.right) - w);
        y = std::clamp(y, int(monitor.rcWork.top), int(monitor.rcWork.bottom) - height);
        SetWindowPos(hwnd, HWND_TOP, x, y, w, height, SWP_NOACTIVATE);
        if (!use_popup_dpi && dpi(hwnd) != scale)
        {
            positioning = false;
            position(true);
            return;
        }
        auto font = context->font(0, false, dpi(hwnd));
        for (auto child : std::array<HWND, 2>{list->hwnd, editor ? object(editor)->hwnd : nullptr})
            if (child && reinterpret_cast<HFONT>(SendMessageW(child, WM_GETFONT, 0, 0)) != font)
                SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        const auto heading = context->font(0, true, dpi(hwnd));
        if (reinterpret_cast<HFONT>(SendMessageW(header, WM_GETFONT, 0, 0)) != heading)
            SendMessageW(header, WM_SETFONT, reinterpret_cast<WPARAM>(heading), TRUE);
        for (auto button : buttons)
            if (button)
            {
                auto child = object(button)->hwnd;
                if (reinterpret_cast<HFONT>(SendMessageW(child, WM_GETFONT, 0, 0)) != font)
                    SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
            }
        GetWindowRect(hwnd, &panel_rect);
        bridge = {std::min(source_rect.right, panel_rect.right), source_rect.top,
                  std::max(source_rect.left, panel_rect.left), source_rect.bottom};
        if (flags & AG_UI_POPUP_BELOW)
            bridge = {source_rect.left, source_rect.bottom, source_rect.right, panel_rect.top};
        const int inset = presentation ? MulDiv(10, scale, 96) : padding;
        const int secondary_width =
            presentation && !secondary_text.empty()
                ? std::min((w - 2 * inset) / 2,
                           int(std::ceil(ui_text_width(this, secondary_text, AG_UI_FONT_SECONDARY) * scale /
                                         96.f)) +
                               2 * inset)
                : 0;
        place_window(header, padding, padding, w - 2 * padding - secondary_width, head);
        if (header_secondary)
        {
            ShowWindow(header_secondary, head && !secondary_text.empty() ? SW_SHOWNA : SW_HIDE);
            place_window(header_secondary, w - padding - secondary_width, padding, secondary_width, head);
        }
        if (destination)
        {
            ShowWindow(destination, destination_height ? SW_SHOWNA : SW_HIDE);
            place_window(destination, padding, height - padding - footer, w - 2 * padding,
                         destination_height);
        }
        place_window(list->hwnd, padding, padding + head, w - 2 * padding,
                     std::max(1, height - head - footer - 2 * padding));
        if (horizontal)
            SendMessageW(list->hwnd, LB_SETCOLUMNWIDTH,
                         palette_column_width > 0 ? std::lround(palette_column_width * scale / 96.f) : row,
                         0);
        const int action_gap = presentation ? MulDiv(8, scale, 96) : 0;
        const int action_padding = presentation ? frame + MulDiv(10, scale, 96) : padding;
        const int button_width =
            action_count ? (w - 2 * action_padding - int(action_count - 1) * action_gap) / int(action_count)
                         : 0;
        const int button_top = height - padding - action_height + (presentation ? MulDiv(10, scale, 96) : 0);
        const int button_height = presentation ? MulDiv(33, scale, 96) : action_height - padding;
        for (uint32_t i = 0; i < 3; ++i)
            if (buttons[i])
            {
                auto h = object(buttons[i])->hwnd;
                ShowWindow(h, !editing && i < action_count ? SW_SHOWNA : SW_HIDE);
                if (!editing && i < action_count)
                    place_window(h, action_padding + int(i) * (button_width + action_gap), button_top,
                                 button_width, button_height);
            }
        if (editor)
        {
            auto h = object(editor)->hwnd;
            ShowWindow(h, editing ? SW_SHOWNA : SW_HIDE);
            if (editing)
                place_window(h, action_padding, button_top, w - 2 * action_padding, button_height);
        }
    }

    void appearance_changed() override
    {
        auto &n = *presentation;
        n.owner = this;
        n.style.role = AG_UI_AP_LIST;
        n.style.surface = AG_UI_SURFACE_WHITE;
        if (!header_secondary)
            header_secondary = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | SS_OWNERDRAW | SS_NOPREFIX, 0, 0,
                                               1, 1, hwnd, nullptr, module(), nullptr);
        if (!destination)
            destination = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | SS_OWNERDRAW | SS_NOPREFIX, 0, 0, 1,
                                          1, hwnd, nullptr, module(), nullptr);
        wincheck(header_secondary && destination, L"Popup caption creation failed");
        SetWindowLongPtrW(header, GWL_STYLE,
                          (GetWindowLongPtrW(header, GWL_STYLE) & ~LONG_PTR(SS_TYPEMASK)) | SS_OWNERDRAW |
                              SS_NOPREFIX);
        if (header_text.empty())
        {
            header_text.resize(size_t(GetWindowTextLengthW(header)) + 1);
            header_text.resize(GetWindowTextW(header, header_text.data(), int(header_text.size())));
        }
        auto style = n.style;
        style.font_role = AG_UI_FONT_DATA;
        list->presentation = ui_copy_presentation(&n.profile, &style);
        list->appearance_changed();
        if (editor)
        {
            check(ag_ui_presentation_defaults(AG_UI_AP_FIELD, &style), L"Popup edit defaults failed");
            check(ag_ui_presentation_set(editor, &n.profile, &style), L"Popup edit appearance failed");
        }
        for (auto h : buttons)
            if (h)
            {
                check(ag_ui_presentation_defaults(AG_UI_AP_BUTTON, &style), L"Popup action defaults failed");
                style.surface = AG_UI_SURFACE_MENU_FOOTER;
                style.insets = {6, 3, 6, 3};
                check(ag_ui_presentation_set(h, &n.profile, &style), L"Popup action appearance failed");
            }
        Object::appearance_changed();
        position();
    }
    void appearance_metrics(const wchar_t *text, float available, ag_ui_metrics &m) override
    {
        ui_metrics_base(this, text, available, m);
        list->appearance_metrics(nullptr, available, m);
        m.preferred.x = std::max(m.preferred.x, width);
        m.preferred.y += float((!header_text.empty() || !secondary_text.empty() ? 44 : 0) +
                               (destination_text.empty() ? 0 : 26) + (action_count || editing ? 53 : 0) + 8);
    }
    static int64_t cross(POINT a, POINT b, POINT p)
    {
        return int64_t(b.x - a.x) * (p.y - a.y) - int64_t(b.y - a.y) * (p.x - a.x);
    }
    bool triangle(POINT p)
    {
        const bool right = panel_rect.left >= source_rect.right;
        const LONG edge = right ? panel_rect.left : panel_rect.right;
        POINT a{edge, panel_rect.top}, b{edge, panel_rect.bottom};
        auto x = cross(transit_origin, a, p), y = cross(a, b, p), z = cross(b, transit_origin, p);
        const bool inside = (x >= 0 && y >= 0 && z >= 0) || (x <= 0 && y <= 0 && z <= 0);
        const LONG d = std::abs(edge - p.x);
        if (!inside || d > distance)
            return false;
        distance = d;
        return true;
    }
    void pointer(POINT p)
    {
        if (!open)
            return;
        if (PtInRect(&source_rect, p))
        {
            transit_origin = p;
            distance =
                std::abs((panel_rect.left >= source_rect.right ? panel_rect.left : panel_rect.right) - p.x);
            transit = true;
            return;
        }
        if (PtInRect(&panel_rect, p))
        {
            entered = true;
            transit = false;
            keyboard = false;
            return;
        }
        if (keyboard || (editing && GetFocus() == object(editor)->hwnd))
            return;
        if (PtInRect(&bridge, p))
            return;
        if (!(flags & AG_UI_POPUP_BELOW) && !entered && transit && triangle(p))
            return;
        close(AG_UI_DISMISS_LEAVE, false);
    }
    static LRESULT CALLBACK source_proc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) noexcept
    {
        auto p = reinterpret_cast<Popup *>(data);
        try
        {
            if (h == p->anchor)
            {
                if (m == WM_LBUTTONDOWN)
                    p->last_keyboard = false;
                if (m == WM_KEYDOWN && (w == VK_RETURN || w == VK_SPACE || w == VK_DOWN))
                    p->last_keyboard = true;
                if (m == WM_KEYDOWN && w == VK_DOWN && !(p->flags & AG_UI_POPUP_CALLER_DOWN) &&
                    !(GetKeyState(VK_CONTROL) & 0x8000) && !(GetKeyState(VK_MENU) & 0x8000))
                {
                    if (!(l & (LPARAM(1) << 30)))
                        p->show(true);
                    return 0;
                }
            }
            if (m == WM_NCDESTROY)
            {
                RemoveWindowSubclass(h, source_proc, reinterpret_cast<UINT_PTR>(p));
                if (h == p->anchor)
                {
                    p->close(AG_UI_DISMISS_SOURCE, false);
                    p->anchor = nullptr;
                    p->anchor_object = nullptr;
                }
            }
            if ((m == WM_SHOWWINDOW && !w) || (m == WM_ENABLE && !w))
                p->close(AG_UI_DISMISS_SOURCE, false);
            if (m == WM_ACTIVATE && LOWORD(w) == WA_INACTIVE && reinterpret_cast<HWND>(l) != p->hwnd)
                p->close(AG_UI_DISMISS_DEACTIVATE, false);
            if (p->open && (m == WM_WINDOWPOSCHANGED || m == WM_DPICHANGED || m == WM_SIZE ||
                            m == WM_VSCROLL || m == WM_MOUSEWHEEL))
                p->position();
            if (p->open && (m == WM_MOUSEMOVE || m == WM_MOUSELEAVE))
            {
                POINT point{};
                GetCursorPos(&point);
                p->pointer(point);
                TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, h, 0};
                TrackMouseEvent(&t);
            }
        }
        catch (...)
        {
            error = L"Popup source event failed";
        }
        return DefSubclassProc(h, m, w, l);
    }
    static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) noexcept
    {
        auto p = reinterpret_cast<Popup *>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (m == WM_NCCREATE)
        {
            p = static_cast<Popup *>(reinterpret_cast<CREATESTRUCTW *>(l)->lpCreateParams);
            p->hwnd = h;
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(p));
        }
        if (!p)
            return DefWindowProcW(h, m, w, l);
        try
        {
            if (m == WM_ERASEBKGND)
            {
                auto c = p->presentation ? p->presentation->profile.surface : p->context->theme.background;
                SetDCBrushColor(reinterpret_cast<HDC>(w),
                                RGB(BYTE(c.r * 255), BYTE(c.g * 255), BYTE(c.b * 255)));
                RECT r{};
                GetClientRect(h, &r);
                FillRect(reinterpret_cast<HDC>(w), &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
                return 1;
            }
            if (p->presentation && m == WM_DRAWITEM && l)
            {
                auto item = reinterpret_cast<DRAWITEMSTRUCT *>(l);
                uint32_t role{};
                std::wstring_view text;
                if (item->hwndItem == p->header)
                {
                    role = AG_UI_FONT_MENU;
                    text = p->header_text;
                }
                else if (item->hwndItem == p->header_secondary)
                {
                    role = AG_UI_FONT_SECONDARY;
                    text = p->secondary_text;
                }
                else if (item->hwndItem == p->destination)
                {
                    role = AG_UI_FONT_SECONDARY;
                    text = p->destination_text;
                }
                else
                    return DefWindowProcW(h, m, w, l);
                auto &a = p->presentation->profile;
                UiPaintBuffer buffer(p, item->hDC, item->rcItem);
                const auto dc = buffer.dc();
                ui_fill(p, dc, item->rcItem,
                        item->hwndItem == p->destination ? a.menu_footer : a.menu_header);
                auto box = item->rcItem;
                const LONG inset = MulDiv(10, dpi(h), 96);
                box.left += inset;
                box.right -= inset;
                if (item->hwndItem == p->header_secondary)
                {
                    const auto &primary = ui_font(p, AG_UI_FONT_MENU, true).metrics;
                    const auto &secondary = ui_font(p, AG_UI_FONT_SECONDARY).metrics;
                    const float scale = dpi(h) / 96.f;
                    const auto baseline =
                        box.top + LONG(std::lround((box.bottom - box.top - primary.line_height * scale) / 2 +
                                                   primary.ascent * scale));
                    box.top = baseline - LONG(std::lround(secondary.ascent * scale));
                    box.bottom = box.top + LONG(std::lround(secondary.line_height * scale));
                }
                ui_text(p, dc, box, text, role, role == AG_UI_FONT_MENU ? a.text : a.secondary,
                        item->hwndItem == p->header_secondary ? AG_UI_ALIGN_RIGHT : AG_UI_ALIGN_LEFT,
                        role == AG_UI_FONT_MENU, true);
                buffer.finish();
                return TRUE;
            }
            if (p->presentation && (m == WM_PAINT || m == WM_PRINTCLIENT))
            {
                PAINTSTRUCT ps{};
                auto dc = m == WM_PRINTCLIENT ? reinterpret_cast<HDC>(w) : BeginPaint(h, &ps);
                RECT r{};
                GetClientRect(h, &r);
                UiPaintSession draw(p, dc, r);
                const LONG frame =
                    std::max(0L, LONG(std::lround(p->presentation->profile.border_width * dpi(h) / 96.f)));
                draw.fill(r, p->presentation->profile.border);
                RECT inner{frame, frame, std::max(frame, r.right - frame), std::max(frame, r.bottom - frame)};
                draw.fill(inner, p->presentation->profile.surface);
                if (p->action_count || p->editing || !p->destination_text.empty())
                {
                    const int footer = MulDiv((p->action_count || p->editing ? 53 : 0) +
                                                  (!p->destination_text.empty() ? 26 : 0),
                                              dpi(h), 96);
                    RECT area{frame, std::max(frame, r.bottom - frame - footer), r.right - frame,
                              r.bottom - frame};
                    draw.fill(area, p->presentation->profile.menu_footer);
                    draw.line({area.left, area.top}, {area.right, area.top}, p->presentation->profile.rule,
                              1);
                }
                draw.finish();
                if (m == WM_PAINT)
                    EndPaint(h, &ps);
                return 0;
            }
            if (m == WM_CTLCOLORSTATIC)
            {
                const auto bg = p->context->theme.background, fg = p->context->theme.foreground;
                const auto dc = reinterpret_cast<HDC>(w);
                SetTextColor(dc, RGB(BYTE(fg.r * 255), BYTE(fg.g * 255), BYTE(fg.b * 255)));
                SetBkColor(dc, RGB(BYTE(bg.r * 255), BYTE(bg.g * 255), BYTE(bg.b * 255)));
                SetDCBrushColor(dc, GetBkColor(dc));
                return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
            }
            if (m == WM_CLOSE)
            {
                p->close(AG_UI_DISMISS_CALLER, true);
                return 0;
            }
            if (m == WM_ACTIVATE && LOWORD(w) == WA_INACTIVE &&
                reinterpret_cast<HWND>(l) != GetAncestor(p->anchor, GA_ROOT))
                p->close(AG_UI_DISMISS_DEACTIVATE, false);
            if (m == WM_DPICHANGED)
                p->position();
            if (m == WM_NCDESTROY)
            {
                p->close(AG_UI_DISMISS_SOURCE, false);
                p->hwnd = nullptr;
                SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            }
        }
        catch (...)
        {
            error = L"Popup event failed";
        }
        return DefWindowProcW(h, m, w, l);
    }
    void create(Object *source, float w, float row, uint32_t options)
    {
        anchor_object = source;
        anchor = source->hwnd;
        width = w;
        row_height = row;
        flags = options;
        WNDCLASSEXW wc{sizeof(wc)};
        wc.hInstance = module();
        wc.lpfnWndProc = proc;
        wc.lpszClassName = L"AssGraphics.Transient.1";
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        require(RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS,
                L"Popup class unavailable");
        hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_CONTROLPARENT, wc.lpszClassName, L"",
                               WS_POPUP | WS_CLIPCHILDREN, 0, 0, 1, 1, GetAncestor(anchor, GA_ROOT), nullptr,
                               module(), this);
        wincheck(hwnd != nullptr, L"Popup creation failed");
        wincheck(SetPropW(hwnd, popup_property, this), L"Popup identity failed");
        header = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 1, 1, hwnd,
                                 nullptr, module(), nullptr);
        SendMessageW(header, WM_SETFONT, reinterpret_cast<WPARAM>(context->font(0, true, dpi(anchor))), TRUE);
        list = std::make_unique<List>(context);
        list->id = id;
        list->row_height = row;
        list->flags = options & 7;
        list->callback = list_event;
        list->user = this;
        list->popup = this;
        list->create(hwnd, {0, 0, 1, 1}, horizontal);
        for (auto parent = anchor; parent; parent = GetParent(parent))
        {
            ancestors.push_back(parent);
            wincheck(SetWindowSubclass(parent, source_proc, reinterpret_cast<UINT_PTR>(this),
                                       reinterpret_cast<DWORD_PTR>(this)),
                     L"Popup source tracking failed");
        }
        popup_bindings.push_back(this);
        if (source->presentation)
        {
            auto style = source->presentation->style;
            style.role = AG_UI_AP_LIST;
            style.surface = AG_UI_SURFACE_WHITE;
            style.font_role = AG_UI_FONT_DATA;
            style.flags = AG_UI_AP_ELLIPSIS | AG_UI_AP_HATCH_MUTED;
            style.insets = {14, 8, 14, 8};
            style.disclosure = AG_UI_DISCLOSURE_NONE;
            style.segment = AG_UI_SEGMENT_NONE;
            style.expanded = 0;
            presentation = ui_copy_presentation(&source->presentation->profile, &style);
            appearance_changed();
        }
    }
    void show(bool keys)
    {
        require(anchor && source_visible(), L"Popup anchor unavailable", E_ABORT);
        if (active_popup && active_popup != this)
            active_popup->close(AG_UI_DISMISS_CALLER, false);
        if (open)
        {
            keyboard = keyboard || keys;
            return;
        }
        previous_focus = GetFocus();
        keyboard = keys;
        entered = false;
        transit = false;
        position();
        open = true;
        if (anchor_object && anchor_object->presentation)
        {
            anchor_object->presentation->expanded = true;
            ui_invalidate(anchor_object);
        }
        active_popup = this;
        for (auto object : context->objects)
            if (object->tooltip)
                SendMessageW(object->tooltip, TTM_ACTIVATE, FALSE, 0);
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        SetFocus(editing ? object(editor)->hwnd : list->hwnd);
        POINT point{};
        GetCursorPos(&point);
        if (PtInRect(&source_rect, point))
            pointer(point);
    }
};
static bool popup_route(MSG &m)
{
    if (m.message == WM_KEYDOWN && (m.wParam == VK_DOWN || m.wParam == VK_RETURN || m.wParam == VK_SPACE))
        for (auto source : popup_bindings)
            if (source->anchor == GetFocus())
            {
                source->last_keyboard = true;
                if (m.wParam == VK_DOWN && !(source->flags & AG_UI_POPUP_CALLER_DOWN) &&
                    !(GetKeyState(VK_CONTROL) & 0x8000) && !(GetKeyState(VK_MENU) & 0x8000))
                {
                    if (!(m.lParam & (LPARAM(1) << 30)))
                        source->show(true);
                    return true;
                }
                break;
            }
    auto p = active_popup;
    if (!p || !p->open)
        return false;
    if (m.message == WM_MOUSEMOVE || m.message == WM_NCMOUSEMOVE || m.message == WM_MOUSELEAVE ||
        m.message == WM_LBUTTONDOWN || m.message == WM_RBUTTONDOWN || m.message == WM_MBUTTONDOWN ||
        m.message == WM_MOUSEWHEEL)
    {
        POINT point{};
        GetCursorPos(&point);
        if (m.message == WM_MOUSEWHEEL)
            point = {GET_X_LPARAM(m.lParam), GET_Y_LPARAM(m.lParam)};
        if (m.message == WM_MOUSEMOVE || m.message == WM_LBUTTONDOWN || m.message == WM_RBUTTONDOWN ||
            m.message == WM_MBUTTONDOWN)
        {
            point = {GET_X_LPARAM(m.lParam), GET_Y_LPARAM(m.lParam)};
            ClientToScreen(m.hwnd, &point);
        }
        const bool press =
            m.message == WM_LBUTTONDOWN || m.message == WM_RBUTTONDOWN || m.message == WM_MBUTTONDOWN;
        if (press && !PtInRect(&p->panel_rect, point) && !PtInRect(&p->source_rect, point))
            p->close(AG_UI_DISMISS_OUTSIDE, false);
        else if (!GetCapture())
            p->pointer(point);
        if (p->open && m.message == WM_MOUSEMOVE && PtInRect(&p->panel_rect, point) && IsWindow(m.hwnd))
        {
            // Footer buttons/header/edit are part of the same leave boundary.
            // Track the actual descendant, including exits to another process.
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, m.hwnd, 0};
            TrackMouseEvent(&track);
        }
        if (m.message == WM_MOUSEWHEEL && p->open && PtInRect(&p->panel_rect, point))
        {
            POINT client = point;
            ScreenToClient(p->list->hwnd, &client);
            RECT r{};
            GetClientRect(p->list->hwnd, &r);
            if (PtInRect(&r, client))
                SendMessageW(p->list->hwnd, m.message, m.wParam, m.lParam);
            return true;
        }
    }
    if (!p->open)
        return false;
    if (m.message == WM_KEYDOWN && GetAncestor(GetFocus(), GA_ROOT) == p->hwnd)
    {
        if (m.wParam == VK_ESCAPE)
        {
            if (p->editing)
            {
                p->editing = false;
                p->emit(AG_UI_POPUP_EDIT_CANCEL);
                p->position();
                SetFocus(p->list->hwnd);
            }
            else
                p->close(AG_UI_DISMISS_ESCAPE, true);
            return true;
        }
        if ((m.wParam == VK_RETURN || m.wParam == VK_SPACE) && GetFocus() == p->list->hwnd)
        {
            if (!(m.lParam & (LPARAM(1) << 30)) && p->list->selected)
                p->emit(AG_UI_POPUP_CHOSEN, 0, p->list->selected);
            return true;
        }
        if (m.wParam == VK_RETURN && p->editing && GetFocus() == object(p->editor)->hwnd)
        {
            if (!(m.lParam & (LPARAM(1) << 30)))
                p->emit(AG_UI_POPUP_EDIT_ACCEPT);
            return true;
        }
        if (m.wParam == VK_TAB)
        {
            IsDialogMessageW(p->hwnd, &m);
            return true;
        }
        if (m.wParam == VK_RETURN)
        {
            wchar_t name[32]{};
            GetClassNameW(GetFocus(), name, 32);
            if (!_wcsicmp(name, L"Button"))
            {
                if (!(m.lParam & (LPARAM(1) << 30)))
                    SendMessageW(GetFocus(), BM_CLICK, 0, 0);
                return true;
            }
        }
    }
    // WM_CHAR after a consumed key must never insert a newline/space into list
    // navigation or leak a dialogue action to the owner.
    if (m.message == WM_CHAR && GetAncestor(GetFocus(), GA_ROOT) == p->hwnd &&
        (m.wParam == VK_ESCAPE || m.wParam == VK_RETURN || m.wParam == VK_TAB ||
         (m.wParam == VK_SPACE && GetFocus() == p->list->hwnd)))
        return true;
    return false;
}
static bool popup_clipboard(MSG &m, HWND target)
{
    for (auto p : popup_bindings)
    {
        if (p->anchor != target || !IsWindowEnabled(target) || !IsWindowVisible(target))
            continue;
        const auto flag = m.wParam == 'V' ? AG_UI_LIST_POINTER_PASTE : AG_UI_LIST_CLIPBOARD;
        if (!(p->flags & flag))
            return false;
        if (!(m.lParam & (LPARAM(1) << 30)))
            p->emit(m.wParam == 'V' ? AG_UI_POPUP_PASTE : AG_UI_POPUP_COPY, 0, p->list->current);
        return true;
    }
    return false;
}
} // namespace
bool ui_tooltips_suppressed(Object *source) noexcept
{
    return active_popup && active_popup->open && active_popup->context == source->context;
}
} // namespace ag
ag_result ag_ui_popup_create(ag_handle c, ag_handle anchor, uint64_t id, float width, float row,
                             uint32_t flags, ag_ui_popup_fn callback, void *user, ag_handle *out)
{
    return api(
        [&]
        {
            output(out);
            auto context = get<Context>(c, Kind::Context);
            context->ui();
            auto source = object(anchor);
            source->ui();
            require(IsWindow(source->hwnd) && source->thread == context->thread && finite(width) &&
                        width >= 80 && width <= 1600 && finite(row) && row >= 24 && row <= 256 &&
                        !(flags & ~31u),
                    L"Invalid popup options");
            auto p = std::make_unique<Popup>(context);
            p->id = id;
            p->callback = callback;
            p->user = user;
            p->create(source, width, row, flags);
            *out = p.release();
        });
}
ag_result ag_ui_popup_bind(ag_handle h, const ag_ui_list_row *rows, uint32_t count, uint64_t selected,
                           uint64_t generation, const wchar_t *header, const ag_ui_popup_action *actions,
                           uint32_t action_count)
{
    return api(
        [&]
        {
            auto p = get<Popup>(h, Kind::UiPopup);
            p->mutable_session();
            require(action_count <= 3 && (!action_count || actions), L"Invalid popup actions");
            std::array<std::wstring, 3> labels;
            std::array<uint64_t, 3> ids{};
            for (uint32_t i = 0; i < action_count; ++i)
            {
                require(actions[i].id && actions[i].label, L"Invalid popup action");
                for (uint32_t j = 0; j < i; ++j)
                    require(actions[i].id != ids[j], L"Duplicate action identity");
                labels[i] = actions[i].label;
                ids[i] = actions[i].id;
            }
            // Validate/copy rows before disturbing the active generation.
            check(ag_ui_list_bind(p->list.get(), rows, count, selected, generation),
                  L"Popup row binding failed");
            if (p->generation != generation)
                p->close(AG_UI_DISMISS_REBIND, false);
            p->generation = generation;
            p->list->current = selected;
            p->action_count = action_count;
            p->action_ids = ids;
            p->header_text = header ? header : L"";
            p->secondary_text.clear();
            p->destination_text.clear();
            SetWindowTextW(p->header, p->header_text.c_str());
            if (p->header_secondary)
                SetWindowTextW(p->header_secondary, L"");
            if (p->destination)
                SetWindowTextW(p->destination, L"");
            for (uint32_t i = 0; i < action_count; ++i)
            {
                if (!p->buttons[i])
                {
                    ag_control_desc d{};
                    d.kind = AG_BUTTON;
                    d.id = i;
                    d.text = L"";
                    d.bounds = {0, 0, 1, 1};
                    check(ag_control_create(p->context, p->hwnd, &d, Popup::button_event, p, &p->buttons[i]),
                          L"Popup action failed");
                    check(ag_control_style(p->buttons[i], AG_STYLE_FLAT), L"Popup action theme failed");
                }
                check(ag_control_text_set(p->buttons[i], labels[i].c_str()), L"Popup action label failed");
                check(ag_control_enabled(p->buttons[i], 1), L"Popup action enable failed");
                if (p->presentation)
                {
                    ag_ui_presentation style{};
                    check(ag_ui_presentation_defaults(AG_UI_AP_BUTTON, &style),
                          L"Popup action defaults failed");
                    style.surface = AG_UI_SURFACE_MENU_FOOTER;
                    style.insets = {6, 3, 6, 3};
                    check(ag_ui_presentation_set(p->buttons[i], &p->presentation->profile, &style),
                          L"Popup action appearance failed");
                    check(ag_ui_icon_set(p->buttons[i], nullptr, nullptr), L"Popup action icon reset failed");
                }
            }
            p->position();
        });
}
ag_result ag_ui_popup_bind_ex(ag_handle h, const ag_ui_popup_content *content)
{
    return api(
        [&]
        {
            auto p = get<Popup>(h, Kind::UiPopup);
            p->mutable_session();
            require(p->presentation && content && content->size == sizeof(*content) &&
                        content->version == 1 && content->action_count <= 3 &&
                        (!content->action_count || content->actions),
                    L"Invalid styled popup content");
            std::array<ag_ui_popup_action, 3> actions{};
            std::array<std::wstring, 3> names;
            std::array<ComPtr<ID2D1PathGeometry>, 3> icons;
            std::array<ag_ui_icon_layout, 3> layouts{};
            std::array<uint32_t, 3> roles{};
            std::array<bool, 3> enabled{};
            std::wstring header = content->header ? content->header : L"",
                         secondary = content->secondary ? content->secondary : L"",
                         destination = content->destination ? content->destination : L"";
            for (uint32_t i = 0; i < content->action_count; ++i)
            {
                const auto &a = content->actions[i];
                require(a.label && a.enabled <= 1 && a.role <= AG_UI_AP_DANGER,
                        L"Invalid popup action appearance");
                names[i] = a.label;
                actions[i] = {a.id, names[i].c_str()};
                roles[i] = a.role ? a.role : AG_UI_AP_BUTTON;
                enabled[i] = a.enabled != 0;
                if (a.icon_path)
                {
                    auto &v = a.icon;
                    require(v.size == sizeof(v) && v.version == 1 && v.placement >= 1 && v.placement <= 2 &&
                                v.view_box.right > v.view_box.left && v.view_box.bottom > v.view_box.top &&
                                v.width > 0 && v.height > 0 && v.stroke_width >= 0,
                            L"Invalid popup icon");
                    icons[i] = ui_path_geometry(a.icon_path, p->context);
                    layouts[i] = v;
                }
            }
            check(ag_ui_popup_bind(h, content->rows, content->row_count, content->selected,
                                   content->generation, header.c_str(), actions.data(),
                                   content->action_count),
                  L"Popup content binding failed");
            p->secondary_text = std::move(secondary);
            p->destination_text = std::move(destination);
            SetWindowTextW(p->header_secondary, p->secondary_text.c_str());
            SetWindowTextW(p->destination, p->destination_text.c_str());
            for (uint32_t i = 0; i < content->action_count; ++i)
            {
                ag_ui_presentation style{};
                check(ag_ui_presentation_defaults(roles[i], &style), L"Popup action defaults failed");
                style.surface = AG_UI_SURFACE_MENU_FOOTER;
                style.insets = {6, 3, 6, 3};
                check(ag_ui_presentation_set(p->buttons[i], &p->presentation->profile, &style),
                      L"Popup action appearance failed");
                auto o = object(p->buttons[i]);
                o->presentation->icon = icons[i];
                o->presentation->icon_layout = layouts[i];
                check(ag_control_enabled(p->buttons[i], enabled[i]), L"Popup action enable failed");
                ui_invalidate(o);
            }
            p->position();
        });
}
ag_result ag_ui_popup_show(ag_handle h, uint32_t keyboard)
{
    return api(
        [&]
        {
            auto p = get<Popup>(h, Kind::UiPopup);
            p->mutable_session();
            require(keyboard <= 2, L"Invalid popup activation");
            p->show(keyboard == 2 ? p->last_keyboard : keyboard != 0);
        });
}
ag_result ag_ui_popup_close(ag_handle h)
{
    return api(
        [&]
        {
            auto p = get<Popup>(h, Kind::UiPopup);
            p->mutable_session();
            p->close(AG_UI_DISMISS_CALLER, true);
        });
}
ag_result ag_ui_popup_edit(ag_handle h, const wchar_t *text, uint32_t visible, ag_handle *out)
{
    return api(
        [&]
        {
            require(out && text && visible <= 1, L"Invalid popup editor");
            *out = nullptr;
            auto p = get<Popup>(h, Kind::UiPopup);
            p->mutable_session();
            if (!p->editor)
            {
                ag_control_desc d{};
                d.kind = AG_EDIT;
                d.bounds = {0, 0, 1, 1};
                d.text = L"";
                if (p->presentation)
                {
                    ag_ui_presentation style{};
                    check(ag_ui_presentation_defaults(AG_UI_AP_FIELD, &style), L"Popup edit defaults failed");
                    check(ag_ui_control_create(p->context, p->hwnd, &d, &p->presentation->profile, &style,
                                               nullptr, nullptr, &p->editor),
                          L"Popup editor failed");
                }
                else
                    check(ag_control_create(p->context, p->hwnd, &d, nullptr, nullptr, &p->editor),
                          L"Popup editor failed");
            }
            check(ag_control_text_set(p->editor, text), L"Popup editor text failed");
            p->editing = visible != 0;
            p->keyboard = p->keyboard || p->editing;
            p->position();
            if (p->open && visible)
                SetFocus(object(p->editor)->hwnd);
            *out = p->editor;
        });
}
namespace ag
{
namespace
{
struct Swatch final : Object
{
    HWND parent{};
    std::unique_ptr<Popup> popup;
    uint64_t id{}, generation{};
    uint64_t settlement{};
    uint32_t srgb{};
    DisclosureMark disclosure_mark;
    int32_t selected{-1};
    bool disclosure{}, busy{}, silent{}, accepted{};
    ag_ui_control_fn callback{};
    void *user{};
    Swatch(Context *c) : Object(Kind::UiSwatch, c) {}
    ~Swatch()
    {
        callback = nullptr;
        popup.reset();
        if (IsWindow(parent))
            RemoveWindowSubclass(parent, parent_proc, reinterpret_cast<UINT_PTR>(this));
        if (IsWindow(hwnd))
            DestroyWindow(hwnd);
    }
    bool callback_active() const override
    {
        return busy;
    }
    void emit(uint32_t event_kind, int32_t index)
    {
        if (silent || !callback || busy)
            return;
        UiCallbackScope source(this);
        ag_ui_control_event e{sizeof(e), 1, event_kind, index, id, generation, 0};
        busy = true;
        struct Reset
        {
            bool &b;
            ~Reset()
            {
                b = false;
            }
        } reset{busy};
        callback(user, &e);
    }
    static void __cdecl palette_event(void *user, const ag_ui_popup_event *e)
    {
        auto p = static_cast<Swatch *>(user);
        if (e->generation != p->generation || p->silent)
            return;
        if (e->kind == AG_UI_POPUP_CHOSEN && e->row_id)
        {
            p->accepted = true;
            // Close after the popup callback returns; destruction/rebinding is
            // guarded during callback. A private posted settlement is generation-free
            // because no payload or caller pointer survives a native HWND retirement.
            p->emit(AG_UI_COMMIT, int32_t(e->row_id - 1));
            wincheck(PostMessageW(p->hwnd, WM_APP + 0x3b1, WPARAM(++p->settlement), 0),
                     L"Swatch settlement enqueue failed");
        }
        if (e->kind == AG_UI_POPUP_DISMISSED && !std::exchange(p->accepted, false))
            p->emit(AG_UI_CANCEL, p->selected);
    }
    static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) noexcept
    {
        auto p = reinterpret_cast<Swatch *>(data);
        if (p->presentation)
        {
            try
            {
                if (m == WM_ERASEBKGND)
                    return 1;
                if (m == WM_MOUSEMOVE && !p->presentation->hot)
                {
                    p->presentation->hot = true;
                    TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, h, 0};
                    TrackMouseEvent(&t);
                    ui_invalidate(p);
                }
                if (m == WM_MOUSELEAVE && p->presentation->hot)
                {
                    p->presentation->hot = false;
                    ui_invalidate(p);
                }
                if (m == WM_SETFOCUS || m == WM_KILLFOCUS || m == WM_ENABLE)
                    ui_invalidate(p);
                if (m == WM_PRINTCLIENT)
                {
                    DRAWITEMSTRUCT item{};
                    item.hwndItem = h;
                    item.hDC = reinterpret_cast<HDC>(w);
                    GetClientRect(h, &item.rcItem);
                    item.itemState =
                        (GetFocus() == h ? ODS_FOCUS : 0) | (!IsWindowEnabled(h) ? ODS_DISABLED : 0);
                    p->draw_appearance(item);
                    return 0;
                }
            }
            catch (...)
            {
                error = L"Swatch appearance failed";
            }
        }
        if (m == WM_APP + 0x3b1)
        {
            if (uint64_t(w) == p->settlement && p->popup && p->popup->open)
                p->popup->close(AG_UI_DISMISS_CALLER, true);
            return 0;
        }
        if (m == WM_NCDESTROY)
        {
            RemoveWindowSubclass(h, proc, reinterpret_cast<UINT_PTR>(p));
            p->hwnd = nullptr;
        }
        return DefSubclassProc(h, m, w, l);
    }
    void appearance_changed() override
    {
        auto &n = *presentation;
        n.owner = this;
        n.style.role = AG_UI_AP_SWATCH;
        n.caption.resize(size_t(GetWindowTextLengthW(hwnd)) + 1);
        n.caption.resize(GetWindowTextW(hwnd, n.caption.data(), int(n.caption.size())));
        SendMessageW(hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font(this, n.style.font_role).font), TRUE);
        auto style = n.style;
        style.role = AG_UI_AP_LIST;
        style.surface = AG_UI_SURFACE_WHITE;
        style.disclosure = AG_UI_DISCLOSURE_NONE;
        style.expanded = 0;
        style.segment = AG_UI_SEGMENT_NONE;
        style.flags = AG_UI_AP_ELLIPSIS;
        popup->presentation = ui_copy_presentation(&n.profile, &style);
        popup->appearance_changed();
        popup->row_height = 60;
        popup->list->row_height = 60;
        float column = 46;
        for (const auto &row : popup->list->rows)
            column =
                std::max(column, ui_text_width(popup->list.get(), row.primary, AG_UI_FONT_SECONDARY) + 16);
        popup->palette_column_width = column;
        popup->width = column * float(popup->list->rows.size()) + 8 + 2 * n.profile.border_width;
        popup->list->appearance_changed();
        Object::appearance_changed();
    }
    void appearance_metrics(const wchar_t *text, float width, ag_ui_metrics &m) override
    {
        ui_metrics_base(this, text, width, m);
        m.minimum.x = 36;
        m.minimum.y = std::max(36.f, m.minimum.y);
        if (!disclosure)
        {
            m.preferred.x -= m.disclosure_reserve;
            m.content.right += m.disclosure_reserve;
            m.disclosure_reserve = 0;
        }
        m.preferred.x += 26 + presentation->profile.icon_gap;
        m.preferred.y = std::max(36.f, m.preferred.y);
        m.icon_reserve = 26 + presentation->profile.icon_gap;
        m.content.left += m.icon_reserve;
    }
    void draw_appearance(const DRAWITEMSTRUCT &source)
    {
        UiPaintBuffer buffer(this, source.hDC, source.rcItem);
        auto item = source;
        item.hDC = buffer.dc();
        auto &n = *presentation;
        auto &a = n.profile;
        const float s = dpi(hwnd) / 96.f;
        const bool focus = (item.itemState & ODS_FOCUS) != 0;
        auto paint = ui_paint(this, false, n.hot || bool(SendMessageW(hwnd, BM_GETSTATE, 0, 0) & BST_PUSHED),
                              !IsWindowEnabled(hwnd));
        UiPaintSession draw(this, item.hDC, item.rcItem);
        draw.box(item.rcItem, paint, focus, false);
        const LONG width = item.rcItem.right - item.rcItem.left,
                   cy = (item.rcItem.top + item.rcItem.bottom) / 2, radius = LONG(std::lround(13 * s));
        const bool compact = width < LONG(64 * s);
        LONG cx = item.rcItem.left + LONG(std::lround(n.style.insets.left * s)) + radius;
        if (compact)
            cx = item.rcItem.left + radius + LONG(s);
        ag_color fill{float(srgb >> 16 & 255) / 255, float(srgb >> 8 & 255) / 255, float(srgb & 255) / 255,
                      1};
        const auto contrast =
            ((srgb >> 16 & 255) * 299 + (srgb >> 8 & 255) * 587 + (srgb & 255) * 114) > 128000
                ? ag_color{0, 0, 0, 1}
                : ag_color{1, 1, 1, 1};
        draw.circle({cx - radius, cy - radius, cx + radius, cy + radius}, fill, contrast, 1);
        RECT content{cx + radius + LONG(a.icon_gap * s), item.rcItem.top,
                     item.rcItem.right - LONG(n.style.insets.right * s), item.rcItem.bottom};
        if (disclosure)
        {
            const LONG arrow = compact ? LONG(6 * s) : LONG(a.disclosure_width * s);
            RECT r{compact ? item.rcItem.right - arrow - LONG(s) : content.right - arrow, content.top,
                   compact ? item.rcItem.right - LONG(s) : content.right, content.bottom};
            draw.mark(r, paint.text, false);
            content.right = r.left - LONG(a.icon_gap * s);
        }
        draw.finish();
        if (!compact)
            ui_text(this, item.hDC, content, n.caption, n.style.font_role, paint.text, AG_UI_ALIGN_LEFT,
                    false, true);
        buffer.finish();
    }
    void draw(const DRAWITEMSTRUCT &item)
    {
        if (presentation)
        {
            draw_appearance(item);
            return;
        }
        auto dc = item.hDC;
        const int saved = SaveDC(dc);
        auto bg = context->theme.background;
        SetDCBrushColor(dc, RGB(BYTE(bg.r * 255), BYTE(bg.g * 255), BYTE(bg.b * 255)));
        FillRect(dc, &item.rcItem, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        const auto color = RGB((srgb >> 16) & 255, (srgb >> 8) & 255, srgb & 255);
        SetDCBrushColor(dc, color);
        SetDCPenColor(dc, ((srgb >> 16 & 255) * 299 + (srgb >> 8 & 255) * 587 + (srgb & 255) * 114) > 128000
                              ? RGB(0, 0, 0)
                              : RGB(255, 255, 255));
        SelectObject(dc, GetStockObject(DC_BRUSH));
        SelectObject(dc, GetStockObject(DC_PEN));
        const UINT scale = dpi(hwnd);
        const int radius = MulDiv(13, scale, 96);
        const int width = item.rcItem.right - item.rcItem.left;
        const int cy = (item.rcItem.top + item.rcItem.bottom) / 2;
        const bool compact = width < MulDiv(40, scale, 96);
        int cx = (item.rcItem.left + item.rcItem.right) / 2;
        int arrow = item.rcItem.right - MulDiv(12, scale, 96);
        if (disclosure && width < MulDiv(64, scale, 96))
        {
            // Fit the 26-DIP disc and a separate mark within a 36-DIP target.
            const int dx = MulDiv(compact ? 3 : 5, scale, 96);
            const int gap = MulDiv(2, scale, 96);
            const int left = item.rcItem.left + (width - 2 * radius - gap - 2 * dx) / 2;
            cx = left + radius;
            arrow = left + 2 * radius + gap + dx;
        }
        Ellipse(dc, cx - radius, cy - radius, cx + radius, cy + radius);
        if (disclosure)
        {
            const auto fg = item.itemState & ODS_DISABLED ? context->theme.muted : context->theme.foreground;
            disclosure_mark.draw(dc, arrow, cy, scale,
                                 RGB(BYTE(fg.r * 255), BYTE(fg.g * 255), BYTE(fg.b * 255)), compact);
        }
        if (item.itemState & ODS_FOCUS)
            DrawFocusRect(dc, &item.rcItem);
        RestoreDC(dc, saved);
    }
    static LRESULT CALLBACK parent_proc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) noexcept
    {
        auto p = reinterpret_cast<Swatch *>(data);
        try
        {
            if (p->hwnd && m == WM_DRAWITEM && l &&
                reinterpret_cast<DRAWITEMSTRUCT *>(l)->hwndItem == p->hwnd)
            {
                p->draw(*reinterpret_cast<DRAWITEMSTRUCT *>(l));
                return TRUE;
            }
            if (p->hwnd && m == WM_COMMAND && reinterpret_cast<HWND>(l) == p->hwnd && HIWORD(w) == BN_CLICKED)
            {
                if (p->popup->open)
                    p->popup->close(AG_UI_DISMISS_CALLER, true);
                else
                {
                    p->accepted = false;
                    p->popup->show(true);
                }
                return 0;
            }
            if (m == WM_NCDESTROY)
            {
                RemoveWindowSubclass(h, parent_proc, reinterpret_cast<UINT_PTR>(p));
                p->parent = nullptr;
            }
        }
        catch (...)
        {
            error = L"Swatch event failed";
        }
        return DefSubclassProc(h, m, w, l);
    }
};
} // namespace
} // namespace ag
ag_result ag_ui_swatch_create(ag_handle c, void *parent, ag_rect bounds, uint64_t id,
                              ag_ui_control_fn callback, void *user, ag_handle *out)
{
    return api(
        [&]
        {
            output(out);
            auto context = get<Context>(c, Kind::Context);
            context->ui();
            auto owner = static_cast<HWND>(parent);
            require(IsWindow(owner) && GetWindowThreadProcessId(owner, nullptr) == GetCurrentThreadId(),
                    L"Invalid swatch parent");
            auto p = std::make_unique<Swatch>(context);
            p->parent = owner;
            p->id = id;
            p->callback = callback;
            p->user = user;
            p->layout_bounds = bounds;
            p->has_bounds = true;
            auto r = pixels(bounds, dpi(owner));
            p->hwnd = CreateWindowExW(0, L"BUTTON", L"Colour",
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, r.left, r.top,
                                      r.right - r.left, r.bottom - r.top, owner, nullptr, module(), nullptr);
            wincheck(p->hwnd != nullptr, L"Swatch button creation failed");
            wincheck(SetWindowSubclass(p->hwnd, Swatch::proc, reinterpret_cast<UINT_PTR>(p.get()),
                                       reinterpret_cast<DWORD_PTR>(p.get())),
                     L"Swatch input failed");
            wincheck(SetWindowSubclass(owner, Swatch::parent_proc, reinterpret_cast<UINT_PTR>(p.get()),
                                       reinterpret_cast<DWORD_PTR>(p.get())),
                     L"Swatch drawing failed");
            p->popup = std::make_unique<Popup>(context);
            p->popup->id = id;
            p->popup->callback = Swatch::palette_event;
            p->popup->user = p.get();
            p->popup->horizontal = true;
            p->popup->create(p.get(), 180, 36, AG_UI_POPUP_BELOW);
            *out = p.release();
        });
}
ag_result ag_ui_swatch_bind(ag_handle h, uint32_t srgb, const wchar_t *name, const ag_ui_swatch_item *items,
                            uint32_t count, int32_t selected, uint64_t generation, uint32_t disclosure)
{
    return api(
        [&]
        {
            auto p = get<Swatch>(h, Kind::UiSwatch);
            p->ui();
            require(!p->busy && !p->popup->busy, L"Defer swatch binding", HRESULT_FROM_WIN32(ERROR_BUSY));
            require(!(srgb & 0xff000000) && name && count && count <= 16 && items && selected >= -1 &&
                        selected < int32_t(count) && disclosure <= 1,
                    L"Invalid swatch binding");
            std::vector<ag_ui_list_row> rows;
            std::vector<uint32_t> colors;
            rows.reserve(count);
            colors.reserve(count);
            for (uint32_t i = 0; i < count; ++i)
            {
                require(items[i].name && !(items[i].srgb & 0xff000000) && !items[i].reserved,
                        L"Invalid swatch item");
                rows.push_back({i + 1, items[i].name, L"", 0, 0});
                colors.push_back(items[i].srgb);
            }
            p->silent = true;
            ++p->settlement;
            struct Reset
            {
                bool &b;
                ~Reset()
                {
                    b = false;
                }
            } reset{p->silent};
            p->popup->close(AG_UI_DISMISS_REBIND, false);
            p->popup->generation = generation;
            p->popup->list->palette = std::move(colors);
            check(ag_ui_list_bind(p->popup->list.get(), rows.data(), count, selected < 0 ? 0 : selected + 1,
                                  generation),
                  L"Swatch choices failed");
            p->popup->list->current = selected < 0 ? 0 : selected + 1;
            p->popup->width = float(count * 36 + 8);
            p->srgb = srgb;
            p->selected = selected;
            p->generation = generation;
            p->disclosure = disclosure != 0;
            p->accepted = false;
            SetWindowTextW(p->hwnd, name);
            if (p->presentation)
                p->appearance_changed();
            InvalidateRect(p->hwnd, nullptr, TRUE);
        });
}
