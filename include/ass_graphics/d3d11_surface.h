#pragma once
#include "ass_graphics.h"
#ifdef __cplusplus
extern "C"
{
#endif
    /* Native D3D11 interop, additive ABI1. All calls and borrowed interface use are
       confined to the Context UI thread. No implicit draw, Present, timer, shader
       compilation, file hashing, GPU timing query or readback occurs in this lane. */
    typedef struct ag_d3d11_adapter_id
    {
        uint32_t low;
        int32_t high;
    } ag_d3d11_adapter_id;
    typedef struct ag_pixel_rect
    {
        int32_t left, top, right, bottom;
    } ag_pixel_rect;
    typedef struct ag_d3d11_monitor
    {
        uint32_t size, version;
        void *monitor; /* borrowed HMONITOR, invalidated by topology changes */
        ag_d3d11_adapter_id adapter;
        ag_pixel_rect desktop, work;
        uint32_t primary, reserved;
        wchar_t device[32];
    } ag_d3d11_monitor;
    typedef void(__cdecl *ag_d3d11_monitor_fn)(void *user, const ag_d3d11_monitor *monitor);
    /* Enumerates active monitors in physical desktop pixels, preserving negative
       origins/offsets. Callback data is borrowed for that call only. Empty topology
       is allowed. No application window or simulator/controller state is changed. */
    AG_API ag_result ag_d3d11_monitors(ag_handle context, ag_d3d11_monitor_fn callback, void *user);
    enum ag_d3d11_driver
    {
        AG_D3D11_ADAPTER = 0,
        AG_D3D11_WARP = 1
    };
    typedef struct ag_d3d11_device_desc
    {
        uint32_t size, version;
        ag_d3d11_adapter_id adapter;
        uint32_t driver, reserved; /* WARP requires zero adapter; no hardware fallback */
    } ag_d3d11_device_desc;
    /* A Context pools one device/immediate context per selected adapter (or WARP).
       Domain shaders/buffers remain caller-owned: create one pipeline/resource bucket
       per device_id/generation and reuse it across every attached view on that adapter.
       No resources are silently duplicated per surface or copied between adapters. */
    AG_API ag_result ag_d3d11_device_create(ag_handle context, const ag_d3d11_device_desc *desc,
                                            ag_handle *out);
    AG_API ag_result ag_d3d11_device_for_monitor(ag_handle context, void *monitor, ag_handle *out);
    typedef struct ag_d3d11_native_device
    {
        uint32_t size, version;
        void *device, *immediate; /* borrowed ID3D11Device/ID3D11DeviceContext */
        uint64_t device_id, generation, creations;
        ag_d3d11_adapter_id adapter;
        uint32_t feature_level, driver, surface_count, reserved;
    } ag_d3d11_native_device;
    /* Borrowed device/context remain valid until reset or final owner destruction.
       Device resource creation is allowed outside a frame. Issue immediate-context
       commands ONLY inside begin/end. Never Release borrowed interfaces. Caller-owned
       COM references/resources must be retired/rebuilt when generation changes. */
    AG_API ag_result ag_d3d11_device_native(ag_handle device, ag_d3d11_native_device *out);
    /* Invalidates every surface and caller pipeline bucket for this device. Existing
       HWND attachments survive; next native/begin recreates the exact selected device.
       UI thread, no active frame. Never silently selects another adapter/WARP. */
    AG_API ag_result ag_d3d11_device_reset(ag_handle device);
    enum ag_d3d11_swap_mode
    {
        AG_D3D11_RGBA8_DISCARD = 0, /* R8G8B8A8_UNORM, one buffer, windowed DISCARD */
        AG_D3D11_BGRA8_FLIP = 1     /* B8G8R8A8_UNORM, two buffers, FLIP_SEQUENTIAL */
    };
    typedef struct ag_d3d11_surface_desc
    {
        uint32_t size, version, swap_mode, guard_pixels; /* guard 0..64 PHYSICAL pixels/side */
    } ag_d3d11_surface_desc;
    /* Attach one surface to a caller-owned per-monitor-aware HWND on the same thread.
       The library never creates/resizes/styles/destroys that HWND; its client size is
       the exact swap-buffer size. Only internal color/depth targets add the guard.
       Attachments observe resize/topology/destruction, never WM_PAINT-render/Present.
       A hardware surface verifies monitor ownership on attach/move/topology changes;
       a cross-adapter move requires a new correctly selected device/attachment. */
    AG_API ag_result ag_d3d11_surface_create(ag_handle device, void *window,
                                             const ag_d3d11_surface_desc *desc, ag_handle *out);
    typedef struct ag_d3d11_frame
    {
        uint32_t size, version;
        uint64_t device_id, generation, frame_id;
        void *device, *immediate;
        void *scene_target, *scene_depth, *scene_source, *output_target;
        uint32_t width, height, scene_width, scene_height, guard_pixels, swap_mode;
        float texel_size[2], source_rect[4]; /* xy offset, zw extent, normalized UV */
    } ag_d3d11_frame;
    /* Begin returns S_FALSE with frame_id=0 for hidden/minimized/empty clients. On
       S_OK, borrowed ID3D11Device/Context/RTV/DSV/SRV/RTV belong to this frame only;
       do not retain target/resource references after end. No clear/draw occurs: the
       caller preserves its exact vertex layout, matrices, shaders, blending and blur.
       One active frame per pooled device; bind a complete pipeline for every frame.
       Output is visible client size. scene_width/height include guard. source_rect
       crops the guard; expanded camera projection remains the caller's responsibility. */
    AG_API ag_result ag_d3d11_surface_begin(ag_handle surface, ag_d3d11_frame *out);
    /* completed=1 commits a drawable output; 0 cancels it. Token must match begin.
       End clears D3D bindings and releases the frame reservation, without Flush,
       Present or readback. A resize/destruction during the frame yields S_FALSE and
       no presentable frame. A lost device is reported by Present or explicit caller
       D3D operations; reset then rebuild the caller bucket for the new generation. */
    AG_API ag_result ag_d3d11_surface_end(ag_handle surface, uint64_t frame_id, uint32_t completed);
    /* UI thread, no active frame on this adapter. Returns the actual DXGI HRESULT,
       including positive DXGI_STATUS_OCCLUDED. S_FALSE means nothing drawable; it
       makes no Present call. sync_interval=0..4, flags=0. Draw every view first, then
       secondaries Present(0) and one primary Present(1). This is caller group pacing,
       NOT hardware frame lock. No other library path presents these swap chains. */
    AG_API ag_result ag_d3d11_surface_present(ag_handle surface, uint32_t sync_interval);
    typedef struct ag_d3d11_surface_info
    {
        uint32_t size, version;
        void *window, *monitor, *swap_chain; /* swap is borrowed diagnostics ONLY */
        uint64_t device_id, generation, target_generation, frame_id, draws, presents;
        ag_d3d11_adapter_id adapter;
        uint32_t client_width, client_height, buffer_width, buffer_height, scene_width, scene_height;
        uint32_t guard_pixels, swap_mode, format, swap_effect, buffer_count;
        uint32_t frame_active, frame_ready, last_sync_interval;
        int32_t last_result;
        uint32_t reserved;
    } ag_d3d11_surface_info;
    /* Cached identities/counters plus current HWND client size; no GPU readback or
       implicit creation. Never Present/ResizeBuffers/Release through borrowed swap.
       Present count is attempts, not scanout. Client/buffer can differ before the next
       begin resolves a resize; stale output is never presented in that interval. */
    AG_API ag_result ag_d3d11_surface_info_get(ag_handle surface, ag_d3d11_surface_info *out);
    /* Target-only recreation; keeps device generation/caller resources. No active
       frame. A full device reset above invalidates all surfaces and caller buckets. */
    AG_API ag_result ag_d3d11_surface_reset(ag_handle surface);
    /* Explicit synchronous diagnostic: capture completed output before Present
       (discarded buffers are undefined afterward). No draw or Present is performed. */
    AG_API ag_result ag_d3d11_surface_export_png(ag_handle surface, const wchar_t *file);
#ifdef __cplusplus
}
#endif
