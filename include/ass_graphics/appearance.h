#pragma once
#include "ui.h"
#ifdef __cplusplus
extern "C"
{
#endif
    /* Presentation is opt-in. Coordinates, font sizes and metrics are DIPs. */
    enum ag_ui_appearance_role
    {
        AG_UI_AP_AUTO,
        AG_UI_AP_LABEL,
        AG_UI_AP_BUTTON,
        AG_UI_AP_PRIMARY,
        AG_UI_AP_ACCENT,
        AG_UI_AP_FLAT,
        AG_UI_AP_FIELD,
        AG_UI_AP_PANEL,
        AG_UI_AP_LIST,
        AG_UI_AP_SWATCH,
        AG_UI_AP_SLIDER,
        AG_UI_AP_CHECKBOX,
        AG_UI_AP_DANGER
    };
    enum ag_ui_font_role
    {
        AG_UI_FONT_TITLE,
        AG_UI_FONT_SECTION,
        AG_UI_FONT_SELECTOR,
        AG_UI_FONT_DATA,
        AG_UI_FONT_ACTION,
        AG_UI_FONT_UNIT,
        AG_UI_FONT_SECONDARY,
        AG_UI_FONT_MENU,
        AG_UI_FONT_VALUE,
        AG_UI_FONT_ROLE_COUNT
    };
    enum ag_ui_surface_role
    {
        AG_UI_SURFACE_INHERIT,
        AG_UI_SURFACE_WORK,
        AG_UI_SURFACE_WHITE,
        AG_UI_SURFACE_INVERSE,
        AG_UI_SURFACE_FIELD,
        AG_UI_SURFACE_MENU_HEADER,
        AG_UI_SURFACE_MENU_FOOTER
    };
    enum ag_ui_alignment
    {
        AG_UI_ALIGN_AUTO,
        AG_UI_ALIGN_LEFT,
        AG_UI_ALIGN_CENTER,
        AG_UI_ALIGN_RIGHT
    };
    enum ag_ui_segment
    {
        AG_UI_SEGMENT_NONE,
        AG_UI_SEGMENT_FIRST,
        AG_UI_SEGMENT_MIDDLE,
        AG_UI_SEGMENT_LAST,
        AG_UI_SEGMENT_ONLY
    };
    enum ag_ui_disclosure
    {
        AG_UI_DISCLOSURE_NONE,
        AG_UI_DISCLOSURE_DOWN,
        AG_UI_DISCLOSURE_RIGHT
    };
    enum ag_ui_presentation_flags
    {
        AG_UI_AP_ELLIPSIS = 1,
        AG_UI_AP_DISCLOSURE_SELECTED = 2,
        AG_UI_AP_SLIDER_STOPS = 4,
        AG_UI_AP_SLIDER_VALUE = 8,
        AG_UI_AP_PANEL_SCROLL = 16,
        AG_UI_AP_HATCH_MUTED = 32,
        AG_UI_AP_ICON_ONLY = 64
    };
    enum ag_ui_font_flags
    {
        AG_UI_FONT_TABULAR = 1
    };
    typedef struct ag_ui_font_style
    {
        float size;
        uint32_t weight, flags, reserved;
    } ag_ui_font_style;
    typedef struct ag_ui_insets
    {
        float left, top, right, bottom;
    } ag_ui_insets;
    typedef struct ag_ui_appearance
    {
        uint32_t size, version;
        wchar_t font_family[64]; /* empty inherits Context; unavailable family falls back to private B612 */
        ag_ui_font_style fonts[AG_UI_FONT_ROLE_COUNT];
        uint32_t selected_weight, reserved;
        ag_color workspace, surface, inverse, text, secondary, border, rule;
        ag_color accent, on_accent, primary_hover, hover, hover_border, focus;
        ag_color selected, on_selected, selected_secondary, stripe, expanded, on_expanded;
        ag_color inverse_button, inverse_border, inverse_text, inverse_secondary, inverse_hover;
        ag_color inverse_selected, inverse_selected_border, inverse_selected_text, inverse_focus;
        ag_color disabled, disabled_border, disabled_text, readonly_surface, readonly_border, readonly_text;
        ag_color menu_header, menu_footer, inactive, inactive_hatch, selected_hatch;
        ag_color danger, danger_hover, danger_border, track, progress, thumb, thumb_border;
        float radius, border_width, focus_width, icon_gap, icon_size, disclosure_width;
        float row_padding, row_rule, row_stripe, hatch_spacing;
        float slider_value_width, slider_value_gap, slider_stop_height, slider_stop_inset;
        float slider_thumb, slider_track, checkbox_extent, checkbox_gap;
    } ag_ui_appearance;
    typedef struct ag_ui_presentation
    {
        uint32_t size, version, role, surface, font_role, alignment, flags, segment, disclosure, expanded;
        ag_ui_insets insets;
        float radius; /* -1 uses profile; 0 makes square selectors */
        uint32_t reserved;
    } ag_ui_presentation;
    typedef struct ag_ui_font_metrics
    {
        float size, ascent, descent, line_gap, line_height, digit_advance;
        uint32_t weight, fallback;
        wchar_t family[64];
    } ag_ui_font_metrics;
    typedef struct ag_ui_metrics
    {
        uint32_t size, version, dpi, reserved;
        ag_point minimum, preferred;
        ag_rect content, control, value, channel; /* relative to logical group origin */
        float baseline, border, scrollbar, icon_reserve, disclosure_reserve, value_reserve;
        ag_ui_font_metrics font, secondary;
    } ag_ui_metrics;
    enum ag_ui_icon_placement
    {
        AG_UI_ICON_LEADING = 1,
        AG_UI_ICON_TRAILING = 2
    };
    typedef struct ag_ui_icon_layout
    {
        uint32_t size, version, placement, fill;
        ag_rect view_box;
        float width, height, stroke_width, reserved;
    } ag_ui_icon_layout;
    typedef struct ag_ui_slider_label
    {
        double value;
        const wchar_t *label;
    } ag_ui_slider_label;
    typedef struct ag_ui_popup_action_ex
    {
        uint64_t id;
        const wchar_t *label;
        uint32_t enabled, role;
        ag_handle icon_path; /* optional; retained, same Context */
        ag_ui_icon_layout icon;
    } ag_ui_popup_action_ex;
    typedef struct ag_ui_popup_content
    {
        uint32_t size, version;
        const ag_ui_list_row *rows;
        uint32_t row_count, action_count;
        uint64_t selected, generation;
        const wchar_t *header, *secondary, *destination;
        const ag_ui_popup_action_ex *actions;
    } ag_ui_popup_content;
    AG_API ag_result ag_ui_appearance_defaults(ag_ui_appearance *out);
    AG_API ag_result ag_ui_presentation_defaults(uint32_t role, ag_ui_presentation *out);
    /* Native control kinds only; styled single-line editors select literal rich
       storage at construction, before history exists. All input is still plain text. */
    AG_API ag_result ag_ui_control_create(ag_handle context, void *parent, const ag_control_desc *desc,
                                          const ag_ui_appearance *appearance,
                                          const ag_ui_presentation *presentation, ag_event_fn callback,
                                          void *user, ag_handle *out);
    /* Inputs are copied. Source mutation follows ordinary UI-thread/callback rules.
       Late tabular edit-mode conversion fails rather than discard text/undo. */
    AG_API ag_result ag_ui_presentation_set(ag_handle target, const ag_ui_appearance *appearance,
                                            const ag_ui_presentation *presentation);
    /* measure_text=NULL uses full current text. Width0 is unconstrained. Ellipsis
       never changes stored/accessibility text. New styled slider bounds include value/labels. */
    AG_API ag_result ag_ui_metrics_get(ag_handle target, const wchar_t *measure_text, float available_width,
                                       ag_ui_metrics *out);
    AG_API ag_result ag_ui_icon_set(ag_handle target, ag_handle path, const ag_ui_icon_layout *layout);
    /* Five copied labels at native stop values, or count0; does not change model/range. */
    AG_API ag_result ag_ui_slider_labels_set(ag_handle control, const ag_ui_slider_label *labels,
                                             uint32_t count);
    AG_API ag_result ag_ui_popup_bind_ex(ag_handle popup, const ag_ui_popup_content *content);
#ifdef __cplusplus
}
#endif
