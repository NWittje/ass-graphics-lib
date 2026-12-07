#include "internal.hpp"
#include <ass_graphics/scene_lighting.h>
#include <ass_graphics/scene_translucent_fog.h>
#include <ass_graphics/scene_projection.h>
#include <ass_graphics/scene_visibility.h>
#include "blur_ps.h"
#include "quad_vs.h"
#include "scene_ps.h"
#include "scene_vs.h"
#include "sky_ps.h"
#include "water_ps.h"
#include "visibility_ps.h"
#include <cstring>
#include <DirectXMath.h>
#include <d3d11.h>
#include <dxgi1_2.h>
namespace ag
{
using namespace DirectX;
static ag_scene_lighting_options default_lighting()
{
    return {sizeof(ag_scene_lighting_options),
            0,
            {.4f, .8f, -.6f},
            1,
            {1, 1, 1, 1},
            {.7f, .8f, 1, 1},
            {.3f, .25f, .2f, 1},
            .25f,
            .1f,
            {.7f, .8f, .9f, 1},
            100,
            1000};
}
struct SceneConstants
{
    XMFLOAT4X4 matrix;
    XMFLOAT4 options, sun_direction_enabled, sun, sky, ground, fog, eye_start, fog_range;
    XMFLOAT4 radial_origin_range, radial_color;
    XMFLOAT4 sky_horizon, sky_zenith, sky_right, sky_up, sky_forward;
    XMFLOAT4 vertex_fog_color;
    XMFLOAT4 water_color, water_params, water_fog;
    XMFLOAT4 sky_slopes, blur_crop;
};
static_assert(sizeof(SceneConstants) == 400);
static_assert(sizeof(ag_scene_frustum_options) == 24);
static_assert(sizeof(ag_scene_guard_options) == 16);
static_assert(sizeof(ag_scene_translucent_fog_options) == 24);
static_assert(sizeof(ag_scene_projection_options) == 16);
static_assert(sizeof(ag_scene_projected_point) == 16);
static_assert(sizeof(ag_scene_water_options) == 32);
static_assert(sizeof(ag_scene_vertex_fog_options) == 24);
static_assert(sizeof(ag_scene_sky_options) == 40);
static_assert(sizeof(ag_scene_radial_fog_options) == 40);
static_assert(sizeof(ag_vertex) == 40);
static_assert(sizeof(ag_scene_lighting_options) == 104);
// Dimensionless slopes avoid multiplying the edges by a possibly tiny near
// distance. Double intermediates avoid overflow in otherwise representable
// coefficients. Reuse this check before either retained input can be changed.
static XMMATRIX frustum_matrix(const ag_scene_frustum_options &f, const ag_camera &c)
{
    const double dx = double(f.right) - f.left, dy = double(f.top) - f.bottom;
    const float xs = float(2 / dx), ys = float(2 / dy);
    const float xo = float(-(double(f.right) + f.left) / dx);
    const float yo = float(-(double(f.top) + f.bottom) / dy);
    const double zs = double(c.far_z) / (double(c.far_z) - c.near_z);
    const float z = float(zs), offset = float(-double(c.near_z) * zs);
    require(finite(xs) && finite(ys) && finite(xo) && finite(yo) && finite(z) && finite(offset) && xs > 0 &&
                ys > 0 && z > 0 && offset < 0,
            L"Unrepresentable perspective frustum");
    return XMMatrixSet(xs, 0, 0, 0, 0, ys, 0, 0, xo, yo, z, 1, 0, 0, offset, 0);
}
// Each bounded slot owns its CPU snapshot and device resources. Only the owning
// UI thread mutates these; reset discards GPU resources and retains CPU state.
struct TranslucentLayer
{
    ag_scene_translucent_options settings{
        sizeof(ag_scene_translucent_options), 0, .35f, 0, {.1f, .4f, .6f, 1}};
    ag_scene_translucent_fog_options fog{sizeof(ag_scene_translucent_fog_options), 0, {1, 1, 1, 1}};
    bool dirty{true};
    std::vector<ag_vertex> vertices, pending_vertices;
    std::vector<uint32_t> indices, pending_indices;
    ComPtr<ID3D11Buffer> vertex_buffer, index_buffer;
};
struct Scene final : Surface
{
    bool warp{}, wireframe{}, mesh_dirty{true}, overlay_dirty{true};
    float blur{};
    std::array<TranslucentLayer, 4> translucent;
    ComPtr<ID3D11PixelShader> water_shader;
    ComPtr<ID3D11DepthStencilState> water_depth;
    ag_scene_vertex_fog_options vertex_fog{sizeof(ag_scene_vertex_fog_options), 0, {1, 1, 1, 1}};
    // CPU state deliberately survives device reset and target recreation.
    ag_scene_lighting_options lighting{default_lighting()};
    ag_scene_radial_fog_options radial_fog{
        sizeof(ag_scene_radial_fog_options), 0, 0, 0, 0, 100, {1, 1, 1, 1}};
    ag_scene_projection_options projection_settings{sizeof(ag_scene_projection_options), AG_SCENE_PERSPECTIVE,
                                                    10, 0};
    ag_scene_frustum_options frustum{sizeof(ag_scene_frustum_options), 0, -1, 1, -1, 1};
    ag_scene_guard_options guard{sizeof(ag_scene_guard_options), 0, {0, 0}};
    bool scene_targets_dirty{true};
    ag_camera camera{{0, 1.5f, -4}, {0, 0, 0}, {0, 1, 0}, .85f, .01f, 1000};
    ag_scene_sky_options sky_settings{sizeof(ag_scene_sky_options), 0, {1, 1, 1, 1}, {.25f, .5f, .9f, 1}};
    std::vector<ag_vertex> vertices;
    std::vector<uint32_t> indices;
    Snapshot overlay;
    // Scratch storage makes multi-array updates transactional while reusing
    // capacity between telemetry frames.
    std::vector<ag_vertex> pending_vertices;
    std::vector<uint32_t> pending_indices;
    Snapshot pending_overlay;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> immediate;
    ComPtr<IDXGISwapChain1> swap;
    ComPtr<ID3D11RenderTargetView> back_view, scene_view;
    ComPtr<ID3D11ShaderResourceView> scene_srv;
    ComPtr<ID3D11DepthStencilView> depth;
    ComPtr<ID3D11Buffer> vertex_buffer, index_buffer, constants;
    ComPtr<ID3D11VertexShader> vertex_shader, quad_shader;
    ComPtr<ID3D11PixelShader> pixel_shader, blur_shader;
    ComPtr<ID3D11PixelShader> sky_shader, visibility_shader;
    ComPtr<ID3D11Texture2D> visibility_texture, visibility_staging;
    ComPtr<ID3D11RenderTargetView> visibility_view;
    ComPtr<ID3D11DepthStencilView> visibility_depth;
    UINT visibility_width{}, visibility_height{};
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11RasterizerState> solid, wire;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID2D1Device> d2d_device;
    ComPtr<ID2D1DeviceContext> d2d_context;
    ComPtr<ID2D1Bitmap1> d2d_target;
    Painter painter;
    UINT width{}, height{}, scene_width{}, scene_height{};
    std::wstring capture_path;
    Scene(Context *c, bool w) : Surface(Kind::Scene, c), warp(w), painter(c) {}
    XMMATRIX view_matrix() const
    {
        auto load = [](ag_vec3 v) { return XMVectorSet(v.x, v.y, v.z, 0); };
        return XMMatrixLookAtLH(load(camera.eye), load(camera.target), load(camera.up));
    }
    XMMATRIX projection_matrix(float aspect) const
    {
        if (frustum.enabled)
            return frustum_matrix(frustum, camera);
        if (projection_settings.mode == AG_SCENE_ORTHOGRAPHIC)
        {
            // Explicit LH coefficients avoid DirectXMath's debug-only 1e-5
            // size assertions for valid small world spans. Device depth is [0,1].
            const float zScale = 1.f / (camera.far_z - camera.near_z);
            require(finite(zScale) && finite(camera.near_z * zScale),
                    L"Unrepresentable orthographic clip range");
            return XMMatrixSet(2.f / (projection_settings.vertical_span * aspect), 0, 0, 0, 0,
                               2.f / projection_settings.vertical_span, 0, 0, 0, 0, zScale, 0, 0, 0,
                               -camera.near_z * zScale, 1);
        }
        return XMMatrixPerspectiveFovLH(camera.fov_y, aspect, camera.near_z, camera.far_z);
    }
    XMMATRIX guarded_projection() const
    {
        auto visible = projection_matrix(float(width) / height);
        if (!guard.pixels)
            return visible;
        // Expanding raster extent while scaling clip XY preserves visible pixel
        // centers exactly. W/depth remain unchanged for perspective AND ortho.
        return visible * XMMatrixScaling(float(width) / scene_width, float(height) / scene_height, 1);
    }
    void scene_targets()
    {
        const UINT w = width + 2 * guard.pixels, h = height + 2 * guard.pixels;
        require(w <= D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION && h <= D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION,
                L"Guarded scene exceeds D3D11 texture dimensions");
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = w;
        desc.Height = h;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11RenderTargetView> view;
        ComPtr<ID3D11ShaderResourceView> srv;
        ComPtr<ID3D11DepthStencilView> depth_view;
        check(device->CreateTexture2D(&desc, nullptr, &texture), L"Scene texture failed");
        check(device->CreateRenderTargetView(texture.Get(), nullptr, &view), L"Scene target failed");
        check(device->CreateShaderResourceView(texture.Get(), nullptr, &srv), L"Scene sampling view failed");
        texture.Reset();
        desc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        check(device->CreateTexture2D(&desc, nullptr, &texture), L"Depth texture failed");
        check(device->CreateDepthStencilView(texture.Get(), nullptr, &depth_view), L"Depth view failed");
        // Replace only the internal targets; guard changes never resize or replace
        // the presented HWND/swap chain, and failed allocations retain old targets.
        immediate->OMSetRenderTargets(0, nullptr, nullptr);
        scene_view = std::move(view);
        scene_srv = std::move(srv);
        depth = std::move(depth_view);
        scene_width = w;
        scene_height = h;
        scene_targets_dirty = false;
    }
    void targets()
    {
        ComPtr<ID3D11Texture2D> back;
        check(swap->GetBuffer(0, IID_PPV_ARGS(&back)), L"Swap buffer failed");
        check(device->CreateRenderTargetView(back.Get(), nullptr, &back_view), L"Back target failed");
        scene_targets();
        ComPtr<IDXGISurface> surface;
        check(back.As(&surface), L"DXGI surface failed");
        auto props =
            D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
                                    float(dpi(hwnd)), float(dpi(hwnd)));
        check(d2d_context->CreateBitmapFromDxgiSurface(surface.Get(), &props, &d2d_target),
              L"Direct2D shared target failed");
        d2d_context->SetTarget(d2d_target.Get());
        d2d_context->SetDpi(float(dpi(hwnd)), float(dpi(hwnd)));
        overlay_dirty = true;
    }
    // GPU-only state is shared by presentation and offscreen visibility. Neither
    // device creation nor ID readback needs a swap chain or window activation.
    void device_resources()
    {
        if (device)
            return;
        try
        {
            UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
#ifdef _DEBUG
            flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif
            D3D_FEATURE_LEVEL level{}, requested = D3D_FEATURE_LEVEL_11_0;
            auto create = [&]
            {
                return D3D11CreateDevice(nullptr, warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE,
                                         nullptr, flags, &requested, 1, D3D11_SDK_VERSION, &device, &level,
                                         &immediate);
            };
            HRESULT hr = create();
            if (hr == DXGI_ERROR_SDK_COMPONENT_MISSING)
            {
                flags &= ~D3D11_CREATE_DEVICE_DEBUG;
                hr = create();
            }
            check(hr, L"D3D11 feature level 11 device failed");
            check(device->CreateVertexShader(scene_vs, sizeof(scene_vs), nullptr, &vertex_shader),
                  L"Vertex shader failed");
            check(device->CreatePixelShader(scene_ps, sizeof(scene_ps), nullptr, &pixel_shader),
                  L"Pixel shader failed");
            check(device->CreateVertexShader(quad_vs, sizeof(quad_vs), nullptr, &quad_shader),
                  L"Quad shader failed");
            check(device->CreatePixelShader(blur_ps, sizeof(blur_ps), nullptr, &blur_shader),
                  L"Blur shader failed");
            check(device->CreatePixelShader(water_ps, sizeof(water_ps), nullptr, &water_shader),
                  L"Water shader failed");
            D3D11_DEPTH_STENCIL_DESC waterDepth{};
            waterDepth.DepthEnable = TRUE;
            waterDepth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
            waterDepth.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
            check(device->CreateDepthStencilState(&waterDepth, &water_depth), L"Water depth state failed");
            check(device->CreatePixelShader(sky_ps, sizeof(sky_ps), nullptr, &sky_shader),
                  L"Sky shader failed");
            D3D11_INPUT_ELEMENT_DESC input[] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0,
                                                 offsetof(ag_vertex, position), D3D11_INPUT_PER_VERTEX_DATA,
                                                 0},
                                                {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0,
                                                 offsetof(ag_vertex, normal), D3D11_INPUT_PER_VERTEX_DATA, 0},
                                                {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0,
                                                 offsetof(ag_vertex, color), D3D11_INPUT_PER_VERTEX_DATA, 0}};
            check(device->CreateInputLayout(input, 3, scene_vs, sizeof(scene_vs), &layout),
                  L"Vertex layout failed");
            D3D11_BUFFER_DESC cb{};
            cb.ByteWidth = sizeof(SceneConstants);
            cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            check(device->CreateBuffer(&cb, nullptr, &constants), L"Constant buffer failed");
            D3D11_RASTERIZER_DESC raster{};
            raster.FillMode = D3D11_FILL_SOLID;
            raster.CullMode = D3D11_CULL_NONE;
            raster.DepthClipEnable = TRUE;
            check(device->CreateRasterizerState(&raster, &solid), L"Rasterizer failed");
            raster.FillMode = D3D11_FILL_WIREFRAME;
            check(device->CreateRasterizerState(&raster, &wire), L"Wire rasterizer failed");
            D3D11_SAMPLER_DESC sd{};
            sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            sd.MaxLOD = D3D11_FLOAT32_MAX;
            check(device->CreateSamplerState(&sd, &sampler), L"Sampler failed");
            D3D11_BLEND_DESC bd{};
            bd.RenderTarget[0].BlendEnable = TRUE;
            bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
            bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
            bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
            bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
            bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
            bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
            bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            check(device->CreateBlendState(&bd, &blend), L"Blend state failed");
            check(
                device->CreatePixelShader(visibility_ps, sizeof(visibility_ps), nullptr, &visibility_shader),
                L"Visibility shader failed");
            mesh_dirty = true;
            for (auto &layer : translucent)
                layer.dirty = true;
        }
        catch (...)
        {
            reset();
            throw;
        }
    }
    void initialize()
    {
        device_resources();
        RECT r{};
        GetClientRect(hwnd, &r);
        width = std::max(1L, r.right);
        height = std::max(1L, r.bottom);
        ComPtr<IDXGIDevice> dxgi;
        check(device.As(&dxgi), L"DXGI device failed");
        ComPtr<IDXGIAdapter> adapter;
        check(dxgi->GetAdapter(&adapter), L"Adapter failed");
        ComPtr<IDXGIFactory2> factory;
        check(adapter->GetParent(IID_PPV_ARGS(&factory)), L"DXGI factory failed");
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = width;
        desc.Height = height;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        check(factory->CreateSwapChainForHwnd(device.Get(), hwnd, &desc, nullptr, nullptr, &swap),
              L"Swap chain failed");
        factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
        check(context->d2d->CreateDevice(dxgi.Get(), &d2d_device), L"Direct2D shared device failed");
        check(d2d_device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &d2d_context),
              L"Direct2D device context failed");
        targets();
    }
    void prepare_mesh()
    {
        if (!mesh_dirty)
            return;
        ComPtr<ID3D11Buffer> nextVertices, nextIndices;
        if (!vertices.empty() && !indices.empty())
        {
            D3D11_BUFFER_DESC desc{};
            desc.ByteWidth = UINT(vertices.size() * sizeof(ag_vertex));
            desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            D3D11_SUBRESOURCE_DATA data{vertices.data(), 0, 0};
            check(device->CreateBuffer(&desc, &data, &nextVertices), L"Vertex buffer failed");
            desc.ByteWidth = UINT(indices.size() * sizeof(uint32_t));
            desc.BindFlags = D3D11_BIND_INDEX_BUFFER;
            data.pSysMem = indices.data();
            check(device->CreateBuffer(&desc, &data, &nextIndices), L"Index buffer failed");
        }
        vertex_buffer = std::move(nextVertices);
        index_buffer = std::move(nextIndices);
        mesh_dirty = false;
    }
    void visibility_targets(UINT w, UINT h)
    {
        if (visibility_texture && visibility_width == w && visibility_height == h)
            return;
        // Commit the complete replacement only after every allocation succeeds.
        // An allocation failure leaves the previous cache and scene intact.
        ComPtr<ID3D11Texture2D> texture, staging, depthTexture;
        ComPtr<ID3D11RenderTargetView> view;
        ComPtr<ID3D11DepthStencilView> depthView;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = w;
        desc.Height = h;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R32_UINT;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        check(device->CreateTexture2D(&desc, nullptr, &texture), L"Visibility ID texture failed");
        check(device->CreateRenderTargetView(texture.Get(), nullptr, &view), L"Visibility ID target failed");
        desc.BindFlags = 0;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        check(device->CreateTexture2D(&desc, nullptr, &staging), L"Visibility staging texture failed");
        desc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.CPUAccessFlags = 0;
        check(device->CreateTexture2D(&desc, nullptr, &depthTexture), L"Visibility depth texture failed");
        check(device->CreateDepthStencilView(depthTexture.Get(), nullptr, &depthView),
              L"Visibility depth target failed");
        visibility_texture = std::move(texture);
        visibility_staging = std::move(staging);
        visibility_view = std::move(view);
        visibility_depth = std::move(depthView);
        visibility_width = w;
        visibility_height = h;
    }
    void read_triangle_ids(UINT w, UINT h, uint32_t *output)
    {
        device_resources();
        prepare_mesh();
        visibility_targets(w, h);
        SceneConstants cb{};
        XMStoreFloat4x4(&cb.matrix, view_matrix() * projection_matrix(float(w) / h));
        immediate->ClearState();
        struct ClearBindings
        {
            ID3D11DeviceContext *context;
            ~ClearBindings()
            {
                context->ClearState();
            }
        } clearBindings{immediate.Get()};
        const float zero[4]{};
        immediate->ClearRenderTargetView(visibility_view.Get(), zero);
        immediate->ClearDepthStencilView(visibility_depth.Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1,
                                         0);
        immediate->OMSetRenderTargets(1, visibility_view.GetAddressOf(), visibility_depth.Get());
        immediate->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        immediate->OMSetDepthStencilState(nullptr, 0);
        const D3D11_VIEWPORT viewport{0, 0, float(w), float(h), 0, 1};
        immediate->RSSetViewports(1, &viewport);
        immediate->RSSetState(wireframe ? wire.Get() : solid.Get());
        if (vertex_buffer)
        {
            immediate->UpdateSubresource(constants.Get(), 0, nullptr, &cb, 0, 0);
            immediate->VSSetConstantBuffers(0, 1, constants.GetAddressOf());
            UINT stride = sizeof(ag_vertex), offset = 0;
            immediate->IASetVertexBuffers(0, 1, vertex_buffer.GetAddressOf(), &stride, &offset);
            immediate->IASetIndexBuffer(index_buffer.Get(), DXGI_FORMAT_R32_UINT, 0);
            immediate->IASetInputLayout(layout.Get());
            immediate->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            immediate->VSSetShader(vertex_shader.Get(), nullptr, 0);
            immediate->PSSetShader(visibility_shader.Get(), nullptr, 0);
            immediate->DrawIndexed(UINT(indices.size()), 0, 0);
        }
        immediate->OMSetRenderTargets(0, nullptr, nullptr);
        immediate->CopyResource(visibility_staging.Get(), visibility_texture.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(immediate->Map(visibility_staging.Get(), 0, D3D11_MAP_READ, 0, &mapped),
              L"Visibility synchronous readback failed");
        struct Unmap
        {
            ID3D11DeviceContext *context;
            ID3D11Resource *resource;
            ~Unmap()
            {
                context->Unmap(resource, 0);
            }
        } unmap{immediate.Get(), visibility_staging.Get()};
        const size_t rowBytes = size_t(w) * sizeof(uint32_t);
        require(mapped.RowPitch >= rowBytes, L"Invalid visibility row pitch", E_FAIL);
        // No fallible operations remain once output copying starts. D3D may pad
        // staging rows; public rows are always tightly packed, top to bottom.
        if (mapped.RowPitch == rowBytes)
            std::memcpy(output, mapped.pData, rowBytes * h);
        else
            for (UINT y = 0; y < h; ++y)
                std::memcpy(output + size_t(y) * w,
                            static_cast<const BYTE *>(mapped.pData) + size_t(y) * mapped.RowPitch, rowBytes);
    }
    void paint() override
    {
        try
        {
            paint_frame();
        }
        catch (...)
        {
            // A partially created device/target must never be treated as ready
            // on the next paint. CPU snapshots remain available for retry.
            reset();
            throw;
        }
    }
    void paint_frame()
    {
        {
            std::lock_guard lock(mutex);
            notified = false;
        }
        if (!swap)
            initialize();
        if (scene_targets_dirty)
            scene_targets();
        prepare_mesh();
        auto c = context->theme.background;
        for (auto &layer : translucent)
            if (layer.dirty)
            {
                layer.vertex_buffer.Reset();
                layer.index_buffer.Reset();
                if (!layer.vertices.empty() && !layer.indices.empty())
                {
                    D3D11_BUFFER_DESC desc{};
                    desc.ByteWidth = UINT(layer.vertices.size() * sizeof(ag_vertex));
                    desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
                    D3D11_SUBRESOURCE_DATA data{layer.vertices.data(), 0, 0};
                    check(device->CreateBuffer(&desc, &data, &layer.vertex_buffer), L"Water vertices failed");
                    desc.ByteWidth = UINT(layer.indices.size() * sizeof(uint32_t));
                    desc.BindFlags = D3D11_BIND_INDEX_BUFFER;
                    data.pSysMem = layer.indices.data();
                    check(device->CreateBuffer(&desc, &data, &layer.index_buffer), L"Water indices failed");
                }
                layer.dirty = false;
            }
        float clear[] = {c.r, c.g, c.b, c.a};
        immediate->ClearRenderTargetView(scene_view.Get(), clear);
        immediate->ClearDepthStencilView(depth.Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1, 0);
        D3D11_VIEWPORT viewport{0, 0, float(scene_width), float(scene_height), 0, 1};
        immediate->RSSetViewports(1, &viewport);
        immediate->RSSetState(wireframe ? wire.Get() : solid.Get());
        immediate->OMSetRenderTargets(1, scene_view.GetAddressOf(), depth.Get());
        immediate->OMSetBlendState(blend.Get(), nullptr, 0xffffffff);
        auto load = [](ag_vec3 v) { return XMVectorSet(v.x, v.y, v.z, 0); };
        SceneConstants cb{};
        XMStoreFloat4x4(&cb.matrix, view_matrix() * guarded_projection());
        cb.options = {1.f / scene_width, 1.f / scene_height, blur, 0};
        cb.blur_crop = {float(guard.pixels) / scene_width, float(guard.pixels) / scene_height,
                        float(width) / scene_width, float(height) / scene_height};
        const auto &l = lighting;
        const auto direction = XMVector3Normalize(load(l.sun_direction));
        XMStoreFloat4(&cb.sun_direction_enabled, direction);
        cb.sun_direction_enabled.w = float(l.enabled);
        cb.sun = {l.sun_color.r, l.sun_color.g, l.sun_color.b, l.sun_intensity};
        cb.sky = {l.sky_color.r, l.sky_color.g, l.sky_color.b, l.sky_intensity};
        cb.ground = {l.ground_color.r, l.ground_color.g, l.ground_color.b, l.ground_intensity};
        cb.fog = {l.fog_color.r, l.fog_color.g, l.fog_color.b, 0};
        cb.eye_start = {camera.eye.x, camera.eye.y, camera.eye.z, l.fog_start};
        cb.fog_range = {l.fog_end, float(radial_fog.enabled), 0, 0};
        cb.vertex_fog_color = {vertex_fog.fog_color.r, vertex_fog.fog_color.g, vertex_fog.fog_color.b,
                               float(vertex_fog.enabled)};
        cb.radial_origin_range = {radial_fog.origin_x, radial_fog.origin_z, radial_fog.start_radius,
                                  radial_fog.end_radius};
        cb.radial_color = {radial_fog.fog_color.r, radial_fog.fog_color.g, radial_fog.fog_color.b, 0};
        cb.sky_horizon = {sky_settings.horizon_color.r, sky_settings.horizon_color.g,
                          sky_settings.horizon_color.b, 1};
        cb.sky_zenith = {sky_settings.zenith_color.r, sky_settings.zenith_color.g,
                         sky_settings.zenith_color.b, 1};
        const auto forward = XMVector3Normalize(XMVectorSubtract(load(camera.target), load(camera.eye)));
        const auto right = XMVector3Normalize(XMVector3Cross(load(camera.up), forward));
        const auto up = XMVector3Cross(forward, right);
        XMStoreFloat4(&cb.sky_forward, forward);
        cb.sky_forward.w = float(projection_settings.mode);
        XMStoreFloat4(&cb.sky_right, right);
        XMStoreFloat4(&cb.sky_up, up);
        cb.sky_up.w = std::tan(camera.fov_y * .5f);
        cb.sky_right.w = cb.sky_up.w * float(width) / height;
        // Keep the existing perspective/orthographic branches unchanged. Mode2
        // affects sky rays only; water still distinguishes parallel vs eye rays.
        if (frustum.enabled || (guard.pixels && projection_settings.mode == AG_SCENE_PERSPECTIVE))
        {
            cb.sky_forward.w = 2;
            const float left = frustum.enabled ? frustum.left : -cb.sky_right.w;
            const float right_edge = frustum.enabled ? frustum.right : cb.sky_right.w;
            const float bottom = frustum.enabled ? frustum.bottom : -cb.sky_up.w;
            const float top = frustum.enabled ? frustum.top : cb.sky_up.w;
            const float gx = (right_edge - left) * (float(guard.pixels) / width);
            const float gy = (top - bottom) * (float(guard.pixels) / height);
            cb.sky_slopes = {left - gx, right_edge + gx, bottom - gy, top + gy};
        }
        immediate->UpdateSubresource(constants.Get(), 0, nullptr, &cb, 0, 0);
        immediate->VSSetConstantBuffers(0, 1, constants.GetAddressOf());
        immediate->PSSetConstantBuffers(0, 1, constants.GetAddressOf());
        if (sky_settings.enabled)
        {
            // Detached depth ensures background never occludes the mesh.
            immediate->OMSetRenderTargets(1, scene_view.GetAddressOf(), nullptr);
            immediate->RSSetState(solid.Get());
            immediate->IASetInputLayout(nullptr);
            immediate->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            immediate->VSSetShader(quad_shader.Get(), nullptr, 0);
            immediate->PSSetShader(sky_shader.Get(), nullptr, 0);
            immediate->Draw(3, 0);
            immediate->OMSetRenderTargets(1, scene_view.GetAddressOf(), depth.Get());
            immediate->RSSetState(wireframe ? wire.Get() : solid.Get());
        }
        if (vertex_buffer)
        {
            UINT stride = sizeof(ag_vertex), offset = 0;
            immediate->IASetVertexBuffers(0, 1, vertex_buffer.GetAddressOf(), &stride, &offset);
            immediate->IASetIndexBuffer(index_buffer.Get(), DXGI_FORMAT_R32_UINT, 0);
            immediate->IASetInputLayout(layout.Get());
            immediate->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            immediate->VSSetShader(vertex_shader.Get(), nullptr, 0);
            immediate->PSSetShader(pixel_shader.Get(), nullptr, 0);
            immediate->DrawIndexed(UINT(indices.size()), 0, 0);
        }
        immediate->OMSetRenderTargets(1, back_view.GetAddressOf(), nullptr);
        // Slots render in caller-selected order; they read terrain depth without writing it.
        // Optional layer fog reads this mesh's own weights; terrain fog remains independent.
        for (auto &layer : translucent)
            if (layer.settings.enabled && layer.vertex_buffer)
            {
                cb.water_color = {layer.settings.color.r, layer.settings.color.g, layer.settings.color.b,
                                  layer.settings.opacity};
                cb.water_params = {layer.settings.fresnel_strength, 0, 0, 0};
                cb.water_fog = {layer.fog.fog_color.r, layer.fog.fog_color.g, layer.fog.fog_color.b,
                                float(layer.fog.enabled)};
                immediate->UpdateSubresource(constants.Get(), 0, nullptr, &cb, 0, 0);
                immediate->OMSetRenderTargets(1, scene_view.GetAddressOf(), depth.Get());
                immediate->OMSetDepthStencilState(water_depth.Get(), 0);
                immediate->RSSetState(solid.Get());
                UINT stride = sizeof(ag_vertex), offset = 0;
                immediate->IASetVertexBuffers(0, 1, layer.vertex_buffer.GetAddressOf(), &stride, &offset);
                immediate->IASetIndexBuffer(layer.index_buffer.Get(), DXGI_FORMAT_R32_UINT, 0);
                immediate->IASetInputLayout(layout.Get());
                immediate->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                immediate->VSSetShader(vertex_shader.Get(), nullptr, 0);
                immediate->PSSetShader(water_shader.Get(), nullptr, 0);
                immediate->DrawIndexed(UINT(layer.indices.size()), 0, 0);
                immediate->OMSetDepthStencilState(nullptr, 0);
                immediate->OMSetRenderTargets(1, back_view.GetAddressOf(), nullptr);
            }
        immediate->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        viewport.Width = float(width);
        viewport.Height = float(height);
        immediate->RSSetViewports(1, &viewport);
        immediate->RSSetState(solid.Get());
        immediate->IASetInputLayout(nullptr);
        immediate->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        immediate->VSSetShader(quad_shader.Get(), nullptr, 0);
        immediate->PSSetShader(blur_shader.Get(), nullptr, 0);
        immediate->PSSetSamplers(0, 1, sampler.GetAddressOf());
        immediate->PSSetShaderResources(0, 1, scene_srv.GetAddressOf());
        immediate->Draw(3, 0);
        ID3D11ShaderResourceView *none{};
        immediate->PSSetShaderResources(0, 1, &none);
        immediate->OMSetRenderTargets(0, nullptr, nullptr);
        if (overlay_dirty)
        {
            painter.prepare(d2d_context.Get(), overlay);
            overlay_dirty = false;
        }
        d2d_context->BeginDraw();
        painter.draw(d2d_context.Get(), overlay);
        HRESULT hr = d2d_context->EndDraw();
        check(hr, L"3D overlay failed");
        if (!capture_path.empty())
        {
            ComPtr<ID3D11Texture2D> back, staging;
            check(swap->GetBuffer(0, IID_PPV_ARGS(&back)), L"Capture buffer failed");
            D3D11_TEXTURE2D_DESC desc{};
            back->GetDesc(&desc);
            desc.Usage = D3D11_USAGE_STAGING;
            desc.BindFlags = 0;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            desc.MiscFlags = 0;
            check(device->CreateTexture2D(&desc, nullptr, &staging), L"Capture staging failed");
            immediate->CopyResource(staging.Get(), back.Get());
            D3D11_MAPPED_SUBRESOURCE mapped{};
            check(immediate->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped), L"Capture map failed");
            try
            {
                save_pixels(context, capture_path.c_str(), width, height, mapped.RowPitch,
                            static_cast<const BYTE *>(mapped.pData), float(dpi(hwnd)));
            }
            catch (...)
            {
                immediate->Unmap(staging.Get(), 0);
                capture_path.clear();
                throw;
            }
            immediate->Unmap(staging.Get(), 0);
            capture_path.clear();
        }
        hr = swap->Present(1, 0);
        check(hr, L"Present failed");
    }
    void resize() override
    {
        try
        {
            resize_targets();
        }
        catch (...)
        {
            reset();
            throw;
        }
    }
    void resize_targets()
    {
        if (!swap)
            return;
        RECT r{};
        GetClientRect(hwnd, &r);
        if (!r.right || !r.bottom)
            return;
        width = r.right;
        height = r.bottom;
        immediate->ClearState();
        painter.reset();
        d2d_context->SetTarget(nullptr);
        d2d_target.Reset();
        back_view.Reset();
        scene_view.Reset();
        scene_srv.Reset();
        depth.Reset();
        scene_targets_dirty = true;
        check(swap->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0), L"3D resize failed");
        targets();
    }
    void reset() override
    {
        painter.reset();
        if (d2d_context)
            d2d_context->SetTarget(nullptr);
        d2d_target.Reset();
        d2d_context.Reset();
        d2d_device.Reset();
        if (immediate)
            immediate->ClearState();
        back_view.Reset();
        scene_view.Reset();
        scene_srv.Reset();
        depth.Reset();
        vertex_buffer.Reset();
        index_buffer.Reset();
        constants.Reset();
        layout.Reset();
        vertex_shader.Reset();
        pixel_shader.Reset();
        quad_shader.Reset();
        blur_shader.Reset();
        sky_shader.Reset();
        visibility_shader.Reset();
        visibility_view.Reset();
        visibility_depth.Reset();
        visibility_texture.Reset();
        visibility_staging.Reset();
        visibility_width = visibility_height = 0;
        water_shader.Reset();
        water_depth.Reset();
        for (auto &layer : translucent)
        {
            layer.vertex_buffer.Reset();
            layer.index_buffer.Reset();
            layer.dirty = true;
        }
        solid.Reset();
        wire.Reset();
        sampler.Reset();
        blend.Reset();
        swap.Reset();
        // A healthy flip chain can remain deferred after Release. Force its
        // retirement before a future chain is attached to this same HWND.
        if (immediate) immediate->Flush();
        immediate.Reset();
        device.Reset();
        mesh_dirty = overlay_dirty = scene_targets_dirty = true;
        ++metrics.device_recreations;
    }
};
} // namespace ag
using namespace ag;
ag_result ag_scene_read_triangle_ids(ag_handle h, uint32_t width, uint32_t height, uint32_t *output,
                                     uint32_t capacity)
{
    return api(
        [&]
        {
            auto p = get<Scene>(h, Kind::Scene);
            p->ui();
            const uint64_t count = uint64_t(width) * height;
            require(width && height && width <= AG_SCENE_VISIBILITY_MAX_DIMENSION &&
                        height <= AG_SCENE_VISIBILITY_MAX_DIMENSION &&
                        count <= AG_SCENE_VISIBILITY_MAX_PIXELS && output && capacity >= count,
                    L"Invalid visibility dimensions/output capacity");
            try
            {
                p->read_triangle_ids(width, height, output);
            }
            catch (...)
            {
                if (p->device && FAILED(p->device->GetDeviceRemovedReason()))
                    p->reset();
                throw;
            }
        });
}
ag_result ag_scene_projection_get(ag_handle h, ag_scene_projection_options *options)
{
    return api(
        [&]
        {
            auto p = get<Scene>(h, Kind::Scene);
            p->ui();
            require(options, L"Null projection descriptor");
            *options = p->projection_settings;
        });
}
ag_result ag_scene_guard_get(ag_handle h, ag_scene_guard_options *options)
{
    return api(
        [&]
        {
            auto p = get<Scene>(h, Kind::Scene);
            p->ui();
            require(options, L"Null guard descriptor");
            *options = p->guard;
        });
}
ag_result ag_scene_guard_set(ag_handle h, const ag_scene_guard_options *options)
{
    return api(
        [&]
        {
            auto p = get<Scene>(h, Kind::Scene);
            p->ui();
            require(options && options->size == sizeof(*options) && options->pixels <= 64 &&
                        !options->reserved[0] && !options->reserved[1],
                    L"Invalid scene guard descriptor");
            if (p->guard.pixels == options->pixels)
                return;
            p->guard = *options;
            p->scene_targets_dirty = true;
            std::lock_guard lock(p->mutex);
            p->schedule_locked();
        });
}
ag_result ag_scene_frustum_get(ag_handle h, ag_scene_frustum_options *options)
{
    return api(
        [&]
        {
            auto p = get<Scene>(h, Kind::Scene);
            p->ui();
            require(options, L"Null frustum descriptor");
            *options = p->frustum;
        });
}
ag_result ag_scene_frustum_set(ag_handle h, const ag_scene_frustum_options *options)
{
    return api(
        [&]
        {
            auto p = get<Scene>(h, Kind::Scene);
            p->ui();
            require(options && options->size == sizeof(*options) && options->enabled <= 1,
                    L"Invalid frustum descriptor");
            for (auto edge : {options->left, options->right, options->bottom, options->top})
                require(finite(edge) && std::abs(edge) <= 1e6f, L"Invalid frustum edge");
            require(double(options->right) - options->left >= 1e-6 &&
                        double(options->top) - options->bottom >= 1e-6,
                    L"Unordered or too narrow frustum");
            if (options->enabled)
            {
                require(p->projection_settings.mode == AG_SCENE_PERSPECTIVE,
                        L"Disable orthographic projection before enabling a frustum");
                (void)frustum_matrix(*options, p->camera);
            }
            p->frustum = *options;
            std::lock_guard lock(p->mutex);
            p->schedule_locked();
        });
}
ag_result ag_scene_projection_set(ag_handle h, const ag_scene_projection_options *options)
{
    return api(
        [&]
        {
            auto p = get<Scene>(h, Kind::Scene);
            p->ui();
            require(options && options->size == sizeof(*options) && options->mode <= AG_SCENE_ORTHOGRAPHIC &&
                        options->reserved == 0 && finite(options->vertical_span) &&
                        options->vertical_span >= 1e-6f && options->vertical_span <= 1e12f,
                    L"Invalid projection descriptor");
            if (options->mode == AG_SCENE_ORTHOGRAPHIC)
            {
                require(!p->frustum.enabled,
                        L"Disable the perspective frustum before selecting orthographic");
                const float range = 1.f / (p->camera.far_z - p->camera.near_z);
                require(finite(range) && finite(p->camera.near_z * range),
                        L"Unrepresentable orthographic clip range");
            }
            p->projection_settings = *options;
            std::lock_guard lock(p->mutex);
            p->schedule_locked();
        });
}
ag_result ag_scene_project(ag_handle h, const ag_vec3 *points, uint32_t count,
                           ag_scene_projected_point *output)
{
    return api(
        [&]
        {
            auto p = get<Scene>(h, Kind::Scene);
            p->ui();
            require(count <= 65536 && (!count || (points && output)), L"Invalid projection buffers");
            if (!count)
                return;
            const auto begin = reinterpret_cast<uintptr_t>(points), out = reinterpret_cast<uintptr_t>(output);
            const auto bytes = size_t(count) * sizeof(*points), outBytes = size_t(count) * sizeof(*output);
            require(begin <= UINTPTR_MAX - bytes && out <= UINTPTR_MAX - outBytes &&
                        (begin + bytes <= out || out + outBytes <= begin),
                    L"Projection buffers overlap");
            for (uint32_t i = 0; i < count; ++i)
                require(finite(points[i].x) && finite(points[i].y) && finite(points[i].z),
                        L"Nonfinite projection point");
            RECT rect{};
            require(GetClientRect(p->hwnd, &rect) && rect.right > 0 && rect.bottom > 0,
                    L"Projection requires a nonzero client area", E_FAIL);
            const auto view = p->view_matrix();
            const auto transform = view * p->projection_matrix(float(rect.right) / rect.bottom);
            require(!XMMatrixIsNaN(view) && !XMMatrixIsInfinite(view) && !XMMatrixIsNaN(transform) &&
                        !XMMatrixIsInfinite(transform),
                    L"Nonfinite projection transform");
            const float scale = 96.f / dpi(p->hwnd);
            const float halfWidth = rect.right * scale * .5f, halfHeight = rect.bottom * scale * .5f;
            // All potentially failing validation precedes writes. No snapshot allocation:
            // caller owns the disjoint output span for this synchronous UI-thread call.
            for (uint32_t i = 0; i < count; ++i)
            {
                const auto world = XMVectorSet(points[i].x, points[i].y, points[i].z, 1);
                const auto clip = XMVector4Transform(world, transform);
                const float depth = XMVectorGetZ(XMVector4Transform(world, view));
                ag_scene_projected_point result{0, 0, finite(depth) ? depth : 0, 0};
                if (finite(depth) && depth >= p->camera.near_z && depth <= p->camera.far_z)
                    result.flags |= AG_SCENE_PROJECT_IN_DEPTH;
                const float w = XMVectorGetW(clip);
                if (finite(w) && w != 0)
                {
                    const float x = XMVectorGetX(clip) / w, y = XMVectorGetY(clip) / w;
                    const float sx = (1 + x) * halfWidth, sy = (1 - y) * halfHeight;
                    if (finite(depth) && finite(sx) && finite(sy))
                    {
                        result.x = sx;
                        result.y = sy;
                        result.flags |= AG_SCENE_PROJECT_VALID;
                        if ((result.flags & AG_SCENE_PROJECT_IN_DEPTH) && x >= -1 && x <= 1 && y >= -1 &&
                            y <= 1)
                            result.flags |= AG_SCENE_PROJECT_VISIBLE;
                    }
                }
                output[i] = result;
            }
        });
}
ag_result ag_scene_translucent_fog_get(ag_handle h, uint32_t layer, ag_scene_translucent_fog_options *options)
{
    return api(
        [&]
        {
            auto p = get<Scene>(h, Kind::Scene);
            p->ui();
            require(layer < p->translucent.size() && options, L"Invalid translucent fog getter");
            *options = p->translucent[layer].fog;
        });
}
ag_result ag_scene_translucent_fog_set(ag_handle h, uint32_t layer,
                                       const ag_scene_translucent_fog_options *options)
{
    return api(
        [&]
        {
            auto p = get<Scene>(h, Kind::Scene);
            p->ui();
            require(layer < p->translucent.size() && options && options->size == sizeof(*options) &&
                        options->enabled <= 1,
                    L"Invalid translucent fog descriptor");
            for (auto value :
                 {options->fog_color.r, options->fog_color.g, options->fog_color.b, options->fog_color.a})
                require(finite(value) && value >= 0 && value <= 1, L"Invalid translucent fog color");
            auto &slot = p->translucent[layer];
            // Enabling establishes the weight invariant once. While enabled, mesh
            // submission maintains it; changing only color needs no repeated scan.
            if (options->enabled && !slot.fog.enabled)
                for (const auto &vertex : slot.vertices)
                    require(vertex.color.a >= 0 && vertex.color.a <= 1,
                            L"Existing translucent fog weight outside [0,1]");
            slot.fog = *options;
            std::lock_guard lock(p->mutex);
            p->schedule_locked();
        });
}
ag_result ag_scene_translucent_get(ag_handle h, uint32_t layer, ag_scene_translucent_options *options)
{
    return api(
        [&]
        {
            auto p = get<Scene>(h, Kind::Scene);
            p->ui();
            require(layer < p->translucent.size(), L"Invalid translucent layer");
            auto &slot = p->translucent[layer];
            require(options, L"Null water options");
            *options = slot.settings;
        });
}
ag_result ag_scene_translucent_set(ag_handle h, uint32_t layer, const ag_scene_translucent_options *options)
{
    return api(
        [&]
        {
            auto p = get<Scene>(h, Kind::Scene);
            p->ui();
            require(layer < p->translucent.size(), L"Invalid translucent layer");
            auto &slot = p->translucent[layer];
            require(options && options->size == sizeof(*options) && options->enabled <= 1,
                    L"Invalid water descriptor");
            for (auto v : {options->opacity, options->fresnel_strength, options->color.r, options->color.g,
                           options->color.b, options->color.a})
                require(finite(v) && v >= 0 && v <= 1, L"Invalid water value");
            slot.settings = *options;
            std::lock_guard lock(p->mutex);
            p->schedule_locked();
        });
}
ag_result ag_scene_translucent_mesh(ag_handle h, uint32_t layer, const ag_vertex *v, uint32_t n,
                                    const uint32_t *indices, uint32_t count)
{
    return api(
        [&]
        {
            auto p = get<Scene>(h, Kind::Scene);
            p->ui();
            require(layer < p->translucent.size(), L"Invalid translucent layer");
            auto &slot = p->translucent[layer];
            require(n <= 262144 && count <= 786432 && count % 3 == 0 && (!n || v) && (!count || indices),
                    L"Invalid water mesh size");
            for (uint32_t i = 0; i < n; ++i)
            {
                const auto &a = v[i];
                for (auto value : {a.position.x, a.position.y, a.position.z, a.normal.x, a.normal.y,
                                   a.normal.z, a.color.r, a.color.g, a.color.b, a.color.a})
                    require(finite(value), L"Nonfinite water vertex");
                if (slot.fog.enabled)
                    require(a.color.a >= 0 && a.color.a <= 1, L"Translucent fog weight outside [0,1]");
            }
            for (uint32_t i = 0; i < count; ++i)
                require(indices[i] < n, L"Water index out of range");
            if (n)
                slot.pending_vertices.assign(v, v + n);
            else
                slot.pending_vertices.clear();
            if (count)
                slot.pending_indices.assign(indices, indices + count);
            else
                slot.pending_indices.clear();
            slot.vertices.swap(slot.pending_vertices);
            slot.indices.swap(slot.pending_indices);
            slot.dirty = true;
            std::lock_guard lock(p->mutex);
            p->schedule_locked();
        });
}
ag_result ag_scene_translucent_clear(ag_handle h, uint32_t layer)
{
    return ag_scene_translucent_mesh(h, layer, nullptr, 0, nullptr, 0);
}
ag_result ag_scene_water_get(ag_handle h, ag_scene_water_options *options)
{
    return ag_scene_translucent_get(h, 0, options);
}
ag_result ag_scene_water_set(ag_handle h, const ag_scene_water_options *options)
{
    return ag_scene_translucent_set(h, 0, options);
}
ag_result ag_scene_water_mesh(ag_handle h, const ag_vertex *v, uint32_t n, const uint32_t *indices,
                              uint32_t count)
{
    return ag_scene_translucent_mesh(h, 0, v, n, indices, count);
}
ag_result ag_scene_water_clear(ag_handle h)
{
    return ag_scene_translucent_clear(h, 0);
}
ag_result ag_scene_vertex_fog_get(ag_handle h, ag_scene_vertex_fog_options *options)
{
    return api(
        [&]
        {
            auto p = get<Scene>(h, Kind::Scene);
            p->ui();
            require(options, L"Null vertex fog options");
            *options = p->vertex_fog;
        });
}
ag_result ag_scene_vertex_fog_set(ag_handle h, const ag_scene_vertex_fog_options *options)
{
    return api(
        [&]
        {
            auto p = get<Scene>(h, Kind::Scene);
            p->ui();
            require(options && options->size == sizeof(*options) && options->enabled <= 1,
                    L"Invalid vertex fog descriptor");
            for (auto c :
                 {options->fog_color.r, options->fog_color.g, options->fog_color.b, options->fog_color.a})
                require(finite(c) && c >= 0 && c <= 1, L"Invalid vertex fog color");
            if (options->enabled)
                for (const auto &v : p->vertices)
                    require(v.color.a >= 0 && v.color.a <= 1, L"Vertex fog weight outside [0,1]");
            p->vertex_fog = *options;
            std::lock_guard lock(p->mutex);
            p->schedule_locked();
        });
}
ag_result ag_scene_sky_get(ag_handle h, ag_scene_sky_options *options)
{
    return api(
        [&]
        {
            auto p = get<Scene>(h, Kind::Scene);
            p->ui();
            require(options, L"Null sky options");
            *options = p->sky_settings;
        });
}
ag_result ag_scene_sky_set(ag_handle h, const ag_scene_sky_options *options)
{
    return api(
        [&]
        {
            auto p = get<Scene>(h, Kind::Scene);
            p->ui();
            require(options && options->size == sizeof(*options) && options->enabled <= 1,
                    L"Invalid sky descriptor");
            for (auto color : {options->horizon_color, options->zenith_color})
                for (auto c : {color.r, color.g, color.b, color.a})
                    require(finite(c) && c >= 0 && c <= 1, L"Invalid sky color");
            p->sky_settings = *options;
            std::lock_guard lock(p->mutex);
            p->schedule_locked();
        });
}
ag_result ag_scene_radial_fog_get(ag_handle h, ag_scene_radial_fog_options *options)
{
    return api(
        [&]
        {
            auto p = get<Scene>(h, Kind::Scene);
            p->ui();
            require(options, L"Null radial fog options");
            *options = p->radial_fog;
        });
}
ag_result ag_scene_radial_fog_set(ag_handle h, const ag_scene_radial_fog_options *options)
{
    return api(
        [&]
        {
            auto p = get<Scene>(h, Kind::Scene);
            p->ui();
            require(options && options->size == sizeof(*options) && options->enabled <= 1,
                    L"Invalid radial fog descriptor");
            const auto &f = *options;
            require(finite(f.origin_x) && finite(f.origin_z) && std::abs(f.origin_x) <= 1e12f &&
                        std::abs(f.origin_z) <= 1e12f,
                    L"Invalid radial fog origin");
            require(finite(f.start_radius) && finite(f.end_radius) && f.start_radius >= 0 &&
                        f.end_radius <= 1e12f && f.end_radius - f.start_radius >= 1e-6f,
                    L"Invalid radial fog interval");
            for (auto c : {f.fog_color.r, f.fog_color.g, f.fog_color.b, f.fog_color.a})
                require(finite(c) && c >= 0 && c <= 1, L"Invalid radial fog color");
            p->radial_fog = f;
            std::lock_guard lock(p->mutex);
            p->schedule_locked();
        });
}
ag_result ag_scene_lighting_defaults(ag_scene_lighting_options *options)
{
    return api(
        [&]
        {
            require(options, L"Null lighting options");
            *options = default_lighting();
        });
}
ag_result ag_scene_lighting_get(ag_handle h, ag_scene_lighting_options *options)
{
    return api(
        [&]
        {
            auto p = get<Scene>(h, Kind::Scene);
            p->ui();
            require(options, L"Null lighting options");
            *options = p->lighting;
        });
}
ag_result ag_scene_lighting_set(ag_handle h, const ag_scene_lighting_options *options)
{
    return api(
        [&]
        {
            auto p = get<Scene>(h, Kind::Scene);
            p->ui();
            require(options && options->size == sizeof(*options) && options->enabled <= 1,
                    L"Invalid lighting descriptor");
            const auto &l = *options;
            auto range = [](float v, float high) { return finite(v) && v >= 0 && v <= high; };
            for (auto c : {l.sun_color, l.sky_color, l.ground_color, l.fog_color})
                require(range(c.r, 1) && range(c.g, 1) && range(c.b, 1) && range(c.a, 1),
                        L"Invalid lighting color");
            require(range(l.sun_intensity, 16) && range(l.sky_intensity, 16) && range(l.ground_intensity, 16),
                    L"Invalid lighting intensity");
            double length{};
            for (auto v : {l.sun_direction.x, l.sun_direction.y, l.sun_direction.z})
            {
                require(finite(v) && std::abs(v) <= 1e6f, L"Invalid sun direction");
                length += double(v) * v;
            }
            require(length > 1e-12 && range(l.fog_start, 1e12f) && range(l.fog_end, 1e12f) &&
                        l.fog_end - l.fog_start >= 1e-6f,
                    L"Invalid sun direction or fog interval");
            p->lighting = l;
            std::lock_guard lock(p->mutex);
            p->schedule_locked();
        });
}
ag_result ag_scene_create(ag_handle c, void *parent, ag_rect r, uint32_t warp, ag_handle *out)
{
    return api(
        [&]
        {
            output(out);
            auto ctx = get<Context>(c, Kind::Context);
            ctx->ui();
            auto p = std::make_unique<Scene>(ctx, warp != 0);
            p->create(static_cast<HWND>(parent), r);
            *out = p.release();
        });
}
ag_result ag_scene_mesh(ag_handle h, const ag_vertex *v, uint32_t n, const uint32_t *indices, uint32_t count)
{
    return api(
        [&]
        {
            auto p = get<Scene>(h, Kind::Scene);
            p->ui();
            require(n <= 1048576 && count <= 3145728 && count % 3 == 0 && (!n || v) && (!count || indices),
                    L"Invalid mesh size");
            for (uint32_t i = 0; i < n; ++i)
            {
                auto &a = v[i];
                require(finite(a.position.x) && finite(a.position.y) && finite(a.position.z) &&
                            finite(a.normal.x) && finite(a.normal.y) && finite(a.normal.z) &&
                            finite(a.color.r) && finite(a.color.g) && finite(a.color.b) && finite(a.color.a),
                        L"Nonfinite mesh vertex");
                require(!p->vertex_fog.enabled || (a.color.a >= 0 && a.color.a <= 1),
                        L"Vertex fog weight outside [0,1]");
            }
            for (uint32_t i = 0; i < count; ++i)
                require(indices[i] < n, L"Mesh index out of range");
            if (n)
                p->pending_vertices.assign(v, v + n);
            else
                p->pending_vertices.clear();
            if (count)
                p->pending_indices.assign(indices, indices + count);
            else
                p->pending_indices.clear();
            p->vertices.swap(p->pending_vertices);
            p->indices.swap(p->pending_indices);
            p->mesh_dirty = true;
            std::lock_guard lock(p->mutex);
            p->schedule_locked();
        });
}
ag_result ag_scene_camera(ag_handle h, const ag_camera *c)
{
    return api(
        [&]
        {
            auto p = get<Scene>(h, Kind::Scene);
            p->ui();
            require(c, L"Null camera");
            auto v = [](ag_vec3 a) { return DirectX::XMVectorSet(a.x, a.y, a.z, 0); };
            for (auto a : {c->eye, c->target, c->up})
                require(finite(a.x) && finite(a.y) && finite(a.z), L"Nonfinite camera");
            auto direction = DirectX::XMVectorSubtract(v(c->target), v(c->eye));
            require(DirectX::XMVectorGetX(
                        DirectX::XMVector3LengthSq(DirectX::XMVector3Cross(direction, v(c->up)))) > 1e-10f &&
                        c->fov_y > 0 && c->fov_y < 3.14f && c->near_z > 0 && c->far_z > c->near_z &&
                        finite(c->far_z),
                    L"Degenerate camera");
            if (p->projection_settings.mode == AG_SCENE_ORTHOGRAPHIC)
            {
                const float range = 1.f / (c->far_z - c->near_z);
                require(finite(range) && finite(c->near_z * range),
                        L"Unrepresentable orthographic clip range");
            }
            if (p->frustum.enabled)
                (void)frustum_matrix(p->frustum, *c);
            p->camera = *c;
            std::lock_guard lock(p->mutex);
            p->schedule_locked();
        });
}
ag_result ag_scene_options(ag_handle h, float blur, uint32_t wire)
{
    return api(
        [&]
        {
            auto p = get<Scene>(h, Kind::Scene);
            p->ui();
            require(finite(blur) && blur >= 0 && blur <= 64, L"Invalid blur radius");
            p->blur = blur;
            p->wireframe = wire != 0;
            std::lock_guard lock(p->mutex);
            p->schedule_locked();
        });
}
ag_result ag_scene_overlay(ag_handle h, const ag_draw *c, uint32_t n, const ag_point *points, uint32_t count)
{
    return api(
        [&]
        {
            auto p = get<Scene>(h, Kind::Scene);
            p->ui();
            validate_snapshot(c, n, points, count);
            if (n)
                p->pending_overlay.commands.assign(c, c + n);
            else
                p->pending_overlay.commands.clear();
            if (count)
                p->pending_overlay.points.assign(points, points + count);
            else
                p->pending_overlay.points.clear();
            std::swap(p->overlay, p->pending_overlay);
            p->overlay_dirty = true;
            std::lock_guard lock(p->mutex);
            p->schedule_locked();
        });
}
ag_result ag_scene_export_png(ag_handle h, const wchar_t *file)
{
    return api(
        [&]
        {
            auto p = get<Scene>(h, Kind::Scene);
            p->ui();
            require(file && *file, L"Missing capture filename");
            p->capture_path = file;
            try
            {
                p->paint();
                p->record_paint(S_OK);
                require(p->capture_path.empty(), L"Device reset interrupted capture", E_FAIL);
            }
            catch (const Failure &e)
            {
                p->capture_path.clear();
                p->record_paint(e.hr);
                throw;
            }
            catch (...)
            {
                p->capture_path.clear();
                throw;
            }
        });
}
