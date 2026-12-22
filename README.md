# Dungeon_Party
A card based dungeon game

## Building and running

This is a CMake project. Don't use VS Code's "Run C/C++ File" / Code Runner play button:
it compiles only the open file and fails with "cannot open source file glad/glad.h" or "imgui.h".

### VS Code
1. Install the **C/C++** and **CMake Tools** extensions, plus CMake and a compiler
   (Windows: Visual Studio Build Tools "Desktop development with C++", or MSYS2 MinGW).
2. Open the repository folder (the one containing `CMakeLists.txt`), not a subfolder.
3. When asked, pick a kit (compiler). The first configure downloads GLFW, GLM, ImGui
   and nlohmann/json, so it needs internet and takes a minute.
4. In the status bar, set the launch target to `Dungeon_Party` and press the play/debug button.

### Command line
```
cmake -S . -B build
cmake --build build
./build/Dungeon_Party          (Windows: build\Debug\Dungeon_Party.exe with Visual Studio)
```

### SQLite (match results)

Saved match results use SQLite. CMake uses the system library when there is one (macOS; on
Linux install `libsqlite3-dev`). On Windows there is none, so the first configure downloads the
official SQLite source from sqlite.org and builds it automatically - nothing to install.
To use the downloaded copy everywhere: `cmake -S . -B build -DDUNGEON_PARTY_BUNDLED_SQLITE=ON`.

### Other targets
- `console_game`: text version of the match logic
- `validate_data`: checks the JSON files in `data/` (run after editing them)
- `model_tests`, `turn_indicator_tests`: run all tests with `ctest --test-dir build`

The game looks for `assets/` and `data/` next to the program first (a release folder), then in
the source folder CMake bakes in (developer builds), so it works whichever folder it is started
from. If you move the project folder, re-run CMake configure.

## Making the game downloads (.exe / zip)

Players don't need CMake: they get a zip with the program, `assets/` and `data/`, unzip it and
start `Dungeon_Party` (Windows: `Dungeon_Party.exe`). The zip also contains `dungeon_server`
for running a dedicated server.

- **On GitHub (Windows, macOS and Linux at once):** Actions -> "Build game downloads" ->
  Run workflow. The zips are under "Artifacts" at the bottom of the finished run. Pushing a tag
  (`git tag v1.0.0 && git push origin v1.0.0`) also attaches them to a GitHub release.
- **On your own computer:** build in Release, then pack:
  ```
  cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
  cmake --build build-release --config Release
  cd build-release && cpack -C Release -G ZIP     # -> DungeonParty-<system>.zip
  ```

Notes:
- Windows may show "Windows protected your PC" because the exe is not signed: "More info" -> "Run anyway".
  macOS: right-click the program -> Open the first time (or `xattr -dr com.apple.quarantine <folder>`).
- Hosting on "This computer" opens UDP port 7777; Windows Firewall asks once - allow it for private networks.
- A release saves accounts, match results and settings in the player's own folder
  (Windows `%APPDATA%\DungeonParty`, macOS `~/Library/Application Support/DungeonParty`,
  Linux `~/.config/dungeon_party`), never inside the game folder.

## Music

The menus play "The Quiet Tavern", made for this game (`tools/music/quiet_tavern.py`), battles
play two CC-BY tracks. The Music button and volume slider are in the bottom-right corner of every
screen (in battle: the top bar); the choice is remembered. Authors and licences: [CREDITS.md](CREDITS.md).
