/*
 * sgbu-dm - the SGBU login manager daemon (replaces TTY1 autologin).
 *
 * Runs as root. It:
 *   1. starts the X server on the configured VT with a private MIT cookie,
 *   2. runs sgbu-greeter (GTK3, PS3 style user select) as an UNPRIVILEGED user
 *      and talks to it over a socketpair (the greeter never sees PAM),
 *   3. authenticates with PAM in a forked worker, then opens a PAM session
 *      (pam_systemd / elogind register it), drops privileges and runs the
 *      session script (sgbu-session by default),
 *   4. when the session ends, tears X down and starts over.
 *
 * Protocol (dm -> greeter, text lines):
 *   USER <name>\t<display>\t<avatar_len>\n<avatar bytes>
 *   SESSION <key>\t<name>\n      LAST <name>\n      CAN <poweroff> <reboot> <suspend>\n
 *   DONE\n    then replies:  OK\n | FAIL <message>\n
 * (greeter -> dm)   AUTH <user> <session-key> <pwlen>\n<pw bytes>   |   POWER <poweroff|reboot|suspend>\n
 */
#define _GNU_SOURCE
#include <glib.h>
#include <glib/gstdio.h>
#include <security/pam_appl.h>
#include <pwd.h>
#include <grp.h>
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <poll.h>
#include <errno.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>

typedef struct {
    char *xserver, *xargs, *greeter, *greeter_args, *greeter_user, *session, *pam, *pam_auto,
         *autologin, *mapper, *display, *auth_dir, *state_dir, *xsessions;
    int vt, min_uid;
    gboolean xvt, once;
    char **hidden;
} Conf;

static Conf C;
static char *conf_path_g;
static volatile sig_atomic_t stop_flag;
static pid_t x_pid, greeter_pid, mapper_pid, worker_pid;

typedef struct { char *name, *disp, *home; uid_t uid; guchar *avatar; gsize avlen; } User;
typedef struct { char *key, *name, *exec; } Sess;

static void dm_log(const char *fmt, ...) G_GNUC_PRINTF(1, 2);
static void dm_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char *m = g_strdup_vprintf(fmt, ap);
    va_end(ap);
    fprintf(stderr, "sgbu-dm: %s\n", m);
    g_free(m);
}

static void on_signal(int sig) { (void)sig; stop_flag = 1; }
/* X sends SIGUSR1 to its parent when ready (if it started with SIGUSR1 ignored); we poll the socket instead */
static void on_usr1(int sig) { (void)sig; }

/* ------------------------------------------------------------------ config */

static char *kf_str(GKeyFile *kf, const char *k, const char *def)
{
    char *v = g_key_file_get_string(kf, "login", k, NULL);
    if (!v) return g_strdup(def);
    g_strstrip(v);
    return v;
}

static void load_conf(const char *path)
{
    GKeyFile *kf = g_key_file_new();
    if (!g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL))
        dm_log("no config at %s, using defaults", path);
    C.xserver = kf_str(kf, "xserver", "/usr/bin/Xorg");
    C.xargs = kf_str(kf, "xserver_args", "-nolisten tcp -background none");
    C.greeter = kf_str(kf, "greeter", "/usr/local/bin/sgbu-greeter");
    C.greeter_args = kf_str(kf, "greeter_args", "");
    C.greeter_user = kf_str(kf, "greeter_user", "sgbu-greeter");
    C.session = kf_str(kf, "session", "/usr/local/bin/sgbu-session");
    C.pam = kf_str(kf, "pam_service", "sgbu");
    C.pam_auto = kf_str(kf, "pam_autologin_service", "sgbu-autologin");
    C.autologin = kf_str(kf, "autologin_user", "");
    C.mapper = kf_str(kf, "mapper", "/usr/local/bin/gamepad_to_keys.py");
    C.display = kf_str(kf, "display", ":0");
    C.auth_dir = kf_str(kf, "auth_dir", "/run/sgbu");
    C.state_dir = kf_str(kf, "state_dir", "/var/lib/sgbu");
    C.xsessions = kf_str(kf, "xsessions_dir", "/usr/share/xsessions");
    C.vt = g_key_file_get_integer(kf, "login", "vt", NULL);
    if (C.vt <= 0) C.vt = 1;
    C.min_uid = g_key_file_has_key(kf, "login", "min_uid", NULL) ? g_key_file_get_integer(kf, "login", "min_uid", NULL) : 1000;
    C.xvt = !g_key_file_has_key(kf, "login", "xserver_vt", NULL) || g_key_file_get_boolean(kf, "login", "xserver_vt", NULL);
    C.once = g_getenv("SGBU_DM_ONCE") != NULL;
    char *h = kf_str(kf, "hidden_users", "");
    C.hidden = g_strsplit_set(h, ", ", -1);
    g_free(h);
    g_key_file_free(kf);
}

/* ------------------------------------------------------------------- X */

static void put16(GByteArray *a, guint16 v) { guint8 b[2] = { v >> 8, v & 255 }; g_byte_array_append(a, b, 2); }
static void putstr(GByteArray *a, const void *s, guint16 n) { put16(a, n); g_byte_array_append(a, s, n); }

static gboolean xauth_write(const char *path, uid_t uid, gid_t gid, const guchar *cookie)
{
    char host[256] = "localhost";
    gethostname(host, sizeof host - 1);
    const char *num = C.display[0] == ':' ? C.display + 1 : C.display;
    char *n = g_strndup(num, strcspn(num, "."));
    GByteArray *a = g_byte_array_new();
    put16(a, 256);                                  /* FamilyLocal */
    putstr(a, host, strlen(host));
    putstr(a, n, strlen(n));
    putstr(a, "MIT-MAGIC-COOKIE-1", 18);
    putstr(a, cookie, 16);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    gboolean ok = fd >= 0 && write(fd, a->data, a->len) == (ssize_t)a->len && fchown(fd, uid, gid) == 0;
    if (fd >= 0) close(fd);
    g_byte_array_free(a, TRUE);
    g_free(n);
    return ok;
}

static char *xsock_path(void)
{
    const char *num = C.display[0] == ':' ? C.display + 1 : C.display;
    char *n = g_strndup(num, strcspn(num, "."));
    char *p = g_strdup_printf("/tmp/.X11-unix/X%s", n);
    g_free(n);
    return p;
}

static gboolean x_ready(void)
{
    char *p = xsock_path();
    struct sockaddr_un sa = { .sun_family = AF_UNIX };
    g_strlcpy(sa.sun_path, p, sizeof sa.sun_path);
    g_free(p);
    int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    gboolean ok = s >= 0 && connect(s, (struct sockaddr *)&sa, sizeof sa) == 0;
    if (s >= 0) close(s);
    return ok;
}

static void xmb_sleep_ms(int ms) { struct timespec t = { ms / 1000, (ms % 1000) * 1000000L }; nanosleep(&t, NULL); }

static struct passwd *greeter_pw(void)
{
    struct passwd *pw = getpwnam(C.greeter_user);
    return pw ? pw : getpwnam("nobody");
}

static gboolean start_x(void)
{
    struct passwd *gp = greeter_pw();
    if (!gp) { dm_log("no greeter user (%s) and no 'nobody'", C.greeter_user); return FALSE; }
    g_mkdir_with_parents(C.auth_dir, 0755);
    chmod(C.auth_dir, 0755);
    guchar cookie[16];
    int r = open("/dev/urandom", O_RDONLY);
    if (r < 0 || read(r, cookie, 16) != 16) { dm_log("cannot read /dev/urandom"); return FALSE; }
    close(r);
    char *rootf = g_build_filename(C.auth_dir, "xauth", NULL), *grf = g_build_filename(C.auth_dir, "xauth-greeter", NULL);
    gboolean ok = xauth_write(rootf, 0, 0, cookie) && xauth_write(grf, gp->pw_uid, gp->pw_gid, cookie);
    if (!ok) { dm_log("cannot write X authority files in %s", C.auth_dir); g_free(rootf); g_free(grf); return FALSE; }

    GPtrArray *argv = g_ptr_array_new_with_free_func(g_free);
    char **xs = NULL, **xa = NULL;
    if (!g_shell_parse_argv(C.xserver, NULL, &xs, NULL)) { dm_log("bad xserver setting"); return FALSE; }
    for (int i = 0; xs[i]; i++) g_ptr_array_add(argv, g_strdup(xs[i]));
    g_ptr_array_add(argv, g_strdup(C.display));
    if (C.xvt) g_ptr_array_add(argv, g_strdup_printf("vt%d", C.vt));
    g_ptr_array_add(argv, g_strdup("-auth"));
    g_ptr_array_add(argv, g_strdup(rootf));
    if (g_shell_parse_argv(C.xargs, NULL, &xa, NULL))
        for (int i = 0; xa[i]; i++) g_ptr_array_add(argv, g_strdup(xa[i]));
    g_ptr_array_add(argv, NULL);

    x_pid = fork();
    if (x_pid == 0) {
        signal(SIGUSR1, SIG_IGN);       /* X signals readiness via SIGUSR1 if ignored */
        execvp(argv->pdata[0], (char **)argv->pdata);
        _exit(127);
    }
    g_strfreev(xs); g_strfreev(xa);
    g_ptr_array_free(argv, TRUE);
    g_free(rootf); g_free(grf);
    for (int i = 0; i < 300 && !stop_flag; i++) {      /* wait up to 30 s */
        int st;
        if (waitpid(x_pid, &st, WNOHANG) == x_pid) { dm_log("X server exited early (status %d)", st); x_pid = 0; return FALSE; }
        if (x_ready()) { xmb_sleep_ms(300); return TRUE; }
        xmb_sleep_ms(100);
    }
    return FALSE;
}

static void kill_wait(pid_t *p, int sig)
{
    if (*p <= 0) return;
    kill(*p, sig);
    for (int i = 0; i < 40; i++) {
        if (waitpid(*p, NULL, WNOHANG) == *p) { *p = 0; return; }
        xmb_sleep_ms(100);
    }
    kill(*p, SIGKILL);
    waitpid(*p, NULL, 0);
    *p = 0;
}

static void stop_x(void) { kill_wait(&x_pid, SIGTERM); }

/* -------------------------------------------------------------- users etc. */

static gboolean user_hidden(const char *n)
{
    for (int i = 0; C.hidden && C.hidden[i]; i++) if (*C.hidden[i] && !strcmp(C.hidden[i], n)) return TRUE;
    return FALSE;
}

static guchar *read_avatar(const User *u, gsize *len)
{
    char *cands[3] = { g_build_filename(u->home, ".face", NULL), g_build_filename(u->home, ".face.icon", NULL),
        g_strdup_printf("/var/lib/AccountsService/icons/%s", u->name) };
    guchar *res = NULL;
    for (int i = 0; i < 3 && !res; i++) {
        struct stat st;
        /* never follow symlinks as root: a user could point .face at /etc/shadow */
        if (lstat(cands[i], &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size < 2 * 1024 * 1024 &&
            st.st_uid == u->uid) {
            gchar *data = NULL;
            if (g_file_get_contents(cands[i], &data, len, NULL)) {
                if (*len > 8 && (!memcmp(data, "\x89PNG", 4) || !memcmp(data, "\xff\xd8\xff", 3))) res = (guchar *)data;
                else g_free(data);
            }
        }
        g_free(cands[i]);
    }
    return res;
}

static int cmp_user(gconstpointer a, gconstpointer b) { return g_ascii_strcasecmp((*(User **)a)->name, (*(User **)b)->name); }

static GPtrArray *list_users(void)
{
    GPtrArray *a = g_ptr_array_new();
    struct passwd *pw;
    setpwent();
    while ((pw = getpwent())) {
        if ((int)pw->pw_uid < C.min_uid || pw->pw_uid >= 60000 || user_hidden(pw->pw_name)) continue;
        const char *sh = pw->pw_shell ? pw->pw_shell : "";
        if (g_str_has_suffix(sh, "nologin") || g_str_has_suffix(sh, "/false")) continue;
        User *u = g_new0(User, 1);
        u->name = g_strdup(pw->pw_name);
        char *gecos = pw->pw_gecos ? g_strndup(pw->pw_gecos, strcspn(pw->pw_gecos, ",")) : NULL;
        u->disp = gecos && *gecos ? gecos : g_strdup(pw->pw_name);
        if (gecos && !*gecos) g_free(gecos);
        u->home = g_strdup(pw->pw_dir);
        u->uid = pw->pw_uid;
        u->avatar = read_avatar(u, &u->avlen);
        g_ptr_array_add(a, u);
    }
    endpwent();
    g_ptr_array_sort(a, cmp_user);
    return a;
}

static void user_free(gpointer p) { User *u = p; g_free(u->name); g_free(u->disp); g_free(u->home); g_free(u->avatar); g_free(u); }

static gboolean exec_available(const char *ex)
{
    char **argv = NULL;
    gboolean ok = FALSE;
    if (g_shell_parse_argv(ex, NULL, &argv, NULL) && argv[0]) {
        if (argv[0][0] == '/') ok = g_file_test(argv[0], G_FILE_TEST_IS_EXECUTABLE);
        else { char *p = g_find_program_in_path(argv[0]); ok = p != NULL; g_free(p); }
    }
    g_strfreev(argv);
    return ok;
}

static GPtrArray *list_sessions(void)
{
    GPtrArray *a = g_ptr_array_new();
    Sess *d = g_new0(Sess, 1);
    d->key = g_strdup("sgbu"); d->name = g_strdup("SXMBU"); d->exec = g_strdup(C.session);
    g_ptr_array_add(a, d);
    GDir *dir = g_dir_open(C.xsessions, 0, NULL);
    const char *n;
    while (dir && (n = g_dir_read_name(dir))) {
        if (!g_str_has_suffix(n, ".desktop")) continue;
        char *p = g_build_filename(C.xsessions, n, NULL);
        GKeyFile *kf = g_key_file_new();
        if (g_key_file_load_from_file(kf, p, G_KEY_FILE_NONE, NULL) &&
            !g_key_file_get_boolean(kf, "Desktop Entry", "NoDisplay", NULL) &&
            !g_key_file_get_boolean(kf, "Desktop Entry", "Hidden", NULL)) {
            char *ex = g_key_file_get_string(kf, "Desktop Entry", "Exec", NULL);
            char *nm = g_key_file_get_locale_string(kf, "Desktop Entry", "Name", NULL, NULL);
            char *try = g_key_file_get_string(kf, "Desktop Entry", "TryExec", NULL);
            gboolean ok = ex && nm && (!try || g_find_program_in_path(try));
            if (ok) {
                Sess *s = g_new0(Sess, 1);
                s->key = g_strndup(n, strlen(n) - 8);
                s->name = g_strdelimit(nm, "\t\n", ' '); nm = NULL;
                s->exec = ex; ex = NULL;
                g_ptr_array_add(a, s);
            }
            g_free(ex); g_free(nm); g_free(try);
        }
        g_key_file_free(kf);
        g_free(p);
    }
    if (dir) g_dir_close(dir);
    /* custom entries for window managers without a .desktop file:  [session-<key>] name= exec= */
    GKeyFile *ckf = g_key_file_new();
    if (conf_path_g && g_key_file_load_from_file(ckf, conf_path_g, G_KEY_FILE_NONE, NULL)) {
        gsize ng = 0;
        char **groups = g_key_file_get_groups(ckf, &ng);
        for (gsize i = 0; i < ng; i++) {
            if (!g_str_has_prefix(groups[i], "session-") || !groups[i][8]) continue;
            char *nm = g_key_file_get_string(ckf, groups[i], "name", NULL), *ex = g_key_file_get_string(ckf, groups[i], "exec", NULL);
            gboolean dup = FALSE;
            for (guint k = 0; k < a->len; k++) if (!strcmp(((Sess *)a->pdata[k])->key, groups[i] + 8)) dup = TRUE;
            if (nm && ex && !dup && exec_available(ex)) {
                Sess *se = g_new0(Sess, 1);
                se->key = g_strdup(groups[i] + 8);
                se->name = g_strdelimit(nm, "\t\n", ' '); nm = NULL;
                se->exec = ex; ex = NULL;
                g_ptr_array_add(a, se);
            }
            g_free(nm); g_free(ex);
        }
        g_strfreev(groups);
    }
    g_key_file_free(ckf);
    return a;
}

static gboolean session_exists(GPtrArray *a, const char *key)
{
    for (guint i = 0; i < a->len; i++) if (!strcmp(((Sess *)a->pdata[i])->key, key)) return TRUE;
    return FALSE;
}

static Sess *find_session(GPtrArray *a, const char *key)
{
    for (guint i = 0; i < a->len; i++) if (!strcmp(((Sess *)a->pdata[i])->key, key)) return a->pdata[i];
    return a->pdata[0];
}

static char *last_user_path(void) { return g_build_filename(C.state_dir, "last-user", NULL); }
static void save_user_session(const char *user, const char *key)
{
    g_mkdir_with_parents(C.state_dir, 0755);
    char *n = g_strdup_printf("session-%s", user), *p = g_build_filename(C.state_dir, n, NULL);
    g_file_set_contents(p, key, -1, NULL);
    g_free(n); g_free(p);
}
static char *load_user_session(const char *user)
{
    char *n = g_strdup_printf("session-%s", user), *p = g_build_filename(C.state_dir, n, NULL), *c = NULL;
    if (g_file_get_contents(p, &c, NULL, NULL)) g_strstrip(c);
    g_free(n); g_free(p);
    return c;
}
static void save_last_user(const char *u)
{
    g_mkdir_with_parents(C.state_dir, 0755);
    char *p = last_user_path();
    g_file_set_contents(p, u, -1, NULL);
    g_free(p);
}

/* ---------------------------------------------------------------- I/O utils */

static gboolean write_all(int fd, const void *buf, size_t n)
{
    const char *p = buf;
    while (n) {
        ssize_t w = write(fd, p, n);
        if (w < 0) { if (errno == EINTR) continue; return FALSE; }
        p += w; n -= w;
    }
    return TRUE;
}
static void send_line(int fd, const char *fmt, ...) G_GNUC_PRINTF(2, 3);
static void send_line(int fd, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char *m = g_strdup_vprintf(fmt, ap);
    va_end(ap);
    write_all(fd, m, strlen(m));
    g_free(m);
}

static gboolean cmd_exists(const char *c) { char *p = g_find_program_in_path(c); g_free(p); return p != NULL; }

static void run_power(const char *what)
{
    if (strcmp(what, "poweroff") && strcmp(what, "reboot") && strcmp(what, "suspend")) return;
    pid_t p = fork();
    if (p == 0) {
        if (cmd_exists("systemctl")) execlp("systemctl", "systemctl", what, (char *)NULL);
        if (!strcmp(what, "suspend")) execlp("loginctl", "loginctl", "suspend", (char *)NULL);
        execlp(what, what, (char *)NULL);
        _exit(127);
    }
}

/* -------------------------------------------------------------- PAM worker */

typedef struct { const char *pw; } ConvData;

static int pam_conv_fn(int n, const struct pam_message **msg, struct pam_response **resp, void *ad)
{
    ConvData *cd = ad;
    struct pam_response *r = calloc(n, sizeof *r);
    if (!r) return PAM_BUF_ERR;
    for (int i = 0; i < n; i++)
        if (msg[i]->msg_style == PAM_PROMPT_ECHO_OFF || msg[i]->msg_style == PAM_PROMPT_ECHO_ON)
            r[i].resp = strdup(cd->pw ? cd->pw : "");
    *resp = r;
    return PAM_SUCCESS;
}

static char *locale_lang(void)
{
    char *t = NULL, *res = NULL;
    if (g_file_get_contents("/etc/locale.conf", &t, NULL, NULL) || g_file_get_contents("/etc/default/locale", &t, NULL, NULL)) {
        char **l = g_strsplit(t, "\n", -1);
        for (int i = 0; l[i] && !res; i++)
            if (g_str_has_prefix(l[i], "LANG=")) res = g_strdup(g_strdelimit(l[i] + 5, "\"'", ' '));
        g_strfreev(l);
        g_free(t);
    }
    if (res) g_strstrip(res);
    return res;
}

static void copy_xauth(const char *dest, uid_t uid, gid_t gid)
{
    char *src = g_build_filename(C.auth_dir, "xauth", NULL), *data = NULL;
    gsize len;
    if (g_file_get_contents(src, &data, &len, NULL)) {
        unlink(dest);
        int fd = open(dest, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
        if (fd >= 0) { if (write(fd, data, len) < 0) {} if (fchown(fd, uid, gid)) {} close(fd); }
        g_free(data);
    }
    g_free(src);
}

/* Runs in a forked child. Never returns. */
static void worker_main(int ctl, const char *user, const char *cmd, const char *password, gboolean autologin)
{
    const char *service = autologin ? C.pam_auto : C.pam;
    ConvData cd = { password };
    struct pam_conv conv = { pam_conv_fn, &cd };
    pam_handle_t *pamh = NULL;
    int rc = pam_start(service, user, &conv, &pamh);
    char tty[32];
    snprintf(tty, sizeof tty, "tty%d", C.vt);
    if (rc == PAM_SUCCESS) {
        pam_set_item(pamh, PAM_TTY, tty);
        pam_set_item(pamh, PAM_XDISPLAY, C.display);
        rc = autologin ? PAM_SUCCESS : pam_authenticate(pamh, 0);
        if (rc == PAM_SUCCESS) rc = pam_acct_mgmt(pamh, 0);
    }
    if (rc != PAM_SUCCESS) {
        const char *m = rc == PAM_NEW_AUTHTOK_REQD ? "Password expired - change it from a text console"
            : rc == PAM_ACCT_EXPIRED ? "This account has expired"
            : rc == PAM_MAXTRIES ? "Too many attempts" : autologin ? "Autologin failed" : "Incorrect password";
        send_line(ctl, "FAIL %s\n", m);
        if (pamh) pam_end(pamh, rc);
        _exit(1);
    }
    send_line(ctl, "OK\n");
    char go = 0;
    if (read(ctl, &go, 1) != 1 || go != 'G') { pam_end(pamh, rc); _exit(1); }

    struct passwd *pw = getpwnam(user);
    if (!pw) _exit(1);
    char env[128];
    pam_putenv(pamh, "XDG_SESSION_TYPE=x11");
    pam_putenv(pamh, "XDG_SESSION_CLASS=user");
    pam_putenv(pamh, "XDG_SEAT=seat0");
    snprintf(env, sizeof env, "XDG_VTNR=%d", C.vt);
    pam_putenv(pamh, env);
    pam_setcred(pamh, PAM_ESTABLISH_CRED);
    setsid();
    rc = pam_open_session(pamh, 0);
    if (rc != PAM_SUCCESS) { dm_log("pam_open_session failed for %s: %s", user, pam_strerror(pamh, rc)); pam_end(pamh, rc); _exit(1); }

    signal(SIGTERM, SIG_IGN);       /* we are the session leader: the session may be killed as a group, we must survive */
    signal(SIGHUP, SIG_IGN);
    char **penv = pam_getenvlist(pamh);
    const char *xdg_rt = NULL;
    for (int i = 0; penv && penv[i]; i++) if (g_str_has_prefix(penv[i], "XDG_RUNTIME_DIR=")) xdg_rt = penv[i] + 16;
    char *rt = xdg_rt ? g_strdup(xdg_rt) : g_strdup_printf("/run/user/%u", pw->pw_uid);
    if (!xdg_rt && !g_file_test(rt, G_FILE_TEST_IS_DIR)) {      /* no logind/elogind: make it ourselves */
        mkdir("/run/user", 0755);                    /* parent must be traversable by users */
        if (mkdir(rt, 0700) == 0 && chown(rt, pw->pw_uid, pw->pw_gid)) {}
    }
    char *xauth = g_strdup_printf("%s/sgbu-xauth", rt);
    if (!g_file_test(rt, G_FILE_TEST_IS_DIR)) { g_free(xauth); xauth = g_build_filename(pw->pw_dir, ".Xauthority", NULL); }
    copy_xauth(xauth, pw->pw_uid, pw->pw_gid);
    char *req = g_build_filename(rt, "sgbu-next-session", NULL);
    unlink(req);                    /* drop any stale request */

    pid_t sp = fork();
    if (sp == 0) {
        signal(SIGTERM, SIG_DFL);
        signal(SIGHUP, SIG_DFL);
        if (initgroups(user, pw->pw_gid) || setgid(pw->pw_gid) || setuid(pw->pw_uid)) _exit(1);
        if (chdir(pw->pw_dir)) { if (chdir("/")) {} }
        clearenv();
        setenv("HOME", pw->pw_dir, 1); setenv("USER", user, 1); setenv("LOGNAME", user, 1);
        setenv("SHELL", pw->pw_shell && *pw->pw_shell ? pw->pw_shell : "/bin/sh", 1);
        setenv("PATH", "/usr/local/sbin:/usr/local/bin:/usr/bin:/bin", 1);
        setenv("DISPLAY", C.display, 1);
        setenv("XAUTHORITY", xauth, 1);
        setenv("XDG_RUNTIME_DIR", rt, 1);
        setenv("XDG_SESSION_TYPE", "x11", 1);
        setenv("XDG_SEAT", "seat0", 1);
        char vt[16]; snprintf(vt, sizeof vt, "%d", C.vt); setenv("XDG_VTNR", vt, 1);
        char *lang = locale_lang();
        if (lang) { setenv("LANG", lang, 1); g_free(lang); }
        for (int i = 0; penv && penv[i]; i++) putenv(penv[i]);
        char *log = g_build_filename(pw->pw_dir, ".xsession-errors", NULL);
        int fd = open(log, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
        if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); close(fd); }
        int nul = open("/dev/null", O_RDONLY);
        if (nul >= 0) { dup2(nul, 0); close(nul); }
        for (int f = 3; f < 1024; f++) close(f);
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }
    int st = 0;
    while (waitpid(sp, &st, 0) < 0 && errno == EINTR) {}
    /* Did the user ask to switch to another desktop? (written to their runtime dir by the XMB or
     * sgbu-switch-session). Read as root but only accept a small regular file they own. */
    {
        int rfd = open(req, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
        if (rfd >= 0) {
            struct stat st;
            char buf[96] = { 0 };
            if (fstat(rfd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == pw->pw_uid && st.st_size > 0 && st.st_size < 64) {
                ssize_t n = read(rfd, buf, sizeof buf - 1);
                if (n > 0) {
                    g_strstrip(buf);
                    gboolean okk = *buf != 0;
                    for (char *c = buf; *c; c++) if (!g_ascii_isalnum(*c) && *c != '.' && *c != '_' && *c != '-') okk = FALSE;
                    if (okk) {
                        char *np = g_build_filename(C.auth_dir, "next-session", NULL);
                        char *body = g_strdup_printf("%s\n%s\n", user, buf);
                        g_file_set_contents(np, body, -1, NULL);
                        chmod(np, 0600);
                        g_free(np); g_free(body);
                    }
                }
            }
            close(rfd);
            unlink(req);
        }
    }
    /* the session leader exited: ask anything left in its process group to leave too */
    signal(SIGTERM, SIG_IGN);
    signal(SIGHUP, SIG_IGN);
    kill(-getpgrp(), SIGTERM);
    xmb_sleep_ms(300);
    pam_close_session(pamh, 0);
    pam_setcred(pamh, PAM_DELETE_CRED);
    pam_end(pamh, PAM_SUCCESS);
    unlink(xauth);
    g_free(req);
    _exit(WIFEXITED(st) ? WEXITSTATUS(st) : 1);
}

/* ------------------------------------------------------------ main cycle */

static void start_mapper(void)
{
    if (mapper_pid > 0 || !g_file_test(C.mapper, G_FILE_TEST_IS_EXECUTABLE)) return;
    mapper_pid = fork();
    if (mapper_pid == 0) {
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) { dup2(nul, 0); dup2(nul, 1); dup2(nul, 2); }
        execl(C.mapper, C.mapper, (char *)NULL);
        _exit(127);
    }
}

static pid_t start_greeter(int fd)
{
    struct passwd *gp = greeter_pw();
    pid_t p = fork();
    if (p == 0) {
        if (dup2(fd, 3) < 0) _exit(1);
        for (int f = 4; f < 1024; f++) close(f);
        if (initgroups(gp->pw_name, gp->pw_gid) || setgid(gp->pw_gid) || setuid(gp->pw_uid)) _exit(1);
        clearenv();
        char *xa = g_build_filename(C.auth_dir, "xauth-greeter", NULL);
        setenv("DISPLAY", C.display, 1);
        setenv("XAUTHORITY", xa, 1);
        setenv("HOME", "/", 1);
        setenv("PATH", "/usr/local/bin:/usr/bin:/bin", 1);
        setenv("GDK_BACKEND", "x11", 1);
        setenv("NO_AT_BRIDGE", "1", 1);
        setenv("GSETTINGS_BACKEND", "memory", 1);
        setenv("SGBU_FD", "3", 1);
        char *lang = locale_lang();
        if (lang) setenv("LANG", lang, 1);
        GPtrArray *argv = g_ptr_array_new();
        g_ptr_array_add(argv, C.greeter);
        char **extra = NULL;
        if (*C.greeter_args && g_shell_parse_argv(C.greeter_args, NULL, &extra, NULL))
            for (int i = 0; extra[i]; i++) g_ptr_array_add(argv, extra[i]);
        g_ptr_array_add(argv, NULL);
        execv(C.greeter, (char **)argv->pdata);
        _exit(127);
    }
    return p;
}

static void send_init(int fd, GPtrArray *users, GPtrArray *sess)
{
    for (guint i = 0; i < users->len; i++) {
        User *u = users->pdata[i];
        char *d = g_strdelimit(g_strdup(u->disp), "\t\n", ' ');
        send_line(fd, "USER %s\t%s\t%lu\n", u->name, d, (unsigned long)u->avlen);
        if (u->avlen) write_all(fd, u->avatar, u->avlen);
        g_free(d);
    }
    for (guint i = 0; i < sess->len; i++) {
        Sess *s = sess->pdata[i];
        send_line(fd, "SESSION %s\t%s\n", s->key, s->name);
    }
    for (guint i = 0; i < users->len; i++) {
        char *k = load_user_session(((User *)users->pdata[i])->name);
        if (k && *k && session_exists(sess, k)) send_line(fd, "USERSESSION %s\t%s\n", ((User *)users->pdata[i])->name, k);
        g_free(k);
    }
    char *lp = last_user_path(), *last = NULL;
    if (g_file_get_contents(lp, &last, NULL, NULL)) { g_strstrip(last); send_line(fd, "LAST %s\n", last); g_free(last); }
    g_free(lp);
    send_line(fd, "CAN %d %d %d\n", cmd_exists("systemctl") || cmd_exists("poweroff"),
        cmd_exists("systemctl") || cmd_exists("reboot"), cmd_exists("systemctl") || cmd_exists("loginctl"));
    send_line(fd, "DONE\n");
}

/* wait for the session worker to end; X dying or a stop request kills it */
static void wait_session(void)
{
    while (worker_pid > 0) {
        int st;
        pid_t p = waitpid(-1, &st, WNOHANG);
        if (p == worker_pid) { worker_pid = 0; break; }
        if (p == x_pid) { x_pid = 0; dm_log("X server died during session"); kill(-worker_pid, SIGTERM); kill(worker_pid, SIGTERM); }
        if (stop_flag) { kill(-worker_pid, SIGTERM); kill(worker_pid, SIGTERM); stop_flag = 0; /* just end the session */ kill_wait(&worker_pid, SIGTERM); stop_flag = 1; break; }
        if (p <= 0) xmb_sleep_ms(200);
    }
}

typedef enum { CYC_SESSION, CYC_GREETER_ENDED, CYC_X_DIED } CycleResult;
typedef struct { int ctl; gboolean ok; char msg[256]; } Auth;

/* Fork a PAM worker and read its verdict. On success the worker waits for 'G'. */
static gboolean worker_begin(GPtrArray *sess, const char *user, const char *key, const char *pw,
                             gboolean autologin, int close_fd, Auth *a)
{
    memset(a, 0, sizeof *a);
    a->ctl = -1;
    int wp[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, wp)) { g_strlcpy(a->msg, "Internal error", sizeof a->msg); return FALSE; }
    Sess *s = find_session(sess, key);
    worker_pid = fork();
    if (worker_pid < 0) { g_strlcpy(a->msg, "Internal error", sizeof a->msg); return FALSE; }
    if (worker_pid == 0) {
        close(wp[0]);
        if (close_fd >= 0) close(close_fd);
        worker_main(wp[1], user, s->exec, pw, autologin);
    }
    close(wp[1]);
    char buf[256];
    size_t n = 0;
    while (n < sizeof buf - 1) {
        ssize_t r = read(wp[0], buf + n, 1);
        if (r <= 0) break;
        if (buf[n++] == '\n') break;
    }
    buf[n] = 0;
    g_strchomp(buf);
    if (g_str_has_prefix(buf, "OK")) { a->ok = TRUE; a->ctl = wp[0]; return TRUE; }
    g_strlcpy(a->msg, g_str_has_prefix(buf, "FAIL ") ? buf + 5 : "Login failed", sizeof a->msg);
    close(wp[0]);
    waitpid(worker_pid, NULL, 0);
    worker_pid = 0;
    return FALSE;
}

static gboolean start_session(Auth *a, const char *user, const char *key)
{
    if (write(a->ctl, "G", 1) != 1) { close(a->ctl); return FALSE; }
    close(a->ctl);
    save_last_user(user);
    save_user_session(user, key);
    return TRUE;
}

/* A finished session may have left a switch request (see worker_main). Only root writes this file. */
static gboolean take_next_session(char **user, char **key)
{
    char *np = g_build_filename(C.auth_dir, "next-session", NULL), *txt = NULL;
    struct stat st;
    gboolean ok = FALSE;
    if (lstat(np, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == 0 && g_file_get_contents(np, &txt, NULL, NULL)) {
        char **l = g_strsplit(txt, "\n", 3);
        if (l[0] && l[1] && *l[0] && *l[1]) { *user = g_strdup(l[0]); *key = g_strdup(l[1]); ok = TRUE; }
        g_strfreev(l);
    }
    unlink(np);
    g_free(np); g_free(txt);
    return ok;
}

/* Start `key` for an already authenticated user without a password prompt (autologin PAM stack). */
static CycleResult direct_login(const char *user, const char *key)
{
    GPtrArray *sess = list_sessions();
    CycleResult res = CYC_GREETER_ENDED;
    struct passwd *pw = getpwnam(user);
    Auth a;
    if (pw && (int)pw->pw_uid >= C.min_uid && session_exists(sess, key)) {
        if (worker_begin(sess, user, key, "", TRUE, -1, &a) && start_session(&a, user, key)) { wait_session(); res = CYC_SESSION; }
        else dm_log("session switch for %s failed: %s", user, a.msg);
    } else
        dm_log("ignoring session switch request (%s -> %s)", user, key);
    g_ptr_array_free(sess, TRUE);
    return res;
}

static CycleResult login_cycle(gboolean allow_auto)
{
    GPtrArray *users = list_users(), *sess = list_sessions();
    CycleResult res = CYC_GREETER_ENDED;
    Auth a;
    int sp[2] = { -1, -1 };
    GString *rx = g_string_new(NULL);

    if (allow_auto && *C.autologin) {
        if (worker_begin(sess, C.autologin, "sgbu", "", TRUE, -1, &a) && start_session(&a, C.autologin, "sgbu")) {
            wait_session();
            res = CYC_SESSION;
            goto out;
        }
        dm_log("autologin for %s failed: %s", C.autologin, a.msg);
    }

    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sp)) goto out;
    start_mapper();
    greeter_pid = start_greeter(sp[1]);
    close(sp[1]);
    sp[1] = -1;
    if (greeter_pid < 0) goto out;
    send_init(sp[0], users, sess);

    while (!stop_flag) {
        int st;
        pid_t p;
        while ((p = waitpid(-1, &st, WNOHANG)) > 0) {
            if (p == x_pid) { x_pid = 0; res = CYC_X_DIED; goto out; }
            if (p == greeter_pid) { greeter_pid = 0; res = CYC_GREETER_ENDED; goto out; }
            if (p == mapper_pid) mapper_pid = 0;
        }
        struct pollfd pf = { sp[0], POLLIN, 0 };
        int r = poll(&pf, 1, 200);
        if (r > 0 && (pf.revents & (POLLIN | POLLHUP))) {
            char buf[1024];
            ssize_t n = read(sp[0], buf, sizeof buf);
            if (n <= 0) goto out;
            g_string_append_len(rx, buf, n);
        }
        for (;;) {
            char *nl = memchr(rx->str, '\n', rx->len);
            if (!nl) { if (rx->len > 4096) g_string_truncate(rx, 0); break; }
            size_t ll = nl - rx->str;
            char *line = g_strndup(rx->str, ll);
            if (g_str_has_prefix(line, "AUTH ")) {
                char user[128], key[128];
                unsigned long pwlen = 0;
                if (sscanf(line + 5, "%127s %127s %lu", user, key, &pwlen) != 3 || pwlen > 1024) {
                    g_string_erase(rx, 0, ll + 1);
                    send_line(sp[0], "FAIL Protocol error\n");
                    g_free(line);
                    continue;
                }
                if (rx->len < ll + 1 + pwlen) { g_free(line); break; }     /* password not fully received yet */
                char *pw = g_strndup(rx->str + ll + 1, pwlen);
                g_string_erase(rx, 0, ll + 1 + pwlen);
                gboolean known = FALSE;
                for (guint i = 0; i < users->len; i++) if (!strcmp(((User *)users->pdata[i])->name, user)) known = TRUE;
                if (!known) send_line(sp[0], "FAIL Unknown user\n");
                else if (worker_begin(sess, user, key, pw, FALSE, sp[0], &a)) {
                    explicit_bzero(pw, pwlen);
                    g_free(pw);
                    send_line(sp[0], "OK\n");
                    kill_wait(&greeter_pid, SIGTERM);
                    kill_wait(&mapper_pid, SIGTERM);
                    if (start_session(&a, user, find_session(sess, key)->key)) { wait_session(); res = CYC_SESSION; }
                    g_free(line);
                    goto out;
                } else
                    send_line(sp[0], "FAIL %s\n", a.msg);
                explicit_bzero(pw, pwlen);
                g_free(pw);
            } else if (g_str_has_prefix(line, "POWER ")) {
                run_power(line + 6);
                g_string_erase(rx, 0, ll + 1);
            } else
                g_string_erase(rx, 0, ll + 1);
            g_free(line);
        }
    }
out:
    kill_wait(&greeter_pid, SIGTERM);
    kill_wait(&mapper_pid, SIGTERM);
    if (sp[0] >= 0) close(sp[0]);
    if (sp[1] >= 0) close(sp[1]);
    g_string_free(rx, TRUE);
    g_ptr_array_set_free_func(users, user_free);
    g_ptr_array_free(users, TRUE);
    g_ptr_array_free(sess, TRUE);
    return res;
}

int main(int argc, char **argv)
{
    const char *conf = "/etc/sgbu/login.conf";
    for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "-c") && i + 1 < argc) conf = argv[++i];
    if (geteuid() != 0) { fprintf(stderr, "sgbu-dm must run as root\n"); return 1; }
    struct sigaction sa = { .sa_handler = on_signal };
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    struct sigaction su = { .sa_handler = on_usr1 };
    sigaction(SIGUSR1, &su, NULL);
    signal(SIGPIPE, SIG_IGN);
    conf_path_g = g_strdup(conf);
    load_conf(conf);

    gboolean first = TRUE;
    int quick = 0;
    while (!stop_flag) {
        if (!start_x()) {
            stop_x();
            if (C.once) return 1;
            for (int i = 0; i < 30 && !stop_flag; i++) xmb_sleep_ms(100);
            continue;
        }
        time_t t0 = time(NULL);
        CycleResult r = login_cycle(first);
        first = FALSE;
        /* switch desktop without logging in again */
        for (int hops = 0; r == CYC_SESSION && hops < 8 && !stop_flag; hops++) {
            char *nu = NULL, *nk = NULL;
            if (!take_next_session(&nu, &nk)) break;
            stop_x();
            if (!start_x()) { g_free(nu); g_free(nk); r = CYC_X_DIED; break; }
            r = direct_login(nu, nk);
            g_free(nu); g_free(nk);
        }
        stop_x();
        if (C.once) break;
        quick = (time(NULL) - t0 < 5) ? quick + 1 : 0;
        if (quick >= 3) {                           /* crash loop: back off instead of spinning */
            dm_log("session/greeter keeps ending quickly (last result %d); waiting 10s", r);
            for (int i = 0; i < 100 && !stop_flag; i++) xmb_sleep_ms(100);
            quick = 0;
        }
    }
    kill_wait(&worker_pid, SIGTERM);
    stop_x();
    return 0;
}
