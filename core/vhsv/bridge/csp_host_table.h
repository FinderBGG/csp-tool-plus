#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <array>
#include <cstdint>
#include <cstring>
#include "bridge/csp_record.h"

namespace vhsv {

struct PeSectionBounds {
    std::uintptr_t text_begin = 0;
    std::uintptr_t text_end = 0;
    std::uintptr_t rdata_begin = 0;
    std::uintptr_t rdata_end = 0;
    std::uint32_t image_size = 0x5cc5000;
    bool parsed = false;

    bool in_text(std::uintptr_t addr) const noexcept {
        return addr >= text_begin && addr < text_end;
    }
    bool in_rdata(std::uintptr_t addr) const noexcept {
        return addr >= rdata_begin && addr < rdata_end;
    }
};

inline PeSectionBounds query_pe_section_bounds(std::uintptr_t base) noexcept {
    PeSectionBounds out{};
    out.text_begin = base + 0x1000;
    out.text_end = base + 0x4430000;
    out.rdata_begin = base + 0x4430000;
    out.rdata_end = base + 0x5000000;
    out.image_size = 0x5cc5000;
    if (!base) return out;

    auto safe_read = [](std::uintptr_t p, void* dst, std::size_t n) noexcept -> bool {
        SIZE_T got = 0;
        return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(p), dst, n, &got) && got == n;
    };

    IMAGE_DOS_HEADER dos{};
    if (!safe_read(base, &dos, sizeof dos) || dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0 || dos.e_lfanew > 0x10000) {
        return out;
    }
    IMAGE_NT_HEADERS64 nt{};
    if (!safe_read(base + static_cast<std::uintptr_t>(dos.e_lfanew), &nt, sizeof nt) || nt.Signature != IMAGE_NT_SIGNATURE) {
        return out;
    }
    if (nt.OptionalHeader.SizeOfImage >= 0x10000) {
        out.image_size = nt.OptionalHeader.SizeOfImage;
    }
    const std::uintptr_t sec_base = base + static_cast<std::uintptr_t>(dos.e_lfanew)
        + FIELD_OFFSET(IMAGE_NT_HEADERS64, OptionalHeader) + nt.FileHeader.SizeOfOptionalHeader;
    const unsigned sec_count = nt.FileHeader.NumberOfSections < 64 ? nt.FileHeader.NumberOfSections : 64;
    bool got_text = false, got_rdata = false;
    for (unsigned i = 0; i < sec_count; ++i) {
        IMAGE_SECTION_HEADER sec{};
        if (!safe_read(sec_base + i * sizeof sec, &sec, sizeof sec)) break;
        const std::uint32_t span = sec.Misc.VirtualSize > sec.SizeOfRawData ? sec.Misc.VirtualSize : sec.SizeOfRawData;
        if (!span) continue;
        if (!got_text && std::memcmp(sec.Name, ".text\0\0\0", 8) == 0) {
            out.text_begin = base + sec.VirtualAddress;
            out.text_end = base + sec.VirtualAddress + span;
            got_text = true;
        } else if (!got_rdata && std::memcmp(sec.Name, ".rdata\0\0", 8) == 0) {
            out.rdata_begin = base + sec.VirtualAddress;
            out.rdata_end = base + sec.VirtualAddress + span;
            got_rdata = true;
        }
    }
    out.parsed = got_text && got_rdata;
    return out;
}

// Host-versioned address table for V-HSV. Defaults match exact CSP 5.1.5.0
// (SHA-256 6a80a8ff...) so all legacy code and standalone tests work unchanged.
// When CSPPlusCore loads a verified Profile v2 for another host (e.g. CSP 5.2.0.0),
// VhsvModule::SetBinding populates this table via set_host_table().
struct HostTable {
    bool is_profile_v2 = false;

    // --- Data globals ---
    std::uint32_t rva_color_singleton = 0x5576348;
    std::uint32_t rva_color_dialog_singleton = 0x55786f0;
    std::uint32_t rva_atom_mouse_enter = 0x5568a40;
    std::uint32_t rva_atom_mouse_move = 0x5568a68;
    std::uint32_t rva_atom_mouse_leave = 0x5568a90;
    std::uint32_t rva_atom_mouse_down = 0x5568ab8;
    std::uint32_t rva_atom_mouse_dblclick = 0x5568ae0;
    std::uint32_t rva_atom_mouse_up = 0x5568b08;
    std::uint32_t rva_atom_pen_down = 0x5569620;
    std::uint32_t rva_atom_pen_move = 0x5569648;
    std::uint32_t rva_atom_pen_up = 0x5569670;
    std::uint32_t rva_atom_focus_gain = 0x556ab90;
    std::uint32_t rva_atom_focus_loss = 0x556abb8;
    // [0]=mainColor, [1]=subColor, [2]=color2, [3]=activeTarget, [4]=color4, [5]=eyedropperFinish
    std::array<std::uint32_t, 6> color_event_keys = {
        0x5576358, 0x5576380, 0x55763a8, 0x55763d0, 0x5576470, 0x5576420
    };

    // --- .rdata row config tables & dialog resource IDs ---
    std::array<std::uint32_t, 3> row_config_tables = {0x51bedc0, 0x51bee00, 0x51bee40};
    std::array<std::uint32_t, 3> dialog_hsv_edit_ids = {0x60019, 0x6001e, 0x60023};
    std::uint32_t dialog_sat_label_id = 0x6001c;

    // --- RTTI Vtables & slot offsets ---
    std::uint32_t vt_pw_view = 0x4595408;
    std::uint32_t vt_pw_static_text = 0x4596da8;
    std::uint32_t vt_pw_edit_box = 0x4598248;
    std::uint32_t vt_pw_color_saver = 0x45a5530;
    std::uint32_t vt_pw_color_selection_model = 0x45a5548;
    std::uint32_t vt_pw_color_slider = 0x45b1930;
    std::uint32_t vt_pw_spin_button = 0x45b3a18;
    std::uint32_t vt_pw_color_selection_view = 0x45be788;
    std::uint32_t vt_pw_color_sliders_view = 0x45c2588;
    std::uint32_t vt_pw_color_slider_set = 0x45c3260;
    std::uint32_t vt_pw_color_picker_ctrl = 0x45b7f00;
    std::uint32_t vt_pw_color_picker_impl = 0x45b8388;
    std::uint32_t vt_pw_color_circle_view = 0x45bebf0;

    std::uint32_t slot_picker_render = 0xb0;
    std::uint32_t slot_picker_mouse = 0x180;
    std::uint32_t slot_picker_pen = 0x1f8;
    std::uint32_t slot_picker_mousemove = 0x178;
    std::uint32_t slot_slider_draw = 0x3c8;
    std::uint32_t slot_edit_focus = 0x1d0;
    std::uint32_t slot_edit_mouse = 0x180;
    std::uint32_t slot_edit_key = 0x1c8;
    std::uint32_t slot_static_paint = 0x168;

    // --- Struct offsets & ColorRecord layout (CSP 5.x defaults; overridable for 4.x/UDM) ---
    std::uint32_t off_selection_view_model = 0x2d8;
    std::uint32_t off_selection_view_sliders = 0x348;
    std::uint32_t off_sliders_view_color = 0x240;
    std::uint32_t off_sliders_view_vec = 0x280;
    std::uint32_t off_sliders_view_flags = 0x298;
    std::uint32_t off_painter_fill_slot = 0x118;
    std::uint32_t off_dialog_hsv = 0x98;
    std::uint32_t off_dialog_hls = 0xc8;
    std::uint32_t off_dialog_lch = 0x128;
    std::uint32_t off_dialog_mode = 0x19c;
    std::uint32_t off_dialog_guard = 0x1e8;
    std::uint32_t off_dialog_root = 0x1f0;
    std::uint32_t off_color_singleton_marker = 0x1e0;
    std::uint32_t color_record_size = 0x60;

    // --- Return PCs ---
    std::array<std::uint32_t, 4> main_dialog_return_pcs = {
        0x1e588de, 0x1e58977, 0x1e5c67e, 0x1e5c717
    };
    std::array<std::uint32_t, 10> dialog_commit_return_pcs = {
        0x1e5c7ed, 0x1e5c832, 0x1e5c877, 0x1e5c8ae, 0x1e5c8f0,
        0x1e58a4d, 0x1e58a89, 0x1e58ac5, 0x1e58afc, 0x1e58b35
    };
    std::array<std::uint32_t, 2> eyedropper_return_pcs = {0x1cee758, 0x2fc8e5e};
    std::array<std::uint32_t, 2> own_write_return_pcs = {0x1cebedf, 0x1cefd4d};

    // --- 23 Redirect Sites ---
    std::array<std::uint32_t, 4> wheel_redirects = {0x1e5cc4f, 0x1e5cc64, 0x1e5d201, 0x1e5d5d2};
    std::array<std::uint32_t, 3> slider_redirects = {0x1e59795, 0x1e597a3, 0x1e59f31};
    std::array<std::uint32_t, 16> dec_redirects = {
        0x1da5282, 0x1da59a2, 0x1d23ef1, 0x1d24084, 0x1bb38c7, 0x1bb39af, 0x1d26c7a,
        0x1d1ab80, 0x1d1b8e8, 0x1d1c092, 0x1d1c7c1, 0x1e58972, 0x1e5c712,
        0x1a7c333, 0x1a7d943, 0x1a60245
    };

    // --- Common / Event / Read Functions ---
    std::uint32_t fn_get_atom_id = 0x19e58f0;
    std::uint32_t fn_event_get_type = 0x06d3090;
    std::uint32_t fn_view_invalidate = 0x19d1d90;
    std::uint32_t fn_view_get_scale = 0x19ca500;
    std::uint32_t fn_view_get_dpi_metric = 0x19caa50;
    std::uint32_t fn_view_get_rect = 0x19c7500;
    std::uint32_t fn_view_find_child = 0x19c9ac0;
    std::uint32_t fn_measure_text = 0x1a25830;
    std::uint32_t fn_static_set_text = 0x1a1c440;
    std::uint32_t fn_pw_string_init = 0x20eaf40;
    std::uint32_t fn_pw_string_destroy = 0x20eaf70;
    std::uint32_t fn_pw_string_resize = 0x20ebe10;
    std::uint32_t fn_pw_string_from_ascii = 0x20eada0;
    std::uint32_t fn_pw_string_copy = 0x20eafd0;
    std::uint32_t fn_pw_string_char_at = 0x20eb400;
    std::uint32_t fn_pw_rational_ctor = 0x20e9c70;
    std::uint32_t fn_pw_rational_assign = 0x20e9f80;
    std::uint32_t fn_pw_rational_parse = 0x20f0b20;
    std::uint32_t fn_edit_box_set_max_len = 0x1a4ed80;
    std::uint32_t fn_edit_box_set_text = 0x1a4f250;

    std::uint32_t fn_read_color_g = 0x1cecd90;
    std::uint32_t fn_read_color_c = 0x1bfd2f0;
    std::uint32_t fn_read_color_d = 0x1bfdc70;
    std::uint32_t fn_color_event_connect = 0x1cebf80;
    std::uint32_t fn_clear_connections = 0x1a190c0;

    // --- Wheel & Slider Functions ---
    std::uint32_t fn_wheel_mode_dispatch = 0x1dfc130;
    std::uint32_t fn_wheel_paint_ring = 0x1df4a60;
    std::uint32_t fn_wheel_paint_square = 0x1df1ed0;
    std::uint32_t fn_wheel_paint_triangle = 0x1df4f20;
    std::uint32_t fn_wheel_hit_test = 0x1df7030;
    std::uint32_t fn_wheel_update_from_point = 0x1df6860;
    std::uint32_t fn_wheel_on_draw = 0x1df8b20;
    std::uint32_t fn_wheel_calc_metrics = 0x1df3fb0;
    std::uint32_t fn_wheel_calc_radius = 0x1df2e80;
    std::uint32_t fn_wheel_calc_inner_radius = 0x1df3bf0;
    std::uint32_t fn_color_model_set_hsv = 0x1bffbb0;
    std::uint32_t fn_color_model_apply_a = 0x1bff650;
    std::uint32_t fn_color_model_apply_b = 0x1bff960;
    std::uint32_t fn_color_model_get_rgb = 0x1bfe9f0;
    std::uint32_t fn_color_model_notify = 0x1bff980;
    std::uint32_t fn_color_model_select_target = 0x1bff670;
    std::uint32_t fn_image_surface_ctor = 0x33c8560;
    std::uint32_t fn_image_surface_dtor = 0x33c85b0;
    std::uint32_t fn_image_surface_draw = 0x33c89b0;
    std::uint32_t fn_image_surface_alloc = 0x33c8780;
    std::uint32_t fn_image_surface_pixels = 0x33c8750;
    std::uint32_t fn_color_commit = 0x1cec190;
    std::uint32_t fn_theme_get_palette = 0x1a678b0;
    std::uint32_t fn_mouse_event_unpack = 0x1a24090;
    std::uint32_t fn_view_get_flags = 0x19cef60;
    std::uint32_t fn_mouse_event_pos = 0x1a24780;
    std::uint32_t fn_mouse_event_dtor = 0x1a243a0;
    std::uint32_t fn_pen_event_unpack = 0x1a3c520;
    std::uint32_t fn_pen_event_pos = 0x1a3cbd0;
    std::uint32_t fn_pen_event_dtor = 0x1a3c710;
    std::uint32_t fn_view_set_tooltip = 0x19d5c40;
    std::uint32_t fn_view_clear_tooltip = 0x19d22b0;
    std::uint32_t fn_slider_on_draw = 0x1e9f090;
    std::uint32_t fn_slider_paint_bar = 0x1e9fde0;
    std::uint32_t fn_slider_view_draw = 0x1d84260;
    std::uint32_t fn_slider_helper1 = 0x19e6d30;
    std::uint32_t fn_slider_color_sync = 0x1cec0d0;
    std::uint32_t fn_slider_get_value = 0x19e6f60;
    std::uint32_t fn_slider_set_layout = 0x1bb6ed0;

    // --- Decimal / Dialog / Numeric / Caption Functions ---
    std::uint32_t fn_dec_slider_get_range = 0x1da4350;
    std::uint32_t fn_dec_slider_set_range = 0x1da4450;
    std::uint32_t fn_dec_slider_set_format = 0x1da4630;
    std::uint32_t fn_dec_slider_get_val = 0x1da4270;
    std::uint32_t fn_dec_slider_set_val = 0x1da56b0;
    std::uint32_t fn_dec_slider_set_scale = 0x1da5500;
    std::uint32_t fn_dec_slider_set_step = 0x1da5340;
    std::uint32_t fn_dec_slider_paint = 0x1da5a30;
    std::uint32_t fn_dec_slider_on_change = 0x1da51a0;
    std::uint32_t fn_dec_slider_sync = 0x1da5960;
    std::uint32_t fn_dec_row_update = 0x1d85080;
    std::uint32_t fn_dec_row_sync = 0x1d84fa0;
    std::uint32_t fn_dec_row_set_label = 0x1d86110;
    std::uint32_t fn_dec_row_set_control = 0x1d872c0;
    std::uint32_t fn_dec_dialog_update = 0x1d219a0;
    std::uint32_t fn_dec_dialog_init = 0x1d21ba0;
    std::uint32_t fn_dec_dialog_sync = 0x1d20d00;
    std::uint32_t fn_dec_dialog_paint_h = 0x1d25650;
    std::uint32_t fn_dec_dialog_paint_s = 0x1d25250;
    std::uint32_t fn_dec_dialog_paint_v = 0x1d25a50;
    std::uint32_t fn_dec_dialog_on_edit = 0x1d1f8e0;
    std::uint32_t fn_dec_dialog_color_set = 0x1d19e80;
    std::uint32_t fn_dec_spin_get_text = 0x1a4be10;
    std::uint32_t fn_dec_spin_set_text = 0x1a4c7e0;
    std::uint32_t fn_dec_spin_set_range = 0x1a4e700;
    std::uint32_t fn_dec_spin_format = 0x1a4e7f0;
    std::uint32_t fn_dec_edit_focus_a = 0x1a4d3e0;
    std::uint32_t fn_dec_edit_focus_b = 0x1a4df10;
    std::uint32_t fn_dec_edit_focus_c = 0x1a4d500;
    std::uint32_t fn_dec_numeric_paint_a = 0x1a7c3e0;
    std::uint32_t fn_dec_numeric_paint_b = 0x1a7c1a0;
    std::uint32_t fn_dec_numeric_paint_c = 0x1a7ce40;
    std::uint32_t fn_dec_view_dispatch = 0x19d3cd0;
    std::uint32_t fn_dec_static_paint = 0x1a1a400;
    std::uint32_t fn_dec_static_get_font = 0x1a1b9d0;
    std::uint32_t fn_dec_painter_init = 0x19e2170;
    std::uint32_t fn_dec_painter_dtor = 0x19e2440;
    std::uint32_t fn_dec_painter_get_color = 0x19e25f0;
    std::uint32_t fn_dec_color_init = 0x19e1e00;
    std::uint32_t fn_dec_view_check_flag = 0x19cef70;
    std::uint32_t fn_sender_to_shared = 0x19cd450;
    std::uint32_t fn_key_event_is_key = 0x1a78d90;
    std::uint32_t fn_key_event_unpack = 0x1a78aa0;
    std::uint32_t fn_key_event_is_commit = 0x1a78cf0;
    std::uint32_t fn_key_event_dtor = 0x1a78c10;
};

inline HostTable& mutable_host_table() noexcept {
    static HostTable table{};
    return table;
}

inline const HostTable& host_table() noexcept {
    return mutable_host_table();
}

inline void set_host_table(const HostTable& table) noexcept {
    mutable_host_table() = table;
}

// Host-layout-aware readers for ColorRecord (0x60 on CSP 5.x; 0x58 without lab[3] on UDM 4.0.5)
// and SelectionSnapshot (0xd8 on CSP 5.x; 0xc8 on UDM 4.0.5). Always unpacked into the canonical
// ColorRecord / SelectionSnapshot structs so all downstream logic stays layout-independent.
inline bool read_host_color_record(std::uintptr_t address, csp_515_6a80::ColorRecord& out) noexcept {
    if (!address) return false;
    auto safe_read = [](std::uintptr_t p, void* dst, std::size_t n) noexcept -> bool {
        SIZE_T got = 0;
        return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(p), dst, n, &got) && got == n;
    };
    const std::uint32_t rec_sz = host_table().color_record_size;
    if (rec_sz == sizeof(csp_515_6a80::ColorRecord)) {
        return safe_read(address, &out, sizeof out);
    }
    if (rec_sz == 0x58u) {
        unsigned char raw[0x58]{};
        if (!safe_read(address, raw, sizeof raw)) return false;
        out = {};
        std::memcpy(&out, raw, 0x44);
        std::memcpy(&out.profile_object, raw + 0x48, 16);
        return true;
    }
    return false;
}

inline bool read_host_selection_snapshot(std::uintptr_t singleton, csp_515_6a80::SelectionSnapshot& out) noexcept {
    if (!singleton) return false;
    auto safe_read = [](std::uintptr_t p, void* dst, std::size_t n) noexcept -> bool {
        SIZE_T got = 0;
        return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(p), dst, n, &got) && got == n;
    };
    const std::uint32_t rec_sz = host_table().color_record_size;
    if (rec_sz == sizeof(csp_515_6a80::ColorRecord)) {
        return safe_read(singleton, &out, sizeof out);
    }
    if (rec_sz == 0x58u) {
        unsigned char raw[0xc8]{};
        if (!safe_read(singleton, raw, sizeof raw)) return false;
        out = {};
        std::memcpy(&out.vtable, raw, 0x10);
        for (unsigned i = 0; i < 2; ++i) {
            const unsigned char* src = raw + 0x10 + i * 0x58u;
            std::memcpy(&out.colors[i], src, 0x44);
            std::memcpy(&out.colors[i].profile_object, src + 0x48, 16);
        }
        std::memcpy(&out.opacity, raw + 0xc0, 8);
        return true;
    }
    return false;
}

} // namespace vhsv
