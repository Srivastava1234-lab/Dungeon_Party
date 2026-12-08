#include "CharacterAnimations.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <iostream>

namespace {
constexpr double ACTION_FRAME_SECONDS = 0.085; // attack / heal frames
constexpr double HIT_FRAME_SECONDS = 0.11;     // 01_Hit, 02_Fade, 03_Fade, 04_Idle
constexpr double MAX_BACKLOG_SECONDS = 3.0;    // many attacks at once: don't fall further behind than this
constexpr int UPLOADS_PER_FRAME = 3;

struct ArtFiles {
    const char* art;
    const char* idle;          // characters_final/...
    const char* idleInjured;
    const char* action;        // animations/...
    const char* actionInjured;
};

// Folder and file names exactly as the art team delivered them in assets/Visuals.
const ArtFiles ART[] = {
    {"Warrior",    "Warrior_Default.png",             "Warrior_Injured_Idle.png", "Warrior/Default",              "Warrior/Injured"},
    {"Healer",     "Healer_Artwork_Defaultpng.png",   "Healer_Injured_Idle.png",  "healer_healing/final/frames", "healer_healing/Injured"},
    {"Wizard",     "Wizard_Artwork_Default.png",      "Wizard_Injured_Idle.png",  "Wizard/Default",               "Wizard/Injured"},
    {"Goblin",     "Goblin_Default.png",              "Goblin_Injured.png",       "Goblin/Default Attack",        "Goblin/Injured Attack"},
    {"Skeleton",   "skeleton_Artwork_Default.png",    "skeleton_injured_idle.png","Skeleton/Default Attack",      "Skeleton/Injured Attack"},
    {"Lich",       "Lich_Artwork_Default.png",        "Lich_Injured.png",         "Lich/Default Attack",          "Lich/Injured Attack"},
    {"Dragon",     "Dragon_Artwork_Default.png",      "Dragon_Injured.png",       "Dragon/Default Attack",        "Dragon/Injured Attack"},
    {"Final_Boss", "Final_Boss_Default.png",          "Final_Boss_Injured.png",   "Final_Boss/Default",           "Final_Boss/Injured"},
};

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// PNG frames of a folder in name order. Damage folders also hold a red-only overlay and a preview GIF,
// so only the numbered frames (01_Hit ... 04_Idle) are used there.
std::vector<std::string> framesIn(const std::filesystem::path& folder, bool numberedOnly) {
    std::vector<std::string> files;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(folder, ec)) {
        const std::string name = entry.path().filename().string();
        if (!entry.is_regular_file() || lower(entry.path().extension().string()) != ".png") continue;
        if (numberedOnly && !std::isdigit(static_cast<unsigned char>(name[0]))) continue;
        files.push_back(entry.path().string());
    }
    std::sort(files.begin(), files.end());
    return files;
}

int intOr(const nlohmann::json& j, const char* field, int fallback) {
    auto it = j.find(field);
    return it != j.end() && it->is_number_integer() ? it->get<int>() : fallback;
}
std::string strOr(const nlohmann::json& j, const char* field) {
    auto it = j.find(field);
    return it != j.end() && it->is_string() ? it->get<std::string>() : "";
}
} // namespace

CharacterAnimations::CharacterAnimations(std::string assetsRoot) : root(std::move(assetsRoot)) {
    const std::filesystem::path base(root);
    // Idle pictures first, so every character looks right as early as possible.
    for (const ArtFiles& a : ART) {
        addSequence(a.art, Clip::Idle, false, (base / "characters_final" / a.idle).string());
        addSequence(a.art, Clip::Idle, true, (base / "characters_final" / a.idleInjured).string());
    }
    for (const ArtFiles& a : ART) {
        addSequence(a.art, Clip::Action, false, (base / "animations" / a.action).string());
        addSequence(a.art, Clip::Action, true, (base / "animations" / a.actionInjured).string());
        addSequence(a.art, Clip::Hit, false, (base / "animations" / "Damage_Frames" / a.art / "Default").string());
        addSequence(a.art, Clip::Hit, true, (base / "animations" / "Damage_Frames" / a.art / "Injured").string());
    }
    worker = std::thread([this] {
        for (const Job& job : jobs) {
            if (stopping) return;
            Done result{job.key, job.frame, {}, false};
            result.ok = DecodeSprite(job.file.c_str(), result.image);
            if (!result.ok) std::cerr << "Animation frame missing or unreadable: " << job.file << "\n";
            std::lock_guard<std::mutex> lock(doneMutex);
            done.push_back(std::move(result));
        }
    });
}

CharacterAnimations::~CharacterAnimations() {
    stopping = true;
    if (worker.joinable()) worker.join();
    for (auto& [name, seq] : sequences)
        for (Sprite& s : seq.frames)
            if (s.tex != 0) glDeleteTextures(1, &s.tex);
}

std::string CharacterAnimations::key(const std::string& art, Clip clip, bool injured) {
    return art + "/" + std::to_string(static_cast<int>(clip)) + "/" + (injured ? "1" : "0");
}

void CharacterAnimations::addSequence(const std::string& art, Clip clip, bool injured, const std::string& path) {
    Sequence seq;
    if (clip == Clip::Idle) {
        if (std::filesystem::exists(path)) seq.files.push_back(path);
    } else {
        seq.files = framesIn(path, clip == Clip::Hit);
    }
    if (seq.files.empty()) {
        std::cerr << "No animation pictures in " << path << "\n";
        return;
    }
    const std::string k = key(art, clip, injured);
    for (std::size_t i = 0; i < seq.files.size(); ++i) jobs.push_back({k, i, seq.files[i]});
    sequences[k] = std::move(seq);
}

void CharacterAnimations::update() {
    for (int n = 0; n < UPLOADS_PER_FRAME; ++n) {
        Done item;
        {
            std::lock_guard<std::mutex> lock(doneMutex);
            if (done.empty()) return;
            item = std::move(done.front());
            done.pop_front();
        }
        Sequence& seq = sequences[item.key];
        Sprite sprite = item.ok ? UploadSprite(item.image) : Sprite{};
        // Every frame of an animation is fitted with the figure box of its first frame,
        // so the character stays put while the sword or the flames move.
        if (item.frame > 0 && !seq.frames.empty() && seq.frames[0].tex != 0) {
            sprite.refX = seq.frames[0].refX;
            sprite.refY = seq.frames[0].refY;
            sprite.refW = seq.frames[0].refW;
            sprite.refH = seq.frames[0].refH;
        }
        seq.frames.push_back(sprite); // the worker delivers frames in order
    }
}

std::string CharacterAnimations::artForHero(const std::string& heroId) {
    const std::string id = lower(heroId);
    if (id == "warrior") return "Warrior";
    if (id == "healer") return "Healer";
    if (id == "wizard") return "Wizard";
    return "";
}

std::string CharacterAnimations::artForMonster(const std::string& monsterName) {
    const std::string name = lower(monsterName);
    if (name == "goblin" || name == "orc") return "Goblin"; // Orc uses the Goblin art (monsters.json note)
    if (name == "skeleton") return "Skeleton";
    if (name == "lich") return "Lich";
    if (name == "dragon") return "Dragon";
    if (name == "final boss") return "Final_Boss";
    return "";
}

const CharacterAnimations::Sequence* CharacterAnimations::sequence(const std::string& art, Clip clip, bool injured) const {
    auto it = sequences.find(key(art, clip, injured));
    if (it == sequences.end() && injured) it = sequences.find(key(art, clip, false));
    return it == sequences.end() ? nullptr : &it->second;
}

double CharacterAnimations::duration(const std::string& art, Clip clip) const {
    const Sequence* seq = sequence(art, clip, false);
    if (seq == nullptr) return 0.0;
    return static_cast<double>(seq->files.size()) * (clip == Clip::Hit ? HIT_FRAME_SECONDS : ACTION_FRAME_SECONDS);
}

void CharacterAnimations::play(bool isHero, int index, Clip clip, double start) {
    queued[(isHero ? "h" : "m") + std::to_string(index)].push_back({clip, start});
}

void CharacterAnimations::onState(const nlohmann::json& state, bool firstOfMatch, double now) {
    auto eventsIt = state.find("events");
    if (eventsIt == state.end() || !eventsIt->is_array()) return;
    const nlohmann::json& events = *eventsIt;
    int newest = 0;
    for (const auto& e : events) newest = std::max(newest, intOr(e, "id", 0));
    if (firstOfMatch || newest < lastEventId) { // joined (or rejoined) a match: only animate what comes next
        lastEventId = newest;
        queued.clear();
        scheduleCursor = now;
        return;
    }

    auto artOf = [&](bool isHero, int index) -> std::string {
        const char* list = isHero ? "heroes" : "monsters";
        auto it = state.find(list);
        if (it == state.end() || !it->is_array() || index < 0 || index >= static_cast<int>(it->size())) return "";
        const nlohmann::json& who = (*it)[static_cast<std::size_t>(index)];
        return isHero ? artForHero(strOr(who, "heroId")) : artForMonster(strOr(who, "name"));
    };

    for (const auto& e : events) { // the server sends them oldest first
        const int id = intOr(e, "id", 0);
        if (id <= lastEventId) continue;
        lastEventId = id;
        const bool actorIsHero = strOr(e, "actor") == "hero";
        const bool targetIsHero = strOr(e, "target") == "hero";
        const int actor = intOr(e, "actorIndex", -1);
        const int target = intOr(e, "targetIndex", -1);
        const std::string actorArt = artOf(actorIsHero, actor);

        // One action after the other, so the Dungeon Master's monsters don't all swing at once.
        double start = std::max(now, scheduleCursor);
        start = std::min(start, now + MAX_BACKLOG_SECONDS);
        const double actionTime = actorArt.empty() ? 0.4 : duration(actorArt, Clip::Action);
        if (!actorArt.empty()) play(actorIsHero, actor, Clip::Action, start);
        if (strOr(e, "kind") == "attack" && !artOf(targetIsHero, target).empty())
            play(targetIsHero, target, Clip::Hit, start + actionTime * 0.55); // the blow lands mid-swing
        scheduleCursor = start + actionTime * 0.75;
    }
}

const Sprite* CharacterAnimations::frameFor(bool isHero, int index, const std::string& art, bool injured, double now) {
    if (art.empty()) return nullptr;
    auto q = queued.find((isHero ? "h" : "m") + std::to_string(index));
    if (q != queued.end()) {
        auto& list = q->second;
        // Forget what has finished.
        list.erase(std::remove_if(list.begin(), list.end(),
                                  [&](const Playing& p) { return now >= p.start + duration(art, p.clip); }),
                   list.end());
        // The newest animation that has started wins (a hit interrupts the end of a swing).
        const Playing* current = nullptr;
        for (const Playing& p : list)
            if (p.start <= now && (current == nullptr || p.start >= current->start)) current = &p;
        if (current != nullptr) {
            const Sequence* seq = sequence(art, current->clip, injured);
            if (seq != nullptr && seq->complete()) {
                const double frameTime = current->clip == Clip::Hit ? HIT_FRAME_SECONDS : ACTION_FRAME_SECONDS;
                const std::size_t frame = std::min(seq->frames.size() - 1,
                                                   static_cast<std::size_t>((now - current->start) / frameTime));
                if (seq->frames[frame].tex != 0) return &seq->frames[frame];
            }
        }
    }
    const Sequence* idle = sequence(art, Clip::Idle, injured);
    if (idle != nullptr && idle->complete() && idle->frames[0].tex != 0) return &idle->frames[0];
    return nullptr;
}
