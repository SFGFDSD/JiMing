/* Sail: GTK is used only as WebKit's Wayland client. The desktop owns the
 * navigation UI, damage, input dispatch, file management and window layout. */
#define _GNU_SOURCE
#include <webkit2/webkit2.h>
#include <glib-unix.h>
#include <sys/socket.h>
#include <fcntl.h>
#include <unistd.h>
#include "sail.h"
static int port = -1;
static WebKitWebView *web;
static int loading;
static gboolean local_app, observe;

static void report(int op, int val, const char *s) {
    if (port < 0)
        return;
    struct sail_msg m = {op, val, ""};
    if (s)
        g_strlcpy(m.text, s, sizeof(m.text));
    send(port, &m, 9 + strlen(m.text), MSG_NOSIGNAL | MSG_DONTWAIT);
}

static void navigate(const char *url) {
    if (!url || !*url)
        return;
    const char *scheme = g_uri_peek_scheme(url);
    if (scheme && (!g_ascii_strcasecmp(scheme, "http") || !g_ascii_strcasecmp(scheme, "https") ||
                   !g_ascii_strcasecmp(scheme, "file") || !g_ascii_strcasecmp(scheme, "about"))) {
        webkit_web_view_load_uri(web, url);
        return;
    }
    char *address;
    if (strchr(url, '.') && !strchr(url, ' '))
        address = g_strconcat("https://", url, NULL);
    else {
        char *esc = g_uri_escape_string(url, NULL, FALSE);
        address = g_strconcat("https://www.bing.com/search?q=", esc, NULL);
        g_free(esc);
    }
    webkit_web_view_load_uri(web, address);
    g_free(address);
}

static void status(void) {
    report(SAIL_CAPS, webkit_web_view_can_go_back(web) | (webkit_web_view_can_go_forward(web) << 1),
           NULL);
}

static void changed(WebKitWebView *w, WebKitLoadEvent ev, gpointer ctx) {
    const char *uri = webkit_web_view_get_uri(w);
    if (observe)
        fprintf(stderr, "[Sail] navigation %d %.160s\n", ev, uri ? uri : "");
    loading = ev != WEBKIT_LOAD_FINISHED;
    if (!loading && local_app && uri && g_str_has_prefix(uri, CINEMA))
        fprintf(stderr, "[Sail] local media ready (document)\n");
    report(SAIL_ADDRESS, ev, uri);
    /* Do not infer a verified TLS connection just from user-supplied text. */
    GTlsCertificate *cert = NULL;
    GTlsCertificateFlags errors = 0;
    gboolean ok = (ev == WEBKIT_LOAD_COMMITTED || ev == WEBKIT_LOAD_FINISHED) && uri &&
                  g_str_has_prefix(uri, "https://") &&
                  webkit_web_view_get_tls_info(w, &cert, &errors) && cert && !errors;
    report(SAIL_TLS, ok, NULL);
    report(SAIL_PROGRESS, loading ? (int)(webkit_web_view_get_estimated_load_progress(w) * 100) : 100,
           NULL);
    status();
}

static gboolean failed(WebKitWebView *w, WebKitLoadEvent ev, const char *uri, GError *error,
                       gpointer ctx) {
    if (!g_error_matches(error, WEBKIT_NETWORK_ERROR, WEBKIT_NETWORK_ERROR_CANCELLED) &&
        !g_error_matches(error, WEBKIT_POLICY_ERROR,
                         WEBKIT_POLICY_ERROR_FRAME_LOAD_INTERRUPTED_BY_POLICY_CHANGE)) {
        report(SAIL_ERROR, error->code, error->message);
        if (observe)
            fprintf(stderr, "[Sail] load error %.120s %s\n", uri, error->message);
    }
    return FALSE;
}

static void title(WebKitWebView *w, GParamSpec *p, gpointer d) {
    const char *t = webkit_web_view_get_title(w);
    report(SAIL_TITLE, 0, t);
    if (observe)
        fprintf(stderr, "[Sail] title %.180s\n", t ? t : "");
    status();
}

static void progress(WebKitWebView *w, GParamSpec *p, gpointer d) {
    if (loading)
        report(SAIL_PROGRESS, (int)(webkit_web_view_get_estimated_load_progress(w) * 100), NULL);
}

static void uri(WebKitWebView *w, GParamSpec *p, gpointer d) {
    report(SAIL_ADDRESS, 4, webkit_web_view_get_uri(w));
}

static void sound(WebKitWebView *w, GParamSpec *p, gpointer d) {
    int a = webkit_web_view_is_playing_audio(w);
    report(SAIL_SOUND, a, NULL);
    fprintf(stderr, "[Sail] playing-audio=%d\n", a);
}

static gboolean fullscreen(WebKitWebView *w, gpointer flag) {
    report(SAIL_FULL, GPOINTER_TO_INT(flag), NULL);
    return FALSE;
}

static void crashed(WebKitWebView *w, WebKitWebProcessTerminationReason why, gpointer d) {
    report(SAIL_ERROR, why, "网页进程退出，可刷新重试");
    fprintf(stderr, "[Sail] web process terminated: %d\n", why);
}

static WebKitWebView *new_window(WebKitWebView *w, WebKitNavigationAction *a, gpointer d) {
    WebKitURIRequest *r = webkit_navigation_action_get_request(a);
    if (!local_app && webkit_navigation_action_is_user_gesture(a) && r) {
        const char *url = webkit_uri_request_get_uri(r);
        if (url && (g_str_has_prefix(url, "https://") || g_str_has_prefix(url, "http://")))
            navigate(url);
    }
    return NULL;
}

static gboolean policy(WebKitWebView *w, WebKitPolicyDecision *d, WebKitPolicyDecisionType t,
                       gpointer ctx) {
    if (t == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION) {
        WebKitNavigationAction *a = webkit_navigation_policy_decision_get_navigation_action(
            WEBKIT_NAVIGATION_POLICY_DECISION(d));
        const char *to = webkit_uri_request_get_uri(webkit_navigation_action_get_request(a));
        /* A gesture on one of the two local launchers opens another window,
         * without navigating away from the start page in the main client. */
        if (!local_app && to && (!strcmp(to, CINEMA) || !strcmp(to, WHITEBOARD)) &&
            webkit_navigation_action_is_user_gesture(a) &&
            !g_strcmp0(webkit_web_view_get_uri(w), START_PAGE)) {
            webkit_policy_decision_ignore(d);
            report(SAIL_APP, 0, to);
            return TRUE;
        }
        if (local_app && to && !g_str_has_prefix(to, "file:///apps/") && strcmp(to, "about:blank")) {
            webkit_policy_decision_ignore(d);
            return TRUE;
        }
    } else if (t == WEBKIT_POLICY_DECISION_TYPE_RESPONSE && !local_app) {
        WebKitResponsePolicyDecision *r = WEBKIT_RESPONSE_POLICY_DECISION(d);
        if (!webkit_response_policy_decision_is_mime_type_supported(r) &&
            webkit_response_policy_decision_is_main_frame_main_resource(r)) {
            webkit_policy_decision_download(d);
            return TRUE;
        }
    }
    return FALSE;
}

static gboolean save_to(WebKitDownload *d, const char *name, void *x) {
    gchar *base = g_path_get_basename(name && *name ? name : "Download");
    if (*base == '.' || strlen(base) > 180 || !g_utf8_validate(base, -1, NULL)) {
        g_free(base);
        base = g_strdup("Download");
    }
    for (char *p = base; *p; p++)
        if ((guchar)*p < 32 || *p == '\\' || *p == 127)
            *p = '_';
    for (int i = 0; i < 200; i++) {
        char *path =
            i ? g_strdup_printf("/home/sky/%d-%s", i, base) : g_build_filename("/home/sky", base, NULL);
        if (!g_file_test(path, G_FILE_TEST_EXISTS)) {
            char *dest = g_filename_to_uri(path, NULL, NULL);
            g_free(path);
            if (!dest)
                break;
            webkit_download_set_allow_overwrite(d, FALSE);
            webkit_download_set_destination(d, dest);
            g_free(dest);
            g_free(base);
            return TRUE;
        }
        g_free(path);
    }
    g_free(base);
    webkit_download_cancel(d);
    return TRUE;
}

static void save_failed(WebKitDownload *d, GError *e, void *x) {
    g_object_set_data(G_OBJECT(d), "jm-failed", GINT_TO_POINTER(1));
    if (observe)
        fprintf(stderr, "[Sail] download failed: %s\n", e->message);
    report(SAIL_DOWNLOAD_FAILED, 0, NULL);
}

static void saved(WebKitDownload *d, void *x) {
    if (g_object_get_data(G_OBJECT(d), "jm-failed"))
        return;
    const char *dest = webkit_download_get_destination(d);
    gchar *path = dest ? g_filename_from_uri(dest, NULL, NULL) : NULL;
    gboolean ok = path && g_file_test(path, G_FILE_TEST_IS_REGULAR);
    if (observe)
        fprintf(stderr, "[Sail] download %s (%lu bytes)\n", ok ? "saved" : "missing",
                webkit_download_get_received_data_length(d));
    report(ok ? SAIL_SAVED : SAIL_DOWNLOAD_FAILED, 0, dest);
    g_free(path);
}

static void download(WebKitWebContext *ctx, WebKitDownload *d, void *x) {
    g_signal_connect(d, "decide-destination", G_CALLBACK(save_to), NULL);
    g_signal_connect(d, "failed", G_CALLBACK(save_failed), NULL);
    g_signal_connect(d, "finished", G_CALLBACK(saved), NULL);
}

static gboolean control(gint fd, GIOCondition cond, gpointer user) {
    struct sail_msg m = {0};
    int n = recv(fd, &m, sizeof(m) - 1, 0);
    if (n < 8) {
        gtk_main_quit();
        return FALSE;
    }
    switch (m.op) {
        case SAIL_GO:
            navigate(m.text);
            break;
        case SAIL_HOME:
            navigate(START_PAGE);
            break;
        case SAIL_BACK:
            webkit_web_view_go_back(web);
            break;
        case SAIL_FORWARD:
            webkit_web_view_go_forward(web);
            break;
        case SAIL_REFRESH:
            webkit_web_view_reload(web);
            break;
        case SAIL_STOP:
            webkit_web_view_stop_loading(web);
            break;
        case SAIL_ZOOM:
            webkit_web_view_set_zoom_level(web, m.value / 100.0);
            break;
        case SAIL_MUTE:
            webkit_web_view_set_is_muted(web, m.value);
            break;
        case SAIL_INSERT:
            if (*m.text && g_utf8_validate(m.text, -1, NULL))
                webkit_web_view_execute_editing_command_with_argument(web, "InsertText", m.text);
            break;
        case SAIL_FIND:
            if (*m.text)
                webkit_find_controller_search(
                    webkit_web_view_get_find_controller(web), m.text,
                    WEBKIT_FIND_OPTIONS_CASE_INSENSITIVE | WEBKIT_FIND_OPTIONS_WRAP_AROUND, 1000);
            else
                webkit_find_controller_search_finish(webkit_web_view_get_find_controller(web));
            break;
        case SAIL_EXIT:
            gtk_main_quit();
            return FALSE;
    }
    gtk_widget_grab_focus(GTK_WIDGET(web));
    return TRUE;
}

static void network_end(WebKitWebResource *r, gpointer user) {
    const char *uri = webkit_web_resource_get_uri(r);
    if (!uri || !g_str_has_prefix(uri, "https://"))
        return;
    GUri *u = g_uri_parse(uri, G_URI_FLAGS_ENCODED | G_URI_FLAGS_PARSE_RELAXED, NULL);
    if (!u)
        return;
    WebKitURIResponse *res = webkit_web_resource_get_response(r);
    const char *type = res ? webkit_uri_response_get_mime_type(res) : NULL;
    const char *path = g_uri_get_path(u);
    const char *host = g_uri_get_host(u);
    if (host && path &&
        (!res || webkit_uri_response_get_status_code(res) >= 400 || g_str_has_prefix(host, "api.") ||
         strstr(path, ".m4s") || strstr(path, ".mp4") ||
         (type && (strstr(type, "video") || strstr(type, "audio")))))
        fprintf(stderr, "[HTTP] %d %.48s %.90s %.38s\n",
                res ? webkit_uri_response_get_status_code(res) : 0, host,
                g_str_has_prefix(host, "api.") ? path : "", type ? type : "-");
    g_uri_unref(u);
}

static void resource(WebKitWebView *w, WebKitWebResource *r, WebKitURIRequest *req, gpointer user) {
    g_signal_connect(r, "finished", G_CALLBACK(network_end), NULL);
}

/* Optional read-only diagnostics. Never rewrites a page, touches a media URL,
 * clicks controls or bypasses user/website playback policy. */
static void sample_ready(GObject *obj, GAsyncResult *r, gpointer unused) {
    GError *err = NULL;
    JSCValue *v = webkit_web_view_evaluate_javascript_finish(WEBKIT_WEB_VIEW(obj), r, &err);
    if (v) {
        char *s = jsc_value_to_string(v);
        fprintf(stderr, "[Sail] DOM %.440s\n", s);
        g_free(s);
        g_object_unref(v);
    }
    if (err)
        g_error_free(err);
}

static gboolean sample(gpointer x) {
    webkit_web_view_evaluate_javascript(
        web,
        "(()=>{let v=document.querySelector('video,audio'); return "
        "JSON.stringify({state:document.readyState,title:document.title,mse:typeof "
        "MediaSource,mp4:document.createElement('video').canPlayType('video/mp4; "
        "codecs=\\\"avc1.42E01E, "
        "mp4a.40.2\\\"'),media:v?{time:v.currentTime,ready:v.readyState,muted:v.muted,size:[v."
        "videoWidth,v.videoHeight],paused:v.paused,frames:v.getVideoPlaybackQuality?.()."
        "totalVideoFrames,error:v.error?.message}:null})})()",
        -1, NULL, NULL, NULL, sample_ready, NULL);
    return TRUE;
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    if (argc >= 2) {
        port = atoi(argv[1]);
        if (port >= 0)
            fcntl(port, F_SETFD, FD_CLOEXEC);
    }
    const char *start = argc >= 3 ? argv[2] : START_PAGE;
    const char *role = argc >= 4 ? argv[3] : "sail";
    local_app = !strcmp(role, "cinema") || !strcmp(role, "ink");
    g_set_prgname(role);
    g_set_application_name(local_app ? role : "Sail");
    observe = g_getenv("SAIL_OBSERVE") != NULL;
    fprintf(stderr, "[Sail] WebKitGTK %d.%d.%d\n", webkit_get_major_version(),
            webkit_get_minor_version(), webkit_get_micro_version());
    gtk_init(NULL, NULL);
    fprintf(stderr, "[Sail] connected to %s\n", gdk_display_get_name(gdk_display_get_default()));
    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
    gtk_window_set_default_size(GTK_WINDOW(win), 1024, 620);
    WebKitWebContext *ctx = webkit_web_context_get_default();
    webkit_web_context_set_sandbox_enabled(ctx, FALSE);
    webkit_web_context_set_cache_model(ctx, WEBKIT_CACHE_MODEL_DOCUMENT_VIEWER);
    webkit_web_context_set_spell_checking_enabled(ctx, FALSE);
    const char *langs[] = {"zh-CN", "zh", "en", NULL};
    webkit_web_context_set_preferred_languages(ctx, langs);
    if (!local_app)
        webkit_cookie_manager_set_persistent_storage(webkit_web_context_get_cookie_manager(ctx),
                                                     "/home/sky/.cookies.sqlite",
                                                     WEBKIT_COOKIE_PERSISTENT_STORAGE_SQLITE);
    g_signal_connect(ctx, "download-started", G_CALLBACK(download), NULL);
    web = WEBKIT_WEB_VIEW(webkit_web_view_new_with_context(ctx));
    WebKitSettings *s = webkit_web_view_get_settings(web);
    webkit_settings_set_hardware_acceleration_policy(s, WEBKIT_HARDWARE_ACCELERATION_POLICY_NEVER);
    webkit_settings_set_enable_javascript(s, TRUE);
    webkit_settings_set_enable_fullscreen(s, TRUE);
    webkit_settings_set_enable_media(s, TRUE);
    webkit_settings_set_enable_media_capabilities(s, TRUE);
    webkit_settings_set_enable_mediasource(s, TRUE);
    webkit_settings_set_enable_webaudio(s, TRUE);
    webkit_settings_set_media_playback_requires_user_gesture(s, FALSE);
    webkit_settings_set_media_playback_allows_inline(s, TRUE);
    webkit_settings_set_enable_webgl(s, FALSE);
    webkit_settings_set_enable_page_cache(s, FALSE);
    webkit_settings_set_enable_html5_local_storage(s, TRUE);
    if (observe) {
        g_signal_connect(web, "resource-load-started", G_CALLBACK(resource), NULL);
        webkit_settings_set_enable_write_console_messages_to_stdout(s, TRUE);
        g_timeout_add(4000, sample, NULL);
    }
    gtk_container_add(GTK_CONTAINER(win), GTK_WIDGET(web));
    g_signal_connect(win, "destroy", G_CALLBACK(gtk_main_quit), NULL);
#define HOOK(sig, fn) g_signal_connect(web, sig, G_CALLBACK(fn), NULL)
    HOOK("load-changed", changed);
    HOOK("load-failed", failed);
    HOOK("notify::title", title);
    HOOK("notify::estimated-load-progress", progress);
    HOOK("notify::uri", uri);
    HOOK("notify::is-playing-audio", sound);
    HOOK("web-process-terminated", crashed);
    HOOK("create", new_window);
    HOOK("decide-policy", policy);
    g_signal_connect(web, "enter-fullscreen", G_CALLBACK(fullscreen), GINT_TO_POINTER(1));
    HOOK("leave-fullscreen", fullscreen);
    if (port >= 0)
        g_unix_fd_add(port, G_IO_IN | G_IO_HUP | G_IO_ERR, control, NULL);
    gtk_widget_show_all(win);
    gtk_widget_grab_focus(GTK_WIDGET(web));
    navigate(start);
    gtk_main();
    return 0;
}
