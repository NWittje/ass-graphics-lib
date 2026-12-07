#pragma once
#include "graphics.hpp"
#include "d3d11_surface.h"
#include <exception>
#include <vector>
namespace ass::graphics
{
inline std::vector<ag_d3d11_monitor> d3d11_monitors(Context &context)
{
    struct Result
    {
        std::vector<ag_d3d11_monitor> items;
        std::exception_ptr failure;
    } result;
    check(ag_d3d11_monitors(
        context.handle(),
        [](void *raw, const ag_d3d11_monitor *monitor) noexcept
        {
            auto &r = *static_cast<Result *>(raw);
            if (r.failure)
                return;
            try
            {
                r.items.push_back(*monitor);
            }
            catch (...)
            {
                r.failure = std::current_exception();
            }
        },
        &result));
    if (result.failure)
        std::rethrow_exception(result.failure);
    return std::move(result.items);
}
class D3D11Device : public Object
{
  public:
    D3D11Device(Context &context, void *monitor)
    {
        ag_handle h{};
        check(ag_d3d11_device_for_monitor(context.handle(), monitor, &h));
        own(h, &context);
    }
    D3D11Device(Context &context, const ag_d3d11_device_desc &desc)
    {
        ag_handle h{};
        check(ag_d3d11_device_create(context.handle(), &desc, &h));
        own(h, &context);
    }
    static ag_d3d11_device_desc warp_desc()
    {
        return {sizeof(ag_d3d11_device_desc), 1, {}, AG_D3D11_WARP, 0};
    }
    ag_d3d11_native_device native() const
    {
        ag_d3d11_native_device d{sizeof(d), 1};
        check(ag_d3d11_device_native(handle(), &d));
        return d;
    }
    void reset()
    {
        check(ag_d3d11_device_reset(handle()));
    }
};
class D3D11Surface : public Object
{
  public:
    class Frame
    {
        friend class D3D11Surface;
        std::shared_ptr<State> owner_;
        ag_d3d11_frame data_{sizeof(ag_d3d11_frame), 1};
        bool active_{};
        explicit Frame(std::shared_ptr<State> owner) : owner_(std::move(owner))
        {
            auto hr = ag_d3d11_surface_begin(owner_->handle, &data_);
            check(hr);
            active_ = hr == 0;
        }

      public:
        Frame(const Frame &) = delete;
        Frame &operator=(const Frame &) = delete;
        Frame(Frame &&other) noexcept
            : owner_(std::move(other.owner_)), data_(other.data_),
              active_(std::exchange(other.active_, false))
        {
        }
        Frame &operator=(Frame &&other) noexcept
        {
            if (this != &other)
            {
                cancel();
                owner_ = std::move(other.owner_);
                data_ = other.data_;
                active_ = std::exchange(other.active_, false);
            }
            return *this;
        }
        ~Frame()
        {
            cancel();
        }
        explicit operator bool() const noexcept
        {
            return active_;
        }
        const ag_d3d11_frame &native() const noexcept
        {
            return data_;
        }
        // Commit releases borrowed targets and the adapter reservation, not the HWND.
        // Positive HRESULT means the frame was invalidated; no Present follows it.
        bool commit()
        {
            if (!active_)
                return false;
            auto hr = ag_d3d11_surface_end(owner_->handle, data_.frame_id, 1);
            check(hr);
            active_ = false;
            return hr == 0;
        }
        void cancel() noexcept
        {
            if (active_)
            {
                ag_d3d11_surface_end(owner_->handle, data_.frame_id, 0);
                active_ = false;
            }
        }
    };
    D3D11Surface(D3D11Device &device, void *window, uint32_t guard = 16,
                 ag_d3d11_swap_mode mode = AG_D3D11_RGBA8_DISCARD)
    {
        ag_d3d11_surface_desc desc{sizeof(desc), 1, uint32_t(mode), guard};
        ag_handle h{};
        check(ag_d3d11_surface_create(device.handle(), window, &desc, &h));
        own(h, &device);
    }
    Frame begin()
    {
        return Frame(state_);
    }
    ag_result present(uint32_t interval)
    {
        auto hr = ag_d3d11_surface_present(handle(), interval);
        check(hr);
        return hr;
    }
    ag_d3d11_surface_info info() const
    {
        ag_d3d11_surface_info d{sizeof(d), 1};
        check(ag_d3d11_surface_info_get(handle(), &d));
        return d;
    }
    void reset_targets()
    {
        check(ag_d3d11_surface_reset(handle()));
    }
    void png(const wchar_t *file)
    {
        check(ag_d3d11_surface_export_png(handle(), file));
    }
};
} // namespace ass::graphics
