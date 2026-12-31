#include <gio/gio.h>
#include <stdio.h>

#define PORTAL "org.freedesktop.portal.Desktop"
#define PORTAL_PATH "/org/freedesktop/portal/desktop"
#define REQUEST "org.freedesktop.portal.Request"

typedef struct {
    GMainLoop* loop;
    const gchar* handle;
    GVariant* response;
} ChooserRequest;

static void
on_response(GDBusConnection* connection, const gchar* sender, const gchar* path,
            const gchar* interface, const gchar* signal, GVariant* parameters,
            gpointer data)
{
    ChooserRequest* request = data;
    (void)connection;
    (void)sender;
    (void)interface;
    (void)signal;
    if (g_strcmp0(path, request->handle) != 0 || request->response)
        return;

    request->response = g_variant_ref(parameters);
    g_main_loop_quit(request->loop);
}

static gboolean
on_timeout(gpointer data)
{
    g_main_loop_quit(data);
    return G_SOURCE_CONTINUE;
}

static int
write_selection(GVariant* response, gboolean videos, gboolean multiple)
{
    if (!g_variant_is_of_type(response, G_VARIANT_TYPE("(ua{sv})"))) {
        g_printerr("Invalid file chooser response\n");
        return 1;
    }
    guint32 code;
    g_autoptr(GVariant) results = NULL;
    g_variant_get(response, "(u@a{sv})", &code, &results);
    /* GTK reports Escape as a dismissed dialog (2 with an empty list)
     * and the Cancel button as cancellation (1). Neither changes settings. */
    g_auto(GStrv) uris = NULL;
    g_variant_lookup(results, "uris", "^as", &uris);
    if (code == 1 || (code == 2 && uris && !uris[0]))
        return 0;
    if (code != 0 || !uris || !uris[0] || (!multiple && uris[1])) {
        g_printerr("Unexpected file chooser selection\n");
        return 1;
    }

    /* Keep the portal's path. Translating it to a host path can lose the
     * document grant when a renderer opens a file inside the sandbox. */
    for (guint i = 0; uris[i]; ++i) {
        g_autofree gchar* host = NULL;
        g_autofree gchar* path = g_filename_from_uri(uris[i], &host, NULL);
        if (!path || (host && g_ascii_strcasecmp(host, "localhost") != 0) ||
            !g_utf8_validate(path, -1, NULL) ||
            !g_file_test(path, videos ? G_FILE_TEST_IS_REGULAR : G_FILE_TEST_IS_DIR)) {
            g_printerr("Select an accessible local %s\n", videos ? "file" : "directory");
            return 1;
        }
        /* A filename may contain newlines. Keep single selections compatible
         * with the resource picker and separate multiple paths with NUL. */
        if ((i && fputc('\0', stdout) == EOF) || fputs(path, stdout) == EOF)
            return 1;
    }
    return 0;
}

static void
add_video_filter(GVariantBuilder* options)
{
    static const gchar* const patterns[] = {
        "*.[mM][pP]4", "*.[mM]4[vV]", "*.[mM][oO][vV]", "*.[mM][kK][vV]", "*.[wW][eE][bB][mM]",
    };
    GVariantBuilder globs, filters;
    g_variant_builder_init(&globs, G_VARIANT_TYPE("a(us)"));
    for (guint i = 0; i < G_N_ELEMENTS(patterns); ++i)
        g_variant_builder_add(&globs, "(us)", 0u, patterns[i]);
    g_variant_builder_init(&filters, G_VARIANT_TYPE("a(sa(us))"));
    g_variant_builder_add(&filters, "(sa(us))", "MP4, M4V, MOV, MKV, WebM", &globs);
    g_variant_builder_add(options, "{sv}", "filters", g_variant_builder_end(&filters));
}

int
main(int argc, char** argv)
{
    const gboolean multiple = argc == 3;
    const gboolean videos = multiple && g_str_equal(argv[2], "--videos");
    if (argc > 3 || (multiple && !videos && !g_str_equal(argv[2], "--directories"))) {
        g_printerr("Usage: %s [title [--directories|--videos]]\n", argv[0]);
        return 1;
    }
    g_autoptr(GError) error = NULL;
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &error);
    if (!bus) {
        g_printerr("%s\n", error->message);
        return 1;
    }

    g_autoptr(GMainLoop) loop = g_main_loop_new(NULL, FALSE);
    ChooserRequest request = { .loop = loop };
    /* Subscribe before OpenFile so an immediate response is queued. The
     * main loop dispatches it only after we have the actual request path. */
    guint subscription = g_dbus_connection_signal_subscribe(
        bus, PORTAL, REQUEST, "Response", NULL, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        on_response, &request, NULL);
    g_autofree gchar* token = g_dbus_generate_guid();
    GVariantBuilder options;
    g_variant_builder_init(&options, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&options, "{sv}", "handle_token", g_variant_new_string(token));
    g_variant_builder_add(&options, "{sv}", "directory", g_variant_new_boolean(!videos));
    g_variant_builder_add(&options, "{sv}", "multiple", g_variant_new_boolean(multiple));
    if (videos)
        add_video_filter(&options);
    const gchar* title = argc >= 2 ? argv[1] : "Choose resource directory";
    g_autoptr(GVariant) reply = g_dbus_connection_call_sync(
        bus, PORTAL, PORTAL_PATH, "org.freedesktop.portal.FileChooser", "OpenFile",
        g_variant_new("(ssa{sv})", "", title, &options), G_VARIANT_TYPE("(o)"),
        G_DBUS_CALL_FLAGS_NONE, 10000, NULL, &error);
    if (reply) {
        g_variant_get(reply, "(&o)", &request.handle);
        guint timer = g_timeout_add_seconds(180, on_timeout, loop);
        g_main_loop_run(loop);
        g_source_remove(timer);
    }
    g_dbus_connection_signal_unsubscribe(bus, subscription);

    if (!reply) {
        g_printerr("%s\n", error->message);
        return 1;
    }
    if (!request.response) {
        g_autoptr(GVariant) closed = g_dbus_connection_call_sync(
            bus, PORTAL, request.handle, REQUEST, "Close", NULL, NULL,
            G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL);
        g_printerr("File selection timed out\n");
        return 1;
    }
    g_autoptr(GVariant) response = request.response;
    return write_selection(response, videos, multiple);
}
