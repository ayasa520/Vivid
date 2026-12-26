#include "vivid_route_table.h"

RenderRoute*
vivid_route_find_independent(const GPtrArray* routes, const Output* output)
{
    /* Consumer IDs are connection-local. The display key identifies the
     * configured wallpaper across connections and monitor reordering. */
    RenderRoute* current = output->route;
    if (current && !current->clone_route &&
        g_strcmp0(current->display_key, output->display_key) == 0)
        return current;

    for (guint i = 0; i < routes->len; i++) {
        RenderRoute* route = g_ptr_array_index(routes, i);
        if (!route->clone_route && g_strcmp0(route->display_key, output->display_key) == 0)
            return route;
    }
    return NULL;
}

void
vivid_route_detach(Output* output)
{
    if (!output->route)
        return;

    g_ptr_array_remove(output->route->outputs, output);
    output->route = NULL;
}

void
vivid_route_attach(RenderRoute* route, Output* output)
{
    if (output->route == route)
        return;

    vivid_route_detach(output);
    g_clear_handle_id(&route->orphan_reap_source_id, g_source_remove);
    g_ptr_array_add(route->outputs, output);
    output->route = route;
}
