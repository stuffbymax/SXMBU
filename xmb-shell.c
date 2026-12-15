#include <gtk/gtk.h>
#include <gio/gdesktopappinfo.h>
#include <garcon/garcon.h>
#include <locale.h>
#include <math.h>

typedef struct Shell Shell;

typedef struct {
    GDesktopAppInfo *info;
    char *name;
    char *icon;
    gboolean enter_xfce;
    Shell *shell;
} AppEntry;

typedef struct {
    char *name;
    char *icon;
    GPtrArray *apps;
} Category;

struct Shell {
    GtkWidget *window;
    GtkWidget *category_bar;
    GtkWidget *category_name;
    GtkWidget *app_scroller;
    GtkWidget *app_column;
    GtkWidget *app_count;
    GtkWidget *selected_name;
    GtkWidget *selected_description;
    GtkWidget *clock;
    GtkWidget *background;
    GPtrArray *apps;
    GPtrArray *categories;
    GPtrArray *visible_buttons;
    guint animation_source;
    guint active_category;
    guint selected_app;
};

static void app_entry_free(gpointer data)
{
    AppEntry *entry = data;
    g_clear_object(&entry->info);
    g_free(entry->name);
    g_free(entry->icon);
    g_free(entry);
}

static void category_free(gpointer data)
{
    Category *category = data;
    g_free(category->name);
    g_free(category->icon);
    g_ptr_array_unref(category->apps);
    g_free(category);
}

static gint compare_apps(gconstpointer left, gconstpointer right)
{
    const AppEntry *left_entry = *(AppEntry * const *)left;
    const AppEntry *right_entry = *(AppEntry * const *)right;
    return g_utf8_collate(left_entry->name, right_entry->name);
}

static Category *category_new(const char *name, const char *icon)
{
    Category *category = g_new0(Category, 1);
    category->name = g_strdup(name);
    category->icon = g_strdup(icon && *icon ? icon : "applications-other");
    category->apps = g_ptr_array_new();
    return category;
}

static AppEntry *entry_from_menu_item(GarconMenuItem *item)
{
    GFile *file = garcon_menu_item_get_file(item);
    char *path = file ? g_file_get_path(file) : NULL;
    GDesktopAppInfo *info = path ? g_desktop_app_info_new_from_filename(path) : NULL;
    g_free(path);
    if (!info)
        return NULL;

    AppEntry *entry = g_new0(AppEntry, 1);
    entry->info = info;
    entry->name = g_strdup(g_app_info_get_display_name(G_APP_INFO(info)));
    entry->icon = g_strdup(garcon_menu_item_get_icon_name(item));
    if (!entry->icon || !*entry->icon) {
        g_free(entry->icon);
        entry->icon = g_strdup("application-x-executable");
    }
    return entry;
}

static void collect_menu_items(Shell *shell, GarconMenu *menu, Category *category,
    GHashTable *entries_by_id)
{
    GList *items = garcon_menu_get_items(menu);
    for (GList *item_link = items; item_link; item_link = item_link->next) {
        GarconMenuItem *item = GARCON_MENU_ITEM(item_link->data);
        const char *id = garcon_menu_item_get_desktop_id(item);
        if (!id || !garcon_menu_element_get_visible(GARCON_MENU_ELEMENT(item)) ||
            garcon_menu_item_get_no_display(item))
            continue;

        AppEntry *entry = g_hash_table_lookup(entries_by_id, id);
        if (!entry) {
            entry = entry_from_menu_item(item);
            if (!entry)
                continue;
            g_hash_table_insert(entries_by_id, g_strdup(id), entry);
            g_ptr_array_add(shell->apps, entry);
            Category *all = g_ptr_array_index(shell->categories, 0);
            g_ptr_array_add(all->apps, entry);
        }
        if (category && !g_ptr_array_find(category->apps, entry, NULL))
            g_ptr_array_add(category->apps, entry);
    }

    GList *menus = garcon_menu_get_menus(menu);
    for (GList *menu_link = menus; menu_link; menu_link = menu_link->next)
        collect_menu_items(shell, GARCON_MENU(menu_link->data), category, entries_by_id);
}

static gboolean load_applications_menu(Shell *shell)
{
    GError *error = NULL;
    GarconMenu *menu = garcon_menu_new_applications();
    if (!garcon_menu_load(menu, NULL, &error)) {
        g_warning("Could not load the XFCE applications menu: %s", error->message);
        g_clear_error(&error);
        g_object_unref(menu);
        return FALSE;
    }

    Category *all = category_new("All", "applications-other");
    g_ptr_array_add(shell->categories, all);
    GHashTable *entries_by_id = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    GList *menus = garcon_menu_get_menus(menu);
    for (GList *menu_link = menus; menu_link; menu_link = menu_link->next) {
        GarconMenu *submenu = GARCON_MENU(menu_link->data);
        GarconMenuDirectory *directory = garcon_menu_get_directory(submenu);
        const char *name = directory ? garcon_menu_directory_get_name(directory) : "Applications";
        const char *icon = directory ? garcon_menu_directory_get_icon_name(directory) : NULL;
        Category *category = category_new(name ? name : "Applications", icon);
        g_ptr_array_add(shell->categories, category);
        collect_menu_items(shell, submenu, category, entries_by_id);
    }

    Category *xfce = category_new("XFCE 4", "xfce4-logo");
    g_ptr_array_add(shell->categories, xfce);
    AppEntry *xfce_entry = g_new0(AppEntry, 1);
    xfce_entry->name = g_strdup("Enter XFCE 4 Desktop");
    xfce_entry->icon = g_strdup("xfce4-session");
    xfce_entry->enter_xfce = TRUE;
    xfce_entry->shell = shell;
    g_ptr_array_add(shell->apps, xfce_entry);
    g_ptr_array_add(all->apps, xfce_entry);
    g_ptr_array_add(xfce->apps, xfce_entry);

    g_ptr_array_sort(shell->apps, compare_apps);
    for (guint i = 0; i < shell->categories->len; i++) {
        Category *category = g_ptr_array_index(shell->categories, i);
        g_ptr_array_sort(category->apps, compare_apps);
    }
    g_hash_table_unref(entries_by_id);
    g_object_unref(menu);
    return TRUE;
}

static void launch_app(GtkButton *button, gpointer data)
{
    (void)button;
    AppEntry *entry = data;
    if (entry->enter_xfce) {
        const char *runtime_dir = g_get_user_runtime_dir();
        char *marker = g_build_filename(runtime_dir ? runtime_dir : g_get_home_dir(),
            "sgbu-enter-xfce", NULL);
        g_mkdir_with_parents(runtime_dir ? runtime_dir : g_get_home_dir(), 0700);
        GError *error = NULL;
        if (!g_file_set_contents(marker, "xfce\n", -1, &error)) {
            g_warning("Could not enter XFCE mode: %s", error->message);
            g_error_free(error);
        } else if (entry->shell && entry->shell->window) {
            gtk_widget_destroy(entry->shell->window);
        }
        g_free(marker);
        return;
    }
    GError *error = NULL;
    if (!g_app_info_launch(G_APP_INFO(entry->info), NULL, NULL, &error)) {
        g_warning("Could not launch %s: %s", entry->name, error->message);
        g_error_free(error);
    }
}

static void clear_app_strip(GtkWidget *strip)
{
    GList *children = gtk_container_get_children(GTK_CONTAINER(strip));
    for (GList *item = children; item; item = item->next)
        gtk_widget_destroy(GTK_WIDGET(item->data));
    g_list_free(children);
}

static void update_selection(Shell *shell, guint selected)
{
    if (selected >= shell->visible_buttons->len)
        return;

    for (guint i = 0; i < shell->visible_buttons->len; i++) {
        GtkWidget *button = g_ptr_array_index(shell->visible_buttons, i);
        GtkStyleContext *context = gtk_widget_get_style_context(button);
        if (i == selected) {
            gtk_style_context_add_class(context, "selected");
        } else {
            gtk_style_context_remove_class(context, "selected");
        }

        GtkWidget *box = gtk_bin_get_child(GTK_BIN(button));
        GList *row_children = gtk_container_get_children(GTK_CONTAINER(box));
        if (row_children)
            gtk_image_set_pixel_size(GTK_IMAGE(row_children->data), i == selected ? 72 : 40);
        g_list_free(row_children);
    }

    shell->selected_app = selected;
    GtkWidget *button = g_ptr_array_index(shell->visible_buttons, selected);
    gtk_widget_grab_focus(button);
    gint x = 0;
    gint y = 0;
    if (gtk_widget_translate_coordinates(button, shell->app_column, 0, 0, &x, &y)) {
        GtkAllocation allocation;
        gtk_widget_get_allocation(button, &allocation);
        gtk_adjustment_clamp_page(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(shell->app_scroller)),
            y, y + allocation.height);
    }

    AppEntry *entry = g_object_get_data(G_OBJECT(button), "app-entry");
    Category *category = g_ptr_array_index(shell->categories, shell->active_category);
    gtk_label_set_text(GTK_LABEL(shell->category_name), category->name);
    char *count = g_strdup_printf("%u APPLICATION%s", category->apps->len,
        category->apps->len == 1 ? "" : "S");
    gtk_label_set_text(GTK_LABEL(shell->app_count), count);
    g_free(count);
    gtk_label_set_text(GTK_LABEL(shell->selected_name), entry->name);
    const char *description = entry->enter_xfce
        ? "Switch from the XMB shell to a normal XFCE 4 desktop"
        : (entry->info ? g_app_info_get_description(G_APP_INFO(entry->info)) : NULL);
    gtk_label_set_text(GTK_LABEL(shell->selected_description),
        description && *description ? description : "Press Enter or A to launch");
}

static gboolean tile_focus_in(GtkWidget *widget, GdkEventFocus *event, gpointer data)
{
    (void)event;
    Shell *shell = data;
    guint index = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(widget), "app-index"));
    if (index < shell->visible_buttons->len && index != shell->selected_app)
        update_selection(shell, index);
    return FALSE;
}

static GtkWidget *create_app_icon(const char *icon_name)
{
    if (g_path_is_absolute(icon_name) && g_file_test(icon_name, G_FILE_TEST_EXISTS)) {
        GFile *file = g_file_new_for_path(icon_name);
        GIcon *icon = g_file_icon_new(file);
        GtkWidget *image = gtk_image_new_from_gicon(icon, GTK_ICON_SIZE_DIALOG);
        g_object_unref(icon);
        g_object_unref(file);
        return image;
    }
    return gtk_image_new_from_icon_name(icon_name, GTK_ICON_SIZE_DIALOG);
}

static void show_category(Shell *shell, guint category_index)
{
    shell->active_category = category_index;
    clear_app_strip(shell->app_column);
    g_ptr_array_set_size(shell->visible_buttons, 0);

    Category *category = g_ptr_array_index(shell->categories, category_index);
    guint shown = category->apps->len;
    gtk_label_set_text(GTK_LABEL(shell->category_name), category->name);
    char *count = g_strdup_printf("%u APPLICATION%s", shown, shown == 1 ? "" : "S");
    gtk_label_set_text(GTK_LABEL(shell->app_count), count);
    g_free(count);
    for (guint i = 0; i < shown; i++) {
        AppEntry *entry = g_ptr_array_index(category->apps, i);
        GtkWidget *button = gtk_button_new();
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 18);
        GtkWidget *image = create_app_icon(entry->icon);
        GtkWidget *label = gtk_label_new(entry->name);
        gtk_image_set_pixel_size(GTK_IMAGE(image), 40);
        gtk_label_set_xalign(GTK_LABEL(label), 0.0);
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
        gtk_widget_set_name(button, "app-row");
        gtk_widget_set_size_request(button, -1, 80);
        gtk_container_add(GTK_CONTAINER(button), box);
        gtk_box_pack_start(GTK_BOX(box), image, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(box), label, TRUE, TRUE, 0);
        g_object_set_data(G_OBJECT(button), "app-entry", entry);
        g_object_set_data(G_OBJECT(button), "app-index", GUINT_TO_POINTER(i));
        g_signal_connect(button, "focus-in-event", G_CALLBACK(tile_focus_in), shell);
        g_signal_connect(button, "clicked", G_CALLBACK(launch_app), entry);
        gtk_box_pack_start(GTK_BOX(shell->app_column), button, FALSE, FALSE, 0);
        g_ptr_array_add(shell->visible_buttons, button);
    }

    if (!shown) {
        GtkWidget *empty = gtk_label_new("No applications in this category");
        gtk_style_context_add_class(gtk_widget_get_style_context(empty), "empty-state");
        gtk_widget_set_size_request(empty, 420, 70);
        gtk_box_pack_start(GTK_BOX(shell->app_column), empty, FALSE, FALSE, 0);
    }
    gtk_widget_show_all(shell->app_column);
    if (shown)
        update_selection(shell, 0);
    else {
        gtk_label_set_text(GTK_LABEL(shell->category_name), category->name);
        gtk_label_set_text(GTK_LABEL(shell->selected_name), "No applications");
        gtk_label_set_text(GTK_LABEL(shell->selected_description), "Try another category");
    }
}

static void select_category(GtkButton *button, gpointer data)
{
    Shell *shell = data;
    guint index = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button), "category-index"));
    show_category(shell, index);
    GList *buttons = gtk_container_get_children(GTK_CONTAINER(shell->category_bar));
    guint button_index = 0;
    for (GList *item = buttons; item; item = item->next, button_index++) {
        GtkStyleContext *context = gtk_widget_get_style_context(GTK_WIDGET(item->data));
        if (button_index == index)
            gtk_style_context_add_class(context, "active");
        else
            gtk_style_context_remove_class(context, "active");
    }
    g_list_free(buttons);
}

static void set_active_category_style(Shell *shell)
{
    GList *buttons = gtk_container_get_children(GTK_CONTAINER(shell->category_bar));
    guint index = 0;
    for (GList *item = buttons; item; item = item->next, index++) {
        GtkStyleContext *context = gtk_widget_get_style_context(GTK_WIDGET(item->data));
        if (index == shell->active_category)
            gtk_style_context_add_class(context, "active");
        else
            gtk_style_context_remove_class(context, "active");
    }
    g_list_free(buttons);
}

static gboolean update_clock(gpointer data)
{
    GtkWidget *label = data;
    GDateTime *now = g_date_time_new_now_local();
    char *time_text = g_date_time_format(now, "%a, %b %d   %H:%M");
    gtk_label_set_text(GTK_LABEL(label), time_text);
    g_free(time_text);
    g_date_time_unref(now);
    return G_SOURCE_CONTINUE;
}

static gboolean draw_background(GtkWidget *widget, cairo_t *cr, gpointer data)
{
    (void)data;
    GtkAllocation allocation;
    gtk_widget_get_allocation(widget, &allocation);
    double width = allocation.width;
    double height = allocation.height;
    if (width <= 0 || height <= 0)
        return FALSE;
    double time = (double)g_get_monotonic_time() / 1000000.0;

    cairo_pattern_t *gradient = cairo_pattern_create_linear(0, 0, width, height);
    cairo_pattern_add_color_stop_rgb(gradient, 0.0, 0.43, 0.52, 0.72);
    cairo_pattern_add_color_stop_rgb(gradient, 0.38, 0.31, 0.32, 0.58);
    cairo_pattern_add_color_stop_rgb(gradient, 0.72, 0.19, 0.15, 0.34);
    cairo_pattern_add_color_stop_rgb(gradient, 1.0, 0.38, 0.27, 0.46);
    cairo_set_source(cr, gradient);
    cairo_paint(cr);
    cairo_pattern_destroy(gradient);

    for (guint layer = 0; layer < 4; layer++) {
        double baseline = height * (0.57 + layer * 0.055);
        double amplitude = height * (0.025 + layer * 0.004);
        double segment = width / 8.0;
        cairo_new_path(cr);
        cairo_move_to(cr, 0, baseline + sin(time * 0.16 + layer) * amplitude);
        for (guint step = 0; step < 8; step++) {
            double x = step * segment;
            double next_x = x + segment;
            double phase = time * 0.16 + layer + step * 0.7;
            cairo_curve_to(cr,
                x + segment / 3.0, baseline + sin(phase + 0.8) * amplitude,
                x + segment * 2.0 / 3.0, baseline + sin(phase + 1.7) * amplitude,
                next_x, baseline + sin(phase + 2.4) * amplitude);
        }
        cairo_set_source_rgba(cr, 0.86, 0.91, 1.0, 0.10 + layer * 0.025);
        cairo_set_line_width(cr, layer == 0 ? 1.4 : 0.8);
        cairo_stroke(cr);
    }

    for (guint i = 0; i < 54; i++) {
        double x = fmod(i * 97.13 + time * (3.0 + i % 5), width);
        double y = fmod(i * 53.71 + height * 0.16 +
            sin(time * 0.22 + i) * 13.0, height);
        double radius = 0.8 + (i % 3) * 0.45;
        double alpha = 0.12 + (0.5 + 0.5 * sin(time * 0.7 + i)) * 0.20;
        cairo_set_source_rgba(cr, 0.88, 0.94, 1.0, alpha);
        cairo_arc(cr, x, y, radius, 0, 2 * G_PI);
        cairo_fill(cr);
    }
    return FALSE;
}

static gboolean animate_background(gpointer data)
{
    Shell *shell = data;
    if (shell->background)
        gtk_widget_queue_draw(shell->background);
    return G_SOURCE_CONTINUE;
}

static void stop_background_animation(GtkWidget *widget, gpointer data)
{
    (void)widget;
    Shell *shell = data;
    if (shell->animation_source) {
        g_source_remove(shell->animation_source);
        shell->animation_source = 0;
    }
}

static gboolean handle_key(GtkWidget *widget, GdkEventKey *event, gpointer data)
{
    (void)widget;
    Shell *shell = data;
    if (event->keyval == GDK_KEY_Left || event->keyval == GDK_KEY_Right) {
        guint count = shell->categories->len;
        if (count) {
            guint next = event->keyval == GDK_KEY_Left
                ? (shell->active_category + count - 1) % count
                : (shell->active_category + 1) % count;
            show_category(shell, next);
            set_active_category_style(shell);
        }
        return TRUE;
    }
    if (event->keyval == GDK_KEY_Up || event->keyval == GDK_KEY_Down) {
        if (shell->visible_buttons->len) {
            guint count = shell->visible_buttons->len;
            guint next = event->keyval == GDK_KEY_Up
                ? (shell->selected_app + count - 1) % count
                : (shell->selected_app + 1) % count;
            update_selection(shell, next);
        }
        return TRUE;
    }
    if (event->keyval == GDK_KEY_Return || event->keyval == GDK_KEY_KP_Enter || event->keyval == GDK_KEY_space) {
        if (shell->visible_buttons->len)
            gtk_button_clicked(GTK_BUTTON(g_ptr_array_index(shell->visible_buttons, shell->selected_app)));
        return TRUE;
    }
    if (event->keyval == GDK_KEY_Escape || event->keyval == GDK_KEY_q) {
        gtk_widget_destroy(shell->window);
        return TRUE;
    }
    return FALSE;
}

static void activate(GtkApplication *application, gpointer data)
{
    Shell *shell = data;
    shell->window = gtk_application_window_new(application);
    gtk_window_set_title(GTK_WINDOW(shell->window), "SGBU XMB");
    gtk_window_set_default_size(GTK_WINDOW(shell->window), 1366, 768);
    gtk_window_fullscreen(GTK_WINDOW(shell->window));
    g_signal_connect(shell->window, "key-press-event", G_CALLBACK(handle_key), shell);
    g_signal_connect(shell->window, "destroy", G_CALLBACK(stop_background_animation), shell);

    GtkWidget *overlay = gtk_overlay_new();
    shell->background = gtk_drawing_area_new();
    gtk_widget_set_name(shell->background, "xmb-background");
    gtk_widget_set_hexpand(shell->background, TRUE);
    gtk_widget_set_vexpand(shell->background, TRUE);
    g_signal_connect(shell->background, "draw", G_CALLBACK(draw_background), shell);
    gtk_container_add(GTK_CONTAINER(overlay), shell->background);
    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    GtkWidget *brand = gtk_label_new("SGBU");
    GtkWidget *subtitle = gtk_label_new("GAME OS");
    GtkWidget *spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    shell->clock = gtk_label_new("");
    shell->category_bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *top_space = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    shell->category_name = gtk_label_new("");
    GtkWidget *content = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 48);
    shell->app_scroller = gtk_scrolled_window_new(NULL, NULL);
    shell->app_column = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    GtkWidget *details = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    shell->selected_name = gtk_label_new("Choose an application");
    shell->selected_description = gtk_label_new("Select a launcher to view its details");
    shell->app_count = gtk_label_new("");
    GtkWidget *footer = gtk_label_new("LEFT / RIGHT  CATEGORY     UP / DOWN  SELECT     ENTER  OPEN     ESC  EXIT");

    gtk_widget_set_name(shell->window, "sgbu-shell");
    gtk_widget_set_name(header, "topbar");
    gtk_widget_set_name(brand, "brand");
    gtk_widget_set_name(subtitle, "subtitle");
    gtk_widget_set_name(shell->category_bar, "categories");
    gtk_widget_set_name(shell->category_name, "category-name");
    gtk_widget_set_name(content, "content");
    gtk_widget_set_name(shell->app_column, "app-column");
    gtk_widget_set_name(shell->selected_name, "selected-name");
    gtk_widget_set_name(shell->selected_description, "selected-description");
    gtk_widget_set_name(shell->app_count, "app-count");
    gtk_widget_set_name(footer, "footer");
    gtk_widget_set_hexpand(spacer, TRUE);
    gtk_widget_set_halign(shell->clock, GTK_ALIGN_END);
    gtk_widget_set_halign(shell->app_count, GTK_ALIGN_END);
    gtk_widget_set_halign(shell->category_name, GTK_ALIGN_CENTER);
    gtk_widget_set_halign(footer, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(content, GTK_ALIGN_START);
    gtk_widget_set_vexpand(content, TRUE);
    gtk_widget_set_size_request(top_space, -1, 36);
    gtk_widget_set_size_request(shell->app_scroller, 360, 300);
    gtk_widget_set_hexpand(shell->app_scroller, TRUE);
    gtk_widget_set_size_request(details, 300, 180);
    gtk_widget_set_margin_start(content, 32);
    gtk_widget_set_margin_end(content, 32);
    gtk_widget_set_margin_top(content, 14);
    gtk_widget_set_margin_bottom(footer, 28);
    gtk_label_set_line_wrap(GTK_LABEL(shell->selected_description), TRUE);
    gtk_label_set_xalign(GTK_LABEL(shell->selected_name), 0.0);
    gtk_label_set_xalign(GTK_LABEL(shell->selected_description), 0.0);
    gtk_container_set_border_width(GTK_CONTAINER(header), 24);
    gtk_container_set_border_width(GTK_CONTAINER(shell->category_bar), 16);
    gtk_container_set_border_width(GTK_CONTAINER(details), 16);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(shell->app_scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);

    gtk_box_pack_start(GTK_BOX(header), brand, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(header), subtitle, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(header), spacer, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(header), shell->clock, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), header, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), top_space, FALSE, FALSE, 0);

    for (guint i = 0; i < shell->categories->len; i++) {
        Category *category = g_ptr_array_index(shell->categories, i);
        GtkWidget *button = gtk_button_new();
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
        GtkWidget *image = gtk_image_new_from_icon_name(category->icon, GTK_ICON_SIZE_BUTTON);
        GtkWidget *label = gtk_label_new(category->name);
        gtk_image_set_pixel_size(GTK_IMAGE(image), 38);
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
        gtk_label_set_max_width_chars(GTK_LABEL(label), 18);
        gtk_container_add(GTK_CONTAINER(button), box);
        gtk_box_pack_start(GTK_BOX(box), image, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(box), label, FALSE, FALSE, 0);
        g_object_set_data(G_OBJECT(button), "category-index", GUINT_TO_POINTER(i));
        g_signal_connect(button, "clicked", G_CALLBACK(select_category), shell);
        gtk_box_pack_start(GTK_BOX(shell->category_bar), button, FALSE, FALSE, 0);
    }
    gtk_widget_set_halign(shell->category_bar, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(root), shell->category_bar, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), shell->category_name, FALSE, FALSE, 0);

    gtk_container_add(GTK_CONTAINER(shell->app_scroller), shell->app_column);
    gtk_box_pack_start(GTK_BOX(content), shell->app_scroller, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(details), shell->selected_name, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(details), shell->selected_description, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(details), shell->app_count, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(content), details, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), content, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(root), footer, FALSE, FALSE, 0);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), root);
    gtk_container_add(GTK_CONTAINER(shell->window), overlay);

    GtkCssProvider *css = gtk_css_provider_new();
    const char *style =
        "#sgbu-shell { background: transparent; color: #f4f5ff; }"
        "#xmb-background { background: transparent; }"
        "#topbar { background: transparent; color: #eef0ff; }"
        "#brand { color: #f8f8ff; font-size: 17px; font-weight: bold; }"
        "#subtitle, #footer { color: rgba(235, 239, 255, 0.72); font-size: 10px; }"
        "#categories { background: transparent; }"
        "#categories button { background: transparent; color: rgba(236, 239, 255, 0.68); border: 0; border-radius: 0; padding: 12px 16px; }"
        "#categories button image { -gtk-icon-size: 38px; }"
        "#categories button:hover, #categories button:focus, #categories button.active { color: white; text-shadow: 0 0 10px rgba(255,255,255,0.8); }"
        "#category-name { color: white; font-size: 14px; }"
        "#content { background: transparent; }"
        "#app-column { background: transparent; }"
        "#app-row { background: transparent; color: rgba(236, 239, 255, 0.72); border: 0; border-radius: 0; padding: 5px 12px; text-align: left; }"
        "#app-row image { -gtk-icon-size: 48px; }"
        "#app-row:hover, #app-row:focus, #app-row.selected { color: white; text-shadow: 0 0 12px rgba(255,255,255,0.72); }"
        "#app-row.selected label { font-size: 22px; }"
        "#selected-name { color: white; font-size: 25px; }"
        "#selected-description { color: rgba(242, 243, 255, 0.86); font-size: 14px; }"
        "#app-count, .empty-state { color: rgba(235, 239, 255, 0.7); font-size: 11px; }"
        "#app-column button:focus { outline: none; }";
    gtk_css_provider_load_from_data(css, style, -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    update_clock(shell->clock);
    g_timeout_add_seconds(30, update_clock, shell->clock);
    shell->animation_source = g_timeout_add(50, animate_background, shell);
    show_category(shell, 0);
    set_active_category_style(shell);
    gtk_widget_show_all(shell->window);
    if (shell->visible_buttons->len) {
        gtk_widget_set_name(shell->app_count, "app-count");
        update_selection(shell, 0);
    }
}

int main(int argc, char **argv)
{
    setlocale(LC_ALL, "");
    Shell shell = { 0 };
    shell.apps = g_ptr_array_new_with_free_func(app_entry_free);
    shell.categories = g_ptr_array_new_with_free_func(category_free);
    shell.visible_buttons = g_ptr_array_new();
    if (!load_applications_menu(&shell)) {
        g_ptr_array_unref(shell.visible_buttons);
        g_ptr_array_unref(shell.categories);
        g_ptr_array_unref(shell.apps);
        return 1;
    }

    GtkApplication *application = gtk_application_new("org.sgbu.XMBShell", (GApplicationFlags)0);
    g_signal_connect(application, "activate", G_CALLBACK(activate), &shell);
    int status = g_application_run(G_APPLICATION(application), argc, argv);

    g_object_unref(application);
    g_ptr_array_unref(shell.visible_buttons);
    g_ptr_array_unref(shell.categories);
    g_ptr_array_unref(shell.apps);
    return status;
}