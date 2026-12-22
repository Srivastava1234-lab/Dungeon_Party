#include "AppPaths.h"

#include <cstdlib>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#elif defined(__APPLE__)
#  include <mach-o/dyld.h>
#  include <cstdint>
#endif

namespace fs = std::filesystem;

namespace app {

fs::path executableDir() {
    std::error_code ec;
#if defined(_WIN32)
    std::vector<wchar_t> buffer(MAX_PATH);
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) return {};
        if (length < buffer.size()) return fs::path(std::wstring(buffer.data(), length)).parent_path();
        buffer.resize(buffer.size() * 2); // path longer than the buffer: try again
    }
#elif defined(__APPLE__)
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::vector<char> buffer(size + 1, '\0');
    if (_NSGetExecutablePath(buffer.data(), &size) != 0) return {};
    const fs::path exe = fs::weakly_canonical(fs::path(buffer.data()), ec);
    return ec ? fs::path(buffer.data()).parent_path() : exe.parent_path();
#else
    const fs::path exe = fs::read_symlink("/proc/self/exe", ec);
    return ec ? fs::path() : exe.parent_path();
#endif
}

bool isPackaged() {
    static const bool packaged = [] {
        std::error_code ec;
        const fs::path dir = executableDir();
        return !dir.empty() && fs::is_directory(dir / "assets", ec) && fs::is_directory(dir / "data", ec);
    }();
    return packaged;
}

fs::path resourceRoot(const std::string& builtFrom) {
    if (isPackaged()) return executableDir();
    std::error_code ec;
    if (!builtFrom.empty() && fs::is_directory(builtFrom, ec)) return fs::path(builtFrom);
    return fs::current_path(ec);
}

fs::path userDataDir() {
    fs::path dir;
#if defined(_WIN32)
    if (const char* appData = std::getenv("APPDATA")) dir = fs::path(appData) / "DungeonParty";
#elif defined(__APPLE__)
    if (const char* home = std::getenv("HOME")) dir = fs::path(home) / "Library" / "Application Support" / "DungeonParty";
#else
    if (const char* config = std::getenv("XDG_CONFIG_HOME"); config && *config) dir = fs::path(config) / "dungeon_party";
    else if (const char* home = std::getenv("HOME")) dir = fs::path(home) / ".config" / "dungeon_party";
#endif
    std::error_code ec;
    if (dir.empty() || (!fs::create_directories(dir, ec) && !fs::is_directory(dir, ec))) return fs::current_path(ec);
    return dir;
}

} // namespace app
