// Dummy sys/reent.h for clangd compatibility on macOS host
#pragma once

struct _reent {
    int _errno;
};
