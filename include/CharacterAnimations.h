#ifndef DUNGEON_PARTY_CHARACTER_ANIMATIONS_H
#define DUNGEON_PARTY_CHARACTER_ANIMATIONS_H

// Character pictures and animations for the battlefield (client only).
//
// Every character has an idle picture, an action animation (attack, or heal for the healer) and a
// "hit" animation, each in a normal and an injured version (injured = at or below half health).
// The pictures come from assets/Visuals (characters_final and animations). They are big, so a
// background thread decodes and shrinks them while the game is already running; until a picture is
// ready the old artwork from heroes.json / monsters.json is shown instead.
//
// What plays when is driven by the "events" list the server puts into every state message
// (who attacked or healed whom), so all players see the same animations.

#include <atomic>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "Renderer.h"

class CharacterAnimations {
public:
    // assetsRoot: absolute path of the project's assets/Visuals folder.
    explicit CharacterAnimations(std::string assetsRoot);
    ~CharacterAnimations();
    CharacterAnimations(const CharacterAnimations&) = delete;
    CharacterAnimations& operator=(const CharacterAnimations&) = delete;

    // Call once per frame on the OpenGL thread: uploads a few finished pictures.
    void update();

    // Art name for a hero id ("warrior") or a monster name ("Final Boss"); "" if there is no art.
    static std::string artForHero(const std::string& heroId);
    static std::string artForMonster(const std::string& monsterName);

    // A new state arrived. firstOfMatch: don't replay events that happened before we joined.
    void onState(const nlohmann::json& state, bool firstOfMatch, double now);

    // The picture to draw now for hero/monster number 'index'; nullptr = not loaded (use old art).
    const Sprite* frameFor(bool isHero, int index, const std::string& art, bool injured, double now);

private:
    enum class Clip { Idle = 0, Action = 1, Hit = 2 };
    struct Sequence {
        std::vector<std::string> files;  // in playing order
        std::vector<Sprite> frames;      // filled in as the pictures load
        bool complete() const { return !files.empty() && frames.size() == files.size(); }
    };
    struct Playing {
        Clip clip = Clip::Idle;
        double start = 0.0;
    };
    struct Job { std::string key; std::size_t frame; std::string file; };
    struct Done { std::string key; std::size_t frame; SpriteImage image; bool ok; };

    std::string root;
    std::map<std::string, Sequence> sequences;           // "<art>/<clip>/<0|1 injured>"
    std::map<std::string, std::vector<Playing>> queued;  // "h0" / "m3" -> animations to play, in order
    int lastEventId = 0;
    double scheduleCursor = 0.0;                         // when the next server event may start

    std::vector<Job> jobs;      // filled before the thread starts, then only read by it
    std::deque<Done> done;      // decoded pictures waiting for upload
    std::mutex doneMutex;
    std::atomic<bool> stopping{false};
    std::thread worker;

    static std::string key(const std::string& art, Clip clip, bool injured);
    void addSequence(const std::string& art, Clip clip, bool injured, const std::string& folderOrFile);
    void play(bool isHero, int index, Clip clip, double start);
    double duration(const std::string& art, Clip clip) const;
    const Sequence* sequence(const std::string& art, Clip clip, bool injured) const;
};

#endif
