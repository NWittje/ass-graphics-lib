#pragma once
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "ass_graphics/ass_graphics.h"
#include "ass_graphics/appearance.h"
#include "ass_graphics/layout.h"
#include <tuple>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <commctrl.h>
#include <d2d1_1.h>
#include <dwrite_3.h>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <shellapi.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <wincodec.h>
#include <wrl/client.h>
namespace ag
{
using Microsoft::WRL::ComPtr;
// Diagnostics must still work when reporting allocation failure. Never allocate
// from a catch block or permit exceptions to escape a Windows/C ABI callback.
struct ErrorBuffer
{
    std::array<wchar_t, 1024> text{};
    ErrorBuffer &operator=(std::wstring_view message) noexcept
    {
        auto count = std::min(message.size(), text.size() - 1);
        std::copy_n(message.data(), count, text.data());
        text[count] = 0;
        return *this;
    }
    void clear() noexcept
    {
        text[0] = 0;
    }
    operator std::wstring_view() const noexcept
    {
        return text.data();
    }
};
inline thread_local ErrorBuffer error;
extern thread_local uint64_t cpp_allocations;
struct Failure
{
    HRESULT hr;
    std::wstring message;
};
inline void require(bool ok, const wchar_t *msg, HRESULT hr = E_INVALIDARG)
{
    if (!ok)
        throw Failure{hr, msg};
}
inline void check(HRESULT hr, const wchar_t *msg)
{
    if (FAILED(hr))
        throw Failure{hr, msg};
}
inline void wincheck(BOOL ok, const wchar_t *msg)
{
    if (!ok)
    {
        DWORD e = GetLastError();
        throw Failure{e ? HRESULT_FROM_WIN32(e) : E_FAIL, msg};
    }
}
template <class F> ag_result api(F &&fn) noexcept
{
    try
    {
        fn();
        error.clear();
        return S_OK;
    }
    catch (const Failure &e)
    {
        error = e.message;
        return e.hr;
    }
    catch (const std::bad_alloc &)
    {
        error = L"Allocation failed";
        return E_OUTOFMEMORY;
    }
    catch (...)
    {
        error = L"Unexpected library error";
        return E_FAIL;
    }
}
inline D2D1_COLOR_F color(ag_color c)
{
    return {c.r, c.g, c.b, c.a};
}
inline D2D1_RECT_F rect(ag_rect r)
{
    return {r.left, r.top, r.right, r.bottom};
}
inline bool finite(float f)
{
    return std::isfinite(f);
}
enum class Kind
{
    Context,
    Window,
    Control,
    Tray,
    Canvas,
    Chart,
    Scene,
    Settings,
    Path,
    Display,
    DisplayCandidate,
    OrderedProgram,
    OrderedImage,
    D3D11Device,
    D3D11Surface,
    UiList,
    UiPopup,
    UiSwatch
};
struct Context;
struct Object;
struct UiPresentation;
bool ui_tooltips_suppressed(Object *) noexcept;
bool control_tooltip_suppressed(Object *) noexcept;
struct UiCallbackScope
{
    Object *previous;
    explicit UiCallbackScope(Object *source) noexcept;
    ~UiCallbackScope();
};
struct D3D11Gpu;
struct Object
{
    Kind kind;
    Context *context;
    DWORD thread;
    HWND hwnd{};
    HWND tooltip{};
    std::wstring tooltip_text;
    ag_rect layout_bounds{};
    bool has_bounds{};
    std::shared_ptr<UiPresentation> presentation;
    ag_context_fn context_callback{};
    void *context_user{};
    Object(Kind k, Context *c);
    virtual ~Object();
    virtual bool callback_active() const
    {
        return false;
    }
    // Internal HWND sizing only: public logical bounds and ABI remain unchanged.
    virtual int native_layout_height(int requested) const
    {
        return requested;
    }
    virtual RECT native_layout_rect(RECT r) const
    {
        r.bottom = r.top + native_layout_height(r.bottom - r.top);
        return r;
    }
    virtual void appearance_changed();
    virtual void appearance_metrics(const wchar_t *, float, ag_ui_metrics &);
    void ui() const
    {
        require(GetCurrentThreadId() == thread, L"Operation requires owning UI thread", RPC_E_WRONG_THREAD);
    }
};
struct UiFontData
{
    HFONT font{};
    ag_ui_font_metrics metrics{};
    std::array<int, 10> digits{};
};
struct BoundsPlacement
{
    Object *object{};
    ag_rect logical{};
    RECT pixels{};
    UINT flags{};
    bool changed{};
};
Context *bounds_batch_context() noexcept;
struct Context final : Object
{
    uint32_t children{};
    std::vector<std::weak_ptr<D3D11Gpu>> d3d11_devices;
    bool com_initialized{};
    ag_theme theme{};
    std::wstring requested_font_family;
    ComPtr<ID2D1Factory1> d2d;
    ComPtr<IDWriteFactory5> write;
    ComPtr<IDWriteInMemoryFontFileLoader> loader;
    ComPtr<IDWriteFontCollection1> collection;
    ComPtr<IWICImagingFactory> wic;
    std::array<HANDLE, 2> gdi_fonts{};
    // Own exact selected external bytes; ag_font_data borrows until Context destruction.
    std::array<std::vector<uint8_t>, 2> font_storage;
    std::array<const void *, 2> font_bytes{};
    std::array<uint32_t, 2> font_sizes{};
    std::map<uint64_t, HFONT> fonts;
    std::map<std::tuple<std::wstring, uint32_t, uint32_t, UINT>, UiFontData> ui_fonts;
    ComPtr<ID2D1DCRenderTarget> control_dc;
    ComPtr<ID2D1SolidColorBrush> control_brush;
    std::vector<Object *> objects;
    std::vector<BoundsPlacement> bounds_placements;
    HWND reaper{};
    HMODULE rich_edit{}; // System control module; released after all context children.
    Context();
    ~Context();
    void load_fonts();
    const wchar_t *edit_class();
    HFONT font(float points = 0, bool bold = false, UINT dpi = 96);
    ComPtr<IDWriteTextFormat> format(float size, bool bold = false);
};
// Separate from client buffers: this image contains no native editable content.
struct UiFrameImage
{
    HDC dc{};
    HBITMAP bitmap{}, original{};
    RECT bounds{};
    std::array<ag_color, 6> colors{};
    UINT dpi{};
    bool focus{}, valid{};
    UiFrameImage() = default;
    UiFrameImage(const UiFrameImage &) = delete;
    UiFrameImage &operator=(const UiFrameImage &) = delete;
    ~UiFrameImage();
};
struct UiPresentation
{
    ag_ui_appearance profile{};
    ag_ui_presentation style{};
    ComPtr<ID2D1PathGeometry> icon;
    ag_ui_icon_layout icon_layout{};
    std::array<std::wstring, 5> labels;
    std::array<double, 5> label_values{};
    std::array<HWND, 5> label_windows{};
    uint32_t label_count{};
    std::wstring caption, value_text;
    std::array<const UiFontData *, AG_UI_FONT_ROLE_COUNT * 2> font_cache{};
    UINT font_dpi{};
    HDC paint_dc{};
    HBITMAP paint_bitmap{}, paint_original{};
    int paint_width{}, paint_height{};
    bool button_image{};
    RECT button_bounds{};
    std::array<ag_color, 5> button_colors{};
    UINT button_dpi{}, button_surface{};
    bool button_focus{}, button_selected{};
    UiFrameImage frame;
    RECT edit_client{}, edit_format{};
    UINT edit_dpi{};
    bool edit_geometry{};
    Object *owner{};
    uint32_t control_kind{};
    // Physical client coordinates from silent native setup, never paint-time probing.
    ag_point slider_first{}, slider_last{};
    std::array<ag_point, 5> slider_stops{};
    bool slider_geometry{}, slider_layout{}, slider_position{};
    UINT slider_dpi{};
    SIZE slider_client{};
    int slider_body_height{}, slider_area_height{};
    std::array<std::wstring, 5> label_text_cache;
    std::array<HFONT, 5> label_font_cache{};
    std::array<int, 5> label_half_width{};
    HFONT value_font_cache{};
    bool hot{}, expanded{}, formatting{}, composing{}, literal_mode{}, paint_hold{};
    ~UiPresentation();
};
struct UiPaint
{
    ag_color background, text, secondary, border, focus;
};
std::shared_ptr<UiPresentation> ui_copy_presentation(const ag_ui_appearance *, const ag_ui_presentation *);
uint32_t ui_surface(Object *);
UiPaint ui_paint(Object *, bool selected = false, bool hot = false, bool disabled = false);
const UiFontData &ui_font(Object *, uint32_t role, bool selected = false);
float ui_text_width(Object *, std::wstring_view, uint32_t, bool selected = false);
void ui_text(Object *, HDC, RECT, std::wstring_view, uint32_t, ag_color, uint32_t, bool selected = false,
             bool ellipsis = true, bool wrap = false);
void ui_box(Object *, HDC, RECT, const UiPaint &, bool focus = false, bool joined = true);
void ui_frame(Object *, HDC, RECT, const UiPaint &, bool focus);
void ui_mark(Object *, HDC, RECT, ag_color, bool right = false);
void ui_icon_draw(Object *, HDC, RECT, ag_color);
void ui_line(Object *, HDC, POINT, POINT, ag_color, float);
void ui_circle(Object *, HDC, RECT, ag_color, ag_color, float);
void ui_metrics_base(Object *, const wchar_t *, float, ag_ui_metrics &);
void ui_invalidate(Object *, bool descendants = false);
void ui_fill(Object *, HDC, RECT, ag_color);
void ui_present(UiPresentation &, HDC, RECT);
void ui_present_geometry(Object *);
BOOL place_window(HWND, int, int, int, int);
void show_child(HWND, bool);
// Compose opaque custom pixels without exposing background before literal text.
// The presentation owns capacity; a paint never hands its DC to application code.
class UiPaintBuffer
{
    UiPresentation &state;
    HDC destination{};
    RECT bounds{};
    int saved{};

  public:
    UiPaintBuffer(Object *, HDC, RECT);
    ~UiPaintBuffer();
    HDC dc() const
    {
        return state.paint_dc;
    }
    void finish(bool present = true);
};
ComPtr<ID2D1PathGeometry> ui_path_geometry(ag_handle, Context *);
class UiPaintSession
{
    Object *owner{};
    Context *context{};
    ID2D1DCRenderTarget *target{};
    RECT bounds{};
    bool active{};
    D2D1_RECT_F rect(RECT) const;

  public:
    UiPaintSession(Object *, HDC, RECT);
    ~UiPaintSession();
    void finish();
    void fill(RECT, ag_color);
    void box(RECT, const UiPaint &, bool focus = false, bool joined = true);
    void line(POINT, POINT, ag_color, float);
    void circle(RECT, ag_color, ag_color, float);
    void mark(RECT, ag_color, bool right = false);
    void icon(RECT, ag_color);
};
template <class T> T *get(ag_handle h, Kind k)
{
    require(h != nullptr, L"Null handle");
    auto *o = static_cast<Object *>(h);
    require(o->kind == k, L"Wrong handle type");
    return static_cast<T *>(o);
}
inline Object *object(ag_handle h)
{
    require(h != nullptr, L"Null handle");
    return static_cast<Object *>(h);
}
inline void output(ag_handle *p)
{
    require(p != nullptr, L"Null output");
    *p = nullptr;
}
bool ui_blocks_destroy(Object *source);
void ui_window_retire(HWND hwnd);
bool ui_window_message(Object *source, UINT message, WPARAM value);
bool ui_route(MSG &message);
bool ui_route_at(MSG &message, POINT screen_position);
inline HMODULE module()
{
    HMODULE m{};
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&module), &m);
    return m;
}
inline UINT dpi(HWND h)
{
    return h ? GetDpiForWindow(h) : 96;
}
inline RECT pixels(ag_rect r, UINT d)
{
    require(finite(r.left) && finite(r.top) && finite(r.right) && finite(r.bottom) && r.right >= r.left &&
                r.bottom >= r.top &&
                std::max({std::abs(r.left), std::abs(r.top), std::abs(r.right), std::abs(r.bottom)}) <=
                    1000000,
            L"Invalid or excessive window bounds");
    float s = d / 96.f;
    return {LONG(std::lround(r.left * s)), LONG(std::lround(r.top * s)), LONG(std::lround(r.right * s)),
            LONG(std::lround(r.bottom * s))};
}
inline void copy_text(std::wstring_view s, wchar_t *out, uint32_t cap, uint32_t *needed)
{
    if (needed)
        *needed = static_cast<uint32_t>(s.size() + 1);
    require(out || cap == 0, L"Null text buffer");
    if (!out)
        return;
    require(cap > s.size(), L"Text buffer too small", HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER));
    std::copy(s.begin(), s.end(), out);
    out[s.size()] = 0;
}
constexpr UINT submit_message = WM_APP + 0x315;
constexpr UINT tray_message = WM_APP + 0x316;
constexpr UINT refresh_message = WM_APP + 0x320;
constexpr UINT dispatch_message = WM_APP + 0x321;
int panel_scroll_offset(HWND parent) noexcept;
struct Snapshot
{
    struct PathDraw
    {
        ComPtr<ID2D1PathGeometry> geometry;
        ComPtr<ID2D1StrokeStyle> style;
        bool fill{};
    };
    std::vector<ag_draw> commands;
    std::vector<ag_point> points;
    std::vector<PathDraw> retained_paths;
    std::vector<ag_split_disc> discs;
};
bool context_request(Object *, LPARAM);
Snapshot copy_snapshot(Context *, const ag_draw *, uint32_t, const ag_point *, uint32_t, const ag_path_draw *,
                       uint32_t, const ag_split_disc * = nullptr, uint32_t = 0, bool = false);
void validate_snapshot(const ag_draw *, uint32_t, const ag_point *, uint32_t, uint32_t path_count = 0,
                       uint32_t disc_count = 0, bool allow_discs = false);
void save_pixels(Context *, const wchar_t *, UINT, UINT, UINT, const BYTE *, float);
void save_bitmap(Context *, const wchar_t *, IWICBitmapSource *, float);
// WM_SETREDRAW(TRUE) adds WS_VISIBLE. Restore only suppression that we own;
// hidden controls and an outer update scope must remain hidden/suppressed.
struct RedrawGuard
{
    HWND hwnd;
    bool suppressed;
    bool pending;
    explicit RedrawGuard(HWND h, bool preserve_pending = false)
        : hwnd(h), suppressed((GetWindowLongPtrW(h, GWL_STYLE) & WS_VISIBLE) != 0),
          pending(suppressed && preserve_pending && GetUpdateRect(h, nullptr, FALSE))
    {
        if (suppressed)
            SendMessageW(hwnd, WM_SETREDRAW, FALSE, 0);
    }
    void restore() noexcept
    {
        if (std::exchange(suppressed, false))
        {
            SendMessageW(hwnd, WM_SETREDRAW, TRUE, 0);
            // Native trackbar suppression consumes an entered dirty region.
            // Requeue its complete client image, without painting inside layout.
            if (pending)
                InvalidateRect(hwnd, nullptr, FALSE);
        }
    }
    ~RedrawGuard()
    {
        restore();
    }
};
struct Painter
{
    template <class T> struct Cached
    {
        ComPtr<T> value;
        uint64_t generation{};
    };
    Context *context;
    ID2D1RenderTarget *owner{};
    D2D1::Matrix3x2F root{D2D1::Matrix3x2F::Identity()};
    ComPtr<ID2D1SolidColorBrush> brush;
    uint64_t generation{};
    std::map<uint64_t, Cached<IDWriteTextFormat>> formats;
    std::map<std::wstring, Cached<ID2D1Bitmap>> images;
    std::vector<ComPtr<ID2D1PathGeometry>> paths;
    struct DiscDraw
    {
        ID2D1BitmapBrush *material{}; // Owned by disc_materials for this adoption.
        D2D1_POINT_2F normal{};
        bool solid{};
    };
    std::map<uint64_t, Cached<ID2D1BitmapBrush>> disc_materials;
    std::vector<DiscDraw> disc_draws;
    explicit Painter(Context *c) : context(c) {}
    void reset()
    {
        owner = nullptr;
        brush.Reset();
        images.clear();
        formats.clear();
        paths.clear();
        disc_draws.clear();
        disc_materials.clear();
    }
    void prepare(ID2D1RenderTarget *, const Snapshot &);
    void draw(ID2D1RenderTarget *, const Snapshot &);
};
struct CanvasInteraction;
bool canvas_interaction_route(MSG &) noexcept;
bool canvas_interaction_blocks_destroy(Object *) noexcept;
struct Surface : Object
{
    ag_metrics metrics{};
    std::mutex mutex;
    bool notified{}, dirty{true};
    HRESULT last_result{S_OK};
    static constexpr UINT_PTR recovery_timer_id = 0xcdf;
    bool recovery_pending{}, recovery_timer{};
    unsigned recovery_attempt{};
    static bool recoverable(HRESULT hr) noexcept
    {
        return hr == D2DERR_RECREATE_TARGET || hr == DXGI_ERROR_DEVICE_REMOVED ||
               hr == DXGI_ERROR_DEVICE_RESET;
    }
    bool recovery_visible() const noexcept;
    void stop_recovery() noexcept;
    void record_paint(HRESULT) noexcept;
    void record_nonpaint(HRESULT result) noexcept
    {
        if (FAILED(result))
            last_result = result;
    }
    std::shared_ptr<CanvasInteraction> interaction;
    uint64_t interaction_sequence{}, interaction_serial{};
    bool interaction_message(UINT, WPARAM, LPARAM, LRESULT &) noexcept;
    void interaction_dispose() noexcept;
    void interaction_cancel(uint32_t) noexcept;
    void interaction_notify() noexcept;
    ag_canvas_pointer_fn pointer_callback{};
    void *pointer_user{};
    bool pointer_pressed{};
    ag_point pointer_last{};
    unsigned pointer_dispatch_depth{};
    bool pointer_busy{}, pointer_disposing{}, pointer_cancel_pending{};
    std::vector<HWND> pointer_ancestors;
    bool callback_active() const override
    {
        return pointer_dispatch_depth || pointer_busy || pointer_disposing;
    }
    void emit_pointer(uint32_t, ag_point) noexcept;
    void cancel_pointer() noexcept;
    void detach_pointer_ancestors() noexcept;
    void begin_pointer(ag_point);
    void dispose_pointer() noexcept;
    static LRESULT CALLBACK ancestor_pointer_proc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR) noexcept;
    Surface(Kind k, Context *c) : Object(k, c) {}
    virtual void timer(UINT_PTR) {}
    virtual void get_metrics(ag_metrics &out)
    {
        out = metrics;
    }
    virtual void paint() = 0;
    virtual void resize() = 0;
    virtual void reset() = 0;
    void schedule_locked()
    {
        ++metrics.submissions;
        if (notified)
        {
            ++metrics.coalesced;
            return;
        }
        require(PostMessageW(hwnd, submit_message, 0, 0) != 0, L"Cannot schedule update", E_FAIL);
        notified = true;
    }
    void create(HWND, ag_rect);
    virtual ~Surface()
    {
        stop_recovery();
        interaction_dispose();
        dispose_pointer();
        if (hwnd)
            DestroyWindow(hwnd);
    }
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM) noexcept;
};
// Injectable OS boundary for owned tests; production uses the default Win32 calls.
struct ClipboardApi
{
    decltype(&OpenClipboard) open = OpenClipboard;
    decltype(&CloseClipboard) close = CloseClipboard;
    decltype(&GetClipboardData) data = GetClipboardData;
    decltype(&GlobalLock) lock = GlobalLock;
    decltype(&GlobalUnlock) unlock = GlobalUnlock;
    decltype(&GlobalSize) size = GlobalSize;
};
void paste_literal_clipboard(HWND, const ClipboardApi & = {});
struct DisclosureMark
{
    HPEN pen{};
    UINT scale{};
    COLORREF color{CLR_INVALID};
    ~DisclosureMark()
    {
        if (pen)
            DeleteObject(pen);
    }
    void draw(HDC dc, int x, int y, UINT dpi, COLORREF rgb, bool compact = false)
    {
        if (!pen || scale != dpi || color != rgb)
        {
            auto next = CreatePen(PS_SOLID, std::max(1, MulDiv(3, dpi, 192)), rgb);
            wincheck(next != nullptr, L"Disclosure pen unavailable");
            if (pen)
                DeleteObject(pen);
            pen = next;
            scale = dpi;
            color = rgb;
        }
        const auto old = SelectObject(dc, pen);
        const auto dx = MulDiv(compact ? 3 : 5, dpi, 96);
        const auto dy = MulDiv(compact ? 2 : 3, dpi, 96);
        MoveToEx(dc, x - dx, y - dy, nullptr);
        LineTo(dc, x, y + dy);
        LineTo(dc, x + dx, y - dy);
        SelectObject(dc, old);
    }
};
} // namespace ag
