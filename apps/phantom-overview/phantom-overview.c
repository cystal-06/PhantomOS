#define _GNU_SOURCE
#include <cairo.h>
#include <ctype.h>
#include <gdk/gdk.h>
#include <gdk/gdkkeysyms.h>
#include <gdk/gdkx.h>
#include <gtk/gtk.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define PID_FILE   "/tmp/.phantom-overview.pid"
#define MAX_APPS   32
#define MAX_WS     8
#define MAX_WINS   32
#define ICON_DIR48 "/usr/share/icons/PhantomGNOME/48x48"
#define ICON_DIR64 "/usr/share/icons/PhantomGNOME/64x64"
#define WALL_PATH  "/usr/share/backgrounds/phantomos.png"

typedef struct {
    double x, y, w, h;
} Rect;

typedef struct {
    const char *name;
    const char *sub;
    const char *icon_cat;
    const char *icon_name;
    const char *match_key;
    const char *cmd;
    int pinned;
    GdkPixbuf *pb64;
    GdkPixbuf *pb48;
} AppEntry;

typedef struct {
    Window xid;
    long desktop;
    int x, y, w, h;
    int viewable;
    char title[96];
    char wclass[96];
    int app_idx;
    cairo_surface_t *thumb;
    int thumb_w;
    int thumb_h;
    Rect r_card;
    Rect r_close;
    double scale;
} WinCard;

typedef struct {
    GtkWidget *window;
    cairo_surface_t *blur_surf;
    cairo_surface_t *wall_surf;
    int blur_w;
    int blur_h;

    int scr_w;
    int scr_h;

    /* Mode & animations (60fps+ dt-driven) */
    int show_apps;        /* 0 = Activities Windows Overview, 1 = App Grid */
    double apps_t;        /* 0.0 -> 1.0 transition between Windows & App Grid */
    gint64 last_tick_us;
    double anim_t;        /* 0.0 -> 1.0 open/close */
    int closing;          /* 1 = playing close animation before quit */
    int kbd_grabbed;
    double page_pos;
    int target_page;
    double ws_sel_pos;    /* animated active workspace highlight/scroll */
    double hover_scale[MAX_APPS];
    double dock_scale[MAX_APPS];
    int hover_app_idx;
    int hover_dock_idx;
    int hover_ws_idx;
    int hover_win_idx;
    int hover_close_idx;
    int hover_dots;
    int hover_peek_prev;
    int hover_peek_next;

    double hx, hy;
    int hovering;

    /* Data */
    AppEntry apps[MAX_APPS];
    int app_count;
    int filtered[MAX_APPS];
    int filtered_count;
    char search[64];

    long num_ws;
    long cur_ws;
    int active_ws;        /* dynamic active workspaces (occupied + trailing empty) */
    WinCard wins[MAX_WINS];
    int win_count;

    /* Interactive hitboxes */
    Rect r_search;
    Rect r_ws[MAX_WS];
    Rect r_ws_pill[MAX_WS];
    Rect r_stage;
    Rect r_peek_prev;
    Rect r_peek_next;
    Rect r_app[MAX_APPS];
    int r_app_idx[MAX_APPS];
    int r_app_n;
    Rect r_dock[MAX_APPS];
    int r_dock_idx[MAX_APPS];
    int r_dock_n;
    Rect r_dots;
    Rect r_prev_pg;
    Rect r_next_pg;

    char pending_cmd[256];
    Window pending_win;
    long pending_ws;
} OverviewApp;

static volatile sig_atomic_t g_sig_close = 0;

static void on_sig_usr1(int sig) {
    (void)sig;
    g_sig_close = 1;
}

static int pt_in_rect(double px, double py, Rect r) {
    return r.w > 0 && px >= r.x && px <= (r.x + r.w) && py >= r.y && py <= (r.y + r.h);
}

static double ease_out_cubic(double t) {
    if (t <= 0.0) return 0.0;
    if (t >= 1.0) return 1.0;
    double inv = 1.0 - t;
    return 1.0 - inv * inv * inv;
}

static void rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
    if (r > w * 0.5) r = w * 0.5;
    if (r > h * 0.5) r = h * 0.5;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2.0, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2.0);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2.0, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3.0 * M_PI / 2.0);
    cairo_close_path(cr);
}

static void draw_text_left(cairo_t *cr, double x, double y, const char *txt,
                           double r, double g, double b, double a, int bold, double sz) {
    cairo_select_font_face(cr, "Adwaita Sans", CAIRO_FONT_SLANT_NORMAL,
                           bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, sz);
    cairo_set_source_rgba(cr, r, g, b, a);
    cairo_move_to(cr, x, y);
    cairo_show_text(cr, txt);
    cairo_new_path(cr);
}

static void draw_text_center(cairo_t *cr, double cx, double y, const char *txt,
                             double r, double g, double b, double a, int bold, double sz) {
    cairo_select_font_face(cr, "Adwaita Sans", CAIRO_FONT_SLANT_NORMAL,
                           bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, sz);
    cairo_text_extents_t ext;
    cairo_text_extents(cr, txt, &ext);
    cairo_set_source_rgba(cr, r, g, b, a);
    cairo_move_to(cr, cx - ext.width * 0.5 - ext.x_bearing, y);
    cairo_show_text(cr, txt);
    cairo_new_path(cr);
}

static void spawn_cmd(const char *cmd) {
    if (!cmd || !cmd[0]) return;
    GError *err = NULL;
    if (!g_spawn_command_line_async(cmd, &err)) {
        if (err) g_error_free(err);
    }
}

static long x11_get_card(Display *dpy, Window win, Atom prop, long fallback) {
    Atom at = None;
    int fmt = 0;
    unsigned long n = 0, after = 0;
    unsigned char *data = NULL;
    long val = fallback;
    if (XGetWindowProperty(dpy, win, prop, 0, 1, False, AnyPropertyType,
                           &at, &fmt, &n, &after, &data) == Success && data) {
        if (n >= 1 && fmt == 32) val = *(long *)data;
        XFree(data);
    }
    return val;
}

static void switch_workspace_x11(long ws, long num_ws) {
    Display *dpy = GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    if (!dpy || ws < 0 || ws >= num_ws) return;
    Window root = DefaultRootWindow(dpy);
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xclient.type = ClientMessage;
    ev.xclient.window = root;
    ev.xclient.message_type = XInternAtom(dpy, "_NET_CURRENT_DESKTOP", False);
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = ws;
    ev.xclient.data.l[1] = CurrentTime;
    XSendEvent(dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
    XFlush(dpy);
}

static void focus_x11_window(Window win, long target_ws, long num_ws) {
    Display *dpy = GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    if (!dpy || win == None) return;
    Window root = DefaultRootWindow(dpy);
    Atom a_cur = XInternAtom(dpy, "_NET_CURRENT_DESKTOP", False);
    long cur_ws = x11_get_card(dpy, root, a_cur, 0);

    if (target_ws >= 0 && target_ws < num_ws && target_ws != cur_ws) {
        switch_workspace_x11(target_ws, num_ws);
        XSync(dpy, False);
        g_usleep(35000);
    }

    XMapRaised(dpy, win);
    XRaiseWindow(dpy, win);
    XEvent aev;
    memset(&aev, 0, sizeof(aev));
    aev.xclient.type = ClientMessage;
    aev.xclient.window = win;
    aev.xclient.message_type = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
    aev.xclient.format = 32;
    aev.xclient.data.l[0] = 2;
    aev.xclient.data.l[1] = CurrentTime;
    XSendEvent(dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &aev);
    XFlush(dpy);
}

static void close_x11_window(Window win) {
    Display *dpy = GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    if (!dpy || win == None) return;
    Window root = DefaultRootWindow(dpy);
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xclient.type = ClientMessage;
    ev.xclient.window = win;
    ev.xclient.message_type = XInternAtom(dpy, "_NET_CLOSE_WINDOW", False);
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = CurrentTime;
    ev.xclient.data.l[1] = 2;
    XSendEvent(dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
    XFlush(dpy);
}

static int match_app_index(OverviewApp *app, const char *title, const char *wclass) {
    for (int i = 0; i < app->app_count; i++) {
        const char *key = app->apps[i].match_key;
        if (!key || !key[0]) continue;
        if ((title && title[0] && strcasestr(title, key)) ||
            (wclass && wclass[0] && strcasestr(wclass, key))) {
            return i;
        }
        if (strcmp(app->apps[i].name, "Web Browser") == 0 && wclass && wclass[0]) {
            if (strcasestr(wclass, "navigator") || strcasestr(wclass, "chrome") ||
                strcasestr(wclass, "chromium")) {
                return i;
            }
        }
    }
    return -1;
}

static void recompute_active_workspaces(OverviewApp *app) {
    int aws = (int)app->cur_ws + 1;
    long max_occ = -1;
    for (int i = 0; i < app->win_count; i++) {
        if (app->wins[i].desktop >= 0 && app->wins[i].desktop > max_occ) {
            max_occ = app->wins[i].desktop;
        }
    }
    if (max_occ >= 0 && (int)max_occ + 2 > aws) {
        aws = (int)max_occ + 2;
    }
    if (aws < 1) aws = 1;
    if (aws > (int)app->num_ws) aws = (int)app->num_ws;
    app->active_ws = aws;
}

static cairo_surface_t *crop_window_thumb(GdkPixbuf *shot, int rw, int rh,
                                          int wx, int wy, int ww, int wh,
                                          int *out_w, int *out_h) {
    if (!shot || ww < 24 || wh < 24) return NULL;
    int x0 = wx < 0 ? 0 : wx;
    int y0 = wy < 0 ? 0 : wy;
    int x1 = wx + ww > rw ? rw : wx + ww;
    int y1 = wy + wh > rh ? rh : wy + wh;
    int cw = x1 - x0;
    int ch = y1 - y0;
    if (cw < 24 || ch < 24) return NULL;

    GdkPixbuf *sub = gdk_pixbuf_new_subpixbuf(shot, x0, y0, cw, ch);
    if (!sub) return NULL;

    int tw = cw;
    int th = ch;
    const int max_dim = 1280;
    if (tw > max_dim || th > max_dim) {
        double sc = fmin((double)max_dim / tw, (double)max_dim / th);
        tw = (int)fmax(1.0, tw * sc);
        th = (int)fmax(1.0, th * sc);
    }

    cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_RGB24, tw, th);
    cairo_t *cr = cairo_create(surf);
    if (tw != cw || th != ch) {
        cairo_scale(cr, (double)tw / cw, (double)th / ch);
    }
    gdk_cairo_set_source_pixbuf(cr, sub, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_paint(cr);
    cairo_destroy(cr);
    g_object_unref(sub);

    *out_w = tw;
    *out_h = th;
    return surf;
}

static void probe_x11_state(OverviewApp *app, GdkPixbuf *raw_shot, int rw, int rh) {
    Display *dpy = GDK_DISPLAY_XDISPLAY(gdk_display_get_default());
    app->num_ws = 4;
    app->cur_ws = 0;
    app->win_count = 0;
    if (!dpy) {
        app->active_ws = 1;
        return;
    }

    Window root = DefaultRootWindow(dpy);
    Atom a_num = XInternAtom(dpy, "_NET_NUMBER_OF_DESKTOPS", False);
    Atom a_cur = XInternAtom(dpy, "_NET_CURRENT_DESKTOP", False);
    Atom a_list = XInternAtom(dpy, "_NET_CLIENT_LIST", False);
    Atom a_desk = XInternAtom(dpy, "_NET_WM_DESKTOP", False);
    Atom a_type = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
    Atom a_dock = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DOCK", False);
    Atom a_dt = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DESKTOP", False);
    Atom a_state = XInternAtom(dpy, "_NET_WM_STATE", False);
    Atom a_hidden = XInternAtom(dpy, "_NET_WM_STATE_HIDDEN", False);
    Atom a_name = XInternAtom(dpy, "_NET_WM_NAME", False);
    Atom a_utf8 = XInternAtom(dpy, "UTF8_STRING", False);

    app->num_ws = x11_get_card(dpy, root, a_num, 4);
    if (app->num_ws < 1) app->num_ws = 1;
    if (app->num_ws > MAX_WS) app->num_ws = MAX_WS;
    app->cur_ws = x11_get_card(dpy, root, a_cur, 0);
    if (app->cur_ws < 0 || app->cur_ws >= app->num_ws) app->cur_ws = 0;

    Atom at = None;
    int fmt = 0;
    unsigned long n = 0, after = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(dpy, root, a_list, 0, 64, False, XA_WINDOW,
                           &at, &fmt, &n, &after, &data) == Success && data) {
        Window *wins = (Window *)data;
        for (unsigned long i = 0; i < n && app->win_count < MAX_WINS; i++) {
            Atom wt = (Atom)x11_get_card(dpy, wins[i], a_type, None);
            if (wt == a_dock || wt == a_dt) continue;

            XWindowAttributes attr;
            if (!XGetWindowAttributes(dpy, wins[i], &attr)) continue;
            if (attr.map_state != IsViewable) {
                int is_min = 0;
                Atom st_at = None; int st_fmt = 0; unsigned long st_n = 0, st_after = 0; unsigned char *st_d = NULL;
                if (XGetWindowProperty(dpy, wins[i], a_state, 0, 16, False, XA_ATOM,
                                       &st_at, &st_fmt, &st_n, &st_after, &st_d) == Success && st_d) {
                    Atom *atoms = (Atom *)st_d;
                    for (unsigned long k = 0; k < st_n; k++) {
                        if (atoms[k] == a_hidden) { is_min = 1; break; }
                    }
                    XFree(st_d);
                }
                if (!is_min) continue;
            }

            int rx = attr.x, ry = attr.y, rw_box = attr.width, rh_box = attr.height;
            Window root_ret = None, parent_ret = None, *children_ret = NULL;
            unsigned int nchildren = 0;
            if (XQueryTree(dpy, wins[i], &root_ret, &parent_ret, &children_ret, &nchildren)) {
                if (children_ret) XFree(children_ret);
                if (parent_ret != None && parent_ret != root) {
                    XWindowAttributes pattr;
                    if (XGetWindowAttributes(dpy, parent_ret, &pattr)) {
                        rx = pattr.x;
                        ry = pattr.y;
                        rw_box = pattr.width;
                        rh_box = pattr.height;
                    }
                }
            }
            if (rw_box < 40 || rh_box < 40) continue;

            long d = x11_get_card(dpy, wins[i], a_desk, app->cur_ws);
            WinCard *wc = &app->wins[app->win_count];
            memset(wc, 0, sizeof(*wc));
            wc->xid = wins[i];
            wc->desktop = d;
            wc->x = rx;
            wc->y = ry;
            wc->w = rw_box;
            wc->h = rh_box;
            wc->viewable = (attr.map_state == IsViewable);
            wc->scale = 1.0;

            Atom nt = None;
            int nfmt = 0;
            unsigned long nn = 0, nafter = 0;
            unsigned char *ndata = NULL;
            if (XGetWindowProperty(dpy, wins[i], a_name, 0, 95, False, a_utf8,
                                   &nt, &nfmt, &nn, &nafter, &ndata) == Success && ndata) {
                g_strlcpy(wc->title, (const char *)ndata, sizeof(wc->title));
                XFree(ndata);
            }
            if (!wc->title[0]) {
                char *wmname = NULL;
                if (XFetchName(dpy, wins[i], &wmname) && wmname) {
                    g_strlcpy(wc->title, wmname, sizeof(wc->title));
                    XFree(wmname);
                }
            }
            XClassHint ch;
            if (XGetClassHint(dpy, wins[i], &ch)) {
                snprintf(wc->wclass, sizeof(wc->wclass), "%s %s",
                         ch.res_name ? ch.res_name : "",
                         ch.res_class ? ch.res_class : "");
                if (ch.res_name) XFree(ch.res_name);
                if (ch.res_class) XFree(ch.res_class);
            }

            if (strcmp(wc->title, "phantom-panel") == 0 ||
                strcmp(wc->title, "phantom-panel-qs") == 0 ||
                strcmp(wc->title, "phantom-panel-ram") == 0 ||
                strcmp(wc->title, "phantom-dock") == 0 ||
                strcmp(wc->title, "phantom-overview") == 0 ||
                (strcmp(wc->title, "pcmanfm") == 0 && wc->w == app->scr_w)) {
                continue;
            }

            wc->app_idx = match_app_index(app, wc->title, wc->wclass);
            if (raw_shot && wc->viewable && (wc->desktop == app->cur_ws || wc->desktop == -1)) {
                wc->thumb = crop_window_thumb(raw_shot, rw, rh, wc->x, wc->y, wc->w, wc->h,
                                              &wc->thumb_w, &wc->thumb_h);
            }
            app->win_count++;
        }
        XFree(data);
    }
    recompute_active_workspaces(app);
}

static void switch_workspace(OverviewApp *app, long ws) {
    if (ws < 0 || ws >= app->num_ws) return;
    switch_workspace_x11(ws, app->num_ws);
    app->cur_ws = ws;
    recompute_active_workspaces(app);
}

static GdkPixbuf *capture_blurred_desktop(OverviewApp *app, int *out_rw, int *out_rh) {
    GdkWindow *root = gdk_get_default_root_window();
    if (!root) return NULL;
    int rw = 0, rh = 0;
    gdk_drawable_get_size(GDK_DRAWABLE(root), &rw, &rh);
    if (rw < 100 || rh < 100) {
        rw = app->scr_w;
        rh = app->scr_h;
    }
    *out_rw = rw;
    *out_rh = rh;

    GdkPixbuf *shot = gdk_pixbuf_get_from_drawable(NULL, GDK_DRAWABLE(root), NULL,
                                                   0, 0, 0, 0, rw, rh);
    if (!shot) return NULL;

    int sw1 = rw / 6;
    int sh1 = rh / 6;
    int sw2 = rw / 12;
    int sh2 = rh / 12;
    if (sw2 < 64) sw2 = 64;
    if (sh2 < 40) sh2 = 40;

    GdkPixbuf *p1 = gdk_pixbuf_scale_simple(shot, sw1, sh1, GDK_INTERP_BILINEAR);
    if (!p1) return shot;
    GdkPixbuf *p2 = gdk_pixbuf_scale_simple(p1, sw2, sh2, GDK_INTERP_BILINEAR);
    g_object_unref(p1);
    if (!p2) return shot;

    app->blur_w = rw;
    app->blur_h = rh;
    app->blur_surf = cairo_image_surface_create(CAIRO_FORMAT_RGB24, rw, rh);
    cairo_t *bcr = cairo_create(app->blur_surf);
    cairo_scale(bcr, (double)rw / sw2, (double)rh / sh2);
    gdk_cairo_set_source_pixbuf(bcr, p2, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(bcr), CAIRO_FILTER_BILINEAR);
    cairo_paint(bcr);
    cairo_destroy(bcr);
    g_object_unref(p2);

    GdkPixbuf *wp = gdk_pixbuf_new_from_file_at_scale(WALL_PATH, rw / 2, rh / 2, FALSE, NULL);
    if (wp) {
        app->wall_surf = cairo_image_surface_create(CAIRO_FORMAT_RGB24, rw / 2, rh / 2);
        cairo_t *wcr = cairo_create(app->wall_surf);
        gdk_cairo_set_source_pixbuf(wcr, wp, 0, 0);
        cairo_paint(wcr);
        cairo_destroy(wcr);
        g_object_unref(wp);
    }
    return shot;
}

static void rebuild_filter(OverviewApp *app) {
    app->filtered_count = 0;
    char q[64];
    size_t qi = 0;
    for (; app->search[qi] && qi < sizeof(q) - 1; qi++) {
        q[qi] = (char)tolower((unsigned char)app->search[qi]);
    }
    q[qi] = '\0';

    for (int i = 0; i < app->app_count; i++) {
        if (!q[0]) {
            app->filtered[app->filtered_count++] = i;
            continue;
        }
        char n1[64], n2[64];
        size_t j;
        for (j = 0; app->apps[i].name[j] && j < sizeof(n1) - 1; j++) {
            n1[j] = (char)tolower((unsigned char)app->apps[i].name[j]);
        }
        n1[j] = '\0';
        for (j = 0; app->apps[i].sub[j] && j < sizeof(n2) - 1; j++) {
            n2[j] = (char)tolower((unsigned char)app->apps[i].sub[j]);
        }
        n2[j] = '\0';
        if (strstr(n1, q) || strstr(n2, q)) {
            app->filtered[app->filtered_count++] = i;
        }
    }
    app->target_page = 0;
}

static void init_apps(OverviewApp *app) {
    struct {
        const char *name;
        const char *sub;
        const char *cat;
        const char *icon;
        const char *key;
        const char *cmd;
        int pinned;
    } defs[] = {
        { "Files",          "File Manager",       "apps", "system-file-manager",     "pcmanfm",     "/usr/bin/pcmanfm", 1 },
        { "Web Browser",    "Firefox ESR",        "apps", "web-browser",             "Firefox",     "/usr/bin/firefox", 1 },
        { "Terminal",       "XTerm UTF-8 Shell",  "apps", "utilities-terminal",      "Terminal",    "xterm -u8 -ls -bg \"#141724\" -fg \"#e2e8f0\" -cr \"#89b4fa\" -geometry 96x28 -title \"Terminal\"", 1 },
        { "Editor",         "Leafpad Notes",      "apps", "accessories-text-editor", "Leafpad",     "/usr/bin/leafpad", 1 },
        { "System Monitor", "CPU, RAM & ZRAM",    "apps", "applications-system",     "Monitor",     "/usr/bin/phantom-monitor", 1 },
        { "Settings",       "System & Wi-Fi",     "apps", "preferences-system",      "Settings",    "/usr/bin/phantom-settings", 1 },
        { "Backend Lab",    "Server & Dev TUI",   "apps", "system-software-install", "Backend Lab", "xterm -u8 -bg \"#181825\" -fg \"#cdd6f4\" -title \"Backend Lab\" -e /opt/tui-menu/menu.sh", 1 },
        { "Postman",        "API Platform",       "apps", "web-browser",             "Postman",     "/usr/bin/postman", 0 },
        { "Bruno",          "Local API Client",   "apps", "web-browser",             "Bruno",       "/usr/bin/bruno", 0 },
        { "Apache JMeter",  "API Stress Test",    "apps", "system-software-install", "JMeter",      "/usr/bin/jmeter", 0 },
        { "DB Browser",     "SQLite RAM DB GUI",  "apps", "system-database",         "DB Browser",  "/usr/bin/sqlitebrowser", 0 },
        { "DBeaver CE",     "Universal SQL/DB",   "apps", "system-database",         "DBeaver",     "/usr/bin/dbeaver", 0 },
        { "PostgreSQL",     "RAM DB Console",     "apps", "system-database",         "PostgreSQL",  "xterm -u8 -bg \"#141724\" -fg \"#cdd6f4\" -title \"PostgreSQL (:5432)\" -e sh -c \"phantom-pg start && phantom-pg psql\"", 0 },
        { "Wireshark",      "Packet Sniffer GUI", "apps", "network-analyzer",        "Wireshark",   "/usr/bin/wireshark", 0 },
        { "mitmweb",        "HTTP Proxy GUI",     "apps", "network-proxy",           "mitmproxy",   "/usr/bin/phantom-mitmweb-gui", 0 },
        { "Net Scanner",    "iftop & Net Tools",  "apps", "utilities-network-scan",  "iftop",       "xterm -u8 -bg \"#141724\" -fg \"#cdd6f4\" -title \"Network Monitor (iftop)\" -e sh -c \"sudo -n iftop || iftop || sh\"", 0 },
        { "Arch Tmux Lab",  "zsh + tmux QA",      "apps", "utilities-tmux",          "tmux",        "xterm -u8 -bg \"#141724\" -fg \"#cdd6f4\" -title \"Arch QA Lab (tmux + zsh)\" -e /usr/bin/phantom-tmux-lab", 0 },
        { "Log Out",        "End X11 Session",    "places", "user-desktop",          "",            "sh -c 'killall -TERM fluxbox 2>/dev/null; sleep 1; killall -KILL fluxbox 2>/dev/null'", 0 },
        { "Power Off",      "Shutdown Machine",   "places", "user-trash",            "",            "sudo -n /sbin/poweroff", 0 },
    };

    int count = (int)(sizeof(defs) / sizeof(defs[0]));
    app->app_count = 0;
    for (int i = 0; i < count && app->app_count < MAX_APPS; i++) {
        AppEntry *e = &app->apps[app->app_count];
        e->name = defs[i].name;
        e->sub = defs[i].sub;
        e->icon_cat = defs[i].cat;
        e->icon_name = defs[i].icon;
        e->match_key = defs[i].key;
        e->cmd = defs[i].cmd;
        e->pinned = defs[i].pinned;

        char p64[256], p48[256];
        snprintf(p64, sizeof(p64), "%s/%s/%s.png", ICON_DIR64, e->icon_cat, e->icon_name);
        snprintf(p48, sizeof(p48), "%s/%s/%s.png", ICON_DIR48, e->icon_cat, e->icon_name);
        e->pb64 = gdk_pixbuf_new_from_file(p64, NULL);
        e->pb48 = gdk_pixbuf_new_from_file(p48, NULL);
        app->hover_scale[app->app_count] = 1.0;
        app->dock_scale[app->app_count] = 1.0;
        app->app_count++;
    }
    rebuild_filter(app);
}

static Window find_running_win(OverviewApp *app, int app_idx, long *out_ws) {
    Window best = None;
    long best_ws = 0;
    for (int i = 0; i < app->win_count; i++) {
        if (app->wins[i].app_idx == app_idx) {
            if (best == None || app->wins[i].desktop == app->cur_ws) {
                best = app->wins[i].xid;
                best_ws = app->wins[i].desktop;
            }
        }
    }
    if (out_ws) *out_ws = best_ws;
    return best;
}

static void start_close(OverviewApp *app, const char *cmd) {
    if (app->closing) return;
    app->closing = 1;
    app->pending_win = None;
    if (cmd) g_strlcpy(app->pending_cmd, cmd, sizeof(app->pending_cmd));
    else app->pending_cmd[0] = '\0';
}

static void start_close_focus(OverviewApp *app, Window win, long ws) {
    if (app->closing) return;
    app->closing = 1;
    app->pending_cmd[0] = '\0';
    app->pending_win = win;
    app->pending_ws = ws;
}

static void activate_app_entry(OverviewApp *app, int app_idx, unsigned int mod_state) {
    if (app_idx < 0 || app_idx >= app->app_count) return;
    long win_ws = 0;
    Window running_win = find_running_win(app, app_idx, &win_ws);
    if (running_win != None && !(mod_state & GDK_SHIFT_MASK)) {
        start_close_focus(app, running_win, win_ws);
    } else {
        start_close(app, app->apps[app_idx].cmd);
    }
}

static void draw_pixbuf_scaled(cairo_t *cr, GdkPixbuf *pb, double cx, double cy, double scale, double alpha) {
    if (!pb) return;
    int pw = gdk_pixbuf_get_width(pb);
    int ph = gdk_pixbuf_get_height(pb);
    cairo_save(cr);
    cairo_translate(cr, cx, cy);
    cairo_scale(cr, scale, scale);
    gdk_cairo_set_source_pixbuf(cr, pb, -pw * 0.5, -ph * 0.5);
    cairo_paint_with_alpha(cr, alpha);
    cairo_restore(cr);
    cairo_new_path(cr);
}

static void draw_window_card(cairo_t *cr, OverviewApp *app, int wi,
                             double x, double y, double cw, double ch,
                             double alpha, int interactive) {
    WinCard *wc = &app->wins[wi];
    double sc = interactive ? wc->scale : 1.0;
    double cx = x + cw * 0.5;
    double cy = y + ch * 0.5;
    double dw = cw * sc;
    double dh = ch * sc;
    double dx = cx - dw * 0.5;
    double dy = cy - dh * 0.5;

    if (interactive) {
        wc->r_card = (Rect){ dx, dy, dw, dh };
    }

    int hov = interactive && app->hovering && (app->hover_win_idx == wi || app->hover_close_idx == wi);

    /* Subtle drop shadow */
    rounded_rect(cr, dx - 2, dy + 4, dw + 4, dh + 4, 15.0);
    cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.36 * alpha);
    cairo_fill(cr);

    /* Card clip + live window screenshot or styled fallback */
    cairo_save(cr);
    rounded_rect(cr, dx, dy, dw, dh, 13.0);
    cairo_clip(cr);
    if (wc->thumb && wc->thumb_w > 0 && wc->thumb_h > 0) {
        cairo_translate(cr, dx, dy);
        cairo_scale(cr, dw / wc->thumb_w, dh / wc->thumb_h);
        cairo_set_source_surface(cr, wc->thumb, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
        cairo_paint_with_alpha(cr, alpha);
    } else {
        cairo_set_source_rgba(cr, 0.118, 0.133, 0.196, 0.96 * alpha);
        cairo_paint(cr);
        cairo_set_source_rgba(cr, 0.165, 0.184, 0.267, 0.96 * alpha);
        cairo_rectangle(cr, dx, dy, dw, fmin(34.0, dh * 0.16));
        cairo_fill(cr);
        if (wc->app_idx >= 0 && app->apps[wc->app_idx].pb64) {
            draw_pixbuf_scaled(cr, app->apps[wc->app_idx].pb64, cx, cy, fmin(1.4, dw / 140.0), alpha * 0.95);
        }
    }
    cairo_restore(cr);

    /* Border ring */
    rounded_rect(cr, dx, dy, dw, dh, 13.0);
    if (hov) {
        cairo_set_source_rgba(cr, 0.537, 0.706, 0.980, 0.95 * alpha);
        cairo_set_line_width(cr, 2.4);
    } else {
        cairo_set_source_rgba(cr, 0.80, 0.84, 0.96, 0.20 * alpha);
        cairo_set_line_width(cr, 1.2);
    }
    cairo_stroke(cr);

    if (!interactive) return;

    /* Circular close button at top-right (Arch GNOME style) */
    double close_r = 14.0;
    double cl_cx = dx + dw - 10.0;
    double cl_cy = dy + 10.0;
    wc->r_close = (Rect){ cl_cx - close_r - 2, cl_cy - close_r - 2, (close_r + 2) * 2, (close_r + 2) * 2 };
    if (hov) {
        int c_hov = (app->hover_close_idx == wi);
        cairo_new_sub_path(cr);
        cairo_arc(cr, cl_cx, cl_cy, close_r, 0, 2 * M_PI);
        cairo_set_source_rgba(cr, c_hov ? 0.85 : 0.24, c_hov ? 0.28 : 0.27, c_hov ? 0.34 : 0.35, 0.96 * alpha);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.28 * alpha);
        cairo_set_line_width(cr, 1.1);
        cairo_stroke(cr);

        cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.95 * alpha);
        cairo_set_line_width(cr, 1.8);
        cairo_move_to(cr, cl_cx - 4.5, cl_cy - 4.5); cairo_line_to(cr, cl_cx + 4.5, cl_cy + 4.5);
        cairo_move_to(cr, cl_cx + 4.5, cl_cy - 4.5); cairo_line_to(cr, cl_cx - 4.5, cl_cy + 4.5);
        cairo_stroke(cr);
    }

    /* App icon badge overlapping bottom center (like GNOME Activities) */
    if (wc->app_idx >= 0 && app->apps[wc->app_idx].pb48) {
        double bx = cx;
        double by = dy + dh - 4.0;
        rounded_rect(cr, bx - 28, by - 28, 56, 56, 15.0);
        cairo_set_source_rgba(cr, 0.08, 0.09, 0.14, 0.78 * alpha);
        cairo_fill(cr);
        draw_pixbuf_scaled(cr, app->apps[wc->app_idx].pb48, bx, by, 1.0, alpha);
    }

    /* Title tooltip pill above badge when hovered (or single window) */
    if (wc->title[0] && hov) {
        char lbl[44];
        g_strlcpy(lbl, wc->title, sizeof(lbl));
        if (strlen(wc->title) >= sizeof(lbl)) {
            g_strlcpy(lbl + sizeof(lbl) - 4, "...", 4);
        }
        cairo_select_font_face(cr, "Adwaita Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 10.5);
        cairo_text_extents_t te;
        cairo_text_extents(cr, lbl, &te);
        double pw = te.width + 26.0;
        double py = dy + dh - 58.0;
        rounded_rect(cr, cx - pw * 0.5, py, pw, 24.0, 12.0);
        cairo_set_source_rgba(cr, 0.07, 0.08, 0.12, 0.92 * alpha);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, 0.80, 0.84, 0.96, 0.22 * alpha);
        cairo_set_line_width(cr, 1.0);
        cairo_stroke(cr);
        draw_text_center(cr, cx, py + 15.8, lbl, 0.96, 0.97, 1.0, alpha, 1, 10.5);
    }
}

static void draw_workspace_windows(cairo_t *cr, OverviewApp *app, long ws,
                                   double sx, double sy, double sw, double sh,
                                   double alpha, int interactive) {
    int indices[MAX_WINS];
    int wn = 0;
    for (int i = 0; i < app->win_count; i++) {
        if (app->wins[i].desktop == ws || app->wins[i].desktop == -1) {
            indices[wn++] = i;
        }
    }

    if (wn == 0) {
        /* Empty workspace card */
        double ew = sw * 0.88;
        double eh = sh * 0.86;
        double ex = sx + (sw - ew) * 0.5;
        double ey = sy + (sh - eh) * 0.5;
        cairo_save(cr);
        rounded_rect(cr, ex, ey, ew, eh, 16.0);
        cairo_clip(cr);
        if (app->wall_surf) {
            int ww = cairo_image_surface_get_width(app->wall_surf);
            int wh = cairo_image_surface_get_height(app->wall_surf);
            cairo_translate(cr, ex, ey);
            cairo_scale(cr, ew / ww, eh / wh);
            cairo_set_source_surface(cr, app->wall_surf, 0, 0);
            cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
            cairo_paint_with_alpha(cr, 0.82 * alpha);
        } else {
            cairo_set_source_rgba(cr, 0.10, 0.12, 0.18, 0.90 * alpha);
            cairo_paint(cr);
        }
        cairo_restore(cr);

        rounded_rect(cr, ex, ey, ew, eh, 16.0);
        cairo_set_source_rgba(cr, 0.80, 0.84, 0.96, (interactive ? 0.24 : 0.14) * alpha);
        cairo_set_line_width(cr, 1.3);
        cairo_stroke(cr);

        char msg[64];
        snprintf(msg, sizeof(msg), "Workspace %ld  •  No open windows", ws + 1);
        draw_text_center(cr, sx + sw * 0.5, ey + eh - 22.0, msg, 0.80, 0.84, 0.96, 0.72 * alpha, 0, 11.5);
        return;
    }

    int cols = 1, rows = 1;
    if (wn <= 1) { cols = 1; rows = 1; }
    else if (wn == 2) { cols = 2; rows = 1; }
    else if (wn <= 4) { cols = 2; rows = 2; }
    else if (wn <= 6) { cols = 3; rows = 2; }
    else if (wn <= 9) { cols = 3; rows = 3; }
    else { cols = 4; rows = (wn + 3) / 4; }

    double pad_x = 24.0;
    double pad_y = 26.0;
    double cell_w = (sw - pad_x * (cols + 1)) / cols;
    double cell_h = (sh - 34.0 - pad_y * (rows + 1)) / rows;

    for (int k = 0; k < wn; k++) {
        int wi = indices[k];
        int c = k % cols;
        int r = k / cols;
        int items_in_row = (r == rows - 1 && (wn % cols) != 0) ? (wn % cols) : cols;
        double row_x0 = sx + (sw - (items_in_row * cell_w + (items_in_row - 1) * pad_x)) * 0.5;

        double aspect = (app->wins[wi].w > 20 && app->wins[wi].h > 20)
                        ? ((double)app->wins[wi].w / app->wins[wi].h)
                        : ((double)app->scr_w / app->scr_h);
        if (aspect < 0.6) aspect = 0.6;
        if (aspect > 2.2) aspect = 2.2;

        double cw = cell_w * ((wn == 1) ? 0.94 : 0.96);
        double ch = cw / aspect;
        if (ch > cell_h * 0.94) {
            ch = cell_h * 0.94;
            cw = ch * aspect;
        }
        double cx = row_x0 + c * (cell_w + pad_x) + cell_w * 0.5;
        double cy = sy + pad_y + r * (cell_h + pad_y) + cell_h * 0.5;
        draw_window_card(cr, app, wi, cx - cw * 0.5, cy - ch * 0.5, cw, ch, alpha, interactive);
    }
}

static gboolean on_expose(GtkWidget *widget, GdkEventExpose *event, gpointer data) {
    (void)event;
    OverviewApp *app = (OverviewApp *)data;
    cairo_t *cr = gdk_cairo_create(widget->window);
    int w = widget->allocation.width;
    int h = widget->allocation.height;
    app->scr_w = w;
    app->scr_h = h;

    double e = ease_out_cubic(app->anim_t);
    double apps_e = ease_out_cubic(app->apps_t);

    /* 1. Blurred Live Desktop Background + Smooth Dimming */
    if (app->blur_surf && app->blur_w == w && app->blur_h == h) {
        cairo_set_source_surface(cr, app->blur_surf, 0, 0);
        cairo_paint(cr);
    } else if (app->blur_surf && app->blur_w > 0 && app->blur_h > 0) {
        cairo_save(cr);
        cairo_scale(cr, (double)w / app->blur_w, (double)h / app->blur_h);
        cairo_set_source_surface(cr, app->blur_surf, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
        cairo_paint(cr);
        cairo_restore(cr);
    } else {
        cairo_set_source_rgb(cr, 0.082, 0.094, 0.145);
        cairo_paint(cr);
    }

    double dim_k = 0.35 + 0.65 * e;
    cairo_pattern_t *dim = cairo_pattern_create_linear(0, 0, w, h);
    cairo_pattern_add_color_stop_rgba(dim, 0.0, 0.075, 0.086, 0.137, 0.78 * dim_k);
    cairo_pattern_add_color_stop_rgba(dim, 0.5, 0.090, 0.106, 0.165, 0.74 * dim_k);
    cairo_pattern_add_color_stop_rgba(dim, 1.0, 0.067, 0.078, 0.125, 0.80 * dim_k);
    cairo_set_source(cr, dim);
    cairo_paint(cr);
    cairo_pattern_destroy(dim);

    /* 2. Search Pill ("Type to search") */
    double search_y = 26.0 - (1.0 - e) * 20.0;
    double sw = 320.0;
    double sh = 36.0;
    double sx = (w - sw) * 0.5;
    app->r_search = (Rect){ sx, search_y, sw, sh };

    rounded_rect(cr, sx, search_y, sw, sh, 18.0);
    cairo_set_source_rgba(cr, 0.220, 0.251, 0.365, 0.56 * e);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 0.537, 0.706, 0.980, (app->search[0] ? 0.65 : 0.22) * e);
    cairo_set_line_width(cr, 1.2);
    cairo_stroke(cr);

    cairo_set_source_rgba(cr, 0.80, 0.84, 0.96, 0.85 * e);
    cairo_set_line_width(cr, 1.7);
    cairo_new_sub_path(cr);
    cairo_arc(cr, sx + 22, search_y + 17, 5.0, 0, 2 * M_PI);
    cairo_move_to(cr, sx + 25.5, search_y + 20.5);
    cairo_line_to(cr, sx + 29.5, search_y + 24.5);
    cairo_stroke(cr);

    if (app->search[0]) {
        draw_text_left(cr, sx + 40, search_y + 22.5, app->search, 0.95, 0.97, 1.0, e, 1, 12.0);
    } else {
        draw_text_left(cr, sx + 40, search_y + 22.5, "Type to search", 0.76, 0.80, 0.92, 0.78 * e, 0, 11.2);
    }

    /* Reset per-frame hitboxes */
    for (int i = 0; i < app->win_count; i++) {
        app->wins[i].r_card = (Rect){0,0,0,0};
        app->wins[i].r_close = (Rect){0,0,0,0};
    }
    for (int i = 0; i < MAX_WS; i++) {
        app->r_ws[i] = (Rect){0,0,0,0};
        app->r_ws_pill[i] = (Rect){0,0,0,0};
    }
    app->r_peek_prev = (Rect){0,0,0,0};
    app->r_peek_next = (Rect){0,0,0,0};
    app->r_app_n = 0;

    int aws = app->active_ws;
    if (aws < 1) aws = 1;

    /* 3A. Activities Windows Overview Mode (Arch GNOME style) */
    if (apps_e < 0.99) {
        double wa = e * (1.0 - apps_e);
        /* Dynamic minimal workspace indicator pills at top-left (only when >1 active WS) */
        if (aws > 1) {
            double px = 22.0;
            double py = 36.0;
            for (int i = 0; i < aws; i++) {
                double active_amt = fmax(0.0, 1.0 - fabs(app->ws_sel_pos - i));
                double pw = 8.0 + 18.0 * active_amt;
                app->r_ws_pill[i] = (Rect){ px - 4, py - 8, pw + 8, 22 };
                rounded_rect(cr, px, py, pw, 6.0, 3.0);
                cairo_set_source_rgba(cr, 0.92, 0.95, 1.0, (0.35 + 0.60 * active_amt) * wa);
                cairo_fill(cr);
                px += pw + 7.0;
            }
        }

        double stage_w = fmin(w * 0.78, 1460.0);
        double stage_h = h - 208.0;
        double stage_y = 82.0 + (1.0 - e) * 16.0;
        double stage_x = (w - stage_w) * 0.5;
        double stage_gap = 46.0;
        app->r_stage = (Rect){ stage_x, stage_y, stage_w, stage_h };

        /* Current workspace stage + smooth neighbor peek */
        double cur_x = stage_x + (app->cur_ws - app->ws_sel_pos) * (stage_w + stage_gap);
        draw_workspace_windows(cr, app, app->cur_ws, cur_x, stage_y, stage_w, stage_h, wa, 1);

        if (app->cur_ws > 0) {
            double px = cur_x - stage_gap - stage_w;
            double vis_w = px + stage_w;
            if (vis_w > 0) {
                app->r_peek_prev = (Rect){ 0, stage_y, fmax(vis_w, 80.0), stage_h };
                draw_workspace_windows(cr, app, app->cur_ws - 1, px, stage_y + 24, stage_w, stage_h - 48,
                                       wa * (app->hover_peek_prev ? 0.72 : 0.45), 0);
            }
        }
        if (app->cur_ws + 1 < aws) {
            double nx = cur_x + stage_w + stage_gap;
            if (nx < w) {
                app->r_peek_next = (Rect){ nx, stage_y, w - nx, stage_h };
                draw_workspace_windows(cr, app, app->cur_ws + 1, nx, stage_y + 24, stage_w, stage_h - 48,
                                       wa * (app->hover_peek_next ? 0.72 : 0.45), 0);
            }
        }
    }

    /* 3B. App Grid Mode (when clicking 9-dots or typing search) */
    if (apps_e > 0.01) {
        double ga = e * apps_e;
        /* Only show compact dynamic workspace thumbnails if >1 active workspace (never 4 empty boxes) */
        double grid_y0 = 150.0 + ((h > 860) ? (h - 800) * 0.20 : 0.0);
        if (aws > 1) {
            double ws_w = 176.0;
            double ws_h = 104.0;
            double ws_gap = 16.0;
            double tot_ws_w = aws * ws_w + (aws - 1) * ws_gap;
            double ws_x0 = (w - tot_ws_w) * 0.5;
            double ws_y = 84.0;

            for (int i = 0; i < aws; i++) {
                double rx = ws_x0 + i * (ws_w + ws_gap);
                app->r_ws[i] = (Rect){ rx, ws_y, ws_w, ws_h };
                double active_amt = fmax(0.0, 1.0 - fabs(app->ws_sel_pos - i));
                int hov = app->hovering && app->hover_ws_idx == i;

                rounded_rect(cr, rx, ws_y, ws_w, ws_h, 11.0);
                cairo_set_source_rgba(cr, 0.118, 0.137, 0.212, (0.76 + 0.14 * active_amt) * ga);
                cairo_fill_preserve(cr);
                cairo_set_source_rgba(cr,
                                      active_amt > 0.05 ? 0.537 : 0.80,
                                      active_amt > 0.05 ? 0.706 : 0.84,
                                      active_amt > 0.05 ? 0.980 : 0.96,
                                      (active_amt > 0.05 ? (0.45 + 0.50 * active_amt) : (hov ? 0.42 : 0.16)) * ga);
                cairo_set_line_width(cr, active_amt > 0.05 ? 2.0 : 1.1);
                cairo_stroke(cr);

                int any = 0;
                for (int wi = 0; wi < app->win_count; wi++) {
                    WinCard *wc = &app->wins[wi];
                    if (wc->desktop != i && wc->desktop != -1) continue;
                    any = 1;
                    double wx = rx + 6.0 + (double)wc->x / w * (ws_w - 12.0);
                    double wy = ws_y + 6.0 + (double)wc->y / h * (ws_h - 12.0);
                    double ww = fmax(16.0, (double)wc->w / w * (ws_w - 12.0));
                    double wh = fmax(12.0, (double)wc->h / h * (ws_h - 12.0));
                    if (wx + ww > rx + ws_w - 4.0) ww = (rx + ws_w - 4.0) - wx;
                    if (wy + wh > ws_y + ws_h - 4.0) wh = (ws_y + ws_h - 4.0) - wy;
                    if (ww > 6.0 && wh > 6.0) {
                        rounded_rect(cr, wx, wy, ww, wh, 4.0);
                        cairo_set_source_rgba(cr, 0.22, 0.26, 0.40, 0.92 * ga);
                        cairo_fill_preserve(cr);
                        cairo_set_source_rgba(cr, 0.54, 0.71, 0.98, 0.55 * ga);
                        cairo_set_line_width(cr, 0.9);
                        cairo_stroke(cr);
                    }
                }
                if (!any) {
                    char wl[16];
                    snprintf(wl, sizeof(wl), "WS %d", i + 1);
                    draw_text_center(cr, rx + ws_w * 0.5, ws_y + ws_h * 0.5 + 4, wl,
                                     0.65, 0.70, 0.85, 0.55 * ga, 1, 10.5);
                }
            }
            grid_y0 = ws_y + ws_h + 36.0;
        }

        const int cols = 6;
        const int rows = 2;
        const int per_page = cols * rows;
        int total_pages = (app->filtered_count + per_page - 1) / per_page;
        if (total_pages < 1) total_pages = 1;
        if (app->target_page >= total_pages) app->target_page = total_pages - 1;

        double cell_w = 136.0;
        double cell_h = 122.0;
        double grid_w = cols * cell_w;
        double grid_x0 = (w - grid_w) * 0.5;

        int p = app->target_page;
        int start_idx = p * per_page;
        int end_idx = start_idx + per_page;
        if (end_idx > app->filtered_count) end_idx = app->filtered_count;

        if (app->filtered_count == 0) {
            draw_text_center(cr, w * 0.5, grid_y0 + 100, "No matching applications",
                             0.75, 0.78, 0.90, 0.8 * ga, 0, 13.0);
        } else {
            for (int k = start_idx; k < end_idx; k++) {
                int idx = app->filtered[k];
                int local = k - start_idx;
                int col = local % cols;
                int row = local / cols;

                double slide_off = (1.0 - apps_e) * 18.0;
                double cx = grid_x0 + col * cell_w + cell_w * 0.5;
                double cy = grid_y0 + row * cell_h + cell_h * 0.5 + slide_off;
                Rect rc = { cx - 54, cy - 52, 108, 106 };
                app->r_app[app->r_app_n] = rc;
                app->r_app_idx[app->r_app_n] = idx;
                app->r_app_n++;

                int hov = app->hovering && app->hover_app_idx == idx;
                if (hov) {
                    rounded_rect(cr, rc.x, rc.y, rc.w, rc.h, 16.0);
                    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.13 * ga);
                    cairo_fill(cr);
                }
                double icon_sc = (0.86 + 0.14 * apps_e) * app->hover_scale[idx];
                draw_pixbuf_scaled(cr, app->apps[idx].pb64, cx, cy - 12.0, icon_sc, ga);
                draw_text_center(cr, cx, cy + 38.0, app->apps[idx].name,
                                 0.94, 0.96, 1.0, ga, hov ? 1 : 0, 10.6);
            }
        }

        double dots_y = grid_y0 + rows * cell_h + 16.0;
        double dots_w = total_pages * 18.0;
        for (int pi = 0; pi < total_pages; pi++) {
            double dx = (w - dots_w) * 0.5 + pi * 18.0 + 9.0;
            cairo_new_sub_path(cr);
            cairo_arc(cr, dx, dots_y, pi == app->target_page ? 4.2 : 3.2, 0, 2 * M_PI);
            cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, (pi == app->target_page ? 0.92 : 0.32) * ga);
            cairo_fill(cr);
        }
        app->r_prev_pg = (Rect){0,0,0,0};
        app->r_next_pg = (Rect){0,0,0,0};
        if (total_pages > 1) {
            if (app->target_page > 0) {
                app->r_prev_pg = (Rect){ grid_x0 - 52, grid_y0 + cell_h - 20, 38, 38 };
                rounded_rect(cr, app->r_prev_pg.x, app->r_prev_pg.y, 38, 38, 19.0);
                cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.14 * ga);
                cairo_fill(cr);
                draw_text_center(cr, app->r_prev_pg.x + 19, app->r_prev_pg.y + 24, "<", 0.95, 0.97, 1.0, ga, 1, 14.0);
            }
            if (app->target_page + 1 < total_pages) {
                app->r_next_pg = (Rect){ grid_x0 + grid_w + 14, grid_y0 + cell_h - 20, 38, 38 };
                rounded_rect(cr, app->r_next_pg.x, app->r_next_pg.y, 38, 38, 19.0);
                cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.14 * ga);
                cairo_fill(cr);
                draw_text_center(cr, app->r_next_pg.x + 19, app->r_next_pg.y + 24, ">", 0.95, 0.97, 1.0, ga, 1, 14.0);
            }
        }
    }

    /* 4. Floating GNOME Dock at Bottom */
    int pinned_indices[MAX_APPS];
    int pn = 0;
    for (int i = 0; i < app->app_count; i++) {
        if (app->apps[i].pinned) pinned_indices[pn++] = i;
    }
    double item_sp = 58.0;
    double dock_pad = 16.0;
    double dock_w = dock_pad * 2 + pn * item_sp + 46.0;
    double dock_h = 68.0;
    double dock_x = (w - dock_w) * 0.5;
    double dock_y = h - dock_h - 14.0;

    rounded_rect(cr, dock_x, dock_y, dock_w, dock_h, 22.0);
    cairo_set_source_rgba(cr, 0.118, 0.129, 0.184, 0.92 * e);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 0.80, 0.84, 0.96, 0.18 * e);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    app->r_dock_n = 0;
    double ix = dock_x + dock_pad + item_sp * 0.5;
    for (int i = 0; i < pn; i++) {
        int idx = pinned_indices[i];
        Rect rd = { ix - 26, dock_y + 4, 52, 60 };
        app->r_dock[app->r_dock_n] = rd;
        app->r_dock_idx[app->r_dock_n] = idx;
        app->r_dock_n++;

        int hov = app->hovering && app->hover_dock_idx == idx;
        if (hov) {
            rounded_rect(cr, rd.x + 2, dock_y + 7, rd.w - 4, 50, 14.0);
            cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.12 * e);
            cairo_fill(cr);
        }
        double sc = app->dock_scale[idx];
        double lift = (sc - 1.0) * 26.0;
        draw_pixbuf_scaled(cr, app->apps[idx].pb48, ix, dock_y + 31.0 - lift, sc, e);

        if (find_running_win(app, idx, NULL) != None) {
            cairo_new_sub_path(cr);
            cairo_arc(cr, ix, dock_y + 60.5, 2.5, 0, 2 * M_PI);
            cairo_set_source_rgba(cr, 0.537, 0.706, 0.980, e);
            cairo_fill(cr);
        }
        ix += item_sp;
    }

    double div_x = dock_x + dock_w - 50.0;
    cairo_set_source_rgba(cr, 0.80, 0.84, 0.96, 0.18 * e);
    cairo_set_line_width(cr, 1.0);
    cairo_move_to(cr, div_x, dock_y + 16);
    cairo_line_to(cr, div_x, dock_y + dock_h - 16);
    cairo_stroke(cr);

    double dcx = dock_x + dock_w - 27.0;
    double dcy = dock_y + dock_h * 0.5;
    app->r_dots = (Rect){ dcx - 18, dock_y + 10, 36, 48 };
    if ((app->hovering && app->hover_dots) || app->show_apps) {
        rounded_rect(cr, dcx - 18, dock_y + 12, 36, 44, 12.0);
        cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, (app->show_apps ? 0.22 : 0.14) * e);
        cairo_fill(cr);
    }
    cairo_set_source_rgba(cr, 0.92, 0.95, 1.0, 0.92 * e);
    for (int gy = -1; gy <= 1; gy++) {
        for (int gx = -1; gx <= 1; gx++) {
            cairo_new_sub_path(cr);
            cairo_arc(cr, dcx + gx * 7.0, dcy + gy * 7.0, 2.1, 0, 2 * M_PI);
            cairo_fill(cr);
        }
    }

    if (app->hovering && app->hover_dock_idx >= 0) {
        for (int i = 0; i < app->r_dock_n; i++) {
            if (app->r_dock_idx[i] == app->hover_dock_idx) {
                double tx = app->r_dock[i].x + app->r_dock[i].w * 0.5;
                double ty = dock_y - 10.0;
                const char *lbl = app->apps[app->hover_dock_idx].name;
                rounded_rect(cr, tx - 56, ty - 24, 112, 22, 8.0);
                cairo_set_source_rgba(cr, 0.09, 0.10, 0.15, 0.94 * e);
                cairo_fill_preserve(cr);
                cairo_set_source_rgba(cr, 0.35, 0.40, 0.58, 0.5 * e);
                cairo_set_line_width(cr, 1.0);
                cairo_stroke(cr);
                draw_text_center(cr, tx, ty - 9, lbl, 0.95, 0.97, 1.0, e, 1, 9.8);
                break;
            }
        }
    }

    cairo_destroy(cr);
    return FALSE;
}

static gboolean on_anim_tick(gpointer data) {
    OverviewApp *app = (OverviewApp *)data;
    gint64 now = g_get_monotonic_time();
    double dt = (app->last_tick_us > 0) ? ((double)(now - app->last_tick_us) / 1000000.0) : (1.0 / 60.0);
    app->last_tick_us = now;
    if (dt < 0.004) dt = 0.004;
    if (dt > 0.045) dt = 0.045;

    int dirty = 0;

    if (g_sig_close) {
        g_sig_close = 0;
        start_close(app, NULL);
    }

    if (!app->closing && app->anim_t < 1.0) {
        app->anim_t += dt / 0.18;
        if (app->anim_t > 1.0) app->anim_t = 1.0;
        dirty = 1;
    } else if (app->closing) {
        app->anim_t -= dt / 0.14;
        if (app->anim_t <= 0.0) {
            app->anim_t = 0.0;
            if (app->pending_win != None) {
                focus_x11_window(app->pending_win, app->pending_ws, app->num_ws);
            } else if (app->pending_cmd[0]) {
                spawn_cmd(app->pending_cmd);
            }
            gtk_main_quit();
            return FALSE;
        }
        dirty = 1;
    }

    double apps_target = app->show_apps ? 1.0 : 0.0;
    if (fabs(app->apps_t - apps_target) > 0.004) {
        double step = (apps_target > app->apps_t) ? (dt / 0.16) : -(dt / 0.16);
        app->apps_t += step;
        if ((step > 0 && app->apps_t > apps_target) || (step < 0 && app->apps_t < apps_target)) {
            app->apps_t = apps_target;
        }
        dirty = 1;
    } else if (app->apps_t != apps_target) {
        app->apps_t = apps_target;
        dirty = 1;
    }

    double k = 1.0 - exp(-22.0 * dt);
    if (fabs(app->ws_sel_pos - (double)app->cur_ws) > 0.005) {
        app->ws_sel_pos += ((double)app->cur_ws - app->ws_sel_pos) * k;
        dirty = 1;
    } else if (app->ws_sel_pos != (double)app->cur_ws) {
        app->ws_sel_pos = (double)app->cur_ws;
        dirty = 1;
    }

    for (int i = 0; i < app->win_count; i++) {
        double ts = (app->hovering && (app->hover_win_idx == i || app->hover_close_idx == i)) ? 1.035 : 1.0;
        if (fabs(app->wins[i].scale - ts) > 0.003) {
            app->wins[i].scale += (ts - app->wins[i].scale) * k;
            dirty = 1;
        } else if (app->wins[i].scale != ts) {
            app->wins[i].scale = ts;
            dirty = 1;
        }
    }

    for (int i = 0; i < app->app_count; i++) {
        double target_g = (app->hovering && app->hover_app_idx == i) ? 1.11 : 1.0;
        if (fabs(app->hover_scale[i] - target_g) > 0.004) {
            app->hover_scale[i] += (target_g - app->hover_scale[i]) * k;
            dirty = 1;
        } else if (app->hover_scale[i] != target_g) {
            app->hover_scale[i] = target_g;
            dirty = 1;
        }

        double target_d = (app->hovering && app->hover_dock_idx == i) ? 1.18 : 1.0;
        if (fabs(app->dock_scale[i] - target_d) > 0.004) {
            app->dock_scale[i] += (target_d - app->dock_scale[i]) * k;
            dirty = 1;
        } else if (app->dock_scale[i] != target_d) {
            app->dock_scale[i] = target_d;
            dirty = 1;
        }
    }

    if (!app->kbd_grabbed && app->window && app->window->window) {
        if (gdk_keyboard_grab(app->window->window, TRUE, GDK_CURRENT_TIME) == GDK_GRAB_SUCCESS) {
            app->kbd_grabbed = 1;
        }
    }

    if (dirty) gtk_widget_queue_draw(app->window);
    return TRUE;
}

static gboolean on_motion(GtkWidget *w, GdkEventMotion *ev, gpointer data) {
    (void)w;
    OverviewApp *app = (OverviewApp *)data;
    app->hx = ev->x;
    app->hy = ev->y;
    app->hovering = 1;

    int prev_app = app->hover_app_idx;
    int prev_dock = app->hover_dock_idx;
    int prev_ws = app->hover_ws_idx;
    int prev_win = app->hover_win_idx;
    int prev_close = app->hover_close_idx;
    int prev_dots = app->hover_dots;
    int prev_pp = app->hover_peek_prev;
    int prev_pn = app->hover_peek_next;

    app->hover_app_idx = -1;
    app->hover_dock_idx = -1;
    app->hover_ws_idx = -1;
    app->hover_win_idx = -1;
    app->hover_close_idx = -1;
    app->hover_dots = pt_in_rect(ev->x, ev->y, app->r_dots);
    app->hover_peek_prev = pt_in_rect(ev->x, ev->y, app->r_peek_prev);
    app->hover_peek_next = pt_in_rect(ev->x, ev->y, app->r_peek_next);

    for (int i = 0; i < app->win_count; i++) {
        if (pt_in_rect(ev->x, ev->y, app->wins[i].r_close)) {
            app->hover_close_idx = i;
            break;
        }
        if (pt_in_rect(ev->x, ev->y, app->wins[i].r_card)) {
            app->hover_win_idx = i;
            break;
        }
    }
    for (int i = 0; i < app->r_app_n; i++) {
        if (pt_in_rect(ev->x, ev->y, app->r_app[i])) {
            app->hover_app_idx = app->r_app_idx[i];
            break;
        }
    }
    for (int i = 0; i < app->r_dock_n; i++) {
        if (pt_in_rect(ev->x, ev->y, app->r_dock[i])) {
            app->hover_dock_idx = app->r_dock_idx[i];
            break;
        }
    }
    for (int i = 0; i < app->active_ws && i < MAX_WS; i++) {
        if (pt_in_rect(ev->x, ev->y, app->r_ws[i]) || pt_in_rect(ev->x, ev->y, app->r_ws_pill[i])) {
            app->hover_ws_idx = i;
            break;
        }
    }

    if (prev_app != app->hover_app_idx || prev_dock != app->hover_dock_idx ||
        prev_ws != app->hover_ws_idx || prev_win != app->hover_win_idx ||
        prev_close != app->hover_close_idx || prev_dots != app->hover_dots ||
        prev_pp != app->hover_peek_prev || prev_pn != app->hover_peek_next) {
        gtk_widget_queue_draw(app->window);
    }
    return FALSE;
}

static gboolean on_button_press(GtkWidget *w, GdkEventButton *ev, gpointer data) {
    (void)w;
    OverviewApp *app = (OverviewApp *)data;
    if (ev->button != 1 || app->closing) return FALSE;

    if (!app->show_apps) {
        for (int i = 0; i < app->win_count; i++) {
            if (pt_in_rect(ev->x, ev->y, app->wins[i].r_close)) {
                close_x11_window(app->wins[i].xid);
                if (app->wins[i].thumb) cairo_surface_destroy(app->wins[i].thumb);
                for (int j = i; j + 1 < app->win_count; j++) {
                    app->wins[j] = app->wins[j + 1];
                }
                app->win_count--;
                recompute_active_workspaces(app);
                if (app->cur_ws >= app->active_ws) {
                    switch_workspace(app, app->active_ws - 1);
                }
                app->hover_win_idx = -1;
                app->hover_close_idx = -1;
                gtk_widget_queue_draw(app->window);
                return TRUE;
            }
            if (pt_in_rect(ev->x, ev->y, app->wins[i].r_card)) {
                start_close_focus(app, app->wins[i].xid, app->wins[i].desktop);
                return TRUE;
            }
        }
        if (pt_in_rect(ev->x, ev->y, app->r_peek_prev) && app->cur_ws > 0) {
            switch_workspace(app, app->cur_ws - 1);
            gtk_widget_queue_draw(app->window);
            return TRUE;
        }
        if (pt_in_rect(ev->x, ev->y, app->r_peek_next) && app->cur_ws + 1 < app->active_ws) {
            switch_workspace(app, app->cur_ws + 1);
            gtk_widget_queue_draw(app->window);
            return TRUE;
        }
    }

    for (int i = 0; i < app->active_ws && i < MAX_WS; i++) {
        if (pt_in_rect(ev->x, ev->y, app->r_ws[i])) {
            switch_workspace(app, i);
            start_close(app, NULL);
            return TRUE;
        }
        if (pt_in_rect(ev->x, ev->y, app->r_ws_pill[i])) {
            switch_workspace(app, i);
            gtk_widget_queue_draw(app->window);
            return TRUE;
        }
    }
    for (int i = 0; i < app->r_app_n; i++) {
        if (pt_in_rect(ev->x, ev->y, app->r_app[i])) {
            activate_app_entry(app, app->r_app_idx[i], ev->state);
            return TRUE;
        }
    }
    for (int i = 0; i < app->r_dock_n; i++) {
        if (pt_in_rect(ev->x, ev->y, app->r_dock[i])) {
            activate_app_entry(app, app->r_dock_idx[i], ev->state);
            return TRUE;
        }
    }
    if (pt_in_rect(ev->x, ev->y, app->r_prev_pg) && app->target_page > 0) {
        app->target_page--;
        gtk_widget_queue_draw(app->window);
        return TRUE;
    }
    if (pt_in_rect(ev->x, ev->y, app->r_next_pg)) {
        app->target_page++;
        gtk_widget_queue_draw(app->window);
        return TRUE;
    }
    if (pt_in_rect(ev->x, ev->y, app->r_dots)) {
        app->show_apps = !app->show_apps;
        gtk_widget_queue_draw(app->window);
        return TRUE;
    }
    if (pt_in_rect(ev->x, ev->y, app->r_search)) {
        return TRUE;
    }

    start_close(app, NULL);
    return TRUE;
}

static gboolean on_key_press(GtkWidget *w, GdkEventKey *ev, gpointer data) {
    (void)w;
    OverviewApp *app = (OverviewApp *)data;
    if (app->closing) return TRUE;

    if (ev->keyval == GDK_Escape || ev->keyval == GDK_Super_L || ev->keyval == GDK_Super_R) {
        start_close(app, NULL);
        return TRUE;
    }
    if (ev->keyval == GDK_Return || ev->keyval == GDK_KP_Enter) {
        if (app->show_apps && app->filtered_count > 0) {
            activate_app_entry(app, app->filtered[0], ev->state);
        } else {
            start_close(app, NULL);
        }
        return TRUE;
    }
    if (ev->keyval == GDK_Left && !app->search[0]) {
        if (app->cur_ws > 0) switch_workspace(app, app->cur_ws - 1);
        return TRUE;
    }
    if (ev->keyval == GDK_Right && !app->search[0]) {
        if (app->cur_ws + 1 < app->active_ws) switch_workspace(app, app->cur_ws + 1);
        return TRUE;
    }
    if (ev->keyval == GDK_BackSpace) {
        size_t len = strlen(app->search);
        if (len > 0) {
            app->search[len - 1] = '\0';
            rebuild_filter(app);
            gtk_widget_queue_draw(app->window);
        }
        return TRUE;
    }
    if (ev->keyval >= 0x20 && ev->keyval <= 0x7e &&
        !(ev->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK | GDK_MOD4_MASK))) {
        size_t len = strlen(app->search);
        if (len + 1 < sizeof(app->search)) {
            app->search[len] = (char)ev->keyval;
            app->search[len + 1] = '\0';
            app->show_apps = 1;
            rebuild_filter(app);
            gtk_widget_queue_draw(app->window);
        }
        return TRUE;
    }
    return FALSE;
}

static gboolean on_scroll(GtkWidget *w, GdkEventScroll *ev, gpointer data) {
    (void)w;
    OverviewApp *app = (OverviewApp *)data;
    if (app->show_apps) {
        int per_page = 10;
        int total_pages = (app->filtered_count + per_page - 1) / per_page;
        if (ev->direction == GDK_SCROLL_DOWN || ev->direction == GDK_SCROLL_RIGHT) {
            if (app->target_page + 1 < total_pages) {
                app->target_page++;
                gtk_widget_queue_draw(app->window);
            }
        } else if (ev->direction == GDK_SCROLL_UP || ev->direction == GDK_SCROLL_LEFT) {
            if (app->target_page > 0) {
                app->target_page--;
                gtk_widget_queue_draw(app->window);
            }
        }
    } else {
        if ((ev->direction == GDK_SCROLL_DOWN || ev->direction == GDK_SCROLL_RIGHT) &&
            app->cur_ws + 1 < app->active_ws) {
            switch_workspace(app, app->cur_ws + 1);
        } else if ((ev->direction == GDK_SCROLL_UP || ev->direction == GDK_SCROLL_LEFT) &&
                   app->cur_ws > 0) {
            switch_workspace(app, app->cur_ws - 1);
        }
    }
    return TRUE;
}

static void on_realize(GtkWidget *w, gpointer data) {
    (void)data;
    if (!w || !w->window) return;
    gdk_window_set_override_redirect(w->window, TRUE);
    gdk_window_set_back_pixmap(w->window, NULL, FALSE);
}

int main(int argc, char *argv[]) {
    FILE *pf = fopen(PID_FILE, "r");
    if (pf) {
        int old_pid = 0;
        if (fscanf(pf, "%d", &old_pid) == 1 && old_pid > 1) {
            if (kill(old_pid, SIGUSR1) == 0) {
                fclose(pf);
                return 0;
            }
        }
        fclose(pf);
    }

    int start_apps = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--apps") == 0) start_apps = 1;
    }

    gtk_init(&argc, &argv);

    OverviewApp app;
    memset(&app, 0, sizeof(app));
    app.hover_app_idx = -1;
    app.hover_dock_idx = -1;
    app.hover_ws_idx = -1;
    app.hover_win_idx = -1;
    app.hover_close_idx = -1;
    app.pending_win = None;
    app.show_apps = start_apps;
    app.apps_t = start_apps ? 1.0 : 0.0;

    GdkScreen *scr = gdk_screen_get_default();
    app.scr_w = gdk_screen_get_width(scr);
    app.scr_h = gdk_screen_get_height(scr);
    if (app.scr_w < 800) app.scr_w = 1920;
    if (app.scr_h < 600) app.scr_h = 1080;

    pf = fopen(PID_FILE, "w");
    if (pf) { fprintf(pf, "%d\n", (int)getpid()); fclose(pf); }
    signal(SIGUSR1, on_sig_usr1);

    init_apps(&app);
    int rw = app.scr_w, rh = app.scr_h;
    GdkPixbuf *raw_shot = capture_blurred_desktop(&app, &rw, &rh);
    probe_x11_state(&app, raw_shot, rw, rh);
    if (raw_shot) g_object_unref(raw_shot);

    app.ws_sel_pos = (double)app.cur_ws;
    app.anim_t = 0.14;

    app.window = gtk_window_new(GTK_WINDOW_POPUP);
    gtk_window_set_title(GTK_WINDOW(app.window), "phantom-overview");
    gtk_window_set_default_size(GTK_WINDOW(app.window), app.scr_w, app.scr_h);
    gtk_widget_set_size_request(app.window, app.scr_w, app.scr_h);
    gtk_window_move(GTK_WINDOW(app.window), 0, 0);
    gtk_widget_set_app_paintable(app.window, TRUE);
    gtk_widget_set_double_buffered(app.window, TRUE);
    gtk_widget_add_events(app.window,
        GDK_BUTTON_PRESS_MASK | GDK_POINTER_MOTION_MASK |
        GDK_KEY_PRESS_MASK | GDK_SCROLL_MASK);

    g_signal_connect(app.window, "realize", G_CALLBACK(on_realize), &app);
    g_signal_connect(app.window, "destroy", G_CALLBACK(gtk_main_quit), NULL);
    g_signal_connect(app.window, "expose-event", G_CALLBACK(on_expose), &app);
    g_signal_connect(app.window, "button-press-event", G_CALLBACK(on_button_press), &app);
    g_signal_connect(app.window, "motion-notify-event", G_CALLBACK(on_motion), &app);
    g_signal_connect(app.window, "key-press-event", G_CALLBACK(on_key_press), &app);
    g_signal_connect(app.window, "scroll-event", G_CALLBACK(on_scroll), &app);

    app.last_tick_us = g_get_monotonic_time();
    g_timeout_add_full(G_PRIORITY_HIGH, 10, on_anim_tick, &app, NULL);

    gtk_widget_realize(app.window);
    gtk_window_move(GTK_WINDOW(app.window), 0, 0);
    gtk_widget_show(app.window);
    gdk_window_raise(app.window->window);
    gdk_window_process_updates(app.window->window, TRUE);
    if (gdk_keyboard_grab(app.window->window, TRUE, GDK_CURRENT_TIME) == GDK_GRAB_SUCCESS) {
        app.kbd_grabbed = 1;
    }
    gtk_main();

    gdk_keyboard_ungrab(GDK_CURRENT_TIME);
    unlink(PID_FILE);
    for (int i = 0; i < app.win_count; i++) {
        if (app.wins[i].thumb) cairo_surface_destroy(app.wins[i].thumb);
    }
    if (app.blur_surf) cairo_surface_destroy(app.blur_surf);
    if (app.wall_surf) cairo_surface_destroy(app.wall_surf);
    return 0;
}
