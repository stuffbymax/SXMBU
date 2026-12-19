/* Shared drawing helpers - same look as the XMB shell (extracted from xmb-shell.c). */
#ifndef XMB_DRAW_H
#define XMB_DRAW_H
#include <gtk/gtk.h>
#include <pango/pangocairo.h>
#include <math.h>

typedef struct { double x, y, vx, vy, s, ph; } Particle;
typedef struct { double r, g, b; } RGB;

static double clamp01(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

static RGB xmb_base_color(const char *n)
{
    static const int month[12][3] = { {14,35,92},{30,34,105},{18,64,105},{15,78,100},{13,88,83},{18,78,64},
        {20,67,68},{30,59,83},{55,52,92},{72,45,91},{54,39,91},{34,39,108} };
    int c[3] = { 14, 35, 92 };
    if (!strcmp(n, "purple")) { c[0] = 52; c[1] = 30; c[2] = 91; }
    else if (!strcmp(n, "green")) { c[0] = 14; c[1] = 67; c[2] = 61; }
    else if (!strcmp(n, "red")) { c[0] = 91; c[1] = 31; c[2] = 43; }
    else if (!strcmp(n, "cyan")) { c[0] = 10; c[1] = 65; c[2] = 83; }
    else if (!strcmp(n, "auto")) {
        GDateTime *d = g_date_time_new_now_local();
        int mo = g_date_time_get_month(d) - 1;
        g_date_time_unref(d);
        for (int i = 0; i < 3; i++) c[i] = month[mo][i];
    }
    RGB r = { c[0] / 255.0, c[1] / 255.0, c[2] / 255.0 };
    return r;
}

static void text(cairo_t *cr, const char *s, double x, double y, double size, double alpha, int align, double maxw)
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

static void person(cairo_t *cr, double x, double y, double s)
{
    cairo_arc(cr, x, y - 0.17 * s, 0.17 * s, 0, 2 * M_PI);
    cairo_fill(cr);
    cairo_move_to(cr, x - 0.34 * s, y + 0.42 * s);
    cairo_arc(cr, x, y + 0.42 * s, 0.34 * s, M_PI, 2 * M_PI);
    cairo_close_path(cr);
    cairo_fill(cr);
}

static void rrect(cairo_t *cr, double x, double y, double w, double h, double r)
{
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
    cairo_close_path(cr);
}


static void xmb_draw_background(cairo_t *cr, int w, int h, double t, RGB c, GdkPixbuf *bg,
                                gboolean waves, gboolean particles, Particle *part, int npart)
{
    double s = fmin(w / 1920.0, h / 1080.0);
    if (s < 0.4) s = 0.4;
    /* ---- background */
    cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, 0, h);
    cairo_pattern_add_color_stop_rgb(g, 0, c.r * 0.9, c.g * 0.9, c.b * 1.0);
    cairo_pattern_add_color_stop_rgb(g, 1, c.r + (1 - c.r) * 0.38, c.g + (1 - c.g) * 0.42, c.b + (1 - c.b) * 0.42);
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
        cairo_set_source_rgba(cr, 0, 0, 0, 0.28);
        cairo_paint(cr);
    }
    cairo_pattern_t *glow = cairo_pattern_create_radial(w * 0.5, h * 1.05, 0, w * 0.5, h * 1.05, h * 0.9);
    cairo_pattern_add_color_stop_rgba(glow, 0, 1, 1, 1, 0.22);
    cairo_pattern_add_color_stop_rgba(glow, 1, 1, 1, 1, 0);
    cairo_set_source(cr, glow);
    cairo_paint(cr);
    cairo_pattern_destroy(glow);

    if (waves) {
        for (int k = 0; k < 4; k++) {
            double step = 24 * s + 6, amp = h * (0.05 + 0.012 * k), base = h * (0.52 + 0.09 * k);
            double sp = 0.16 + 0.05 * k, f = 1.6 + 0.45 * k, th = h * (0.05 + 0.03 * k);
            cairo_move_to(cr, 0, h);
            GArray *top = g_array_new(FALSE, FALSE, sizeof(double));
            for (double x = 0; x <= w + step; x += step) {
                double u = x / w;
                double y = base + amp * sin(u * f * M_PI + t * sp + k * 1.9) + amp * 0.45 * sin(u * 4.3 * M_PI - t * sp * 0.7 + k);
                g_array_append_val(top, y);
                cairo_line_to(cr, x, y);
            }
            int n = top->len;
            for (int i = n - 1; i >= 0; i--) {
                double x = i * step, u = x / w;
                double y = g_array_index(top, double, i) + th * (0.6 + 0.4 * sin(u * 3 * M_PI + t * 0.2 + k));
                cairo_line_to(cr, x, y);
            }
            cairo_close_path(cr);
            g_array_free(top, TRUE);
            cairo_pattern_t *rg = cairo_pattern_create_linear(0, 0, w, 0);
            cairo_pattern_add_color_stop_rgba(rg, 0, 1, 1, 1, 0.0);
            cairo_pattern_add_color_stop_rgba(rg, 0.35 + 0.1 * sin(t * 0.1 + k), 1, 1, 1, 0.10 + 0.02 * k);
            cairo_pattern_add_color_stop_rgba(rg, 0.75, 1, 1, 1, 0.04);
            cairo_pattern_add_color_stop_rgba(rg, 1, 1, 1, 1, 0.0);
            cairo_set_source(cr, rg);
            cairo_fill(cr);
            cairo_pattern_destroy(rg);
        }
    }
    if (particles) {
        for (int i = 0; i < npart; i++) {
            Particle *p = &part[i];
            double a = 0.25 + 0.35 * (0.5 + 0.5 * sin(t * 0.8 + p->ph));
            cairo_set_source_rgba(cr, 1, 1, 1, a);
            cairo_arc(cr, p->x * w, p->y * h, p->s * s, 0, 2 * M_PI);
            cairo_fill(cr);
        }
    }

}

#endif
