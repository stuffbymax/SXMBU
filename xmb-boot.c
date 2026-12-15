
#include <gtk/gtk.h>
#include <gio/gdesktopappinfo.h>
#include <garcon/garcon.h>
#include <locale.h>
#include <math.h>

#include <pwd.h>
#include <unistd.h>
#include <dirent.h>
#include <string.h>
#include <stdlib.h>
#include <sys/types.h>

#define XMB_VERSION "0.1.0"

#define SESSION_DIR_1 "/usr/share/xsessions"
#define SESSION_DIR_2 "/usr/local/share/xsessions"

#define AVATAR_DIR "/var/lib/AccountsService/icons"

typedef struct {
    gchar *name;
    gchar *exec;
    gchar *file;
} XmbSession;

typedef struct {
    gchar *username;
    gchar *fullname;
    gchar *home;
    gchar *avatar;
    uid_t uid;
} XmbUser;

typedef struct {
    GtkWidget *window;
    GtkWidget *users;
    GtkWidget *sessions;
    GtkWidget *username;
    GtkWidget *password;
    GtkWidget *status;

    GPtrArray *user_data;
    GPtrArray *session_data;

    gint selected_user;
    gint selected_session;
} XmbApp;

/* ================================================
 * XMB STYLE
 * ================================================ */

static void
load_css(void)
{
    const gchar *css =
        "window {"
        " background-color: #07172d;"
        " color: white;"
        "}"
        ".xmb-title {"
        " font-size: 32px;"
        " font-weight: 300;"
        " color: #ffffff;"
        "}"
        ".xmb-subtitle {"
        " font-size: 13px;"
        " color: #82a9d4;"
        "}"
        ".xmb-panel {"
        " background-color: rgba(10,35,65,0.90);"
        " border: 1px solid rgba(100,160,220,0.25);"
        " border-radius: 12px;"
        " padding: 18px;"
        "}"
        ".xmb-button {"
        " background-image: none;"
        " background-color: #155b91;"
        " color: white;"
        " border: 1px solid #327bb2;"
        " border-radius: 7px;"
        " padding: 10px 22px;"
        "}"
        ".xmb-button:hover {"
        " background-color: #258bd0;"
        "}"
        ".xmb-user {"
        " background-color: rgba(255,255,255,0.04);"
        " border-radius: 8px;"
        " padding: 12px;"
        "}"
        ".xmb-user:selected {"
        " background-color: rgba(35,130,210,0.45);"
        "}"
        "entry {"
        " background-color: #102a46;"
        " color: white;"
        " border: 1px solid #315c83;"
        " border-radius: 6px;"
        " padding: 10px;"
        "}"
        "combobox {"
        " color: white;"
        "}";

    GtkCssProvider *provider = gtk_css_provider_new();

    gtk_css_provider_load_from_data(
        provider, css, -1, NULL
    );

    gtk_style_context_add_provider_for_screen(
        gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION
    );

    g_object_unref(provider);
}

/* ================================================
 * DATA CLEANUP
 * ================================================ */

static void
free_user(gpointer data)
{
    XmbUser *user = data;

    g_free(user->username);
    g_free(user->fullname);
    g_free(user->home);
    g_free(user->avatar);
    g_free(user);
}

static void
free_session(gpointer data)
{
    XmbSession *session = data;

    g_free(session->name);
    g_free(session->exec);
    g_free(session->file);
    g_free(session);
}

/* ================================================
 * USER DISCOVERY
 * ================================================ */

static gboolean
valid_user(struct passwd *pw)
{
    if (!pw)
        return FALSE;

    if (pw->pw_uid < 1000 || pw->pw_uid >= 60000)
        return FALSE;

    if (!pw->pw_name || !pw->pw_dir || !pw->pw_shell)
        return FALSE;

    if (!g_file_test(pw->pw_dir, G_FILE_TEST_IS_DIR))
        return FALSE;

    if (strstr(pw->pw_shell, "nologin") ||
        strstr(pw->pw_shell, "/false"))
        return FALSE;

    return TRUE;
}

static gchar *
find_avatar(struct passwd *pw)
{
    gchar *path = g_build_filename(
        AVATAR_DIR, pw->pw_name, NULL
    );

    if (g_file_test(path, G_FILE_TEST_IS_REGULAR))
        return path;

    g_free(path);

    path = g_build_filename(
        pw->pw_dir, ".face", NULL
    );

    if (g_file_test(path, G_FILE_TEST_IS_REGULAR))
        return path;

    g_free(path);

    return NULL;
}

static void
load_users(XmbApp *app)
{
    g_ptr_array_set_size(app->user_data, 0);

    GList *children = gtk_container_get_children(
        GTK_CONTAINER(app->users)
    );

    for (GList *l = children; l; l = l->next)
        gtk_widget_destroy(GTK_WIDGET(l->data));

    g_list_free(children);

    setpwent();

    struct passwd *pw;

    while ((pw = getpwent()) != NULL) {
        if (!valid_user(pw))
            continue;

        XmbUser *user = g_new0(XmbUser, 1);

        user->username = g_strdup(pw->pw_name);
        user->fullname = g_strdup(
            pw->pw_gecos && *pw->pw_gecos
            ? pw->pw_gecos : pw->pw_name
        );

        gchar *comma = strchr(user->fullname, ',');
        if (comma)
            *comma = '\0';

        user->home = g_strdup(pw->pw_dir);
        user->avatar = find_avatar(pw);
        user->uid = pw->pw_uid;

        g_ptr_array_add(app->user_data, user);

        GtkWidget *row = gtk_list_box_row_new();

        GtkWidget *box = gtk_box_new(
            GTK_ORIENTATION_HORIZONTAL, 15
        );

        GtkWidget *avatar;

        if (user->avatar) {
            avatar = gtk_image_new_from_file(
                user->avatar
            );

            gtk_image_set_pixel_size(
                GTK_IMAGE(avatar), 52
            );
        } else {
            avatar = gtk_image_new_from_icon_name(
                "avatar-default",
                GTK_ICON_SIZE_DIALOG
            );
        }

        GtkWidget *labels = gtk_box_new(
            GTK_ORIENTATION_VERTICAL, 3
        );

        GtkWidget *name = gtk_label_new(
            user->fullname
        );

        GtkWidget *username = gtk_label_new(
            user->username
        );

        gtk_widget_set_halign(name, GTK_ALIGN_START);
        gtk_widget_set_halign(username, GTK_ALIGN_START);

        gtk_style_context_add_class(
            gtk_widget_get_style_context(row),
            "xmb-user"
        );

        gtk_style_context_add_class(
            gtk_widget_get_style_context(username),
            "xmb-subtitle"
        );

        gtk_box_pack_start(
            GTK_BOX(labels), name, FALSE, FALSE, 0
        );

        gtk_box_pack_start(
            GTK_BOX(labels), username, FALSE, FALSE, 0
        );

        gtk_box_pack_start(
            GTK_BOX(box), avatar, FALSE, FALSE, 0
        );

        gtk_box_pack_start(
            GTK_BOX(box), labels, TRUE, TRUE, 0
        );

        gtk_container_add(GTK_CONTAINER(row), box);

        gtk_list_box_insert(
            GTK_LIST_BOX(app->users), row, -1
        );
    }

    endpwent();

    gtk_widget_show_all(app->users);

    if (app->user_data->len > 0) {
        GtkListBoxRow *first =
            gtk_list_box_get_row_at_index(
                GTK_LIST_BOX(app->users), 0
            );

        gtk_list_box_select_row(
            GTK_LIST_BOX(app->users), first
        );
    }
}

/* ================================================
 * SESSION DISCOVERY
 * ================================================ */

static void
scan_session_directory(XmbApp *app, const gchar *directory)
{
    GDir *dir = g_dir_open(directory, 0, NULL);

    if (!dir)
        return;

    const gchar *filename;

    while ((filename = g_dir_read_name(dir)) != NULL) {
        if (!g_str_has_suffix(filename, ".desktop"))
            continue;

        gchar *path = g_build_filename(
            directory, filename, NULL
        );

        GKeyFile *key = g_key_file_new();

        if (!g_key_file_load_from_file(
                key, path, G_KEY_FILE_NONE, NULL)) {
            g_key_file_unref(key);
            g_free(path);
            continue;
        }

        gchar *type = g_key_file_get_string(
            key, "Desktop Entry", "Type", NULL
        );

        gchar *name = g_key_file_get_string(
            key, "Desktop Entry", "Name", NULL
        );

        gchar *exec = g_key_file_get_string(
            key, "Desktop Entry", "Exec", NULL
        );

        gchar *tryexec = g_key_file_get_string(
            key, "Desktop Entry", "TryExec", NULL
        );

        gboolean hidden = g_key_file_get_boolean(
            key, "Desktop Entry", "Hidden", NULL
        );

        gboolean nodisplay = g_key_file_get_boolean(
            key, "Desktop Entry", "NoDisplay", NULL
        );

        if ((!type || g_strcmp0(type, "Application") == 0)
            && name && exec && *exec
            && !hidden && !nodisplay
            && (!tryexec || g_find_program_in_path(tryexec))) {

            XmbSession *session = g_new0(
                XmbSession, 1
            );

            session->name = g_strdup(name);
            session->exec = g_strdup(exec);
            session->file = g_strdup(path);

            g_ptr_array_add(
                app->session_data, session
            );

            gtk_combo_box_text_append_text(
                GTK_COMBO_BOX_TEXT(app->sessions),
                name
            );
        }

        g_free(type);
        g_free(name);
        g_free(exec);
        g_free(tryexec);

        g_key_file_unref(key);
        g_free(path);
    }

    g_dir_close(dir);
}

static void
load_sessions(XmbApp *app)
{
    g_ptr_array_set_size(app->session_data, 0);

    gtk_combo_box_text_remove_all(
        GTK_COMBO_BOX_TEXT(app->sessions)
    );

    scan_session_directory(app, SESSION_DIR_1);
    scan_session_directory(app, SESSION_DIR_2);

    gtk_combo_box_text_append_text(
        GTK_COMBO_BOX_TEXT(app->sessions),
        "Custom XMB Shell"
    );

    gtk_combo_box_set_active(
        GTK_COMBO_BOX(app->sessions), 0
    );
}

/* ================================================
 * USER SELECTION
 * ================================================ */

static void
on_user_selected(
    GtkListBox *list,
    GtkListBoxRow *row,
    gpointer data
)
{
    (void)list;

    XmbApp *app = data;

    if (!row)
        return;

    app->selected_user = gtk_list_box_row_get_index(row);

    XmbUser *user = g_ptr_array_index(
        app->user_data, app->selected_user
    );

    gchar *welcome = g_strdup_printf(
        "Welcome, %s", user->fullname
    );

    gtk_label_set_text(
        GTK_LABEL(app->username), welcome
    );

    gtk_entry_set_text(
        GTK_ENTRY(app->password), ""
    );

    gtk_label_set_text(
        GTK_LABEL(app->status), ""
    );

    gtk_widget_grab_focus(app->password);

    g_free(welcome);
}

/* ================================================
 * SESSION SELECTION
 * ================================================ */

static void
on_session_changed(GtkComboBox *combo, gpointer data)
{
    XmbApp *app = data;

    app->selected_session =
        gtk_combo_box_get_active(combo);
}

/* ================================================
 * LOGIN
 * ================================================ */


static void
on_login(GtkButton *button, gpointer data)
{
    (void)button;

    XmbApp *app = data;

    if (app->selected_user < 0) {
        gtk_label_set_text(
            GTK_LABEL(app->status),
            "Select a user first."
        );
        return;
    }

    if (app->selected_session < 0) {
        gtk_label_set_text(
            GTK_LABEL(app->status),
            "Select a session first."
        );
        return;
    }

    if (!launch_session(app)) {
        gtk_label_set_text(
            GTK_LABEL(app->status),
            "Could not launch session."
        );
        return;
    }

    gtk_label_set_text(
        GTK_LABEL(app->status),
        "Session launched."
    );
}



#===============================================
 * SESSION LAUNCH
 * ================================================ */
static gboolean
launch_session(XmbApp *app)
{
    if (app->selected_session < 0)
        return FALSE;

    gchar *command = NULL;

    if ((guint)app->selected_session < app->session_data->len) {
        XmbSession *session = g_ptr_array_index(
            app->session_data,
            app->selected_session
        );

        command = g_strdup(session->exec);
    } else {
        /* Last entry is the custom XMB session. */
        command = g_strdup("xmb-shell");
    }

    if (!command)
        return FALSE;

    GError *error = NULL;
    gchar **argv = NULL;

    if (!g_shell_parse_argv(command, NULL, &argv, &error)) {
        gtk_label_set_text(
            GTK_LABEL(app->status), error->message
        );
        g_clear_error(&error);
        g_free(command);
        return FALSE;
    }

    GSubprocess *process = g_subprocess_newv(
        (const gchar * const *)argv,
        G_SUBPROCESS_FLAGS_NONE,
        &error
    );

    g_strfreev(argv);
    g_free(command);

    if (!process) {
        gtk_label_set_text(
            GTK_LABEL(app->status), error->message
        );
        g_clear_error(&error);
        return FALSE;
    }

    g_object_unref(process);

    return TRUE;
}


/* ================================================
 * KEYBOARD NAVIGATION
 * ================================================ */

static gboolean
on_key_press(
    GtkWidget *widget,
    GdkEventKey *event,
    gpointer data
)
{
    (void)widget;

    XmbApp *app = data;

    switch (event->keyval) {
    case GDK_KEY_Escape:
        gtk_widget_grab_focus(app->users);
        return TRUE;

    case GDK_KEY_Return:
    case GDK_KEY_KP_Enter:
        if (gtk_widget_has_focus(app->password))
            on_login(NULL, app);
        return FALSE;

    default:
        return FALSE;
    }
}

/* ================================================
 * INTERFACE
 * ================================================ */

static void
create_interface(XmbApp *app)
{
    app->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);

    gtk_window_set_title(
        GTK_WINDOW(app->window), "XMB Boot"
    );

    gtk_window_set_default_size(
        GTK_WINDOW(app->window), 1100, 700
    );

    gtk_window_fullscreen(
        GTK_WINDOW(app->window)
    );

    GtkWidget *root = gtk_box_new(
        GTK_ORIENTATION_VERTICAL, 25
    );

    gtk_container_set_border_width(
        GTK_CONTAINER(root), 55
    );

    /* Header */

    GtkWidget *header = gtk_box_new(
        GTK_ORIENTATION_VERTICAL, 5
    );

    GtkWidget *title = gtk_label_new("XMB BOOT");

    GtkWidget *subtitle = gtk_label_new(
        "Select your user and session"
    );

    gtk_style_context_add_class(
        gtk_widget_get_style_context(title),
        "xmb-title"
    );

    gtk_style_context_add_class(
        gtk_widget_get_style_context(subtitle),
        "xmb-subtitle"
    );

    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_set_halign(subtitle, GTK_ALIGN_START);

    gtk_box_pack_start(
        GTK_BOX(header), title, FALSE, FALSE, 0
    );

    gtk_box_pack_start(
        GTK_BOX(header), subtitle, FALSE, FALSE, 0
    );

    /* Main content */

    GtkWidget *content = gtk_box_new(
        GTK_ORIENTATION_HORIZONTAL, 35
    );

    /* User panel */

    GtkWidget *left = gtk_box_new(
        GTK_ORIENTATION_VERTICAL, 15
    );

    GtkWidget *user_title = gtk_label_new(
        "USERS"
    );

    gtk_widget_set_halign(
        user_title, GTK_ALIGN_START
    );

    app->users = gtk_list_box_new();

    gtk_list_box_set_selection_mode(
        GTK_LIST_BOX(app->users),
        GTK_SELECTION_SINGLE
    );

    gtk_widget_set_size_request(
        app->users, 300, 400
    );

    GtkWidget *scroll = gtk_scrolled_window_new(
        NULL, NULL
    );

    gtk_scrolled_window_set_policy(
        GTK_SCROLLED_WINDOW(scroll),
        GTK_POLICY_NEVER,
        GTK_POLICY_AUTOMATIC
    );

    gtk_container_add(
        GTK_CONTAINER(scroll), app->users
    );

    gtk_box_pack_start(
        GTK_BOX(left), user_title, FALSE, FALSE, 0
    );

    gtk_box_pack_start(
        GTK_BOX(left), scroll, TRUE, TRUE, 0
    );

    /* Login panel */

    GtkWidget *right = gtk_box_new(
        GTK_ORIENTATION_VERTICAL, 18
    );

    gtk_widget_set_hexpand(right, TRUE);
    gtk_widget_set_valign(right, GTK_ALIGN_CENTER);

    app->username = gtk_label_new(
        "Welcome"
    );

    gtk_widget_set_halign(
        app->username, GTK_ALIGN_START
    );

    app->password = gtk_entry_new();

    gtk_entry_set_visibility(
        GTK_ENTRY(app->password), FALSE
    );

    gtk_entry_set_input_purpose(
        GTK_ENTRY(app->password),
        GTK_INPUT_PURPOSE_PASSWORD
    );

    gtk_entry_set_placeholder_text(
        GTK_ENTRY(app->password),
        "Password"
    );

    GtkWidget *session_label = gtk_label_new(
        "SESSION"
    );

    gtk_widget_set_halign(
        session_label, GTK_ALIGN_START
    );

    app->sessions = gtk_combo_box_text_new();

    GtkWidget *login = gtk_button_new_with_label(
        "Log in"
    );

    gtk_style_context_add_class(
        gtk_widget_get_style_context(login),
        "xmb-button"
    );

    app->status = gtk_label_new("");

    gtk_widget_set_halign(
        app->status, GTK_ALIGN_START
    );

    gtk_box_pack_start(
        GTK_BOX(right), app->username, FALSE, FALSE, 0
    );

    gtk_box_pack_start(
        GTK_BOX(right), app->password, FALSE, FALSE, 0
    );

    gtk_box_pack_start(
        GTK_BOX(right), session_label, FALSE, FALSE, 0
    );

    gtk_box_pack_start(
        GTK_BOX(right), app->sessions, FALSE, FALSE, 0
    );

    gtk_box_pack_start(
        GTK_BOX(right), login, FALSE, FALSE, 0
    );

    gtk_box_pack_start(
        GTK_BOX(right), app->status, FALSE, FALSE, 0
    );

    /* Layout */

    gtk_box_pack_start(
        GTK_BOX(content), left, FALSE, FALSE, 0
    );

    gtk_box_pack_start(
        GTK_BOX(content), right, TRUE, TRUE, 0
    );

    gtk_box_pack_start(
        GTK_BOX(root), header, FALSE, FALSE, 0
    );

    gtk_box_pack_start(
        GTK_BOX(root), content, TRUE, TRUE, 0
    );

    gtk_container_add(
        GTK_CONTAINER(app->window), root
    );

    /* Signals */

    g_signal_connect(
        app->users, "row-selected",
        G_CALLBACK(on_user_selected), app
    );

    g_signal_connect(
        app->sessions, "changed",
        G_CALLBACK(on_session_changed), app
    );

    g_signal_connect(
        login, "clicked",
        G_CALLBACK(on_login), app
    );

    g_signal_connect(
        app->password, "activate",
        G_CALLBACK(on_login), app
    );

    g_signal_connect(
        app->window, "key-press-event",
        G_CALLBACK(on_key_press), app
    );

    g_signal_connect(
        app->window, "destroy",
        G_CALLBACK(gtk_main_quit), NULL
    );

    load_users(app);
    load_sessions(app);

    gtk_widget_show_all(app->window);
}

/* ================================================
 * MAIN
 * ================================================ */

int
main(int argc, char **argv)
{
    setlocale(LC_ALL, "");

    gtk_init(&argc, &argv);

    XmbApp app = {0};

    app.selected_user = -1;
    app.selected_session = -1;

    app.user_data = g_ptr_array_new_with_free_func(
        free_user
    );

    app.session_data = g_ptr_array_new_with_free_func(
        free_session
    );

    load_css();

    create_interface(&app);

    gtk_main();

    g_ptr_array_free(app.user_data, TRUE);
    g_ptr_array_free(app.session_data, TRUE);

    return 0;
}
