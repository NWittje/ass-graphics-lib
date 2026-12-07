#include "internal.hpp"
#include <ass_graphics/d3d11_surface.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <limits>
namespace ag
{
struct D3D11View;
static std::atomic<uint64_t> next_d3d11_device_id{};
static constexpr wchar_t d3d11_window_property[] = L"AssGraphics.D3D11Surface.1";
static bool same_adapter(ag_d3d11_adapter_id a, ag_d3d11_adapter_id b) noexcept
{
    return a.low == b.low && a.high == b.high;
}
static ag_d3d11_adapter_id adapter_id(LUID l) noexcept
{
    return {l.LowPart, l.HighPart};
}
template <class T> static void d3d11_descriptor(const T *d)
{
    require(d && d->size == sizeof(T) && d->version == 1, L"Invalid D3D11 descriptor");
}
struct PhysicalDpi
{
    DPI_AWARENESS_CONTEXT previous{SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)};
    PhysicalDpi()
    {
        wincheck(previous != nullptr, L"Physical-pixel DPI context unavailable");
    }
    ~PhysicalDpi()
    {
        SetThreadDpiAwarenessContext(previous);
    }
};
static RECT physical_client(HWND hwnd)
{
    PhysicalDpi scope;
    RECT rect{};
    wincheck(GetClientRect(hwnd, &rect), L"D3D11 client unavailable");
    return rect;
}
static ComPtr<IDXGIFactory1> d3d11_factory()
{
    ComPtr<IDXGIFactory1> f;
    check(CreateDXGIFactory1(IID_PPV_ARGS(&f)), L"DXGI factory failed");
    return f;
}
static ag_d3d11_adapter_id monitor_adapter(HMONITOR monitor)
{
    require(monitor != nullptr, L"HMONITOR required");
    auto factory = d3d11_factory();
    for (UINT i = 0;; ++i)
    {
        ComPtr<IDXGIAdapter1> adapter;
        auto hr = factory->EnumAdapters1(i, &adapter);
        if (hr == DXGI_ERROR_NOT_FOUND)
            break;
        check(hr, L"Adapter enumeration failed");
        for (UINT j = 0;; ++j)
        {
            ComPtr<IDXGIOutput> output;
            hr = adapter->EnumOutputs(j, &output);
            if (hr == DXGI_ERROR_NOT_FOUND)
                break;
            check(hr, L"Output enumeration failed");
            DXGI_OUTPUT_DESC d{};
            check(output->GetDesc(&d), L"Output description failed");
            if (d.AttachedToDesktop && d.Monitor == monitor)
            {
                DXGI_ADAPTER_DESC1 a{};
                check(adapter->GetDesc1(&a), L"Adapter description failed");
                return adapter_id(a.AdapterLuid);
            }
        }
    }
    throw Failure{DXGI_ERROR_NOT_FOUND, L"No active DXGI adapter owns this monitor; re-enumerate topology"};
}
struct D3D11Gpu
{
    Context *context;
    ag_d3d11_device_desc desc;
    uint64_t id{}, generation{1}, creations{};
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> immediate;
    ComPtr<IDXGIFactory1> factory;
    ag_d3d11_adapter_id actual_adapter{};
    D3D_FEATURE_LEVEL level{};
    std::vector<D3D11View *> views;
    D3D11View *frame_owner{};
    bool busy{};
    D3D11Gpu(Context *c, ag_d3d11_device_desc d) : context(c), desc(d)
    {
        auto previous = next_d3d11_device_id.load(std::memory_order_relaxed);
        do
        {
            require(previous != UINT64_MAX, L"Device identity exhausted", E_FAIL);
        } while (
            !next_d3d11_device_id.compare_exchange_weak(previous, previous + 1, std::memory_order_relaxed));
        id = previous + 1;
    }
    ~D3D11Gpu()
    {
        if (immediate)
        {
            immediate->ClearState();
            immediate->Flush();
        }
    }
    void idle() const
    {
        require(!busy && !frame_owner, L"Adapter has active GPU work/frame", HRESULT_FROM_WIN32(ERROR_BUSY));
    }
    void ensure()
    {
        if (device)
            return;
        auto selectedFactory = d3d11_factory();
        ComPtr<IDXGIAdapter1> selected;
        if (desc.driver == AG_D3D11_ADAPTER)
        {
            for (UINT i = 0;; ++i)
            {
                ComPtr<IDXGIAdapter1> a;
                auto hr = selectedFactory->EnumAdapters1(i, &a);
                if (hr == DXGI_ERROR_NOT_FOUND)
                    break;
                check(hr, L"Adapter enumeration failed");
                DXGI_ADAPTER_DESC1 d{};
                check(a->GetDesc1(&d), L"Adapter description failed");
                if (same_adapter(adapter_id(d.AdapterLuid), desc.adapter))
                {
                    selected = a;
                    break;
                }
            }
            require(selected != nullptr, L"Selected adapter disappeared; no default-GPU fallback",
                    DXGI_ERROR_NOT_FOUND);
        }
        ComPtr<ID3D11Device> next;
        ComPtr<ID3D11DeviceContext> commands;
        D3D_FEATURE_LEVEL nextLevel{};
        UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
#ifdef _DEBUG
        flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif
        const D3D_FEATURE_LEVEL levels[]{D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
        auto create = [&](UINT first)
        {
            next.Reset();
            commands.Reset();
            return D3D11CreateDevice(
                selected.Get(), selected ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_WARP, nullptr, flags,
                levels + first, 2 - first, D3D11_SDK_VERSION, &next, &nextLevel, &commands);
        };
        auto hr = create(0);
        if (hr == E_INVALIDARG)
            hr = create(1);
        if (hr == DXGI_ERROR_SDK_COMPONENT_MISSING)
        {
            flags &= ~D3D11_CREATE_DEVICE_DEBUG;
            hr = create(0);
            if (hr == E_INVALIDARG)
                hr = create(1);
        }
        check(hr, L"Selected D3D11 device creation failed");
        ComPtr<IDXGIDevice> dx;
        check(next.As(&dx), L"DXGI device failed");
        ComPtr<IDXGIAdapter> actual;
        check(dx->GetAdapter(&actual), L"Actual adapter failed");
        DXGI_ADAPTER_DESC a{};
        check(actual->GetDesc(&a), L"Actual adapter description failed");
        if (desc.driver == AG_D3D11_ADAPTER)
            require(same_adapter(adapter_id(a.AdapterLuid), desc.adapter),
                    L"Created device does not match selected adapter", E_FAIL);
        ComPtr<IDXGIFactory1> owner;
        check(actual->GetParent(IID_PPV_ARGS(&owner)), L"Owning DXGI factory failed");
        device = std::move(next);
        immediate = std::move(commands);
        factory = std::move(owner);
        actual_adapter = adapter_id(a.AdapterLuid);
        level = nextLevel;
        ++creations;
    }
    void invalidate(HRESULT reason);
};
struct D3D11Busy
{
    D3D11Gpu &gpu;
    explicit D3D11Busy(D3D11Gpu &g) : gpu(g)
    {
        g.idle();
        g.busy = true;
    }
    ~D3D11Busy()
    {
        gpu.busy = false;
    }
};
struct D3D11Device final : Object
{
    std::shared_ptr<D3D11Gpu> gpu;
    D3D11Device(Context *c, std::shared_ptr<D3D11Gpu> g) : Object(Kind::D3D11Device, c), gpu(std::move(g)) {}
    bool callback_active() const override
    {
        return gpu->busy || gpu->frame_owner;
    }
};
struct D3D11View final : Object
{
    std::shared_ptr<D3D11Gpu> gpu;
    ag_d3d11_surface_desc desc;
    ComPtr<IDXGISwapChain> swap;
    ComPtr<ID3D11RenderTargetView> output, scene;
    ComPtr<ID3D11DepthStencilView> depth;
    ComPtr<ID3D11ShaderResourceView> source;
    UINT width{}, height{}, scene_width{}, scene_height{};
    HMONITOR monitor{};
    uint64_t target_generation{}, frame_id{}, draws{}, presents{}, revision{}, frame_revision{};
    bool observed{}, routing_dirty{true}, ready{};
    UINT dispatch_depth{}, last_interval{};
    HRESULT last_result{S_OK};
    D3D11View(Context *c, std::shared_ptr<D3D11Gpu> g, ag_d3d11_surface_desc d)
        : Object(Kind::D3D11Surface, c), gpu(std::move(g)), desc(d)
    {
        gpu->views.push_back(this);
    }
    ~D3D11View()
    {
        if (hwnd)
        {
            if (observed)
                RemoveWindowSubclass(hwnd, observer, reinterpret_cast<UINT_PTR>(this));
            if (GetPropW(hwnd, d3d11_window_property) == this)
                RemovePropW(hwnd, d3d11_window_property);
        }
        retire();
        std::erase(gpu->views, this);
        // Object does not own/destroy HWND. The application/controller remains intact.
        hwnd = nullptr;
    }
    bool callback_active() const override
    {
        return dispatch_depth || gpu->busy || gpu->frame_owner;
    }
    static LRESULT CALLBACK observer(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR raw) noexcept
    {
        auto p = reinterpret_cast<D3D11View *>(raw);
        ++p->dispatch_depth;
        if (m == WM_SIZE || m == WM_DPICHANGED || m == WM_SHOWWINDOW)
        {
            ++p->revision;
            p->ready = false;
        }
        if (m == WM_WINDOWPOSCHANGED)
        {
            auto pos = reinterpret_cast<const WINDOWPOS *>(l);
            if (!(pos->flags & SWP_NOMOVE))
                p->routing_dirty = true;
        }
        if (m == WM_DPICHANGED)
            p->routing_dirty = true;
        if (m == WM_DISPLAYCHANGE)
        {
            p->routing_dirty = true;
            ++p->revision;
            p->ready = false;
        }
        if (m == WM_NCDESTROY)
        {
            p->ready = false;
            ++p->revision;
            p->observed = false;
            p->hwnd = nullptr;
            p->monitor = nullptr;
            RemovePropW(h, d3d11_window_property);
            RemoveWindowSubclass(h, observer, reinterpret_cast<UINT_PTR>(p));
        }
        // Never perform GPU work from a window callback. Even destruction can arrive
        // inside a caller's frame: targets survive until end/disposal, HWND does not.
        auto result = DefSubclassProc(h, m, w, l);
        --p->dispatch_depth;
        return result;
    }
    void route()
    {
        if (!routing_dirty)
            return;
        monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        require(monitor != nullptr, L"Window has no monitor", DXGI_ERROR_NOT_FOUND);
        if (gpu->desc.driver == AG_D3D11_ADAPTER)
            require(same_adapter(monitor_adapter(monitor), gpu->desc.adapter),
                    L"Window moved to another adapter; recreate attachment on its owning device",
                    DXGI_ERROR_UNSUPPORTED);
        routing_dirty = false;
    }
    void attach(HWND window)
    {
        require(IsWindow(window), L"Valid caller HWND required");
        require(GetWindowThreadProcessId(window, nullptr) == thread, L"HWND belongs to another UI thread",
                RPC_E_WRONG_THREAD);
        require(GetAwarenessFromDpiAwarenessContext(GetWindowDpiAwarenessContext(window)) ==
                    DPI_AWARENESS_PER_MONITOR_AWARE,
                L"D3D11 host HWND must be per-monitor DPI aware");
        require(GetPropW(window, d3d11_window_property) == nullptr, L"HWND already has a D3D11 attachment",
                HRESULT_FROM_WIN32(ERROR_BUSY));
        hwnd = window;
        route();
        wincheck(SetPropW(window, d3d11_window_property, this), L"D3D11 HWND property failed");
        wincheck(SetWindowSubclass(window, observer, reinterpret_cast<UINT_PTR>(this),
                                   reinterpret_cast<DWORD_PTR>(this)),
                 L"D3D11 HWND observer failed");
        observed = true;
    }
    void retire() noexcept
    {
        ready = false;
        if (gpu->immediate)
            gpu->immediate->ClearState();
        output.Reset();
        scene.Reset();
        depth.Reset();
        source.Reset();
        bool hadSwap = swap != nullptr;
        swap.Reset();
        if (hadSwap && desc.swap_mode == AG_D3D11_BGRA8_FLIP && gpu->immediate)
            gpu->immediate->Flush();
        width = height = scene_width = scene_height = 0;
    }
    DXGI_FORMAT format() const noexcept
    {
        return desc.swap_mode == AG_D3D11_RGBA8_DISCARD ? DXGI_FORMAT_R8G8B8A8_UNORM
                                                        : DXGI_FORMAT_B8G8R8A8_UNORM;
    }
    UINT swap_effect() const noexcept
    {
        return desc.swap_mode == AG_D3D11_RGBA8_DISCARD ? DXGI_SWAP_EFFECT_DISCARD
                                                        : DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    }
    void targets(UINT w, UINT h)
    {
        if (swap && output && w == width && h == height)
            return;
        require(w && h && w <= 16384 - 2 * desc.guard_pixels && h <= 16384 - 2 * desc.guard_pixels,
                L"Guarded target exceeds D3D11 dimensions");
        auto device = gpu->device.Get();
        auto commands = gpu->immediate.Get();
        commands->ClearState();
        output.Reset();
        scene.Reset();
        source.Reset();
        depth.Reset();
        ready = false;
        if (!swap)
        {
            if (desc.swap_mode == AG_D3D11_RGBA8_DISCARD)
            {
                DXGI_SWAP_CHAIN_DESC d{};
                d.BufferDesc.Width = w;
                d.BufferDesc.Height = h;
                d.BufferDesc.Format = format();
                d.BufferDesc.RefreshRate = {60, 1};
                d.SampleDesc.Count = 1;
                d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
                d.BufferCount = 1;
                d.OutputWindow = hwnd;
                d.Windowed = TRUE;
                d.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
                check(gpu->factory->CreateSwapChain(device, &d, &swap), L"RGBA8 discard swap chain failed");
            }
            else
            {
                ComPtr<IDXGIFactory2> factory;
                check(gpu->factory.As(&factory), L"DXGI flip factory failed");
                DXGI_SWAP_CHAIN_DESC1 d{};
                d.Width = w;
                d.Height = h;
                d.Format = format();
                d.SampleDesc.Count = 1;
                d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
                d.BufferCount = 2;
                d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
                ComPtr<IDXGISwapChain1> next;
                check(factory->CreateSwapChainForHwnd(device, hwnd, &d, nullptr, nullptr, &next),
                      L"BGRA8 flip swap chain failed");
                check(next.As(&swap), L"Swap chain interface failed");
            }
            check(gpu->factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER),
                  L"DXGI window association failed");
        }
        else
            check(swap->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0), L"D3D11 buffer resize failed");
        ComPtr<ID3D11Texture2D> back, color, z;
        ComPtr<ID3D11RenderTargetView> out, rtv;
        ComPtr<ID3D11ShaderResourceView> srv;
        ComPtr<ID3D11DepthStencilView> dsv;
        check(swap->GetBuffer(0, IID_PPV_ARGS(&back)), L"Swap buffer failed");
        check(device->CreateRenderTargetView(back.Get(), nullptr, &out), L"Output RTV failed");
        D3D11_TEXTURE2D_DESC d{};
        d.Width = w + 2 * desc.guard_pixels;
        d.Height = h + 2 * desc.guard_pixels;
        d.MipLevels = d.ArraySize = 1;
        d.Format = format();
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        check(device->CreateTexture2D(&d, nullptr, &color), L"Guard color target failed");
        check(device->CreateRenderTargetView(color.Get(), nullptr, &rtv), L"Guard RTV failed");
        check(device->CreateShaderResourceView(color.Get(), nullptr, &srv), L"Guard SRV failed");
        d.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        d.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        check(device->CreateTexture2D(&d, nullptr, &z), L"Guard depth target failed");
        check(device->CreateDepthStencilView(z.Get(), nullptr, &dsv), L"Guard DSV failed");
        output = std::move(out);
        scene = std::move(rtv);
        source = std::move(srv);
        depth = std::move(dsv);
        width = w;
        height = h;
        scene_width = d.Width;
        scene_height = d.Height;
        ++target_generation;
    }
    void failure(HRESULT hr)
    {
        last_result = hr;
        auto reason = gpu->device ? gpu->device->GetDeviceRemovedReason() : S_OK;
        if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || FAILED(reason))
            gpu->invalidate(FAILED(reason) ? reason : hr);
        else
            retire();
    }
    HRESULT begin(ag_d3d11_frame &out)
    {
        D3D11Busy reservation(*gpu);
        out = {sizeof(out), 1};
        ready = false;
        if (!hwnd)
            return S_FALSE;
        auto rect = physical_client(hwnd);
        if (rect.right <= 0 || rect.bottom <= 0 || !IsWindowVisible(hwnd) ||
            IsIconic(GetAncestor(hwnd, GA_ROOT)))
            return S_FALSE;
        auto observedRevision = revision;
        try
        {
            route();
            gpu->ensure();
            targets(UINT(rect.right), UINT(rect.bottom));
        }
        catch (const Failure &e)
        {
            failure(e.hr);
            throw;
        }
        catch (...)
        {
            retire();
            throw;
        }
        if (!hwnd || revision != observedRevision)
            return S_FALSE;
        frame_revision = revision;
        ++frame_id;
        gpu->frame_owner = this;
        out = {sizeof(out),
               1,
               gpu->id,
               gpu->generation,
               frame_id,
               gpu->device.Get(),
               gpu->immediate.Get(),
               scene.Get(),
               depth.Get(),
               source.Get(),
               output.Get(),
               width,
               height,
               scene_width,
               scene_height,
               desc.guard_pixels,
               desc.swap_mode};
        out.texel_size[0] = 1.f / scene_width;
        out.texel_size[1] = 1.f / scene_height;
        out.source_rect[0] = float(desc.guard_pixels) / scene_width;
        out.source_rect[1] = float(desc.guard_pixels) / scene_height;
        out.source_rect[2] = float(width) / scene_width;
        out.source_rect[3] = float(height) / scene_height;
        return S_OK;
    }
    HRESULT end(uint64_t token, bool completed)
    {
        require(!gpu->busy && gpu->frame_owner == this && frame_id == token,
                L"Frame token/reservation mismatch", HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
        gpu->immediate->ClearState();
        gpu->frame_owner = nullptr;
        ready = completed && hwnd && revision == frame_revision;
        if (ready)
        {
            ++draws;
            last_result = S_OK;
        }
        if (!hwnd)
            retire();
        return ready || !completed ? S_OK : S_FALSE;
    }
    HRESULT present(UINT interval)
    {
        D3D11Busy reservation(*gpu);
        if (!hwnd || !ready || !IsWindowVisible(hwnd) || IsIconic(GetAncestor(hwnd, GA_ROOT)))
        {
            ready = false;
            return S_FALSE;
        }
        if (routing_dirty)
        {
            ready = false;
            return S_FALSE;
        }
        auto rect = physical_client(hwnd);
        if (rect.right != LONG(width) || rect.bottom != LONG(height))
        {
            ready = false;
            return S_FALSE;
        }
        last_interval = interval;
        ++presents;
        ready = false;
        auto hr = swap->Present(interval, 0);
        last_result = hr;
        if (FAILED(hr))
            failure(hr);
        check(hr, L"D3D11 Present failed");
        return hr;
    }
};
void D3D11Gpu::invalidate(HRESULT reason)
{
    require(frame_owner == nullptr, L"End/cancel the active frame before device reset",
            HRESULT_FROM_WIN32(ERROR_BUSY));
    for (auto view : views)
    {
        view->retire();
        if (FAILED(reason))
            view->last_result = reason;
        view->routing_dirty = true;
    }
    immediate.Reset();
    device.Reset();
    factory.Reset();
    ++generation;
}
static std::shared_ptr<D3D11Gpu> pooled_gpu(Context *context, const ag_d3d11_device_desc &desc)
{
    std::erase_if(context->d3d11_devices, [](auto &w) { return w.expired(); });
    for (auto &weak : context->d3d11_devices)
        if (auto gpu = weak.lock())
            if (gpu->desc.driver == desc.driver && same_adapter(gpu->desc.adapter, desc.adapter))
            {
                gpu->idle();
                return gpu;
            }
    auto gpu = std::make_shared<D3D11Gpu>(context, desc);
    gpu->ensure();
    context->d3d11_devices.push_back(gpu);
    return gpu;
}
static D3D11Device *d3d11_device(ag_handle h)
{
    auto d = get<D3D11Device>(h, Kind::D3D11Device);
    d->ui();
    return d;
}
static D3D11View *d3d11_view(ag_handle h)
{
    auto d = get<D3D11View>(h, Kind::D3D11Surface);
    d->ui();
    return d;
}
static_assert(sizeof(ag_d3d11_monitor) == 128 && sizeof(ag_d3d11_device_desc) == 24 &&
              sizeof(ag_d3d11_native_device) == 72);
static_assert(sizeof(ag_d3d11_frame) == 128 && sizeof(ag_d3d11_surface_info) == 152);
} // namespace ag
using namespace ag;
ag_result ag_d3d11_monitors(ag_handle h, ag_d3d11_monitor_fn fn, void *user)
{
    return api(
        [&]
        {
            auto context = get<Context>(h, Kind::Context);
            context->ui();
            require(fn != nullptr, L"Monitor callback required");
            struct State
            {
                std::vector<ag_d3d11_monitor> monitors;
                HRESULT result{S_OK};
            } state;
            {
                PhysicalDpi scope;
                SetLastError(0);
                auto ok = EnumDisplayMonitors(
                    nullptr, nullptr,
                    [](HMONITOR monitor, HDC, LPRECT, LPARAM raw) -> BOOL
                    {
                        auto &s = *reinterpret_cast<State *>(raw);
                        try
                        {
                            MONITORINFOEXW info{};
                            info.cbSize = sizeof(info);
                            wincheck(GetMonitorInfoW(monitor, &info), L"Monitor description failed");
                            ag_d3d11_monitor d{sizeof(d), 1};
                            d.monitor = monitor;
                            d.adapter = monitor_adapter(monitor);
                            d.desktop = {info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right,
                                         info.rcMonitor.bottom};
                            d.work = {info.rcWork.left, info.rcWork.top, info.rcWork.right,
                                      info.rcWork.bottom};
                            d.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
                            wcscpy_s(d.device, info.szDevice);
                            s.monitors.push_back(d);
                            return TRUE;
                        }
                        catch (const Failure &e)
                        {
                            s.result = e.hr;
                        }
                        catch (const std::bad_alloc &)
                        {
                            s.result = E_OUTOFMEMORY;
                        }
                        catch (...)
                        {
                            s.result = E_FAIL;
                        }
                        return FALSE;
                    },
                    reinterpret_cast<LPARAM>(&state));
                if (!ok)
                {
                    check(state.result, L"Monitor/adapter discovery failed");
                    auto systemError = GetLastError();
                    if (systemError)
                        check(HRESULT_FROM_WIN32(systemError), L"Monitor enumeration failed");
                }
            }
            for (auto &monitor : state.monitors)
                fn(user, &monitor);
        });
}
ag_result ag_d3d11_device_create(ag_handle h, const ag_d3d11_device_desc *desc, ag_handle *out)
{
    return api(
        [&]
        {
            output(out);
            d3d11_descriptor(desc);
            require(desc->driver <= AG_D3D11_WARP && !desc->reserved &&
                        (desc->driver != AG_D3D11_WARP || (!desc->adapter.low && !desc->adapter.high)),
                    L"Invalid adapter/driver selection");
            auto c = get<Context>(h, Kind::Context);
            c->ui();
            *out = new D3D11Device(c, pooled_gpu(c, *desc));
        });
}
ag_result ag_d3d11_device_for_monitor(ag_handle h, void *monitor, ag_handle *out)
{
    return api(
        [&]
        {
            output(out);
            auto c = get<Context>(h, Kind::Context);
            c->ui();
            ag_d3d11_device_desc d{sizeof(d), 1, monitor_adapter(static_cast<HMONITOR>(monitor)),
                                   AG_D3D11_ADAPTER, 0};
            *out = new D3D11Device(c, pooled_gpu(c, d));
        });
}
ag_result ag_d3d11_device_native(ag_handle h, ag_d3d11_native_device *out)
{
    return api(
        [&]
        {
            d3d11_descriptor(out);
            auto p = d3d11_device(h);
            D3D11Busy scope(*p->gpu);
            auto &g = *p->gpu;
            g.ensure();
            *out = {sizeof(*out),
                    1,
                    g.device.Get(),
                    g.immediate.Get(),
                    g.id,
                    g.generation,
                    g.creations,
                    g.actual_adapter,
                    uint32_t(g.level),
                    g.desc.driver,
                    uint32_t(g.views.size()),
                    0};
        });
}
ag_result ag_d3d11_device_reset(ag_handle h)
{
    return api(
        [&]
        {
            auto p = d3d11_device(h);
            D3D11Busy scope(*p->gpu);
            p->gpu->invalidate(S_OK);
        });
}
ag_result ag_d3d11_surface_create(ag_handle h, void *window, const ag_d3d11_surface_desc *desc,
                                  ag_handle *out)
{
    return api(
        [&]
        {
            output(out);
            d3d11_descriptor(desc);
            require(desc->swap_mode <= AG_D3D11_BGRA8_FLIP && desc->guard_pixels <= 64,
                    L"Invalid surface mode/guard");
            auto p = d3d11_device(h);
            p->gpu->idle();
            auto view = std::make_unique<D3D11View>(p->context, p->gpu, *desc);
            view->attach(static_cast<HWND>(window));
            *out = view.release();
        });
}
ag_result ag_d3d11_surface_begin(ag_handle h, ag_d3d11_frame *out)
{
    HRESULT hr = S_OK;
    auto result = api(
        [&]
        {
            d3d11_descriptor(out);
            hr = d3d11_view(h)->begin(*out);
        });
    return FAILED(result) ? result : hr;
}
ag_result ag_d3d11_surface_end(ag_handle h, uint64_t token, uint32_t completed)
{
    HRESULT hr = S_OK;
    auto result = api(
        [&]
        {
            require(completed <= 1, L"Invalid frame completion flag");
            hr = d3d11_view(h)->end(token, completed != 0);
        });
    return FAILED(result) ? result : hr;
}
ag_result ag_d3d11_surface_present(ag_handle h, uint32_t interval)
{
    HRESULT hr = S_OK;
    auto result = api(
        [&]
        {
            require(interval <= 4, L"Invalid Present interval");
            hr = d3d11_view(h)->present(interval);
        });
    return FAILED(result) ? result : hr;
}
ag_result ag_d3d11_surface_reset(ag_handle h)
{
    return api(
        [&]
        {
            auto p = d3d11_view(h);
            D3D11Busy scope(*p->gpu);
            p->retire();
        });
}
ag_result ag_d3d11_surface_info_get(ag_handle h, ag_d3d11_surface_info *out)
{
    return api(
        [&]
        {
            d3d11_descriptor(out);
            auto p = d3d11_view(h);
            auto &g = *p->gpu;
            RECT r{};
            if (p->hwnd)
                r = physical_client(p->hwnd);
            *out = {sizeof(*out),
                    1,
                    p->hwnd,
                    p->monitor,
                    p->swap.Get(),
                    g.id,
                    g.generation,
                    p->target_generation,
                    p->frame_id,
                    p->draws,
                    p->presents,
                    g.actual_adapter,
                    UINT(r.right),
                    UINT(r.bottom),
                    p->width,
                    p->height,
                    p->scene_width,
                    p->scene_height,
                    p->desc.guard_pixels,
                    p->desc.swap_mode,
                    UINT(p->format()),
                    p->swap_effect(),
                    p->desc.swap_mode == AG_D3D11_RGBA8_DISCARD ? 1u : 2u,
                    g.frame_owner == p,
                    p->ready,
                    p->last_interval,
                    p->last_result,
                    0};
        });
}
ag_result ag_d3d11_surface_export_png(ag_handle h, const wchar_t *file)
{
    return api(
        [&]
        {
            auto p = d3d11_view(h);
            D3D11Busy scope(*p->gpu);
            require(file && *file, L"PNG destination required");
            require(p->ready && p->swap, L"Capture completed output before Present");
            ComPtr<ID3D11Texture2D> back, staging;
            check(p->swap->GetBuffer(0, IID_PPV_ARGS(&back)), L"Capture buffer failed");
            D3D11_TEXTURE2D_DESC desc{};
            back->GetDesc(&desc);
            desc.Usage = D3D11_USAGE_STAGING;
            desc.BindFlags = desc.MiscFlags = 0;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            check(p->gpu->device->CreateTexture2D(&desc, nullptr, &staging), L"Capture staging failed");
            p->gpu->immediate->CopyResource(staging.Get(), back.Get());
            D3D11_MAPPED_SUBRESOURCE mapped{};
            check(p->gpu->immediate->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped),
                  L"Diagnostic capture map failed");
            try
            {
                ComPtr<IWICBitmap> bitmap;
                auto format = p->desc.swap_mode == AG_D3D11_RGBA8_DISCARD ? GUID_WICPixelFormat32bppRGBA
                                                                          : GUID_WICPixelFormat32bppBGRA;
                check(p->context->wic->CreateBitmapFromMemory(desc.Width, desc.Height, format,
                                                              mapped.RowPitch, mapped.RowPitch * desc.Height,
                                                              static_cast<BYTE *>(mapped.pData), &bitmap),
                      L"Capture WIC bitmap failed");
                save_bitmap(p->context, file, bitmap.Get(), float(dpi(p->hwnd)));
            }
            catch (...)
            {
                p->gpu->immediate->Unmap(staging.Get(), 0);
                throw;
            }
            p->gpu->immediate->Unmap(staging.Get(), 0);
        });
}
