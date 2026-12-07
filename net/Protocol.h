#ifndef DUNGEON_PARTY_NET_PROTOCOL_H
#define DUNGEON_PARTY_NET_PROTOCOL_H

// Shared by dungeon_server and the game client, so both always agree on the protocol.
//
// Every message is one JSON object sent as one reliable ENet packet. The field "t" says
// what kind of message it is. The full list is in net/PROTOCOL.md.
//
// The server is authoritative: clients only send REQUESTS ("play card 0 on monster 1").
// The server checks them with Match::validate/apply and then sends everyone the new state.

#include <cctype>
#include <cstdint>
#include <random>
#include <string>

#ifdef ERROR
#undef ERROR
#endif

namespace net {

constexpr std::uint16_t DEFAULT_PORT = 7777;
constexpr int PROTOCOL_VERSION = 2;

// ENet settings
constexpr std::size_t CHANNEL_COUNT = 1;          // one reliable, ordered channel is enough for a turn-based game
constexpr std::size_t MAX_CLIENTS = 256;          // connections the server accepts at once
constexpr std::size_t MAX_PACKET_BYTES = 16 * 1024; // ENet's default is 32 MB - far too generous for untrusted input

// Room rules
constexpr std::size_t MAX_PLAYERS_PER_ROOM = 6;   // Match allows 1-6 heroes
constexpr std::size_t ROOM_CODE_LENGTH = 6;
constexpr std::size_t RECONNECT_TOKEN_LENGTH = 24;
constexpr int MAX_WRONG_CODES = 5;
constexpr int MAX_FAILED_LOGINS = 5;              // then the server disconnects the peer (stops password guessing)                // then the server disconnects the peer (stops code guessing)
constexpr std::size_t MAX_NAME_LENGTH = 16;
constexpr int EMPTY_ROOM_GRACE_SECONDS = 60;      // keep an active match alive briefly if everyone disconnects

// Room codes avoid characters people mix up when reading them out: 0/O, 1/I/L.
// 31^6 = ~887 million possible codes.
inline constexpr const char* DM_ROLE = "dm";

inline constexpr char ROOM_CODE_ALPHABET[] = "ABCDEFGHJKMNPQRSTUVWXYZ23456789";
inline constexpr char TOKEN_ALPHABET[] = "ABCDEFGHJKMNPQRSTUVWXYZabcdefghjkmnpqrstuvwxyz23456789";

inline std::string generateRoomCode(std::mt19937& rng) {
    constexpr std::size_t alphabetSize = sizeof(ROOM_CODE_ALPHABET) - 1;
    std::uniform_int_distribution<std::size_t> pick(0, alphabetSize - 1);
    std::string code;
    for (std::size_t i = 0; i < ROOM_CODE_LENGTH; ++i) code += ROOM_CODE_ALPHABET[pick(rng)];
    return code;
}

inline std::string generateReconnectToken(std::mt19937& rng) {
    constexpr std::size_t alphabetSize = sizeof(TOKEN_ALPHABET) - 1;
    std::uniform_int_distribution<std::size_t> pick(0, alphabetSize - 1);
    std::string token;
    token.reserve(RECONNECT_TOKEN_LENGTH);
    for (std::size_t i = 0; i < RECONNECT_TOKEN_LENGTH; ++i) token += TOKEN_ALPHABET[pick(rng)];
    return token;
}

inline std::string trimWhitespace(const std::string& raw) {
    std::size_t start = 0;
    while (start < raw.size() && std::isspace(static_cast<unsigned char>(raw[start]))) ++start;
    std::size_t end = raw.size();
    while (end > start && std::isspace(static_cast<unsigned char>(raw[end - 1]))) --end;
    return raw.substr(start, end - start);
}

struct ServerEndpoint {
    std::string host;
    std::uint16_t port = DEFAULT_PORT;
};

// Parses "example.com", "1.2.3.4:12345", or "[::1]:7777". Falls back to defaultPort when no port is given.
inline ServerEndpoint parseServerEndpoint(const std::string& raw, std::uint16_t defaultPort = DEFAULT_PORT) {
    std::string text = trimWhitespace(raw);
    if (text.empty()) return {"", defaultPort};

    if (text.front() == '[') {
        const auto close = text.find(']');
        if (close != std::string::npos) {
            std::string host = text.substr(1, close - 1);
            std::uint16_t port = defaultPort;
            if (close + 1 < text.size() && text[close + 1] == ':') {
                try {
                    const unsigned long parsed = std::stoul(text.substr(close + 2));
                    if (parsed > 0 && parsed <= 65535) port = static_cast<std::uint16_t>(parsed);
                } catch (...) {}
            }
            return {host, port};
        }
    }

    const auto colon = text.rfind(':');
    if (colon != std::string::npos && text.find(':') == colon) {
        const std::string portPart = text.substr(colon + 1);
        if (!portPart.empty()) {
            try {
                const unsigned long parsed = std::stoul(portPart);
                if (parsed > 0 && parsed <= 65535) {
                    return {trimWhitespace(text.substr(0, colon)), static_cast<std::uint16_t>(parsed)};
                }
            } catch (...) {}
        }
    }
    return {text, defaultPort};
}

// Upper-cases and strips spaces/dashes, so "abc 123" and "ABC-123" both work when typed in.
inline std::string normalizeRoomCode(const std::string& typed) {
    std::string code;
    for (unsigned char c : typed) {
        if (c == ' ' || c == '-') continue;
        code += static_cast<char>(std::toupper(c));
    }
    return code;
}

// Keeps printable ASCII only and limits the length. Names are shown to other players,
// so the server never trusts what a client sends.
inline std::string sanitizeName(const std::string& raw) {
    std::string name;
    for (unsigned char c : raw) {
        if (c >= 32 && c < 127) name += static_cast<char>(c);
        if (name.size() == MAX_NAME_LENGTH) break;
    }
    while (!name.empty() && name.back() == ' ') name.pop_back();
    while (!name.empty() && name.front() == ' ') name.erase(name.begin());
    return name.empty() ? "Player" : name;
}

// Message types ("t" field)
namespace msg {
    // client -> server
    inline constexpr const char* REGISTER = "register"; // { username, password }   create an account (then logged in)
    inline constexpr const char* LOGIN    = "login";    // { username, password }   log in; needed before create/join
    inline constexpr const char* HISTORY_REQUEST = "history"; // {}                 requires login; no player ID needed
    inline constexpr const char* CREATE = "create"; // { name, level }              host makes a new room (level optional, default 1)
    inline constexpr const char* JOIN   = "join";   // { name, code }               join an existing room
    inline constexpr const char* REJOIN = "rejoin"; // { code, token }              rejoin a disconnected seat
    inline constexpr const char* START  = "start";  // {}                           host only, starts the match
    inline constexpr const char* ROLE   = "role";   // { role }                     lobby: "dm" or a hero id ("warrior", "healer")
    inline constexpr const char* PLAY   = "play";   // { card, target, targetType } hero: hand index + "monster"/"hero" index
    inline constexpr const char* COMMAND= "command";// { card, monster, hero }      DM: order a monster to attack a hero
    inline constexpr const char* BOSS   = "boss";   // { hero }                     DM: order the final boss to attack a hero
    inline constexpr const char* END    = "end";    // {}                           end your turn
    inline constexpr const char* LEAVE  = "leave";  // {}

    // server -> client
    inline constexpr const char* HISTORY = "history"; // { matches[{matchId,finishedAt,role,winner}] } latest seven
    inline constexpr const char* AUTH   = "auth";   // { playerId, username }       logged in; playerId is permanent
    inline constexpr const char* JOINED = "joined"; // { code, you, token }         you are in a room now
    inline constexpr const char* LOBBY  = "lobby";  // { code, players[], level, levelName } waiting room changed
    inline constexpr const char* STATE  = "state";  // { round, phase, ... }        match state (only YOUR hand)
    inline constexpr const char* ERROR  = "error";  // { msg }                      request was rejected
    inline constexpr const char* CLOSED = "closed"; // { msg }                      room was closed
    inline constexpr const char* INFO   = "info";   // { msg }                      something happened everyone should see (e.g. turn timed out)
}

} // namespace net

#endif // DUNGEON_PARTY_NET_PROTOCOL_H
