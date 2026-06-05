/**
 *      Copyright 2008 Fred Chien <cfsghost@gmail.com>
 *      Copyright (c) 2010 LxDE Developers, see the file AUTHORS for details.
 *
 *      This program is free software; you can redistribute it and/or modify
 *      it under the terms of the GNU General Public License as published by
 *      the Free Software Foundation; either version 2 of the License, or
 *      (at your option) any later version.
 */

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <glib.h>
#include <gtk/gtk.h>
#include <glib/gi18n.h>
#include <vte/vte.h>
#include <langinfo.h>
#include <locale.h>
#include <pwd.h>
#include <sys/stat.h>

#define PCRE2_CODE_UNIT_WIDTH 0
#include <pcre2.h>

#include "lxterminal.h"
#include "setting.h"
#include "preferences.h"
#include "unixsocket.h"

typedef struct {
    const char *name;
    const char *label;
    const char *detailed_action;
    const char *accel;
} MenuItem;

static GtkApplication *app = NULL;

static gboolean internal_parse_geometry(const char *string, unsigned int *columns, unsigned int *rows);
static gchar *terminal_get_current_dir(LXTerminal *terminal);
static const gchar *terminal_get_preferred_shell(void);
static Term *terminal_current_term(LXTerminal *terminal);
static void terminal_new_tab(LXTerminal *terminal, const gchar *label);
static void terminal_settings_apply(LXTerminal *terminal);
static void terminal_settings_apply_to_term(LXTerminal *terminal, Term *term);
static void terminal_free(Term *term);
static gboolean terminal_close_window_confirmation_dialog(LXTerminal *terminal);
static void terminal_child_exited_event(VteTerminal *vte, gint status, Term *term);
static void terminal_dialog_response_store(GtkDialog *dialog, gint response, gpointer data);
static void application_activate(GtkApplication *application, gpointer data);
static void terminal_install_css(void);
static void terminal_vte_visual_bell(VteTerminal *vte, Term *term);

static gchar usage_display[] = {
    "Usage:\n"
    "  lxterminal [Options...] - LXTerminal is a terminal emulator\n\n"
    "Options:\n"
    "  -e, --command=STRING             Execute the argument to this option inside the terminal\n"
    "  --geometry=COLUMNSxROWS          Set the terminal's size\n"
    "  -l, --loginshell                 Execute login shell\n"
    "  -t, -T, --title=,\n"
    "    --tabs=NAME[,NAME[,NAME[...]]] Set the terminal's title\n"
    "  --working-directory=DIRECTORY    Set the terminal's working directory\n"
    "  --no-remote                      Do not accept or send remote commands\n"
    "  --profile=NAME                   Use a separate configuration profile\n"
    "  -v, --version                    Version information\n"
};

static const MenuItem file_menu[] = {
    {"new-window", N_("_New Window"), "win.new-window", NEW_WINDOW_ACCEL_DEF},
    {"new-tab", N_("New T_ab"), "win.new-tab", NEW_TAB_ACCEL_DEF},
    {NULL, "-", NULL, NULL},
    {"close-tab", N_("_Close Tab"), "win.close-tab", CLOSE_TAB_ACCEL_DEF},
    {"close-window", N_("Close _Window"), "win.close-window", CLOSE_WINDOW_ACCEL_DEF},
    {NULL, NULL, NULL, NULL},
};

static const MenuItem edit_menu[] = {
    {"copy", N_("Cop_y"), "win.copy", COPY_ACCEL_DEF},
    {"paste", N_("_Paste"), "win.paste", PASTE_ACCEL_DEF},
    {"clear", N_("Clear scr_ollback"), "win.clear", NULL},
    {NULL, "-", NULL, NULL},
    {"zoom-in", N_("Zoom _In"), "win.zoom-in", ZOOM_IN_ACCEL_DEF},
    {"zoom-out", N_("Zoom O_ut"), "win.zoom-out", ZOOM_OUT_ACCEL_DEF},
    {"zoom-reset", N_("Zoom _Reset"), "win.zoom-reset", ZOOM_RESET_ACCEL_DEF},
    {NULL, "-", NULL, NULL},
    {"preferences", N_("Preference_s"), "win.preferences", NULL},
    {NULL, NULL, NULL, NULL},
};

static const MenuItem tabs_menu[] = {
    {"name-tab", N_("Na_me Tab"), "win.name-tab", NAME_TAB_ACCEL_DEF},
    {"previous-tab", N_("Pre_vious Tab"), "win.previous-tab", PREVIOUS_TAB_ACCEL_DEF},
    {"next-tab", N_("Ne_xt Tab"), "win.next-tab", NEXT_TAB_ACCEL_DEF},
    {"move-tab-left", N_("Move Tab _Left"), "win.move-tab-left", MOVE_TAB_LEFT_ACCEL_DEF},
    {"move-tab-right", N_("Move Tab _Right"), "win.move-tab-right", MOVE_TAB_RIGHT_ACCEL_DEF},
    {NULL, NULL, NULL, NULL},
};

static const MenuItem help_menu[] = {
    {"about", N_("_About"), "win.about", NULL},
    {NULL, NULL, NULL, NULL},
};

static void add_menu_section(GMenu *root, const gchar *label, const MenuItem *items)
{
    GMenu *menu = g_menu_new();
    GMenu *section = g_menu_new();
    guint section_items = 0;

    for (guint i = 0; items[i].label != NULL; i++) {
        if (g_strcmp0(items[i].label, "-") == 0) {
            if (section_items > 0) {
                g_menu_append_section(menu, NULL, G_MENU_MODEL(section));
                g_object_unref(section);
                section = g_menu_new();
                section_items = 0;
            }
        } else {
            g_menu_append(section, _(items[i].label), items[i].detailed_action);
            section_items++;
        }
    }

    if (section_items > 0)
        g_menu_append_section(menu, NULL, G_MENU_MODEL(section));
    g_object_unref(section);

    g_menu_append_submenu(root, label, G_MENU_MODEL(menu));
    g_object_unref(menu);
}

static void terminal_set_accel(const char *detailed_action, const char *accel)
{
    const char *accels[2] = {accel, NULL};
    gtk_application_set_accels_for_action(app, detailed_action, accel ? accels : NULL);
}

static void terminal_update_menu_shortcuts(Setting *setting)
{
    terminal_set_accel("win.new-window", setting->new_window_accel);
    terminal_set_accel("win.new-tab", setting->new_tab_accel);
    terminal_set_accel("win.close-tab", setting->close_tab_accel);
    terminal_set_accel("win.close-window", setting->close_window_accel);
    terminal_set_accel("win.copy", setting->copy_accel);
    terminal_set_accel("win.paste", setting->paste_accel);
    terminal_set_accel("win.name-tab", setting->name_tab_accel);
    terminal_set_accel("win.previous-tab", setting->previous_tab_accel);
    terminal_set_accel("win.next-tab", setting->next_tab_accel);
    terminal_set_accel("win.move-tab-left", setting->move_tab_left_accel);
    terminal_set_accel("win.move-tab-right", setting->move_tab_right_accel);
    terminal_set_accel("win.zoom-in", setting->zoom_in_accel);
    terminal_set_accel("win.zoom-out", setting->zoom_out_accel);
    terminal_set_accel("win.zoom-reset", setting->zoom_reset_accel);
}

static gboolean internal_parse_geometry(const char *string, unsigned int *columns, unsigned int *rows)
{
    return string && sscanf(string, "%ux%u", columns, rows) == 2;
}

static const gchar *terminal_get_preferred_shell(void)
{
    const gchar *shell = g_getenv("SHELL");
    if (shell && geteuid() == getuid() && getegid() == getgid() && access(shell, X_OK) == 0)
        return shell;

    struct passwd *pw = getpwuid(getuid());
    if (pw && pw->pw_shell && access(pw->pw_shell, X_OK) == 0)
        return pw->pw_shell;

    return access("/bin/sh", X_OK) == 0 ? "/bin/sh" : NULL;
}

static Term *terminal_current_term(LXTerminal *terminal)
{
    gint current = gtk_notebook_get_current_page(GTK_NOTEBOOK(terminal->notebook));
    if (current < 0 || (guint)current >= terminal->terms->len)
        return NULL;
    return g_ptr_array_index(terminal->terms, current);
}

static gchar *terminal_get_current_dir(LXTerminal *terminal)
{
#ifdef __linux
    Term *term = terminal_current_term(terminal);
    if (term && term->pid > 0) {
        gchar proc_cwd_link[PATH_MAX];
        g_snprintf(proc_cwd_link, sizeof(proc_cwd_link), "/proc/%d/cwd", term->pid);
        gchar *proc_cwd = g_file_read_link(proc_cwd_link, NULL);
        if (proc_cwd)
            return proc_cwd;
    }
#endif
    return g_get_current_dir();
}

static void terminal_new_window_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    LXTerminal *terminal = data;
    CommandArguments arguments;
    memset(&arguments, 0, sizeof(arguments));
    arguments.working_directory = terminal_get_current_dir(terminal);
    arguments.profile = terminal->profile;
    lxterminal_initialize(terminal->parent, &arguments);
    g_free(arguments.working_directory);
}

static void terminal_new_tab_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    terminal_new_tab(data, NULL);
}

static void terminal_close_tab_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    Term *term = terminal_current_term(data);
    if (term)
        terminal_child_exited_event(VTE_TERMINAL(term->vte), 0, term);
}

static void terminal_close_window_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    LXTerminal *terminal = data;
    if (!terminal_close_window_confirmation_dialog(terminal))
        return;

    gtk_window_destroy(GTK_WINDOW(terminal->window));
}

static void terminal_open_url_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    Term *term = terminal_current_term(data);
    if (term && term->matched_url) {
        gchar *cmd = g_strdup_printf("xdg-open %s", term->matched_url);
        if (!g_spawn_command_line_async(cmd, NULL))
            g_warning("Failed to launch xdg-open. The command was `%s'", cmd);
        g_free(cmd);
    }
}

static void terminal_copy_url_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    Term *term = terminal_current_term(data);
    if (term && term->matched_url) {
        GdkDisplay *display = gtk_widget_get_display(term->vte);
        GdkClipboard *clipboard = gdk_display_get_clipboard(display);
        gdk_clipboard_set_text(clipboard, term->matched_url);
    }
}

static void terminal_copy_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    Term *term = terminal_current_term(data);
    if (term)
        vte_terminal_copy_clipboard_format(VTE_TERMINAL(term->vte), VTE_FORMAT_TEXT);
}

static void terminal_paste_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    Term *term = terminal_current_term(data);
    if (term)
        vte_terminal_paste_clipboard(VTE_TERMINAL(term->vte));
}

static void terminal_select_all_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    Term *term = terminal_current_term(data);
    if (term)
        vte_terminal_select_all(VTE_TERMINAL(term->vte));
}

static void terminal_clear_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    Term *term = terminal_current_term(data);
    if (term) {
        vte_terminal_set_scrollback_lines(VTE_TERMINAL(term->vte), 0);
        vte_terminal_set_scrollback_lines(VTE_TERMINAL(term->vte), get_setting()->scrollback);
    }
}

static void terminal_name_tab_response(GtkDialog *dialog, gint response, gpointer data)
{
    Term *term = data;
    GtkWidget *entry = g_object_get_data(G_OBJECT(dialog), "entry");
    if (response == GTK_RESPONSE_OK) {
        const gchar *title = gtk_editable_get_text(GTK_EDITABLE(entry));
        if (title && *title) {
            term->user_specified_label = TRUE;
            gtk_label_set_text(GTK_LABEL(term->label), title);
        } else {
            term->user_specified_label = FALSE;
            title = vte_terminal_get_window_title(VTE_TERMINAL(term->vte));
            gtk_label_set_text(GTK_LABEL(term->label), title ? title : _("LXTerminal"));
        }
        if (term == terminal_current_term(term->parent))
            gtk_window_set_title(GTK_WINDOW(term->parent->window), title ? title : _("LXTerminal"));
    }
    gtk_window_destroy(GTK_WINDOW(dialog));
}

static void terminal_name_tab_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    LXTerminal *terminal = data;
    Term *term = terminal_current_term(terminal);
    if (!term)
        return;

    GtkWidget *dialog = gtk_dialog_new_with_buttons(_("Name Tab"),
        GTK_WINDOW(terminal->window),
        GTK_DIALOG_MODAL,
        _("_Cancel"), GTK_RESPONSE_CANCEL,
        _("_OK"), GTK_RESPONSE_OK,
        NULL);
    GtkWidget *entry = gtk_entry_new();
    g_object_set_data(G_OBJECT(dialog), "entry", entry);
    gtk_editable_set_text(GTK_EDITABLE(entry), gtk_label_get_text(GTK_LABEL(term->label)));
    gtk_box_append(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), entry);
    g_signal_connect(dialog, "response", G_CALLBACK(terminal_name_tab_response), term);
    gtk_window_present(GTK_WINDOW(dialog));
}

static void terminal_previous_tab_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    LXTerminal *terminal = data;
    if (gtk_notebook_get_current_page(GTK_NOTEBOOK(terminal->notebook)) == 0)
        gtk_notebook_set_current_page(GTK_NOTEBOOK(terminal->notebook), -1);
    else
        gtk_notebook_prev_page(GTK_NOTEBOOK(terminal->notebook));
}

static void terminal_next_tab_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    LXTerminal *terminal = data;
    GtkNotebook *notebook = GTK_NOTEBOOK(terminal->notebook);
    if (gtk_notebook_get_current_page(notebook) == gtk_notebook_get_n_pages(notebook) - 1)
        gtk_notebook_set_current_page(notebook, 0);
    else
        gtk_notebook_next_page(notebook);
}

static void terminal_move_tab_execute(LXTerminal *terminal, gint direction)
{
    GtkNotebook *notebook = GTK_NOTEBOOK(terminal->notebook);
    gint current = gtk_notebook_get_current_page(notebook);
    gint target = current + direction;
    if (target < 0 || (guint)target >= terminal->terms->len)
        return;

    Term *term_current = g_ptr_array_index(terminal->terms, current);
    Term *term_target = g_ptr_array_index(terminal->terms, target);
    g_ptr_array_index(terminal->terms, target) = term_current;
    g_ptr_array_index(terminal->terms, current) = term_target;
    term_current->index = target;
    term_target->index = current;
    gtk_notebook_reorder_child(notebook, gtk_notebook_get_nth_page(notebook, current), target);
}

static void terminal_move_tab_left_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    terminal_move_tab_execute(data, -1);
}

static void terminal_move_tab_right_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    terminal_move_tab_execute(data, 1);
}

static void terminal_zoom(LXTerminal *terminal)
{
    for (guint i = 0; i < terminal->terms->len; i++) {
        Term *term = g_ptr_array_index(terminal->terms, i);
        vte_terminal_set_font_scale(VTE_TERMINAL(term->vte), terminal->scale);
    }
}

static void terminal_zoom_in_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    LXTerminal *terminal = data;
    terminal->scale += 0.1;
    terminal_zoom(terminal);
}

static void terminal_zoom_out_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    LXTerminal *terminal = data;
    if (terminal->scale > 0.3) {
        terminal->scale -= 0.1;
        terminal_zoom(terminal);
    }
}

static void terminal_zoom_reset_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    LXTerminal *terminal = data;
    terminal->scale = 1.0;
    terminal_zoom(terminal);
}

static void terminal_preferences_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    terminal_preferences_dialog(data);
}

static void terminal_about_action(GSimpleAction *action, GVariant *parameter, gpointer data)
{
    LXTerminal *terminal = data;
    const gchar *authors[] = {
        "Fred Chien <cfsghost@gmail.com>",
        "Marty Jack <martyj19@comcast.net>",
        "Yao Wei <mwei@lxde.org>",
        "Jonathan Thibault <jonathan@navigue.com>",
        NULL
    };
    GdkTexture *logo = NULL;
    gchar *logo_path = g_build_filename(PACKAGE_DATA_DIR, "icons", "hicolor", "128x128", "apps", "lxterminal.png", NULL);

    if (!g_file_test(logo_path, G_FILE_TEST_EXISTS))
    {
        g_free(logo_path);
        logo_path = g_strdup("data/lxterminal.png");
    }
    logo = gdk_texture_new_from_filename(logo_path, NULL);
    g_free(logo_path);

    GtkWidget *about = gtk_about_dialog_new();
    gtk_window_set_transient_for(GTK_WINDOW(about), GTK_WINDOW(terminal->window));
    gtk_window_set_modal(GTK_WINDOW(about), TRUE);
    gtk_about_dialog_set_program_name(GTK_ABOUT_DIALOG(about), _("LXTerminal"));
    gtk_about_dialog_set_version(GTK_ABOUT_DIALOG(about), VERSION);
    gtk_about_dialog_set_copyright(GTK_ABOUT_DIALOG(about), _("Copyright (C) 2008-2025"));
    gtk_about_dialog_set_comments(GTK_ABOUT_DIALOG(about), _("Terminal emulator for LXDE project"));
    gtk_about_dialog_set_website(GTK_ABOUT_DIALOG(about), "http://lxde.org/");
    gtk_about_dialog_set_authors(GTK_ABOUT_DIALOG(about), authors);
    gtk_about_dialog_set_translator_credits(GTK_ABOUT_DIALOG(about), _("translator-credits"));
    if (logo)
    {
        gtk_about_dialog_set_logo(GTK_ABOUT_DIALOG(about), GDK_PAINTABLE(logo));
        g_object_unref(logo);
    }
    else
    {
        gtk_about_dialog_set_logo_icon_name(GTK_ABOUT_DIALOG(about), "lxterminal");
    }
    gtk_window_present(GTK_WINDOW(about));
}

static const GActionEntry window_actions[] = {
    {"new-window", terminal_new_window_action},
    {"new-tab", terminal_new_tab_action},
    {"close-tab", terminal_close_tab_action},
    {"close-window", terminal_close_window_action},
    {"open-url", terminal_open_url_action},
    {"copy-url", terminal_copy_url_action},
    {"copy", terminal_copy_action},
    {"paste", terminal_paste_action},
    {"select-all", terminal_select_all_action},
    {"clear", terminal_clear_action},
    {"name-tab", terminal_name_tab_action},
    {"previous-tab", terminal_previous_tab_action},
    {"next-tab", terminal_next_tab_action},
    {"move-tab-left", terminal_move_tab_left_action},
    {"move-tab-right", terminal_move_tab_right_action},
    {"zoom-in", terminal_zoom_in_action},
    {"zoom-out", terminal_zoom_out_action},
    {"zoom-reset", terminal_zoom_reset_action},
    {"preferences", terminal_preferences_action},
    {"about", terminal_about_action},
};

static void terminal_switch_page_event(GtkNotebook *notebook, GtkWidget *page, guint num, LXTerminal *terminal)
{
    if (terminal->terms->len <= num)
        return;

    Term *term = g_ptr_array_index(terminal->terms, num);
    const gchar *title = term->user_specified_label
        ? gtk_label_get_text(GTK_LABEL(term->label))
        : vte_terminal_get_window_title(VTE_TERMINAL(term->vte));
    if (title && g_str_has_prefix(title, "* "))
        title += 2;
    gtk_label_set_text(GTK_LABEL(term->label), title ? title : _("LXTerminal"));
    gtk_window_set_title(GTK_WINDOW(terminal->window), title ? title : _("LXTerminal"));
}

static gboolean terminal_close_request_event(GtkWindow *window, LXTerminal *terminal)
{
    return !terminal_close_window_confirmation_dialog(terminal);
}

static gboolean terminal_close_window_confirmation_dialog(LXTerminal *terminal)
{
    if (!get_setting()->disable_confirm && terminal->terms->len > 1) {
        GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(terminal->window),
            GTK_DIALOG_MODAL,
            GTK_MESSAGE_QUESTION,
            GTK_BUTTONS_YES_NO,
            _("You are about to close %d tabs. Are you sure you want to continue?"),
            terminal->terms->len);
        gtk_window_set_title(GTK_WINDOW(dialog), _("Confirm close"));

        GMainLoop *loop = g_main_loop_new(NULL, FALSE);
        gint response = GTK_RESPONSE_NONE;
        g_signal_connect(dialog, "response", G_CALLBACK(terminal_dialog_response_store), &response);
        g_signal_connect_swapped(dialog, "response", G_CALLBACK(g_main_loop_quit), loop);
        gtk_window_present(GTK_WINDOW(dialog));
        g_main_loop_run(loop);
        g_main_loop_unref(loop);
        gtk_window_destroy(GTK_WINDOW(dialog));
        return response == GTK_RESPONSE_YES;
    }
    return TRUE;
}

static void terminal_dialog_response_store(GtkDialog *dialog, gint response, gpointer data)
{
    gint *stored_response = data;
    *stored_response = response;
}

static void terminal_window_exit(LXTerminal *terminal, GObject *where_the_object_was)
{
    LXTermWindow *lxtermwin = terminal->parent;
    g_free(terminal->profile);

    if (terminal->terms) {
        g_ptr_array_free(terminal->terms, TRUE);
        terminal->terms = NULL;
    }

    g_ptr_array_remove_index(lxtermwin->windows, terminal->index);
    for (guint i = terminal->index; i < lxtermwin->windows->len; i++) {
        LXTerminal *t = g_ptr_array_index(lxtermwin->windows, i);
        t->index--;
    }

    if (lxtermwin->windows->len == 0)
        g_application_quit(G_APPLICATION(lxtermwin->app));

    g_slice_free(LXTerminal, terminal);
}

static void terminal_child_exited_event(VteTerminal *vte, gint status, Term *term)
{
    LXTerminal *terminal = term->parent;
    if (term->exit_handler_id) {
        g_signal_handler_disconnect(G_OBJECT(term->vte), term->exit_handler_id);
        term->exit_handler_id = 0;
    }
    if (term->bell_handler_id) {
        g_signal_handler_disconnect(G_OBJECT(term->vte), term->bell_handler_id);
        term->bell_handler_id = 0;
    }

    if (terminal->terms->len == 1) {
        gtk_window_destroy(GTK_WINDOW(terminal->window));
        return;
    }

    gint removed_index = term->index;
    g_ptr_array_remove_index(terminal->terms, removed_index);
    for (guint i = removed_index; i < terminal->terms->len; i++) {
        Term *t = g_ptr_array_index(terminal->terms, i);
        t->index--;
    }
    gtk_notebook_remove_page(GTK_NOTEBOOK(terminal->notebook), removed_index);

    if (gtk_notebook_get_n_pages(GTK_NOTEBOOK(terminal->notebook)) == 1)
        gtk_notebook_set_show_tabs(GTK_NOTEBOOK(terminal->notebook), FALSE);
}

static void terminal_close_button_event(GtkButton *button, gpointer data)
{
    Term *term = data;
    terminal_child_exited_event(VTE_TERMINAL(term->vte), 0, term);
}

static void terminal_tab_pressed(GtkGestureClick *gesture, gint n_press, double x, double y, gpointer data)
{
    if (gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture)) == 2)
        terminal_close_button_event(NULL, data);
}

static gchar *terminal_get_match_at(VteTerminal *vte, double x, double y)
{
    gint tag;
    return vte_terminal_check_match_at(vte, x, y, &tag);
}

static void terminal_popup_closed(GtkPopover *popover, Term *term);

static void terminal_popup_unparent(Term *term)
{
    if (!term->popup)
        return;

    g_signal_handlers_disconnect_by_func(term->popup, G_CALLBACK(terminal_popup_closed), term);
    gtk_widget_unparent(term->popup);
    term->popup = NULL;
}

static void terminal_popup_closed(GtkPopover *popover, Term *term)
{
    if (term->popup == GTK_WIDGET(popover)) {
        gtk_widget_unparent(GTK_WIDGET(popover));
        term->popup = NULL;
    }
}

static void terminal_popup_copy(GtkButton *button, Term *term)
{
    terminal_copy_action(NULL, NULL, term->parent);
    gtk_popover_popdown(GTK_POPOVER(term->popup));
}

static void terminal_popup_paste(GtkButton *button, Term *term)
{
    terminal_paste_action(NULL, NULL, term->parent);
    gtk_popover_popdown(GTK_POPOVER(term->popup));
}

static void terminal_popup_select_all(GtkButton *button, Term *term)
{
    terminal_select_all_action(NULL, NULL, term->parent);
    gtk_popover_popdown(GTK_POPOVER(term->popup));
}

static void terminal_popup_preferences(GtkButton *button, Term *term)
{
    terminal_preferences_dialog(term->parent);
    gtk_popover_popdown(GTK_POPOVER(term->popup));
}

static GtkWidget *terminal_popup_button_new(const gchar *label, GCallback callback, Term *term)
{
    GtkWidget *button = gtk_button_new_with_mnemonic(label);
    GtkWidget *child = gtk_button_get_child(GTK_BUTTON(button));
    gtk_widget_add_css_class(button, "lxterminal-popup-item");
    gtk_widget_set_halign(button, GTK_ALIGN_FILL);
    gtk_widget_set_hexpand(button, TRUE);
    if (child)
    {
        gtk_widget_set_halign(child, GTK_ALIGN_START);
        gtk_widget_set_hexpand(child, TRUE);
    }
    g_signal_connect(button, "clicked", callback, term);
    return button;
}

static void terminal_show_popup_menu(VteTerminal *vte, double x, double y, Term *term)
{
    GtkWidget *box;
    GtkWidget *separator;
    GdkRectangle rect = {(int)x, (int)y, 1, 1};

    terminal_popup_unparent(term);

    term->popup = gtk_popover_new();
    gtk_widget_add_css_class(term->popup, "lxterminal-popup");
    gtk_widget_set_size_request(term->popup, 220, -1);
    gtk_widget_set_parent(term->popup, GTK_WIDGET(vte));
    gtk_popover_set_has_arrow(GTK_POPOVER(term->popup), FALSE);

    box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_top(box, 0);
    gtk_widget_set_margin_bottom(box, 0);
    gtk_widget_set_margin_start(box, 0);
    gtk_widget_set_margin_end(box, 0);
    gtk_popover_set_child(GTK_POPOVER(term->popup), box);

    gtk_box_append(GTK_BOX(box), terminal_popup_button_new(_("Cop_y"), G_CALLBACK(terminal_popup_copy), term));
    gtk_box_append(GTK_BOX(box), terminal_popup_button_new(_("_Paste"), G_CALLBACK(terminal_popup_paste), term));
    gtk_box_append(GTK_BOX(box), terminal_popup_button_new(_("Select _All"), G_CALLBACK(terminal_popup_select_all), term));
    separator = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_box_append(GTK_BOX(box), separator);
    gtk_box_append(GTK_BOX(box), terminal_popup_button_new(_("Preference_s"), G_CALLBACK(terminal_popup_preferences), term));

    gtk_popover_set_pointing_to(GTK_POPOVER(term->popup), &rect);
    g_signal_connect(term->popup, "closed", G_CALLBACK(terminal_popup_closed), term);
    gtk_popover_popup(GTK_POPOVER(term->popup));
}

static void terminal_vte_pressed(GtkGestureClick *gesture, gint n_press, double x, double y, gpointer data)
{
    Term *term = data;
    guint button = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture));
    GdkModifierType state = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(gesture));

    term->press_x = x;
    term->press_y = y;

    if (button == 3) {
        terminal_show_popup_menu(VTE_TERMINAL(term->vte), x, y, term);
    } else if (button == 1 && (state & GDK_CONTROL_MASK)) {
        gchar *match = terminal_get_match_at(VTE_TERMINAL(term->vte), x, y);
        if (match) {
            gchar *cmd = g_strdup_printf("xdg-open %s", match);
            if (!g_spawn_command_line_async(cmd, NULL))
                g_warning("Failed to launch xdg-open. The command was `%s'", cmd);
            g_free(cmd);
            g_free(match);
        }
    }
}

static void terminal_vte_cursor_moved_event(VteTerminal *vte, Term *term)
{
    LXTerminal *terminal = term->parent;
    Term *active = terminal_current_term(terminal);
    if (active != term) {
        const gchar *title = term->user_specified_label
            ? gtk_label_get_text(GTK_LABEL(term->label))
            : vte_terminal_get_window_title(vte);
        gchar *marked = g_strdup_printf("* %s", title ? title : _("LXTerminal"));
        gchar *escaped = g_markup_escape_text(marked, -1);
        gchar *markup = g_strdup_printf("<b>%s</b>", escaped);
        gtk_label_set_markup(GTK_LABEL(term->label), markup);
        g_free(markup);
        g_free(escaped);
        g_free(marked);
    }
}

static gboolean terminal_visual_bell_clear(gpointer data)
{
    GtkWidget *vte = data;
    gtk_widget_remove_css_class(vte, "lxterminal-visual-bell");
    g_object_unref(vte);
    return G_SOURCE_REMOVE;
}

static void terminal_vte_visual_bell(VteTerminal *vte, Term *term)
{
    gtk_widget_add_css_class(GTK_WIDGET(vte), "lxterminal-visual-bell");
    g_timeout_add(120, terminal_visual_bell_clear, g_object_ref(vte));
}

static void terminal_window_title_changed_event(GtkWidget *vte, Term *term)
{
    if (!term->user_specified_label) {
        const gchar *title = vte_terminal_get_window_title(VTE_TERMINAL(vte));
        gtk_label_set_text(GTK_LABEL(term->label), title ? title : _("LXTerminal"));
        gtk_widget_set_tooltip_text(term->label, title);
        if (term == terminal_current_term(term->parent))
            gtk_window_set_title(GTK_WINDOW(term->parent->window), title ? title : _("LXTerminal"));
    }
}

static void terminal_settings_apply_to_term(LXTerminal *terminal, Term *term)
{
    Setting *setting = get_setting();
    PangoFontDescription *font_desc = pango_font_description_from_string(setting->font_name);
    vte_terminal_set_font(VTE_TERMINAL(term->vte), font_desc);
    pango_font_description_free(font_desc);

    cairo_font_options_t *font_options = cairo_font_options_create();
    cairo_font_options_set_hint_metrics(font_options, CAIRO_HINT_METRICS_ON);
    cairo_font_options_set_hint_style(font_options, CAIRO_HINT_STYLE_FULL);
    vte_terminal_set_font_options(VTE_TERMINAL(term->vte), font_options);
    cairo_font_options_destroy(font_options);

    vte_terminal_set_font_scale(VTE_TERMINAL(term->vte), terminal->scale);
    vte_terminal_set_cell_width_scale(VTE_TERMINAL(term->vte), 1.0);
    vte_terminal_set_cell_height_scale(VTE_TERMINAL(term->vte), 1.0);
    vte_terminal_set_word_char_exceptions(VTE_TERMINAL(term->vte), setting->word_selection_characters);
    vte_terminal_set_scrollback_lines(VTE_TERMINAL(term->vte), setting->scrollback);
    vte_terminal_set_allow_bold(VTE_TERMINAL(term->vte), !setting->disallow_bold);
    vte_terminal_set_bold_is_bright(VTE_TERMINAL(term->vte), setting->bold_bright);
    vte_terminal_set_cursor_blink_mode(VTE_TERMINAL(term->vte), setting->cursor_blink ? VTE_CURSOR_BLINK_ON : VTE_CURSOR_BLINK_OFF);
    vte_terminal_set_cursor_shape(VTE_TERMINAL(term->vte), setting->cursor_underline ? VTE_CURSOR_SHAPE_UNDERLINE : VTE_CURSOR_SHAPE_BLOCK);
    vte_terminal_set_audible_bell(VTE_TERMINAL(term->vte), setting->audible_bell);
    vte_terminal_set_mouse_autohide(VTE_TERMINAL(term->vte), setting->hide_pointer);
    vte_terminal_set_colors(VTE_TERMINAL(term->vte), &setting->foreground_color, &setting->background_color, setting->palette_color, 16);

    gtk_widget_set_visible(term->scrollbar, !setting->hide_scroll_bar);
    gtk_widget_set_visible(term->close_button, !setting->hide_close_button);

    if (setting->visual_bell && term->bell_handler_id == 0)
    {
        term->bell_handler_id = g_signal_connect(term->vte, "bell", G_CALLBACK(terminal_vte_visual_bell), term);
    }
    else if (!setting->visual_bell && term->bell_handler_id != 0)
    {
        g_signal_handler_disconnect(term->vte, term->bell_handler_id);
        term->bell_handler_id = 0;
    }
}

static void terminal_spawn_cb(VteTerminal *vte, GPid pid, GError *error, gpointer data)
{
    Term *term = data;
    if (error) {
        g_warning("Failed to spawn terminal child: %s", error->message);
        return;
    }
    term->pid = pid;
}

static Term *terminal_new(LXTerminal *terminal, const gchar *label, const gchar *pwd, gchar **env, gchar **exec)
{
    Setting *setting = get_setting();
    Term *term = g_slice_new0(Term);
    term->parent = terminal;
    term->vte = vte_terminal_new();
    gtk_widget_add_css_class(term->vte, "lxterminal-vte");
    term->box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    term->scrollbar = gtk_scrollbar_new(GTK_ORIENTATION_VERTICAL, gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(term->vte)));
    gtk_box_append(GTK_BOX(term->box), term->vte);
    gtk_box_append(GTK_BOX(term->box), term->scrollbar);
    gtk_widget_set_hexpand(term->vte, TRUE);
    gtk_widget_set_vexpand(term->vte, TRUE);

    setlocale(LC_ALL, "");
    vte_terminal_set_backspace_binding(VTE_TERMINAL(term->vte), VTE_ERASE_ASCII_DELETE);
    vte_terminal_set_delete_binding(VTE_TERMINAL(term->vte), VTE_ERASE_DELETE_SEQUENCE);

    VteRegex *dingus1 = vte_regex_new_for_match(DINGUS1, -1, PCRE2_UTF | PCRE2_NO_UTF_CHECK | PCRE2_UCP | PCRE2_MULTILINE, NULL);
    VteRegex *dingus2 = vte_regex_new_for_match(DINGUS2, -1, PCRE2_UTF | PCRE2_NO_UTF_CHECK | PCRE2_UCP | PCRE2_MULTILINE, NULL);
    gint ret = vte_terminal_match_add_regex(VTE_TERMINAL(term->vte), dingus1, 0);
    vte_terminal_match_set_cursor_name(VTE_TERMINAL(term->vte), ret, "pointer");
    ret = vte_terminal_match_add_regex(VTE_TERMINAL(term->vte), dingus2, 0);
    vte_terminal_match_set_cursor_name(VTE_TERMINAL(term->vte), ret, "pointer");
    vte_regex_unref(dingus1);
    vte_regex_unref(dingus2);

    if (exec == NULL) {
        exec = g_malloc(3 * sizeof(gchar *));
        exec[0] = g_strdup(terminal_get_preferred_shell());
        exec[1] = g_path_get_basename(exec[0]);
        exec[2] = NULL;
    }

    term->label = gtk_label_new(label ? label : _("LXTerminal"));
    term->user_specified_label = label != NULL;
    gtk_widget_set_size_request(term->label, setting->tab_width, -1);
    gtk_label_set_ellipsize(GTK_LABEL(term->label), PANGO_ELLIPSIZE_END);
    gtk_widget_set_valign(term->label, GTK_ALIGN_CENTER);

    term->tab = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_widget_add_css_class(term->tab, "lxterminal-tab");
    term->close_button = gtk_button_new_from_icon_name("window-close-symbolic");
    gtk_widget_remove_css_class(term->close_button, "image-button");
    gtk_widget_remove_css_class(term->close_button, "circular");
    gtk_widget_add_css_class(term->close_button, "lxterminal-tab-close");
    gtk_widget_set_focusable(term->close_button, FALSE);
    gtk_widget_set_halign(term->close_button, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(term->close_button, GTK_ALIGN_CENTER);
    gtk_widget_set_size_request(term->close_button, 18, 18);
    gtk_box_append(GTK_BOX(term->tab), term->label);
    gtk_box_append(GTK_BOX(term->tab), term->close_button);

    GtkGesture *tab_gesture = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(tab_gesture), 0);
    g_signal_connect(tab_gesture, "pressed", G_CALLBACK(terminal_tab_pressed), term);
    gtk_widget_add_controller(term->tab, GTK_EVENT_CONTROLLER(tab_gesture));

    GtkGesture *vte_gesture = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(vte_gesture), 0);
    g_signal_connect(vte_gesture, "pressed", G_CALLBACK(terminal_vte_pressed), term);
    gtk_widget_add_controller(term->vte, GTK_EVENT_CONTROLLER(vte_gesture));

    g_signal_connect(term->close_button, "clicked", G_CALLBACK(terminal_close_button_event), term);
    term->exit_handler_id = g_signal_connect(term->vte, "child-exited", G_CALLBACK(terminal_child_exited_event), term);
    g_signal_connect(term->vte, "cursor-moved", G_CALLBACK(terminal_vte_cursor_moved_event), term);
    g_signal_connect(term->vte, "window-title-changed", G_CALLBACK(terminal_window_title_changed_event), term);

    if (!label)
        vte_terminal_feed(VTE_TERMINAL(term->vte), "\033]0;LXTerminal\007", -1);

    vte_terminal_spawn_async(VTE_TERMINAL(term->vte),
        VTE_PTY_NO_LASTLOG | VTE_PTY_NO_UTMP | VTE_PTY_NO_WTMP,
        pwd,
        exec,
        env,
        G_SPAWN_SEARCH_PATH | G_SPAWN_FILE_AND_ARGV_ZERO,
        NULL,
        NULL,
        NULL,
        -1,
        NULL,
        terminal_spawn_cb,
        term);
    g_strfreev(exec);

    terminal_settings_apply_to_term(terminal, term);
    return term;
}

static void terminal_new_tab(LXTerminal *terminal, const gchar *label)
{
    gchar *pwd = terminal_get_current_dir(terminal);
    Term *term = terminal_new(terminal, label, pwd, NULL, NULL);
    g_free(pwd);

    gtk_notebook_append_page(GTK_NOTEBOOK(terminal->notebook), term->box, term->tab);
    term->index = gtk_notebook_get_n_pages(GTK_NOTEBOOK(terminal->notebook)) - 1;
    g_ptr_array_add(terminal->terms, term);
    gtk_notebook_set_current_page(GTK_NOTEBOOK(terminal->notebook), term->index);
    gtk_notebook_set_show_tabs(GTK_NOTEBOOK(terminal->notebook), terminal->terms->len > 1);
}

static void terminal_free(Term *term)
{
    terminal_popup_unparent(term);
    g_free(term->matched_url);
    g_slice_free(Term, term);
}

static GtkWidget *terminal_menubar_new(void)
{
    GMenu *root = g_menu_new();
    add_menu_section(root, _("_File"), file_menu);
    add_menu_section(root, _("_Edit"), edit_menu);
    add_menu_section(root, _("_Tabs"), tabs_menu);
    add_menu_section(root, _("_Help"), help_menu);
    GtkWidget *menubar = gtk_popover_menu_bar_new_from_model(G_MENU_MODEL(root));
    gtk_widget_add_css_class(menubar, "lxterminal-menubar");
    g_object_unref(root);
    return menubar;
}

gboolean lxterminal_process_arguments(gint argc, gchar **argv, CommandArguments *arguments)
{
    memset(arguments, 0, sizeof(CommandArguments));
    arguments->executable = argv[0];
    gchar **argv_cursor = argv;
    gint cmd_len = 0;

    while (argc > 1) {
        argc--;
        argv_cursor++;
        gchar *argument = *argv_cursor;

        if (strncmp(argument, "--command=", 10) == 0) {
            g_strfreev(arguments->command);
            g_shell_parse_argv(&argument[10], &cmd_len, &arguments->command, NULL);
        } else if ((strcmp(argument, "--command") == 0) || (strcmp(argument, "-e") == 0)) {
            g_strfreev(arguments->command);
            cmd_len = 0;
            arguments->command = g_malloc(argc * sizeof(gchar *));
            while (argc > 1) {
                argc--;
                argv_cursor++;
                arguments->command[cmd_len++] = g_strdup(*argv_cursor);
            }
            arguments->command[cmd_len++] = NULL;
        } else if (strncmp(argument, "--geometry=", 11) == 0) {
            unsigned int width, height;
            if (internal_parse_geometry(&argument[11], &width, &height)) {
                arguments->geometry_parsed = TRUE;
                arguments->geometry_columns = width;
                arguments->geometry_rows = height;
            }
        } else if ((strcmp(argument, "--loginshell") == 0) || (strcmp(argument, "-l") == 0)) {
            arguments->login_shell = TRUE;
        } else if (strncmp(argument, "--title=", 8) == 0) {
            arguments->title = &argument[8];
        } else if (strncmp(argument, "--tabs=", 7) == 0) {
            arguments->tabs = &argument[7];
        } else if (((strcmp(argument, "--title") == 0) || (strcmp(argument, "-t") == 0) || (strcmp(argument, "-T") == 0)) && argc > 1) {
            argc--;
            argv_cursor++;
            arguments->title = *argv_cursor;
        } else if (strncmp(argument, "--working-directory=", 20) == 0) {
            arguments->working_directory = &argument[20];
        } else if (strncmp(argument, "--profile=", 10) == 0) {
            arguments->profile = &argument[10];
        } else if (strcmp(argument, "--no-remote") == 0) {
            arguments->no_remote = TRUE;
        } else if (strcmp(argument, "-v") == 0 || strcmp(argument, "--version") == 0) {
            printf("%s\n", PACKAGE_STRING);
            return FALSE;
        } else {
            printf("%s\n", usage_display);
            return FALSE;
        }
    }

    if (arguments->login_shell) {
        const gchar *shell = terminal_get_preferred_shell();
        gchar *shellname = g_path_get_basename(shell);
        if (arguments->command == NULL) {
            arguments->command = g_malloc(3 * sizeof(gchar *));
            arguments->command[0] = g_strdup(shell);
            arguments->command[1] = g_strdup_printf("-%s", shellname);
            arguments->command[2] = NULL;
        } else {
            gchar **tmp = g_malloc((cmd_len + 4) * sizeof(gchar *));
            tmp[0] = g_strdup(shell);
            tmp[1] = g_strdup_printf("-%s", shellname);
            tmp[2] = g_strdup("-c");
            memcpy(tmp + 3, arguments->command, cmd_len * sizeof(gchar *));
            tmp[cmd_len + 3] = NULL;
            g_free(arguments->command);
            arguments->command = tmp;
        }
        g_free(shellname);
    } else if (arguments->command != NULL) {
        gchar **tmp = g_malloc((cmd_len + 2) * sizeof(gchar *));
        tmp[0] = g_strdup(arguments->command[0]);
        memcpy(tmp + 1, arguments->command, cmd_len * sizeof(gchar *));
        tmp[cmd_len + 1] = NULL;
        g_free(arguments->command);
        arguments->command = tmp;
    }
    return TRUE;
}

LXTerminal *lxterminal_initialize(LXTermWindow *lxtermwin, CommandArguments *arguments)
{
    LXTerminal *terminal = g_slice_new0(LXTerminal);
    terminal->parent = lxtermwin;
    terminal->terms = g_ptr_array_new_with_free_func((GDestroyNotify)terminal_free);
    terminal->login_shell = arguments->login_shell;
    terminal->scale = 1.0;
    terminal->profile = g_strdup(arguments->profile);
    g_ptr_array_add(lxtermwin->windows, terminal);
    terminal->index = lxtermwin->windows->len - 1;

    Setting *setting = get_setting();
    terminal->window = gtk_application_window_new(lxtermwin->app);
    gtk_window_set_icon_name(GTK_WINDOW(terminal->window), "lxterminal");
    gtk_window_set_default_size(GTK_WINDOW(terminal->window), 640, 480);
    g_action_map_add_action_entries(G_ACTION_MAP(terminal->window), window_actions, G_N_ELEMENTS(window_actions), terminal);
    g_object_weak_ref(G_OBJECT(terminal->window), (GWeakNotify)terminal_window_exit, terminal);

    terminal->box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_window_set_child(GTK_WINDOW(terminal->window), terminal->box);

    terminal->menu = terminal_menubar_new();
    gtk_box_append(GTK_BOX(terminal->box), terminal->menu);
    gtk_widget_set_visible(terminal->menu, !setting->hide_menu_bar);

    terminal->notebook = gtk_notebook_new();
    gtk_notebook_set_scrollable(GTK_NOTEBOOK(terminal->notebook), TRUE);
    gtk_notebook_set_show_tabs(GTK_NOTEBOOK(terminal->notebook), FALSE);
    gtk_notebook_set_show_border(GTK_NOTEBOOK(terminal->notebook), FALSE);
    gtk_widget_set_hexpand(terminal->notebook, TRUE);
    gtk_widget_set_vexpand(terminal->notebook, TRUE);
    gtk_box_append(GTK_BOX(terminal->box), terminal->notebook);

    g_signal_connect(terminal->notebook, "switch-page", G_CALLBACK(terminal_switch_page_event), terminal);
    g_signal_connect(terminal->window, "close-request", G_CALLBACK(terminal_close_request_event), terminal);

    gchar *local_working_directory = NULL;
    if (arguments->working_directory == NULL)
        local_working_directory = g_get_current_dir();

    Term *term = terminal_new(terminal,
        arguments->title,
        arguments->working_directory ? arguments->working_directory : local_working_directory,
        NULL,
        arguments->command);
    g_free(local_working_directory);

    vte_terminal_set_size(VTE_TERMINAL(term->vte),
        arguments->geometry_parsed ? arguments->geometry_columns : setting->geometry_columns,
        arguments->geometry_parsed ? arguments->geometry_rows : setting->geometry_rows);

    gtk_notebook_append_page(GTK_NOTEBOOK(terminal->notebook), term->box, term->tab);
    term->index = gtk_notebook_get_n_pages(GTK_NOTEBOOK(terminal->notebook)) - 1;
    g_ptr_array_add(terminal->terms, term);
    gtk_window_set_title(GTK_WINDOW(terminal->window), gtk_label_get_text(GTK_LABEL(term->label)));

    if (arguments->tabs && arguments->tabs[0] != '\0') {
        gchar **tabs = g_strsplit(arguments->tabs, ",", -1);
        if (tabs[0] && tabs[0][0]) {
            term->user_specified_label = TRUE;
            gtk_label_set_text(GTK_LABEL(term->label), tabs[0]);
        }
        for (gint i = 1; tabs[i] && tabs[i][0]; i++)
            terminal_new_tab(terminal, tabs[i]);
        g_strfreev(tabs);
    }

    terminal_settings_apply(terminal);
    gtk_window_present(GTK_WINDOW(terminal->window));
    return terminal;
}

static void terminal_settings_apply(LXTerminal *terminal)
{
    Setting *setting = get_setting();
    terminal->tab_position = terminal_tab_get_position_id(setting->tab_position);
    gtk_notebook_set_tab_pos(GTK_NOTEBOOK(terminal->notebook), terminal->tab_position == 1 ? GTK_POS_BOTTOM :
        terminal->tab_position == 2 ? GTK_POS_LEFT :
        terminal->tab_position == 3 ? GTK_POS_RIGHT : GTK_POS_TOP);
    gtk_widget_set_visible(terminal->menu, !setting->hide_menu_bar);

    for (guint i = 0; i < terminal->terms->len; i++)
        terminal_settings_apply_to_term(terminal, g_ptr_array_index(terminal->terms, i));
}

void terminal_settings_apply_to_all(LXTerminal *terminal)
{
    terminal_update_menu_shortcuts(get_setting());
    g_ptr_array_foreach(terminal->parent->windows, (GFunc)terminal_settings_apply, NULL);
    get_setting()->geometry_change = FALSE;
}

static void application_activate(GtkApplication *application, gpointer data)
{
    LXTermWindow *lxtermwin = data;
    if (lxtermwin && lxtermwin->windows && lxtermwin->windows->len > 0) {
        LXTerminal *terminal = g_ptr_array_index(lxtermwin->windows, 0);
        gtk_window_present(GTK_WINDOW(terminal->window));
    }
}

static void terminal_install_css(void)
{
    GtkCssProvider *provider = gtk_css_provider_new();
    gchar *css_path = g_build_filename(PACKAGE_DATA_DIR, "lxterminal", "lxterminal.css", NULL);

    if (g_file_test(css_path, G_FILE_TEST_EXISTS))
    {
        gtk_css_provider_load_from_path(provider, css_path);
    }
    else
    {
        gtk_css_provider_load_from_path(provider, "data/lxterminal.css");
    }

    gtk_style_context_add_provider_for_display(gdk_display_get_default(),
        GTK_STYLE_PROVIDER(provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_free(css_path);
    g_object_unref(provider);
}

int main(gint argc, gchar **argv)
{
#ifdef ENABLE_NLS
    bindtextdomain(GETTEXT_PACKAGE, PACKAGE_LOCALE_DIR);
    bind_textdomain_codeset(GETTEXT_PACKAGE, "UTF-8");
    textdomain(GETTEXT_PACKAGE);
#endif

    CommandArguments arguments;
    if (!lxterminal_process_arguments(argc, argv, &arguments))
        return 0;

    app = gtk_application_new("org.lxde.lxterminal", G_APPLICATION_DEFAULT_FLAGS);
    gtk_init();
    terminal_install_css();
    if (!g_application_register(G_APPLICATION(app), NULL, NULL))
        return 1;

    LXTermWindow *lxtermwin = g_slice_new0(LXTermWindow);
    lxtermwin->app = app;
    g_signal_connect(app, "activate", G_CALLBACK(application_activate), lxtermwin);

    if (!arguments.no_remote && !lxterminal_socket_initialize(lxtermwin, arguments.profile, argc, argv))
        return 0;

    load_setting(arguments.profile);
    lxtermwin->windows = g_ptr_array_new();
    terminal_update_menu_shortcuts(get_setting());
    lxterminal_initialize(lxtermwin, &arguments);

    int status = g_application_run(G_APPLICATION(app), 0, NULL);
    g_object_unref(app);
    return status;
}
