/*
 * sxmbu-wm - the SXMBU window manager.
 *
 * A tiny, console-style X11 window manager (plain Xlib + GLib, no desktop environment):
 *   - normal windows fill the screen, no decorations (like a console: one app at a time)
 *   - dialogs / transient windows float, centred over their parent
 *   - fixed-size windows are centred instead of stretched
 *   - override-redirect windows (menus, tooltips) are never touched
 *   - Alt+Tab / Alt+Shift+Tab cycle windows, Alt+F4 closes the focused one, click focuses
 *   - the EWMH/ICCCM subset that GTK, Qt, SDL, Steam and RetroArch expect
 * It follows screen size changes (xrandr) and exits cleanly on SIGTERM.
 *
 * Environment: SXMBU_WM_READY=<file>  is created once the WM is ready (used by the session script)
 *              SXMBU_WM_DEBUG=1       logs events to stderr
 */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <X11/XKBlib.h>
#include <X11/Xproto.h>
#include <X11/cursorfont.h>
#include <glib.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

typedef enum { T_NORMAL, T_DIALOG, T_SPLASH, T_NOTIFY, T_DOCK } WType;

typedef struct {
    Window win, transient_for;
    WType type;
    gboolean fullscreen, floating, input_hint, take_focus, delete_ok;
    int x, y, w, h;
} Client;

static Display *dpy;
static Window root, check_win;
static int sw, sh, screen;
static GList *clients;              /* MRU order: head = most recently focused */
static volatile sig_atomic_t quit_flag;
static gboolean other_wm, debug;

#define ATOMS \
    A(WM_PROTOCOLS) A(WM_DELETE_WINDOW) A(WM_TAKE_FOCUS) A(WM_STATE) A(WM_CHANGE_STATE) \
    A(UTF8_STRING) A(_NET_SUPPORTED) A(_NET_SUPPORTING_WM_CHECK) A(_NET_WM_NAME) A(_NET_CLIENT_LIST) \
    A(_NET_CLIENT_LIST_STACKING) A(_NET_ACTIVE_WINDOW) A(_NET_NUMBER_OF_DESKTOPS) A(_NET_CURRENT_DESKTOP) \
    A(_NET_DESKTOP_GEOMETRY) A(_NET_DESKTOP_VIEWPORT) A(_NET_WORKAREA) A(_NET_CLOSE_WINDOW) A(_NET_WM_STATE) \
    A(_NET_WM_STATE_FULLSCREEN) A(_NET_WM_STATE_MAXIMIZED_VERT) A(_NET_WM_STATE_MAXIMIZED_HORZ) \
    A(_NET_WM_STATE_FOCUSED) A(_NET_WM_WINDOW_TYPE) A(_NET_WM_WINDOW_TYPE_DIALOG) A(_NET_WM_WINDOW_TYPE_UTILITY) \
    A(_NET_WM_WINDOW_TYPE_TOOLBAR) A(_NET_WM_WINDOW_TYPE_SPLASH) A(_NET_WM_WINDOW_TYPE_NOTIFICATION) \
    A(_NET_WM_WINDOW_TYPE_DOCK) A(_NET_WM_WINDOW_TYPE_DESKTOP) A(_NET_WM_WINDOW_TYPE_MENU) \
    A(_NET_WM_WINDOW_TYPE_NORMAL) A(_NET_FRAME_EXTENTS) A(_NET_REQUEST_FRAME_EXTENTS) A(_NET_WM_DESKTOP)

enum {
#define A(n) AT_##n,
    ATOMS
#undef A
    AT_COUNT
};
static Atom at[AT_COUNT];
#define ATOM(n) at[AT_##n]

static void logf_(const char *fmt, ...) G_GNUC_PRINTF(1, 2);
static void logf_(const char *fmt, ...)
{
    if (!debug) return;
    va_list ap;
    va_start(ap, fmt);
    char *m = g_strdup_vprintf(fmt, ap);
    va_end(ap);
    fprintf(stderr, "sxmbu-wm: %s\n", m);
    g_free(m);
}

static void on_signal(int s) { (void)s; quit_flag = 1; }

static int xerror(Display *d, XErrorEvent *e)
{
    (void)d;
    if (e->error_code == BadAccess && e->request_code == X_ChangeWindowAttributes) other_wm = TRUE;
    return 0;       /* BadWindow etc. are normal when clients vanish; ignore */
}

/* ------------------------------------------------------------------ helpers */

static Client *find_client(Window w)
{
    for (GList *l = clients; l; l = l->next) if (((Client *)l->data)->win == w) return l->data;
    return NULL;
}

static gboolean has_atom(Window w, Atom prop, Atom want)
{
    Atom type; int fmt; unsigned long n, after; unsigned char *data = NULL;
    gboolean found = FALSE;
    if (XGetWindowProperty(dpy, w, prop, 0, 64, False, XA_ATOM, &type, &fmt, &n, &after, &data) == Success && data) {
        for (unsigned long i = 0; i < n; i++) if (((Atom *)data)[i] == want) found = TRUE;
        XFree(data);
    }
    return found;
}

static WType window_type(Window w)
{
    Atom p = ATOM(_NET_WM_WINDOW_TYPE);
    if (has_atom(w, p, ATOM(_NET_WM_WINDOW_TYPE_DOCK)) || has_atom(w, p, ATOM(_NET_WM_WINDOW_TYPE_DESKTOP))) return T_DOCK;
    if (has_atom(w, p, ATOM(_NET_WM_WINDOW_TYPE_NOTIFICATION))) return T_NOTIFY;
    if (has_atom(w, p, ATOM(_NET_WM_WINDOW_TYPE_SPLASH))) return T_SPLASH;
    if (has_atom(w, p, ATOM(_NET_WM_WINDOW_TYPE_DIALOG)) || has_atom(w, p, ATOM(_NET_WM_WINDOW_TYPE_UTILITY)) ||
        has_atom(w, p, ATOM(_NET_WM_WINDOW_TYPE_TOOLBAR)) || has_atom(w, p, ATOM(_NET_WM_WINDOW_TYPE_MENU))) return T_DIALOG;
    return T_NORMAL;
}

static void set_cardinals(Window w, Atom prop, const long *v, int n)
{
    XChangeProperty(dpy, w, prop, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)v, n);
}

static void update_client_lists(void)
{
    int n = g_list_length(clients), i = 0;
    Window *wins = g_new0(Window, n + 1);
    /* creation order is not tracked; MRU order is a fine approximation for pagers */
    for (GList *l = g_list_last(clients); l; l = l->prev) wins[i++] = ((Client *)l->data)->win;
    XChangeProperty(dpy, root, ATOM(_NET_CLIENT_LIST), XA_WINDOW, 32, PropModeReplace, (unsigned char *)wins, n);
    XChangeProperty(dpy, root, ATOM(_NET_CLIENT_LIST_STACKING), XA_WINDOW, 32, PropModeReplace, (unsigned char *)wins, n);
    g_free(wins);
}

static void set_wm_state(Window w, long state)
{
    long d[2] = { state, None };
    XChangeProperty(dpy, w, ATOM(WM_STATE), ATOM(WM_STATE), 32, PropModeReplace, (unsigned char *)d, 2);
}

static void update_net_wm_state(Client *c, gboolean focused)
{
    Atom s[2]; int n = 0;
    if (c->fullscreen) s[n++] = ATOM(_NET_WM_STATE_FULLSCREEN);
    if (focused) s[n++] = ATOM(_NET_WM_STATE_FOCUSED);
    XChangeProperty(dpy, c->win, ATOM(_NET_WM_STATE), XA_ATOM, 32, PropModeReplace, (unsigned char *)s, n);
}

static void send_configure(Client *c)
{
    XConfigureEvent ce = { .type = ConfigureNotify, .display = dpy, .event = c->win, .window = c->win,
        .x = c->x, .y = c->y, .width = c->w, .height = c->h, .border_width = 0, .above = None, .override_redirect = False };
    XSendEvent(dpy, c->win, False, StructureNotifyMask, (XEvent *)&ce);
}

static void apply_geometry(Client *c)
{
    if (c->type == T_DOCK) return;
    if (c->type == T_NORMAL && !c->floating) {      /* console style: fill the screen */
        c->x = 0; c->y = 0; c->w = sw; c->h = sh;
    } else {
        if (c->w > sw) c->w = sw;
        if (c->h > sh) c->h = sh;
        if (c->type == T_NOTIFY) { c->x = sw - c->w - 16; c->y = 16; }
        else {
            Client *p = c->transient_for ? find_client(c->transient_for) : NULL;
            int px = p ? p->x + p->w / 2 : sw / 2, py = p ? p->y + p->h / 2 : sh / 2;
            c->x = CLAMP(px - c->w / 2, 0, MAX(0, sw - c->w));
            c->y = CLAMP(py - c->h / 2, 0, MAX(0, sh - c->h));
        }
    }
    if (c->fullscreen) { c->x = 0; c->y = 0; c->w = sw; c->h = sh; }
    XMoveResizeWindow(dpy, c->win, c->x, c->y, c->w, c->h);
    send_configure(c);
}

static void raise_client(Client *c)
{
    XRaiseWindow(dpy, c->win);
    for (GList *l = clients; l; l = l->next) {                  /* dialogs stay above their parent */
        Client *t = l->data;
        if (t != c && t->transient_for == c->win) XRaiseWindow(dpy, t->win);
    }
    for (GList *l = clients; l; l = l->next)                    /* notifications stay on top of everything */
        if (((Client *)l->data)->type == T_NOTIFY) XRaiseWindow(dpy, ((Client *)l->data)->win);
}

static void set_active(Client *c)
{
    Window w = c ? c->win : None;
    XChangeProperty(dpy, root, ATOM(_NET_ACTIVE_WINDOW), XA_WINDOW, 32, PropModeReplace, (unsigned char *)&w, 1);
}

static void focus_client(Client *c)
{
    if (!c) { XSetInputFocus(dpy, root, RevertToPointerRoot, CurrentTime); set_active(NULL); return; }
    if (c->input_hint) XSetInputFocus(dpy, c->win, RevertToPointerRoot, CurrentTime);
    if (c->take_focus) {
        XEvent e = { .xclient = { .type = ClientMessage, .window = c->win, .message_type = ATOM(WM_PROTOCOLS), .format = 32 } };
        e.xclient.data.l[0] = ATOM(WM_TAKE_FOCUS);
        e.xclient.data.l[1] = CurrentTime;
        XSendEvent(dpy, c->win, False, NoEventMask, &e);
    }
    GList *link = g_list_find(clients, c);
    if (link) { clients = g_list_remove_link(clients, link); clients = g_list_concat(link, clients); }
    for (GList *l = clients; l; l = l->next) update_net_wm_state(l->data, l->data == c);
    set_active(c);
}

static gboolean focusable(Client *c) { return c->type != T_NOTIFY && c->type != T_DOCK && c->type != T_SPLASH; }

static Client *next_focus_target(Client *skip)
{
    for (GList *l = clients; l; l = l->next) if (l->data != skip && focusable(l->data)) return l->data;
    return NULL;
}

static void close_client(Client *c)
{
    if (c->delete_ok) {
        XEvent e = { .xclient = { .type = ClientMessage, .window = c->win, .message_type = ATOM(WM_PROTOCOLS), .format = 32 } };
        e.xclient.data.l[0] = ATOM(WM_DELETE_WINDOW);
        e.xclient.data.l[1] = CurrentTime;
        XSendEvent(dpy, c->win, False, NoEventMask, &e);
    } else
        XKillClient(dpy, c->win);
}

/* ------------------------------------------------------------ manage / unmanage */

static void manage(Window w)
{
    XWindowAttributes wa;
    if (find_client(w) || w == root || w == check_win) return;
    if (!XGetWindowAttributes(dpy, w, &wa) || wa.override_redirect) return;

    Client *c = g_new0(Client, 1);
    c->win = w;
    c->input_hint = TRUE;
    c->x = wa.x; c->y = wa.y; c->w = wa.width; c->h = wa.height;
    c->type = window_type(w);
    Window tf = None;
    if (XGetTransientForHint(dpy, w, &tf) && tf && tf != root) { c->transient_for = tf; if (c->type == T_NORMAL) c->type = T_DIALOG; }
    if (c->type == T_DIALOG || c->type == T_SPLASH || c->type == T_NOTIFY) c->floating = TRUE;
    c->fullscreen = has_atom(w, ATOM(_NET_WM_STATE), ATOM(_NET_WM_STATE_FULLSCREEN));

    XSizeHints sz; long supplied;
    if (XGetWMNormalHints(dpy, w, &sz, &supplied) && (sz.flags & PMinSize) && (sz.flags & PMaxSize) &&
        sz.min_width == sz.max_width && sz.min_height == sz.max_height && !c->fullscreen)
        c->floating = TRUE;                         /* not resizable: centre it, don't stretch it */

    Atom *protos = NULL; int np = 0;
    if (XGetWMProtocols(dpy, w, &protos, &np)) {
        for (int i = 0; i < np; i++) {
            if (protos[i] == ATOM(WM_DELETE_WINDOW)) c->delete_ok = TRUE;
            if (protos[i] == ATOM(WM_TAKE_FOCUS)) c->take_focus = TRUE;
        }
        XFree(protos);
    }
    XWMHints *h = XGetWMHints(dpy, w);
    if (h) { if (h->flags & InputHint) c->input_hint = h->input; XFree(h); }
    if (c->take_focus && !c->input_hint) c->input_hint = FALSE;

    XSetWindowBorderWidth(dpy, w, 0);
    XSelectInput(dpy, w, PropertyChangeMask | StructureNotifyMask | FocusChangeMask);
    XGrabButton(dpy, AnyButton, AnyModifier, w, False, ButtonPressMask, GrabModeSync, GrabModeAsync, None, None);
    long ext[4] = { 0, 0, 0, 0 };
    set_cardinals(w, ATOM(_NET_FRAME_EXTENTS), ext, 4);

    apply_geometry(c);
    XMapWindow(dpy, w);
    set_wm_state(w, NormalState);
    clients = g_list_prepend(clients, c);
    update_net_wm_state(c, FALSE);
    raise_client(c);
    if (focusable(c) || c->type == T_SPLASH) { if (focusable(c)) focus_client(c); }
    update_client_lists();
    logf_("manage 0x%lx type=%d floating=%d fullscreen=%d %dx%d", w, c->type, c->floating, c->fullscreen, c->w, c->h);
}

static void unmanage(Window w, gboolean destroyed)
{
    Client *c = find_client(w);
    if (!c) return;
    gboolean was_front = clients && clients->data == c;
    clients = g_list_remove(clients, c);
    if (!destroyed) set_wm_state(w, WithdrawnState);
    g_free(c);
    if (was_front || !clients) {
        Client *n = next_focus_target(NULL);
        if (n) { raise_client(n); focus_client(n); } else focus_client(NULL);
    }
    update_client_lists();
    logf_("unmanage 0x%lx", w);
}

static void refit_all(void)
{
    for (GList *l = clients; l; l = l->next) apply_geometry(l->data);
    long geo[2] = { sw, sh }, wa[4] = { 0, 0, sw, sh };
    set_cardinals(root, ATOM(_NET_DESKTOP_GEOMETRY), geo, 2);
    set_cardinals(root, ATOM(_NET_WORKAREA), wa, 4);
}

/* ------------------------------------------------------------------- events */

static void cycle(int dir)
{
    GList *cand = NULL;
    for (GList *l = clients; l; l = l->next) if (focusable(l->data)) cand = g_list_append(cand, l->data);
    if (g_list_length(cand) > 1) {
        Client *t = dir > 0 ? g_list_nth_data(cand, 1) : g_list_last(cand)->data;
        raise_client(t);
        focus_client(t);
    }
    g_list_free(cand);
}

static void on_map_request(XMapRequestEvent *e)
{
    Client *c = find_client(e->window);
    if (c) { XMapWindow(dpy, c->win); raise_client(c); focus_client(c); }
    else manage(e->window);
}

static void on_configure_request(XConfigureRequestEvent *e)
{
    Client *c = find_client(e->window);
    if (!c) {                                         /* not ours yet: let it do what it wants */
        XWindowChanges wc = { .x = e->x, .y = e->y, .width = e->width, .height = e->height,
            .border_width = e->border_width, .sibling = e->above, .stack_mode = e->detail };
        XConfigureWindow(dpy, e->window, e->value_mask, &wc);
        return;
    }
    if (c->floating && !c->fullscreen && c->type != T_DOCK) {
        if (e->value_mask & CWWidth) c->w = e->width;
        if (e->value_mask & CWHeight) c->h = e->height;
        apply_geometry(c);
    } else
        send_configure(c);
}

static void on_client_message(XClientMessageEvent *e)
{
    Client *c = find_client(e->window);
    Atom m = e->message_type;
    if (m == ATOM(_NET_REQUEST_FRAME_EXTENTS)) {
        long ext[4] = { 0, 0, 0, 0 };
        set_cardinals(e->window, ATOM(_NET_FRAME_EXTENTS), ext, 4);
    } else if (!c) return;
    else if (m == ATOM(_NET_ACTIVE_WINDOW)) { raise_client(c); if (focusable(c)) focus_client(c); }
    else if (m == ATOM(_NET_CLOSE_WINDOW)) close_client(c);
    else if (m == ATOM(_NET_WM_STATE)) {
        long act = e->data.l[0];
        for (int i = 1; i <= 2; i++) {
            Atom p = (Atom)e->data.l[i];
            if (p == ATOM(_NET_WM_STATE_FULLSCREEN)) {
                c->fullscreen = act == 1 ? TRUE : act == 0 ? FALSE : !c->fullscreen;
                apply_geometry(c);
                update_net_wm_state(c, clients && clients->data == c);
            }
        }
    }
}

static void on_key(XKeyEvent *e)
{
    KeySym ks = XkbKeycodeToKeysym(dpy, e->keycode, 0, (e->state & ShiftMask) ? 1 : 0);
    if (ks == XK_ISO_Left_Tab) ks = XK_Tab;
    Client *f = clients && ((Client *)clients->data) ? clients->data : NULL;
    if (ks == XK_Tab) cycle((e->state & ShiftMask) ? -1 : 1);
    else if (ks == XK_F4 && f) close_client(f);
}

static void grab_keys(void)
{
    static const unsigned lockmods[] = { 0, LockMask, Mod2Mask, LockMask | Mod2Mask };
    KeyCode tab = XKeysymToKeycode(dpy, XK_Tab), f4 = XKeysymToKeycode(dpy, XK_F4);
    for (unsigned i = 0; i < 4; i++) {
        XGrabKey(dpy, tab, Mod1Mask | lockmods[i], root, True, GrabModeAsync, GrabModeAsync);
        XGrabKey(dpy, tab, Mod1Mask | ShiftMask | lockmods[i], root, True, GrabModeAsync, GrabModeAsync);
        XGrabKey(dpy, f4, Mod1Mask | lockmods[i], root, True, GrabModeAsync, GrabModeAsync);
    }
}

static void handle(XEvent *e)
{
    switch (e->type) {
    case MapRequest: on_map_request(&e->xmaprequest); break;
    case ConfigureRequest: on_configure_request(&e->xconfigurerequest); break;
    case UnmapNotify: if (find_client(e->xunmap.window)) unmanage(e->xunmap.window, FALSE); break;
    case DestroyNotify: unmanage(e->xdestroywindow.window, TRUE); break;
    case ClientMessage: on_client_message(&e->xclient); break;
    case KeyPress: on_key(&e->xkey); break;
    case ButtonPress: {
        Client *c = find_client(e->xbutton.window);
        if (c && focusable(c)) { raise_client(c); focus_client(c); }
        XAllowEvents(dpy, ReplayPointer, CurrentTime);
        break;
    }
    case ConfigureNotify:
        if (e->xconfigure.window == root && (e->xconfigure.width != sw || e->xconfigure.height != sh)) {
            sw = e->xconfigure.width; sh = e->xconfigure.height;
            logf_("screen is now %dx%d", sw, sh);
            refit_all();
        }
        break;
    default: break;
    }
}

/* -------------------------------------------------------------------- setup */

static void setup_root_properties(void)
{
    check_win = XCreateSimpleWindow(dpy, root, -10, -10, 1, 1, 0, 0, 0);
    XChangeProperty(dpy, check_win, ATOM(_NET_SUPPORTING_WM_CHECK), XA_WINDOW, 32, PropModeReplace, (unsigned char *)&check_win, 1);
    XChangeProperty(dpy, check_win, ATOM(_NET_WM_NAME), ATOM(UTF8_STRING), 8, PropModeReplace, (unsigned char *)"sxmbu-wm", 8);
    XChangeProperty(dpy, root, ATOM(_NET_SUPPORTING_WM_CHECK), XA_WINDOW, 32, PropModeReplace, (unsigned char *)&check_win, 1);
    XChangeProperty(dpy, root, ATOM(_NET_WM_NAME), ATOM(UTF8_STRING), 8, PropModeReplace, (unsigned char *)"sxmbu-wm", 8);
    Atom sup[] = { ATOM(_NET_SUPPORTED), ATOM(_NET_SUPPORTING_WM_CHECK), ATOM(_NET_CLIENT_LIST), ATOM(_NET_CLIENT_LIST_STACKING),
        ATOM(_NET_ACTIVE_WINDOW), ATOM(_NET_NUMBER_OF_DESKTOPS), ATOM(_NET_CURRENT_DESKTOP), ATOM(_NET_DESKTOP_GEOMETRY),
        ATOM(_NET_DESKTOP_VIEWPORT), ATOM(_NET_WORKAREA), ATOM(_NET_CLOSE_WINDOW), ATOM(_NET_WM_STATE),
        ATOM(_NET_WM_STATE_FULLSCREEN), ATOM(_NET_WM_STATE_FOCUSED), ATOM(_NET_WM_WINDOW_TYPE), ATOM(_NET_FRAME_EXTENTS),
        ATOM(_NET_REQUEST_FRAME_EXTENTS) };
    XChangeProperty(dpy, root, ATOM(_NET_SUPPORTED), XA_ATOM, 32, PropModeReplace, (unsigned char *)sup, G_N_ELEMENTS(sup));
    long one = 1, zero = 0, vp[2] = { 0, 0 };
    set_cardinals(root, ATOM(_NET_NUMBER_OF_DESKTOPS), &one, 1);
    set_cardinals(root, ATOM(_NET_CURRENT_DESKTOP), &zero, 1);
    set_cardinals(root, ATOM(_NET_DESKTOP_VIEWPORT), vp, 2);
    refit_all();
    update_client_lists();
    set_active(NULL);
}

int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    debug = g_getenv("SXMBU_WM_DEBUG") != NULL;
    dpy = XOpenDisplay(NULL);
    if (!dpy) { fprintf(stderr, "sxmbu-wm: cannot open the X display\n"); return 1; }
    screen = DefaultScreen(dpy);
    root = RootWindow(dpy, screen);
    sw = DisplayWidth(dpy, screen);
    sh = DisplayHeight(dpy, screen);
#define A(n) at[AT_##n] = XInternAtom(dpy, #n, False);
    ATOMS
#undef A
    XSetErrorHandler(xerror);
    XSelectInput(dpy, root, SubstructureRedirectMask | SubstructureNotifyMask | StructureNotifyMask | PropertyChangeMask);
    XSync(dpy, False);
    if (other_wm) { fprintf(stderr, "sxmbu-wm: another window manager is already running\n"); return 1; }

    struct sigaction sa = { .sa_handler = on_signal };
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);

    XSetWindowBackground(dpy, root, BlackPixel(dpy, screen));
    XDefineCursor(dpy, root, XCreateFontCursor(dpy, XC_left_ptr));
    XClearWindow(dpy, root);
    setup_root_properties();
    grab_keys();

    Window r, p, *kids = NULL;
    unsigned nk = 0;
    if (XQueryTree(dpy, root, &r, &p, &kids, &nk)) {               /* adopt windows that already exist */
        for (unsigned i = 0; i < nk; i++) {
            XWindowAttributes wa;
            if (XGetWindowAttributes(dpy, kids[i], &wa) && wa.map_state == IsViewable && !wa.override_redirect) manage(kids[i]);
        }
        if (kids) XFree(kids);
    }
    XSync(dpy, False);
    const char *ready = g_getenv("SXMBU_WM_READY");
    if (ready && *ready) { FILE *f = fopen(ready, "w"); if (f) fclose(f); }
    logf_("ready, screen %dx%d", sw, sh);

    int fd = ConnectionNumber(dpy);
    while (!quit_flag) {
        while (XPending(dpy)) {
            XEvent e;
            XNextEvent(dpy, &e);
            handle(&e);
        }
        struct pollfd pf = { fd, POLLIN, 0 };
        if (poll(&pf, 1, 500) < 0 && errno != EINTR) break;
    }
    if (ready && *ready) unlink(ready);
    XCloseDisplay(dpy);
    return 0;
}
