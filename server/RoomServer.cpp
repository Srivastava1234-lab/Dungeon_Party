#include "RoomServer.h"

#include <algorithm>
#include <iostream>
#include <stdexcept>

#include "../net/Protocol.h"
#include "DMCard.h"
#include "HeroCard.h"
#include "Warrior.h"
#include "Healer.h"
#include "Wizard.h"

using nlohmann::json;

namespace {

const char* phaseName(Phase phase) {
    switch (phase) {
        case Phase::ROUND_START: return "ROUND_START";
        case Phase::HERO_TURN: return "HERO_TURN";
        case Phase::DM_TURN: return "DM_TURN";
        case Phase::MONSTER_ACTIONS: return "MONSTER_ACTIONS";
    }
    return "UNKNOWN";
}

// SCRUM-54: readable trap names for the DM view
const char* trapName(TrapEffect effect) {
    switch (effect) {
        case TrapEffect::DAMAGE: return "Mana Trap";
        case TrapEffect::DISCARD: return "Discard Trap";
        case TrapEffect::MANA_DRAIN: return "Mana Drain Trap";
    }
    return "Trap";
}

const char* dmEffectName(DMEffect effect) {
    switch (effect) {
        case DMEffect::ATTACK: return "DM_ATTACK";
        case DMEffect::WEAKNESS: return "DM_WEAKNESS";
        default: return "DM_OTHER";
    }
}

const char* effectName(HeroEffect effect) {
    switch (effect) {
        case HeroEffect::ATTACK: return "ATTACK";
        case HeroEffect::HEAL: return "HEAL";
        case HeroEffect::BUFF: return "BUFF";
        case HeroEffect::SPELL: return "SPELL";
        case HeroEffect::SHIELD: return "SHIELD";
        case HeroEffect::FIREBALL: return "FIREBALL";
    }
    return "ATTACK";
}

// Reads an integer field from untrusted JSON without throwing.
bool readIndex(const json& message, const char* key, std::size_t& out) {
    auto it = message.find(key);
    if (it == message.end() || !it->is_number_integer()) return false;
    const auto value = it->get<long long>();
    if (value < 0) return false;
    out = static_cast<std::size_t>(value);
    return true;
}

std::string readString(const json& message, const char* key) {
    auto it = message.find(key);
    return (it != message.end() && it->is_string()) ? it->get<std::string>() : std::string();
}

} // namespace

// ===================== Setup =====================

RoomServer::RoomServer(const GameData& data, std::uint16_t port, int turnSecondsOverride, std::chrono::seconds grace,
                       ResultSink sink)
    : gameData(data), resultSink(std::move(sink)), emptyRoomGrace(grace), rng(std::random_device{}()), turnSecondsOverride(turnSecondsOverride) {
    ENetAddress address{};
    address.host = ENET_HOST_ANY; // listen on every network interface
    address.port = port;

    host = enet_host_create(&address, net::MAX_CLIENTS, net::CHANNEL_COUNT, 0, 0);
    if (!host) throw std::runtime_error("Could not open UDP port " + std::to_string(port) + " (already in use?)");
    host->maximumPacketSize = net::MAX_PACKET_BYTES;
}

RoomServer::~RoomServer() {
    if (host) enet_host_destroy(host);
}

void RoomServer::poll(std::uint32_t timeoutMs) {
    ENetEvent event;
    // The first call may wait up to timeoutMs; the following calls only drain what is queued.
    while (enet_host_service(host, &event, timeoutMs) > 0) {
        timeoutMs = 0;
        switch (event.type) {
            case ENET_EVENT_TYPE_CONNECT: onConnect(event.peer, event.data); break;
            case ENET_EVENT_TYPE_DISCONNECT: onDisconnect(event.peer); break;
            case ENET_EVENT_TYPE_RECEIVE:
                onPacket(event.peer, event.packet);
                enet_packet_destroy(event.packet);
                break;
            default: break;
        }
    }
    pruneExpiredRooms();
    endExpiredTurns(); // the turn timer runs even when nobody sends anything
    enet_host_flush(host);
}

// ===================== ENet events =====================

void RoomServer::onConnect(ENetPeer* peer, enet_uint32 protocolVersion) {
    if (protocolVersion != static_cast<enet_uint32>(net::PROTOCOL_VERSION)) {
        sendError(peer, "Client version mismatch (server expects protocol v" +
                        std::to_string(net::PROTOCOL_VERSION) + "). Please update your game.");
        enet_peer_disconnect_later(peer, 0);
        return;
    }
    peers[peer] = PeerInfo{};
    // Keep NAT mappings alive and drop peers that stop answering sooner than ENet's ~30s default.
    enet_peer_ping_interval(peer, 1000);
    enet_peer_timeout(peer, 0, 5000, 10000);
}

void RoomServer::onDisconnect(ENetPeer* peer) {
    leaveRoom(peer, false);
    peers.erase(peer);
}

void RoomServer::onPacket(ENetPeer* peer, const ENetPacket* packet) {
    if (peers.find(peer) == peers.end()) return; // rejected during handshake (e.g. version mismatch)

    // Never trust client data: parse without exceptions and check the shape.
    const json message = json::parse(packet->data, packet->data + packet->dataLength, nullptr, false);
    if (message.is_discarded() || !message.is_object()) {
        sendError(peer, "Malformed message");
        return;
    }
    const std::string type = readString(message, "t");

    if (type == net::msg::REGISTER) return handleAuth(peer, message, true);
    if (type == net::msg::LOGIN) return handleAuth(peer, message, false);
    if (type == net::msg::HISTORY_REQUEST) return handleHistory(peer);
    if (type == net::msg::CREATE) return handleCreate(peer, message);
    if (type == net::msg::JOIN) return handleJoin(peer, message);
    if (type == net::msg::REJOIN) return handleRejoin(peer, message);
    if (type == net::msg::LEAVE) return leaveRoom(peer, true);

    // Everything else only makes sense inside a room - and only acts on THAT room.
    Room* room = roomOf(peer);
    Member* member = room ? memberOf(*room, peer) : nullptr;
    if (!room || !member) return sendError(peer, "You are not in a room");

    if (type == net::msg::ROLE) return handleRole(peer, *room, *member, message);
    if (type == net::msg::START) return handleStart(peer, *room, *member);
    if (type == net::msg::COMMAND) return handleCommand(peer, *room, *member, message);
    if (type == net::msg::BOSS) return handleBoss(peer, *room, *member, message);
    if (type == net::msg::PLAY) return handlePlay(peer, *room, *member, message);
    if (type == net::msg::END) return handleEnd(peer, *room, *member);
    sendError(peer, "Unknown message type");
}

// ===================== Accounts =====================

void RoomServer::handleAuth(ENetPeer* peer, const json& message, bool registering) {
    PeerInfo& info = peers[peer];
    if (!info.playerId.empty()) return sendError(peer, "You are already logged in");

    const std::string username = readString(message, "username");
    const std::string password = readString(message, "password");
    const AccountStore::Result result = registering ? accounts->registerAccount(username, password)
                                                    : accounts->login(username, password);
    if (!result.ok) {
        // A limit on failed attempts per connection, so passwords can't be guessed quickly.
        if (!registering && ++info.failedLogins >= net::MAX_FAILED_LOGINS) {
            sendError(peer, "Too many failed logins");
            enet_peer_disconnect_later(peer, 0);
        } else {
            sendError(peer, result.error);
        }
        return;
    }
    info.playerId = result.account.playerId;
    info.username = result.account.username;
    std::cout << (registering ? "New account " : "Login ") << info.username << " (" << info.playerId << ")\n";
    send(peer, {{"t", net::msg::AUTH}, {"playerId", info.playerId}, {"username", info.username},
                {"registered", registering}});
}

void RoomServer::handleHistory(ENetPeer* peer) {
    // History always needs an authenticated identity, including test servers with login disabled.
    const std::string& playerId = peers.at(peer).playerId;
    if (playerId.empty()) return sendError(peer, "Please log in first");
    if (!historySource) return sendError(peer, "Match history is not available on this server");
    try {
        json matches = json::array();
        for (const auto& entry : historySource(playerId)) {
            matches.push_back({{"matchId", entry.matchId}, {"finishedAt", entry.finishedAtUtc},
                               {"role", entry.role},
                               {"winner", entry.winner == Side::HEROES ? "HEROES" : "DUNGEON_MASTER"}});
        }
        send(peer, {{"t", net::msg::HISTORY}, {"matches", std::move(matches)}});
    } catch (const std::exception& error) {
        std::cerr << "Could not load match history: " << error.what() << '\n';
        sendError(peer, "Could not load match history. Please try again.");
    }
}

bool RoomServer::ensureLoggedIn(ENetPeer* peer) {
    if (!loginRequired || !peers[peer].playerId.empty()) return true;
    sendError(peer, "Please log in first");
    return false;
}

// Logged-in players always appear under their account name, so nobody can pose as someone else.
std::string RoomServer::displayNameFor(ENetPeer* peer, const json& message) const {
    auto it = peers.find(peer);
    if (it != peers.end() && !it->second.username.empty()) return it->second.username;
    return net::sanitizeName(readString(message, "name"));
}

// ===================== Lobby =====================

void RoomServer::handleCreate(ENetPeer* peer, const json& message) {
    if (roomOf(peer)) return sendError(peer, "You are already in a room");
    if (!ensureLoggedIn(peer)) return;

    // The host picks the level. Missing field = level 1 (older clients).
    int level = 1;
    auto levelField = message.find("level");
    if (levelField != message.end() && levelField->is_number_integer()) level = levelField->get<int>();
    std::string levelName;
    try {
        levelName = gameData.loadLevel(level).name;
    } catch (const std::exception&) {
        return sendError(peer, "Level " + std::to_string(level) + " does not exist on this server");
    }

    Room room;
    room.code = newRoomCode();
    room.level = level;
    room.levelName = levelName;
    Member host{peer, "p" + std::to_string(room.nextMemberNumber++),
                displayNameFor(peer, message), "", net::generateReconnectToken(rng), peers[peer].playerId};
    room.hostId = host.id;
    room.members.push_back(host);

    peers[peer].roomCode = room.code;
    peers[peer].memberId = host.id;
    const std::string code = room.code;
    rooms.emplace(code, std::move(room));

    std::cout << "Room " << code << " created by " << host.name << "\n";
    send(peer, {{"t", net::msg::JOINED}, {"code", code}, {"you", host.id}, {"token", host.token},
                {"playerId", host.playerId}});
    broadcastLobby(rooms.at(code));
}

void RoomServer::handleJoin(ENetPeer* peer, const json& message) {
    if (roomOf(peer)) return sendError(peer, "You are already in a room");
    if (!ensureLoggedIn(peer)) return;

    const std::string code = net::normalizeRoomCode(readString(message, "code"));
    auto it = rooms.find(code);
    if (it == rooms.end()) {
        // Same message for "wrong" and "doesn't exist", and a strike limit, so codes can't be guessed.
        if (++peers[peer].wrongCodes >= net::MAX_WRONG_CODES) {
            sendError(peer, "Too many wrong room codes");
            enet_peer_disconnect_later(peer, 0);
        } else {
            sendError(peer, "No room with that code");
        }
        return;
    }

    Room& room = it->second;
    if (room.match) return sendError(peer, "That match has already started");
    if (room.members.size() >= net::MAX_PLAYERS_PER_ROOM) return sendError(peer, "That room is full");
    const std::string accountId = peers[peer].playerId;
    if (!accountId.empty())
        for (const auto& m : room.members)
            if (m.playerId == accountId) return sendError(peer, "This account is already in the room");

    Member member{peer, "p" + std::to_string(room.nextMemberNumber++),
                  displayNameFor(peer, message), "", net::generateReconnectToken(rng), accountId};
    room.members.push_back(member);
    peers[peer].roomCode = room.code;
    peers[peer].memberId = member.id;

    std::cout << member.name << " joined room " << room.code << "\n";
    send(peer, {{"t", net::msg::JOINED}, {"code", room.code}, {"you", member.id}, {"token", member.token},
                {"playerId", member.playerId}});
    broadcastLobby(room);
}

void RoomServer::handleRejoin(ENetPeer* peer, const json& message) {
    if (roomOf(peer)) return sendError(peer, "You are already in a room");

    const std::string code = net::normalizeRoomCode(readString(message, "code"));
    const std::string token = readString(message, "token");
    auto roomIt = rooms.find(code);
    if (roomIt == rooms.end()) {
        if (++peers[peer].wrongCodes >= net::MAX_WRONG_CODES) {
            sendError(peer, "Too many wrong room codes");
            enet_peer_disconnect_later(peer, 0);
        } else {
            sendError(peer, "Room not found or closed");
        }
        return;
    }

    Room& room = roomIt->second;
    auto memberIt = std::find_if(room.members.begin(), room.members.end(),
                                 [&](const Member& m) { return !m.token.empty() && m.token == token; });
    if (memberIt == room.members.end()) {
        if (++peers[peer].wrongCodes >= net::MAX_WRONG_CODES) {
            sendError(peer, "Too many invalid rejoin attempts");
            enet_peer_disconnect_later(peer, 0);
        } else {
            sendError(peer, "Could not rejoin that room");
        }
        return;
    }

    // A logged-in player can only take back a seat that belongs to their own account.
    const std::string rejoiningAccount = peers[peer].playerId;
    if (!rejoiningAccount.empty() && !memberIt->playerId.empty() && memberIt->playerId != rejoiningAccount)
        return sendError(peer, "Could not rejoin that room");

    // If the old socket hasn't timed out yet, detach it silently so its later cleanup cannot touch the new peer.
    if (memberIt->peer && memberIt->peer != peer) {
        ENetPeer* oldPeer = memberIt->peer;
        memberIt->peer = nullptr;
        peers.erase(oldPeer);
        enet_peer_reset(oldPeer);
    }

    memberIt->peer = peer;
    peers[peer].roomCode = room.code;
    peers[peer].memberId = memberIt->id;
    peers[peer].wrongCodes = 0;
    if (room.emptySince.has_value()) {
        // The match was paused while everyone was gone: give the current turn a fresh timer.
        room.timedTurn.clear();
    }
    room.emptySince.reset();

    const bool hostConnected = std::any_of(room.members.begin(), room.members.end(),
                                           [&](const Member& m) { return m.id == room.hostId && m.peer != nullptr; });
    if (!hostConnected) room.hostId = memberIt->id;

    std::cout << memberIt->name << " rejoined room " << room.code << "\n";
    send(peer, {{"t", net::msg::JOINED}, {"code", room.code}, {"you", memberIt->id},
                {"token", memberIt->token}, {"rejoined", true}});

    if (room.match) {
        skipBotAndAbsentTurns(room);
        broadcastState(room);
    } else {
        broadcastLobby(room);
    }
}

void RoomServer::leaveRoom(ENetPeer* peer, bool explicitLeave) {
    Room* room = roomOf(peer);
    auto peerIt = peers.find(peer);
    if (peerIt != peers.end()) {
        peerIt->second.roomCode.clear();
        peerIt->second.memberId.clear();
    }
    if (!room) return;

    auto memberIt = std::find_if(room->members.begin(), room->members.end(),
                                 [&](const Member& m) { return m.peer == peer; });
    if (memberIt == room->members.end()) return;

    if (room->match) {
        // During a match the hero stays in the game; their turns are skipped until they rejoin.
        memberIt->peer = nullptr;
        if (explicitLeave) memberIt->token.clear();
    } else {
        room->members.erase(memberIt);
    }

    const bool anyoneConnected = std::any_of(room->members.begin(), room->members.end(),
                                             [](const Member& m) { return m.peer != nullptr; });
    const bool anyoneCanRejoin = std::any_of(room->members.begin(), room->members.end(),
                                             [](const Member& m) { return !m.token.empty(); });
    if (!anyoneConnected) {
        if (!room->match || !anyoneCanRejoin || emptyRoomGrace.count() <= 0) {
            const std::string code = room->code; // copy: erasing by a reference into the erased element is unsafe
            std::cout << "Room " << code << " closed (empty)\n";
            rooms.erase(code);
        } else if (!room->emptySince.has_value()) {
            room->emptySince = std::chrono::steady_clock::now();
            std::cout << "Room " << room->code << " paused (waiting up to "
                      << emptyRoomGrace.count() << "s for reconnect)\n";
        }
        return;
    }

    // If the host left, the next connected member becomes host.
    const bool hostStillHere = std::any_of(room->members.begin(), room->members.end(),
                                           [&](const Member& m) { return m.id == room->hostId && m.peer; });
    if (!hostStillHere) {
        for (const auto& m : room->members)
            if (m.peer) { room->hostId = m.id; break; }
    }

    if (room->match) {
        skipBotAndAbsentTurns(*room);
        broadcastState(*room);
    } else {
        broadcastLobby(*room);
    }
}

void RoomServer::pruneExpiredRooms() {
    if (emptyRoomGrace.count() <= 0) return;
    const auto now = std::chrono::steady_clock::now();
    for (auto it = rooms.begin(); it != rooms.end();) {
        if (it->second.emptySince.has_value() && now - *it->second.emptySince >= emptyRoomGrace) {
            std::cout << "Room " << it->first << " closed (reconnect grace expired)\n";
            it = rooms.erase(it);
        } else {
            ++it;
        }
    }
}

void RoomServer::handleRole(ENetPeer* peer, Room& room, Member& member, const json& message) {
    if (room.match) return sendError(peer, "The match has already started");
    const std::string role = readString(message, "role");

    if (role == net::DM_ROLE) {
        for (const auto& other : room.members)
            if (other.id != member.id && other.role == net::DM_ROLE)
                return sendError(peer, other.name + " is already the Dungeon Master");
    } else {
        bool knownHero = false;
        for (const auto& hero : gameData.getHeroes()) knownHero = knownHero || hero.id == role;
        if (!knownHero) return sendError(peer, "Unknown role");
    }
    member.role = role;
    broadcastLobby(room);
}

// ===================== Match =====================

void RoomServer::handleStart(ENetPeer* peer, Room& room, Member& member) {
    if (member.id != room.hostId) return sendError(peer, "Only the host can start the match");
    if (room.match) return sendError(peer, "The match has already started");

    try {
        // Players who never picked a role play the level's default hero.
        const std::string defaultHero = gameData.loadLevel(room.level).defaultHeroes.front();
        for (auto& m : room.members)
            if (m.role.empty()) m.role = defaultHero;
        room.match = buildMatch(room);
    } catch (const std::exception& e) {
        return sendError(peer, std::string("Could not start the match: ") + e.what());
    }
    std::cout << "Room " << room.code << " started with " << room.members.size() << " player(s)\n";
    skipBotAndAbsentTurns(room);
    broadcastState(room);
}

std::unique_ptr<Match> RoomServer::buildMatch(const Room& room) {
    const LevelDefinition level = gameData.loadLevel(room.level);
    std::random_device random;
    std::uniform_int_distribution<int> digit(0, 15);
    std::string matchId(32, '0');
    for (char& c : matchId) c = "0123456789abcdef"[digit(random)];
    auto match = std::make_unique<Match>(std::move(matchId), level.maxRounds);

    // Heroes: everyone who didn't pick DM. No role chosen = the level's default hero.
    int heroCount = 0;
    const Member* dmMember = nullptr;
    for (const auto& member : room.members) {
        if (member.role == net::DM_ROLE) { dmMember = &member; continue; }
        const std::string heroId = member.role.empty() ? level.defaultHeroes.front() : member.role;
        const HeroDefinition& heroDef = gameData.getHero(heroId);

        // The Hero's playerId is the member id - that's how the server knows whose turn it is.
        std::unique_ptr<Hero> hero;

        if (heroDef.heroClass == HeroClass::WARRIOR) {
            hero = std::make_unique<Warrior>(member.id, member.name, heroDef.maxHealth, heroDef.maxMana);

        } else if (heroDef.heroClass == HeroClass::HEALER) {
            hero = std::make_unique<Healer>(member.id, member.name, heroDef.maxHealth, heroDef.maxMana);

        } else if (heroDef.heroClass == HeroClass::WIZARD) {
            hero = std::make_unique<Wizard>(member.id, member.name, heroDef.maxHealth, heroDef.maxMana);

        } else {
            throw std::invalid_argument("This hero class has no subclass implemented");
        }


        for (const auto& entry : heroDef.startingDeck) {
            const CardDefinition& card = gameData.getCard(entry.cardId);
            if (!card.heroEffect) continue;
            for (int i = 0; i < entry.count; ++i) {
                if (*card.heroEffect == HeroEffect::SPELL)
                    hero->addToDeck(std::make_unique<HeroCard>(card.name, card.manaCost, *card.heroEffect, card.value,
                                                               card.target, card.freezeRounds));
                else
                    hero->addToDeck(std::make_unique<HeroCard>(card.name, card.manaCost, *card.heroEffect, card.value, std::nullopt, SupportTarget::SELF_ONLY, card.durationTurns));
            }
        }
        match->addPlayer(std::move(hero));
        ++heroCount;
    }
    if (heroCount == 0) throw std::invalid_argument("Someone has to play a hero");

    // Dungeon Master: the player who picked DM, otherwise the computer.
    auto dm = dmMember ? std::make_unique<DungeonMaster>(dmMember->id, dmMember->name, level.dmMaxMana, false)
                       : std::make_unique<DungeonMaster>("dm", "Dungeon Master", level.dmMaxMana, true);
    for (const auto& entry : level.dmDeck) {
        const CardDefinition& card = gameData.getCard(entry.cardId);
        if (!card.dmEffect) continue;
        for (int i = 0; i < entry.count; ++i)
            dm->addToDeck(std::make_unique<DMCard>(card.name, card.manaCost, *card.dmEffect, card.value));
    }
    match->addPlayer(std::move(dm));

    // Swarms: they enter one after another (the next one when the battlefield is cleared).
    // A swarm can mix different kinds of monster; counts can depend on the number of heroes.
    for (const LevelSwarm& swarm : level.swarms) {
        std::vector<std::unique_ptr<Monster>> swarmMonsters;
        for (const auto& entry : swarm.monsters) {
            const MonsterDefinition& monsterDef = gameData.getMonster(entry.monsterId);
            for (int i = 0; i < entry.totalFor(heroCount); ++i)
                swarmMonsters.push_back(std::make_unique<Monster>(monsterDef.name, monsterDef.maxHealth, false));
        }
        match->addSwarm(swarm.name, std::move(swarmMonsters));
    }

    // Final boss (the Dungeon Master's own monster): bossArrivalRound 0 = after the last swarm,
    // otherwise in that round. Health scales with the number of heroes.
    if (!level.bossId.empty()) {
        const MonsterDefinition& bossDef = gameData.getMonster(level.bossId);
        const int bossHealth = bossDef.healthPerHero > 0 ? bossDef.healthPerHero * heroCount : bossDef.maxHealth;
        match->configureBoss(std::make_unique<Monster>(bossDef.name, bossHealth, true),
                             level.bossArrivalRound, bossDef.attackPower);
    }

    match->start();
    return match;
}

// Ends turns that nobody at a keyboard can take: the bot DM, and heroes whose player left.
void RoomServer::skipBotAndAbsentTurns(Room& room) {
    if (!room.match || room.match->isFinished()) return;
    const bool anyoneConnected = std::any_of(room.members.begin(), room.members.end(),
                                             [](const Member& m) { return m.peer != nullptr; });
    if (!anyoneConnected) return; // pause the match until someone reconnects
    for (int guard = 0; guard < 64; ++guard) { // guard: never loop forever on a logic bug
        if (room.match->isFinished()) return;
        Player* active = room.match->getActivePlayer();
        if (!active) return;
        bool humanCanPlay = false;
        if (!active->isBot()) {
            for (const auto& m : room.members)
                if (m.id == active->getPlayerId() && m.peer) humanCanPlay = true;
        }
        if (humanCanPlay) return;
        if (auto* dm = dynamic_cast<DungeonMaster*>(active); dm && active->isBot())
            playBotDungeonMaster(*room.match, *dm);
        room.match->endTurn(*active);
        room.queued = json::array();
    }
}

void RoomServer::handlePlay(ENetPeer* peer, Room& room, Member& member, const json& message) {
    if (!room.match) return sendError(peer, "The match has not started");
    Player* active = room.match->getActivePlayer();
    if (!active || active->getPlayerId() != member.id) return sendError(peer, "It is not your turn");

    std::size_t cardIndex = 0, targetIndex = 0;
    if (!readIndex(message, "card", cardIndex) || !readIndex(message, "target", targetIndex))
        return sendError(peer, "play needs 'card' and 'target' numbers");
    if (cardIndex >= active->getHandSize()) return sendError(peer, "No card at that position");

    // "targetType": "hero" for heals/shields, anything else = a monster
    Targetable* target = nullptr;
    if (readString(message, "targetType") == "hero") {
        const auto& heroes = room.match->getHeroes();
        if (targetIndex >= heroes.size()) return sendError(peer, "No hero at that position");
        target = heroes[targetIndex];
    } else {
        const auto& monsters = room.match->getMonsters();
        if (targetIndex >= monsters.size()) return sendError(peer, "No monster at that position");
        target = monsters[targetIndex].get();
    }

    try {
        room.match->apply(active->getHandCard(cardIndex), *target); // Match validates the rest
    } catch (const std::exception& e) {
        return sendError(peer, e.what());
    }
    if (!endTurnIfAllCardsPlayed(room, *active)) broadcastState(room);
}

void RoomServer::handleEnd(ENetPeer* peer, Room& room, Member& member) {
    if (!room.match) return sendError(peer, "The match has not started");
    Player* active = room.match->getActivePlayer();
    if (!active || active->getPlayerId() != member.id) return sendError(peer, "It is not your turn");

    const bool dmTurnEnds = dynamic_cast<DungeonMaster*>(active) != nullptr;
    room.match->endTurn(*active);
    if (dmTurnEnds) room.queued = json::array(); // the orders were carried out just now
    skipBotAndAbsentTurns(room);
    broadcastState(room);
}

// Dungeon Master

DungeonMaster* RoomServer::activeDungeonMaster(Room& room, const Member& member) {
    if (!room.match) return nullptr;
    Player* active = room.match->getActivePlayer();
    if (!active || active->getPlayerId() != member.id) return nullptr;
    return dynamic_cast<DungeonMaster*>(active);
}

// DM orders: "monster #m attacks hero #h, using DM card #c". The attacks happen when the DM ends the turn.
void RoomServer::handleCommand(ENetPeer* peer, Room& room, Member& member, const json& message) {
    DungeonMaster* dm = activeDungeonMaster(room, member);
    if (!dm) return sendError(peer, "Only the Dungeon Master can do that, on their turn");

    std::size_t cardIndex = 0, monsterIndex = 0, heroIndex = 0;
    if (!readIndex(message, "card", cardIndex) || !readIndex(message, "monster", monsterIndex) ||
        !readIndex(message, "hero", heroIndex))
        return sendError(peer, "command needs 'card', 'monster' and 'hero' numbers");
    const auto& monsters = room.match->getMonsters();
    const auto& heroes = room.match->getHeroes();
    if (cardIndex >= dm->getHandSize()) return sendError(peer, "No card at that position");
    if (monsterIndex >= monsters.size()) return sendError(peer, "No monster at that position");
    if (heroIndex >= heroes.size()) return sendError(peer, "No hero at that position");

    try {
        const std::string cardName = dm->getHandCard(cardIndex).getName(); // read before the card leaves the hand
        room.match->queueMonsterAttack(*dm, *monsters[monsterIndex], dm->getHandCard(cardIndex), *heroes[heroIndex]);
        room.queued.push_back({{"monster", monsters[monsterIndex]->getName()}, {"hero", heroes[heroIndex]->getName()},
                               {"card", cardName}});
    } catch (const std::exception& e) {
        return sendError(peer, e.what());
    }
    if (!endTurnIfAllCardsPlayed(room, *dm)) broadcastState(room);
}

void RoomServer::handleBoss(ENetPeer* peer, Room& room, Member& member, const json& message) {
    DungeonMaster* dm = activeDungeonMaster(room, member);
    if (!dm) return sendError(peer, "Only the Dungeon Master can do that, on their turn");
    std::size_t heroIndex = 0;
    if (!readIndex(message, "hero", heroIndex)) return sendError(peer, "boss needs a 'hero' number");
    const auto& heroes = room.match->getHeroes();
    if (heroIndex >= heroes.size()) return sendError(peer, "No hero at that position");

    try {
        room.match->queueBossAttack(*dm, *heroes[heroIndex]);
        room.queued.push_back({{"monster", "Final Boss"}, {"hero", heroes[heroIndex]->getName()}, {"card", "Boss attack"}});
    } catch (const std::exception& e) {
        return sendError(peer, e.what());
    }
    if (!endTurnIfAllCardsPlayed(room, *dm)) broadcastState(room);
}

// The computer DM: every living monster attacks the weakest hero while there are cards and mana,
// and the boss attacks too once it has arrived.
void RoomServer::playBotDungeonMaster(Match& match, DungeonMaster& dm) {
    auto weakestHero = [&]() -> Hero* {
        Hero* weakest = nullptr;
        for (Hero* hero : match.getHeroes())
            if (hero->isAlive() && (!weakest || hero->getHealth() < weakest->getHealth())) weakest = hero;
        return weakest;
    };

    for (const auto& monster : match.getMonsters()) {
        if (!monster->isAlive() || monster->isBoss()) continue;
        Hero* target = weakestHero();
        if (!target) return;
        bool ordered = false;
        for (std::size_t i = 0; i < dm.getHandSize() && !ordered; ++i) {
            try {
                match.queueMonsterAttack(dm, *monster, dm.getHandCard(i), *target);
                ordered = true;
            } catch (const std::exception&) {
                // not an attack card, not enough mana or card limit reached: try the next card
            }
        }
        if (!ordered) break;
    }
    if (match.canQueueBossAttack()) {
        if (Hero* target = weakestHero()) match.queueBossAttack(dm, *target);
    }
}

// ===================== Automatic turn end =====================

// Once a player has played the maximum number of cards (rules.json: maxCardsPlayedPerTurn),
// there is nothing left to do - so the turn ends right away instead of waiting for the timer.
// The DM keeps the turn while the final boss could still be ordered (that order uses no card).
// Returns true if the turn was ended (then the new state has already been sent).
bool RoomServer::endTurnIfAllCardsPlayed(Room& room, Player& active) {
    if (!room.match || room.match->isFinished() || room.match->getActivePlayer() != &active) return false;
    const int limit = gameData.getRules().maxCardsPlayedPerTurn;
    if (limit <= 0 || active.getCardsPlayedThisTurn() < limit) return false;
    const bool isDm = dynamic_cast<DungeonMaster*>(&active) != nullptr;
    if (isDm && room.match->canQueueBossAttack()) return false;

    const std::string name = active.getName();
    try {
        room.match->endTurn(active); // exactly what the End turn button does
    } catch (const std::exception& e) {
        std::cerr << "Room " << room.code << ": could not end turn automatically: " << e.what() << "\n";
        return false;
    }
    if (isDm) room.queued = json::array(); // the orders were carried out just now
    skipBotAndAbsentTurns(room);
    broadcastInfo(room, name + " played " + std::to_string(limit) + " cards - turn ended automatically");
    broadcastState(room);
    return true;
}

// ===================== Turn timer =====================

int RoomServer::turnLimitFor(const Player& player) const {
    if (turnSecondsOverride > 0) return turnSecondsOverride;
    const RulesDefinition& rules = gameData.getRules();
    return dynamic_cast<const DungeonMaster*>(&player) ? rules.dmTurnTimeLimitSeconds : rules.heroTurnTimeLimitSeconds;
}

void RoomServer::restartTimerIfTurnChanged(Room& room) {
    if (!room.match) return;
    const Player* active = room.match->getActivePlayer();
    if (!active || room.match->isFinished()) {
        room.timedTurn.clear();
        room.turnSeconds = 0;
        return;
    }
    // The same player can be active again in the next round (one hero vs. the computer DM),
    // so the round is part of the key.
    const std::string turn = active->getPlayerId() + "#" + std::to_string(room.match->getRound());
    if (turn == room.timedTurn) return; // same turn: playing a card does NOT give extra time
    room.timedTurn = turn;
    room.turnSeconds = turnLimitFor(*active);
    room.turnDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(room.turnSeconds);
}

int RoomServer::millisecondsLeft(const Room& room) const {
    if (room.turnSeconds <= 0) return 0;
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(room.turnDeadline - std::chrono::steady_clock::now());
    return static_cast<int>(std::max<long long>(0, left.count()));
}

void RoomServer::endExpiredTurns() {
    const auto now = std::chrono::steady_clock::now();
    for (auto& [code, room] : rooms) {
        if (!room.match || room.turnSeconds <= 0 || room.timedTurn.empty() || now < room.turnDeadline) continue;
        if (room.emptySince.has_value()) continue; // match paused while everyone reconnects (Taegan): don't run the clock
        Player* active = room.match->getActivePlayer();
        if (!active || room.match->isFinished()) continue;

        const std::string name = active->getName();
        const bool dmTurnEnds = dynamic_cast<DungeonMaster*>(active) != nullptr;
        try {
            // Exactly what the End turn button does - a DM's orders given so far are still carried out.
            room.match->endTurn(*active);
        } catch (const std::exception& e) {
            std::cerr << "Room " << code << ": could not end timed-out turn: " << e.what() << "\n";
            room.turnSeconds = 0; // don't retry every poll
            continue;
        }
        if (dmTurnEnds) room.queued = json::array();
        std::cout << "Room " << code << ": " << name << " ran out of time\n";
        skipBotAndAbsentTurns(room);
        broadcastInfo(room, name + " ran out of time - turn ended automatically");
        broadcastState(room); // also starts the next player's timer
    }
}

// ===================== Sending =====================

void RoomServer::send(ENetPeer* peer, const json& message) {
    if (!peer) return;
    const std::string text = message.dump();
    ENetPacket* packet = enet_packet_create(text.data(), text.size(), ENET_PACKET_FLAG_RELIABLE);
    if (enet_peer_send(peer, 0, packet) < 0) enet_packet_destroy(packet); // ENet only frees it on success
}

void RoomServer::sendError(ENetPeer* peer, const std::string& text) {
    send(peer, {{"t", net::msg::ERROR}, {"msg", text}});
}

void RoomServer::broadcastLobby(const Room& room) {
    json players = json::array();
    for (const auto& m : room.members)
        players.push_back({{"id", m.id}, {"name", m.name}, {"role", m.role}, {"playerId", m.playerId}});
    const json message = {{"t", net::msg::LOBBY}, {"code", room.code}, {"host", room.hostId}, {"players", players},
                          {"level", room.level}, {"levelName", room.levelName}};
    for (const auto& m : room.members) send(m.peer, message); // only this room's members
}

void RoomServer::broadcastInfo(const Room& room, const std::string& text) {
    const json message = {{"t", net::msg::INFO}, {"msg", text}};
    for (const auto& m : room.members) send(m.peer, message);
}

void RoomServer::broadcastState(Room& room) {
    restartTimerIfTurnChanged(room); // every turn change ends up here, so the timer can never miss one
    if (const auto winner = room.match->getWinner(); winner && resultSink && !room.resultSaved) {
        std::vector<ResultPlayer> players;
        players.reserve(room.members.size());
        for (const auto& member : room.members)
            players.push_back({member.playerId.empty() ? member.id : member.playerId, member.name, member.role});
        try {
            resultSink(room.match->getMatchId(), *winner, players);
            room.resultSaved = true;
        } catch (const std::exception& error) {
            std::cerr << "Could not save match " << room.match->getMatchId() << ": " << error.what() << '\n';
        }
    }
    for (const auto& m : room.members)
        if (m.peer) send(m.peer, stateFor(room, m)); // each member gets their own view
}

json RoomServer::stateFor(const Room& room, const Member& viewer) const {
    const Match& match = *room.match;
    json state = {{"t", net::msg::STATE}, {"code", room.code}, {"you", viewer.id}, {"host", room.hostId},
                  {"role", viewer.role == net::DM_ROLE ? "dm" : "hero"},
                  {"round", match.getRound()}, {"phase", phaseName(match.getPhase())},
                  {"level", room.level},
                  // Swarms: which one is fighting, how many there are, whether the DM's boss has entered
                  {"swarm", match.getSwarmNumber()}, {"swarms", match.getSwarmCount()},
                  {"bossArrived", match.hasBossArrived()}};

    const Player* active = match.getActivePlayer();
    state["active"] = active ? json(active->getPlayerId()) : json(nullptr);
    if (auto winner = match.getWinner())
        state["winner"] = (*winner == Side::HEROES) ? "HEROES" : "DUNGEON_MASTER";
    else
        state["winner"] = nullptr;

    auto cardsOf = [](const Player& player) {
        json hand = json::array();
        for (std::size_t i = 0; i < player.getHandSize(); ++i) {
            const Card& card = player.getHandCard(i);
            const auto* heroCard = dynamic_cast<const HeroCard*>(&card);
            const auto* dmCard = dynamic_cast<const DMCard*>(&card);
            hand.push_back({{"name", card.getName()}, {"cost", card.getManaCost()},
                            {"effect", heroCard ? effectName(heroCard->getEffect()) : dmCard ? dmEffectName(dmCard->getEffect()) : ""},
                            {"value", heroCard ? heroCard->getValue() : dmCard ? dmCard->getValue() : 0}});
        }
        return hand;
    };

    json heroes = json::array();
    for (const Hero* hero : match.getHeroes()) {
        bool connected = false;
        std::string heroId, accountId;
        for (const auto& m : room.members)
            if (m.id == hero->getPlayerId()) { connected = m.peer != nullptr; heroId = m.role; accountId = m.playerId; }
        heroes.push_back({{"id", hero->getPlayerId()}, {"name", hero->getName()}, {"heroId", heroId},
                          {"playerId", accountId},
                          {"hp", hero->getHealth()}, {"maxHp", hero->getMaxHealth()},
                          {"mana", hero->getMana()}, {"maxMana", hero->getMaxMana()},
                          {"buffTurns", hero->getTimedEffects().roundsLeft(TimedEffectType::BUFF)},
                          {"buffValue", hero->getTimedEffects().valueOf(TimedEffectType::BUFF)},
                          {"handSize", hero->getHandSize()}, {"connected", connected}});

        // Hidden information: only the viewer's own cards are sent to them.
        if (hero->getPlayerId() == viewer.id) {
            state["hand"] = cardsOf(*hero);
            state["cardsPlayed"] = hero->getCardsPlayedThisTurn();
        }
    }
    state["heroes"] = heroes;

    // The Dungeon Master (human or computer)
    for (const auto& member : room.members) {
        if (member.role != net::DM_ROLE) continue;
        state["dm"] = {{"id", member.id}, {"name", member.name}, {"human", true}, {"connected", member.peer != nullptr}};
    }
    if (!state.contains("dm")) state["dm"] = {{"id", "dm"}, {"name", "Computer DM"}, {"human", false}, {"connected", true}};
    if (viewer.role == net::DM_ROLE) {
        // SCRUM-54: armed traps are hidden information, so only the DM gets them.
        // Sent on every turn, because traps trigger during the heroes' turns.
        json traps = json::array();
        for (const Hero* hero : match.getHeroes())
            if (hero->hasManaTrap())
                traps.push_back({{"hero", hero->getName()}, {"type", trapName(hero->getTrapEffect())}});
        state["dm"]["traps"] = traps;

        if (const auto* dm = dynamic_cast<const DungeonMaster*>(active)) {
            state["hand"] = cardsOf(*dm);
            state["dm"]["mana"] = dm->getMana();
            state["dm"]["maxMana"] = dm->getMaxMana();
            state["dm"]["deckSize"] = dm->getDeckSize();
            state["dm"]["queued"] = room.queued;
            state["canBossAttack"] = match.canQueueBossAttack();
        } else {
            state["hand"] = json::array(); // the DM's hand is only shown on the DM's turn
        }
    }

    json monsters = json::array();
    for (const auto& monster : match.getMonsters())
        monsters.push_back({{"name", monster->getName()}, {"hp", monster->getHealth()},
                            {"maxHp", monster->getMaxHealth()}, {"alive", monster->isAlive()},
                            {"boss", monster->isBoss()}});
    state["monsters"] = monsters;

    // Turn timer: the client counts down from this, but only the server ends the turn.
    // Recent combat events for the animations: who acted on whom (public information, no cards).
    json events = json::array();
    const auto& combat = match.getCombatEvents();
    for (std::size_t i = combat.size() > 16 ? combat.size() - 16 : 0; i < combat.size(); ++i) {
        const auto& e = combat[i];
        events.push_back({{"id", e.id}, {"actor", e.actorIsHero ? "hero" : "monster"}, {"actorIndex", e.actor},
                          {"target", e.targetIsHero ? "hero" : "monster"}, {"targetIndex", e.target}, {"kind", e.kind}});
    }
    state["events"] = events;

    state["turnSeconds"] = room.turnSeconds;
    state["turnMsLeft"] = millisecondsLeft(room);
    return state;
}

// ===================== Lookups =====================

RoomServer::Room* RoomServer::roomOf(ENetPeer* peer) {
    auto peerIt = peers.find(peer);
    if (peerIt == peers.end() || peerIt->second.roomCode.empty()) return nullptr;
    auto roomIt = rooms.find(peerIt->second.roomCode);
    return roomIt == rooms.end() ? nullptr : &roomIt->second;
}

RoomServer::Member* RoomServer::memberOf(Room& room, ENetPeer* peer) {
    for (auto& m : room.members)
        if (m.peer == peer) return &m;
    return nullptr;
}

std::string RoomServer::newRoomCode() {
    std::string code;
    do { code = net::generateRoomCode(rng); } while (rooms.count(code)); // unique among open rooms
    return code;
}
