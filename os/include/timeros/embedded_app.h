#ifndef TIMEROS_EMBEDDED_APP_H
#define TIMEROS_EMBEDDED_APP_H
#include <timeros/types.h>

typedef struct {
    const char *name;
    const u8   *data;
    size_t      size;
} EmbeddedApp;

const EmbeddedApp *app_lookup(const char *name);
#endif
