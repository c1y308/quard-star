#include <timeros/os.h>

/* Generated in the same order as the user build manifest, terminated by NULL. */
extern const EmbeddedApp embedded_apps[];

const EmbeddedApp *app_lookup(const char *name)
{
    for (const EmbeddedApp *app = embedded_apps; app->name; ++app)
        if (!strcmp(app->name, name)) return app;
    return NULL;
}
