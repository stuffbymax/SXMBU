/* Test client for sxmbu-wm: creates one window of a given kind and reports events.
 *   wm-client normal|fixed|dialog|popup|fullscreen W H [parent-window-id]
 * Prints "ID=0x..." once mapped, "DELETE" if asked to close (then exits). */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    if (argc < 4) { fprintf(stderr, "usage: %s kind W H [parent]\n", argv[0]); return 2; }
    const char *kind = argv[1];
    int w = atoi(argv[2]), h = atoi(argv[3]);
    Display *d = XOpenDisplay(NULL);
    if (!d) return 1;
    int s = DefaultScreen(d);
    XSetWindowAttributes a = { .override_redirect = !strcmp(kind, "popup"), .event_mask = StructureNotifyMask | FocusChangeMask | KeyPressMask,
        .background_pixel = WhitePixel(d, s) };
    int x = !strcmp(kind, "popup") ? 50 : 0, y = !strcmp(kind, "popup") ? 60 : 0;
    Window win = XCreateWindow(d, RootWindow(d, s), x, y, w, h, 0, CopyFromParent, InputOutput, CopyFromParent,
        CWOverrideRedirect | CWEventMask | CWBackPixel, &a);
    XStoreName(d, win, kind);
    Atom del = XInternAtom(d, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(d, win, &del, 1);
    Atom wtype = XInternAtom(d, "_NET_WM_WINDOW_TYPE", False);
    if (!strcmp(kind, "fixed") || !strcmp(kind, "fullscreen")) {
        XSizeHints sz = { .flags = PMinSize | PMaxSize, .min_width = w, .max_width = w, .min_height = h, .max_height = h };
        XSetWMNormalHints(d, win, &sz);
    }
    if (!strcmp(kind, "dialog")) {
        Atom t = XInternAtom(d, "_NET_WM_WINDOW_TYPE_DIALOG", False);
        XChangeProperty(d, win, wtype, XA_ATOM, 32, PropModeReplace, (unsigned char *)&t, 1);
        if (argc > 4) XSetTransientForHint(d, win, (Window)strtoul(argv[4], NULL, 0));
    }
    if (!strcmp(kind, "fullscreen")) {
        Atom f = XInternAtom(d, "_NET_WM_STATE_FULLSCREEN", False);
        XChangeProperty(d, win, XInternAtom(d, "_NET_WM_STATE", False), XA_ATOM, 32, PropModeReplace, (unsigned char *)&f, 1);
    }
    XMapWindow(d, win);
    for (;;) {
        XEvent e;
        XNextEvent(d, &e);
        if (e.type == MapNotify && e.xmap.window == win) { printf("ID=0x%lx\n", win); fflush(stdout); }
        else if (e.type == FocusIn) { printf("FOCUS_IN\n"); fflush(stdout); }
        else if (e.type == ClientMessage && (Atom)e.xclient.data.l[0] == del) { printf("DELETE\n"); fflush(stdout); return 0; }
    }
}
