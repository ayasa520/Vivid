#include <gio/gio.h>
#include <stdio.h>

#define PORTAL "org.freedesktop.portal.Desktop"
#define PORTAL_PATH "/org/freedesktop/portal/desktop"
#define REQUEST "org.freedesktop.portal.Request"

typedef struct {
    GMainLoop* loop;
    const gchar* handle;
    GVariant* response;
} DirectoryRequest;

static void
on_response(GDBusConnection* connection, const gchar* sender, const gchar* path,
            const gchar* interface, const gchar* signal, GVariant* parameters,
            gpointer data)
{
    DirectoryRequest* request = data;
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
write_selection(GVariant* response)
{
    if (!g_variant_is_of_type(response, G_VARIANT_TYPE("(ua{sv})"))) {
        g_printerr("Invalid directory chooser response\n");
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
    if (code != 0 || !uris || !uris[0] || uris[1]) {
        g_printerr("The directory chooser did not return a single directory\n");
        return 1;
    }

    /* Keep the portal's path. Translating it to a host path can lose the
     * document grant when a renderer opens a file inside the sandbox. */
    g_autofree gchar* host = NULL;
    g_autofree gchar* path = g_filename_from_uri(uris[0], &host, NULL);
    if (!path || (host && g_ascii_strcasecmp(host, "localhost") != 0) ||
        !g_utf8_validate(path, -1, NULL) || !g_file_test(path, G_FILE_TEST_IS_DIR)) {
        g_printerr("Select an accessible local directory\n");
        return 1;
    }
    return fputs(path, stdout) == EOF ? 1 : 0;
}

int
main(int argc, char** argv)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &error);
    if (!bus) {
        g_printerr("%s\n", error->message);
        return 1;
    }

    g_autoptr(GMainLoop) loop = g_main_loop_new(NULL, FALSE);
    DirectoryRequest request = { .loop = loop };
    /* Subscribe before OpenFile so an immediate response is queued. The
     * main loop dispatches it only after we have the actual request path. */
    guint subscription = g_dbus_connection_signal_subscribe(
        bus, PORTAL, REQUEST, "Response", NULL, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        on_response, &request, NULL);
    g_autofree gchar* token = g_dbus_generate_guid();
    GVariantBuilder options;
    g_variant_builder_init(&options, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&options, "{sv}", "handle_token", g_variant_new_string(token));
    g_variant_builder_add(&options, "{sv}", "directory", g_variant_new_boolean(TRUE));
    g_variant_builder_add(&options, "{sv}", "multiple", g_variant_new_boolean(FALSE));
    const gchar* title = argc == 2 ? argv[1] : "Choose resource directory";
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
        g_printerr("Directory selection timed out\n");
        return 1;
    }
    g_autoptr(GVariant) response = request.response;
    return write_selection(response);
}
