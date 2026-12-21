/* Shared drawing code for the SGBU XMB shell and login screen: PS3 style background
 * (monthly two-tone colours, silk ribbons, dust), text, glyph helpers and the clock panel. */
#ifndef XMB_DRAW_H
#define XMB_DRAW_H
#include <gtk/gtk.h>
#include <pango/pangocairo.h>
#include <math.h>
#include <string.h>

#define XD static G_GNUC_UNUSED

typedef struct { double x, y, vx, vy, s, ph; } Particle;   /* x: 0..1 along the ribbon, y: offset from it */
typedef struct { double r, g, b; } RGB;
typedef struct { RGB top, bottom; } Palette;

XD double clamp01(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
XD RGB rgb8(int r, int g, int b) { RGB c = { r / 255.0, g / 255.0, b / 255.0 }; return c; }
XD RGB rgb_mix(RGB a, RGB b, double t) { RGB c = { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t }; return c; }

/* One palette per month, like the PS3's "Original" theme. March, August and September are
 * sampled from real screenshots; the others follow the same two-tone (top / bottom) recipe.
 * Edit this table to taste. Names are accepted in xmb.conf / login.conf as `color`. */
typedef struct { const char *name; int month; Palette p; } NamedPalette;

XD const NamedPalette *xmb_palettes(int *n)
{
    static NamedPalette t[13];
    static gboolean init;
    if (!init) {
        const struct { const char *nm; int m; int a[3], b[3]; } d[13] = {
            { "silver", 1,  { 122, 142, 176 }, {  58,  70, 108 } },
            { "rose",   2,  { 156, 112, 168 }, {  84,  50, 112 } },
            { "teal",   3,  {  60, 132, 150 }, {  28,  44,  96 } },   /* sampled */
            { "pink",   4,  { 196, 122, 156 }, { 110,  58, 104 } },
            { "lime",   5,  { 122, 172,  84 }, {  44,  98,  66 } },
            { "blue",   6,  {  84, 152, 204 }, {  34,  68, 142 } },
            { "cyan",   7,  {  52, 172, 188 }, {  20,  86, 132 } },
            { "purple", 8,  { 100, 112, 156 }, {  92,  64, 118 } },   /* sampled */
            { "green",  9,  {  80, 102,  34 }, { 122, 146,  66 } },   /* sampled (lighter at the bottom) */
            { "orange", 10, { 204, 134,  62 }, { 122,  60,  52 } },
            { "brown",  11, { 154, 118,  82 }, {  82,  56,  52 } },
            { "red",    12, { 194,  72,  84 }, {  92,  30,  62 } },
            { "black",  0,  {  26,  26,  32 }, {   0,   0,   0 } },
        };
        for (int i = 0; i < 13; i++) {
            t[i].name = d[i].nm; t[i].month = d[i].m;
            t[i].p.top = rgb8(d[i].a[0], d[i].a[1], d[i].a[2]);
            t[i].p.bottom = rgb8(d[i].b[0], d[i].b[1], d[i].b[2]);
        }
        init = TRUE;
    }
    if (n) *n = 13;
    return t;
}

/* "auto" = current month. SGBU_XMB_MONTH=1..12 forces a month (previews / tests). */
XD Palette xmb_palette(const char *name)
{
    int n;
    const NamedPalette *t = xmb_palettes(&n);
    if (name && strcmp(name, "auto")) {
        for (int i = 0; i < n; i++) if (!strcmp(t[i].name, name)) return t[i].p;
    }
    int mo = 0;
    const char *env = g_getenv("SGBU_XMB_MONTH");
    if (env) mo = atoi(env);
    if (mo < 1 || mo > 12) {
        GDateTime *d = g_date_time_new_now_local();
        mo = g_date_time_get_month(d);
        g_date_time_unref(d);
    }
    for (int i = 0; i < n; i++) if (t[i].month == mo) return t[i].p;
    return t[2].p;
}

XD void text(cairo_t *cr, const char *s, double x, double y, double size, double alpha, int align, double maxw)
{
    if (!s || !*s || alpha < 0.01) return;
    PangoLayout *l = pango_cairo_create_layout(cr);
    PangoFontDescription *fd = pango_font_description_new();
    pango_font_description_set_family(fd, "Sans");
    pango_font_description_set_weight(fd, PANGO_WEIGHT_LIGHT);
    pango_font_description_set_absolute_size(fd, size * PANGO_SCALE);
    pango_layout_set_font_description(l, fd);
    pango_layout_set_text(l, s, -1);
    if (maxw > 0) { pango_layout_set_width(l, maxw * PANGO_SCALE); pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END); }
    int w, h;
    pango_layout_get_pixel_size(l, &w, &h);
    double px = align == 1 ? x - w / 2.0 : align == 2 ? x - w : x, py = y - h / 2.0;
    cairo_set_source_rgba(cr, 0, 0, 0, alpha * 0.35);
    cairo_move_to(cr, px + size * 0.04, py + size * 0.06);
    pango_cairo_show_layout(cr, l);
    cairo_set_source_rgba(cr, 1, 1, 1, alpha);
    cairo_move_to(cr, px, py);
    pango_cairo_show_layout(cr, l);
    cairo_new_path(cr);
    pango_font_description_free(fd);
    g_object_unref(l);
}

XD void person(cairo_t *cr, double x, double y, double s)
{
    cairo_arc(cr, x, y - 0.17 * s, 0.17 * s, 0, 2 * M_PI);
    cairo_fill(cr);
    cairo_move_to(cr, x - 0.34 * s, y + 0.42 * s);
    cairo_arc(cr, x, y + 0.42 * s, 0.34 * s, M_PI, 2 * M_PI);
    cairo_close_path(cr);
    cairo_fill(cr);
}

XD void rrect(cairo_t *cr, double x, double y, double w, double h, double r)
{
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
    cairo_close_path(cr);
}



/* ---- silk ribbon ---------------------------------------------------------------- */

/* centre line of the main ribbon, u = 0..1 across the screen */
XD double xmb_ribbon_y(double u, double h, double t)
{
    return h * (0.66 - 0.085 * u) + h * 0.075 * sin(u * 5.2 + 0.6 + t * 0.12) + h * 0.035 * sin(u * 11.0 - t * 0.17 + 1.3);
}
XD double xmb_ribbon_th(double u, double h, double t)
{
    return h * (0.048 + 0.050 * (0.5 + 0.5 * sin(u * 7.0 + t * 0.2 + 2.0)) + 0.016 * u);
}

XD void xmb_particles_init(Particle *p, int n)
{
    for (int i = 0; i < n; i++) {
        p[i].x = g_random_double();
        p[i].y = i % 7 == 0 ? (g_random_double() - 0.5) * 0.9
                            : (g_random_double() + g_random_double() - 1.0) * 0.09;
        p[i].vx = (g_random_double() - 0.5) * 0.006;
        p[i].vy = 0;
        p[i].s = 0.7 + g_random_double() * 1.7;
        p[i].ph = g_random_double() * 6.28;
    }
}
XD void xmb_particles_step(Particle *p, int n, double dt)
{
    for (int i = 0; i < n; i++) {
        p[i].x += p[i].vx * dt;
        if (p[i].x < -0.02) p[i].x += 1.04;
        if (p[i].x > 1.02) p[i].x -= 1.04;
    }
}

static cairo_pattern_t *ribbon_pattern(int w, RGB l, RGB r, double a)
{
    cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, w, 0);
    RGB m = rgb_mix(l, r, 0.5);
    cairo_pattern_add_color_stop_rgba(g, 0.00, l.r, l.g, l.b, a * 0.10);
    cairo_pattern_add_color_stop_rgba(g, 0.18, l.r, l.g, l.b, a * 0.55);
    cairo_pattern_add_color_stop_rgba(g, 0.50, m.r, m.g, m.b, a);
    cairo_pattern_add_color_stop_rgba(g, 0.82, r.r, r.g, r.b, a * 0.85);
    cairo_pattern_add_color_stop_rgba(g, 1.00, r.r, r.g, r.b, a * 0.55);
    return g;
}

XD void xmb_draw_ribbon(cairo_t *cr, int w, int h, double t, double s, Palette pal, double y_shift, double scale, double phase, double alpha, int strands)
{
    RGB l = rgb_mix(pal.bottom, (RGB){ 1, 1, 1 }, 0.62), r = rgb_mix(pal.top, (RGB){ 1, 1, 1 }, 0.56);
    double step = 14 * s + 6;
    int np = (int)(w / step) + 2;
    double *yc = g_new(double, np), *th = g_new(double, np);
    for (int i = 0; i < np; i++) {
        double u = (double)i * step / w;
        yc[i] = xmb_ribbon_y(u + phase, h, t) + y_shift * h;
        th[i] = xmb_ribbon_th(u + phase, h, t) * scale;
    }
    /* luminous body */
    for (int pass = 0; pass < 3; pass++) {
        double k = pass == 0 ? 0.45 : pass == 1 ? 1.0 : 2.1;
        cairo_pattern_t *g = ribbon_pattern(w, l, r, alpha * (pass == 0 ? 0.20 : pass == 1 ? 0.20 : 0.10));
        for (int i = 0; i < np; i++) cairo_line_to(cr, i * step, yc[i] - th[i] * k);
        for (int i = np - 1; i >= 0; i--) cairo_line_to(cr, i * step, yc[i] + th[i] * k);
        cairo_close_path(cr);
        cairo_set_source(cr, g);
        cairo_fill(cr);
        cairo_pattern_destroy(g);
    }
    /* fine silk strands that pinch and cross */
    cairo_set_line_width(cr, MAX(1.0, 1.5 * s));
    for (int k = 0; k < strands; k++) {
        double f = strands > 1 ? (double)k / (strands - 1) - 0.5 : 0;
        for (int i = 0; i < np; i++) {
            double u = (double)i * step / w + phase;
            double spread = 0.55 + 0.45 * sin(u * 6.0 + t * 0.3 + k * 0.23);
            double y = yc[i] + f * 2.0 * th[i] * spread + sin(u * 9.0 + k * 0.5 + t * 0.25) * th[i] * 0.16;
            if (i == 0) cairo_move_to(cr, 0, y); else cairo_line_to(cr, i * step, y);
        }
        double a = alpha * (0.22 + 0.5 * (1.0 - fabs(f) * 1.6 > 0 ? 1.0 - fabs(f) * 1.6 : 0.05));
        cairo_pattern_t *g = ribbon_pattern(w, l, r, a);
        cairo_set_source(cr, g);
        cairo_stroke(cr);
        cairo_pattern_destroy(g);
    }
    g_free(yc); g_free(th);
}

XD void xmb_draw_background(cairo_t *cr, int w, int h, double t, Palette pal, GdkPixbuf *bg,
                            gboolean waves, gboolean particles, Particle *part, int npart)
{
    double s = fmin(w / 1920.0, h / 1080.0);
    if (s < 0.4) s = 0.4;
    cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, 0, h);
    cairo_pattern_add_color_stop_rgb(g, 0, pal.top.r, pal.top.g, pal.top.b);
    cairo_pattern_add_color_stop_rgb(g, 1, pal.bottom.r, pal.bottom.g, pal.bottom.b);
    cairo_set_source(cr, g);
    cairo_paint(cr);
    cairo_pattern_destroy(g);
    if (bg) {
        double sc = fmax((double)w / gdk_pixbuf_get_width(bg), (double)h / gdk_pixbuf_get_height(bg));
        cairo_save(cr);
        cairo_translate(cr, (w - gdk_pixbuf_get_width(bg) * sc) / 2, (h - gdk_pixbuf_get_height(bg) * sc) / 2);
        cairo_scale(cr, sc, sc);
        gdk_cairo_set_source_pixbuf(cr, bg, 0, 0);
        cairo_paint(cr);
        cairo_restore(cr);
        cairo_set_source_rgba(cr, 0, 0, 0, 0.25);
        cairo_paint(cr);
    }
    /* soft light top-right, dark vignette lower-left / edges */
    cairo_pattern_t *lt = cairo_pattern_create_radial(w * 0.82, h * 0.05, 0, w * 0.82, h * 0.05, w * 0.75);
    cairo_pattern_add_color_stop_rgba(lt, 0, 1, 1, 1, 0.14);
    cairo_pattern_add_color_stop_rgba(lt, 1, 1, 1, 1, 0);
    cairo_set_source(cr, lt); cairo_paint(cr); cairo_pattern_destroy(lt);
    cairo_pattern_t *vg = cairo_pattern_create_radial(w * 0.55, h * 0.45, h * 0.35, w * 0.55, h * 0.45, w * 0.85);
    cairo_pattern_add_color_stop_rgba(vg, 0, 0, 0, 0, 0);
    cairo_pattern_add_color_stop_rgba(vg, 1, 0, 0, 0.05, 0.42);
    cairo_set_source(cr, vg); cairo_paint(cr); cairo_pattern_destroy(vg);

    if (waves) {
        xmb_draw_ribbon(cr, w, h, t, s, pal, -0.02, 1.0, 0.0, 1.0, 22);
        xmb_draw_ribbon(cr, w, h, t * 0.8 + 7, s, pal, 0.05, 0.55, 0.35, 0.55, 14);
    }
    if (particles) {
        for (int i = 0; i < npart; i++) {
            Particle *p = &part[i];
            double y = xmb_ribbon_y(p->x, h, t) + p->y * h + 0.006 * h * sin(t * 0.5 + p->ph);
            double a = 0.18 + 0.62 * (0.5 + 0.5 * sin(t * 1.1 + p->ph * 3.0));
            cairo_set_source_rgba(cr, 1, 1, 1, a);
            cairo_arc(cr, p->x * w, y, p->s * s, 0, 2 * M_PI);
            cairo_fill(cr);
        }
    }
}

/* Top-right status panel like the PS3: bordered translucent bar running off the screen edge. */
XD void xmb_draw_clock_panel(cairo_t *cr, int w, int h, const char *left_text, gboolean h24)
{
    double s = fmin(w / 1920.0, h / 1080.0);
    if (s < 0.4) s = 0.4;
    double px = w * 0.693, py = h * 0.069, ph = h * 0.051;
    cairo_set_source_rgba(cr, 1, 1, 1, 0.09);
    cairo_rectangle(cr, px, py, w - px + 4, ph);
    cairo_fill(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.45);
    cairo_set_line_width(cr, MAX(1.0, 1.4 * s));
    cairo_rectangle(cr, px, py, w - px + 4, ph);
    cairo_stroke(cr);
    GDateTime *now = g_date_time_new_now_local();
    char *dt = g_date_time_format(now, h24 ? "%-d/%-m %H:%M" : "%-d/%-m %-I:%M %p");
    g_date_time_unref(now);
    double cy = py + ph / 2;
    text(cr, dt, w - 130 * s, cy, 30 * s, 1, 2, 0);
    /* status ring (offline marker, as on the PS3) */
    cairo_new_path(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.9);
    cairo_set_line_width(cr, 3 * s);
    cairo_arc(cr, w - 88 * s, cy, 14 * s, 0, 2 * M_PI);
    cairo_stroke(cr);
    cairo_move_to(cr, w - 88 * s - 10 * s, cy - 10 * s);
    cairo_line_to(cr, w - 88 * s + 10 * s, cy + 10 * s);
    cairo_stroke(cr);
    if (left_text && *left_text) text(cr, left_text, px + 26 * s, cy, 22 * s, 0.85, 0, w - px - 330 * s);
    g_free(dt);
}

#endif
