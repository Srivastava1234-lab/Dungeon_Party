#include "MatchResultStore.h"

#include <sqlite3.h>
#include <filesystem>
#include <iostream>
#include <memory>
#include <random>
#include <stdexcept>

namespace {
void check(bool passed, const char* message) {
    if (!passed) throw std::runtime_error(message);
}
}

int main() {
    const auto path = std::filesystem::temp_directory_path() /
        ("dungeon-history-" + std::to_string(std::random_device{}()) + ".sqlite");
    try {
        {
            MatchResultStore store(path.string());
            check(store.history("P-alice").empty(), "New accounts have no history");
            for (int i = 0; i < 9; ++i) {
                const std::string role = i % 2 == 0 ? "wizard" : "dm";
                store.save("match-" + std::to_string(i), i % 2 == 0 ? Side::HEROES : Side::DUNGEON_MASTER,
                           {{"P-alice", "Alice", role}, {"P-bob", "Bob", "healer"}});
            }
            store.save("other-player", Side::HEROES, {{"P-charlie", "Charlie", "warrior"}});
            const auto history = store.history("P-alice");
            check(history.size() == 7, "History is limited to the seven most recent matches");
            for (std::size_t i = 0; i < history.size(); ++i) {
                const int match = 8 - static_cast<int>(i);
                check(history[i].matchId == "match-" + std::to_string(match), "Newest results come first");
                check(history[i].role == (match % 2 == 0 ? "wizard" : "dm"), "Each match retains the player's role");
                check(history[i].winner == (match % 2 == 0 ? Side::HEROES : Side::DUNGEON_MASTER), "Winner is preserved");
                check(!history[i].finishedAtUtc.empty(), "Completion date is included");
            }
            check(store.history("P-bob")[0].role == "healer", "Shared matches return each account's own role");
            check(store.history("P-charlie").size() == 1, "Unrelated accounts' matches stay separate");
            check(store.history("").empty() && store.history("missing").empty() &&
                      store.history("' OR 1=1 --").empty(), "Unknown or malformed IDs cannot select other matches");

            // Put the oldest insertion in the future: timestamp order must take priority over insertion order.
            sqlite3* raw = nullptr;
            const int opened = sqlite3_open(path.string().c_str(), &raw);
            std::unique_ptr<sqlite3, decltype(&sqlite3_close)> connection(raw, sqlite3_close);
            check(opened == SQLITE_OK, "Open isolated fixture database");
            check(sqlite3_exec(raw, "UPDATE match_results SET finished_at_utc = '2099-01-01T00:00:00Z' "
                                   "WHERE match_id = 'match-0'", nullptr, nullptr, nullptr) == SQLITE_OK,
                  "Set completion time for ordering fixture");
            check(store.history("P-alice")[0].matchId == "match-0", "Completion time takes priority over insertion order");
        }
        {
            MatchResultStore reopened(path.string());
            check(reopened.history("P-alice").size() == 7 && reopened.history("P-alice")[0].matchId == "match-0",
                  "History survives reopening the database");
        }
        std::filesystem::remove(path);
        std::cout << "All match history tests passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
        std::cerr << error.what() << '\n';
        return 1;
    }
}
