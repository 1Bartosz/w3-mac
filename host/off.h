// The switches W3_<NAME>=0 of the environment: everything they turn off is on without them. C and C++.
#pragma once
#include <stdlib.h>
#include <string.h>

static inline int w3_off(const char *name) {
    const char *e = getenv(name);
    return e && !strcmp(e, "0");
}
