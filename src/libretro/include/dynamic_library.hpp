#pragma once

#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <filesystem>
#include <system_error>
#else
#include <dlfcn.h>
#endif

namespace dynamic_library {
inline void *open(const char *path) {
#ifdef _WIN32
    return ::LoadLibraryW(std::filesystem::absolute(path).c_str());
#else
    return ::dlopen(path, RTLD_NOW | RTLD_LOCAL);
#endif
}

inline auto symbol(void *handle, const char *name) {
#ifdef _WIN32
    return ::GetProcAddress(static_cast<HMODULE>(handle), name);
#else
    return ::dlsym(handle, name);
#endif
}

inline bool close(void *handle) {
#ifdef _WIN32
    return ::FreeLibrary(static_cast<HMODULE>(handle)) != 0;
#else
    return ::dlclose(handle) == 0;
#endif
}

inline std::string error() {
#ifdef _WIN32
    return std::system_category().message(static_cast<int>(::GetLastError()));
#else
    const char *message = ::dlerror();
    return message ? message : "unknown loader error";
#endif
}
}
