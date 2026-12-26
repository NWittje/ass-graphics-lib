#include "internal.hpp"
#include "ass_graphics/ui.h"
#include <windowsx.h>
#include <unordered_map>
#include <unordered_set>

namespace ag
{
namespace
{
constexpr UINT wake_message = WM_APP + 0x3b0;
constexpr wchar_t list_property[] = L"ASS.Graphics.List.1";
HWND owner_root(HWND child)
{
    auto root = GetAncestor(child, GA_ROOT);
    while (auto owner = GetWindow(root, GW_OWNER))
        root = GetAncestor(owner, GA_ROOT);
    return root;
}
struct Wake
{
    std::mutex mutex;
    HWND hwnd{};
    DWORD thread{};
    uint64_t id{};
    ag_ui_wake_fn callback{};
    void *user{};
    bool posted{}, dispatching{};
};
std::mutex wake_mutex;
std::unordered_map<uint64_t, std::shared_ptr<Wake>> wakes;
uint64_t next_wake{};
thread_local Object *dispatch_source{};
struct Dispatch
{
    Object *previous;
    explicit Dispatch(Object *source) : previous(dispatch_source)
    {
        dispatch_source = source;
    }
    ~Dispatch()
    {
        dispatch_source = previous;
    }
};
std::shared_ptr<Wake> find_wake(uint64_t token)
{
    std::lock_guard lock(wake_mutex);
    auto i = wakes.find(token);
    require(i != wakes.end(), L"Wake binding retired", HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE));
    return i->second;
}
struct Row
{
    uint64_t id;
    std::wstring primary, secondary, accessible;
    uint32_t state;
};
struct Popup;
static constexpr wchar_t popup_property[] = L"ASS.Graphics.Popup.1";
static thread_local Popup *active_popup{};
static bool popup_route(MSG &);
static bool popup_clipboard(MSG &, HWND);
struct List final : Object
{
    uint64_t id{}, generation{}, hover{}, selected{}, press{}, press_generation{}, pending_cancel{};
    ag_ui_list_fn callback{};
    void *user{};
    std::vector<Row> rows;
    Popup *popup{};
    std::vector<uint32_t> palette;
    uint64_t current{};
    float row_height{};
    uint32_t flags{};
    HWND parent{};
    std::vector<HWND> ancestors;
    bool busy{}, binding{}, dragging{}, ending{}, double_click{};
    POINT down{};
    DWORD down_time{};
    uint64_t last_down{}, last_generation{};
    POINT last_point{};
    DWORD last_time{};
    List(Context *c) : Object(Kind::UiList, c) {}
    ~List()
    {
        callback = nullptr;
        cancel();
        if (IsWindow(hwnd))
            DestroyWindow(hwnd);
        for (auto h : ancestors)
            if (IsWindow(h))
                RemoveWindowSubclass(h, parent_proc, reinterpret_cast<UINT_PTR>(this));
    }
    bool callback_active() const override
    {
        return busy || ending;
    }
    uint64_t at(int index) const
    {
        return index >= 0 && size_t(index) < rows.size() ? rows[index].id : 0;
    }
    int index(uint64_t value) const
    {
        auto i = std::find_if(rows.begin(), rows.end(), [&](const Row &r) { return r.id == value; });
        return i == rows.end() ? -1 : int(i - rows.begin());
    }
    void sync_selection()
    {
        const auto value = at(int(SendMessageW(hwnd, LB_GETCURSEL, 0, 0)));
        if (value != selected)
        {
            selected = value;
            emit(AG_UI_LIST_SELECTED, value);
        }
    }
    void emit(uint32_t event_kind, uint64_t row = 0, uint64_t before = 0)
    {
        if (!callback || busy || binding)
            return;
        ag_ui_list_event e{sizeof(e), 1, event_kind, 0, id, generation, row, before};
        Dispatch scope(this);
        busy = true;
        try
        {
            callback(user, &e);
        }
        catch (...)
        {
            busy = false;
            throw;
        }
        busy = false;
        if (pending_cancel)
        {
            const auto cancelled = std::exchange(pending_cancel, 0);
            emit(AG_UI_LIST_DRAG_CANCELLED, cancelled);
        }
    }
    uint64_t hit(POINT p) const
    {
        RECT r{};
        GetClientRect(hwnd, &r);
        if (!PtInRect(&r, p))
            return 0;
        const auto result = SendMessageW(hwnd, LB_ITEMFROMPOINT, 0, MAKELPARAM(p.x, p.y));
        if (HIWORD(result))
            return 0;
        const auto item = LOWORD(result);
        RECT item_rect{};
        if (SendMessageW(hwnd, LB_GETITEMRECT, item, reinterpret_cast<LPARAM>(&item_rect)) == LB_ERR ||
            !PtInRect(&item_rect, p))
            return 0;
        return at(item);
    }
    void hover_point(POINT p)
    {
        const auto value = hit(p);
        if (value != hover)
        {
            hover = value;
            emit(AG_UI_LIST_HOVER, value);
        }
    }
    void hover_current()
    {
        POINT p{};
        GetCursorPos(&p);
        if (WindowFromPoint(p) != hwnd)
        {
            if (hover)
            {
                hover = 0;
                emit(AG_UI_LIST_HOVER);
            }
            return;
        }
        ScreenToClient(hwnd, &p);
        hover_point(p);
    }
    void cancel()
    {
        if (ending)
            return;
        const auto old = press;
        const bool notify = dragging;
        if (old || notify)
            last_down = 0;
        press = 0;
        dragging = false;
        ending = true;
        if (GetCapture() == hwnd)
            ReleaseCapture();
        if (notify)
        {
            if (busy)
                pending_cancel = old;
            else
                emit(AG_UI_LIST_DRAG_CANCELLED, old);
        }
        ending = false;
    }
    void create(HWND owner, ag_rect bounds, bool horizontal = false)
    {
        parent = owner;
        layout_bounds = bounds;
        has_bounds = true;
        auto r = pixels(bounds, dpi(owner));
        hwnd = CreateWindowExW(
            0, L"LISTBOX", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | LBS_NOTIFY | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS |
                LBS_NOINTEGRALHEIGHT | (horizontal ? LBS_MULTICOLUMN : WS_VSCROLL),
            r.left, r.top, r.right - r.left, r.bottom - r.top, owner, nullptr, module(), nullptr);
        wincheck(hwnd != nullptr, L"List creation failed");
        SendMessageW(hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(context->font(0, false, dpi(owner))), TRUE);
        SendMessageW(hwnd, LB_SETITEMHEIGHT, 0, std::lround(row_height * dpi(owner) / 96.f));
        wincheck(SetPropW(hwnd, list_property, this), L"List property failed");
        wincheck(SetWindowSubclass(hwnd, proc, reinterpret_cast<UINT_PTR>(this),
                                   reinterpret_cast<DWORD_PTR>(this)),
                 L"List input registration failed");
        for (auto ancestor = owner; ancestor; ancestor = GetParent(ancestor))
        {
            ancestors.push_back(ancestor);
            wincheck(SetWindowSubclass(ancestor, parent_proc, reinterpret_cast<UINT_PTR>(this),
                                       reinterpret_cast<DWORD_PTR>(this)),
                     L"List ancestor registration failed");
        }
    }
    void appearance_changed() override
    {
        auto &n = *presentation;
        n.owner = this;
        auto ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~LONG_PTR(WS_EX_CLIENTEDGE));
        SetWindowLongPtrW(hwnd, GWL_STYLE, GetWindowLongPtrW(hwnd, GWL_STYLE) & ~LONG_PTR(WS_BORDER));
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        SendMessageW(hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font(this, n.style.font_role).font), TRUE);
        SendMessageW(hwnd, LB_SETITEMHEIGHT, 0, std::lround(row_height * dpi(hwnd) / 96.f));
        Object::appearance_changed();
    }
    int appearance_frame() const
    {
        return presentation && !popup
                   ? std::max(0, int(std::lround(presentation->profile.border_width * dpi(hwnd) / 96.f)))
                   : 0;
    }
    void paint_frame(HDC dc)
    {
        const int frame = appearance_frame();
        if (!frame)
            return;
        RECT window{};
        GetWindowRect(hwnd, &window);
        RECT r{0, 0, window.right - window.left, window.bottom - window.top};
        auto saved = SaveDC(dc);
        ExcludeClipRect(dc, frame, frame, r.right - frame, r.bottom - frame);
        auto color =
            IsWindowEnabled(hwnd) ? presentation->profile.border : presentation->profile.disabled_border;
        SetDCBrushColor(dc, RGB(BYTE(color.r * 255), BYTE(color.g * 255), BYTE(color.b * 255)));
        FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        RestoreDC(dc, saved);
    }
    void appearance_metrics(const wchar_t *text, float width, ag_ui_metrics &m) override
    {
        ui_metrics_base(this, text, width, m);
        float full{};
        for (const auto &row : rows)
            full = std::max(full,
                            std::max(ui_text_width(this, row.primary, presentation->style.font_role),
                                     ui_text_width(this, row.primary, presentation->style.font_role, true)) +
                                ui_text_width(this, row.secondary, AG_UI_FONT_SECONDARY));
        m.preferred = {full + 2 * presentation->profile.row_padding + presentation->profile.disclosure_width +
                           presentation->profile.icon_gap + m.scrollbar,
                       row_height * float(rows.size())};
        m.minimum = {2 * presentation->profile.row_padding + 2 * m.font.size + m.scrollbar, row_height};
        m.baseline = (row_height - m.font.line_height) / 2 + m.font.ascent;
    }
    void draw_appearance(const DRAWITEMSTRUCT &source)
    {
        UiPaintBuffer buffer(this, source.hDC, source.rcItem);
        auto d = source;
        d.hDC = buffer.dc();
        auto &n = *presentation;
        auto &a = n.profile;
        const auto &row = rows[d.itemID];
        const bool marked = popup ? current == row.id : selected == row.id;
        const bool hot = hover == row.id;
        auto paint = ui_paint(this, marked, hot, !IsWindowEnabled(hwnd));
        if (!marked && hot)
            paint.background = a.hover;
        const bool hatch = row.state == 1 && (n.style.flags & AG_UI_AP_HATCH_MUTED);
        if (!marked && row.state == 1)
        {
            paint.text = a.secondary;
            if (hatch)
                paint.background = a.inactive;
        }
        else if (!marked && row.state == 2)
            paint.text = context->theme.warning;
        else if (!marked && row.state == 3)
            paint.text = context->theme.error;
        const float s = dpi(hwnd) / 96.f;
        UiPaintSession draw(this, d.hDC, d.rcItem);
        draw.fill(d.rcItem, paint.background);
        if (hatch)
        {
            const LONG step = std::max(1L, LONG(std::lround(a.hatch_spacing * s))),
                       height = d.rcItem.bottom - d.rcItem.top;
            for (LONG x = d.rcItem.left - height; x < d.rcItem.right; x += step)
                draw.line({x, d.rcItem.bottom}, {x + height, d.rcItem.top},
                          marked ? a.selected_hatch : a.inactive_hatch, 1);
        }
        if (marked)
        {
            RECT stripe = d.rcItem;
            stripe.right = stripe.left + LONG(std::lround(a.row_stripe * s));
            draw.fill(stripe, a.stripe);
        }
        if (!palette.empty() && d.itemID < palette.size())
        {
            auto value = palette[d.itemID];
            ag_color fill{float(value >> 16 & 255) / 255, float(value >> 8 & 255) / 255,
                          float(value & 255) / 255, 1};
            const auto contrast =
                ((value >> 16 & 255) * 299 + (value >> 8 & 255) * 587 + (value & 255) * 114) > 128000
                    ? ag_color{0, 0, 0, 1}
                    : ag_color{1, 1, 1, 1};
            const LONG radius = LONG(std::lround(13 * s)), cx = (d.rcItem.left + d.rcItem.right) / 2,
                       cy = d.rcItem.top + LONG(std::lround(19 * s));
            draw.circle({cx - radius, cy - radius, cx + radius, cy + radius}, fill, contrast, 1);
            if (marked)
            {
                const LONG extra = LONG(std::lround(3 * s));
                const LONG outer = radius + extra; // Ring outline, disc repainted inside.
                draw.circle({cx - outer, cy - outer, cx + outer, cy + outer}, paint.background, a.accent,
                            1.5f);
                draw.circle({cx - radius, cy - radius, cx + radius, cy + radius}, fill, contrast, 1);
            }
            draw.finish();
            RECT label{d.rcItem.left + 2, cy + radius + LONG(3 * s), d.rcItem.right - 2, d.rcItem.bottom - 2};
            ui_text(this, d.hDC, label, row.primary, AG_UI_FONT_SECONDARY, paint.text, AG_UI_ALIGN_CENTER,
                    marked, true);
            buffer.finish();
            return;
        }
        RECT content = d.rcItem;
        content.left += LONG(std::lround(a.row_padding * s));
        content.right -= LONG(std::lround(a.row_padding * s));
        RECT mark = content;
        mark.left = mark.right - LONG(std::lround(a.disclosure_width * s));
        if (marked)
            draw.mark(mark, a.stripe, true);
        content.right -= LONG(std::lround((a.disclosure_width + a.icon_gap) * s));
        if (a.row_rule > 0)
            draw.line({d.rcItem.left, d.rcItem.bottom - 1}, {d.rcItem.right, d.rcItem.bottom - 1}, a.rule,
                      a.row_rule);
        if (d.itemState & ODS_FOCUS)
        {
            RECT focus = d.rcItem;
            InflateRect(&focus, -LONG(2 * s), -LONG(2 * s));
            auto outline = paint;
            outline.border =
                a.focus; // Transparent centre is already filled; draw only a narrow focus rectangle.
            draw.line({focus.left, focus.top}, {focus.right, focus.top}, a.focus, 1);
            draw.line({focus.left, focus.bottom}, {focus.right, focus.bottom}, a.focus, 1);
            draw.line({focus.left, focus.top}, {focus.left, focus.bottom}, a.focus, 1);
            draw.line({focus.right, focus.top}, {focus.right, focus.bottom}, a.focus, 1);
        }
        draw.finish();
        const auto &main = ui_font(this, n.style.font_role, marked).metrics;
        const auto &secondary = ui_font(this, AG_UI_FONT_SECONDARY).metrics;
        const LONG baseline =
            d.rcItem.top +
            LONG(std::lround(((d.rcItem.bottom - d.rcItem.top) / s - main.line_height) / 2 * s +
                             main.ascent * s));
        RECT first = content;
        first.top = baseline - LONG(std::lround(main.ascent * s));
        first.bottom = first.top + LONG(std::lround(main.line_height * s));
        if (!row.secondary.empty())
        {
            const LONG trailing =
                std::min(LONG(std::ceil(ui_text_width(this, row.secondary, AG_UI_FONT_SECONDARY) * s)),
                         LONG((content.right - content.left) * .42f));
            RECT owner = content;
            owner.left = owner.right - trailing;
            owner.top = baseline - LONG(std::lround(secondary.ascent * s));
            owner.bottom = owner.top + LONG(std::lround(secondary.line_height * s));
            first.right = owner.left - LONG(9 * s);
            ui_text(this, d.hDC, owner, row.secondary, AG_UI_FONT_SECONDARY,
                    marked ? a.selected_secondary : a.secondary, AG_UI_ALIGN_RIGHT, false, true);
        }
        ui_text(this, d.hDC, first, row.primary, n.style.font_role, paint.text, AG_UI_ALIGN_LEFT, marked,
                true);
        buffer.finish();
    }
    void draw(const DRAWITEMSTRUCT &d)
    {
        if (d.itemID >= rows.size())
            return;
        if (presentation)
        {
            draw_appearance(d);
            return;
        }
        const auto &r = rows[d.itemID];
        const auto &t = context->theme;
        const bool chosen = (d.itemState & ODS_SELECTED) != 0;
        auto bg = t.background;
        if (chosen)
            bg = {(bg.r * 3 + t.accent.r) / 4, (bg.g * 3 + t.accent.g) / 4, (bg.b * 3 + t.accent.b) / 4, 1};
        const auto fg = chosen         ? t.foreground
                        : r.state == 1 ? t.muted
                        : r.state == 2 ? t.warning
                        : r.state == 3 ? t.error
                                       : t.foreground;
        auto rgb = [](ag_color c) { return RGB(BYTE(c.r * 255), BYTE(c.g * 255), BYTE(c.b * 255)); };
        SetDCBrushColor(d.hDC, rgb(bg));
        FillRect(d.hDC, &d.rcItem, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        if (!palette.empty() && d.itemID < palette.size())
        {
            const auto v = palette[d.itemID];
            const auto fill = RGB((v >> 16) & 255, (v >> 8) & 255, v & 255);
            const int saved = SaveDC(d.hDC), cx = (d.rcItem.left + d.rcItem.right) / 2,
                      cy = (d.rcItem.top + d.rcItem.bottom) / 2;
            const int radius = MulDiv(13, dpi(hwnd), 96);
            SetDCBrushColor(d.hDC, fill);
            SetDCPenColor(d.hDC, ((v >> 16 & 255) * 299 + (v >> 8 & 255) * 587 + (v & 255) * 114) > 128000
                                     ? RGB(0, 0, 0)
                                     : RGB(255, 255, 255));
            SelectObject(d.hDC, GetStockObject(DC_PEN));
            SelectObject(d.hDC, GetStockObject(DC_BRUSH));
            Ellipse(d.hDC, cx - radius, cy - radius, cx + radius, cy + radius);
            if (current == r.id)
            {
                SelectObject(d.hDC, GetStockObject(NULL_BRUSH));
                SetDCPenColor(d.hDC, rgb(t.accent));
                const int gap = MulDiv(3, dpi(hwnd), 96);
                Ellipse(d.hDC, cx - radius - gap, cy - radius - gap, cx + radius + gap, cy + radius + gap);
            }
            if (d.itemState & ODS_FOCUS)
                DrawFocusRect(d.hDC, &d.rcItem);
            RestoreDC(d.hDC, saved);
            return;
        }
        const int saved = SaveDC(d.hDC);
        SetBkMode(d.hDC, TRANSPARENT);
        SetTextColor(d.hDC, rgb(fg));
        SelectObject(d.hDC, context->font(0, false, dpi(hwnd)));
        RECT area = d.rcItem;
        area.left += MulDiv(7, dpi(hwnd), 96);
        if (popup)
        {
            if (current == r.id)
            {
                const auto pen = SelectObject(d.hDC, GetStockObject(DC_PEN));
                SetDCPenColor(d.hDC, rgb(fg));
                const int x = area.left, y = (area.top + area.bottom) / 2;
                MoveToEx(d.hDC, x, y, nullptr);
                LineTo(d.hDC, x + MulDiv(3, dpi(hwnd), 96), y + MulDiv(3, dpi(hwnd), 96));
                LineTo(d.hDC, x + MulDiv(10, dpi(hwnd), 96), y - MulDiv(4, dpi(hwnd), 96));
                SelectObject(d.hDC, pen);
            }
            area.left += MulDiv(16, dpi(hwnd), 96);
        }
        area.right -= MulDiv(7, dpi(hwnd), 96);
        if (r.secondary.empty())
            DrawTextW(d.hDC, r.primary.c_str(), -1, &area,
                      DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        else
        {
            RECT first = area;
            first.bottom = (area.top + area.bottom) / 2;
            DrawTextW(d.hDC, r.primary.c_str(), -1, &first,
                      DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
            area.top = first.bottom;
            DrawTextW(d.hDC, r.secondary.c_str(), -1, &area,
                      DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        }
        if (d.itemState & ODS_FOCUS)
            DrawFocusRect(d.hDC, &d.rcItem);
        RestoreDC(d.hDC, saved);
    }
    static LRESULT CALLBACK parent_proc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data)
    {
        auto p = reinterpret_cast<List *>(data);
        try
        {
            if (p->hwnd && m == WM_CTLCOLORLISTBOX && reinterpret_cast<HWND>(l) == p->hwnd)
            {
                const auto c = p->presentation ? ui_paint(p).background : p->context->theme.background;
                const auto dc = reinterpret_cast<HDC>(w);
                const auto rgb = RGB(BYTE(c.r * 255), BYTE(c.g * 255), BYTE(c.b * 255));
                SetBkColor(dc, rgb);
                SetDCBrushColor(dc, rgb);
                return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
            }
            if (p->hwnd && m == WM_DRAWITEM && l &&
                reinterpret_cast<DRAWITEMSTRUCT *>(l)->CtlType == ODT_LISTBOX &&
                reinterpret_cast<DRAWITEMSTRUCT *>(l)->hwndItem == p->hwnd)
            {
                p->draw(*reinterpret_cast<DRAWITEMSTRUCT *>(l));
                return TRUE;
            }
            if (p->hwnd && m == WM_COMMAND && reinterpret_cast<HWND>(l) == p->hwnd &&
                HIWORD(w) == LBN_SELCHANGE && !p->binding)
            {
                p->sync_selection();
            }
            if ((m == WM_SHOWWINDOW && !w) || (m == WM_ENABLE && !w) || m == WM_SIZE || m == WM_CANCELMODE)
            {
                p->last_down = 0;
                p->cancel();
                if (((m == WM_SHOWWINDOW && !w) || (m == WM_ENABLE && !w)) && p->hover)
                {
                    p->hover = 0;
                    p->emit(AG_UI_LIST_HOVER);
                }
            }
            if (m == WM_NCDESTROY)
            {
                RemoveWindowSubclass(h, parent_proc, reinterpret_cast<UINT_PTR>(p));
                if (p->parent == h)
                    p->parent = nullptr;
            }
            // Geometry already reflects this notification. Observe before
            // forwarding: an application's resize callback may destroy the list.
            if (p->hwnd && (m == WM_MOVE || m == WM_SIZE || m == WM_WINDOWPOSCHANGED))
                p->hover_current();
        }
        catch (...)
        {
            error = L"List callback failed";
        }
        return DefSubclassProc(h, m, w, l);
    }
    static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data)
    {
        auto p = reinterpret_cast<List *>(data);
        Dispatch input(p);
        try
        {
            if (p->presentation && m == WM_ERASEBKGND)
            {
                RECT empty{};
                GetClientRect(h, &empty);
                if (!p->rows.empty())
                {
                    RECT last{};
                    if (SendMessageW(h, LB_GETITEMRECT, p->rows.size() - 1,
                                     reinterpret_cast<LPARAM>(&last)) != LB_ERR)
                        empty.top = std::clamp(last.bottom, 0L, empty.bottom);
                }
                // Owner-drawn rows replace their whole background with their
                // text. Erase only the unused tail, not the existing row ink.
                if (empty.top < empty.bottom)
                    ui_fill(p, reinterpret_cast<HDC>(w), empty, ui_paint(p).background);
                return 1;
            }
            if (p->presentation && !p->popup)
            {
                if (m == WM_NCCALCSIZE)
                {
                    auto result = DefSubclassProc(h, m, w, l);
                    auto r =
                        w ? &reinterpret_cast<NCCALCSIZE_PARAMS *>(l)->rgrc[0] : reinterpret_cast<RECT *>(l);
                    const int frame = p->appearance_frame();
                    InflateRect(r, -frame, -frame);
                    return result;
                }
                if (m == WM_NCPAINT)
                {
                    auto result = DefSubclassProc(h, m, w, l);
                    auto dc = GetWindowDC(h);
                    p->paint_frame(dc);
                    ReleaseDC(h, dc);
                    return result;
                }
                if (m == WM_PRINT)
                {
                    auto result = DefSubclassProc(h, m, w, l);
                    if (l & PRF_NONCLIENT)
                        p->paint_frame(reinterpret_cast<HDC>(w));
                    return result;
                }
            }
            if (m == WM_LBUTTONDOWN || (p->popup && m == WM_LBUTTONDBLCLK))
            {
                POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                auto row = p->hit(point);
                const auto generation = p->generation;
                const auto time = DWORD(GetMessageTime());
                // Native list activation cancels its previous capture first.
                // Retain the new press only after that native transition settles.
                const auto result = DefSubclassProc(h, m, w, l);
                if (IsWindow(h) && p->generation == generation)
                {
                    if (row && (p->flags & AG_UI_LIST_REORDER) && GetCapture() != h)
                        SetCapture(h);
                    p->press = GetCapture() == h ? row : 0;
                    p->press_generation = generation;
                    p->down = point;
                    p->down_time = time;
                    p->last_down = row;
                    p->last_generation = generation;
                    p->last_point = point;
                    p->last_time = time;
                    p->sync_selection();
                }
                return result;
            }
            if (m == WM_LBUTTONDBLCLK)
            {
                POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                auto row = p->hit(point);
                const bool valid =
                    row && row == p->last_down && p->generation == p->last_generation &&
                    DWORD(DWORD(GetMessageTime()) - p->last_time) <= GetDoubleClickTime() &&
                    std::abs(point.x - p->last_point.x) <=
                        GetSystemMetricsForDpi(SM_CXDOUBLECLK, dpi(h)) / 2 &&
                    std::abs(point.y - p->last_point.y) <= GetSystemMetricsForDpi(SM_CYDOUBLECLK, dpi(h)) / 2;
                p->last_down = 0;
                p->cancel();
                auto result = DefSubclassProc(h, m, w, l);
                p->sync_selection();
                if (valid)
                    p->emit(AG_UI_LIST_ACTIVATED, row);
                return result;
            }
            if (m == WM_MOUSEMOVE)
            {
                POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                p->hover_point(point);
                TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, h, 0};
                TrackMouseEvent(&track);
                if ((p->flags & AG_UI_LIST_REORDER) && p->press && p->press_generation == p->generation &&
                    (w & MK_LBUTTON))
                {
                    if (!p->dragging && (std::abs(point.x - p->down.x) >= GetSystemMetrics(SM_CXDRAG) ||
                                         std::abs(point.y - p->down.y) >= GetSystemMetrics(SM_CYDRAG)))
                    {
                        if (GetCapture() != h)
                            SetCapture(h);
                        p->dragging = GetCapture() == h;
                        if (p->dragging)
                            p->last_down = 0;
                    }
                    if (p->dragging)
                        return 0;
                }
            }
            if (m == WM_MOUSELEAVE)
            {
                if (p->hover)
                {
                    p->hover = 0;
                    p->emit(AG_UI_LIST_HOVER);
                }
                return 0;
            }
            if (m == WM_LBUTTONUP && p->dragging)
            {
                POINT point{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                RECT client{};
                GetClientRect(h, &client);
                auto row = p->press;
                auto before = p->hit(point);
                bool valid = PtInRect(&client, point) && p->generation == p->press_generation;
                p->press = 0;
                p->dragging = false;
                p->ending = true;
                if (GetCapture() == h)
                    ReleaseCapture();
                p->ending = false;
                p->emit(valid ? AG_UI_LIST_DROP : AG_UI_LIST_DRAG_CANCELLED, row, before);
                return 0;
            }
            if (m == WM_LBUTTONUP)
            {
                const auto row = p->hit({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
                const bool choose =
                    p->popup && row && row == p->last_down && p->generation == p->last_generation;
                p->press = 0;
                const auto result = DefSubclassProc(h, m, w, l);
                p->sync_selection();
                if (choose)
                    p->emit(8, row);
                return result;
            }
            if (m == WM_KEYDOWN && w == VK_ESCAPE && p->press)
            {
                p->cancel();
                return 0;
            }
            if ((m == WM_CAPTURECHANGED && reinterpret_cast<HWND>(l) != h) || m == WM_CANCELMODE ||
                m == WM_KILLFOCUS || m == WM_SIZE || m == WM_WINDOWPOSCHANGING ||
                (m == WM_SHOWWINDOW && !w) || (m == WM_ENABLE && !w))
                p->cancel();
            if (m == WM_NCDESTROY)
            {
                p->callback = nullptr;
                p->cancel();
                RemovePropW(h, list_property);
                RemoveWindowSubclass(h, proc, reinterpret_cast<UINT_PTR>(p));
                p->hwnd = nullptr;
            }
            const auto result = DefSubclassProc(h, m, w, l);
            if (m == WM_LBUTTONUP || m == WM_KEYDOWN)
                p->sync_selection();
            if (m == WM_SETFONT)
            {
                if (p->presentation)
                    w = reinterpret_cast<WPARAM>(ui_font(p, p->presentation->style.font_role).font);
                SendMessageW(h, LB_SETITEMHEIGHT, 0, std::lround(p->row_height * dpi(h) / 96.f));
            }
            if (m == WM_VSCROLL || m == WM_MOUSEWHEEL || m == WM_KEYDOWN || m == WM_SIZE ||
                m == WM_WINDOWPOSCHANGED)
                p->hover_current();
            return result;
        }
        catch (...)
        {
            error = L"List input failed";
            return 0;
        }
    }
};
} // namespace
UiCallbackScope::UiCallbackScope(Object *source) noexcept : previous(dispatch_source)
{
    dispatch_source = source;
}
UiCallbackScope::~UiCallbackScope()
{
    dispatch_source = previous;
}
bool ui_blocks_destroy(Object *p)
{
    const auto blocks = [p](Object *source)
    {
        return source && (p == source || p == source->context ||
                          (p->hwnd && source->hwnd &&
                           (p->hwnd == GetAncestor(source->hwnd, GA_ROOT) ||
                            p->hwnd == owner_root(source->hwnd) || IsChild(p->hwnd, source->hwnd))));
    };
    if (blocks(dispatch_source))
        return true;
    if (auto context = bounds_batch_context())
        for (const auto &placement : context->bounds_placements)
            if (blocks(placement.object))
                return true;
    return false;
}
void ui_window_retire(HWND hwnd)
{
    std::lock_guard catalog(wake_mutex);
    for (auto i = wakes.begin(); i != wakes.end();)
    {
        auto state = i->second;
        std::lock_guard lock(state->mutex);
        if (state->hwnd == hwnd)
        {
            state->hwnd = nullptr;
            i = wakes.erase(i);
        }
        else
            ++i;
    }
}
bool ui_window_message(Object *source, UINT m, WPARAM token)
{
    if (m != wake_message)
        return false;
    std::shared_ptr<Wake> state;
    {
        std::lock_guard lock(wake_mutex);
        auto i = wakes.find(uint64_t(token));
        if (i == wakes.end())
            return true;
        state = i->second;
    }
    ag_ui_wake_fn callback{};
    void *user{};
    uint64_t id{};
    {
        std::lock_guard lock(state->mutex);
        if (state->hwnd != source->hwnd)
            return true;
        state->posted = false;
        state->dispatching = true;
        callback = state->callback;
        user = state->user;
        id = state->id;
    }
    Dispatch scope(source);
    try
    {
        callback(user, id);
    }
    catch (...)
    {
        std::lock_guard lock(state->mutex);
        state->dispatching = false;
        throw;
    }
    {
        std::lock_guard lock(state->mutex);
        state->dispatching = false;
    }
    return true;
}
bool ui_route_at(MSG &message, POINT screen_position)
{
    if (message.message != WM_KEYDOWN || !(GetKeyState(VK_CONTROL) & 0x8000) ||
        (GetKeyState(VK_SHIFT) & 0x8000) || (GetKeyState(VK_MENU) & 0x8000) ||
        (message.wParam != 'C' && message.wParam != 'V'))
        return false;
    auto focus = GetFocus();
    wchar_t cls[64]{};
    GetClassNameW(focus, cls, 64);
    if (wcsstr(cls, L"EDIT") || wcsstr(cls, L"Edit"))
        return false;
    if (GetCapture())
        return false;
    GUITHREADINFO info{sizeof(info)};
    GetGUIThreadInfo(GetCurrentThreadId(), &info);
    if (info.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE))
        return false;
    HWND target = focus;
    if (message.wParam == 'V')
    {
        target = nullptr;
        // Unlike WindowFromPoint, include STATIC/disabled top-level overlays.
        // Inspect z-order only for an explicit object-paste keystroke.
        for (auto top = GetTopWindow(nullptr); top; top = GetWindow(top, GW_HWNDNEXT))
        {
            RECT area{};
            if (!IsWindowVisible(top) || !GetWindowRect(top, &area) || !PtInRect(&area, screen_position))
                continue;
            auto region = CreateRectRgn(0, 0, 0, 0);
            const auto kind = GetWindowRgn(top, region);
            const bool inside = kind == ERROR || PtInRegion(region, screen_position.x - area.left,
                                                            screen_position.y - area.top);
            DeleteObject(region);
            if (inside)
            {
                target = top;
                break;
            }
        }
        // WindowFromPoint can skip STATIC/disabled children. They are still an
        // overlay for object paste; resolve visible children without skipping them.
        HWND child = target ? GetAncestor(target, GA_ROOT) : nullptr;
        while (child)
        {
            POINT local = screen_position;
            ScreenToClient(child, &local);
            auto next = ChildWindowFromPointEx(child, local, CWP_SKIPINVISIBLE);
            if (!next || next == child)
                break;
            child = next;
        }
        if (child)
            target = child;
    }
    if (!target || GetWindowThreadProcessId(target, nullptr) != GetCurrentThreadId() ||
        owner_root(target) != owner_root(focus) || !IsWindowEnabled(owner_root(focus)))
        return false;
    auto list = static_cast<List *>(GetPropW(target, list_property));
    if (!IsWindowVisible(target))
        return false;
    for (HWND h = target; h; h = GetParent(h))
        if (!IsWindowEnabled(h))
            return false;
    if (!list)
        return popup_clipboard(message, target);
    const auto flag = message.wParam == 'V' ? AG_UI_LIST_POINTER_PASTE : AG_UI_LIST_CLIPBOARD;
    if (!(list->flags & flag))
        return false;
    if (message.wParam == 'V')
    {
        POINT point = screen_position;
        ScreenToClient(target, &point);
        RECT area{};
        GetClientRect(target, &area);
        if (!PtInRect(&area, point))
            return false;
    }
    if (!(message.lParam & (LPARAM(1) << 30)))
        list->emit(message.wParam == 'V' ? AG_UI_LIST_PASTE : AG_UI_LIST_COPY, list->selected);
    return true;
}
bool ui_route(MSG &message)
{
    if (popup_route(message))
        return true;
    if (message.message != WM_KEYDOWN || (message.wParam != 'C' && message.wParam != 'V'))
        return false;
    // MSG.pt records the pointer when this key was queued. A later cursor
    // position could paste into a different selector after a busy UI frame.
    return ui_route_at(message, message.pt);
}
} // namespace ag
using namespace ag;
ag_result ag_ui_wake_bind(ag_handle h, uint64_t id, ag_ui_wake_fn callback, void *user, uint64_t *token)
{
    return api(
        [&]
        {
            require(token && callback, L"Invalid wake binding");
            *token = 0;
            auto source = object(h);
            source->ui();
            require(source->kind == Kind::Window && IsWindow(source->hwnd),
                    L"Wake requires live library Window");
            auto state = std::make_shared<Wake>();
            state->hwnd = source->hwnd;
            state->thread = source->thread;
            state->callback = callback;
            state->user = user;
            state->id = id;
            std::lock_guard lock(wake_mutex);
            require(next_wake != UINT64_MAX, L"Wake token space exhausted", E_OUTOFMEMORY);
            size_t count{};
            for (const auto &entry : wakes)
                count += entry.second->hwnd == source->hwnd;
            require(count < 64, L"At most 64 wake bindings per window", E_OUTOFMEMORY);
            auto value = ++next_wake;
            wakes.emplace(value, std::move(state));
            *token = value;
        });
}
ag_result ag_ui_wake_signal(uint64_t token)
{
    return api(
        [&]
        {
            auto state = find_wake(token);
            std::lock_guard lock(state->mutex);
            require(state->hwnd, L"Wake retired", E_ABORT);
            if (!state->posted)
            {
                wincheck(PostMessageW(state->hwnd, wake_message, WPARAM(token), 0), L"Wake enqueue failed");
                state->posted = true;
            }
        });
}
ag_result ag_ui_wake_unbind(uint64_t token)
{
    return api(
        [&]
        {
            auto state = find_wake(token);
            require(state->thread == GetCurrentThreadId(), L"Unbind requires owning UI thread",
                    RPC_E_WRONG_THREAD);
            std::lock_guard catalog(wake_mutex);
            std::lock_guard lock(state->mutex);
            require(!state->dispatching, L"Defer unbind until callback returns",
                    HRESULT_FROM_WIN32(ERROR_BUSY));
            state->hwnd = nullptr;
            wakes.erase(token);
        });
}
ag_result ag_ui_list_create(ag_handle c, void *parent, ag_rect bounds, float row_height, uint64_t id,
                            uint32_t flags, ag_ui_list_fn callback, void *user, ag_handle *out)
{
    return api(
        [&]
        {
            output(out);
            auto context = get<Context>(c, Kind::Context);
            context->ui();
            auto owner = static_cast<HWND>(parent);
            require(IsWindow(owner) && GetWindowThreadProcessId(owner, nullptr) == GetCurrentThreadId(),
                    L"Invalid list parent");
            require(finite(row_height) && row_height >= 16 && row_height <= 256 && !(flags & ~7u),
                    L"Invalid list options");
            auto p = std::make_unique<List>(context);
            p->row_height = row_height;
            p->id = id;
            p->flags = flags;
            p->callback = callback;
            p->user = user;
            p->create(owner, bounds);
            *out = p.release();
        });
}
ag_result ag_ui_list_bind(ag_handle h, const ag_ui_list_row *rows, uint32_t count, uint64_t selected,
                          uint64_t generation)
{
    return api(
        [&]
        {
            auto p = get<List>(h, Kind::UiList);
            p->ui();
            require(!p->busy && IsWindow(p->hwnd), L"List busy or destroyed", HRESULT_FROM_WIN32(ERROR_BUSY));
            require(count <= 65535 && (!count || rows), L"Invalid rows");
            std::vector<Row> prepared;
            prepared.reserve(count);
            std::unordered_set<uint64_t> ids;
            size_t bytes{};
            for (uint32_t i = 0; i < count; ++i)
            {
                auto &r = rows[i];
                require(r.id && ids.insert(r.id).second && r.primary && r.state <= 3 && !r.reserved,
                        L"Invalid row identity/style");
                size_t a = wcsnlen_s(r.primary, 4097), b = r.secondary ? wcsnlen_s(r.secondary, 4097) : 0;
                require(a <= 4096 && b <= 4096, L"Row label too long");
                bytes += (a + b + 2) * sizeof(wchar_t);
                require(bytes <= 16 * 1024 * 1024, L"List text exceeds budget");
                auto accessible = std::wstring(r.primary);
                if (b)
                    accessible += L", " + std::wstring(r.secondary);
                prepared.push_back(
                    {r.id, r.primary, r.secondary ? r.secondary : L"", std::move(accessible), r.state});
            }
            require(!selected || ids.contains(selected), L"Selected row absent");
            p->cancel();
            auto top = SendMessageW(p->hwnd, LB_GETTOPINDEX, 0, 0);
            const bool same = p->generation == generation;
            const auto previous_selected = p->selected;
            const bool redraw = (GetWindowLongPtrW(p->hwnd, GWL_STYLE) & WS_VISIBLE) != 0;
            p->binding = true;
            if (redraw)
                SendMessageW(p->hwnd, WM_SETREDRAW, FALSE, 0);
            SendMessageW(p->hwnd, LB_RESETCONTENT, 0, 0);
            p->rows = std::move(prepared);
            p->generation = generation;
            p->selected = selected;
            p->hover = 0;
            p->last_down = 0;
            bool success = true;
            for (const auto &r : p->rows)
            {
                if (SendMessageW(p->hwnd, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(r.accessible.c_str())) <
                    0)
                {
                    success = false;
                    break;
                }
            }
            if (success)
            {
                SendMessageW(p->hwnd, LB_SETCURSEL, p->index(selected), 0);
                if (same && (!selected || selected == previous_selected))
                    SendMessageW(p->hwnd, LB_SETTOPINDEX, top, 0);
            }
            else
            {
                SendMessageW(p->hwnd, LB_RESETCONTENT, 0, 0);
                p->rows.clear();
                p->selected = 0;
            }
            if (redraw)
                SendMessageW(p->hwnd, WM_SETREDRAW, TRUE, 0);
            InvalidateRect(p->hwnd, nullptr, TRUE);
            p->binding = false;
            require(success, L"Native list allocation failed", E_OUTOFMEMORY);
            p->hover_current();
        });
}
ag_result ag_ui_list_selection(ag_handle h, uint64_t *selected)
{
    return api(
        [&]
        {
            auto p = get<List>(h, Kind::UiList);
            p->ui();
            require(selected, L"Null selection output");
            *selected = p->selected;
        });
}
#include "ui_popup_impl.hpp"
