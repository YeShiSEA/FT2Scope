/*
 * native_ui_gtk.cpp - Real GTK3 native UI backend for Linux.
 *
 * GTK3 has no development headers in this build environment, so the ABI-stable
 * C functions are resolved at runtime via dlopen from the system libraries
 * (libgtk-3.so.0, libgdk-3.so.0, libgobject-2.0.so.0, libglib-2.0.so.0,
 * libcairo.so.2). Every widget is a genuine GTK3 native control; the pattern
 * grid / oscilloscope live in a GtkDrawingArea rendered via offscreen SDL +
 * Cairo.
 */
#ifndef _WIN32
#include "native_ui.h"

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <vector>
#include <map>
#include <SDL2/SDL.h>

typedef void GtkWidget;
typedef void GtkWindow;
typedef void GtkMenuShell;
typedef void GtkMenuItem;
typedef void GtkContainer;
typedef void GtkBox;
typedef void GtkGrid;
typedef void GtkComboBox;
typedef void GtkComboBoxText;
typedef void GtkScale;
typedef void GtkSpinButton;
typedef void GtkEntry;
typedef void GtkTextBuffer;
typedef void GtkTextView;
typedef void GtkNotebook;
typedef void GtkFileChooser;
typedef void GdkWindow;
struct GtkAllocation { int x, y, width, height; };
typedef void GMainContext;
typedef void GObject;
typedef unsigned int guint;
typedef int gint;
typedef char gchar;
typedef int gboolean;
typedef void *gpointer;
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
typedef void (*GCallback)(void);
typedef void (*GDestroyNotify)(gpointer);
typedef void GdkEvent;

/* GDK3 event accessors (ABI-stable, avoid depending on GdkEvent struct layout) */
typedef guint (*fn_gdk_event_get_event_type)(const GdkEvent *);
typedef gboolean (*fn_gdk_event_get_keyval)(const GdkEvent *, guint *);
typedef gboolean (*fn_gdk_event_get_state)(const GdkEvent *, guint *);
typedef gboolean (*fn_gdk_event_get_coords)(const GdkEvent *, double *, double *);
typedef gboolean (*fn_gdk_event_get_button)(const GdkEvent *, guint *);
typedef gboolean (*fn_gdk_event_get_scroll_deltas)(const GdkEvent *, double *, double *);
typedef gboolean (*fn_gdk_event_get_scroll_direction)(const GdkEvent *, int *);
static fn_gdk_event_get_event_type gdk_event_get_event_type = nullptr;
static fn_gdk_event_get_keyval gdk_event_get_keyval = nullptr;
static fn_gdk_event_get_state gdk_event_get_state = nullptr;
static fn_gdk_event_get_coords gdk_event_get_coords = nullptr;
static fn_gdk_event_get_button gdk_event_get_button = nullptr;
static fn_gdk_event_get_scroll_deltas gdk_event_get_scroll_deltas = nullptr;
static fn_gdk_event_get_scroll_direction gdk_event_get_scroll_direction = nullptr;

/* GdkEventType / GdkModifierType / GdkScrollDirection values from GDK3 */
enum { GDK_EV_BUTTON_PRESS = 4, GDK_EV_BUTTON_RELEASE = 7,
       GDK_EV_KEY_PRESS = 8, GDK_EV_SCROLL = 26 };
enum { GDK_M_SHIFT = 1, GDK_M_LOCK = 2, GDK_M_CONTROL = 4, GDK_M_MOD1 = 8 };
enum { GDK_SCROLL_UP = 0, GDK_SCROLL_DOWN = 1, GDK_SCROLL_LEFT = 2,
       GDK_SCROLL_RIGHT = 3, GDK_SCROLL_SMOOTH = 4 };

/* Convert a GDK keyval to the corresponding SDL keycode.  FT2 note entry uses
   physical scancodes, and SDL_GetScancodeFromKey() maps these back to the
   standard US QWERTY key positions regardless of the active XKB layout. */
static int gdkKeyvalToSDL(guint kv)
{
    if (kv >= 0x20 && kv <= 0x7e) return (int)kv; /* ASCII letters/digits/punct */
    if (kv >= 0xff08 && kv <= 0xff09) return (kv == 0xff08) ? SDLK_BACKSPACE : SDLK_TAB;
    if (kv == 0xff0d) return SDLK_RETURN;
    if (kv == 0xff1b) return SDLK_ESCAPE;
    if (kv == 0xff20) return SDLK_BACKQUOTE;
    if (kv == 0xff50) return SDLK_HOME;
    if (kv == 0xff51) return SDLK_LEFT;
    if (kv == 0xff52) return SDLK_UP;
    if (kv == 0xff53) return SDLK_RIGHT;
    if (kv == 0xff54) return SDLK_DOWN;
    if (kv == 0xff55) return SDLK_PAGEUP;
    if (kv == 0xff56) return SDLK_PAGEDOWN;
    if (kv == 0xff57) return SDLK_END;
    if (kv == 0xff63) return SDLK_INSERT;
    if (kv == 0xffff) return SDLK_DELETE;
    if (kv >= 0xffbe && kv <= 0xffc9) return SDLK_F1 + (int)(kv - 0xffbe);
    if (kv == 0xffe1) return SDLK_LSHIFT;
    if (kv == 0xffe2) return SDLK_RSHIFT;
    if (kv == 0xffe3) return SDLK_LCTRL;
    if (kv == 0xffe4) return SDLK_RCTRL;
    if (kv == 0xffe9) return SDLK_LALT;
    if (kv == 0xffea) return SDLK_RALT;
    if (kv >= 0xffb0 && kv <= 0xffb9) return SDLK_KP_0 + (int)(kv - 0xffb0);
    if (kv == 0xffaa) return SDLK_KP_MULTIPLY;
    if (kv == 0xffab) return SDLK_KP_PLUS;
    if (kv == 0xffac) return SDLK_KP_MINUS;
    if (kv == 0xffad) return SDLK_KP_DIVIDE;
    if (kv == 0xffae) return SDLK_KP_DECIMAL;
    if (kv == 0xffaf) return SDLK_KP_ENTER;
    if (kv == 0xff5b || kv == 0xff5d) return SDLK_LEFTPAREN; /* unused */
    return 0;
}
static int gdkStateToSDL(guint st)
{
    int m = 0;
    if (st & GDK_M_SHIFT)   m |= KMOD_SHIFT;
    if (st & GDK_M_CONTROL) m |= KMOD_LCTRL;
    if (st & GDK_M_MOD1)    m |= KMOD_LALT;
    if (st & GDK_M_LOCK)    m |= KMOD_CAPS;
    return m;
}

struct GtkTextIter { gpointer dummy[12]; };

#define GTK_DECL(ret, name, args) typedef ret (*fn_##name) args; static fn_##name name = nullptr

namespace NativeUI {

/* ---- Canvas input event queue (shared by both backends) ---------------- */
static std::vector<CanvasEvent> g_canvasEvents;
void pushCanvasEvent(const CanvasEvent &ev) { g_canvasEvents.push_back(ev); }
bool popCanvasEvent(CanvasEvent &out)
{
    if (g_canvasEvents.empty()) return false;
    out = g_canvasEvents.front();
    g_canvasEvents.erase(g_canvasEvents.begin());
    return true;
}
void clearCanvasEvents() { g_canvasEvents.clear(); }

typedef void cairo_t;
typedef void cairo_surface_t;
static void *hGtk = nullptr, *hGdk = nullptr, *hGobj = nullptr, *hGlib = nullptr, *hCairo = nullptr, *hPixbuf = nullptr;
static bool g_ready = false;

GTK_DECL(gboolean, gtk_init_check, (int *, char ***));
GTK_DECL(GtkWidget *, gtk_window_new, (int));
GTK_DECL(void, gtk_window_set_title, (GtkWindow *, const char *));
GTK_DECL(void, gtk_window_set_default_size, (GtkWindow *, int, int));
GTK_DECL(void, gtk_window_set_position, (GtkWindow *, int));
GTK_DECL(void, gtk_widget_show_all, (GtkWidget *));
GTK_DECL(void, gtk_widget_show, (GtkWidget *));
GTK_DECL(void, gtk_widget_hide, (GtkWidget *));
GTK_DECL(void, gtk_widget_destroy, (GtkWidget *));
GTK_DECL(gboolean, gtk_widget_get_visible, (GtkWidget *));
GTK_DECL(void, gtk_widget_realize, (GtkWidget *));
GTK_DECL(GdkWindow *, gtk_widget_get_window, (GtkWidget *));
GTK_DECL(void, gtk_widget_set_app_paintable, (GtkWidget *, gboolean));
GTK_DECL(void, gtk_widget_add_events, (GtkWidget *, gint));
GTK_DECL(void, gtk_widget_set_can_focus, (GtkWidget *, gboolean));
GTK_DECL(void, gtk_widget_grab_focus, (GtkWidget *));
GTK_DECL(void, gtk_widget_queue_draw, (GtkWidget *));
GTK_DECL(void, gtk_widget_draw, (GtkWidget *, cairo_t *));
GTK_DECL(void, gtk_widget_set_sensitive, (GtkWidget *, gboolean));
GTK_DECL(void, gtk_widget_set_size_request, (GtkWidget *, int, int));
GTK_DECL(void, gtk_widget_set_halign, (GtkWidget *, int));
GTK_DECL(void, gtk_widget_set_valign, (GtkWidget *, int));
GTK_DECL(void, gtk_widget_set_hexpand, (GtkWidget *, gboolean));
GTK_DECL(void, gtk_widget_set_vexpand, (GtkWidget *, gboolean));
GTK_DECL(void, gtk_widget_set_margin_start, (GtkWidget *, int));
GTK_DECL(void, gtk_widget_set_margin_end, (GtkWidget *, int));
GTK_DECL(void, gtk_widget_set_margin_top, (GtkWidget *, int));
GTK_DECL(void, gtk_widget_set_margin_bottom, (GtkWidget *, int));
GTK_DECL(void, gtk_widget_get_allocation, (GtkWidget *, GtkAllocation *));
GTK_DECL(gint, gtk_widget_get_allocated_width, (GtkWidget *));
GTK_DECL(gint, gtk_widget_get_allocated_height, (GtkWidget *));
GTK_DECL(void, gtk_container_add, (GtkContainer *, GtkWidget *));
GTK_DECL(void, gtk_container_set_border_width, (GtkContainer *, guint));
GTK_DECL(GtkWidget *, gtk_box_new, (int, int));
GTK_DECL(void, gtk_box_pack_start, (GtkBox *, GtkWidget *, gboolean, gboolean, guint));
GTK_DECL(void, gtk_box_pack_end, (GtkBox *, GtkWidget *, gboolean, gboolean, guint));
GTK_DECL(GtkWidget *, gtk_grid_new, (void));
GTK_DECL(void, gtk_grid_attach, (GtkGrid *, GtkWidget *, int, int, int, int));
GTK_DECL(void, gtk_grid_set_row_spacing, (GtkGrid *, guint));
GTK_DECL(void, gtk_grid_set_column_spacing, (GtkGrid *, guint));
GTK_DECL(GtkWidget *, gtk_menu_bar_new, (void));
GTK_DECL(GtkWidget *, gtk_menu_new, (void));
GTK_DECL(GtkWidget *, gtk_menu_item_new_with_label, (const char *));
GTK_DECL(GtkWidget *, gtk_check_menu_item_new_with_label, (const char *));
GTK_DECL(void, gtk_menu_item_set_submenu, (GtkMenuItem *, GtkWidget *));
GTK_DECL(void, gtk_menu_shell_append, (GtkMenuShell *, GtkWidget *));
GTK_DECL(void, gtk_check_menu_item_set_active, (GtkWidget *, gboolean));
GTK_DECL(gboolean, gtk_check_menu_item_get_active, (GtkWidget *));
GTK_DECL(GtkWidget *, gtk_separator_menu_item_new, (void));
GTK_DECL(GtkWidget *, gtk_separator_new, (int));
GTK_DECL(GtkWidget *, gtk_button_new_with_label, (const char *));
GTK_DECL(GtkWidget *, gtk_check_button_new_with_label, (const char *));
GTK_DECL(GtkWidget *, gtk_toggle_button_new_with_label, (const char *));
GTK_DECL(gboolean, gtk_toggle_button_get_active, (GtkWidget *));
GTK_DECL(void, gtk_toggle_button_set_active, (GtkWidget *, gboolean));
GTK_DECL(GtkWidget *, gtk_label_new, (const char *));
GTK_DECL(void, gtk_label_set_text, (GtkWidget *, const char *));
GTK_DECL(void, gtk_label_set_xalign, (GtkWidget *, float));
GTK_DECL(GtkWidget *, gtk_entry_new, (void));
GTK_DECL(void, gtk_entry_set_width_chars, (GtkEntry *, int));
GTK_DECL(const char *, gtk_entry_get_text, (GtkEntry *));
GTK_DECL(void, gtk_entry_set_text, (GtkEntry *, const char *));
GTK_DECL(GtkWidget *, gtk_combo_box_text_new, (void));
GTK_DECL(void, gtk_combo_box_text_append_text, (GtkComboBoxText *, const char *));
GTK_DECL(gint, gtk_combo_box_get_active, (GtkComboBox *));
GTK_DECL(void, gtk_combo_box_set_active, (GtkComboBox *, gint));
GTK_DECL(GtkWidget *, gtk_scale_new_with_range, (int, double, double, double));
GTK_DECL(void, gtk_scale_set_draw_value, (GtkScale *, gboolean));
GTK_DECL(double, gtk_range_get_value, (GtkWidget *));
GTK_DECL(void, gtk_range_set_value, (GtkWidget *, double));
GTK_DECL(GtkWidget *, gtk_spin_button_new_with_range, (double, double, double));
GTK_DECL(double, gtk_spin_button_get_value, (GtkSpinButton *));
GTK_DECL(void, gtk_spin_button_set_value, (GtkSpinButton *, double));
GTK_DECL(void, gtk_spin_button_set_digits, (GtkSpinButton *, guint));
GTK_DECL(GtkWidget *, gtk_notebook_new, (void));
GTK_DECL(gint, gtk_notebook_append_page, (GtkNotebook *, GtkWidget *, GtkWidget *));
GTK_DECL(gint, gtk_notebook_get_current_page, (GtkNotebook *));
GTK_DECL(void, gtk_notebook_set_current_page, (GtkNotebook *, gint));
GTK_DECL(GtkWidget *, gtk_scrolled_window_new, (void *, void *));
GTK_DECL(void, gtk_scrolled_window_set_policy, (GtkWidget *, int, int));
GTK_DECL(GtkWidget *, gtk_text_view_new, (void));
GTK_DECL(void, gtk_text_view_set_editable, (GtkTextView *, gboolean));
GTK_DECL(void, gtk_text_view_set_monospace, (GtkTextView *, gboolean));
GTK_DECL(void, gtk_text_view_scroll_to_iter, (GtkTextView *, GtkTextIter *, double, gboolean, double, double));
GTK_DECL(GtkTextBuffer *, gtk_text_view_get_buffer, (GtkTextView *));
GTK_DECL(void, gtk_text_buffer_get_end_iter, (GtkTextBuffer *, GtkTextIter *));
GTK_DECL(void, gtk_text_buffer_insert, (GtkTextBuffer *, GtkTextIter *, const char *, gint));
GTK_DECL(void, gtk_text_buffer_set_text, (GtkTextBuffer *, const char *, gint));
GTK_DECL(GtkWidget *, gtk_drawing_area_new, (void));
GTK_DECL(GtkWidget *, gtk_file_chooser_dialog_new, (const char *, GtkWindow *, int,
                                                    const char *, ...));
GTK_DECL(gchar *, gtk_file_chooser_get_filename, (GtkFileChooser *));
GTK_DECL(gint, gtk_dialog_run, (void *));
GTK_DECL(GtkWidget *, gtk_message_dialog_new, (GtkWindow *, int, int, int, const char *, ...));
GTK_DECL(void, gtk_main_iteration_do, (gboolean));

#undef GTK_DECL
typedef guint (*fn_g_signal_connect_data)(gpointer, const char *, GCallback, gpointer, GDestroyNotify, int);
typedef void (*fn_g_object_unref)(gpointer);
typedef gboolean (*fn_g_main_context_pending)(GMainContext *);
typedef gboolean (*fn_g_main_context_iteration)(GMainContext *, gboolean);
typedef void (*fn_g_free)(gpointer);
static fn_g_signal_connect_data g_signal_connect_data = nullptr;
static fn_g_object_unref g_object_unref = nullptr;
static fn_g_main_context_pending g_main_context_pending = nullptr;
static fn_g_main_context_iteration g_main_context_iteration = nullptr;
static fn_g_free g_free = nullptr;
typedef uint32_t (*fn_gdk_x11_window_get_xid)(GdkWindow *);
static fn_gdk_x11_window_get_xid gdk_x11_window_get_xid = nullptr;
typedef cairo_surface_t *(*fn_cairo_image_surface_create_for_data)(unsigned char *, int, int, int, int);
typedef void (*fn_cairo_set_source_surface)(cairo_t *, cairo_surface_t *, double, double);
typedef void (*fn_cairo_paint)(cairo_t *);
typedef void (*fn_cairo_surface_destroy)(cairo_surface_t *);
static fn_cairo_image_surface_create_for_data cairo_image_surface_create_for_data = nullptr;
static fn_cairo_set_source_surface cairo_set_source_surface = nullptr;
static fn_cairo_paint cairo_paint = nullptr;
static fn_cairo_surface_destroy cairo_surface_destroy = nullptr;
typedef int (*fn_cairo_surface_write_to_png)(cairo_surface_t *, const char *);
static fn_cairo_surface_write_to_png cairo_surface_write_to_png = nullptr;
typedef void (*fn_cairo_save)(cairo_t *);
typedef void (*fn_cairo_restore)(cairo_t *);
typedef void (*fn_cairo_translate)(cairo_t *, double, double);
typedef void (*fn_cairo_scale)(cairo_t *, double, double);
typedef void (*fn_cairo_destroy)(cairo_t *);
typedef cairo_t *(*fn_gdk_cairo_create)(GdkWindow *);
static fn_cairo_save cairo_save = nullptr;
static fn_cairo_restore cairo_restore = nullptr;
static fn_cairo_translate cairo_translate = nullptr;
static fn_cairo_scale cairo_scale = nullptr;
static fn_cairo_destroy cairo_destroy = nullptr;
static fn_gdk_cairo_create gdk_cairo_create = nullptr;
typedef void *(*fn_gdk_pixbuf_get_from_window)(GdkWindow *, int, int, int, int);
typedef int (*fn_gdk_pixbuf_save)(void *, const char *, const char *, void *, ...);
static fn_gdk_pixbuf_get_from_window gdk_pixbuf_get_from_window = nullptr;
static fn_gdk_pixbuf_save gdk_pixbuf_save = nullptr;

static std::vector<Window *> g_windows;

#define LOAD(lib, sym) sym = (fn_##sym) dlsym(lib, #sym); if (!sym) { fprintf(stderr, "[nativeui] missing %s\n", #sym); return false; }

static bool loadSymbols()
{
    hGtk = dlopen("libgtk-3.so.0", RTLD_LAZY | RTLD_GLOBAL);
    hGdk = dlopen("libgdk-3.so.0", RTLD_LAZY | RTLD_GLOBAL);
    hGobj = dlopen("libgobject-2.0.so.0", RTLD_LAZY | RTLD_GLOBAL);
    hGlib = dlopen("libglib-2.0.so.0", RTLD_LAZY | RTLD_GLOBAL);
    hCairo = dlopen("libcairo.so.2", RTLD_LAZY | RTLD_GLOBAL);
    if (!hGtk || !hGdk || !hGobj || !hGlib || !hCairo) {
        fprintf(stderr, "[nativeui] dlopen GTK3 failed: %s\n", dlerror());
        return false;
    }
    LOAD(hGtk, gtk_init_check);
    LOAD(hGtk, gtk_window_new);
    LOAD(hGtk, gtk_window_set_title);
    LOAD(hGtk, gtk_window_set_default_size);
    LOAD(hGtk, gtk_window_set_position);
    LOAD(hGtk, gtk_widget_show_all);
    LOAD(hGtk, gtk_widget_show);
    LOAD(hGtk, gtk_widget_hide);
    LOAD(hGtk, gtk_widget_destroy);
    LOAD(hGtk, gtk_widget_get_visible);
    LOAD(hGtk, gtk_widget_realize);
    LOAD(hGtk, gtk_widget_get_window);
    LOAD(hGtk, gtk_widget_set_app_paintable);
    LOAD(hGtk, gtk_widget_add_events);
    LOAD(hGtk, gtk_widget_set_can_focus);
    LOAD(hGtk, gtk_widget_grab_focus);
    LOAD(hGtk, gtk_widget_queue_draw);
    LOAD(hGtk, gtk_widget_draw);
    LOAD(hGtk, gtk_widget_set_sensitive);
    LOAD(hGtk, gtk_widget_set_size_request);
    LOAD(hGtk, gtk_widget_set_halign);
    LOAD(hGtk, gtk_widget_set_valign);
    LOAD(hGtk, gtk_widget_set_hexpand);
    LOAD(hGtk, gtk_widget_set_vexpand);
    LOAD(hGtk, gtk_widget_set_margin_start);
    LOAD(hGtk, gtk_widget_set_margin_end);
    LOAD(hGtk, gtk_widget_set_margin_top);
    LOAD(hGtk, gtk_widget_set_margin_bottom);
    LOAD(hGtk, gtk_widget_get_allocation);
    LOAD(hGtk, gtk_widget_get_allocated_width);
    LOAD(hGtk, gtk_widget_get_allocated_height);
    LOAD(hGtk, gtk_container_add);
    LOAD(hGtk, gtk_container_set_border_width);
    LOAD(hGtk, gtk_box_new);
    LOAD(hGtk, gtk_box_pack_start);
    LOAD(hGtk, gtk_box_pack_end);
    LOAD(hGtk, gtk_grid_new);
    LOAD(hGtk, gtk_grid_attach);
    LOAD(hGtk, gtk_grid_set_row_spacing);
    LOAD(hGtk, gtk_grid_set_column_spacing);
    LOAD(hGtk, gtk_menu_bar_new);
    LOAD(hGtk, gtk_menu_new);
    LOAD(hGtk, gtk_menu_item_new_with_label);
    LOAD(hGtk, gtk_check_menu_item_new_with_label);
    LOAD(hGtk, gtk_menu_item_set_submenu);
    LOAD(hGtk, gtk_menu_shell_append);
    LOAD(hGtk, gtk_check_menu_item_set_active);
    LOAD(hGtk, gtk_check_menu_item_get_active);
    LOAD(hGtk, gtk_separator_menu_item_new);
    LOAD(hGtk, gtk_separator_new);
    LOAD(hGtk, gtk_button_new_with_label);
    LOAD(hGtk, gtk_check_button_new_with_label);
    LOAD(hGtk, gtk_toggle_button_new_with_label);
    LOAD(hGtk, gtk_toggle_button_get_active);
    LOAD(hGtk, gtk_toggle_button_set_active);
    LOAD(hGtk, gtk_label_new);
    LOAD(hGtk, gtk_label_set_text);
    LOAD(hGtk, gtk_label_set_xalign);
    LOAD(hGtk, gtk_entry_new);
    LOAD(hGtk, gtk_entry_set_width_chars);
    LOAD(hGtk, gtk_entry_get_text);
    LOAD(hGtk, gtk_entry_set_text);
    LOAD(hGtk, gtk_combo_box_text_new);
    LOAD(hGtk, gtk_combo_box_text_append_text);
    LOAD(hGtk, gtk_combo_box_get_active);
    LOAD(hGtk, gtk_combo_box_set_active);
    LOAD(hGtk, gtk_scale_new_with_range);
    LOAD(hGtk, gtk_scale_set_draw_value);
    LOAD(hGtk, gtk_range_get_value);
    LOAD(hGtk, gtk_range_set_value);
    LOAD(hGtk, gtk_spin_button_new_with_range);
    LOAD(hGtk, gtk_spin_button_get_value);
    LOAD(hGtk, gtk_spin_button_set_value);
    LOAD(hGtk, gtk_spin_button_set_digits);
    LOAD(hGtk, gtk_notebook_new);
    LOAD(hGtk, gtk_notebook_append_page);
    LOAD(hGtk, gtk_notebook_get_current_page);
    LOAD(hGtk, gtk_notebook_set_current_page);
    LOAD(hGtk, gtk_scrolled_window_new);
    LOAD(hGtk, gtk_scrolled_window_set_policy);
    LOAD(hGtk, gtk_text_view_new);
    LOAD(hGtk, gtk_text_view_set_editable);
    LOAD(hGtk, gtk_text_view_set_monospace);
    LOAD(hGtk, gtk_text_view_scroll_to_iter);
    LOAD(hGtk, gtk_text_view_get_buffer);
    LOAD(hGtk, gtk_text_buffer_get_end_iter);
    LOAD(hGtk, gtk_text_buffer_insert);
    LOAD(hGtk, gtk_text_buffer_set_text);
    LOAD(hGtk, gtk_drawing_area_new);
    LOAD(hGtk, gtk_file_chooser_dialog_new);
    LOAD(hGtk, gtk_file_chooser_get_filename);
    LOAD(hGtk, gtk_dialog_run);
    LOAD(hGtk, gtk_message_dialog_new);
    LOAD(hGtk, gtk_main_iteration_do);

    g_signal_connect_data = (fn_g_signal_connect_data)dlsym(hGobj, "g_signal_connect_data");
    g_object_unref = (fn_g_object_unref)dlsym(hGobj, "g_object_unref");
    g_main_context_pending = (fn_g_main_context_pending)dlsym(hGlib, "g_main_context_pending");
    g_main_context_iteration = (fn_g_main_context_iteration)dlsym(hGlib, "g_main_context_iteration");
    g_free = (fn_g_free)dlsym(hGlib, "g_free");
    gdk_x11_window_get_xid = (fn_gdk_x11_window_get_xid)dlsym(hGdk, "gdk_x11_window_get_xid");
    gdk_event_get_event_type = (fn_gdk_event_get_event_type)dlsym(hGdk, "gdk_event_get_event_type");
    gdk_event_get_keyval = (fn_gdk_event_get_keyval)dlsym(hGdk, "gdk_event_get_keyval");
    gdk_event_get_state = (fn_gdk_event_get_state)dlsym(hGdk, "gdk_event_get_state");
    gdk_event_get_coords = (fn_gdk_event_get_coords)dlsym(hGdk, "gdk_event_get_coords");
    gdk_event_get_button = (fn_gdk_event_get_button)dlsym(hGdk, "gdk_event_get_button");
    gdk_event_get_scroll_deltas = (fn_gdk_event_get_scroll_deltas)dlsym(hGdk, "gdk_event_get_scroll_deltas");
    gdk_event_get_scroll_direction = (fn_gdk_event_get_scroll_direction)dlsym(hGdk, "gdk_event_get_scroll_direction");
    if (!gtk_widget_add_events || !gtk_widget_set_can_focus || !gtk_widget_grab_focus ||
        !gdk_event_get_event_type || !gdk_event_get_keyval || !gdk_event_get_state ||
        !gdk_event_get_coords || !gdk_event_get_button)
        fprintf(stderr, "[nativeui] missing GTK input symbols\n");
    cairo_image_surface_create_for_data = (fn_cairo_image_surface_create_for_data)dlsym(hCairo, "cairo_image_surface_create_for_data");
    cairo_set_source_surface = (fn_cairo_set_source_surface)dlsym(hCairo, "cairo_set_source_surface");
    cairo_paint = (fn_cairo_paint)dlsym(hCairo, "cairo_paint");
    cairo_surface_destroy = (fn_cairo_surface_destroy)dlsym(hCairo, "cairo_surface_destroy");
    cairo_surface_write_to_png = (fn_cairo_surface_write_to_png)dlsym(hCairo, "cairo_surface_write_to_png");
    cairo_save = (fn_cairo_save)dlsym(hCairo, "cairo_save");
    cairo_restore = (fn_cairo_restore)dlsym(hCairo, "cairo_restore");
    cairo_translate = (fn_cairo_translate)dlsym(hCairo, "cairo_translate");
    cairo_scale = (fn_cairo_scale)dlsym(hCairo, "cairo_scale");
    cairo_destroy = (fn_cairo_destroy)dlsym(hCairo, "cairo_destroy");
    gdk_cairo_create = (fn_gdk_cairo_create)dlsym(hGdk, "gdk_cairo_create");
    gdk_pixbuf_get_from_window = (fn_gdk_pixbuf_get_from_window)dlsym(hGdk, "gdk_pixbuf_get_from_window");
    hPixbuf = dlopen("libgdk_pixbuf-2.0.so.0", RTLD_LAZY | RTLD_GLOBAL);
    gdk_pixbuf_save = hPixbuf ? (fn_gdk_pixbuf_save)dlsym(hPixbuf, "gdk_pixbuf_save") : nullptr;
    if (!g_signal_connect_data || !g_main_context_iteration ||
        !cairo_image_surface_create_for_data || !cairo_set_source_surface ||
        !cairo_paint || !cairo_surface_destroy) {
        fprintf(stderr, "[nativeui] missing glib/cairo symbols\n");
        return false;
    }
    return true;
}
#undef LOAD

class GtkWin;
struct SignalCtx {
    GtkWin *win;
    int id;
    int group;
    int kind; // 0 = primary, 1 = slider numeric spin companion
};

class GtkWin : public Window {
public:
    WindowSpec spec;
    Callbacks cb;
    GtkWidget *win = nullptr;
    GtkWidget *canvas = nullptr;
    GtkWidget *status = nullptr;
    GtkWidget *notebook = nullptr;
    GtkTextBuffer *logBuf = nullptr;
    GtkWidget *logView = nullptr;
    bool logFollow = true;
    std::map<int, GtkWidget *> menuById;
    std::map<int, GtkWidget *> toolById;
    std::map<int, GtkWidget *> ctrlById;   // primary widget per control id
    std::map<int, GtkWidget *> spinById;   // slider numeric spin companion
    std::map<int, std::pair<int, int>> sliderRange;
    std::map<int, int> toolKind;
    std::map<int, std::vector<GtkWidget *>> radioGroups;
    std::vector<SignalCtx *> contexts;
    std::vector<unsigned char> frameBuf;
    int frameW = 0, frameH = 0, framePitch = 0;
    int currentTab = 0;
    bool visible = true;
    bool closing = false;
    bool syncing = false; // suppress feedback while programmatically updating widgets

    GtkWin(const WindowSpec &s, const Callbacks &c) : spec(s), cb(c) {}
    ~GtkWin() override
    {
        for (auto *p : contexts) delete p;
        contexts.clear();
    }

    SignalCtx *ctx(int id, int group = 0, int kind = 0)
    {
        SignalCtx *p = new SignalCtx{this, id, group, kind};
        contexts.push_back(p);
        return p;
    }

    void show(bool v) override
    {
        visible = v;
        if (v) gtk_widget_show_all(win);
        else gtk_widget_hide(win);
    }
    bool isVisible() const override { return visible && gtk_widget_get_visible(win); }
    void close() override { closing = true; gtk_widget_destroy(win); }
    void setTitle(const char *t) override { gtk_window_set_title((GtkWindow *)win, t); }
    void *canvasHandle() override { return nullptr; }
    bool usesExternalCanvas() const override { return true; }
    void setCanvasPixels(const void *pixels, int w, int h, int pitch) override
    {
        if (!pixels || w <= 0 || h <= 0 || pitch <= 0) return;
        frameW = w; frameH = h; framePitch = pitch;
        if ((int)frameBuf.size() < pitch * h) frameBuf.resize((size_t)pitch * h);
        memcpy(frameBuf.data(), pixels, (size_t)pitch * h);
        if (getenv("FT2SCOPE_SHOT")) {
            static int n = 0; static bool done = false;
            if (++n > 60 && !done && cairo_surface_write_to_png) {
                done = true;
                cairo_surface_t *surf = cairo_image_surface_create_for_data(
                    frameBuf.data(), 0, frameW, frameH, framePitch);
                cairo_surface_write_to_png(surf, "/tmp/ft2scope_gtk_canvas.png");
                cairo_surface_destroy(surf);
            }
        }
        /* Always schedule a normal GTK "draw" pass.  Relying solely on direct
           painting here breaks whenever the widget allocation and the SDL
           offscreen size differ by even one pixel (scrollbars, WM decoration,
           fractional scaling), which left the main canvas blank on Linux. */
        if (canvas && gtk_widget_queue_draw)
            gtk_widget_queue_draw(canvas);

        /* Immediate direct paint avoids a one-frame lag when there is no
           frame-clock tick.  Scale the surface to the exact widget allocation
           so it never depends on w >= a.width. */
        if (canvas && gtk_widget_get_allocation && gdk_cairo_create &&
            cairo_save && cairo_restore && cairo_scale &&
            cairo_set_source_surface && cairo_paint &&
            cairo_image_surface_create_for_data && cairo_surface_destroy &&
            cairo_destroy) {
            GtkAllocation a = {};
            gtk_widget_get_allocation(canvas, &a);
            GdkWindow *gdkw = gtk_widget_get_window(canvas);
            if (gdkw && a.width > 0 && a.height > 0) {
                cairo_t *cr = gdk_cairo_create(gdkw);
                if (cr) {
                    cairo_surface_t *surf = cairo_image_surface_create_for_data(
                        frameBuf.data(), 0 /* CAIRO_FORMAT_ARGB32 */,
                        frameW, frameH, framePitch);
                    if (surf) {
                        cairo_save(cr);
                        cairo_scale(cr, (double)a.width / frameW,
                                        (double)a.height / frameH);
                        cairo_set_source_surface(cr, surf, 0, 0);
                        cairo_paint(cr);
                        cairo_restore(cr);
                        cairo_surface_destroy(surf);
                    }
                    cairo_destroy(cr);
                }
            }
        }
    }
    static gboolean onCanvasKey(GtkWidget *, GdkEvent *ev, gpointer data)
    {
        GtkWin *self = (GtkWin *)data;
        if (!gdk_event_get_event_type || gdk_event_get_event_type(ev) != GDK_EV_KEY_PRESS)
            return FALSE;
        guint kv = 0, st = 0;
        gdk_event_get_keyval(ev, &kv);
        gdk_event_get_state(ev, &st);
        const int sym = gdkKeyvalToSDL(kv);
        if (!sym) return FALSE;
        CanvasEvent ce;
        ce.type = CanvasEvent::KeyDown;
        ce.windowTag = self->cb.windowTag;
        ce.keySym = sym;
        ce.scanCode = SDL_GetScancodeFromKey((SDL_Keycode)sym);
        ce.mod = gdkStateToSDL(st);
        pushCanvasEvent(ce);
        return TRUE;
    }
    static gboolean onCanvasButton(GtkWidget *widget, GdkEvent *ev, gpointer data)
    {
        GtkWin *self = (GtkWin *)data;
        if (!gdk_event_get_event_type) return FALSE;
        const int type = (int)gdk_event_get_event_type(ev);
        if (type != GDK_EV_BUTTON_PRESS && type != GDK_EV_BUTTON_RELEASE)
            return FALSE;
        double x = 0, y = 0; guint btn = 0, st = 0;
        gdk_event_get_coords(ev, &x, &y);
        gdk_event_get_button(ev, &btn);
        gdk_event_get_state(ev, &st);
        if (gtk_widget_grab_focus) gtk_widget_grab_focus(widget);
        CanvasEvent ce;
        ce.type = (type == GDK_EV_BUTTON_PRESS) ? CanvasEvent::MouseDown : CanvasEvent::MouseUp;
        ce.windowTag = self->cb.windowTag;
        ce.x = (int)x; ce.y = (int)y;
        ce.button = (int)btn;
        ce.mod = gdkStateToSDL(st);
        pushCanvasEvent(ce);
        return TRUE;
    }
    static gboolean onCanvasMotion(GtkWidget *, GdkEvent *ev, gpointer data)
    {
        GtkWin *self = (GtkWin *)data;
        if (!gdk_event_get_coords) return FALSE;
        double x = 0, y = 0; guint st = 0;
        gdk_event_get_coords(ev, &x, &y);
        gdk_event_get_state(ev, &st);
        CanvasEvent ce;
        ce.type = CanvasEvent::MouseMove;
        ce.windowTag = self->cb.windowTag;
        ce.x = (int)x; ce.y = (int)y;
        ce.mod = gdkStateToSDL(st);
        pushCanvasEvent(ce);
        return FALSE;
    }
    static gboolean onCanvasScroll(GtkWidget *, GdkEvent *ev, gpointer data)
    {
        GtkWin *self = (GtkWin *)data;
        if (!gdk_event_get_event_type || gdk_event_get_event_type(ev) != GDK_EV_SCROLL)
            return FALSE;
        guint st = 0;
        gdk_event_get_state(ev, &st);
        int wheel = 0;
        if (gdk_event_get_scroll_deltas) {
            double dx = 0, dy = 0;
            if (gdk_event_get_scroll_deltas(ev, &dx, &dy)) {
                if (dy > 0) wheel = 1;
                else if (dy < 0) wheel = -1;
                else if (dx < 0) wheel = 1;
                else if (dx > 0) wheel = -1;
            }
        }
        if (wheel == 0 && gdk_event_get_scroll_direction) {
            int dir = 0;
            if (gdk_event_get_scroll_direction(ev, &dir)) {
                if (dir == GDK_SCROLL_UP) wheel = 1;
                else if (dir == GDK_SCROLL_DOWN) wheel = -1;
                else if (dir == GDK_SCROLL_LEFT) wheel = 1;
                else if (dir == GDK_SCROLL_RIGHT) wheel = -1;
            }
        }
        if (!wheel) return TRUE;
        CanvasEvent ce;
        ce.type = CanvasEvent::Wheel;
        ce.windowTag = self->cb.windowTag;
        ce.wheel = wheel;
        ce.mod = gdkStateToSDL(st);
        pushCanvasEvent(ce);
        return TRUE;
    }
    static gboolean onCanvasDraw(GtkWidget *widget, cairo_t *cr, gpointer data)
    {
        GtkWin *self = (GtkWin *)data;
        if (self->frameW > 0 && self->frameH > 0 &&
            self->framePitch >= self->frameW * 4 &&
            (int)self->frameBuf.size() >= self->framePitch * self->frameH) {
            cairo_surface_t *surf = cairo_image_surface_create_for_data(
                self->frameBuf.data(), 0 /* CAIRO_FORMAT_ARGB32 */,
                self->frameW, self->frameH, self->framePitch);
            if (surf) {
                const double sx = (double)gtk_widget_get_allocated_width(widget) / self->frameW;
                const double sy = (double)gtk_widget_get_allocated_height(widget) / self->frameH;
                cairo_save(cr);
                if (sx > 0.0 && sy > 0.0) cairo_scale(cr, sx, sy);
                cairo_set_source_surface(cr, surf, 0, 0);
                cairo_paint(cr);
                cairo_restore(cr);
                cairo_surface_destroy(surf);
            }
        }
        return FALSE;
    }
    void getCanvasSize(int &w, int &h) override
    {
        w = canvas ? gtk_widget_get_allocated_width(canvas) : 640;
        h = canvas ? gtk_widget_get_allocated_height(canvas) : 320;
        if (w < 1) w = 640;
        if (h < 1) h = 320;
    }
    void setMenuItem(int id, bool checked, bool enabled) override
    {
        auto it = menuById.find(id);
        if (it != menuById.end()) {
            gtk_check_menu_item_set_active(it->second, checked ? TRUE : FALSE);
            gtk_widget_set_sensitive(it->second, enabled ? TRUE : FALSE);
        }
    }
    void setToolItem(int id, bool checked, int value) override
    {
        auto it = toolById.find(id);
        auto kt = toolKind.find(id);
        if (it == toolById.end() || kt == toolKind.end()) return;
        syncing = true;
        if (kt->second == 1) gtk_toggle_button_set_active(it->second, checked ? TRUE : FALSE);
        else if (kt->second == 2) gtk_combo_box_set_active((GtkComboBox *)it->second, value);
        syncing = false;
    }
    void setControl(int id, int value, const char *text) override
    {
        auto it = ctrlById.find(id);
        if (it == ctrlById.end()) return;
        GtkWidget *w = it->second;
        syncing = true;
        for (const auto &p : spec.panels)
            for (const auto &c : p.controls)
                if (c.id == id) {
                    switch (c.kind) {
                        case CtrlKind::Check:
                        case CtrlKind::Radio:
                            gtk_toggle_button_set_active(w, value ? TRUE : FALSE); break;
                        case CtrlKind::Combo:
                            gtk_combo_box_set_active((GtkComboBox *)w, value); break;
                        case CtrlKind::Slider: {
                            double v = (double)value;
                            if (v < c.min) v = c.min;
                            if (v > c.max) v = c.max;
                            gtk_range_set_value(w, v);
                            auto sp = spinById.find(id);
                            if (sp != spinById.end()) gtk_spin_button_set_value((GtkSpinButton *)sp->second, v);
                            break;
                        }
                        case CtrlKind::Entry:
                            if (text) gtk_entry_set_text((GtkEntry *)w, text); break;
                        default: break;
                    }
                    syncing = false;
                    return;
                }
        syncing = false;
    }
    int getControlValue(int id) const override
    {
        auto it = ctrlById.find(id);
        if (it == ctrlById.end()) return 0;
        GtkWidget *w = it->second;
        for (const auto &p : spec.panels)
            for (const auto &c : p.controls)
                if (c.id == id) {
                    switch (c.kind) {
                        case CtrlKind::Check:
                        case CtrlKind::Radio:
                            return gtk_toggle_button_get_active(w) ? 1 : 0;
                        case CtrlKind::Combo:
                            return gtk_combo_box_get_active((GtkComboBox *)w);
                        case CtrlKind::Slider:
                            return (int)gtk_range_get_value(w);
                        default: return 0;
                    }
                }
        return 0;
    }
    const char *getControlText(int id) const override
    {
        auto it = ctrlById.find(id);
        if (it == ctrlById.end()) return "";
        for (const auto &p : spec.panels)
            for (const auto &c : p.controls)
                if (c.id == id && c.kind == CtrlKind::Entry)
                    return gtk_entry_get_text((GtkEntry *)it->second);
        return "";
    }
    void setControlEnabled(int id, bool enabled) override
    {
        auto it = ctrlById.find(id);
        if (it != ctrlById.end()) gtk_widget_set_sensitive(it->second, enabled ? TRUE : FALSE);
        auto sp = spinById.find(id);
        if (sp != spinById.end()) gtk_widget_set_sensitive(sp->second, enabled ? TRUE : FALSE);
    }
    void setStatus(const char *text) override
    {
        if (status) gtk_label_set_text(status, text);
    }
    void appendLog(const char *text, int level) override
    {
        (void)level;
        if (!logBuf) return;
        GtkTextIter it;
        gtk_text_buffer_get_end_iter(logBuf, &it);
        gtk_text_buffer_insert(logBuf, &it, text, -1);
        if (logFollow && logView && gtk_text_view_scroll_to_iter) {
            GtkTextIter end;
            gtk_text_buffer_get_end_iter(logBuf, &end);
            gtk_text_view_scroll_to_iter((GtkTextView *)logView, &end, 0.0, FALSE, 0.0, 0.0);
        }
    }
    void clearLog() override
    {
        if (logBuf) gtk_text_buffer_set_text(logBuf, "", 0);
    }
    void setLogFollow(bool on) override { logFollow = on; }
    int activeTab() const override
    {
        return notebook ? gtk_notebook_get_current_page(notebook) : currentTab;
    }
    void setActiveTab(int idx) override
    {
        currentTab = idx;
        if (notebook) gtk_notebook_set_current_page(notebook, idx);
    }

    void buildMenu(GtkWidget *vbox)
    {
        if (!spec.hasMenu) return;
        GtkWidget *bar = gtk_menu_bar_new();
        gtk_box_pack_start((GtkBox *)vbox, bar, FALSE, FALSE, 0);
        for (const auto &root : spec.menu.roots) {
            GtkWidget *rootItem = gtk_menu_item_new_with_label(root.label.c_str());
            GtkWidget *sub = gtk_menu_new();
            for (const auto &item : root.children) addMenu(sub, item);
            gtk_menu_item_set_submenu((GtkMenuItem *)rootItem, sub);
            gtk_menu_shell_append((GtkMenuShell *)bar, rootItem);
        }
    }
    void addMenu(GtkWidget *sub, const MenuItem &item)
    {
        if (item.id == 0 && item.label.empty()) {
            gtk_menu_shell_append((GtkMenuShell *)sub, gtk_separator_menu_item_new());
            return;
        }
        GtkWidget *mi = nullptr;
        if (item.checkable) {
            mi = gtk_check_menu_item_new_with_label(item.label.c_str());
            gtk_check_menu_item_set_active(mi, item.checked ? TRUE : FALSE);
            menuById[item.id] = mi;
        } else if (!item.children.empty()) {
            std::string lbl = item.label + (item.accel.empty() ? "" : ("  " + item.accel));
            mi = gtk_menu_item_new_with_label(lbl.c_str());
            GtkWidget *child = gtk_menu_new();
            for (const auto &ch : item.children) addMenu(child, ch);
            gtk_menu_item_set_submenu((GtkMenuItem *)mi, child);
        } else {
            std::string lbl = item.label + (item.accel.empty() ? "" : ("  " + item.accel));
            mi = gtk_menu_item_new_with_label(lbl.c_str());
        }
        gtk_widget_set_sensitive(mi, item.enabled ? TRUE : FALSE);
        gtk_menu_shell_append((GtkMenuShell *)sub, mi);
        if (item.id && item.checkable)
            g_signal_connect_data(mi, "toggled", (GCallback)onMenuToggled, ctx(item.id), nullptr, 0);
        else if (item.id)
            g_signal_connect_data(mi, "activate", (GCallback)onSimple, ctx(item.id), nullptr, 0);
    }

    void buildToolbar(GtkWidget *vbox)
    {
        if (!spec.hasToolbar) return;
        GtkWidget *bar = gtk_box_new(0 /* horizontal */, 4);
        gtk_box_pack_start((GtkBox *)vbox, bar, FALSE, FALSE, 0);
        for (const auto &t : spec.toolbar) {
            GtkWidget *w = nullptr;
            if (t.kind == ToolItem::Separator) {
                w = gtk_separator_new(1 /* vertical */);
                gtk_box_pack_start((GtkBox *)bar, w, FALSE, FALSE, 3);
                continue;
            }
            if (t.kind == ToolItem::Button) {
                w = gtk_button_new_with_label(t.label.c_str());
                toolKind[t.id] = 0;
                g_signal_connect_data(w, "clicked", (GCallback)onSimple, ctx(t.id), nullptr, 0);
            } else if (t.kind == ToolItem::Check) {
                w = gtk_check_button_new_with_label(t.label.c_str());
                gtk_toggle_button_set_active(w, t.checked ? TRUE : FALSE);
                toolKind[t.id] = 1;
                g_signal_connect_data(w, "toggled", (GCallback)onToggled, ctx(t.id), nullptr, 0);
            } else if (t.kind == ToolItem::Combo) {
                w = gtk_combo_box_text_new();
                for (const auto &s : t.items)
                    gtk_combo_box_text_append_text((GtkComboBoxText *)w, s.c_str());
                gtk_combo_box_set_active((GtkComboBox *)w, t.value);
                toolKind[t.id] = 2;
                g_signal_connect_data(w, "changed", (GCallback)onChanged, ctx(t.id), nullptr, 0);
            } else {
                w = gtk_label_new(t.text.c_str());
            }
            gtk_box_pack_start((GtkBox *)bar, w, FALSE, FALSE, 0);
            if (t.id) toolById[t.id] = w;
        }
    }

    static GtkWidget *makeLabel(const char *text, bool left = false, int width = 0)
    {
        GtkWidget *l = gtk_label_new(text);
        if (left) gtk_label_set_xalign(l, 0.0f);
        if (width > 0) gtk_widget_set_size_request(l, width, -1);
        gtk_widget_set_valign(l, 1 /* GTK_ALIGN_CENTER */);
        return l;
    }

    void attachControl(GtkGrid *grid, int &row, const Control &c)
    {
        const int kLabelW = 195;
        switch (c.kind) {
            case CtrlKind::Label: {
                GtkWidget *l = makeLabel(c.label.c_str(), true, 0);
                gtk_grid_attach(grid, l, 0, row++, 2, 1);
                return;
            }
            case CtrlKind::Group: {
                if (row > 0) {
                    GtkWidget *sep = gtk_separator_new(0 /* horizontal */);
                    gtk_widget_set_margin_top(sep, 6);
                    gtk_grid_attach(grid, sep, 0, row++, 2, 1);
                }
                std::string s = c.label;
                GtkWidget *l = makeLabel(s.c_str(), true, 0);
                gtk_widget_set_margin_top(l, 3);
                gtk_grid_attach(grid, l, 0, row++, 2, 1);
                return;
            }
            case CtrlKind::Button: {
                GtkWidget *w = gtk_button_new_with_label(c.label.c_str());
                g_signal_connect_data(w, "clicked", (GCallback)onSimple, ctx(c.id), nullptr, 0);
                ctrlById[c.id] = w;
                gtk_grid_attach(grid, w, 0, row++, 2, 1);
                return;
            }
            case CtrlKind::Check: {
                GtkWidget *w = gtk_check_button_new_with_label(c.label.c_str());
                gtk_toggle_button_set_active(w, c.value ? TRUE : FALSE);
                g_signal_connect_data(w, "toggled", (GCallback)onToggled, ctx(c.id), nullptr, 0);
                ctrlById[c.id] = w;
                gtk_grid_attach(grid, w, 0, row++, 2, 1);
                return;
            }
            case CtrlKind::Radio: {
                GtkWidget *w = gtk_check_button_new_with_label(c.label.c_str());
                gtk_toggle_button_set_active(w, c.value ? TRUE : FALSE);
                radioGroups[c.group].push_back(w);
                g_signal_connect_data(w, "toggled", (GCallback)onRadio, ctx(c.id, c.group), nullptr, 0);
                ctrlById[c.id] = w;
                gtk_grid_attach(grid, w, 0, row++, 2, 1);
                return;
            }
            case CtrlKind::Combo: {
                GtkWidget *l = makeLabel(c.label.c_str(), true, kLabelW);
                gtk_grid_attach(grid, l, 0, row, 1, 1);
                GtkWidget *w = gtk_combo_box_text_new();
                for (const auto &s : c.items)
                    gtk_combo_box_text_append_text((GtkComboBoxText *)w, s.c_str());
                gtk_combo_box_set_active((GtkComboBox *)w, c.value);
                g_signal_connect_data(w, "changed", (GCallback)onChanged, ctx(c.id), nullptr, 0);
                gtk_widget_set_hexpand(w, TRUE);
                ctrlById[c.id] = w;
                gtk_grid_attach(grid, w, 1, row++, 1, 1);
                return;
            }
            case CtrlKind::Slider: {
                /* Label | [=====slider=====] [ numeric spin box ] */
                char buf[64];
                snprintf(buf, sizeof(buf), "%s:", c.label.c_str());
                GtkWidget *l = makeLabel(buf, true, kLabelW);
                gtk_grid_attach(grid, l, 0, row, 1, 1);

                GtkWidget *box = gtk_box_new(0, 8);
                GtkWidget *sc = gtk_scale_new_with_range(0, (double)c.min, (double)c.max, 1.0);
                gtk_scale_set_draw_value((GtkScale *)sc, FALSE);
                gtk_range_set_value(sc, (double)c.value);
                gtk_widget_set_hexpand(sc, TRUE);
                gtk_widget_set_size_request(sc, 180, -1);
                g_signal_connect_data(sc, "value-changed", (GCallback)onSliderScale, ctx(c.id), nullptr, 0);

                GtkWidget *sp = gtk_spin_button_new_with_range((double)c.min, (double)c.max, 1.0);
                gtk_spin_button_set_digits((GtkSpinButton *)sp, 0);
                gtk_spin_button_set_value((GtkSpinButton *)sp, (double)c.value);
                gtk_widget_set_size_request(sp, 68, -1);
                g_signal_connect_data(sp, "value-changed", (GCallback)onSliderSpin, ctx(c.id, 0, 1), nullptr, 0);

                gtk_box_pack_start((GtkBox *)box, sc, TRUE, TRUE, 0);
                gtk_box_pack_start((GtkBox *)box, sp, FALSE, FALSE, 0);
                ctrlById[c.id] = sc;
                spinById[c.id] = sp;
                sliderRange[c.id] = { c.min, c.max };
                gtk_grid_attach(grid, box, 1, row++, 1, 1);
                return;
            }
            case CtrlKind::Entry: {
                GtkWidget *l = makeLabel(c.label.c_str(), true, kLabelW);
                gtk_grid_attach(grid, l, 0, row, 1, 1);
                GtkWidget *w = gtk_entry_new();
                gtk_entry_set_text((GtkEntry *)w, c.text.c_str());
                if (c.widthChars > 0) gtk_entry_set_width_chars((GtkEntry *)w, c.widthChars);
                else gtk_widget_set_hexpand(w, TRUE);
                g_signal_connect_data(w, "changed", (GCallback)onChanged, ctx(c.id), nullptr, 0);
                ctrlById[c.id] = w;
                gtk_grid_attach(grid, w, 1, row++, 1, 1);
                return;
            }
            case CtrlKind::Color: {
                GtkWidget *l = makeLabel(c.label.c_str(), true, kLabelW);
                gtk_grid_attach(grid, l, 0, row, 1, 1);
                GtkWidget *w = gtk_button_new_with_label("Change");
                g_signal_connect_data(w, "clicked", (GCallback)onSimple, ctx(c.id), nullptr, 0);
                ctrlById[c.id] = w;
                gtk_grid_attach(grid, w, 1, row++, 1, 1);
                return;
            }
            case CtrlKind::LogText: {
                GtkWidget *sw = gtk_scrolled_window_new(nullptr, nullptr);
                gtk_scrolled_window_set_policy(sw, 1 /* AUTOMATIC */, 1 /* AUTOMATIC */);
                GtkWidget *tv = gtk_text_view_new();
                gtk_text_view_set_editable((GtkTextView *)tv, FALSE);
                gtk_text_view_set_monospace((GtkTextView *)tv, TRUE);
                logView = tv;
                logBuf = gtk_text_view_get_buffer((GtkTextView *)tv);
                gtk_container_add((GtkContainer *)sw, tv);
                gtk_widget_set_hexpand(sw, TRUE);
                gtk_widget_set_vexpand(sw, TRUE);
                gtk_widget_set_size_request(sw, 400, 180);
                ctrlById[c.id] = sw;
                gtk_grid_attach(grid, sw, 0, row++, 2, 1);
                return;
            }
        }
    }

    void buildPanels(GtkWidget *vbox)
    {
        if (spec.panels.empty()) return;
        bool tabbed = spec.panels.size() > 1;
        GtkWidget *target = vbox;
        if (tabbed) {
            notebook = gtk_notebook_new();
            gtk_box_pack_start((GtkBox *)vbox, notebook, TRUE, TRUE, 0);
        }
        for (const auto &p : spec.panels) {
            GtkWidget *sw = gtk_scrolled_window_new(nullptr, nullptr);
            gtk_scrolled_window_set_policy(sw, 1 /* AUTOMATIC */, 1 /* AUTOMATIC */);
            GtkWidget *grid = gtk_grid_new();
            gtk_container_set_border_width((GtkContainer *)grid, 10);
            gtk_grid_set_row_spacing((GtkGrid *)grid, 6);
            gtk_grid_set_column_spacing((GtkGrid *)grid, 12);
            int row = 0;
            for (const auto &c : p.controls)
                attachControl((GtkGrid *)grid, row, c);
            gtk_container_add((GtkContainer *)sw, grid);
            if (tabbed) {
                GtkWidget *lbl = gtk_label_new(p.title.c_str());
                gtk_notebook_append_page(notebook, sw, lbl);
            } else {
                gtk_box_pack_start((GtkBox *)target, sw, TRUE, TRUE, 0);
            }
        }
        if (notebook)
            g_signal_connect_data(notebook, "switch-page", (GCallback)onSwitchPage, ctx(0), nullptr, 0);
        if (spec.hasBottomButtons) {
            GtkWidget *row = gtk_box_new(0, 8);
            for (int i = (int)spec.buttons.size() - 1; i >= 0; i--) {
                const auto &b = spec.buttons[i];
                GtkWidget *w = gtk_button_new_with_label(b.label.c_str());
                g_signal_connect_data(w, "clicked", (GCallback)onSimple, ctx(b.id), nullptr, 0);
                if (b.id) ctrlById[b.id] = w;
                gtk_box_pack_end((GtkBox *)row, w, FALSE, FALSE, 0);
            }
            gtk_widget_set_margin_top(row, 6);
            gtk_box_pack_end((GtkBox *)vbox, row, FALSE, FALSE, 0);
        }
    }

    /* ---- GTK signal trampolines -------------------------------------- */
    static void onSimple(GtkWidget *, gpointer data)
    {
        SignalCtx *c = (SignalCtx *)data;
        if (c->win->syncing) return;
        if (c->win->cb.onCommand) c->win->cb.onCommand(c->id, 1, nullptr, c->win->cb.user);
    }
    static void onMenuToggled(GtkWidget *w, gpointer data)
    {
        SignalCtx *c = (SignalCtx *)data;
        if (c->win->syncing) return;
        if (c->win->cb.onCommand)
            c->win->cb.onCommand(c->id, gtk_check_menu_item_get_active(w) ? 1 : 0, nullptr, c->win->cb.user);
    }
    static void onToggled(GtkWidget *w, gpointer data)
    {
        SignalCtx *c = (SignalCtx *)data;
        if (c->win->syncing) return;
        if (c->win->cb.onCommand)
            c->win->cb.onCommand(c->id, gtk_toggle_button_get_active(w) ? 1 : 0, nullptr, c->win->cb.user);
    }
    static void onRadio(GtkWidget *w, gpointer data)
    {
        SignalCtx *c = (SignalCtx *)data;
        if (c->win->syncing) return;
        if (!gtk_toggle_button_get_active(w)) return;
        auto it = c->win->radioGroups.find(c->group);
        if (it != c->win->radioGroups.end()) {
            c->win->syncing = true;
            for (GtkWidget *r : it->second)
                if (r != w) gtk_toggle_button_set_active(r, FALSE);
            c->win->syncing = false;
        }
        if (c->win->cb.onCommand) c->win->cb.onCommand(c->id, 1, nullptr, c->win->cb.user);
    }
    static void onChanged(GtkWidget *w, gpointer data)
    {
        SignalCtx *c = (SignalCtx *)data;
        if (c->win->syncing) return;
        int val = 0;
        const char *txt = nullptr;
        for (const auto &p : c->win->spec.panels)
            for (const auto &d : p.controls)
                if (d.id == c->id) {
                    if (d.kind == CtrlKind::Entry) txt = gtk_entry_get_text((GtkEntry *)w);
                    else val = gtk_combo_box_get_active((GtkComboBox *)w);
                    goto found;
                }
found:
        if (!txt) {
            auto kt = c->win->toolKind.find(c->id);
            if (kt != c->win->toolKind.end() && kt->second == 2)
                val = gtk_combo_box_get_active((GtkComboBox *)w);
        }
        if (c->win->cb.onCommand) c->win->cb.onCommand(c->id, val, txt, c->win->cb.user);
    }
    static void onSliderScale(GtkWidget *w, gpointer data)
    {
        SignalCtx *c = (SignalCtx *)data;
        if (c->win->syncing) return;
        int val = (int)gtk_range_get_value(w);
        c->win->syncing = true;
        auto sp = c->win->spinById.find(c->id);
        if (sp != c->win->spinById.end()) gtk_spin_button_set_value((GtkSpinButton *)sp->second, (double)val);
        c->win->syncing = false;
        if (c->win->cb.onCommand) c->win->cb.onCommand(c->id, val, nullptr, c->win->cb.user);
    }
    static void onSliderSpin(GtkWidget *w, gpointer data)
    {
        SignalCtx *c = (SignalCtx *)data;
        if (c->win->syncing) return;
        int val = (int)gtk_spin_button_get_value((GtkSpinButton *)w);
        auto rg = c->win->sliderRange.find(c->id);
        if (rg != c->win->sliderRange.end())
            val = (int)std::min((double)rg->second.second, std::max((double)rg->second.first, (double)val));
        c->win->syncing = true;
        auto sc = c->win->ctrlById.find(c->id);
        if (sc != c->win->ctrlById.end()) gtk_range_set_value(sc->second, (double)val);
        c->win->syncing = false;
        if (c->win->cb.onCommand) c->win->cb.onCommand(c->id, val, nullptr, c->win->cb.user);
    }
    static gboolean onSwitchPage(GtkWidget *, GtkWidget *, guint page, gpointer data)
    {
        SignalCtx *c = (SignalCtx *)data;
        c->win->currentTab = (int)page;
        if (c->win->cb.onCommand) c->win->cb.onCommand(10000 + (int)page, 0, nullptr, c->win->cb.user);
        return FALSE;
    }
    static gboolean onDeleteEvent(GtkWidget *, void *, gpointer data)
    {
        SignalCtx *c = (SignalCtx *)data;
        c->win->closing = true;
        if (c->win->cb.onClose) c->win->cb.onClose(c->win->cb.user, c->win->cb.windowTag);
        return TRUE; /* suppress default destroy; app controls lifetime */
    }
};

bool init()
{
    if (g_ready) return true;
    if (!loadSymbols()) return false;
    int argc = 0;
    char **argv = nullptr;
    g_ready = gtk_init_check(&argc, &argv) != 0;
    return g_ready;
}

void shutdown()
{
    for (Window *w : g_windows) destroyWindow(w);
    g_windows.clear();
}

Window *createWindow(const WindowSpec &spec, const Callbacks &cb)
{
    if (!init()) return nullptr;
    GtkWin *w = new GtkWin(spec, cb);
    w->win = gtk_window_new(0 /* GTK_WINDOW_TOPLEVEL */);
    gtk_window_set_title((GtkWindow *)w->win, spec.title.c_str());
    gtk_window_set_default_size((GtkWindow *)w->win, spec.width, spec.height);
    gtk_window_set_position((GtkWindow *)w->win, 1 /* CENTER */);
    g_signal_connect_data(w->win, "delete-event", (GCallback)GtkWin::onDeleteEvent,
                          w->ctx(0), nullptr, 0);

    GtkWidget *vbox = gtk_box_new(1 /* vertical */, 0);
    gtk_container_add((GtkContainer *)w->win, vbox);
    w->buildMenu(vbox);
    w->buildToolbar(vbox);
    const bool canvasBelow = spec.canvasHeight > 0;
    if (spec.hasCanvas && !canvasBelow) {
        w->canvas = gtk_drawing_area_new();
        gtk_widget_set_app_paintable(w->canvas, TRUE);
        if (gtk_widget_set_can_focus) gtk_widget_set_can_focus(w->canvas, TRUE);
        if (gtk_widget_add_events)
            gtk_widget_add_events(w->canvas, 0x03FFFFFF /* GDK_ALL_EVENTS_MASK */);
        g_signal_connect_data(w->canvas, "draw", (GCallback)GtkWin::onCanvasDraw,
                              w, nullptr, 0);
        g_signal_connect_data(w->canvas, "key-press-event", (GCallback)GtkWin::onCanvasKey,
                              w, nullptr, 0);
        g_signal_connect_data(w->canvas, "button-press-event", (GCallback)GtkWin::onCanvasButton,
                              w, nullptr, 0);
        g_signal_connect_data(w->canvas, "button-release-event", (GCallback)GtkWin::onCanvasButton,
                              w, nullptr, 0);
        g_signal_connect_data(w->canvas, "motion-notify-event", (GCallback)GtkWin::onCanvasMotion,
                              w, nullptr, 0);
        g_signal_connect_data(w->canvas, "scroll-event", (GCallback)GtkWin::onCanvasScroll,
                              w, nullptr, 0);
        gtk_box_pack_start((GtkBox *)vbox, w->canvas, TRUE, TRUE, 0);
    }
    w->buildPanels(vbox);
    if (spec.hasCanvas && canvasBelow) {
        w->canvas = gtk_drawing_area_new();
        gtk_widget_set_app_paintable(w->canvas, TRUE);
        if (gtk_widget_set_can_focus) gtk_widget_set_can_focus(w->canvas, TRUE);
        if (gtk_widget_add_events)
            gtk_widget_add_events(w->canvas, 0x03FFFFFF /* GDK_ALL_EVENTS_MASK */);
        g_signal_connect_data(w->canvas, "draw", (GCallback)GtkWin::onCanvasDraw,
                              w, nullptr, 0);
        g_signal_connect_data(w->canvas, "key-press-event", (GCallback)GtkWin::onCanvasKey,
                              w, nullptr, 0);
        g_signal_connect_data(w->canvas, "button-press-event", (GCallback)GtkWin::onCanvasButton,
                              w, nullptr, 0);
        g_signal_connect_data(w->canvas, "button-release-event", (GCallback)GtkWin::onCanvasButton,
                              w, nullptr, 0);
        g_signal_connect_data(w->canvas, "motion-notify-event", (GCallback)GtkWin::onCanvasMotion,
                              w, nullptr, 0);
        g_signal_connect_data(w->canvas, "scroll-event", (GCallback)GtkWin::onCanvasScroll,
                              w, nullptr, 0);
        gtk_widget_set_size_request(w->canvas, -1, spec.canvasHeight);
        gtk_box_pack_end((GtkBox *)vbox, w->canvas, FALSE, FALSE, 0);
    }
    if (spec.hasStatus) {
        w->status = gtk_label_new("");
        gtk_label_set_xalign(w->status, 0.0f);
        gtk_widget_set_margin_start(w->status, 6);
        gtk_box_pack_end((GtkBox *)vbox, w->status, FALSE, FALSE, 4);
    }
    gtk_widget_show_all(w->win);
    if (w->canvas) {
        gtk_widget_realize(w->canvas);
        if (gtk_widget_grab_focus) gtk_widget_grab_focus(w->canvas);
    }
    g_windows.push_back(w);
    return w;
}

void destroyWindow(Window *win)
{
    if (!win) return;
    GtkWin *w = (GtkWin *)win;
    for (size_t i = 0; i < g_windows.size(); i++)
        if (g_windows[i] == win) { g_windows.erase(g_windows.begin() + i); break; }
    if (w->win) gtk_widget_destroy(w->win);
    delete w;
}

bool pumpEvents()
{
    while (g_main_context_pending(nullptr))
        g_main_context_iteration(nullptr, FALSE);
    if (getenv("FT2SCOPE_SHOT_WINDOW") && gdk_pixbuf_get_from_window && gdk_pixbuf_save) {
        static int n = 0; static bool done = false;
        if (++n > 60 && !done) {
            done = true;
            for (Window *p : g_windows) {
                GtkWin *w = (GtkWin *)p;
                GdkWindow *gdkw = w->win ? gtk_widget_get_window(w->win) : nullptr;
                if (!gdkw) continue;
                int ww = gtk_widget_get_allocated_width(w->win);
                int hh = gtk_widget_get_allocated_height(w->win);
                if (ww < 16 || hh < 16) continue;
                void *pix = gdk_pixbuf_get_from_window(gdkw, 0, 0, ww, hh);
                if (pix) {
                    char path[128];
                    snprintf(path, sizeof(path), "/tmp/gtk_win_%d.png", w->cb.windowTag);
                    gdk_pixbuf_save(pix, path, "png", nullptr, nullptr);
                    g_object_unref(pix);
                }
            }
        }
    }
    return true;
}

std::string openFileDialog(Window *parent, const char *title, const char *filters)
{
    GtkWin *pw = (GtkWin *)parent;
    GtkWidget *dlg = gtk_file_chooser_dialog_new(title, (GtkWindow *)(pw ? pw->win : nullptr),
        0, "Cancel", 3 /* GTK_RESPONSE_CANCEL */, "Open", 1 /* GTK_RESPONSE_ACCEPT */, nullptr);
    (void)filters;
    gint res = gtk_dialog_run(dlg);
    std::string out;
    if (res == 1) {
        gchar *fn = gtk_file_chooser_get_filename((GtkFileChooser *)dlg);
        if (fn) { out = fn; g_free(fn); }
    }
    gtk_widget_destroy(dlg);
    return out;
}

std::string saveFileDialog(Window *parent, const char *title, const char *filters)
{
    GtkWin *pw = (GtkWin *)parent;
    GtkWidget *dlg = gtk_file_chooser_dialog_new(title, (GtkWindow *)(pw ? pw->win : nullptr),
        1, "Cancel", 3, "Save", 1, nullptr);
    (void)filters;
    gint res = gtk_dialog_run(dlg);
    std::string out;
    if (res == 1) {
        gchar *fn = gtk_file_chooser_get_filename((GtkFileChooser *)dlg);
        if (fn) { out = fn; g_free(fn); }
    }
    gtk_widget_destroy(dlg);
    return out;
}

void messageBox(Window *parent, const char *title, const char *msg, bool error)
{
    GtkWin *pw = (GtkWin *)parent;
    GtkWidget *dlg = gtk_message_dialog_new((GtkWindow *)(pw ? pw->win : nullptr),
        0, error ? 0 : 1, 1, "%s", msg);
    gtk_window_set_title((GtkWindow *)dlg, title);
    gtk_dialog_run(dlg);
    gtk_widget_destroy(dlg);
}

void setTheme(int /*dark*/)
{
    /* GTK3 follows the desktop theme; per-app palette presets are handled by
       the scope renderer. */
}

} // namespace NativeUI
#endif
