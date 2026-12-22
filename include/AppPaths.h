#ifndef DUNGEON_PARTY_APP_PATHS_H
#define DUNGEON_PARTY_APP_PATHS_H

// Where the game finds its files, so the same program works in two situations:
//  - developer build: started from the build folder, assets/ and data/ are in the source folder
//    (CMake passes that folder in DUNGEON_PARTY_PROJECT_DIR / DUNGEON_PARTY_DATA_DIR);
//  - release zip: assets/ and data/ are copied next to the program, which may run on any computer.

#include <filesystem>
#include <string>

namespace app {

// Folder of the running program ("" if the system does not tell us).
std::filesystem::path executableDir();

// Folder that holds assets/ and data/: next to the program if they are there (release),
// otherwise 'builtFrom' (the source folder baked in by CMake), otherwise the current folder.
std::filesystem::path resourceRoot(const std::string& builtFrom);

// True when the game runs from a release folder (assets/ next to the program).
bool isPackaged();

// A per-user folder for settings and saved files, created on first use:
// Windows %APPDATA%\DungeonParty, macOS ~/Library/Application Support/DungeonParty,
// Linux ~/.config/dungeon_party. Falls back to the current folder.
std::filesystem::path userDataDir();

} // namespace app

#endif
