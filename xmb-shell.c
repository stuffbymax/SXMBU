/*
 * SXMBU (Simple XMB Utility) - XMB shell: a PlayStation 3 style XrossMediaBar for Linux/X11.
 *
 * Custom drawn with Cairo/Pango inside one GtkDrawingArea:
 *   - flowing wave background, particles, monthly colours, custom backgrounds
 *   - horizontal category bar (Users .. Friends) + vertical item lists
 *   - eased horizontal / vertical / submenu transitions
 * Input is plain keyboard events, so gamepad_to_keys.py (uinput) works as-is:
 *   Cross=Enter  Circle=Esc  Triangle=Space  Square=Backspace
 *   L1=Tab  R1=F1  Select=F4  Start=F5  D-pad=arrows
 *
 * Settings live in ~/.config/sgbu/xmb.conf (KEY=VALUE).
 */
#include <gtk/gtk.h>
#include <gio/gdesktopappinfo.h>
#include <gio/gio.h>
#include <pango/pangocairo.h>
#include <locale.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/stat.h>
#include <signal.h>
#include "login/xmb-draw.h"

#define CFG "SGBU_XMB_"
#define NPART 70
#define NCAT 8

typedef struct Shell Shell;
typedef struct Menu Menu;
typedef struct Item Item;
typedef Menu *(*BuildFn)(Shell *, Item *);
typedef void (*FuncFn)(Shell *, Item *);
typedef void (*FillFn)(Shell *, Menu *, const char *);

typedef enum { A_NONE, A_APP, A_CMD, A_SUB, A_TOGGLE, A_CHOICE, A_SET, A_FUNC, A_QUIT } Act;
enum { F_WAIT = 1, F_QUIET = 2, F_RECENT = 4, F_CONFIRM = 8 };

struct Item {
    char *label, *desc, *icon;
    Act act;
    char *cmd;       /* command(s, one per line) or config key */
    char *value;     /* default for toggle/choice, value for A_SET */
    char *choices;   /* "a|b|c" for A_CHOICE */
    GDesktopAppInfo *app;
    BuildFn build;
    char *barg;
    Menu *child;
    FuncFn func;
    unsigned flags;
    gboolean avail;
};

struct Menu {
    int ref;
    char *title;
    GPtrArray *items;
    int sel;
    Item *src;            /* item that opened this menu (for refresh) */
};

typedef struct { GDesktopAppInfo *info; char *name; char *icon; } AppEntry;
typedef struct { char *name; char *icon; GPtrArray *apps; } Category;

typedef struct { char *name; const char *theme_icon; Menu *root; } Cat;
typedef struct { char *text; gint64 at; } CacheEntry;

struct Shell {
    GtkWidget *win, *area;
    GApplication *app;
    GHashTable *cfg;
    char *cfg_path, *cfg_dir;
    gboolean backed_up;
    GPtrArray *apps, *appcats;
    Cat cats[NCAT];
    int cat;
    double cat_pos, item_pos, list_a, list_dx, dim, info_a;
    GPtrArray *stack;      /* submenus above the category root */
    Menu *overlay;         /* options / quick menu / confirm */
    char *pending_cmd, *pending_label;  /* command waiting behind a confirm overlay */
    Item *opt_item;        /* item the options overlay refers to */
    gboolean show_info;
    Particle part[NPART];
    gint64 last_tick, last_draw, last_key, last_snd;
    double t;
    gboolean animating;
    /* cached settings */
    gboolean waves, particles, anim, theme_icons, clock24, sounds;
    int fps;
    char *bgcolor;
    GHashTable *icons;
    GdkPixbuf *bg_pix;
    char *bg_path;
    char *toast;
    gint64 toast_until;
    GHashTable *cache;
    char *sysline;
    gint64 sysline_at;
    char *last_blank;
    /* test harness */
    char **test_steps;
    int test_i;
};

/* ------------------------------------------------------------------ utils */

static Shell *G;

static gint64 now_ms(void) { return g_get_monotonic_time() / 1000; }

static void menu_unref(Menu *m);
static void item_free(gpointer p)
{
    Item *it = p;
    if (it->child) menu_unref(it->child);
    g_free(it->label); g_free(it->desc); g_free(it->icon); g_free(it->cmd);
    g_free(it->value); g_free(it->choices); g_free(it->barg);
    g_clear_object(&it->app);
    g_free(it);
}

static Menu *menu_new(const char *title)
{
    Menu *m = g_new0(Menu, 1);
    m->ref = 1;
    m->title = g_strdup(title);
    m->items = g_ptr_array_new_with_free_func(item_free);
    return m;
}
static Menu *menu_ref(Menu *m) { m->ref++; return m; }
static void menu_unref(Menu *m)
{
    if (m && --m->ref == 0) {
        g_free(m->title);
        g_ptr_array_unref(m->items);
        g_free(m);
    }
}
static void menu_clear(Menu *m) { g_ptr_array_set_size(m->items, 0); m->sel = 0; }

static char *first_word(const char *s)
{
    while (*s == ' ') s++;
    const char *e = s;
    while (*e && *e != ' ' && *e != '\t') e++;
    return g_strndup(s, e - s);
}

/* alternatives are one command per line; returns the first whose binary exists */
static char *pick_cmd(const char *alts)
{
    char **lines = g_strsplit(alts ? alts : "", "\n", -1);
    char *res = NULL;
    for (int i = 0; lines[i] && !res; i++) {
        if (!*lines[i]) continue;
        char *w = first_word(lines[i]);
        char *p = g_find_program_in_path(w);
        if (p || strchr(w, '/')) {
            if (p || g_file_test(w, G_FILE_TEST_IS_EXECUTABLE))
                res = g_strdup(lines[i]);
        }
        g_free(p); g_free(w);
    }
    g_strfreev(lines);
    return res;
}

static void toast(Shell *sh, const char *fmt, ...) G_GNUC_PRINTF(2, 3);
static void toast(Shell *sh, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    g_free(sh->toast);
    sh->toast = g_strdup_vprintf(fmt, ap);
    va_end(ap);
    sh->toast_until = now_ms() + 3500;
    if (sh->area) gtk_widget_queue_draw(sh->area);
}

/* ----------------------------------------------------------------- config */

static const char *cfg_get(Shell *sh, const char *key, const char *def)
{
    char *full = g_strconcat(CFG, key, NULL);
    const char *v = g_hash_table_lookup(sh->cfg, full);
    g_free(full);
    return v ? v : def;
}
static gboolean cfg_bool(Shell *sh, const char *key, gboolean def)
{
    const char *v = cfg_get(sh, key, NULL);
    if (!v) return def;
    return !g_ascii_strcasecmp(v, "on") || !g_ascii_strcasecmp(v, "yes") || !strcmp(v, "1") || !g_ascii_strcasecmp(v, "true");
}

static void cfg_load(Shell *sh)
{
    char *text = NULL;
    if (!g_file_get_contents(sh->cfg_path, &text, NULL, NULL)) return;
    char **lines = g_strsplit(text, "\n", -1);
    for (int i = 0; lines[i]; i++) {
        char *eq = strchr(lines[i], '=');
        if (!eq || lines[i][0] == '#') continue;
        char *k = g_strndup(lines[i], eq - lines[i]);
        g_hash_table_replace(sh->cfg, g_strstrip(k), g_strdup(g_strstrip(eq + 1)));
    }
    g_strfreev(lines);
    g_free(text);
}

static int cmp_str(gconstpointer a, gconstpointer b) { return strcmp(*(char * const *)a, *(char * const *)b); }

static void cfg_save(Shell *sh)
{
    g_mkdir_with_parents(sh->cfg_dir, 0700);
    if (!sh->backed_up) {   /* never clobber an existing file without a backup */
        char *bak = g_strconcat(sh->cfg_path, ".bak", NULL);
        if (g_file_test(sh->cfg_path, G_FILE_TEST_EXISTS) && !g_file_test(bak, G_FILE_TEST_EXISTS)) {
            char *old = NULL;
            if (g_file_get_contents(sh->cfg_path, &old, NULL, NULL)) {
                g_file_set_contents(bak, old, -1, NULL);
                g_free(old);
            }
        }
        g_free(bak);
        sh->backed_up = TRUE;
    }
    GPtrArray *keys = g_ptr_array_new();
    GHashTableIter it;
    gpointer k, v;
    g_hash_table_iter_init(&it, sh->cfg);
    while (g_hash_table_iter_next(&it, &k, &v)) g_ptr_array_add(keys, k);
    g_ptr_array_sort(keys, cmp_str);
    GString *out = g_string_new("");
    for (guint i = 0; i < keys->len; i++)
        g_string_append_printf(out, "%s=%s\n", (char *)g_ptr_array_index(keys, i),
            (char *)g_hash_table_lookup(sh->cfg, g_ptr_array_index(keys, i)));
    g_file_set_contents(sh->cfg_path, out->str, -1, NULL);   /* atomic rename */
    g_string_free(out, TRUE);
    g_ptr_array_unref(keys);
}

static void apply_settings(Shell *sh);
static void cfg_set(Shell *sh, const char *key, const char *val)
{
    g_hash_table_replace(sh->cfg, g_strconcat(CFG, key, NULL), g_strdup(val));
    cfg_save(sh);
    apply_settings(sh);
}

/* ------------------------------------------------------------ menu builders */

static Item *add_item(Menu *m, const char *label, const char *icon, const char *desc, Act act)
{
    Item *it = g_new0(Item, 1);
    it->label = g_strdup(label);
    it->icon = g_strdup(icon ? icon : "application-x-executable");
    it->desc = g_strdup(desc ? desc : "");
    it->act = act;
    it->avail = TRUE;
    g_ptr_array_add(m->items, it);
    return it;
}
static Item *m_sub(Menu *m, const char *l, const char *i, const char *d, BuildFn fn, const char *arg)
{
    Item *it = add_item(m, l, i, d, A_SUB);
    it->build = fn; it->barg = g_strdup(arg);
    return it;
}
static Item *m_cmd(Menu *m, const char *l, const char *i, const char *d, const char *alts, unsigned flags)
{
    Item *it = add_item(m, l, i, d, A_CMD);
    it->cmd = g_strdup(alts); it->flags = flags;
    char *c = pick_cmd(alts);
    it->avail = c != NULL;
    g_free(c);
    return it;
}
static Item *m_toggle(Menu *m, const char *l, const char *i, const char *d, const char *key, const char *def)
{
    Item *it = add_item(m, l, i, d, A_TOGGLE);
    it->cmd = g_strdup(key); it->value = g_strdup(def);
    return it;
}
static Item *m_choice(Menu *m, const char *l, const char *i, const char *d, const char *key, const char *choices, const char *def)
{
    Item *it = add_item(m, l, i, d, A_CHOICE);
    it->cmd = g_strdup(key); it->choices = g_strdup(choices); it->value = g_strdup(def);
    return it;
}
static Item *m_set(Menu *m, const char *l, const char *i, const char *d, const char *key, const char *val)
{
    Item *it = add_item(m, l, i, d, A_SET);
    it->cmd = g_strdup(key); it->value = g_strdup(val);
    return it;
}
static Item *m_func(Menu *m, const char *l, const char *i, const char *d, FuncFn fn, const char *arg)
{
    Item *it = add_item(m, l, i, d, A_FUNC);
    it->func = fn; it->barg = g_strdup(arg);
    return it;
}
static Item *m_note(Menu *m, const char *l, const char *i, const char *d)
{
    return add_item(m, l, i, d, A_NONE);
}

/* async command -> menu of text lines (with optional cache) */
typedef struct { Shell *sh; Menu *menu; FillFn fill; char *key; } Job;

static void fill_lines(Shell *sh, Menu *m, const char *out)
{
    (void)sh;
    menu_clear(m);
    char **lines = g_strsplit(out ? out : "", "\n", -1);
    int n = 0;
    for (int i = 0; lines[i] && n < 80; i++) {
        char *l = g_strstrip(lines[i]);
        if (!*l) continue;
        char *shown = g_utf8_strlen(l, -1) > 110
            ? g_strdup_printf("%.*s...", (int)(g_utf8_offset_to_pointer(l, 107) - l), l) : g_strdup(l);
        add_item(m, shown, "", "", A_NONE);
        g_free(shown);
        n++;
    }
    if (!n) add_item(m, "No information available", "", "", A_NONE);
}

static void job_done(GObject *src, GAsyncResult *res, gpointer data)
{
    Job *j = data;
    char *out = NULL;
    g_subprocess_communicate_utf8_finish(G_SUBPROCESS(src), res, &out, NULL, NULL);
    if (j->key) {
        CacheEntry *ce = g_new0(CacheEntry, 1);
        ce->text = g_strdup(out ? out : "");
        ce->at = now_ms();
        g_hash_table_replace(j->sh->cache, g_strdup(j->key), ce);
    }
    j->fill(j->sh, j->menu, out);
    gtk_widget_queue_draw(j->sh->area);
    g_free(out);
    menu_unref(j->menu);
    g_free(j->key);
    g_free(j);
    g_object_unref(src);
}

static void icon_free(gpointer p) { if (p) g_object_unref(p); }
static void cache_entry_free(gpointer p) { CacheEntry *c = p; g_free(c->text); g_free(c); }

static Menu *async_menu(Shell *sh, const char *title, const char *cmd, FillFn fill, int ttl_s, gboolean force)
{
    Menu *m = menu_new(title);
    CacheEntry *ce = ttl_s > 0 ? g_hash_table_lookup(sh->cache, cmd) : NULL;
    if (ce && !force && now_ms() - ce->at < ttl_s * 1000) {
        fill(sh, m, ce->text);
        return m;
    }
    add_item(m, "Loading...", "view-refresh", "", A_NONE);
    GError *err = NULL;
    GSubprocess *p = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_MERGE,
        &err, "sh", "-c", cmd, NULL);
    if (!p) {
        menu_clear(m);
        add_item(m, err ? err->message : "Unable to run command", "dialog-error", "", A_NONE);
        g_clear_error(&err);
        return m;
    }
    Job *j = g_new0(Job, 1);
    j->sh = sh; j->menu = menu_ref(m); j->fill = fill;
    j->key = ttl_s > 0 ? g_strdup(cmd) : NULL;
    g_subprocess_communicate_utf8_async(p, NULL, NULL, job_done, j);
    return m;
}

static Menu *build_info(Shell *sh, Item *it)
{
    return async_menu(sh, it->label, it->barg, fill_lines, 20, FALSE);
}
static Item *m_info(Menu *m, const char *l, const char *i, const char *d, const char *cmd)
{
    return m_sub(m, l, i, d, build_info, cmd);
}

/* ----------------------------------------------------------------- launching */

static void show_shell(Shell *sh)
{
    gtk_widget_show(sh->win);
    gtk_window_fullscreen(GTK_WINDOW(sh->win));
    gtk_window_present(GTK_WINDOW(sh->win));
}

/* The gamepad->keyboard mapper must not run while a game/Steam reads the pad itself.
 * Matches processes whose command line contains the script name (python3 .../gamepad_to_keys.py). */
static int mapper_find(gboolean kill_them)
{
    GDir *d = g_dir_open("/proc", 0, NULL);
    if (!d) return 0;
    int n = 0;
    const char *e;
    pid_t self = getpid();
    while ((e = g_dir_read_name(d))) {
        if (!g_ascii_isdigit(e[0]) || atoi(e) == self) continue;
        char *p = g_strdup_printf("/proc/%s/cmdline", e), *c = NULL;
        gsize len = 0;
        if (g_file_get_contents(p, &c, &len, NULL) && len) {
            for (gsize i = 0; i + 1 < len; i++) if (c[i] == 0) c[i] = ' ';
            if (g_strstr_len(c, len, "gamepad_to_keys.py")) { n++; if (kill_them) kill(atoi(e), SIGTERM); }
        }
        g_free(c); g_free(p);
    }
    g_dir_close(d);
    return n;
}

static void mapper_ctl(gboolean start)
{
    const char *m = g_getenv("SGBU_MAPPER") ? g_getenv("SGBU_MAPPER") : "/usr/local/bin/gamepad_to_keys.py";
    if (!g_file_test(m, G_FILE_TEST_IS_EXECUTABLE)) return;
    if (!start) { mapper_find(TRUE); return; }
    if (mapper_find(FALSE)) return;
    char *argv[] = { (char *)m, NULL };
    g_spawn_async(NULL, argv, NULL, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL);
}

typedef struct { Shell *sh; gboolean quit_after; } WaitCtx;
static void wait_done(GObject *src, GAsyncResult *res, gpointer data)
{
    WaitCtx *w = data;
    g_subprocess_wait_finish(G_SUBPROCESS(src), res, NULL);
    g_object_unref(src);
    mapper_ctl(TRUE);
    if (w->quit_after) g_application_quit(w->sh->app);
    else show_shell(w->sh);
    g_free(w);
}

static gboolean spawn_shell_cmd(Shell *sh, const char *cmd, gboolean hide_and_wait, gboolean quit_after)
{
    GError *err = NULL;
    GSubprocess *p = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE,
        &err, "sh", "-c", cmd, NULL);
    if (!p) {
        toast(sh, "Could not run: %s", err ? err->message : "error");
        g_clear_error(&err);
        return FALSE;
    }
    if (hide_and_wait) {
        WaitCtx *w = g_new0(WaitCtx, 1);
        w->sh = sh; w->quit_after = quit_after;
        mapper_ctl(FALSE);
        gtk_widget_hide(sh->win);
        g_subprocess_wait_async(p, NULL, wait_done, w);
    } else
        g_object_unref(p);
    return TRUE;
}

static char *recent_path(Shell *sh) { return g_build_filename(sh->cfg_dir, "recent", NULL); }

static void record_recent(Shell *sh, const char *label, const char *kind, const char *arg)
{
    char *path = recent_path(sh);
    char *text = NULL;
    GString *out = g_string_new("");
    g_string_append_printf(out, "%s\t%s\t%s\n", label, kind, arg);
    if (g_file_get_contents(path, &text, NULL, NULL)) {
        char **lines = g_strsplit(text, "\n", -1);
        int n = 1;
        for (int i = 0; lines[i] && n < 12; i++) {
            if (!*lines[i] || g_str_has_prefix(lines[i], label)) continue;
            g_string_append_printf(out, "%s\n", lines[i]);
            n++;
        }
        g_strfreev(lines);
        g_free(text);
    }
    g_mkdir_with_parents(sh->cfg_dir, 0700);
    g_file_set_contents(path, out->str, -1, NULL);
    g_string_free(out, TRUE);
    g_free(path);
}

static gboolean proc_running(const char *name)
{
    GDir *d = g_dir_open("/proc", 0, NULL);
    if (!d) return FALSE;
    const char *e;
    gboolean found = FALSE;
    while (!found && (e = g_dir_read_name(d))) {
        if (!g_ascii_isdigit(e[0])) continue;
        char *p = g_strdup_printf("/proc/%s/comm", e), *c = NULL;
        if (g_file_get_contents(p, &c, NULL, NULL)) {
            g_strstrip(c);
            found = !strcmp(c, name);
            g_free(c);
        }
        g_free(p);
    }
    g_dir_close(d);
    return found;
}

static char *find_steam(void)
{
    char *p = g_find_program_in_path("steam");
    if (p) return p;
    p = g_build_filename(g_get_home_dir(), ".steam/steam/steam.sh", NULL);
    if (g_file_test(p, G_FILE_TEST_IS_EXECUTABLE)) return p;
    g_free(p);
    return NULL;
}

/* mode: default | bigpicture | desktop.  Never starts a second Steam. */
static void steam_launch(Shell *sh, const char *mode, const char *extra_uri)
{
    char *steam = find_steam();
    if (!steam) { toast(sh, "Steam is not installed"); return; }
    if (!mode || !strcmp(mode, "default")) mode = cfg_get(sh, "STEAM_LAUNCH", "bigpicture");
    gboolean big = strcmp(mode, "desktop") != 0;
    gboolean running = proc_running("steam");
    char *q = g_shell_quote(steam);
    char *cmd;
    if (extra_uri) {
        char *u = g_shell_quote(extra_uri);
        cmd = g_strdup_printf("%s %s", q, u);
        g_free(u);
        spawn_shell_cmd(sh, cmd, FALSE, FALSE);
    } else if (running) {            /* hand over to the running instance */
        cmd = g_strdup_printf("%s %s", q, big ? "steam://open/bigpicture" : "steam://open/main");
        spawn_shell_cmd(sh, cmd, FALSE, FALSE);
        toast(sh, "Steam is already running");
    } else {
        cmd = g_strdup_printf("%s %s", q, big ? "-gamepadui" : "");
        gboolean ret = cfg_bool(sh, "STEAM_RETURN", TRUE);
        record_recent(sh, big ? "Steam Big Picture" : "Steam", "steam", big ? "bigpicture" : "desktop");
        spawn_shell_cmd(sh, cmd, TRUE, !ret);
    }
    g_free(cmd); g_free(q); g_free(steam);
}

static void launch_app_entry(Shell *sh, GDesktopAppInfo *info, gboolean recent)
{
    GError *err = NULL;
    if (!g_app_info_launch(G_APP_INFO(info), NULL, NULL, &err)) {
        toast(sh, "Could not launch %s: %s", g_app_info_get_display_name(G_APP_INFO(info)), err->message);
        g_clear_error(&err);
        return;
    }
    if (recent) record_recent(sh, g_app_info_get_display_name(G_APP_INFO(info)), "app", g_app_info_get_id(G_APP_INFO(info)));
    toast(sh, "Launching %s...", g_app_info_get_display_name(G_APP_INFO(info)));
}

static void do_command(Shell *sh, Item *it)
{
    char *cmd = pick_cmd(it->cmd);
    if (!cmd) { toast(sh, "%s is not available on this system", it->label); return; }
    if (!strncmp(cmd, "steam steam://", 14) || !strncmp(cmd, "steam ", 6)) {
        char *uri = strstr(cmd, "steam://");
        if (it->flags & F_RECENT) record_recent(sh, it->label, "cmd", cmd);
        steam_launch(sh, "default", uri);
    } else if (it->flags & F_WAIT) {
        if (it->flags & F_RECENT) record_recent(sh, it->label, "cmd", cmd);
        spawn_shell_cmd(sh, cmd, TRUE, FALSE);
    } else {
        spawn_shell_cmd(sh, cmd, FALSE, FALSE);
        if (it->flags & F_RECENT) record_recent(sh, it->label, "cmd", cmd);
        toast(sh, (it->flags & F_QUIET) ? "%s" : "Launching %s...", it->label);
    }
    g_free(cmd);
    g_hash_table_remove_all(sh->cache);   /* system state may have changed */
}

/* ------------------------------------------- application list (GIO, no desktop environment) */

static void app_entry_free(gpointer data)
{
    AppEntry *e = data;
    g_clear_object(&e->info); g_free(e->name); g_free(e->icon); g_free(e);
}
static void category_free(gpointer data)
{
    Category *c = data;
    g_free(c->name); g_free(c->icon); g_ptr_array_unref(c->apps); g_free(c);
}
static gint compare_apps(gconstpointer l, gconstpointer r)
{
    return g_utf8_collate((*(AppEntry * const *)l)->name, (*(AppEntry * const *)r)->name);
}
static Category *category_new(const char *name, const char *icon)
{
    Category *c = g_new0(Category, 1);
    c->name = g_strdup(name);
    c->icon = g_strdup(icon && *icon ? icon : "applications-other");
    c->apps = g_ptr_array_new();
    return c;
}

static char *icon_name_for(GAppInfo *ai)
{
    GIcon *ic = g_app_info_get_icon(ai);
    if (ic && G_IS_THEMED_ICON(ic)) {
        const char * const *n = g_themed_icon_get_names(G_THEMED_ICON(ic));
        if (n && n[0]) return g_strdup(n[0]);
    } else if (ic && G_IS_FILE_ICON(ic)) {
        char *p = g_file_get_path(g_file_icon_get_file(G_FILE_ICON(ic)));
        if (p) return p;
    }
    return g_strdup("application-x-executable");
}

/* Standard freedesktop.org main categories -> menu names (the order is the menu order). */
static const struct { const char *key, *name, *icon; } MAIN_CATS[] = {
    { "Game", "Games", "applications-games" }, { "AudioVideo", "Audio and Video", "applications-multimedia" },
    { "Network", "Internet", "applications-internet" }, { "Graphics", "Graphics", "applications-graphics" },
    { "Office", "Office", "applications-office" }, { "Development", "Development", "applications-development" },
    { "Education", "Education", "applications-science" }, { "Settings", "Settings", "preferences-desktop" },
    { "System", "System", "applications-system" }, { "Utility", "Accessories", "applications-utilities" }, { NULL, NULL, NULL } };

static gboolean load_applications_menu(Shell *sh)
{
    g_ptr_array_add(sh->appcats, category_new("All Applications", "applications-other"));
    for (int i = 0; MAIN_CATS[i].key; i++) g_ptr_array_add(sh->appcats, category_new(MAIN_CATS[i].name, MAIN_CATS[i].icon));

    GList *all = g_app_info_get_all();
    for (GList *l = all; l; l = l->next) {
        GAppInfo *ai = l->data;
        if (!G_IS_DESKTOP_APP_INFO(ai) || !g_app_info_should_show(ai)) continue;
        const char *id = g_app_info_get_id(ai);
        if (id && !strcmp(id, "sgbu-xmb.desktop")) continue;              /* the "switch to SXMBU" launcher is pointless here */
        AppEntry *e = g_new0(AppEntry, 1);
        e->info = G_DESKTOP_APP_INFO(g_object_ref(ai));
        e->name = g_strdup(g_app_info_get_display_name(ai));
        e->icon = icon_name_for(ai);
        g_ptr_array_add(sh->apps, e);
        g_ptr_array_add(((Category *)g_ptr_array_index(sh->appcats, 0))->apps, e);
        const char *cats = g_desktop_app_info_get_categories(e->info);
        char **cv = g_strsplit(cats ? cats : "", ";", -1);
        for (int i = 0; MAIN_CATS[i].key; i++)
            for (int k = 0; cv[k]; k++)
                if (!strcmp(cv[k], MAIN_CATS[i].key)) {
                    g_ptr_array_add(((Category *)g_ptr_array_index(sh->appcats, i + 1))->apps, e);
                    break;
                }
        g_strfreev(cv);
    }
    g_list_free_full(all, g_object_unref);
    g_ptr_array_sort(sh->apps, compare_apps);
    for (guint i = 0; i < sh->appcats->len; i++)
        g_ptr_array_sort(((Category *)g_ptr_array_index(sh->appcats, i))->apps, compare_apps);
    return TRUE;
}

static void add_app_item(Menu *m, AppEntry *e, unsigned flags)
{
    Item *it = add_item(m, e->name, e->icon, g_app_info_get_description(G_APP_INFO(e->info)), A_APP);
    it->app = g_object_ref(e->info);
    it->flags = flags;
}

static Menu *build_app_category(Shell *sh, Item *it)
{
    Category *c = g_ptr_array_index(sh->appcats, atoi(it->barg));
    Menu *m = menu_new(c->name);
    for (guint i = 0; i < c->apps->len; i++) add_app_item(m, g_ptr_array_index(c->apps, i), 0);
    if (!m->items->len) m_note(m, "No applications in this category", "dialog-information", "");
    return m;
}
static Menu *build_applications(Shell *sh, Item *it)
{
    (void)it;
    Menu *m = menu_new("Applications");
    for (guint i = 0; i < sh->appcats->len; i++) {
        Category *c = g_ptr_array_index(sh->appcats, i);
        if (!c->apps->len) continue;
        char *n = g_strdup_printf("%u", i), *d = g_strdup_printf("%u applications", c->apps->len);
        m_sub(m, c->name, c->icon, d, build_app_category, n);
        g_free(n); g_free(d);
    }
    return m;
}

/* ------------------------------------------------------------- text prompts */

static void func_prompt(Shell *sh, Item *it)
{
    if (sh->test_steps) { toast(sh, "(prompt skipped in test mode)"); return; }
    GtkWidget *d = gtk_dialog_new_with_buttons(it->label, GTK_WINDOW(sh->win), GTK_DIALOG_MODAL,
        "_Cancel", GTK_RESPONSE_CANCEL, "_OK", GTK_RESPONSE_OK, NULL);
    GtkWidget *entry = gtk_entry_new();
    gtk_entry_set_width_chars(GTK_ENTRY(entry), 48);
    gtk_entry_set_text(GTK_ENTRY(entry), cfg_get(sh, it->barg, ""));
    if (strstr(it->barg, "KEY")) gtk_entry_set_visibility(GTK_ENTRY(entry), FALSE);
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_OK);
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(d))), entry, TRUE, TRUE, 12);
    gtk_widget_show_all(d);
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK)
        cfg_set(sh, it->barg, gtk_entry_get_text(GTK_ENTRY(entry)));
    gtk_widget_destroy(d);
}

/* ----------------------------------------------------------- media browsing */

static const char *IMG_EXT[] = { ".jpg", ".jpeg", ".png", ".gif", ".bmp", ".webp", ".tif", ".tiff", NULL };
static const char *AUD_EXT[] = { ".mp3", ".flac", ".ogg", ".opus", ".wav", ".m4a", ".aac", ".wma", NULL };
static const char *VID_EXT[] = { ".mkv", ".mp4", ".avi", ".webm", ".mov", ".m4v", ".mpg", ".mpeg", ".wmv", NULL };

static gboolean has_ext(const char *name, const char **exts)
{
    char *l = g_ascii_strdown(name, -1);
    gboolean ok = FALSE;
    for (int i = 0; exts[i] && !ok; i++) ok = g_str_has_suffix(l, exts[i]);
    g_free(l);
    return ok;
}
static void scan_dir(const char *dir, const char **exts, int depth, GPtrArray *out)
{
    GDir *d = g_dir_open(dir, 0, NULL);
    if (!d) return;
    const char *n;
    while ((n = g_dir_read_name(d)) && out->len < 400) {
        if (n[0] == '.') continue;
        char *p = g_build_filename(dir, n, NULL);
        if (g_file_test(p, G_FILE_TEST_IS_DIR)) {
            if (depth > 0) scan_dir(p, exts, depth - 1, out);
            g_free(p);
        } else if (has_ext(n, exts))
            g_ptr_array_add(out, p);
        else
            g_free(p);
    }
    g_dir_close(d);
}

static const char *media_dir(Shell *sh, const char *key)
{
    const char *def = g_get_home_dir();
    if (!strcmp(key, "PHOTO_DIR")) def = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES);
    if (!strcmp(key, "MUSIC_DIR")) def = g_get_user_special_dir(G_USER_DIRECTORY_MUSIC);
    if (!strcmp(key, "VIDEO_DIR")) def = g_get_user_special_dir(G_USER_DIRECTORY_VIDEOS);
    return cfg_get(sh, key, def ? def : g_get_home_dir());
}

/* barg = "KEY|kind" (kind: photo music video) */
static Menu *build_media_list(Shell *sh, Item *it)
{
    char **a = g_strsplit(it->barg, "|", 2);
    const char *dir = media_dir(sh, a[0]);
    const char **exts = !strcmp(a[1], "photo") ? IMG_EXT : !strcmp(a[1], "music") ? AUD_EXT : VID_EXT;
    const char *icon = !strcmp(a[1], "photo") ? "image-x-generic" : !strcmp(a[1], "music") ? "audio-x-generic" : "video-x-generic";
    const char *players = !strcmp(a[1], "photo") ? "feh -F -Z --scale-down\neog\nristretto\ngpicview\nviewnior\nmpv --fs --image-display-duration=inf\nxdg-open"
        : !strcmp(a[1], "music") ? "mpv --no-video\nvlc\naudacious\nxdg-open"
        : "mpv --fs\nvlc --fullscreen\ncelluloid\ntotem\nxdg-open";
    Menu *m = menu_new(it->label);
    GPtrArray *files = g_ptr_array_new_with_free_func(g_free);
    scan_dir(dir, exts, 3, files);
    g_ptr_array_sort(files, cmp_str);
    char *player = pick_cmd(players);
    for (guint i = 0; i < files->len; i++) {
        char *f = g_ptr_array_index(files, i), *b = g_path_get_basename(f), *q = g_shell_quote(f);
        char *cmd = player ? g_strdup_printf("%s %s", player, q) : g_strdup("");
        Item *x = m_cmd(m, b, icon, f, cmd, F_WAIT);
        if (!player) x->avail = FALSE;
        g_free(b); g_free(q); g_free(cmd);
    }
    if (!files->len) {
        char *d = g_strdup_printf("Nothing found in %s (change the directory in this category)", dir);
        m_note(m, "No files found", "dialog-information", d);
        g_free(d);
    } else if (!player)
        toast(sh, "No player installed for this media type");
    g_free(player);
    g_ptr_array_unref(files);
    g_strfreev(a);
    return m;
}

static void func_play_dir(Shell *sh, Item *it)   /* barg = "KEY|cmd alternatives" */
{
    char **a = g_strsplit(it->barg, "|", 2);
    char *c = pick_cmd(a[1]);
    if (!c) toast(sh, "No suitable player installed");
    else {
        char *q = g_shell_quote(media_dir(sh, a[0])), *cmd = g_strdup_printf("%s %s", c, q);
        spawn_shell_cmd(sh, cmd, TRUE, FALSE);
        g_free(q); g_free(cmd);
    }
    g_free(c);
    g_strfreev(a);
}

/* ----------------------------------------------------------- display / sound */

static char *run_sync(const char *cmd)
{
    char *out = NULL;
    char *argv[] = { "sh", "-c", (char *)cmd, NULL };
    if (!g_spawn_sync(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, NULL, NULL))
        return NULL;
    return out;
}

/* barg: "res" or "rate" */
static Menu *build_display(Shell *sh, Item *it)
{
    (void)sh;
    gboolean rate = !strcmp(it->barg, "rate");
    Menu *m = menu_new(it->label);
    char *out = g_find_program_in_path("xrandr") ? run_sync("xrandr --query") : NULL;
    if (!out || !*out) {
        m_note(m, "Unavailable", "dialog-warning", "xrandr is needed (X11 session required)");
        g_free(out);
        return m;
    }
    char **lines = g_strsplit(out, "\n", -1);
    char *output = NULL, *curmode = NULL;
    int in_out = 0;
    /* pass 1: find output + current mode */
    for (int i = 0; lines[i]; i++) {
        if (lines[i][0] && lines[i][0] != ' ' && strstr(lines[i], " connected")) {
            if (!output || strstr(lines[i], "primary")) {
                g_free(output);
                output = first_word(lines[i]);
                in_out = i;
            }
        }
    }
    for (int i = in_out + 1; lines[i] && lines[i][0] == ' '; i++)
        if (strchr(lines[i], '*')) { curmode = first_word(lines[i]); break; }
    for (int i = in_out + 1; output && lines[i] && lines[i][0] == ' '; i++) {
        char *mode = first_word(lines[i]);
        if (!rate) {
            char *cmd = g_strdup_printf("xrandr --output %s --mode %s", output, mode);
            char *label = g_strdup_printf("%s%s", mode, curmode && !strcmp(mode, curmode) ? "   (current)" : "");
            m_cmd(m, label, "video-display", output, cmd, F_QUIET);
            g_free(cmd); g_free(label);
        } else if (curmode && !strcmp(mode, curmode)) {
            char **tok = g_strsplit_set(lines[i], " \t", -1);
            for (int k = 1; tok[k]; k++) {
                if (!*tok[k]) continue;
                char *r = g_strdup(tok[k]);
                char *star = strpbrk(r, "*+");
                gboolean cur = strchr(r, '*') != NULL;
                if (star) *star = 0;
                char *cmd = g_strdup_printf("xrandr --output %s --mode %s --rate %s", output, curmode, r);
                char *label = g_strdup_printf("%s Hz%s", r, cur ? "   (current)" : "");
                m_cmd(m, label, "video-display", curmode, cmd, F_QUIET);
                g_free(cmd); g_free(label); g_free(r);
            }
            g_strfreev(tok);
        }
        g_free(mode);
    }
    if (!m->items->len) m_note(m, "No connected display found", "dialog-warning", "");
    g_free(output); g_free(curmode);
    g_strfreev(lines);
    g_free(out);
    return m;
}

static Menu *build_bgimages(Shell *sh, Item *it)
{
    (void)it;
    Menu *m = menu_new("Background Image");
    m_set(m, "None (wave background)", "image-missing", "Use the animated colour background", "BGIMG", "none");
    char *dir = g_build_filename(sh->cfg_dir, "backgrounds", NULL);
    g_mkdir_with_parents(dir, 0700);
    GPtrArray *files = g_ptr_array_new_with_free_func(g_free);
    scan_dir(dir, IMG_EXT, 1, files);
    g_ptr_array_sort(files, cmp_str);
    for (guint i = 0; i < files->len; i++) {
        char *b = g_path_get_basename(g_ptr_array_index(files, i));
        m_set(m, b, "image-x-generic", g_ptr_array_index(files, i), "BGIMG", g_ptr_array_index(files, i));
        g_free(b);
    }
    if (!files->len) {
        char *d = g_strdup_printf("Copy images into %s to use them", dir);
        m_note(m, "No custom backgrounds yet", "dialog-information", d);
        g_free(d);
    }
    g_ptr_array_unref(files);
    g_free(dir);
    return m;
}

#define VOL(sign) \
    "wpctl set-volume @DEFAULT_AUDIO_SINK@ 5%" sign " -l 1.0\npactl set-sink-volume @DEFAULT_SINK@ " sign "5%\namixer -q sset Master 5%" sign
static Menu *build_sound(Shell *sh, Item *it)
{
    (void)sh;
    Menu *m = menu_new(it->label);
    m_info(m, "Current Volume", "audio-volume-high", "",
        "wpctl get-volume @DEFAULT_AUDIO_SINK@ 2>/dev/null || pactl get-sink-volume @DEFAULT_SINK@ 2>/dev/null || amixer sget Master 2>/dev/null | tail -2");
    m_cmd(m, "Volume Up", "audio-volume-high", "+5%", VOL("+"), F_QUIET);
    m_cmd(m, "Volume Down", "audio-volume-low", "-5%", VOL("-"), F_QUIET);
    m_cmd(m, "Mute / Unmute", "audio-volume-muted", "",
        "wpctl set-mute @DEFAULT_AUDIO_SINK@ toggle\npactl set-sink-mute @DEFAULT_SINK@ toggle\namixer -q sset Master toggle", F_QUIET);
    m_info(m, "Audio Devices", "audio-card", "Output devices",
        "wpctl status 2>/dev/null | sed -n '/Sinks:/,/Sources:/p' || pactl list short sinks 2>/dev/null || aplay -l 2>/dev/null");
    m_toggle(m, "UI Sounds", "audio-x-generic", "Play a sound when navigating (needs libcanberra)", "UISOUNDS", "off");
    return m;
}

/* ------------------------------------------------------------ Steam / games */

static char *vdf_val(const char *line, const char *key)
{
    char *s = g_strstrip(g_strdup(line)), *k = g_strdup_printf("\"%s\"", key), *res = NULL;
    if (g_str_has_prefix(s, k)) {
        const char *rest = s + strlen(k);
        const char *a = strchr(rest, '"'), *b = a ? strrchr(a + 1, '"') : NULL;
        if (a && b && b > a) res = g_strndup(a + 1, b - a - 1);
    }
    g_free(s); g_free(k);
    return res;
}

static void add_steamapps_dir(const char *dir, GHashTable *seen_dirs, GHashTable *seen_ids, GPtrArray *out)
{
    char *real = realpath(dir, NULL);
    if (!real || g_hash_table_contains(seen_dirs, real)) { free(real); return; }
    g_hash_table_add(seen_dirs, g_strdup(real));
    free(real);
    GDir *d = g_dir_open(dir, 0, NULL);
    if (!d) return;
    const char *n;
    while ((n = g_dir_read_name(d))) {
        if (!g_str_has_prefix(n, "appmanifest_") || !g_str_has_suffix(n, ".acf")) continue;
        char *p = g_build_filename(dir, n, NULL), *text = NULL;
        if (g_file_get_contents(p, &text, NULL, NULL)) {
            char **lines = g_strsplit(text, "\n", -1), *id = NULL, *name = NULL;
            for (int i = 0; lines[i]; i++) {
                char *v;
                if (!id && (v = vdf_val(lines[i], "appid"))) id = v;
                else if (!name && (v = vdf_val(lines[i], "name"))) name = v;
            }
            if (id && name && !g_hash_table_contains(seen_ids, id) && !g_str_has_prefix(name, "Proton") &&
                !g_str_has_prefix(name, "Steam Linux Runtime") && !g_str_has_prefix(name, "Steamworks")) {
                g_hash_table_add(seen_ids, g_strdup(id));
                g_ptr_array_add(out, g_strdup_printf("%s\t%s", name, id));
            }
            g_free(id); g_free(name);
            g_strfreev(lines);
            g_free(text);
        }
        g_free(p);
    }
    g_dir_close(d);
}

static void collect_steam_games(GPtrArray *out)
{
    const char *home = g_get_home_dir();
    const char *roots[] = { ".local/share/Steam", ".steam/steam", ".steam/root",
        ".var/app/com.valvesoftware.Steam/.local/share/Steam", NULL };
    GHashTable *dirs = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    GHashTable *ids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    for (int i = 0; roots[i]; i++) {
        char *sa = g_build_filename(home, roots[i], "steamapps", NULL);
        add_steamapps_dir(sa, dirs, ids, out);
        char *lf = g_build_filename(sa, "libraryfolders.vdf", NULL), *text = NULL;
        if (g_file_get_contents(lf, &text, NULL, NULL)) {
            char **lines = g_strsplit(text, "\n", -1);
            for (int k = 0; lines[k]; k++) {
                char *v = vdf_val(lines[k], "path");
                if (v) {
                    char *d2 = g_build_filename(v, "steamapps", NULL);
                    add_steamapps_dir(d2, dirs, ids, out);
                    g_free(d2); g_free(v);
                }
            }
            g_strfreev(lines);
            g_free(text);
        }
        g_free(lf); g_free(sa);
    }
    g_hash_table_unref(dirs); g_hash_table_unref(ids);
    g_ptr_array_sort(out, cmp_str);
}

static void add_steam_game_items(Menu *m, GPtrArray *games)
{
    for (guint i = 0; i < games->len; i++) {
        char **p = g_strsplit(g_ptr_array_index(games, i), "\t", 2);
        char *cmd = g_strdup_printf("steam steam://rungameid/%s", p[1]);
        Item *it = m_cmd(m, p[0], "steam", "Steam game", cmd, F_RECENT);
        it->avail = TRUE;
        g_free(cmd);
        g_strfreev(p);
    }
}

static void func_steam(Shell *sh, Item *it);

/* barg: installed | emulators | library | recent */
static Menu *build_games(Shell *sh, Item *it)
{
    Menu *m = menu_new(it->label);
    const char *kind = it->barg;
    if (!strcmp(kind, "recent")) {
        char *path = recent_path(sh), *text = NULL;
        if (g_file_get_contents(path, &text, NULL, NULL)) {
            char **lines = g_strsplit(text, "\n", -1);
            for (int i = 0; lines[i]; i++) {
                char **f = g_strsplit(lines[i], "\t", 3);
                if (f[0] && f[1] && f[2]) {
                    if (!strcmp(f[1], "app")) {
                        GDesktopAppInfo *a = g_desktop_app_info_new(f[2]);
                        if (a) {
                            Item *x = add_item(m, f[0], "applications-games", "Recently launched", A_APP);
                            x->app = a; x->flags = F_RECENT;
                        }
                    } else if (!strcmp(f[1], "steam")) {
                        Item *x = m_func(m, f[0], "steam", "Recently launched", func_steam, f[2]);
                        x->avail = find_steam() != NULL;
                    } else if (!strcmp(f[1], "cmd"))
                        m_cmd(m, f[0], "applications-games", "Recently launched", f[2], F_RECENT | F_WAIT);
                }
                g_strfreev(f);
            }
            g_strfreev(lines);
            g_free(text);
        }
        g_free(path);
        if (!m->items->len) m_note(m, "Nothing launched yet", "dialog-information", "Games you start from SGBU appear here");
        return m;
    }
    gboolean want_games = strcmp(kind, "emulators") != 0, want_emu = strcmp(kind, "installed") != 0;
    if (want_games) {
        GPtrArray *g = g_ptr_array_new_with_free_func(g_free);
        collect_steam_games(g);
        add_steam_game_items(m, g);
        g_ptr_array_unref(g);
    }
    for (guint i = 0; i < sh->apps->len; i++) {
        AppEntry *e = g_ptr_array_index(sh->apps, i);
        const char *cats = g_desktop_app_info_get_categories(e->info);
        gboolean emu = cats && strstr(cats, "Emulator"), game = cats && strstr(cats, "Game");
        gboolean ra = strstr(e->name, "RetroArch") != NULL;
        if (((emu || ra) && want_emu) || (game && !emu && !ra && want_games))
            add_app_item(m, e, F_RECENT);
    }
    if (!m->items->len)
        m_note(m, "No games found", "dialog-information",
            !strcmp(kind, "emulators") ? "Install RetroArch or another emulator" : "Install Steam games or desktop games");
    return m;
}

static void func_steam(Shell *sh, Item *it) { steam_launch(sh, it->barg, NULL); }

static Menu *build_game_settings(Shell *sh, Item *it)
{
    (void)sh;
    Menu *m = menu_new(it->label);
    m_func(m, "Launch Steam", "steam", "Uses the default launch mode below", func_steam, "default");
    m_func(m, "Launch Steam Big Picture", "steam", "Console-style Steam interface", func_steam, "bigpicture");
    m_func(m, "Launch Steam Desktop Mode", "steam", "The normal desktop Steam window", func_steam, "desktop");
    m_choice(m, "Default Steam Launch Mode", "preferences-system", "bigpicture or desktop", "STEAM_LAUNCH", "bigpicture|desktop", "bigpicture");
    m_choice(m, "Steam Startup Behaviour", "preferences-system", "Start Steam automatically when SGBU starts", "STEAM_STARTUP", "manual|bigpicture|desktop", "manual");
    m_toggle(m, "Return to SGBU After Steam Exits", "go-previous", "OFF logs out to the login screen when Steam exits", "STEAM_RETURN", "on");
    if (!find_steam()) m_note(m, "Steam is not installed", "dialog-warning", "Install Steam to use these options");
    return m;
}

/* ------------------------------------------------------------------ friends */

static char *helper_path(void)
{
    const char *e = g_getenv("SGBU_FRIENDS_HELPER");
    if (e && *e) return g_strdup(e);
    char *exe = g_file_read_link("/proc/self/exe", NULL), *cand[3];
    cand[0] = g_strdup("/usr/local/bin/sgbu-friends.py");
    cand[1] = exe ? g_build_filename(g_path_get_dirname(exe), "sgbu-friends.py", NULL) : NULL;
    cand[2] = g_strdup("./sgbu-friends.py");
    char *res = NULL;
    for (int i = 0; i < 3; i++) {
        if (!res && cand[i] && g_file_test(cand[i], G_FILE_TEST_EXISTS)) res = g_strdup(cand[i]);
        g_free(cand[i]);
    }
    g_free(exe);
    return res;
}

static void fill_friends(Shell *sh, Menu *m, const char *out, const char *svc, const char *open_cmd)
{
    menu_clear(m);
    gboolean status = cfg_bool(sh, "INTEG_STATUS", TRUE), activity = cfg_bool(sh, "INTEG_ACTIVITY", TRUE);
    Menu *grp[4] = { menu_new("Online"), menu_new("Offline"), menu_new("Currently Playing"), menu_new("Friends") };
    const char *names[4] = { "Online", "Offline", "Currently Playing", "Friends (status unknown)" };
    char *me = NULL, *note = NULL;
    char **lines = g_strsplit(out ? out : "", "\n", -1);
    for (int i = 0; lines[i]; i++) {
        char **f = g_strsplit(lines[i], "|", 3);
        if (f[0] && f[1]) {
            const char *st = f[0], *nm = f[1], *game = f[2] ? f[2] : "";
            if (!strcmp(st, "me")) me = g_strdup_printf("%s%s%s", nm, status && *game ? " - " : "", status ? game : "");
            else if (!strcmp(st, "info") || !strcmp(st, "error")) note = g_strdup(nm);
            else {
                int g = 3;
                if (status) g = !strcmp(st, "playing") ? 2 : !strcmp(st, "online") ? 0 : !strcmp(st, "offline") ? 1 : 3;
                if (g == 2 && !activity) g = 0;
                const char *icon = !strcmp(st, "playing") ? "applications-games" : !strcmp(st, "online") ? "user-available" : "user-offline";
                add_item(grp[g], nm, icon, activity && *game ? game : "", A_NONE);
            }
        }
        g_strfreev(f);
    }
    g_strfreev(lines);
    char *ol = g_strdup_printf("Open %s", svc);
    m_cmd(m, ol, "im-user", "Opens the application to chat or manage friends", open_cmd, 0);
    g_free(ol);
    if (me && status) m_note(m, me, "user-available", "Your status");
    if (note) m_note(m, note, "", "");
    for (int g = 0; g < 4; g++) {
        if (!grp[g]->items->len) { menu_unref(grp[g]); continue; }
        char *l = g_strdup_printf("%s (%u)", names[g], grp[g]->items->len);
        Item *x = add_item(m, l, g == 2 ? "applications-games" : "system-users", "", A_SUB);
        x->child = grp[g];
        g_free(l);
    }
    g_free(me); g_free(note);
}

static void fill_steam(Shell *sh, Menu *m, const char *out)
{ fill_friends(sh, m, out, "Steam", "steam steam://open/friends"); }
static void fill_discord(Shell *sh, Menu *m, const char *out)
{ fill_friends(sh, m, out, "Discord", "discord\nflatpak run com.discordapp.Discord\nvesktop"); }

static Menu *build_friend_service(Shell *sh, Item *it)
{
    gboolean steam = !strcmp(it->barg, "steam");
    FillFn fill = steam ? fill_steam : fill_discord;
    char *h = helper_path();
    if (!h || !g_find_program_in_path("python3")) {
        Menu *m = menu_new(it->label);
        fill(sh, m, "info|Friend lookup needs python3 and sgbu-friends.py|");
        g_free(h);
        return m;
    }
    g_setenv("SGBU_STEAM_API_KEY", cfg_get(sh, "STEAM_API_KEY", ""), TRUE);
    g_setenv("SGBU_DISCORD_SERVER", cfg_get(sh, "DISCORD_SERVER", ""), TRUE);
    char *q = g_shell_quote(h), *cmd = g_strdup_printf("python3 %s %s", q, it->barg);
    Menu *m = async_menu(sh, it->label, cmd, fill, 120, FALSE);
    g_free(q); g_free(cmd); g_free(h);
    return m;
}

static void func_goto_integration(Shell *sh, Item *it);

static Menu *build_friends_root(Shell *sh)
{
    Menu *m = menu_new("Friends");
    gboolean st = cfg_bool(sh, "INTEG_STEAM", FALSE), dc = cfg_bool(sh, "INTEG_DISCORD", FALSE);
    if (st) m_sub(m, "Steam Friends", "steam", "Online, offline and currently playing", build_friend_service, "steam");
    if (dc) m_sub(m, "Discord Friends", "discord", "Presence from a Discord server widget", build_friend_service, "discord");
    if (!st && !dc)
        m_func(m, "Friend integrations are turned off", "dialog-information",
            "Press Cross to open Settings > Integration Settings and enable Steam or Discord", func_goto_integration, NULL);
    return m;
}

/* ---------------------------------------------------------------- settings */

static Menu *build_integration(Shell *sh, Item *it)
{
    (void)sh;
    Menu *m = menu_new(it->label);
    m_toggle(m, "Enable Steam Integration", "steam", "Show Steam friends in the Friends category", "INTEG_STEAM", "off");
    m_toggle(m, "Enable Discord Integration", "discord", "Show Discord presence in the Friends category", "INTEG_DISCORD", "off");
    m_toggle(m, "Automatically Connect", "network-transmit-receive", "Fetch friends in the background at startup", "INTEG_AUTO", "off");
    m_toggle(m, "Show Friend Activity", "applications-games", "Show which game a friend is playing", "INTEG_ACTIVITY", "on");
    m_toggle(m, "Show Online Status", "user-available", "Group friends by online/offline", "INTEG_STATUS", "on");
    m_func(m, "Steam Web API Key", "dialog-password", "Optional: lets SGBU read friend presence (stored in xmb.conf)", func_prompt, "STEAM_API_KEY");
    m_func(m, "Discord Server ID", "discord", "Optional: server with its Widget enabled, for online members", func_prompt, "DISCORD_SERVER");
    return m;
}

static Menu *build_background(Shell *sh, Item *it)
{
    (void)sh;
    Menu *m = menu_new(it->label);
    m_choice(m, "Background Colour", "preferences-desktop-theme", "auto changes colour every month like the PS3", "COLOR", "auto|black|silver|rose|teal|pink|lime|blue|cyan|purple|green|orange|brown|red", "auto");
    m_toggle(m, "Wave Effects", "applications-graphics", "Animated flowing ribbons", "WAVES", "on");
    m_toggle(m, "Particle Effects", "applications-graphics", "Drifting dust particles", "PARTICLES", "on");
    m_sub(m, "Background Image", "image-x-generic", "Custom wallpaper from ~/.config/sgbu/backgrounds", build_bgimages, NULL);
    return m;
}
static Menu *build_icons(Shell *sh, Item *it)
{
    (void)sh;
    Menu *m = menu_new(it->label);
    m_choice(m, "Icon Set", "preferences-desktop-theme", "builtin = drawn XMB icons, theme = your GTK icon theme", "ICONSET", "builtin|theme", "builtin");
    return m;
}
static Menu *build_theme(Shell *sh, Item *it)
{
    (void)sh;
    Menu *m = menu_new(it->label);
    m_sub(m, "Background Settings", "preferences-desktop-wallpaper", "Colour, waves, particles, image", build_background, NULL);
    m_sub(m, "Icon Settings", "preferences-desktop-theme", "Icon set", build_icons, NULL);
    m_toggle(m, "24-Hour Clock", "preferences-system-time", "", "CLOCK24", "on");
    return m;
}
static Menu *build_anim(Shell *sh, Item *it)
{
    (void)sh;
    Menu *m = menu_new(it->label);
    m_toggle(m, "Animations", "preferences-system", "Smooth transitions between items and categories", "ANIM", "on");
    m_choice(m, "Frame Rate Limit", "video-display", "Lower values use less CPU", "FPS", "15|30|60", "30");
    m_toggle(m, "Wave Effects", "applications-graphics", "", "WAVES", "on");
    m_toggle(m, "Particle Effects", "applications-graphics", "", "PARTICLES", "on");
    return m;
}
static Menu *build_startup(Shell *sh, Item *it)
{
    (void)sh;
    Menu *m = menu_new(it->label);
    m_choice(m, "Default Category", "go-home", "Category selected at startup", "DEFCAT", "Users|Settings|Photo|Music|Video|Game|Network|Friends", "Game");
    m_choice(m, "Steam Startup Behaviour", "steam", "Launch Steam when SGBU starts", "STEAM_STARTUP", "manual|bigpicture|desktop", "manual");
    return m;
}
static Menu *build_hardware(Shell *sh, Item *it)
{
    (void)sh;
    Menu *m = menu_new(it->label);
    m_info(m, "CPU Information", "applications-system", "", "lscpu | grep -E 'Model name|Architecture|^CPU\\(s\\)|Thread|Core|MHz|L3'");
    m_info(m, "GPU Information", "video-display", "", "lspci 2>/dev/null | grep -Ei 'vga|3d|display'; glxinfo -B 2>/dev/null | grep -E 'renderer|OpenGL version'");
    m_info(m, "Memory Information", "drive-harddisk", "", "free -h");
    m_info(m, "Storage Information", "drive-harddisk", "", "df -hT -x tmpfs -x devtmpfs -x squashfs -x overlay 2>/dev/null");
    m_info(m, "USB Devices", "drive-removable-media", "", "lsusb 2>/dev/null");
    return m;
}
static Menu *build_system(Shell *sh, Item *it)
{
    (void)sh;
    Menu *m = menu_new(it->label);
    m_info(m, "System Information", "computer", "", ". /etc/os-release 2>/dev/null; echo \"${PRETTY_NAME:-Linux}\"; uname -srm; hostname; uptime -p; echo \"Session: ${XDG_SESSION_TYPE:-x11}\"");
    m_sub(m, "Hardware Information", "computer", "CPU, GPU, memory, storage", build_hardware, NULL);
    m_sub(m, "Startup Settings", "go-home", "Default category and Steam startup", build_startup, NULL);
    m_sub(m, "UI Animation Settings", "preferences-system", "Animations and frame rate", build_anim, NULL);
    m_sub(m, "Game Launcher Settings", "applications-games", "Steam launch behaviour", build_game_settings, NULL);
    m_choice(m, "Button Hints", "input-gaming", "Layout of the hint bar", "CTRL_LAYOUT", "playstation|xbox", "playstation");
    m_info(m, "Run Diagnostics", "utilities-system-monitor", "",
        "for t in steam retroarch python3 xrandr nmcli bluetoothctl; do command -v $t >/dev/null && echo \"OK  $t\" || echo \"--  $t (missing)\"; done; "
        "pgrep -f gamepad_to_keys.py >/dev/null && echo 'OK  gamepad mapper running' || echo '--  gamepad mapper not running'; "
        "[ -w /dev/uinput ] && echo 'OK  /dev/uinput writable' || echo '--  /dev/uinput not writable'");
    m_cmd(m, "Open Terminal", "utilities-terminal", "", "x-terminal-emulator\nxterm\nkitty\nalacritty\nfoot\nxfce4-terminal\ngnome-terminal", F_WAIT);
    return m;
}
static Menu *build_displays(Shell *sh, Item *it)
{
    (void)sh;
    Menu *m = menu_new(it->label);
    m_sub(m, "Display Resolution", "video-display", "Change the screen resolution", build_display, "res");
    m_sub(m, "Refresh Rate", "video-display", "Change the refresh rate", build_display, "rate");
    m_info(m, "Connected Displays", "video-display", "", "xrandr --query | grep ' connected'");
    return m;
}
static Menu *build_security(Shell *sh, Item *it)
{
    (void)sh;
    Menu *m = menu_new(it->label);
    m_cmd(m, "Lock Screen", "system-lock-screen", "", "loginctl lock-session\nxdg-screensaver lock\nxflock4", F_QUIET);
    m_info(m, "Active Sessions", "system-users", "", "loginctl list-sessions --no-legend 2>/dev/null || who");
    m_cmd(m, "Change Password", "dialog-password", "Opens a terminal running passwd",
        "x-terminal-emulator -e passwd\nxterm -e passwd\nxfce4-terminal -e passwd", F_WAIT);
    return m;
}
static Menu *build_network_settings(Shell *sh, Item *it)
{
    (void)sh;
    Menu *m = menu_new(it->label);
    m_info(m, "Connection Status", "network-wired", "", "nmcli -t -f DEVICE,TYPE,STATE,CONNECTION device 2>/dev/null || ip -br addr");
    m_cmd(m, "Wi-Fi On", "network-wireless", "", "nmcli radio wifi on", F_QUIET);
    m_cmd(m, "Wi-Fi Off", "network-wireless-disabled", "", "nmcli radio wifi off", F_QUIET);
    m_cmd(m, "Network Connections", "preferences-system-network", "", "nm-connection-editor\nnm-applet", 0);
    return m;
}
static Menu *build_datetime(Shell *sh, Item *it)
{
    (void)sh;
    Menu *m = menu_new(it->label);
    m_info(m, "Date and Time Status", "preferences-system-time", "", "timedatectl 2>/dev/null || date");
    m_toggle(m, "24-Hour Clock", "preferences-system-time", "", "CLOCK24", "on");
    m_cmd(m, "Enable Automatic Time (NTP)", "preferences-system-time", "Needs polkit", "pkexec timedatectl set-ntp true", F_QUIET);
    m_cmd(m, "Disable Automatic Time (NTP)", "preferences-system-time", "Needs polkit", "pkexec timedatectl set-ntp false", F_QUIET);
    return m;
}
static Menu *build_bluetooth(Shell *sh, Item *it)
{
    (void)sh;
    Menu *m = menu_new(it->label);
    m_info(m, "Bluetooth Devices", "bluetooth", "Paired devices", "bluetoothctl devices 2>/dev/null || echo 'bluetoothctl not available'");
    m_cmd(m, "Bluetooth Manager", "bluetooth", "", "blueman-manager\nbluedevil-wizard\ngnome-control-center bluetooth", 0);
    m_cmd(m, "Bluetooth On", "bluetooth", "", "bluetoothctl power on", F_QUIET);
    m_cmd(m, "Bluetooth Off", "bluetooth", "", "bluetoothctl power off", F_QUIET);
    return m;
}
static Menu *build_accessory(Shell *sh, Item *it)
{
    (void)sh;
    Menu *m = menu_new(it->label);
    m_info(m, "Controller Information", "input-gaming", "",
        "for j in /sys/class/input/js*; do [ -e \"$j\" ] && echo \"$(basename $j): $(cat $j/device/name)\"; done; ls /dev/input/js* 2>/dev/null | grep -q . || echo 'No controllers detected'");
    m_sub(m, "Bluetooth Devices", "bluetooth", "", build_bluetooth, NULL);
    m_info(m, "Keyboard Layout", "input-keyboard", "", "setxkbmap -query");
    m_cmd(m, "On-Screen Keyboard", "input-keyboard", "", "onboard", 0);
    return m;
}
static Menu *build_printer(Shell *sh, Item *it)
{
    (void)sh;
    Menu *m = menu_new(it->label);
    m_info(m, "Printers", "printer", "", "lpstat -p -d 2>/dev/null || echo 'CUPS not available or no printers configured'");
    m_cmd(m, "Printer Setup", "printer", "", "system-config-printer\nhp-setup", 0);
    return m;
}
static Menu *build_power(Shell *sh, Item *it)
{
    (void)sh;
    Menu *m = menu_new(it->label);
    m_choice(m, "Screen Blank Timeout", "video-display", "default leaves X settings untouched; minutes otherwise", "BLANK", "default|off|5|10|30", "default");
    m_info(m, "Battery / Power", "battery", "", "upower -e 2>/dev/null | head -3 | xargs -r -n1 upower -i | grep -E 'model|state|percentage'; echo 'AC/battery: '$(cat /sys/class/power_supply/*/online 2>/dev/null | head -1)");
    m_cmd(m, "Suspend", "system-suspend", "", "systemctl suspend", F_CONFIRM);
    return m;
}
static Menu *build_remote(Shell *sh, Item *it)
{
    (void)sh;
    Menu *m = menu_new(it->label);
    m_cmd(m, "Steam Remote Play Settings", "steam", "Opens Steam settings", "steam steam://open/settings", 0);
    m_cmd(m, "Steam Link", "steam", "", "steamlink\nflatpak run com.valvesoftware.SteamLink", 0);
    m_cmd(m, "Moonlight", "applications-games", "", "moonlight\nflatpak run com.moonlight_stream.Moonlight", F_WAIT);
    m_info(m, "Sunshine Host Status", "network-server", "", "systemctl --user is-active sunshine 2>/dev/null || pgrep -a sunshine || echo 'Sunshine is not running'");
    return m;
}

static Menu *build_settings_root(Shell *sh)
{
    (void)sh;
    Menu *m = menu_new("Settings");
    m_sub(m, "System Settings", "preferences-system", "System info, hardware, startup", build_system, NULL);
    m_sub(m, "Theme Settings", "preferences-desktop-theme", "Background, icons, clock", build_theme, NULL);
    m_sub(m, "Display Settings", "video-display", "Resolution and refresh rate", build_displays, NULL);
    m_sub(m, "Sound Settings", "audio-volume-high", "Volume, devices, UI sounds", build_sound, NULL);
    m_sub(m, "Security Settings", "system-lock-screen", "", build_security, NULL);
    m_sub(m, "Network Settings", "preferences-system-network", "", build_network_settings, NULL);
    m_sub(m, "Date and Time Settings", "preferences-system-time", "", build_datetime, NULL);
    m_sub(m, "Accessory Settings", "input-gaming", "Controllers, Bluetooth, keyboard", build_accessory, NULL);
    m_sub(m, "Printer Settings", "printer", "", build_printer, NULL);
    m_sub(m, "Power Save Settings", "battery", "", build_power, NULL);
    m_sub(m, "Remote Play Settings", "network-server", "", build_remote, NULL);
    m_sub(m, "Integration Settings", "emblem-system", "Optional Steam and Discord friends", build_integration, NULL);
    return m;
}

static void func_goto_integration(Shell *sh, Item *it)
{
    (void)it;
    sh->cat = 1;
    while (sh->stack->len) menu_unref(g_ptr_array_steal_index(sh->stack, sh->stack->len - 1));
    Menu *root = sh->cats[1].root;
    for (guint i = 0; i < root->items->len; i++) {
        Item *x = g_ptr_array_index(root->items, i);
        if (!strcmp(x->label, "Integration Settings")) {
            root->sel = i;
            Menu *m = x->build(sh, x);
            m->src = x;
            g_ptr_array_add(sh->stack, m);
            break;
        }
    }
    sh->list_a = 0;
}

/* ------------------------------------------------------------- categories */

/* ---- desktop / window manager sessions: the login manager restarts X with the chosen one,
 * without asking for the password again (same user). See sgbu-dm.c worker_main. */
typedef struct { char *key, *name; } DeskSess;
static void desk_free(gpointer p) { DeskSess *d = p; g_free(d->key); g_free(d->name); g_free(d); }
static int cmp_desk(gconstpointer a, gconstpointer b) { return g_utf8_collate((*(DeskSess **)a)->name, (*(DeskSess **)b)->name); }

static void func_switch_session(Shell *sh, Item *it)
{
    char *p = g_build_filename(g_get_user_runtime_dir(), "sgbu-next-session", NULL);
    GError *err = NULL;
    if (!g_file_set_contents(p, it->barg, -1, &err)) {
        toast(sh, "Could not request the session switch: %s", err->message);
        g_clear_error(&err);
    } else {
        chmod(p, 0600);
        g_application_quit(sh->app);     /* the session ends; the login manager starts the chosen one */
    }
    g_free(p);
}

static Menu *build_desktop_sessions(Shell *sh, Item *it)
{
    (void)sh;
    Menu *m = menu_new(it->label);
    GPtrArray *list = g_ptr_array_new_with_free_func(desk_free);
    const char *dir = g_getenv("SGBU_XSESSIONS_DIR") ? g_getenv("SGBU_XSESSIONS_DIR") : "/usr/share/xsessions";
    GDir *d = g_dir_open(dir, 0, NULL);
    const char *n;
    while (d && (n = g_dir_read_name(d))) {
        if (!g_str_has_suffix(n, ".desktop")) continue;
        char *key = g_strndup(n, strlen(n) - 8), *path = g_build_filename(dir, n, NULL);
        GKeyFile *kf = g_key_file_new();
        if (strcmp(key, "sgbu") && g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL) &&
            !g_key_file_get_boolean(kf, "Desktop Entry", "NoDisplay", NULL) && !g_key_file_get_boolean(kf, "Desktop Entry", "Hidden", NULL)) {
            char *nm = g_key_file_get_locale_string(kf, "Desktop Entry", "Name", NULL, NULL);
            char *try = g_key_file_get_string(kf, "Desktop Entry", "TryExec", NULL);
            char *tp = try ? g_find_program_in_path(try) : NULL;
            if (nm && (!try || tp)) {
                DeskSess *ds = g_new0(DeskSess, 1);
                ds->key = key; key = NULL; ds->name = nm; nm = NULL;
                g_ptr_array_add(list, ds);
            }
            g_free(nm); g_free(try); g_free(tp);
        }
        g_key_file_free(kf); g_free(key); g_free(path);
    }
    if (d) g_dir_close(d);
    /* custom [session-<key>] entries from login.conf (window managers without a .desktop file) */
    const char *cp = g_getenv("SGBU_LOGIN_CONF") ? g_getenv("SGBU_LOGIN_CONF") : "/etc/sgbu/login.conf";
    GKeyFile *ckf = g_key_file_new();
    if (g_key_file_load_from_file(ckf, cp, G_KEY_FILE_NONE, NULL)) {
        gsize ng = 0;
        char **groups = g_key_file_get_groups(ckf, &ng);
        for (gsize i = 0; i < ng; i++) {
            if (!g_str_has_prefix(groups[i], "session-") || !groups[i][8] || !strcmp(groups[i] + 8, "sgbu")) continue;
            char *nm = g_key_file_get_string(ckf, groups[i], "name", NULL), *ex = g_key_file_get_string(ckf, groups[i], "exec", NULL), *pc = ex ? pick_cmd(ex) : NULL;
            gboolean dup = FALSE;
            for (guint k = 0; k < list->len; k++) if (!strcmp(((DeskSess *)list->pdata[k])->key, groups[i] + 8)) dup = TRUE;
            if (nm && pc && !dup) {
                DeskSess *ds = g_new0(DeskSess, 1);
                ds->key = g_strdup(groups[i] + 8); ds->name = nm; nm = NULL;
                g_ptr_array_add(list, ds);
            }
            g_free(nm); g_free(ex); g_free(pc);
        }
        g_strfreev(groups);
    }
    g_key_file_free(ckf);
    g_ptr_array_sort(list, cmp_desk);
    for (guint i = 0; i < list->len; i++) {
        DeskSess *ds = list->pdata[i];
        m_func(m, ds->name, "preferences-desktop", "Log out and start this desktop - no password needed", func_switch_session, ds->key);
    }
    if (!list->len)
        m_note(m, "No other desktop sessions found", "dialog-information",
            "Install another desktop or window manager, or add a [session-name] entry to /etc/sgbu/login.conf");
    g_ptr_array_unref(list);
    return m;
}

static Menu *build_users_root(Shell *sh)
{
    (void)sh;
    Menu *m = menu_new("Users");
    char *l = g_strdup_printf("Current User: %s", g_get_user_name());
    char *d = g_strdup_printf("%s on %s", g_get_real_name(), g_get_host_name());
    m_info(m, l, "avatar-default", d, "id; getent passwd \"$(id -un)\" | cut -d: -f1,5,6,7");
    g_free(l); g_free(d);
    m_cmd(m, "User Management", "system-users", "Opens the desktop's account settings",
        "gnome-control-center user-accounts\nusers-admin\nsystemsettings kcm_users\nxfce4-settings-manager", 0);
    m_sub(m, "Desktop Sessions", "preferences-desktop", "Switch to another desktop or window manager", build_desktop_sessions, NULL);
    add_item(m, "Switch User", "system-switch-user", "End this session and return to the login screen", A_QUIT);
    add_item(m, "Log Out", "system-log-out", "End this session and return to the login screen", A_QUIT);
    m_cmd(m, "Restart System", "system-reboot", "", "systemctl reboot", F_CONFIRM);
    m_cmd(m, "Turn Off System", "system-shutdown", "", "systemctl poweroff", F_CONFIRM);
    return m;
}

static Menu *build_photo_root(Shell *sh)
{
    Menu *m = menu_new("Photo");
    m_cmd(m, "Image Viewer", "image-x-generic", "Opens the picture viewer",
        "feh -F -Z --scale-down\neog\nristretto\ngpicview\nviewnior", F_WAIT);
    m_sub(m, "Image Directory", "folder-pictures", media_dir(sh, "PHOTO_DIR"), build_media_list, "PHOTO_DIR|photo");
    m_func(m, "Slideshow", "view-presentation", "Fullscreen slideshow of the image directory", func_play_dir,
        "PHOTO_DIR|feh -F -Z --scale-down -D 5\nmpv --fs --image-display-duration=5 --loop-playlist");
    m_func(m, "Set Photo Directory", "folder", "Choose which folder is scanned", func_prompt, "PHOTO_DIR");
    return m;
}
static Menu *build_music_root(Shell *sh)
{
    Menu *m = menu_new("Music");
    m_sub(m, "Music Library", "folder-music", media_dir(sh, "MUSIC_DIR"), build_media_list, "MUSIC_DIR|music");
    m_func(m, "Play All (Shuffle)", "media-playback-start", "", func_play_dir, "MUSIC_DIR|mpv --no-video --shuffle\nvlc --random");
    m_cmd(m, "Music Player", "multimedia-audio-player", "", "rhythmbox\naudacious\nstrawberry\nelisa\nvlc", 0);
    Menu *pc = menu_new("Playback Controls");
    m_cmd(pc, "Play / Pause", "media-playback-start", "", "playerctl play-pause", F_QUIET);
    m_cmd(pc, "Next Track", "media-skip-forward", "", "playerctl next", F_QUIET);
    m_cmd(pc, "Previous Track", "media-skip-backward", "", "playerctl previous", F_QUIET);
    m_cmd(pc, "Stop", "media-playback-stop", "", "playerctl stop", F_QUIET);
    Item *x = add_item(m, "Playback Controls", "media-playback-start", "Needs playerctl", A_SUB);
    x->child = pc;
    m_sub(m, "Volume Settings", "audio-volume-high", "", build_sound, NULL);
    m_func(m, "Set Music Directory", "folder", "", func_prompt, "MUSIC_DIR");
    return m;
}
static Menu *build_video_root(Shell *sh)
{
    Menu *m = menu_new("Video");
    m_sub(m, "Video Library", "folder-videos", media_dir(sh, "VIDEO_DIR"), build_media_list, "VIDEO_DIR|video");
    m_cmd(m, "Video Player", "multimedia-video-player", "", "vlc --fullscreen\nmpv --player-operation-mode=pseudo-gui --fs\ncelluloid\ntotem", F_WAIT);
    m_func(m, "Video Directory", "folder", "Choose which folder is scanned", func_prompt, "VIDEO_DIR");
    return m;
}
static Menu *build_game_root(Shell *sh)
{
    Menu *m = menu_new("Game");
    Item *s = m_func(m, "Steam", "steam", "Starts in Big Picture mode by default", func_steam, "default");
    s->avail = find_steam() != NULL;
    m_cmd(m, "RetroArch", "retroarch", "Launch RetroArch", "retroarch\nflatpak run org.libretro.RetroArch", F_WAIT | F_RECENT);
    m_sub(m, "Installed Games", "applications-games", "Steam library and desktop games", build_games, "installed");
    m_sub(m, "Emulators", "applications-games", "", build_games, "emulators");
    m_sub(m, "Game Library", "folder-games", "Everything playable", build_games, "library");
    m_sub(m, "Recently Launched", "document-open-recent", "", build_games, "recent");
    m_sub(m, "Applications", "applications-other", "All installed applications", build_applications, NULL);
    m_sub(m, "Game Settings", "preferences-system", "Steam launch options", build_game_settings, NULL);
    (void)sh;
    return m;
}
static Menu *build_network_root(Shell *sh)
{
    (void)sh;
    Menu *m = menu_new("Network");
    m_info(m, "Internet Connection", "network-wired", "Addresses and gateway", "ip -br addr; ip route show default");
    m_info(m, "Network Status", "network-wireless", "", "nmcli -t -f DEVICE,TYPE,STATE,CONNECTION device 2>/dev/null || ip -br link");
    m_cmd(m, "Internet Browser", "web-browser", "", "xdg-open https://duckduckgo.com", 0);
    Item *d = m_sub(m, "Network Diagnostics", "utilities-system-monitor", "Ping and DNS test", build_info,
        "gw=$(ip route | awk '/default/{print $3; exit}'); echo \"Gateway: ${gw:-none}\"; [ -n \"$gw\" ] && ping -c2 -W2 $gw | tail -2; "
        "echo 'Internet:'; ping -c3 -W2 1.1.1.1 | tail -2; echo 'DNS:'; getent hosts archlinux.org | head -1 || echo 'DNS lookup failed'");
    (void)d;
    m_sub(m, "Network Settings", "preferences-system-network", "", build_network_settings, NULL);
    return m;
}

static void build_roots(Shell *sh)
{
    static const char *names[NCAT] = { "Users", "Settings", "Photo", "Music", "Video", "Game", "Network", "Friends" };
    static const char *theme[NCAT] = { "system-users", "preferences-system", "folder-pictures", "folder-music",
        "folder-videos", "applications-games", "network-workgroup", "user-available" };
    for (int i = 0; i < NCAT; i++) { sh->cats[i].name = g_strdup(names[i]); sh->cats[i].theme_icon = theme[i]; }
    sh->cats[0].root = build_users_root(sh);
    sh->cats[1].root = build_settings_root(sh);
    sh->cats[2].root = build_photo_root(sh);
    sh->cats[3].root = build_music_root(sh);
    sh->cats[4].root = build_video_root(sh);
    sh->cats[5].root = build_game_root(sh);
    sh->cats[6].root = build_network_root(sh);
    sh->cats[7].root = build_friends_root(sh);
}

/* ------------------------------------------------------------- apply cfg */

static void load_bg(Shell *sh)
{
    const char *p = cfg_get(sh, "BGIMG", "none");
    if (!strcmp(p, "none") || !*p) { g_clear_object(&sh->bg_pix); g_free(sh->bg_path); sh->bg_path = NULL; return; }
    if (sh->bg_path && !strcmp(sh->bg_path, p)) return;
    g_free(sh->bg_path);
    sh->bg_path = g_strdup(p);
    g_clear_object(&sh->bg_pix);
    sh->bg_pix = gdk_pixbuf_new_from_file(p, NULL);
}

static void apply_settings(Shell *sh)
{
    sh->waves = cfg_bool(sh, "WAVES", TRUE);
    sh->particles = cfg_bool(sh, "PARTICLES", TRUE);
    sh->anim = cfg_bool(sh, "ANIM", TRUE);
    sh->clock24 = cfg_bool(sh, "CLOCK24", TRUE);
    sh->sounds = cfg_bool(sh, "UISOUNDS", FALSE);
    sh->theme_icons = !strcmp(cfg_get(sh, "ICONSET", "builtin"), "theme");
    sh->fps = CLAMP(atoi(cfg_get(sh, "FPS", "30")), 10, 60);
    g_free(sh->bgcolor);
    sh->bgcolor = g_strdup(cfg_get(sh, "COLOR", "auto"));
    g_hash_table_remove_all(sh->icons);
    load_bg(sh);
    sh->sysline_at = 0;
    const char *blank = cfg_get(sh, "BLANK", "default");
    if (!sh->last_blank) sh->last_blank = g_strdup("default");
    if (strcmp(blank, sh->last_blank) && sh->area && g_find_program_in_path("xset")) {
        char *cmd = NULL;
        if (!strcmp(blank, "off")) cmd = g_strdup("xset s off -dpms");
        else if (strcmp(blank, "default")) {
            int s = atoi(blank) * 60;
            cmd = g_strdup_printf("xset s %d %d +dpms dpms %d %d %d", s, s, s, s, s);
        }
        if (cmd) { spawn_shell_cmd(sh, cmd, FALSE, FALSE); g_free(cmd); }
        g_free(sh->last_blank);
        sh->last_blank = g_strdup(blank);
    }
    if (sh->cats[7].root && sh->area) {        /* friends reflects integration toggles */
        Menu *n = build_friends_root(sh);
        n->sel = MIN(sh->cats[7].root->sel, (int)n->items->len - 1);
        if (n->sel < 0) n->sel = 0;
        menu_unref(sh->cats[7].root);
        sh->cats[7].root = n;
    }
    if (sh->area) gtk_widget_queue_draw(sh->area);
}

/* ================================================================ drawing */

static void approach(Shell *sh, double *v, double target, double rate, double dt)
{
    if (!sh->anim) { *v = target; return; }
    *v += (target - *v) * (1 - exp(-rate * dt));
    if (fabs(*v - target) < 0.002) *v = target;
}

static void draw_glyph(cairo_t *cr, int idx, double cx, double cy, double S, double a)
{
    cairo_new_path(cr);
    cairo_save(cr);
    cairo_translate(cr, cx, cy);
    cairo_scale(cr, S, S);
    cairo_set_source_rgba(cr, 1, 1, 1, a);
    cairo_set_line_width(cr, 0.07);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    switch (idx) {
    case 0: person(cr, 0, 0, 1.0); break;
    case 1:
        for (int k = 0; k < 8; k++) {
            cairo_save(cr);
            cairo_rotate(cr, k * M_PI / 4);
            cairo_rectangle(cr, -0.055, -0.44, 0.11, 0.15);
            cairo_fill(cr);
            cairo_restore(cr);
        }
        cairo_set_line_width(cr, 0.12);
        cairo_arc(cr, 0, 0, 0.27, 0, 2 * M_PI);
        cairo_stroke(cr);
        cairo_arc(cr, 0, 0, 0.07, 0, 2 * M_PI);
        cairo_fill(cr);
        break;
    case 2:
        rrect(cr, -0.42, -0.3, 0.84, 0.6, 0.06);
        cairo_stroke(cr);
        cairo_arc(cr, -0.2, -0.1, 0.07, 0, 2 * M_PI);
        cairo_fill(cr);
        cairo_move_to(cr, -0.42, 0.3);
        cairo_line_to(cr, -0.1, 0.0); cairo_line_to(cr, 0.08, 0.17);
        cairo_line_to(cr, 0.2, 0.06); cairo_line_to(cr, 0.42, 0.3);
        cairo_stroke(cr);
        break;
    case 3:
        cairo_save(cr);
        cairo_translate(cr, -0.1, 0.28);
        cairo_scale(cr, 1.4, 1.0);
        cairo_arc(cr, 0, 0, 0.1, 0, 2 * M_PI);
        cairo_restore(cr);
        cairo_fill(cr);
        cairo_move_to(cr, 0.03, 0.27); cairo_line_to(cr, 0.03, -0.36);
        cairo_stroke(cr);
        cairo_move_to(cr, 0.03, -0.36);
        cairo_curve_to(cr, 0.3, -0.3, 0.32, -0.08, 0.2, 0.02);
        cairo_stroke(cr);
        break;
    case 4:
        rrect(cr, -0.42, -0.28, 0.84, 0.56, 0.07);
        cairo_stroke(cr);
        cairo_move_to(cr, -0.1, -0.14); cairo_line_to(cr, 0.17, 0); cairo_line_to(cr, -0.1, 0.14);
        cairo_close_path(cr);
        cairo_fill(cr);
        break;
    case 5:
        cairo_push_group(cr);
        cairo_set_source_rgba(cr, 1, 1, 1, 1);
        rrect(cr, -0.44, -0.22, 0.88, 0.4, 0.2);
        cairo_fill(cr);
        cairo_arc(cr, -0.31, 0.12, 0.17, 0, 2 * M_PI); cairo_fill(cr);
        cairo_arc(cr, 0.31, 0.12, 0.17, 0, 2 * M_PI); cairo_fill(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_DEST_OUT);
        cairo_rectangle(cr, -0.32, -0.1, 0.20, 0.06); cairo_fill(cr);
        cairo_rectangle(cr, -0.25, -0.17, 0.06, 0.20); cairo_fill(cr);
        cairo_arc(cr, 0.2, -0.05, 0.035, 0, 2 * M_PI); cairo_fill(cr);
        cairo_arc(cr, 0.3, -0.05, 0.035, 0, 2 * M_PI); cairo_fill(cr);
        cairo_pop_group_to_source(cr);
        cairo_paint_with_alpha(cr, a);
        break;
    case 6:
        cairo_arc(cr, 0, 0, 0.4, 0, 2 * M_PI); cairo_stroke(cr);
        cairo_move_to(cr, -0.4, 0); cairo_line_to(cr, 0.4, 0); cairo_stroke(cr);
        cairo_save(cr); cairo_scale(cr, 0.4, 1.0); cairo_arc(cr, 0, 0, 0.4, 0, 2 * M_PI); cairo_restore(cr); cairo_stroke(cr);
        cairo_move_to(cr, -0.34, -0.2); cairo_line_to(cr, 0.34, -0.2); cairo_stroke(cr);
        cairo_move_to(cr, -0.34, 0.2); cairo_line_to(cr, 0.34, 0.2); cairo_stroke(cr);
        break;
    case 7:
        cairo_set_source_rgba(cr, 1, 1, 1, a * 0.75);
        person(cr, 0.2, -0.02, 0.8);
        cairo_set_source_rgba(cr, 1, 1, 1, a);
        person(cr, -0.14, 0.0, 0.95);
        break;
    case 9:   /* folder */
        rrect(cr, -0.42, -0.18, 0.84, 0.52, 0.06); cairo_fill(cr);
        cairo_rectangle(cr, -0.42, -0.31, 0.36, 0.16); cairo_fill(cr);
        break;
    case 10:  /* speaker */
        cairo_move_to(cr, -0.42, -0.12); cairo_line_to(cr, -0.2, -0.12); cairo_line_to(cr, 0.05, -0.33);
        cairo_line_to(cr, 0.05, 0.33); cairo_line_to(cr, -0.2, 0.12); cairo_line_to(cr, -0.42, 0.12);
        cairo_close_path(cr); cairo_fill(cr);
        cairo_new_path(cr); cairo_arc(cr, 0.07, 0, 0.2, -0.9, 0.9); cairo_stroke(cr);
        cairo_new_path(cr); cairo_arc(cr, 0.07, 0, 0.37, -0.9, 0.9); cairo_stroke(cr);
        break;
    case 11:  /* monitor */
        rrect(cr, -0.44, -0.3, 0.88, 0.52, 0.05); cairo_stroke(cr);
        cairo_move_to(cr, 0, 0.22); cairo_line_to(cr, 0, 0.36); cairo_stroke(cr);
        cairo_move_to(cr, -0.2, 0.38); cairo_line_to(cr, 0.2, 0.38); cairo_stroke(cr);
        break;
    case 12:  /* clock */
        cairo_arc(cr, 0, 0, 0.38, 0, 2 * M_PI); cairo_stroke(cr);
        cairo_move_to(cr, 0, -0.24); cairo_line_to(cr, 0, 0); cairo_line_to(cr, 0.18, 0.09); cairo_stroke(cr);
        break;
    case 13:  /* lock */
        rrect(cr, -0.28, -0.04, 0.56, 0.42, 0.06); cairo_fill(cr);
        cairo_new_path(cr); cairo_arc(cr, 0, -0.06, 0.17, M_PI, 2 * M_PI); cairo_stroke(cr);
        break;
    case 14:  /* power */
        cairo_arc(cr, 0, 0.03, 0.31, -M_PI / 2 + 0.6, 3 * M_PI / 2 - 0.6); cairo_stroke(cr);
        cairo_move_to(cr, 0, -0.4); cairo_line_to(cr, 0, -0.02); cairo_stroke(cr);
        break;
    case 15:  /* info */
        cairo_arc(cr, 0, 0, 0.38, 0, 2 * M_PI); cairo_stroke(cr);
        cairo_arc(cr, 0, -0.18, 0.05, 0, 2 * M_PI); cairo_fill(cr);
        cairo_move_to(cr, 0, -0.05); cairo_line_to(cr, 0, 0.22); cairo_stroke(cr);
        break;
    case 16:  /* printer */
        rrect(cr, -0.42, -0.04, 0.84, 0.38, 0.05); cairo_stroke(cr);
        cairo_rectangle(cr, -0.24, -0.38, 0.48, 0.32); cairo_stroke(cr);
        cairo_rectangle(cr, -0.24, 0.13, 0.48, 0.25); cairo_stroke(cr);
        break;
    case 17:  /* play */
        cairo_move_to(cr, -0.2, -0.34); cairo_line_to(cr, 0.32, 0); cairo_line_to(cr, -0.2, 0.34);
        cairo_close_path(cr); cairo_fill(cr);
        break;
    case 18:  /* wifi / network */
        for (int k = 0; k < 3; k++) { cairo_new_path(cr); cairo_arc(cr, 0, 0.3, 0.2 + 0.17 * k, -2.3, -0.84); cairo_stroke(cr); }
        cairo_arc(cr, 0, 0.3, 0.05, 0, 2 * M_PI); cairo_fill(cr);
        break;
    case 19:  /* refresh / history */
        cairo_arc(cr, 0, 0, 0.34, 0.5, 2 * M_PI - 0.4); cairo_stroke(cr);
        cairo_move_to(cr, 0.34, -0.2); cairo_line_to(cr, 0.34, 0.06); cairo_line_to(cr, 0.1, -0.02); cairo_close_path(cr); cairo_fill(cr);
        break;
    default:
        cairo_arc(cr, 0, 0, 0.32, 0, 2 * M_PI); cairo_stroke(cr);
        cairo_arc(cr, 0, 0, 0.1, 0, 2 * M_PI); cairo_fill(cr);
    }
    cairo_restore(cr);
}

static GdkPixbuf *icon_pix(Shell *sh, const char *name, int size)
{
    if (!name || !*name) return NULL;
    char *key = g_strdup_printf("%s@%d", name, size);
    if (g_hash_table_contains(sh->icons, key)) {
        GdkPixbuf *p = g_hash_table_lookup(sh->icons, key);
        g_free(key);
        return p;
    }
    GdkPixbuf *p = NULL;
    if (g_path_is_absolute(name))
        p = gdk_pixbuf_new_from_file_at_size(name, size, size, NULL);
    else if (gtk_icon_theme_has_icon(gtk_icon_theme_get_default(), name))
        p = gtk_icon_theme_load_icon(gtk_icon_theme_get_default(), name, size, GTK_ICON_LOOKUP_FORCE_SIZE, NULL);
    g_hash_table_insert(sh->icons, key, p);
    return p;
}

/* Map freedesktop icon names to the drawn XMB glyphs (8 = no match). */
static int glyph_for_icon(const char *n)
{
    static const struct { const char *k; int g; } map[] = {
        { "folder-pictures", 2 }, { "folder-music", 3 }, { "folder-videos", 4 }, { "folder-games", 5 },
        { "document-open-recent", 19 }, { "view-refresh", 19 }, { "image-", 2 }, { "audio-volume", 10 }, { "audio-card", 10 },
        { "audio-x", 3 }, { "multimedia-audio", 3 }, { "video-display", 11 }, { "video-x", 4 }, { "multimedia-video", 4 },
        { "preferences-system-time", 12 }, { "system-time", 12 }, { "clock", 12 }, { "lock", 13 }, { "password", 13 },
        { "system-shutdown", 14 }, { "system-reboot", 14 }, { "system-suspend", 14 }, { "battery", 14 }, { "system-log-out", 14 },
        { "system-switch-user", 0 }, { "avatar", 0 }, { "system-users", 0 }, { "user-", 0 },
        { "dialog-information", 15 }, { "utilities-system-monitor", 15 }, { "computer", 15 },
        { "preferences-system-network", 18 }, { "network-", 18 }, { "web-browser", 6 }, { "network-workgroup", 6 },
        { "printer", 16 }, { "media-playback", 17 }, { "view-presentation", 17 },
        { "input-gaming", 5 }, { "applications-games", 5 }, { "steam", 5 }, { "retroarch", 5 }, { "discord", 7 },
        { "preferences-desktop-wallpaper", 2 }, { "preferences-desktop-theme", 1 }, { "preferences-desktop", 11 }, { "preferences-system", 1 },
        { "emblem-system", 1 }, { "applications-system", 1 }, { "folder", 9 }, { "drive-", 9 }, { NULL, 0 } };
    if (!n) return 8;
    for (int i = 0; map[i].k; i++) if (strstr(n, map[i].k)) return map[i].g;
    return 8;
}

static void draw_icon(Shell *sh, cairo_t *cr, const char *name, int glyph, double cx, double cy, double S, double a)
{
    GdkPixbuf *p = icon_pix(sh, name, MAX(16, (int)S));
    if (p) {
        gdk_cairo_set_source_pixbuf(cr, p, cx - gdk_pixbuf_get_width(p) / 2.0, cy - gdk_pixbuf_get_height(p) / 2.0);
        cairo_paint_with_alpha(cr, a);
    } else
        draw_glyph(cr, glyph, cx, cy, S, a);
}

static Menu *cur_menu(Shell *sh)
{
    return sh->stack->len ? g_ptr_array_index(sh->stack, sh->stack->len - 1) : sh->cats[sh->cat].root;
}

static void update_sysline(Shell *sh)
{
    if (now_ms() - sh->sysline_at < 30000 && sh->sysline) return;
    sh->sysline_at = now_ms();
    GString *s = g_string_new("");
    g_string_append_printf(s, "%s@%s", g_get_user_name(), g_get_host_name());
    GDir *d = g_dir_open("/sys/class/power_supply", 0, NULL);
    const char *n;
    while (d && (n = g_dir_read_name(d))) {
        if (!g_str_has_prefix(n, "BAT")) continue;
        char *p = g_strdup_printf("/sys/class/power_supply/%s/capacity", n), *c = NULL;
        if (g_file_get_contents(p, &c, NULL, NULL)) { g_string_append_printf(s, "   Battery %s%%", g_strstrip(c)); g_free(c); }
        g_free(p);
        break;
    }
    if (d) g_dir_close(d);
    g_free(sh->sysline);
    sh->sysline = g_string_free(s, FALSE);
}

static const char *item_value(Shell *sh, Item *it, char **tmp)
{
    *tmp = NULL;
    switch (it->act) {
    case A_TOGGLE: return cfg_bool(sh, it->cmd, !strcmp(it->value, "on")) ? "ON" : "OFF";
    case A_CHOICE: return cfg_get(sh, it->cmd, it->value);
    case A_SET: return !strcmp(cfg_get(sh, it->cmd, ""), it->value) ? "\xE2\x97\x8F" : "";
    default: return "";
    }
}

static void render(Shell *sh, cairo_t *cr, int w, int h)
{
    double s = fmin(w / 1920.0, h / 1080.0);
    if (s < 0.4) s = 0.4;
    Palette pal = xmb_palette(sh->bgcolor);
    RGB c = rgb_mix(pal.top, pal.bottom, 0.5);
    xmb_draw_background(cr, w, h, sh->t, pal, sh->bg_pix, sh->waves, sh->particles, sh->part, NPART);

    update_sysline(sh);
    xmb_draw_clock_panel(cr, w, h, sh->sysline, sh->clock24);

    /* ---- category bar: flat pale icons, selected one larger with its name below */
    double x0 = w * 0.295, bar_y = h * 0.269, spacing = 205 * s;
    double bar_a = 1 - 0.30 * sh->dim - (sh->stack->len ? 0.25 : 0);
    for (int i = 0; i < NCAT; i++) {
        double d = i - sh->cat_pos, sel = clamp01(1 - fabs(d));
        double x = x0 + d * spacing;
        double a = (0.50 + 0.50 * sel) * bar_a * clamp01((x - 0.01 * w) / (0.07 * w));
        double S = (86 + 42 * sel) * s;
        draw_icon(sh, cr, sh->theme_icons ? sh->cats[i].theme_icon : NULL, i, x, bar_y, S, a);
        text(cr, sh->cats[i].name, x, bar_y + 68 * s, 24 * s, sel * bar_a, 1, 0);
    }

    /* ---- vertical list. Anchors measured from the PS3 XMB (1080p): selected item at 46.8% of the
     * height, first item below +175, first item above -386 (above the category bar), 80 apart. */
    Menu *m = cur_menu(sh);
    double sel_y = h * 0.468;
    for (guint i = 0; i < m->items->len; i++) {
        Item *it = g_ptr_array_index(m->items, i);
        double d = (double)i - sh->item_pos;
        double off = d >= 0 ? (d <= 1 ? 175 * d : 175 + 80 * (d - 1))
                            : (d >= -1 ? 386 * d : -386 + 80 * (d + 1));
        double y = sel_y + off * s;
        if (y < -90 * s || y > h + 90 * s) continue;
        double sel = clamp01(1 - fabs(d));
        double a = clamp01((fabs(y - bar_y) - 78 * s) / (56 * s));      /* slip behind the category bar */
        a *= (0.58 + 0.42 * sel) * sh->list_a * (1 - 0.5 * sh->dim);
        if (a < 0.02) continue;
        if (!it->avail && it->act != A_NONE) a *= 0.5;
        double x = x0 + sh->list_dx, S = (50 + 78 * sel) * s, fs = (26 + 9 * sel) * s;
        int gl = glyph_for_icon(it->icon);
        gboolean use_theme = sh->theme_icons || it->act == A_APP || it->icon[0] == '/' || gl == 8;
        draw_icon(sh, cr, use_theme ? it->icon : NULL, gl, x, y, S, a);
        text(cr, it->label, x + 116 * s, y - (sel > 0.5 && *it->desc ? 2 : 0) * s, fs, a, 0, w * 0.52);
        if (sel > 0.5 && *it->desc)
            text(cr, it->desc, x + 116 * s, y + 31 * s, 21 * s, a * 0.85, 0, w * 0.5);
        char *tmp;
        const char *val = item_value(sh, it, &tmp);
        if (*val) text(cr, val, x0 + w * 0.46, y, 24 * s, a, 2, 0);
        if (!it->avail && it->act != A_NONE && sel > 0.5) text(cr, "Not available", x0 + w * 0.46, y, 20 * s, a, 2, 0);
    }

    /* ---- info panel */
    if (sh->info_a > 0.01 && m->items->len) {
        Item *it = g_ptr_array_index(m->items, CLAMP(m->sel, 0, (int)m->items->len - 1));
        double pw = 640 * s, ph = 150 * s, px = w - pw - 60 * s, py = h - ph - 110 * s;
        cairo_set_source_rgba(cr, 0, 0, 0, 0.35 * sh->info_a);
        rrect(cr, px, py, pw, ph, 14 * s);
        cairo_fill(cr);
        text(cr, it->label, px + 24 * s, py + 38 * s, 26 * s, sh->info_a, 0, pw - 48 * s);
        text(cr, *it->desc ? it->desc : "No additional information", px + 24 * s, py + 84 * s, 18 * s, sh->info_a * 0.85, 0, pw - 48 * s);
        char *crumb = g_strdup_printf("%s > %s", sh->cats[sh->cat].name, m->title);
        text(cr, crumb, px + 24 * s, py + 120 * s, 15 * s, sh->info_a * 0.6, 0, pw - 48 * s);
        g_free(crumb);
    }

    /* ---- overlay */
    if (sh->overlay) {
        cairo_set_source_rgba(cr, 0, 0, 0, 0.45);
        cairo_paint(cr);
        Menu *o = sh->overlay;
        double pw = 560 * s, rh = 64 * s, ph = (o->items->len + 1) * rh + 20 * s;
        double px = (w - pw) / 2, py = (h - ph) / 2;
        cairo_set_source_rgba(cr, c.r * 0.5, c.g * 0.5, c.b * 0.7, 0.92);
        rrect(cr, px, py, pw, ph, 18 * s);
        cairo_fill(cr);
        text(cr, o->title, px + pw / 2, py + rh * 0.7, 24 * s, 0.9, 1, pw - 40 * s);
        for (guint i = 0; i < o->items->len; i++) {
            Item *it = g_ptr_array_index(o->items, i);
            gboolean sel = (int)i == o->sel;
            double yy = py + rh * (i + 1.5) + 10 * s;
            if (sel) {
                cairo_set_source_rgba(cr, 1, 1, 1, 0.18);
                rrect(cr, px + 16 * s, yy - rh * 0.45, pw - 32 * s, rh * 0.9, 10 * s);
                cairo_fill(cr);
            }
            text(cr, it->label, px + 40 * s, yy, (sel ? 27 : 24) * s, sel ? 1 : 0.7, 0, pw - 80 * s);
        }
    }

    /* ---- footer */
    gboolean xbox = !strcmp(cfg_get(sh, "CTRL_LAYOUT", "playstation"), "xbox");
    const char *hint = xbox ? "A Select    B Back    Y Options    Menu Quick Menu    View Info"
                            : "Cross Select    Circle Back    Triangle Options    Start Quick Menu    Select Info";
    text(cr, hint, 70 * s, h - 44 * s, 17 * s, 0.55, 0, 0);
    if (sh->toast && now_ms() < sh->toast_until) {
        double a = clamp01((sh->toast_until - now_ms()) / 400.0);
        text(cr, sh->toast, w / 2.0, h - 100 * s, 24 * s, a, 1, w * 0.8);
    }
}

static gboolean on_draw(GtkWidget *wd, cairo_t *cr, gpointer data)
{
    render(data, cr, gtk_widget_get_allocated_width(wd), gtk_widget_get_allocated_height(wd));
    return FALSE;
}

static gboolean on_tick(GtkWidget *wd, GdkFrameClock *fc, gpointer data)
{
    (void)fc;
    Shell *sh = data;
    gint64 n = now_ms();
    double dt = sh->last_tick ? (n - sh->last_tick) / 1000.0 : 0.016;
    sh->last_tick = n;
    if (dt > 0.1) dt = 0.1;
    sh->t += dt;
    Menu *m = cur_menu(sh);
    double v0[6] = { sh->cat_pos, sh->item_pos, sh->list_a, sh->list_dx, sh->dim, sh->info_a };
    approach(sh, &sh->cat_pos, sh->cat, 12, dt);
    approach(sh, &sh->item_pos, m->sel, 14, dt);
    approach(sh, &sh->list_a, 1, 9, dt);
    approach(sh, &sh->list_dx, 0, 11, dt);
    approach(sh, &sh->dim, sh->overlay ? 1 : 0, 12, dt);
    approach(sh, &sh->info_a, sh->show_info ? 1 : 0, 12, dt);
    double v1[6] = { sh->cat_pos, sh->item_pos, sh->list_a, sh->list_dx, sh->dim, sh->info_a };
    sh->animating = memcmp(v0, v1, sizeof v0) != 0;
    if (sh->particles) xmb_particles_step(sh->part, NPART, dt);
    gboolean need = sh->animating || sh->waves || sh->particles || (sh->toast && n < sh->toast_until + 500);
    gint64 min_gap = sh->animating ? 14 : 1000 / sh->fps - 3;
    if (need && n - sh->last_draw >= min_gap) {
        sh->last_draw = n;
        gtk_widget_queue_draw(wd);
    }
    return G_SOURCE_CONTINUE;
}

/* ================================================================== input */

static void ui_sound(Shell *sh, const char *ev)
{
    if (!sh->sounds || now_ms() - sh->last_snd < 90 || !g_find_program_in_path("canberra-gtk-play")) return;
    sh->last_snd = now_ms();
    char *cmd = g_strdup_printf("canberra-gtk-play -i %s", ev);
    spawn_shell_cmd(sh, cmd, FALSE, FALSE);
    g_free(cmd);
}

static void list_changed(Shell *sh, double dx)
{
    sh->list_a = 0;
    sh->list_dx = dx;
    Menu *m = cur_menu(sh);
    sh->item_pos = m->sel;
}

static void move_cat(Shell *sh, int dir)
{
    int n = sh->cat + dir;
    if (n < 0 || n >= NCAT) return;
    sh->cat = n;
    sh->show_info = FALSE;
    list_changed(sh, dir * 70 * (gtk_widget_get_allocated_height(sh->area) / 1080.0));
    ui_sound(sh, "button-pressed");
}
static void move_item(Shell *sh, int dir)
{
    Menu *m = cur_menu(sh);
    int n = CLAMP(m->sel + dir, 0, (int)m->items->len - 1);
    if (n != m->sel) { m->sel = n; ui_sound(sh, "button-pressed"); }
}
static void pop_menu(Shell *sh)
{
    if (!sh->stack->len) return;
    menu_unref(g_ptr_array_steal_index(sh->stack, sh->stack->len - 1));
    list_changed(sh, -60 * (gtk_widget_get_allocated_height(sh->area) / 1080.0));
    ui_sound(sh, "menu-popup");
}
static void push_menu(Shell *sh, Item *it)
{
    Menu *m = it->child ? menu_ref(it->child) : (it->build ? it->build(sh, it) : NULL);
    if (!m) return;
    m->sel = 0;
    m->src = it;
    g_ptr_array_add(sh->stack, m);
    list_changed(sh, 60 * (gtk_widget_get_allocated_height(sh->area) / 1080.0));
    ui_sound(sh, "menu-popup");
}

static void close_overlay(Shell *sh)
{
    if (sh->overlay) { menu_unref(sh->overlay); sh->overlay = NULL; }
}

static void activate_item(Shell *sh, Item *it);

static void f_run_pending(Shell *sh, Item *it)
{
    (void)it;
    if (sh->pending_cmd) spawn_shell_cmd(sh, sh->pending_cmd, FALSE, FALSE);
    g_clear_pointer(&sh->pending_cmd, g_free);
}
static void f_noop(Shell *sh, Item *it) { (void)sh; (void)it; }
static void f_opt_select(Shell *sh, Item *it) { (void)it; if (sh->opt_item) activate_item(sh, sh->opt_item); }
static void f_opt_info(Shell *sh, Item *it) { (void)it; sh->show_info = TRUE; }
static void f_opt_refresh(Shell *sh, Item *it)
{
    (void)it;
    g_hash_table_remove_all(sh->cache);
    if (sh->stack->len) {
        Menu *top = g_ptr_array_index(sh->stack, sh->stack->len - 1);
        Item *src = top->src;
        if (src && src->build) {
            Menu *n = src->build(sh, src);
            n->sel = MIN(top->sel, (int)n->items->len - 1);
            n->src = src;
            menu_unref(top);
            g_ptr_array_index(sh->stack, sh->stack->len - 1) = n;
        }
    }
    toast(sh, "Refreshed");
}
static void f_quit(Shell *sh, Item *it) { (void)it; g_application_quit(sh->app); }

static void open_overlay(Shell *sh, Menu *o) { close_overlay(sh); sh->overlay = o; }

static void open_confirm(Shell *sh, const char *label, const char *cmd)
{
    g_free(sh->pending_cmd);
    sh->pending_cmd = g_strdup(cmd);
    char *t = g_strdup_printf("%s?", label);
    Menu *o = menu_new(t);
    g_free(t);
    m_func(o, "No", NULL, "", f_noop, NULL);
    m_func(o, "Yes", NULL, "", f_run_pending, NULL);
    open_overlay(sh, o);
}

static void open_options(Shell *sh)
{
    Menu *m = cur_menu(sh);
    if (!m->items->len) return;
    sh->opt_item = g_ptr_array_index(m->items, m->sel);
    Menu *o = menu_new(sh->opt_item->label);
    m_func(o, "Select", NULL, "", f_opt_select, NULL);
    m_func(o, "Information", NULL, "", f_opt_info, NULL);
    m_func(o, "Refresh", NULL, "", f_opt_refresh, NULL);
    open_overlay(sh, o);
}

static void open_quick_menu(Shell *sh)
{
    Menu *o = menu_new("Quick Menu");
    m_func(o, "Resume", NULL, "", f_noop, NULL);
    Item *x = m_cmd(o, "Restart System", NULL, "", "systemctl reboot", F_CONFIRM);
    (void)x;
    m_cmd(o, "Turn Off System", NULL, "", "systemctl poweroff", F_CONFIRM);
    m_func(o, "Log Out", NULL, "", f_quit, NULL);
    open_overlay(sh, o);
}

static void activate_item(Shell *sh, Item *it)
{
    switch (it->act) {
    case A_NONE: break;
    case A_APP: launch_app_entry(sh, it->app, it->flags & F_RECENT); break;
    case A_CMD:
        if (!it->avail) { toast(sh, "%s is not available - required program not installed", it->label); break; }
        if (it->flags & F_CONFIRM) { char *c = pick_cmd(it->cmd); open_confirm(sh, it->label, c); g_free(c); }
        else do_command(sh, it);
        break;
    case A_SUB: push_menu(sh, it); break;
    case A_TOGGLE: {
        gboolean cur = cfg_bool(sh, it->cmd, !strcmp(it->value, "on"));
        cfg_set(sh, it->cmd, cur ? "off" : "on");
        break;
    }
    case A_CHOICE: {
        char **ch = g_strsplit(it->choices, "|", -1);
        const char *cur = cfg_get(sh, it->cmd, it->value);
        int idx = 0, n = g_strv_length(ch);
        for (int i = 0; i < n; i++) if (!strcmp(ch[i], cur)) idx = i;
        cfg_set(sh, it->cmd, ch[(idx + 1) % n]);
        g_strfreev(ch);
        break;
    }
    case A_SET: cfg_set(sh, it->cmd, it->value); break;
    case A_FUNC: if (it->func) it->func(sh, it); break;
    case A_QUIT: g_application_quit(sh->app); break;
    }
}

static gboolean handle_key(Shell *sh, guint key)
{
    gint64 n = now_ms();
    gboolean nav = key == GDK_KEY_Up || key == GDK_KEY_Down || key == GDK_KEY_Left || key == GDK_KEY_Right;
    if (nav && n - sh->last_key < 40) return TRUE;   /* tame key repeat */
    if (nav) sh->last_key = n;
    if (sh->overlay) {
        Menu *o = sh->overlay;
        switch (key) {
        case GDK_KEY_Up: if (o->sel > 0) o->sel--; break;
        case GDK_KEY_Down: if (o->sel < (int)o->items->len - 1) o->sel++; break;
        case GDK_KEY_Return: case GDK_KEY_KP_Enter: {
            Item *it = g_ptr_array_index(o->items, o->sel);
            menu_ref(o);
            sh->overlay = NULL;      /* actions may open a new overlay */
            activate_item(sh, it);
            menu_unref(o);
            break;
        }
        case GDK_KEY_Escape: case GDK_KEY_BackSpace: case GDK_KEY_F5: case GDK_KEY_space: close_overlay(sh); break;
        }
        return TRUE;
    }
    Menu *m = cur_menu(sh);
    switch (key) {
    case GDK_KEY_Left: if (sh->stack->len) pop_menu(sh); else move_cat(sh, -1); break;
    case GDK_KEY_Right: if (!sh->stack->len) move_cat(sh, 1); break;
    case GDK_KEY_Tab: case GDK_KEY_ISO_Left_Tab: if (!sh->stack->len) move_cat(sh, -1); break;
    case GDK_KEY_F1: if (!sh->stack->len) move_cat(sh, 1); break;
    case GDK_KEY_Up: move_item(sh, -1); break;
    case GDK_KEY_Down: move_item(sh, 1); break;
    case GDK_KEY_Page_Up: move_item(sh, -5); break;
    case GDK_KEY_Page_Down: move_item(sh, 5); break;
    case GDK_KEY_Home: m->sel = 0; break;
    case GDK_KEY_End: m->sel = MAX(0, (int)m->items->len - 1); break;
    case GDK_KEY_Return: case GDK_KEY_KP_Enter:
        if (m->items->len) activate_item(sh, g_ptr_array_index(m->items, m->sel));
        break;
    case GDK_KEY_Escape:
        if (sh->stack->len) pop_menu(sh); else open_quick_menu(sh);
        break;
    case GDK_KEY_BackSpace: sh->opt_item = NULL; f_opt_refresh(sh, NULL); break;
    case GDK_KEY_space: open_options(sh); break;
    case GDK_KEY_F5: open_quick_menu(sh); break;
    case GDK_KEY_F4: sh->show_info = !sh->show_info; break;
    case GDK_KEY_q: g_application_quit(sh->app); break;
    default: return FALSE;
    }
    if (key != GDK_KEY_F4) sh->show_info = FALSE;
    gtk_widget_queue_draw(sh->area);
    return TRUE;
}

static gboolean on_key(GtkWidget *w, GdkEventKey *e, gpointer data)
{
    (void)w;
    return handle_key(data, e->keyval);
}

/* ============================================================ test harness */

static void snapshot(Shell *sh, const char *path)
{
    int w = gtk_widget_get_allocated_width(sh->area), h = gtk_widget_get_allocated_height(sh->area);
    cairo_surface_t *sf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    cairo_t *cr = cairo_create(sf);
    render(sh, cr, w, h);
    cairo_destroy(cr);
    cairo_surface_write_to_png(sf, path);
    cairo_surface_destroy(sf);
}

static gboolean run_test_step(gpointer data)
{
    Shell *sh = data;
    const char *st = sh->test_steps[sh->test_i++];
    if (!st) { g_application_quit(sh->app); return G_SOURCE_REMOVE; }
    static const struct { const char *n; guint k; } keys[] = {
        { "left", GDK_KEY_Left }, { "right", GDK_KEY_Right }, { "up", GDK_KEY_Up }, { "down", GDK_KEY_Down },
        { "enter", GDK_KEY_Return }, { "esc", GDK_KEY_Escape }, { "space", GDK_KEY_space },
        { "f4", GDK_KEY_F4 }, { "f5", GDK_KEY_F5 }, { "backspace", GDK_KEY_BackSpace }, { NULL, 0 } };
    gboolean found = FALSE;
    for (int i = 0; keys[i].n; i++)
        if (!strcmp(st, keys[i].n)) { handle_key(sh, keys[i].k); found = TRUE; }
    if (!found) {
        if (g_str_has_prefix(st, "snap:")) snapshot(sh, st + 5);
        else if (!strcmp(st, "dump")) {
            Menu *m = cur_menu(sh);
            Item *it = m->items->len ? g_ptr_array_index(m->items, m->sel) : NULL;
            g_print("cat=%s menu=%s depth=%u sel=%d item=%s overlay=%s\n", sh->cats[sh->cat].name, m->title,
                sh->stack->len, m->sel, it ? it->label : "-", sh->overlay ? sh->overlay->title : "-");
        } else if (g_str_has_prefix(st, "cfg:")) {
            char **kv = g_strsplit(st + 4, "=", 2);
            if (kv[0] && kv[1]) cfg_set(sh, kv[0], kv[1]);
            g_strfreev(kv);
        }
    }
    g_timeout_add(sh->test_steps[sh->test_i] && !strcmp(sh->test_steps[sh->test_i], "dump") ? 50 : 350, run_test_step, sh);
    return G_SOURCE_REMOVE;
}

/* ================================================================== main */

static void activate(GApplication *app, gpointer data)
{
    Shell *sh = data;
    sh->app = app;
    sh->win = gtk_application_window_new(GTK_APPLICATION(app));
    gtk_window_set_title(GTK_WINDOW(sh->win), "SXMBU");
    gtk_window_set_default_size(GTK_WINDOW(sh->win), 1280, 720);
    if (!g_getenv("SGBU_XMB_WINDOWED")) gtk_window_fullscreen(GTK_WINDOW(sh->win));
    sh->area = gtk_drawing_area_new();
    gtk_container_add(GTK_CONTAINER(sh->win), sh->area);
    g_signal_connect(sh->area, "draw", G_CALLBACK(on_draw), sh);
    g_signal_connect(sh->win, "key-press-event", G_CALLBACK(on_key), sh);
    gtk_widget_add_tick_callback(sh->area, on_tick, sh, NULL);
    gtk_widget_show_all(sh->win);
    GdkWindow *gw = gtk_widget_get_window(sh->win);
    if (gw && !g_getenv("SGBU_XMB_WINDOWED"))
        gdk_window_set_cursor(gw, gdk_cursor_new_for_display(gdk_display_get_default(), GDK_BLANK_CURSOR));
    apply_settings(sh);

    const char *dc = cfg_get(sh, "DEFCAT", "Game");
    for (int i = 0; i < NCAT; i++) if (!strcmp(sh->cats[i].name, dc)) sh->cat = i;
    sh->cat_pos = sh->cat;
    sh->list_a = 0;

    if (!sh->test_steps) {
        const char *sb = cfg_get(sh, "STEAM_STARTUP", "manual");
        if (strcmp(sb, "manual") && find_steam() && !proc_running("steam")) steam_launch(sh, sb, NULL);
        if (cfg_bool(sh, "INTEG_AUTO", FALSE) && cfg_bool(sh, "INTEG_STEAM", FALSE)) {
            Item tmp = { 0 };
            tmp.label = "Steam Friends"; tmp.barg = "steam";
            Menu *pre = build_friend_service(sh, &tmp);   /* warms the cache; job keeps its own ref */
            menu_unref(pre);
        }
    } else
        g_timeout_add(500, run_test_step, sh);
}

int main(int argc, char **argv)
{
    setlocale(LC_ALL, "");
    g_setenv("XDG_CURRENT_DESKTOP", "SXMBU", FALSE);   /* OnlyShowIn/NotShowIn: behave like a generic desktop */
    g_set_prgname("sxmbu-xmb");                       /* WM_CLASS = sxmbu-xmb / Sxmbu-xmb */
    Shell *sh = g_new0(Shell, 1);
    G = sh;
    sh->apps = g_ptr_array_new_with_free_func(app_entry_free);
    sh->appcats = g_ptr_array_new_with_free_func(category_free);
    sh->stack = g_ptr_array_new();
    sh->cfg = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    sh->icons = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, icon_free);
    sh->cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, cache_entry_free);
    sh->cfg_dir = g_build_filename(g_get_user_config_dir(), "sgbu", NULL);
    sh->cfg_path = g_build_filename(sh->cfg_dir, "xmb.conf", NULL);
    cfg_load(sh);
    xmb_particles_init(sh->part, NPART);
    /* optional: --test "right down snap:/tmp/a.png dump"  (headless regression driver) */
    int gtk_argc = 1;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--test") && i + 1 < argc) { sh->test_steps = g_strsplit(argv[++i], " ", -1); g_setenv("SGBU_XMB_WINDOWED", "1", TRUE); }
    }
    if (!load_applications_menu(sh))
        g_ptr_array_add(sh->appcats, category_new("All Applications", "applications-other"));
    build_roots(sh);
    apply_settings(sh);
    GtkApplication *app = gtk_application_new("org.sgbu.XMBShell", (GApplicationFlags)0);
    g_signal_connect(app, "activate", G_CALLBACK(activate), sh);
    int status = g_application_run(G_APPLICATION(app), gtk_argc, argv);
    g_object_unref(app);
    return status;
}
