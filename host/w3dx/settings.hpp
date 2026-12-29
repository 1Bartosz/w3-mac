// The game's settings in its memory. One is a record in its data: ..., group, name, flags, where its value is, default,
// value. They are found by their names, so no address of a build is written here.
#pragma once
#include <cstdint>
#include <cstring>

struct Name { const char *group, *name; };

// `image` is `size` bytes long and its pointers are true. values[i]: where the value of names[i] is; true: all are there
inline bool find_settings(const uint8_t *image, size_t size, const Name *names, uint8_t **values, int count) {
    const uint64_t from = (uint64_t)image;
    auto is = [&](uint64_t at, const char *text) {
        const size_t n = strlen(text) + 1;
        return at >= from && at - from < size && size - (at - from) >= n && !memcmp((const void *)at, text, n);
    };
    int left = count;
    for (int i = 0; i < count; i++) values[i] = nullptr;
    for (size_t at = 0; left && at + 48 <= size; at += 8) {
        const uint64_t *r = (const uint64_t *)(image + at);  // group, name, flags, where, default, value
        if (r[3] != (uint64_t)(r + 5) || r[2] >= 0x1000) continue;
        for (int i = 0; i < count; i++)
            if (!values[i] && is(r[0], names[i].group) && is(r[1], names[i].name)) values[i] = (uint8_t *)(r + 5), left--;
    }
    return !left;
}
