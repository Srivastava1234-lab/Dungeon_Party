# Online play - protocol and setup

## How it fits together

```
 Dungeon_Party (Akshat) ─┐
 Dungeon_Party (Kagan)  ─┼──UDP 7777──►  dungeon_server  ──► Room "K7RM2Q" → Match
 Dungeon_Party (Hülya)  ─┘                               └─► Room "P3XW9A" → Match
```

- One server hosts many rooms. Each room has a 6-character code and its own `Match`.
- Messages from a room only go to that room's members. A player can only act in the room they joined.
- The server is authoritative: clients send requests, the server checks them with `Match::validate/apply`
  and sends everyone the new state. Each player only receives their own hand.
- Codes use `ABCDEFGHJKMNPQRSTUVWXYZ23456789` (no 0/O/1/I/L). Typing is case-insensitive; spaces and dashes are ignored.
- 5 wrong codes or rejoin attempts and the server disconnects you, so codes/tokens can't be guessed.
- Connecting clients pass `net::PROTOCOL_VERSION` (`2`) in the ENet handshake; mismatched versions are rejected cleanly.

## Messages

Every message is one JSON object in one reliable ENet packet. `"t"` is the type. Names are in `net/Protocol.h`.

### Client → server

| t        | fields              | notes                                       |
|----------|---------------------|---------------------------------------------|
| `register` | `username`, `password` | create an account and log in. Username 3-16 letters/digits/_/-, unique ignoring case; password 6-64 characters |
| `login`  | `username`, `password` | log in. **Required before `create` and `join`** on every connection (the client does it automatically, also after a reconnect) |
| `history` | - | latest seven completed matches for the logged-in account; works inside or outside a room |
| `create` | (`level`)           | make a room; you become host. `level` = level number, default 1; rejected if that level file doesn't exist on the server |
| `join`   | `code`              | join a room that hasn't started yet         |
| `rejoin` | `code`, `token`     | reclaim a disconnected seat in an active match |
| `role`   | `role`              | lobby: `"dm"` or a hero id (`"warrior"`, `"healer"`, `"wizard"`); only one DM per room |
| `start`  | -                   | host only                                   |
| `play`   | `card`, `target`, `targetType` | hero: hand index, then `"monster"` + index into `monsters` or `"hero"` + index into `heroes` (Heal) |
| `command`| `card`, `monster`, `hero` | DM: order monster #m to attack hero #h with DM card #c; happens on End turn |
| `boss`   | `hero`              | DM: order the final boss to attack hero #h (once it has arrived) |
| `end`    | -                   | end your turn                               |
| `leave`  | -                   | explicitly leave the room (forfeits reconnect token during a match) |

### Server → client

| t        | fields                                    | notes |
|----------|-------------------------------------------|-------|
| `history` | `matches[{matchId,finishedAt,role,winner}]` | newest first, at most seven; empty array for no saved matches |
| `joined` | `code`, `you`, `token`, (`rejoined`)      | you are in the room; `you` is your player id (`p1`, `p2`, ...); `token` allows reconnecting |
| `lobby`  | `code`, `host`, `players[{id,name,role}]`, `level`, `levelName` | sent to the whole room whenever it changes; `level`/`levelName` = the level the host chose |
| `state`  | see below                                 | sent to each player after every change |
| `error`  | `msg`                                     | your request was rejected (wrong turn, not enough mana, ...) |
| `closed` | `msg`                                     | room closed |
| `info`   | `msg`                                     | something everyone should see, e.g. "Kagan ran out of time - turn ended automatically" |

`state`: `code, you, host, role ("hero" | "dm"), round, phase, active (player id), winner (null | "HEROES" | "DUNGEON_MASTER"),
heroes[{id, name, heroId, hp, maxHp, mana, maxMana, handSize, connected}], monsters[{name, hp, maxHp, alive, boss}],
dm{id, name, human, connected, mana*, maxMana*, deckSize*, queued*[{monster, hero, card}], traps*[{hero, type}]}, hand[{name, cost, effect, value}]` (only yours; the DM's on their turn),
`cardsPlayed`, `canBossAttack*`, `turnSeconds` (limit of the current turn, 0 = none), `turnMsLeft` (milliseconds left
when the message was sent). Fields marked * are only sent to the DM. `dm.traps` (SCRUM-54) lists the traps that are armed and not yet
triggered, on every turn; heroes never receive it, and a triggered trap appears in the public action log.

## Accounts (login)

- Every player logs in with a username and password. The server gives each account a **permanent,
  unique player ID** (`"P-K7RM2Q9X"`), sent in `auth` and shown with every player in `lobby` and `state`.
- Names come from the account: what a client sends as `name` is ignored for logged-in players.
- Accounts are saved by the server in `accounts.json` (only salted PBKDF2-SHA256 hashes, never passwords).
  `dungeon_server <port> <data> <seconds> <accountsFile>` sets the file; it is in `.gitignore`.
  When hosting on "This computer", the accounts are kept in the project folder's `accounts.json`.
- 5 failed logins on one connection and the server disconnects it. One account can only sit once in a room.
- New server messages: `auth` `{ playerId, username, registered }`. `joined` and `lobby.players[]` and
  `state.heroes[]` now include `playerId`.

## Match history (results screen)

After login, send `{"t":"history"}` on the existing ENet connection. The server
uses the authenticated permanent player ID; a client-supplied `playerId` is ignored.
The request also works on the finished-match screen, without leaving the room.

Example reply:
```json
{"t":"history","matches":[{"matchId":"example-match-id","finishedAt":"2026-11-30T18:00:00Z","role":"wizard","winner":"HEROES"}]}
```

The client's result screen uses the reply's `matches` array in place of the
sample history from the Result-screen branch. Dates are UTC, `role` is the account's role in that match
(`dm` or the selected hero ID), and `winner` is `HEROES` or `DUNGEON_MASTER`.
Show an empty-history message for `matches: []`. Requests before login, unavailable
storage or database errors return the normal `error` message; do not show sample
results as a fallback. Send a new request whenever History is opened so a newly
finished match appears. Older servers without this feature reject the request.

## Swarms

`state` includes `level`, `swarm` (number of the swarm fighting, 1-based), `swarms` (how many the level has)
and `bossArrived`. The next swarm appears when all monsters are defeated; after the last one, the Dungeon
Master enters as the level's boss (`info`/log: "The Dungeon Master enters the battle as ...").

## Combat events (animations)

`state.events` lists the last 16 actions of the match, oldest first:
`[{id, actor ("hero" | "monster"), actorIndex, target ("hero" | "monster"), targetIndex, kind ("attack" | "heal" | "support")}]`.
Indexes refer to the `heroes` / `monsters` arrays of the same message; `id` only ever grows during a match.
The client plays the actor's attack or heal animation and, for `attack`, the target's hit animation for every
event with an `id` it has not seen yet. Older clients simply ignore the field.

## Rules & Reconnect

- Players pick a role in the lobby. No role = the level's default hero (`defaultHeroes` in the level file).
- Heroes come from `heroes.json`, the DM's mana and deck from the `dungeonMaster` block in the level file.
- The DM's orders this turn are kept on the server (`dm.queued`) and carried out when the DM ends the turn (SCRUM-40).
- **Turn timer:** every turn (heroes and DM) has a time limit from `rules.json` (`heroTurnTimeLimitSeconds`,
  `dmTurnTimeLimitSeconds`, both 60). The server ends the turn when it runs out, exactly like End turn: a DM's orders
  given so far are still carried out. Playing a card does not reset the timer. The client only shows a countdown
  from `turnMsLeft`; clocks don't need to match. `dungeon_server <port> <data> <seconds>` overrides the limit for demos.
- No human DM = the computer plays the DM: each living monster attacks the weakest hero, and the boss attacks too.
- The final boss from the level file arrives in its `arrivalRound`; its health is `healthPerHero` x number of heroes.
- If the host leaves or drops, the next connected player becomes host. If someone drops during the match, their hero
  stays, their turns are skipped, and they can reconnect using `rejoin` (`code` + `token`).
- If every player drops mid-match, the room pauses and stays open for `EMPTY_ROOM_GRACE_SECONDS` (60s) so everyone can reconnect.
- Clicking **Leave** sends `leave` and clears the seat's reconnect token. Lobby rooms close immediately when empty.

## Hosting: this computer vs. a server

- **This computer**: the game runs a `RoomServer` inside itself. Players on the same network can reach it; players on
  different networks can only reach it if your router forwards UDP 7777 or via Tailscale / a UDP tunnel.
- **A server**: connect to a `dungeon_server` somewhere reachable (e.g. a free-tier Linux cloud VM, or a PC exposed via
  a free `playit.gg` UDP tunnel or Tailscale). Clients accept `host[:port]` (e.g. `myserver.ply.gg:12345`), and you can
  pre-fill a default server via `DUNGEON_PARTY_SERVER` env var or `-DDUNGEON_PARTY_DEFAULT_SERVER=...` in CMake.

## Running `dungeon_server`

Local test (one PC): start `dungeon_server`, then two `Dungeon_Party` windows with server `127.0.0.1`.

Different networks (Linux cloud VM):

```
cmake -S . -B build && cmake --build build --target dungeon_server
./build/dungeon_server 7777 /path/to/Dungeon_Party/data
```

- Open **UDP** port 7777 in the VM's firewall / network security group. It's UDP, not TCP; this is the usual mistake.
- Players enter the VM's public IP (or `host:port`) in the "Server" field.
- To keep it running after you log out, run it as a systemd service or inside `tmux`.

## Known gaps

- **No encryption:** ENet sends everything unencrypted, including passwords at login. Fine for a course
  project, but players must not reuse a real password. Accounts store only salted PBKDF2-SHA256 hashes.
- Save/load state across server restarts is not implemented yet.
