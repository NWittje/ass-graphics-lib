#pragma once
#include "canvas_interaction.h"
#include "ass_graphics.h"
#include "scene_lighting.h"
#include "scene_translucent_fog.h"
#include "scene_projection.h"
#include "scene_visibility.h"
#include "transcript.h"
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
namespace ass::graphics
{
class Error : public std::runtime_error
{
  public:
    ag_result result;
    std::wstring detail;
    Error(ag_result r, const wchar_t *text)
        : std::runtime_error("ass_graphics operation failed; see detail for Unicode diagnostic"), result(r),
          detail(text)
    {
    }
};
inline void check(ag_result r)
{
    if (r < 0)
    {
        wchar_t text[1024]{};
        ag_last_error(text, 1024, nullptr);
        throw Error(r, text);
    }
}
class Object
{
  protected:
    struct State
    {
        ag_handle handle{};
        std::shared_ptr<State> context;
        std::shared_ptr<State> dependency;
        ~State()
        {
            ag_destroy(handle);
        }
    };
    std::shared_ptr<State> state_;
    void own(ag_handle h, const Object *context = nullptr, const Object *dependency = nullptr)
    {
        try
        {
            state_ = std::make_shared<State>();
        }
        catch (...)
        {
            // Creation succeeded, but the consumer could not allocate its RAII state.
            ag_destroy(h);
            throw;
        }
        state_->handle = h;
        if (context)
            state_->context = context->state_;
        if (dependency)
            state_->dependency = dependency->state_;
    }

  public:
    Object() = default;
    Object(const Object &) = delete;
    Object &operator=(const Object &) = delete;
    Object(Object &&) = default;
    Object &operator=(Object &&) = default;
    ag_handle handle() const noexcept
    {
        return state_ ? state_->handle : nullptr;
    }
    void *hwnd() const
    {
        void *h{};
        check(ag_native_window(handle(), &h));
        return h;
    }
    void bounds(ag_rect r)
    {
        check(ag_bounds_set(handle(), r));
    }
    ag_rect client_bounds() const
    {
        ag_rect r{};
        check(ag_client_bounds(handle(), &r));
        return r;
    }
};
/// Owns UI-thread factories and external B612 bytes resolved at the EXE/parent. Destroy last.
class Context : public Object
{
  public:
    Context()
    {
        ag_handle h{};
        check(ag_context_create(&h));
        own(h);
    }
    ag_theme theme() const
    {
        ag_theme t{};
        check(ag_theme_get(handle(), &t));
        return t;
    }
    void theme(const ag_theme &t)
    {
        check(ag_theme_set(handle(), &t));
    }
};
/// Standalone application window and optional message loop; host HWNDs need no Window
/// wrapper.
class Window : public Object
{
  protected:
    Window() = default;
  public:
    Window(Context &c, const wchar_t *title, int w = 1000, int h = 700, ag_event_fn callback = nullptr,
           void *user = nullptr)
    {
        ag_handle o{};
        check(ag_window_create(c.handle(), title, w, h, callback, user, &o));
        own(o, &c);
    }
    void show(bool v = true)
    {
        check(ag_window_show(handle(), v));
    }
    void close()
    {
        check(ag_window_close(handle()));
    }
    int run()
    {
        int32_t code{};
        check(ag_window_run(handle(), &code));
        return code;
    }
    void fit()
    {
        check(ag_window_fit(handle()));
    }
    void defer_close(bool value)
    {
        check(ag_window_defer_close(handle(), value));
    }
    void timer(uint32_t id, uint32_t milliseconds)
    {
        check(ag_window_timer(handle(), id, milliseconds));
    }
    void title(const wchar_t *text)
    {
        check(ag_window_title(handle(), text));
    }
    bool single_instance(const wchar_t *id)
    {
        uint32_t p{};
        check(ag_single_instance(handle(), id, &p));
        return p != 0;
    }
};
/// Tray lifetime and Show/Hide/Exit integration for a library-owned Window.
class Tray : public Object
{
  public:
    Tray(Window &w, const wchar_t *title)
    {
        ag_handle h{};
        check(ag_tray_create(w.handle(), title, &h));
        own(h, &w);
    }
};
/// Native settings/readout controls. Keep parent HWND alive and destroy on the UI thread.
class Control : public Object
{
  public:
    Control() = default;
    Control(Context &c, void *parent, const ag_control_desc &desc, ag_event_fn callback = nullptr,
            void *user = nullptr)
    {
        ag_handle h{};
        check(ag_control_create(c.handle(), parent, &desc, callback, user, &h));
        own(h, &c);
    }
    void value(double v)
    {
        check(ag_control_value_set(handle(), v));
    }
    double value() const
    {
        double v{};
        check(ag_control_value_get(handle(), &v));
        return v;
    }
    void text(const wchar_t *s)
    {
        check(ag_control_text_set(handle(), s));
    }
    bool set_transcript(std::wstring_view text, std::span<const ag_transcript_character> characters = {},
                        std::span<const ag_transcript_paragraph> paragraphs = {}, uint32_t flags = 0)
    {
        if (text.size() > 0x7ffffffdu || characters.size() > text.size() || paragraphs.size() > text.size())
            throw std::length_error("Transcript exceeds native position/range limits");
        ag_transcript_document document{sizeof(document), uint32_t(text.size()), text.data(), characters.data(),
            uint32_t(characters.size()), uint32_t(paragraphs.size()), paragraphs.data(), flags, 0};
        const auto result = ag_transcript_set(handle(), &document);
        check(result);
        return result == 0;
    }
    ag_transcript_view transcript_view() const
    {
        ag_transcript_view view{sizeof(view)};
        check(ag_transcript_view_get(handle(), &view));
        return view;
    }
    void transcript_view(const ag_transcript_view &view) { check(ag_transcript_view_set(handle(), &view)); }
    std::wstring text() const
    {
        uint32_t count{};
        check(ag_control_text_get(handle(), nullptr, 0, &count));
        std::wstring result(count, 0);
        check(ag_control_text_get(handle(), result.data(), count, &count));
        result.resize(count ? count - 1 : 0);
        return result;
    }
    void enabled(bool value)
    {
        check(ag_control_enabled(handle(), value));
    }
    void style(uint32_t flags) { check(ag_control_style(handle(), flags)); }
    ag_point text_extent(float width_dips) const
    {
        ag_point size{};
        check(ag_control_text_extent(handle(), width_dips, &size));
        return size;
    }
    void add(const wchar_t *text)
    {
        check(ag_choice_add(handle(), text));
    }
    void events(uint32_t flags)
    {
        check(ag_control_events(handle(), flags));
    }
    uint32_t activity() const
    {
        uint32_t flags{};
        check(ag_control_activity(handle(), &flags));
        return flags;
    }
    void update_begin()
    {
        check(ag_control_update_begin(handle()));
    }
    void update_end()
    {
        check(ag_control_update_end(handle()));
    }
    // Keep the control alive and balance nested redraw suppression on exception.
    // The scope and control must stay on their owning UI thread; do not pump here.
    class UpdateScope
    {
        std::shared_ptr<State> state;

      public:
        explicit UpdateScope(Control &control) : state(control.state_)
        {
            check(ag_control_update_begin(control.handle()));
        }
        UpdateScope(const UpdateScope &) = delete;
        UpdateScope &operator=(const UpdateScope &) = delete;
        UpdateScope(UpdateScope &&) noexcept = default;
        UpdateScope &operator=(UpdateScope &&) = delete;
        ~UpdateScope()
        {
            if (state)
                ag_control_update_end(state->handle);
        }
        void finish()
        {
            if (auto owner = std::exchange(state, {}))
                check(ag_control_update_end(owner->handle));
        }
    };
    [[nodiscard]] UpdateScope update_scope()
    {
        return UpdateScope(*this);
    }
    void replace(std::span<const wchar_t *const> items, int32_t selected = -1)
    {
        check(ag_choice_replace(handle(), items.data(), uint32_t(items.size()), selected));
    }
    float preferred_width() const
    {
        float width{};
        check(ag_choice_preferred_width(handle(), &width));
        return width;
    }
    void viewport_notify(bool enabled)
    {
        check(ag_panel_viewport_notify(handle(), enabled));
    }
    ag_rect viewport() const
    {
        ag_rect r{};
        check(ag_panel_viewport_get(handle(), &r));
        return r;
    }

    void status(const wchar_t *s, uint32_t state = 0)
    {
        check(ag_status_submit(handle(), s, state));
    }
    void extent(float height)
    {
        check(ag_panel_extent(handle(), height));
    }
    Control tab(const wchar_t *name)
    {
        ag_handle h{};
        check(ag_tab_add(handle(), name, &h));
        Control p;
        p.own(h, this);
        return p;
    }
    void equal_width(bool enabled)
    {
        check(ag_tab_equal_width(handle(), enabled));
    }
};
class Surface : public Object
{
  public:
    void reset_device()
    {
        check(ag_device_reset(handle()));
    }
    ag_metrics metrics() const
    {
        ag_metrics m{};
        check(ag_surface_metrics(handle(), &m));
        return m;
    }
};
/// Bulk Direct2D commands for schematics, instruments and flat overlays.
class Path : public Object
{
  public:
    Path(Context &c, std::span<const ag_path_command> commands)
    {
        ag_handle h{};
        check(ag_path_create(c.handle(), commands.data(), uint32_t(commands.size()), &h));
        own(h, &c);
    }
};
class Canvas : public Surface
{
  public:
    Canvas(Context &c, void *parent, ag_rect r)
    {
        ag_handle h{};
        check(ag_canvas_create(c.handle(), parent, r, &h));
        own(h, &c);
    }
    void input(ag_canvas_pointer_fn callback, void *user = nullptr)
    {
        check(ag_canvas_input(handle(), callback, user));
    }
    void interaction(ag_canvas_interaction_fn callback,void *user=nullptr,uint32_t flags=AG_CANVAS_NOTIFY_FRAME,uint32_t cycle_key=9,uint32_t flip_key=0x46)
    {
        ag_canvas_interaction_desc desc{sizeof(desc),1,flags,cycle_key,flip_key,0,callback,user};
        check(ag_canvas_interaction_set(handle(),callback?&desc:nullptr));
    }
    void cancel_interaction(){check(ag_canvas_interaction_cancel(handle()));}
    ag_canvas_render_state render_state() const
    {
        ag_canvas_render_state state{};
        state.size = sizeof(state);
        state.version = 1;
        check(ag_canvas_state(handle(), &state));
        return state;
    }
    void submit(std::span<const ag_draw> commands, std::span<const ag_point> points = {})
    {
        check(ag_canvas_submit(handle(), commands.data(), uint32_t(commands.size()), points.data(),
                               uint32_t(points.size())));
    }
    void submit_paths(std::span<const ag_draw> commands, std::span<const ag_path_draw> paths,
                      std::span<const ag_point> points = {})
    {
        check(ag_canvas_submit_paths(handle(), commands.data(), uint32_t(commands.size()), points.data(),
                                     uint32_t(points.size()), paths.data(), uint32_t(paths.size())));
    }
    void submit_split_discs(std::span<const ag_draw> commands, std::span<const ag_split_disc> discs,
                            std::span<const ag_path_draw> paths = {}, std::span<const ag_point> points = {})
    {
        check(ag_canvas_submit_split_discs(handle(), commands.data(), uint32_t(commands.size()),
                                           points.data(), uint32_t(points.size()), paths.data(),
                                           uint32_t(paths.size()), discs.data(), uint32_t(discs.size())));
    }
    void png(const wchar_t *file, uint32_t w, uint32_t h, float dpi = 96)
    {
        check(ag_canvas_export_png(handle(), file, w, h, dpi));
    }
};
/// Telemetry history panels with units, patterned series, autoscaling and missing-data
/// gaps.
class Chart : public Surface
{
  public:
    void png(const wchar_t *file, uint32_t w, uint32_t h, float dpi = 96)
    {
        check(ag_chart_export_png(handle(), file, w, h, dpi));
    }
    Chart(Context &c, void *parent, ag_rect r)
    {
        ag_handle h{};
        check(ag_chart_create(c.handle(), parent, r, &h));
        own(h, &c);
    }
    void submit(std::span<const ag_chart_panel> panels, std::span<const ag_series> series,
                std::span<const ag_sample> samples)
    {
        check(ag_chart_submit(handle(), panels.data(), uint32_t(panels.size()), series.data(),
                              uint32_t(series.size()), samples.data(), uint32_t(samples.size())));
    }
};
/// D3D11 indexed meshes, left-handed camera, blur and a Direct2D overlay.
class Scene : public Surface
{
  public:
    /// Synchronous GPU ownership image; physical pixels, cached resources, no presentation.
    void read_triangle_ids(uint32_t width, uint32_t height, std::span<uint32_t> output)
    {
        if (output.size() > UINT32_MAX)
            throw std::length_error("Visibility output capacity exceeds ABI range");
        check(ag_scene_read_triangle_ids(handle(), width, height, output.data(), uint32_t(output.size())));
    }
    ag_scene_projection_options projection() const
    {
        ag_scene_projection_options value{};
        check(ag_scene_projection_get(handle(), &value));
        return value;
    }
    void projection(const ag_scene_projection_options &value)
    {
        check(ag_scene_projection_set(handle(), &value));
    }
    ag_scene_frustum_options frustum() const
    {
        ag_scene_frustum_options value{};
        check(ag_scene_frustum_get(handle(), &value));
        return value;
    }
    void frustum(const ag_scene_frustum_options &value)
    {
        check(ag_scene_frustum_set(handle(), &value));
    }
    ag_scene_guard_options guard() const
    {
        ag_scene_guard_options value{};
        check(ag_scene_guard_get(handle(), &value));
        return value;
    }
    void guard(const ag_scene_guard_options &value)
    {
        check(ag_scene_guard_set(handle(), &value));
    }
    void project(std::span<const ag_vec3> points, std::span<ag_scene_projected_point> output) const
    {
        if (points.size() > 65536 || output.size() != points.size())
            throw std::length_error("Invalid projection span size");
        check(ag_scene_project(handle(), points.data(), uint32_t(points.size()), output.data()));
    }
    ag_scene_translucent_fog_options translucent_fog(uint32_t layer) const
    {
        ag_scene_translucent_fog_options value{};
        check(ag_scene_translucent_fog_get(handle(), layer, &value));
        return value;
    }
    void translucent_fog(uint32_t layer, const ag_scene_translucent_fog_options &value)
    {
        check(ag_scene_translucent_fog_set(handle(), layer, &value));
    }
    void translucent(uint32_t layer, const ag_scene_translucent_options &value)
    {
        check(ag_scene_translucent_set(handle(), layer, &value));
    }
    ag_scene_translucent_options translucent(uint32_t layer) const
    {
        ag_scene_translucent_options value{};
        check(ag_scene_translucent_get(handle(), layer, &value));
        return value;
    }
    void translucent_mesh(uint32_t layer, std::span<const ag_vertex> v, std::span<const uint32_t> i)
    {
        if (v.size() > 262144 || i.size() > 786432)
            throw std::length_error("Translucent mesh exceeds slot limit");
        check(ag_scene_translucent_mesh(handle(), layer, v.data(), uint32_t(v.size()), i.data(),
                                        uint32_t(i.size())));
    }
    void translucent_clear(uint32_t layer)
    {
        check(ag_scene_translucent_clear(handle(), layer));
    }
    void water(const ag_scene_water_options &value)
    {
        check(ag_scene_water_set(handle(), &value));
    }
    ag_scene_water_options water() const
    {
        ag_scene_water_options v{};
        check(ag_scene_water_get(handle(), &v));
        return v;
    }
    void water_mesh(std::span<const ag_vertex> v, std::span<const uint32_t> i)
    {
        translucent_mesh(0, v, i);
    }
    void water_clear()
    {
        check(ag_scene_water_clear(handle()));
    }
    void vertex_fog(const ag_scene_vertex_fog_options &value)
    {
        check(ag_scene_vertex_fog_set(handle(), &value));
    }
    ag_scene_vertex_fog_options vertex_fog() const
    {
        ag_scene_vertex_fog_options value{};
        check(ag_scene_vertex_fog_get(handle(), &value));
        return value;
    }
    void sky(const ag_scene_sky_options &value)
    {
        check(ag_scene_sky_set(handle(), &value));
    }
    ag_scene_sky_options sky() const
    {
        ag_scene_sky_options value{};
        check(ag_scene_sky_get(handle(), &value));
        return value;
    }
    void radial_fog(const ag_scene_radial_fog_options &value)
    {
        check(ag_scene_radial_fog_set(handle(), &value));
    }
    ag_scene_radial_fog_options radial_fog() const
    {
        ag_scene_radial_fog_options value{};
        check(ag_scene_radial_fog_get(handle(), &value));
        return value;
    }
    static ag_scene_lighting_options lighting_defaults()
    {
        ag_scene_lighting_options value{};
        check(ag_scene_lighting_defaults(&value));
        return value;
    }
    void lighting(const ag_scene_lighting_options &value)
    {
        check(ag_scene_lighting_set(handle(), &value));
    }
    ag_scene_lighting_options lighting() const
    {
        ag_scene_lighting_options value{};
        check(ag_scene_lighting_get(handle(), &value));
        return value;
    }
    Scene(Context &c, void *parent, ag_rect r, bool warp = false)
    {
        ag_handle h{};
        check(ag_scene_create(c.handle(), parent, r, warp, &h));
        own(h, &c);
    }
    void mesh(std::span<const ag_vertex> vertices, std::span<const uint32_t> indices)
    {
        check(ag_scene_mesh(handle(), vertices.data(), uint32_t(vertices.size()), indices.data(),
                            uint32_t(indices.size())));
    }
    void png(const wchar_t *file)
    {
        check(ag_scene_export_png(handle(), file));
    }
    void camera(const ag_camera &c)
    {
        check(ag_scene_camera(handle(), &c));
    }
    void options(float blur = 0, bool wire = false)
    {
        check(ag_scene_options(handle(), blur, wire));
    }
    void overlay(std::span<const ag_draw> commands, std::span<const ag_point> points = {})
    {
        check(ag_scene_overlay(handle(), commands.data(), uint32_t(commands.size()), points.data(),
                               uint32_t(points.size())));
    }
};
/// Schema-neutral UTF-8 sections and typed values with transactional disk replacement.
class Settings : public Object
{
  public:
    explicit Settings(const wchar_t *path = nullptr)
    {
        ag_handle h{};
        check(ag_settings_create(path, &h));
        own(h);
    }
    void load()
    {
        check(ag_settings_load(handle()));
    }
    void save()
    {
        check(ag_settings_save(handle()));
    }
    void set(const wchar_t *section, const wchar_t *key, const wchar_t *value)
    {
        check(ag_settings_set(handle(), section, key, value));
    }
    std::wstring get(const wchar_t *section, const wchar_t *key) const
    {
        uint32_t n{};
        check(ag_settings_get(handle(), section, key, nullptr, 0, &n));
        std::wstring s(n, 0);
        check(ag_settings_get(handle(), section, key, s.data(), n, &n));
        s.resize(n - 1);
        return s;
    }
    void number(const wchar_t *s, const wchar_t *k, double v)
    {
        check(ag_settings_set_number(handle(), s, k, v));
    }
    double number(const wchar_t *s, const wchar_t *k, double fallback, double lo, double hi) const
    {
        double v{};
        check(ag_settings_get_number(handle(), s, k, fallback, lo, hi, &v));
        return v;
    }
    void set_boolean(const wchar_t *s, const wchar_t *k, bool v)
    {
        check(ag_settings_set_bool(handle(), s, k, v));
    }
    bool boolean(const wchar_t *s, const wchar_t *k, bool fallback) const
    {
        uint32_t v{};
        check(ag_settings_get_bool(handle(), s, k, fallback, &v));
        return v != 0;
    }
};
/// 2D coordinate mapping and cursor-anchored zoom; no implicit axis conversion.
class Viewport
{
  public:
    ag_viewport data{};
    ag_point project(double x, double y) const
    {
        ag_point p{};
        check(ag_viewport_project(&data, x, y, &p));
        return p;
    }
    std::pair<double, double> unproject(ag_point p) const
    {
        double x, y;
        check(ag_viewport_unproject(&data, p, &x, &y));
        return {x, y};
    }
    void zoom(ag_point anchor, double factor)
    {
        check(ag_viewport_zoom(&data, anchor, factor));
    }
};
} // namespace ass::graphics
