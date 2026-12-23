/*
 * sgbu-greeter - PS3 style "select a user" login screen for SXMBU (GTK3 + Cairo).
 *
 * It never touches PAM or passwords on disk: it only talks to sgbu-dm over the
 * inherited socket (fd in $SGBU_FD) and runs as an unprivileged user.
 *
 *   --preview          run standalone with fake users (password: sgbu)
 *   --test "steps"     scripted run for regression tests (see run_step)
 *
 * Keys (the gamepad mapper emits these): arrows, Enter=Cross, Esc=Circle,
 * Space=Triangle (options), Backspace=Square (delete), F1=R1 (on-screen
 * keyboard), F5=Start (OK / power menu).
 */
#include "xmb-draw.h"
#include <glib-unix.h>
#include <unistd.h>
#include <errno.h>

#define NPART 60

typedef struct { char *name, *disp; GdkPixbuf *pix; } User;
typedef struct { char *key, *name; } Sess;
typedef enum { ST_USERS, ST_PASS, ST_BUSY, ST_LAUNCH } State;
typedef struct { char *label; int id; } OItem;
enum { O_SESSION, O_REBOOT, O_POWEROFF, O_SUSPEND, O_CANCEL, O_YES, O_NO, O_SESS0 = 100 };

static struct {
    GtkWidget *win, *area;
    int fd;
    GString *rx;
    gboolean got_done, preview;
    GPtrArray *users, *sess;
    int sel, sess_i;
    double pos, pass_a, launch_a, shake, ov_a;
    char *last;
    GHashTable *user_sess;   /* user name -> last session key */
    gboolean can_off, can_reboot, can_suspend;
    State st;
    GString *pw;
    char *msg;
    gint64 msg_until, last_tick, last_draw, last_key;
    double t;
    gboolean osk, shift;
    int osk_r, osk_c;
    GPtrArray *ov;           /* OItem*, NULL when closed */
    int ov_sel, ov_pending;
    Particle part[NPART];
    char *color;
    gboolean waves, particles;
    int fps;
    GdkPixbuf *bg, *logo;
    char **steps;
    int step_i;
} G;

/* ---------------------------------------------------------------- ipc */

static void ipc_write(const char *s, gsize n)
{
    if (G.preview || G.fd < 0) return;
    while (n) {
        ssize_t w = write(G.fd, s, n);
        if (w < 0) { if (errno == EINTR) continue; return; }
        s += w; n -= w;
    }
}

static void user_free(gpointer p) { User *u = p; g_free(u->name); g_free(u->disp); if (u->pix) g_object_unref(u->pix); g_free(u); }
static void sess_free(gpointer p) { Sess *s = p; g_free(s->key); g_free(s->name); g_free(s); }

static GdkPixbuf *load_avatar(const guchar *data, gsize len)
{
    GdkPixbufLoader *l = gdk_pixbuf_loader_new();
    GdkPixbuf *res = NULL;
    if (gdk_pixbuf_loader_write(l, data, len, NULL) && gdk_pixbuf_loader_close(l, NULL)) {
        GdkPixbuf *p = gdk_pixbuf_loader_get_pixbuf(l);
        if (p) {
            int w = gdk_pixbuf_get_width(p), h = gdk_pixbuf_get_height(p), m = MIN(w, h);
            GdkPixbuf *sq = gdk_pixbuf_new_subpixbuf(p, (w - m) / 2, (h - m) / 2, m, m);
            res = gdk_pixbuf_scale_simple(sq, 256, 256, GDK_INTERP_BILINEAR);
            g_object_unref(sq);
        }
    }
    g_object_unref(l);
    return res;
}

static void handle_reply(const char *line);

/* consume complete messages from rx; returns when more bytes are needed */
static void parse_rx(void)
{
    for (;;) {
        char *nl = memchr(G.rx->str, '\n', G.rx->len);
        if (!nl) return;
        gsize ll = nl - G.rx->str;
        char *line = g_strndup(G.rx->str, ll);
        gsize consume = ll + 1;
        if (g_str_has_prefix(line, "USER ")) {
            char **f = g_strsplit(line + 5, "\t", 3);
            gsize len = f[0] && f[1] && f[2] ? g_ascii_strtoull(f[2], NULL, 10) : 0;
            if (G.rx->len < consume + len) { g_strfreev(f); g_free(line); return; }
            if (f[0] && f[1]) {
                User *u = g_new0(User, 1);
                u->name = g_strdup(f[0]);
                u->disp = g_strdup(f[1]);
                if (len) u->pix = load_avatar((guchar *)G.rx->str + consume, len);
                g_ptr_array_add(G.users, u);
            }
            consume += len;
            g_strfreev(f);
        } else if (g_str_has_prefix(line, "SESSION ")) {
            char **f = g_strsplit(line + 8, "\t", 2);
            if (f[0] && f[1]) { Sess *s = g_new0(Sess, 1); s->key = g_strdup(f[0]); s->name = g_strdup(f[1]); g_ptr_array_add(G.sess, s); }
            g_strfreev(f);
        } else if (g_str_has_prefix(line, "USERSESSION ")) {
            char **f = g_strsplit(line + 12, "\t", 2);
            if (f[0] && f[1]) g_hash_table_replace(G.user_sess, g_strdup(f[0]), g_strdup(f[1]));
            g_strfreev(f);
        } else if (g_str_has_prefix(line, "LAST ")) {
            g_free(G.last); G.last = g_strdup(line + 5);
        } else if (g_str_has_prefix(line, "CAN ")) {
            int a = 0, b = 0, c = 0;
            sscanf(line + 4, "%d %d %d", &a, &b, &c);
            G.can_off = a; G.can_reboot = b; G.can_suspend = c;
        } else if (!strcmp(line, "DONE")) {
            G.got_done = TRUE;
        } else if (!strcmp(line, "OK") || g_str_has_prefix(line, "FAIL")) {
            handle_reply(line);
        }
        g_string_erase(G.rx, 0, consume);
        g_free(line);
    }
}

static gboolean fd_ready(gint fd, GIOCondition cond, gpointer d)
{
    (void)d; (void)cond;
    char buf[8192];
    ssize_t n = read(fd, buf, sizeof buf);
    if (n <= 0) { if (n < 0 && errno == EINTR) return G_SOURCE_CONTINUE; gtk_main_quit(); return G_SOURCE_REMOVE; }
    g_string_append_len(G.rx, buf, n);
    parse_rx();
    gtk_widget_queue_draw(G.area);
    return G_SOURCE_CONTINUE;
}

static void set_msg(const char *m)
{
    g_free(G.msg);
    G.msg = g_strdup(m);
    G.msg_until = g_get_monotonic_time() / 1000 + 6000;
}

static const char *cur_session_key(void) { return ((Sess *)G.sess->pdata[G.sess_i])->key; }

static gboolean preview_reply(gpointer d)
{
    char *pw = d;
    handle_reply(!strcmp(pw, "sgbu") ? "OK" : "FAIL Incorrect password");
    g_free(pw);
    return G_SOURCE_REMOVE;
}

static gboolean preview_quit(gpointer d) { (void)d; gtk_main_quit(); return G_SOURCE_REMOVE; }

static void submit_password(void)
{
    User *u = G.users->pdata[G.sel];
    G.st = ST_BUSY;
    char *hdr = g_strdup_printf("AUTH %s %s %lu\n", u->name, cur_session_key(), (unsigned long)G.pw->len);
    if (G.preview) {
        g_timeout_add(400, preview_reply, g_strdup(G.pw->str));
    } else {
        ipc_write(hdr, strlen(hdr));
        ipc_write(G.pw->str, G.pw->len);
    }
    g_free(hdr);
    memset(G.pw->str, 0, G.pw->allocated_len);
    g_string_truncate(G.pw, 0);
}

static void handle_reply(const char *line)
{
    if (G.st != ST_BUSY) return;
    if (!strcmp(line, "OK")) {
        G.st = ST_LAUNCH;
        if (G.preview) {
            User *u = G.users->pdata[G.sel];
            g_print("LOGIN %s %s\n", u->name, cur_session_key());
            g_timeout_add(1500, preview_quit, NULL);
        }
    } else {
        G.st = ST_PASS;
        set_msg(line[4] ? line + 5 : "Login failed");
        G.shake = 1;
    }
}

/* ------------------------------------------------------------- overlay */

static void ov_add(const char *label, int id)
{
    OItem *o = g_new0(OItem, 1);
    o->label = g_strdup(label);
    o->id = id;
    g_ptr_array_add(G.ov, o);
}
static void ov_free(gpointer p) { OItem *o = p; g_free(o->label); g_free(o); }

static void ov_open_main(void)
{
    if (G.ov) g_ptr_array_free(G.ov, TRUE);
    G.ov = g_ptr_array_new_with_free_func(ov_free);
    char *s = g_strdup_printf("Desktop / Session: %s", ((Sess *)G.sess->pdata[G.sess_i])->name);
    ov_add(s, O_SESSION);
    g_free(s);
    if (G.can_reboot) ov_add("Restart System", O_REBOOT);
    if (G.can_off) ov_add("Turn Off System", O_POWEROFF);
    if (G.can_suspend) ov_add("Suspend", O_SUSPEND);
    ov_add("Cancel", O_CANCEL);
    G.ov_sel = 0;
    G.ov_pending = -1;
}
static void ov_close(void) { if (G.ov) g_ptr_array_free(G.ov, TRUE); G.ov = NULL; }

static void do_power(int id)
{
    const char *w = id == O_REBOOT ? "reboot" : id == O_POWEROFF ? "poweroff" : "suspend";
    char *m = g_strdup_printf("POWER %s\n", w);
    if (G.preview) g_print("POWER %s\n", w);
    ipc_write(m, strlen(m));
    g_free(m);
}

static void ov_activate(void)
{
    OItem *o = G.ov->pdata[G.ov_sel];
    switch (o->id) {
    case O_SESSION: {                       /* open the list of desktops / window managers */
        g_ptr_array_free(G.ov, TRUE);
        G.ov = g_ptr_array_new_with_free_func(ov_free);
        for (guint i = 0; i < G.sess->len; i++) {
            Sess *se = G.sess->pdata[i];
            char *l = g_strdup_printf("%s%s", (int)i == G.sess_i ? "\xE2\x97\x8F  " : "    ", se->name);
            ov_add(l, O_SESS0 + i);
            g_free(l);
        }
        G.ov_sel = G.sess_i;
        G.ov_pending = -1;
        return;
    }
    case O_REBOOT: case O_POWEROFF: case O_SUSPEND: {
        int id = o->id;
        char *q = g_strdup_printf("%s?", o->label);
        g_ptr_array_free(G.ov, TRUE);
        G.ov = g_ptr_array_new_with_free_func(ov_free);
        ov_add("No", O_NO);
        ov_add("Yes", O_YES);
        G.ov_pending = id;
        G.ov_sel = 0;
        g_free(q);
        return;
    }
    case O_YES: { int id = G.ov_pending; ov_close(); do_power(id); return; }
    default:
        if (o->id >= O_SESS0 && o->id - O_SESS0 < (int)G.sess->len) {
            G.sess_i = o->id - O_SESS0;
            ov_open_main();
            return;
        }
        ov_close();
    }
}

/* ------------------------------------------------------------- on-screen kb */

static const char *OSK_ROWS[4] = { "1234567890", "qwertyuiop", "asdfghjkl@", "zxcvbnm.,_" };
static const char *OSK_SHIFT0 = "!@#$%^&*()";
#define OSK_SPECIAL 5
static const char *OSK_SPECIAL_LABELS[OSK_SPECIAL] = { "Shift", "Space", "Delete", "OK", "Hide" };

static char osk_char(int r, int c)
{
    char ch = OSK_ROWS[r][c];
    if (!G.shift) return ch;
    if (r == 0) return OSK_SHIFT0[c];
    return g_ascii_toupper(ch);
}

static void pw_backspace(void) { if (G.pw->len) g_string_truncate(G.pw, G.pw->len - 1); }

static void osk_press(void)
{
    if (G.osk_r < 4) { g_string_append_c(G.pw, osk_char(G.osk_r, G.osk_c)); return; }
    switch (G.osk_c) {
    case 0: G.shift = !G.shift; break;
    case 1: g_string_append_c(G.pw, ' '); break;
    case 2: pw_backspace(); break;
    case 3: submit_password(); break;
    case 4: G.osk = FALSE; break;
    }
}

/* --------------------------------------------------------------- drawing */

static void draw_avatar(cairo_t *cr, User *u, double cx, double cy, double size, double a, double sel)
{
    double r = size * 0.18;
    if (sel > 0.05) {
        cairo_pattern_t *rg = cairo_pattern_create_radial(cx, cy, size * 0.3, cx, cy, size * 0.95);
        cairo_pattern_add_color_stop_rgba(rg, 0, 1, 1, 1, 0.30 * sel * a);
        cairo_pattern_add_color_stop_rgba(rg, 1, 1, 1, 1, 0);
        cairo_set_source(cr, rg);
        cairo_arc(cr, cx, cy, size * 0.95, 0, 2 * M_PI);
        cairo_fill(cr);
        cairo_pattern_destroy(rg);
    }
    cairo_save(cr);
    rrect(cr, cx - size / 2, cy - size / 2, size, size, r);
    cairo_clip(cr);
    if (u->pix) {
        double sc = size / gdk_pixbuf_get_width(u->pix);
        cairo_translate(cr, cx - size / 2, cy - size / 2);
        cairo_scale(cr, sc, sc);
        gdk_cairo_set_source_pixbuf(cr, u->pix, 0, 0);
        cairo_paint_with_alpha(cr, a);
    } else {
        guint hsh = g_str_hash(u->name);
        double hue = (hsh % 360) / 360.0;
        cairo_set_source_rgba(cr, 0.25 + 0.25 * sin(hue * 6.28), 0.35 + 0.25 * sin(hue * 6.28 + 2.1), 0.55 + 0.25 * sin(hue * 6.28 + 4.2), 0.55 * a);
        cairo_paint(cr);
    }
    cairo_restore(cr);
    if (!u->pix) {
        cairo_new_path(cr);
        cairo_save(cr);
        cairo_translate(cr, cx, cy + size * 0.03);
        cairo_scale(cr, size * 0.62, size * 0.62);
        cairo_set_source_rgba(cr, 1, 1, 1, 0.9 * a);
        person(cr, 0, 0, 1.0);
        cairo_restore(cr);
    }
    rrect(cr, cx - size / 2, cy - size / 2, size, size, r);
    cairo_set_source_rgba(cr, 1, 1, 1, (0.3 + 0.4 * sel) * a);
    cairo_set_line_width(cr, 2);
    cairo_stroke(cr);
}

static void render(cairo_t *cr, int w, int h)
{
    double s = fmin(w / 1920.0, h / 1080.0);
    if (s < 0.4) s = 0.4;
    Palette pal = xmb_palette(G.color);
    RGB c = rgb_mix(pal.top, pal.bottom, 0.5);
    xmb_draw_background(cr, w, h, G.t, pal, G.bg, G.waves, G.particles, G.part, NPART);

    /* header: logo / title left, clock right */
    if (G.logo) {
        double lh = 64 * s, sc = lh / gdk_pixbuf_get_height(G.logo);
        cairo_save(cr);
        cairo_translate(cr, 70 * s, 50 * s);
        cairo_scale(cr, sc, sc);
        gdk_cairo_set_source_pixbuf(cr, G.logo, 0, 0);
        cairo_paint_with_alpha(cr, 0.9);
        cairo_restore(cr);
    } else
        text(cr, "SXMBU", 70 * s, 82 * s, 40 * s, 0.95, 0, 0);
    xmb_draw_clock_panel(cr, w, h, "", TRUE);

    double list_a = 1 - G.pass_a;
    text(cr, "Select a user", w / 2.0, h * 0.2, 38 * s, list_a, 1, 0);

    /* user row */
    double spacing = 250 * s, cy = h * 0.47;
    for (guint i = 0; i < G.users->len; i++) {
        User *u = G.users->pdata[i];
        double d = i - G.pos, sel = clamp01(1 - fabs(d));
        double x = w / 2.0 + d * spacing + CLAMP(d, -1, 1) * 50 * s;
        double size = (112 + 76 * sel) * s;
        double a = (0.5 + 0.5 * sel) * (G.st == ST_USERS || G.st == ST_PASS || G.st == ST_BUSY ? 1 : 1);
        if ((int)i != G.sel) a *= list_a;
        if (G.st != ST_USERS && (int)i == G.sel) {
            /* selected user glides into the password panel */
        } else {
            draw_avatar(cr, u, x, cy, size, a, sel);
            text(cr, u->disp, x, cy + size / 2 + 44 * s, (22 + 14 * sel) * s, a, 1, spacing * 0.95);
        }
    }
    if (G.st == ST_USERS && G.users->len) {
        char *l = g_strdup_printf("Session: %s", ((Sess *)G.sess->pdata[G.sess_i])->name);
        text(cr, l, w / 2.0, cy + 205 * s, 20 * s, 0.7, 1, 0);
        g_free(l);
        if (G.users->len == 0) text(cr, "No users found", w / 2.0, cy, 30 * s, 1, 1, 0);
    }
    if (!G.users->len) text(cr, "No login users found", w / 2.0, cy, 30 * s, 1, 1, 0);

    /* password panel */
    if (G.pass_a > 0.01 && G.users->len) {
        User *u = G.users->pdata[G.sel];
        double pa = G.pass_a, pw = 860 * s, ph = 280 * s, px = w / 2.0 - pw / 2, py = h * 0.47 - ph / 2;
        double shx = sin(G.t * 45) * 14 * s * G.shake;
        px += shx;
        cairo_set_source_rgba(cr, c.r * 0.45, c.g * 0.45, c.b * 0.7, 0.72 * pa);
        rrect(cr, px, py, pw, ph, 22 * s);
        cairo_fill(cr);
        draw_avatar(cr, u, px + 140 * s, py + ph / 2 - 10 * s, 150 * s, pa, 1);
        text(cr, u->disp, px + 140 * s, py + ph - 38 * s, 22 * s, pa, 1, 220 * s);
        double fx = px + 280 * s, fw = pw - 330 * s;
        text(cr, "Password", fx, py + 62 * s, 22 * s, pa * 0.85, 0, 0);
        cairo_set_source_rgba(cr, 0, 0, 0, 0.35 * pa);
        rrect(cr, fx, py + 92 * s, fw, 62 * s, 12 * s);
        cairo_fill(cr);
        rrect(cr, fx, py + 92 * s, fw, 62 * s, 12 * s);
        cairo_set_source_rgba(cr, 1, 1, 1, 0.45 * pa);
        cairo_set_line_width(cr, 1.5);
        cairo_stroke(cr);
        gsize dots = MIN(G.pw->len, 28);
        for (gsize i = 0; i < dots; i++) {
            cairo_set_source_rgba(cr, 1, 1, 1, pa);
            cairo_arc(cr, fx + 28 * s + i * 22 * s, py + 123 * s, 6 * s, 0, 2 * M_PI);
            cairo_fill(cr);
        }
        if (G.st == ST_PASS && ((int)(G.t * 2) % 2 == 0)) {
            cairo_set_source_rgba(cr, 1, 1, 1, pa);
            cairo_rectangle(cr, fx + 22 * s + dots * 22 * s, py + 105 * s, 2 * s, 36 * s);
            cairo_fill(cr);
        }
        gint64 nowms = g_get_monotonic_time() / 1000;
        if (G.st == ST_BUSY) text(cr, "Checking...", fx, py + 190 * s, 22 * s, pa, 0, 0);
        else if (G.msg && nowms < G.msg_until) text(cr, G.msg, fx, py + 190 * s, 22 * s, pa, 0, fw);
        else text(cr, G.osk ? "Enter types a key   Start: OK" : "Enter: log in   F1: on-screen keyboard", fx, py + 190 * s, 18 * s, pa * 0.6, 0, fw);

        if (G.osk) {
            double ks = 70 * s, gap = 8 * s, ox = w / 2.0 - (10 * ks + 9 * gap) / 2, oy = py + ph + 36 * s;
            for (int r = 0; r < 5; r++) {
                int n = r < 4 ? 10 : OSK_SPECIAL;
                double kw = r < 4 ? ks : (10 * ks + 9 * gap - (n - 1) * gap) / n;
                for (int k = 0; k < n; k++) {
                    double kx = ox + k * (kw + gap), ky = oy + r * (ks + gap);
                    gboolean on = r == G.osk_r && k == G.osk_c;
                    cairo_set_source_rgba(cr, 1, 1, 1, on ? 0.35 : 0.12);
                    rrect(cr, kx, ky, kw, ks, 10 * s);
                    cairo_fill(cr);
                    char lab[2] = { r < 4 ? osk_char(r, k) : 0, 0 };
                    text(cr, r < 4 ? lab : (r == 4 && k == 0 && G.shift ? "SHIFT" : OSK_SPECIAL_LABELS[k]),
                         kx + kw / 2, ky + ks / 2, (r < 4 ? 28 : 20) * s, on ? 1 : 0.8, 1, 0);
                }
            }
        }
    }

    /* overlay */
    if (G.ov) {
        cairo_set_source_rgba(cr, 0, 0, 0, 0.45);
        cairo_paint(cr);
        double pw = 560 * s, rh = 64 * s, ph = (G.ov->len + 0.8) * rh + 20 * s;
        double px = (w - pw) / 2, py = (h - ph) / 2;
        cairo_set_source_rgba(cr, c.r * 0.5, c.g * 0.5, c.b * 0.7, 0.93);
        rrect(cr, px, py, pw, ph, 18 * s);
        cairo_fill(cr);
        for (guint i = 0; i < G.ov->len; i++) {
            OItem *o = G.ov->pdata[i];
            gboolean on = (int)i == G.ov_sel;
            double yy = py + rh * (i + 0.9) + 10 * s;
            if (on) {
                cairo_set_source_rgba(cr, 1, 1, 1, 0.18);
                rrect(cr, px + 16 * s, yy - rh * 0.45, pw - 32 * s, rh * 0.9, 10 * s);
                cairo_fill(cr);
            }
            text(cr, o->label, px + 40 * s, yy, (on ? 27 : 24) * s, on ? 1 : 0.7, 0, pw - 80 * s);
        }
        if (G.ov_pending >= 0) text(cr, "Are you sure?", w / 2.0, py - 30 * s, 24 * s, 1, 1, 0);
    }

    /* footer */
    const char *hint = G.st == ST_USERS ? "Cross Log in    Triangle Desktop / Options    Start Power" : "Cross Select    Circle Back    Square Delete";
    text(cr, hint, 70 * s, h - 44 * s, 17 * s, 0.55, 0, 0);

    if (G.launch_a > 0.01) {
        cairo_set_source_rgba(cr, 0, 0, 0, 0.88 * G.launch_a);
        cairo_paint(cr);
        text(cr, "Starting...", w / 2.0, h / 2.0, 34 * s, G.launch_a, 1, 0);
    }
}

static gboolean on_draw(GtkWidget *wd, cairo_t *cr, gpointer d)
{
    (void)d;
    render(cr, gtk_widget_get_allocated_width(wd), gtk_widget_get_allocated_height(wd));
    return FALSE;
}

static void approach(double *v, double target, double rate, double dt)
{
    *v += (target - *v) * (1 - exp(-rate * dt));
    if (fabs(*v - target) < 0.002) *v = target;
}

static gboolean on_tick(GtkWidget *wd, GdkFrameClock *fc, gpointer d)
{
    (void)fc; (void)d;
    gint64 n = g_get_monotonic_time() / 1000;
    double dt = G.last_tick ? (n - G.last_tick) / 1000.0 : 0.016;
    G.last_tick = n;
    if (dt > 0.1) dt = 0.1;
    G.t += dt;
    double before = G.pos + G.pass_a + G.launch_a + G.shake;
    approach(&G.pos, G.sel, 11, dt);
    approach(&G.pass_a, (G.st == ST_PASS || G.st == ST_BUSY) ? 1 : 0, 10, dt);
    approach(&G.launch_a, G.st == ST_LAUNCH ? 1 : 0, 3, dt);
    approach(&G.shake, 0, 4, dt);
    gboolean anim = before != G.pos + G.pass_a + G.launch_a + G.shake;
    if (G.particles) xmb_particles_step(G.part, NPART, dt);
    gboolean need = anim || G.waves || G.particles || G.st == ST_PASS;
    if (need && n - G.last_draw >= (anim ? 14 : 1000 / G.fps - 3)) { G.last_draw = n; gtk_widget_queue_draw(wd); }
    return G_SOURCE_CONTINUE;
}

/* ----------------------------------------------------------------- input */

static void apply_user_session(void)
{
    if (!G.users->len || !G.user_sess) return;
    const char *k = g_hash_table_lookup(G.user_sess, ((User *)G.users->pdata[G.sel])->name);
    if (!k) return;
    for (guint i = 0; i < G.sess->len; i++) if (!strcmp(((Sess *)G.sess->pdata[i])->key, k)) G.sess_i = i;
}

static void start_login(void)
{
    if (!G.users->len) return;
    G.st = ST_PASS;
    g_string_truncate(G.pw, 0);
    g_free(G.msg); G.msg = NULL;
    G.osk_r = 1; G.osk_c = 0; G.shift = FALSE;
}

static gboolean handle_key(guint key)
{
    gint64 n = g_get_monotonic_time() / 1000;
    gboolean nav = key == GDK_KEY_Left || key == GDK_KEY_Right || key == GDK_KEY_Up || key == GDK_KEY_Down;
    if (nav && n - G.last_key < 40) return TRUE;
    if (nav) G.last_key = n;
    if (G.st == ST_LAUNCH || G.st == ST_BUSY) return TRUE;

    if (G.ov) {
        switch (key) {
        case GDK_KEY_Up: if (G.ov_sel > 0) G.ov_sel--; break;
        case GDK_KEY_Down: if (G.ov_sel < (int)G.ov->len - 1) G.ov_sel++; break;
        case GDK_KEY_Return: case GDK_KEY_KP_Enter: ov_activate(); break;
        case GDK_KEY_Escape: case GDK_KEY_F5: case GDK_KEY_space: ov_close(); break;
        }
        gtk_widget_queue_draw(G.area);
        return TRUE;
    }

    if (G.st == ST_USERS) {
        switch (key) {
        case GDK_KEY_Left: if (G.sel > 0) { G.sel--; apply_user_session(); } break;
        case GDK_KEY_Right: if (G.sel < (int)G.users->len - 1) { G.sel++; apply_user_session(); } break;
        case GDK_KEY_Return: case GDK_KEY_KP_Enter: start_login(); break;
        case GDK_KEY_space: case GDK_KEY_F5: ov_open_main(); break;
        default: return FALSE;
        }
    } else if (G.st == ST_PASS) {
        gunichar ch = gdk_keyval_to_unicode(key);
        switch (key) {
        case GDK_KEY_Escape: G.st = ST_USERS; G.osk = FALSE; g_string_truncate(G.pw, 0); break;
        case GDK_KEY_BackSpace: pw_backspace(); break;
        case GDK_KEY_F1: G.osk = !G.osk; break;
        case GDK_KEY_F5: submit_password(); break;
        case GDK_KEY_Return: case GDK_KEY_KP_Enter: if (G.osk) osk_press(); else submit_password(); break;
        case GDK_KEY_Left: if (G.osk && G.osk_c > 0) G.osk_c--; break;
        case GDK_KEY_Right: if (G.osk && G.osk_c < (G.osk_r < 4 ? 9 : OSK_SPECIAL - 1)) G.osk_c++; break;
        case GDK_KEY_Up: if (G.osk && G.osk_r > 0) G.osk_r--; break;
        case GDK_KEY_Down: if (G.osk && G.osk_r < 4) { G.osk_r++; if (G.osk_r == 4 && G.osk_c >= OSK_SPECIAL) G.osk_c = OSK_SPECIAL - 1; } break;
        default:
            if (ch && g_unichar_isprint(ch) && !(G.osk && key == GDK_KEY_space) && G.pw->len < 512) {
                char u8[8]; int l = g_unichar_to_utf8(ch, u8);
                g_string_append_len(G.pw, u8, l);
            } else return FALSE;
        }
        if (G.osk_r == 4 && G.osk_c >= OSK_SPECIAL) G.osk_c = OSK_SPECIAL - 1;
    }
    gtk_widget_queue_draw(G.area);
    return TRUE;
}

static gboolean on_key(GtkWidget *w, GdkEventKey *e, gpointer d) { (void)w; (void)d; return handle_key(e->keyval); }

/* ------------------------------------------------------------ test harness */

static void snapshot(const char *path)
{
    int w = gtk_widget_get_allocated_width(G.area), h = gtk_widget_get_allocated_height(G.area);
    cairo_surface_t *sf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    cairo_t *cr = cairo_create(sf);
    render(cr, w, h);
    cairo_destroy(cr);
    cairo_surface_write_to_png(sf, path);
    cairo_surface_destroy(sf);
}

static gboolean run_step(gpointer d)
{
    (void)d;
    const char *st = G.steps[G.step_i++];
    if (!st) { gtk_main_quit(); return G_SOURCE_REMOVE; }
    static const struct { const char *n; guint k; } keys[] = {
        { "left", GDK_KEY_Left }, { "right", GDK_KEY_Right }, { "up", GDK_KEY_Up }, { "down", GDK_KEY_Down },
        { "enter", GDK_KEY_Return }, { "esc", GDK_KEY_Escape }, { "space", GDK_KEY_space }, { "f1", GDK_KEY_F1 },
        { "f5", GDK_KEY_F5 }, { "backspace", GDK_KEY_BackSpace }, { NULL, 0 } };
    gboolean found = FALSE;
    for (int i = 0; keys[i].n; i++) if (!strcmp(st, keys[i].n)) { handle_key(keys[i].k); found = TRUE; }
    if (!found) {
        if (g_str_has_prefix(st, "type:")) for (const char *p = st + 5; *p; p++) handle_key(gdk_unicode_to_keyval(*p));
        else if (g_str_has_prefix(st, "snap:")) snapshot(st + 5);
        else if (!strcmp(st, "dump")) {
            User *u = G.users->len ? G.users->pdata[G.sel] : NULL;
            g_print("state=%d user=%s pw_len=%zu osk=%d overlay=%d msg=%s\n", G.st, u ? u->name : "-", (size_t)G.pw->len, G.osk,
                G.ov ? 1 : 0, G.msg ? G.msg : "-");
        }
    }
    g_timeout_add(350, run_step, NULL);
    return G_SOURCE_REMOVE;
}

/* ------------------------------------------------------------------ main */

static gboolean periodic_redraw(gpointer d) { (void)d; gtk_widget_queue_draw(G.area); return G_SOURCE_CONTINUE; }

static void load_config(void)
{
    GKeyFile *kf = g_key_file_new();
    const char *path = g_getenv("SGBU_LOGIN_CONF") ? g_getenv("SGBU_LOGIN_CONF") : "/etc/sgbu/login.conf";
    g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL);
    char *col = g_key_file_get_string(kf, "greeter", "color", NULL);
    G.color = col ? g_strstrip(col) : g_strdup("auto");
    G.waves = !g_key_file_has_key(kf, "greeter", "waves", NULL) || g_key_file_get_boolean(kf, "greeter", "waves", NULL);
    G.particles = !g_key_file_has_key(kf, "greeter", "particles", NULL) || g_key_file_get_boolean(kf, "greeter", "particles", NULL);
    G.fps = g_key_file_has_key(kf, "greeter", "fps", NULL) ? CLAMP(g_key_file_get_integer(kf, "greeter", "fps", NULL), 10, 60) : 30;
    char *bg = g_key_file_get_string(kf, "greeter", "background", NULL);
    if (bg && *bg) G.bg = gdk_pixbuf_new_from_file(bg, NULL);
    char *logo = g_key_file_get_string(kf, "greeter", "logo", NULL);   /* optional image; default is a text wordmark */
    if (logo && *logo) G.logo = gdk_pixbuf_new_from_file(logo, NULL);
    g_free(bg); g_free(logo);
    g_key_file_free(kf);
}

static void add_preview_data(void)
{
    const char *names[] = { "player", "alex", "guest" };
    for (int i = 0; i < 3; i++) {
        User *u = g_new0(User, 1);
        u->name = g_strdup(names[i]);
        u->disp = g_strdup(i == 0 ? "Player One" : i == 1 ? "Alex" : "Guest");
        g_ptr_array_add(G.users, u);
    }
    Sess *a = g_new0(Sess, 1), *b = g_new0(Sess, 1);
    a->key = g_strdup("sgbu"); a->name = g_strdup("SXMBU");
    b->key = g_strdup("xfce"); b->name = g_strdup("Xfce Desktop");
    g_ptr_array_add(G.sess, a); g_ptr_array_add(G.sess, b);
    G.can_off = G.can_reboot = G.can_suspend = TRUE;
}

int main(int argc, char **argv)
{
    gtk_init(&argc, &argv);
    G.users = g_ptr_array_new_with_free_func(user_free);
    G.sess = g_ptr_array_new_with_free_func(sess_free);
    G.rx = g_string_new(NULL);
    G.user_sess = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    G.pw = g_string_new(NULL);
    G.fd = -1;
    gboolean windowed = FALSE;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--preview")) { G.preview = TRUE; windowed = TRUE; }
        else if (!strcmp(argv[i], "--test") && i + 1 < argc) { G.steps = g_strsplit(argv[++i], " ", -1); windowed = TRUE; }
        else if (!strcmp(argv[i], "--windowed")) windowed = TRUE;
    }
    load_config();
    xmb_particles_init(G.part, NPART);
    if (G.preview) { add_preview_data(); G.got_done = TRUE; }
    else {
        const char *fds = g_getenv("SGBU_FD");
        G.fd = fds ? atoi(fds) : -1;
        if (G.fd < 0) { fprintf(stderr, "sgbu-greeter: started without sgbu-dm (use --preview to test)\n"); return 1; }
        while (!G.got_done) {                         /* initial burst: blocking */
            char buf[8192];
            ssize_t n = read(G.fd, buf, sizeof buf);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) return 1;
            g_string_append_len(G.rx, buf, n);
            parse_rx();
        }
    }
    if (!G.sess->len) { Sess *a = g_new0(Sess, 1); a->key = g_strdup("sgbu"); a->name = g_strdup("SXMBU"); g_ptr_array_add(G.sess, a); }
    if (G.last) for (guint i = 0; i < G.users->len; i++) if (!strcmp(((User *)G.users->pdata[i])->name, G.last)) G.sel = i;
    G.pos = G.sel;
    apply_user_session();

    G.win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(G.win), "SXMBU Login");
    gtk_window_set_decorated(GTK_WINDOW(G.win), FALSE);
    GdkRectangle geo = { 0, 0, 1280, 720 };
    if (windowed) gtk_window_set_default_size(GTK_WINDOW(G.win), 1280, 720);
    else {
        GdkDisplay *dsp = gdk_display_get_default();
        GdkMonitor *mon = gdk_display_get_primary_monitor(dsp);
        if (!mon && gdk_display_get_n_monitors(dsp) > 0) mon = gdk_display_get_monitor(dsp, 0);
        if (mon) gdk_monitor_get_geometry(mon, &geo);
        gtk_window_set_default_size(GTK_WINDOW(G.win), geo.width, geo.height);
        gtk_window_move(GTK_WINDOW(G.win), geo.x, geo.y);
        gtk_window_fullscreen(GTK_WINDOW(G.win));
    }
    G.area = gtk_drawing_area_new();
    gtk_container_add(GTK_CONTAINER(G.win), G.area);
    g_signal_connect(G.win, "destroy", G_CALLBACK(gtk_main_quit), NULL);
    g_signal_connect(G.area, "draw", G_CALLBACK(on_draw), NULL);
    g_signal_connect(G.win, "key-press-event", G_CALLBACK(on_key), NULL);
    gtk_widget_add_tick_callback(G.area, on_tick, NULL, NULL);
    g_timeout_add_seconds(30, periodic_redraw, NULL);
    if (G.fd >= 0) g_unix_fd_add(G.fd, G_IO_IN | G_IO_HUP, fd_ready, NULL);
    gtk_widget_show_all(G.win);
    if (!windowed) {
        GdkWindow *gw = gtk_widget_get_window(G.win);
        if (gw) gdk_window_set_cursor(gw, gdk_cursor_new_for_display(gdk_display_get_default(), GDK_BLANK_CURSOR));
    }
    if (G.steps) g_timeout_add(600, run_step, NULL);
    gtk_main();
    return 0;
}
