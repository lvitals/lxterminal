/**
 *      Copyright 2008 Fred Chien <cfsghost@gmail.com>
 *      Copyright (c) 2010 LxDE Developers, see the file AUTHORS for details.
 *
 *      This program is free software; you can redistribute it and/or modify
 *      it under the terms of the GNU General Public License as published by
 *      the Free Software Foundation; either version 2 of the License, or
 *      (at your option) any later version.
 */

#include <glib.h>
#include <gtk/gtk.h>
#include <glib/gi18n.h>
#include <vte/vte.h>
#include <gdk/gdkkeysyms.h>

#include "lxterminal.h"
#include "setting.h"
#include "preferences.h"

typedef struct {
    Setting *setting;
    GtkWidget *preset;
    GtkWidget *background;
    GtkWidget *foreground;
    GtkWidget *palette[16];
    gboolean applying_preset;
} PreferencesWidgets;

static gint preset_custom_id;

static void grid_attach_row(GtkGrid *grid, gint row, const gchar *label, GtkWidget *widget)
{
    GtkWidget *title = gtk_label_new(label);
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_grid_attach(grid, title, 0, row, 1, 1);
    gtk_grid_attach(grid, widget, 1, row, 1, 1);
    gtk_widget_set_hexpand(widget, TRUE);
}

static GtkWidget *preferences_grid_new(void)
{
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    gtk_widget_set_margin_top(grid, 12);
    gtk_widget_set_margin_bottom(grid, 12);
    gtk_widget_set_margin_start(grid, 12);
    gtk_widget_set_margin_end(grid, 12);
    return grid;
}

static void font_notify(GtkFontChooser *widget, GParamSpec *pspec, Setting *setting)
{
    g_free(setting->font_name);
    setting->font_name = gtk_font_chooser_get_font(widget);
    setting->geometry_change = TRUE;
}

static void set_custom_preset(PreferencesWidgets *widgets)
{
    if (widgets->applying_preset)
        return;

    gtk_drop_down_set_selected(GTK_DROP_DOWN(widgets->preset), preset_custom_id);
    g_free(widgets->setting->color_preset);
    widgets->setting->color_preset = g_strdup(color_presets[preset_custom_id].name);
}

static void background_notify(GtkColorChooser *widget, GParamSpec *pspec, PreferencesWidgets *widgets)
{
    gtk_color_chooser_get_rgba(widget, &widgets->setting->background_color);
    set_custom_preset(widgets);
}

static void foreground_notify(GtkColorChooser *widget, GParamSpec *pspec, PreferencesWidgets *widgets)
{
    gtk_color_chooser_get_rgba(widget, &widgets->setting->foreground_color);
    set_custom_preset(widgets);
}

static void palette_notify(GtkColorChooser *widget, GParamSpec *pspec, PreferencesWidgets *widgets)
{
    for (gint i = 0; i < 16; i++)
        gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(widgets->palette[i]), &widgets->setting->palette_color[i]);
    set_custom_preset(widgets);
}

static void preset_notify(GtkDropDown *dropdown, GParamSpec *pspec, PreferencesWidgets *widgets)
{
    guint active = gtk_drop_down_get_selected(dropdown);
    if (g_strcmp0(color_presets[active].name, "Custom") == 0)
        return;

    widgets->applying_preset = TRUE;
    g_free(widgets->setting->color_preset);
    widgets->setting->color_preset = g_strdup(color_presets[active].name);
    gdk_rgba_parse(&widgets->setting->background_color, color_presets[active].background_color);
    gdk_rgba_parse(&widgets->setting->foreground_color, color_presets[active].foreground_color);
    gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(widgets->background), &widgets->setting->background_color);
    gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(widgets->foreground), &widgets->setting->foreground_color);

    for (gint i = 0; i < 16; i++) {
        gdk_rgba_parse(&widgets->setting->palette_color[i], color_presets[active].palette[i]);
        gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(widgets->palette[i]), &widgets->setting->palette_color[i]);
    }
    widgets->applying_preset = FALSE;
}

static void allow_bold_toggled(GtkCheckButton *widget, Setting *setting)
{
    setting->disallow_bold = !gtk_check_button_get_active(widget);
}

static void bool_toggled(GtkCheckButton *widget, gboolean *value)
{
    *value = gtk_check_button_get_active(widget);
}

static void int_changed(GtkSpinButton *widget, gint *value)
{
    *value = gtk_spin_button_get_value_as_int(widget);
}

static void tab_position_notify(GtkDropDown *dropdown, GParamSpec *pspec, Setting *setting)
{
    const char *positions[] = {"top", "bottom", "left", "right"};
    guint selected = gtk_drop_down_get_selected(dropdown);
    g_free(setting->tab_position);
    setting->tab_position = g_strdup(positions[selected > 3 ? 0 : selected]);
}

static void entry_notify(GtkEditable *editable, gchar **value)
{
    g_free(*value);
    *value = g_strdup(gtk_editable_get_text(editable));
}

static gboolean shortcut_key_pressed(GtkEventControllerKey *controller, guint keyval, guint keycode, GdkModifierType state, gpointer data)
{
    gchar **value = data;
    guint mod = state & gtk_accelerator_get_default_mod_mask();

    if (keyval == GDK_KEY_Tab || keyval == GDK_KEY_ISO_Left_Tab || !gtk_accelerator_valid(keyval, mod))
        return FALSE;

    gchar *label = gtk_accelerator_get_label(keyval, mod);
    g_free(*value);
    *value = gtk_accelerator_name(keyval, mod);
    gtk_editable_set_text(GTK_EDITABLE(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller))), label);
    g_free(label);
    return TRUE;
}

static GtkWidget *shortcut_entry_new(const gchar *accel, gchar **value)
{
    GtkWidget *entry = gtk_entry_new();
    guint key;
    GdkModifierType mods;
    gtk_accelerator_parse(accel, &key, &mods);
    gchar *label = gtk_accelerator_get_label(key, mods);
    gtk_editable_set_text(GTK_EDITABLE(entry), label);
    g_free(label);

    GtkEventController *controller = gtk_event_controller_key_new();
    g_signal_connect(controller, "key-pressed", G_CALLBACK(shortcut_key_pressed), value);
    gtk_widget_add_controller(entry, controller);
    return entry;
}

static GtkWidget *check_new(gboolean active, GCallback callback, gpointer data)
{
    GtkWidget *check = gtk_check_button_new();
    gtk_check_button_set_active(GTK_CHECK_BUTTON(check), active);
    g_signal_connect(check, "toggled", callback, data);
    return check;
}

static GtkWidget *spin_new(gint value, gint min, gint max, GCallback callback, gpointer data)
{
    GtkWidget *spin = gtk_spin_button_new_with_range(min, max, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin), value);
    g_signal_connect(spin, "value-changed", callback, data);
    return spin;
}

static void preferences_response(GtkDialog *dialog, gint response, gpointer data)
{
    LXTerminal *terminal = data;
    Setting *setting = g_object_get_data(G_OBJECT(dialog), "setting");
    PreferencesWidgets *widgets = g_object_get_data(G_OBJECT(dialog), "widgets");

    if (response == GTK_RESPONSE_OK) {
        set_setting(setting);
        save_setting(terminal->profile);
        terminal_settings_apply_to_all(terminal);
    } else {
        free_setting(&setting);
    }

    g_free(widgets);
    gtk_window_destroy(GTK_WINDOW(dialog));
}

gint terminal_tab_get_position_id(gchar *position)
{
    if (strcmp(position, "bottom") == 0)
        return 1;
    if (strcmp(position, "left") == 0)
        return 2;
    if (strcmp(position, "right") == 0)
        return 3;
    return 0;
}

void terminal_preferences_dialog(LXTerminal *terminal)
{
    Setting *setting = copy_setting(get_setting());
    PreferencesWidgets *widgets = g_new0(PreferencesWidgets, 1);
    widgets->setting = setting;

    GtkWidget *dialog = gtk_dialog_new_with_buttons(_("LXTerminal"),
        GTK_WINDOW(terminal->window),
        GTK_DIALOG_MODAL,
        _("_Cancel"), GTK_RESPONSE_CANCEL,
        _("_OK"), GTK_RESPONSE_OK,
        NULL);
    gtk_window_set_icon_name(GTK_WINDOW(dialog), "lxterminal");
    g_object_set_data(G_OBJECT(dialog), "setting", setting);
    g_object_set_data(G_OBJECT(dialog), "widgets", widgets);

    GtkWidget *notebook = gtk_notebook_new();
    gtk_box_append(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), notebook);

    GtkWidget *style = preferences_grid_new();
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), style, gtk_label_new(_("Style")));

    GtkWidget *font = gtk_font_button_new_with_font(setting->font_name);
    g_signal_connect(font, "notify::font", G_CALLBACK(font_notify), setting);
    grid_attach_row(GTK_GRID(style), 0, _("Terminal font"), font);

    widgets->background = gtk_color_button_new_with_rgba(&setting->background_color);
    g_signal_connect(widgets->background, "notify::rgba", G_CALLBACK(background_notify), widgets);
    grid_attach_row(GTK_GRID(style), 1, _("Background color"), widgets->background);

    widgets->foreground = gtk_color_button_new_with_rgba(&setting->foreground_color);
    g_signal_connect(widgets->foreground, "notify::rgba", G_CALLBACK(foreground_notify), widgets);
    grid_attach_row(GTK_GRID(style), 2, _("Foreground color"), widgets->foreground);

    grid_attach_row(GTK_GRID(style), 3, _("Allow bold font"), check_new(!setting->disallow_bold, G_CALLBACK(allow_bold_toggled), setting));
    grid_attach_row(GTK_GRID(style), 4, _("Bold is bright"), check_new(setting->bold_bright, G_CALLBACK(bool_toggled), &setting->bold_bright));
    grid_attach_row(GTK_GRID(style), 5, _("Cursor blinks"), check_new(setting->cursor_blink, G_CALLBACK(bool_toggled), &setting->cursor_blink));
    grid_attach_row(GTK_GRID(style), 6, _("Underline cursor"), check_new(setting->cursor_underline, G_CALLBACK(bool_toggled), &setting->cursor_underline));
    grid_attach_row(GTK_GRID(style), 7, _("Audible bell"), check_new(setting->audible_bell, G_CALLBACK(bool_toggled), &setting->audible_bell));
    grid_attach_row(GTK_GRID(style), 8, _("Visual bell"), check_new(setting->visual_bell, G_CALLBACK(bool_toggled), &setting->visual_bell));

    const gchar *preset_names[16] = {0};
    gint selected_preset = 0;
    for (gint i = 0; ; i++) {
        preset_names[i] = color_presets[i].name;
        if (g_strcmp0(color_presets[i].name, setting->color_preset) == 0)
            selected_preset = i;
        if (g_strcmp0(color_presets[i].name, "Custom") == 0) {
            preset_custom_id = i;
            break;
        }
    }
    widgets->preset = gtk_drop_down_new_from_strings((const char * const *)preset_names);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(widgets->preset), selected_preset);
    g_signal_connect(widgets->preset, "notify::selected", G_CALLBACK(preset_notify), widgets);
    grid_attach_row(GTK_GRID(style), 9, _("Palette preset"), widgets->preset);

    GtkWidget *palette_grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(palette_grid), 4);
    gtk_grid_set_column_spacing(GTK_GRID(palette_grid), 4);
    for (gint i = 0; i < 16; i++) {
        widgets->palette[i] = gtk_color_button_new_with_rgba(&setting->palette_color[i]);
        g_signal_connect(widgets->palette[i], "notify::rgba", G_CALLBACK(palette_notify), widgets);
        gtk_grid_attach(GTK_GRID(palette_grid), widgets->palette[i], i % 8, i / 8, 1, 1);
    }
    grid_attach_row(GTK_GRID(style), 10, _("Palette"), palette_grid);

    GtkWidget *display = preferences_grid_new();
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), display, gtk_label_new(_("Display")));
    const gchar *positions[] = {_("Top"), _("Bottom"), _("Left"), _("Right"), NULL};
    GtkWidget *position = gtk_drop_down_new_from_strings(positions);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(position), terminal_tab_get_position_id(setting->tab_position));
    g_signal_connect(position, "notify::selected", G_CALLBACK(tab_position_notify), setting);
    grid_attach_row(GTK_GRID(display), 0, _("Tab position"), position);
    grid_attach_row(GTK_GRID(display), 1, _("Scrollback lines"), spin_new(setting->scrollback, 0, 1000000, G_CALLBACK(int_changed), &setting->scrollback));
    grid_attach_row(GTK_GRID(display), 2, _("Default columns"), spin_new(setting->geometry_columns, 1, 512, G_CALLBACK(int_changed), &setting->geometry_columns));
    grid_attach_row(GTK_GRID(display), 3, _("Default rows"), spin_new(setting->geometry_rows, 1, 512, G_CALLBACK(int_changed), &setting->geometry_rows));
    grid_attach_row(GTK_GRID(display), 4, _("Hide scroll bar"), check_new(setting->hide_scroll_bar, G_CALLBACK(bool_toggled), &setting->hide_scroll_bar));
    grid_attach_row(GTK_GRID(display), 5, _("Hide menu bar"), check_new(setting->hide_menu_bar, G_CALLBACK(bool_toggled), &setting->hide_menu_bar));
    grid_attach_row(GTK_GRID(display), 6, _("Hide close buttons"), check_new(setting->hide_close_button, G_CALLBACK(bool_toggled), &setting->hide_close_button));
    grid_attach_row(GTK_GRID(display), 7, _("Hide pointer"), check_new(setting->hide_pointer, G_CALLBACK(bool_toggled), &setting->hide_pointer));

    GtkWidget *advanced = preferences_grid_new();
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), advanced, gtk_label_new(_("Advanced")));
    GtkWidget *select_by_word = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(select_by_word), setting->word_selection_characters);
    g_signal_connect(select_by_word, "changed", G_CALLBACK(entry_notify), &setting->word_selection_characters);
    grid_attach_row(GTK_GRID(advanced), 0, _("Select-by-word characters"), select_by_word);
    grid_attach_row(GTK_GRID(advanced), 1, _("Disable F10 shortcut"), check_new(setting->disable_f10, G_CALLBACK(bool_toggled), &setting->disable_f10));
    grid_attach_row(GTK_GRID(advanced), 2, _("Disable Alt shortcuts"), check_new(setting->disable_alt, G_CALLBACK(bool_toggled), &setting->disable_alt));
    grid_attach_row(GTK_GRID(advanced), 3, _("Disable close confirmation"), check_new(setting->disable_confirm, G_CALLBACK(bool_toggled), &setting->disable_confirm));
    grid_attach_row(GTK_GRID(advanced), 4, _("Tab label width"), spin_new(setting->tab_width, 20, 1000, G_CALLBACK(int_changed), &setting->tab_width));

    GtkWidget *shortcuts = preferences_grid_new();
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), shortcuts, gtk_label_new(_("Shortcuts")));
    grid_attach_row(GTK_GRID(shortcuts), 0, _("New window"), shortcut_entry_new(setting->new_window_accel, &setting->new_window_accel));
    grid_attach_row(GTK_GRID(shortcuts), 1, _("New tab"), shortcut_entry_new(setting->new_tab_accel, &setting->new_tab_accel));
    grid_attach_row(GTK_GRID(shortcuts), 2, _("Close tab"), shortcut_entry_new(setting->close_tab_accel, &setting->close_tab_accel));
    grid_attach_row(GTK_GRID(shortcuts), 3, _("Close window"), shortcut_entry_new(setting->close_window_accel, &setting->close_window_accel));
    grid_attach_row(GTK_GRID(shortcuts), 4, _("Copy"), shortcut_entry_new(setting->copy_accel, &setting->copy_accel));
    grid_attach_row(GTK_GRID(shortcuts), 5, _("Paste"), shortcut_entry_new(setting->paste_accel, &setting->paste_accel));
    grid_attach_row(GTK_GRID(shortcuts), 6, _("Name tab"), shortcut_entry_new(setting->name_tab_accel, &setting->name_tab_accel));
    grid_attach_row(GTK_GRID(shortcuts), 7, _("Previous tab"), shortcut_entry_new(setting->previous_tab_accel, &setting->previous_tab_accel));
    grid_attach_row(GTK_GRID(shortcuts), 8, _("Next tab"), shortcut_entry_new(setting->next_tab_accel, &setting->next_tab_accel));
    grid_attach_row(GTK_GRID(shortcuts), 9, _("Move tab left"), shortcut_entry_new(setting->move_tab_left_accel, &setting->move_tab_left_accel));
    grid_attach_row(GTK_GRID(shortcuts), 10, _("Move tab right"), shortcut_entry_new(setting->move_tab_right_accel, &setting->move_tab_right_accel));
    grid_attach_row(GTK_GRID(shortcuts), 11, _("Zoom in"), shortcut_entry_new(setting->zoom_in_accel, &setting->zoom_in_accel));
    grid_attach_row(GTK_GRID(shortcuts), 12, _("Zoom out"), shortcut_entry_new(setting->zoom_out_accel, &setting->zoom_out_accel));
    grid_attach_row(GTK_GRID(shortcuts), 13, _("Zoom reset"), shortcut_entry_new(setting->zoom_reset_accel, &setting->zoom_reset_accel));

    g_signal_connect(dialog, "response", G_CALLBACK(preferences_response), terminal);
    gtk_window_present(GTK_WINDOW(dialog));
}
