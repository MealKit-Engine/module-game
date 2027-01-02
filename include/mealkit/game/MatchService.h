#pragma once

#include "mealkit/core/Types.h"
#include "mealkit/game/BuildInfo.h"
#include "mealkit/session/LocalSession.h"
#if MEALKIT_HAS_NET
#include "mealkit/net/Lockstep.h"
#include "mealkit/net/Relay.h"
#include "mealkit/net/Rooms.h"
#endif

#include <string>
#include <vector>

namespace mealkit::online {
class Service;
}

// Open/join/leave matches (docs/CODING_MODEL.md "Screen flow from title to results"). The engine (shipping exe, editor play, join windows) has one
// and keeps the lockstep session inside it. The game's screen flow (app/) only calls this via ctx.match and never opens or closes the session directly:
//   menu: playOffline / host / hostOnline (Steam) / join (address or LAN room) / joinOnline → lobby
// With a relay server (MatchServiceConfig::relayUrl, net/Relay.h) host opens a room there and join also takes its code; a
// browser has no other way. The room code is shown over the web page, and on desktop in the window title and the host's chat.
//   lobby: names/ready/loadout/chat via ctx.session, host calls start → match
//   match end (decided by the simulation) → results screen → host calls returnToLobby → lobby. Anyone calls leave → menu
// Command lines (--host, --join, --steam) are opened in advance by the engine with the same functions. Requests are handled immediately; on failure, false and error().
namespace mealkit::game {

struct InputRecording; // game/InputRecord.h

enum class MatchPhase : u8 {
    Menu,       // no session (title/main menu)
    Opening,    // creating or entering an online lobby (Steam)
    Connecting, // connecting to the host
    Lobby,      // before the match (ready, loadout, chat)
    Running,    // in a match
    Ended,      // disconnected (error() is the reason). leave to go to the menu
};

// Why there is no room after host, hostOnline, join or joinOnline (phase Ended, until leave)
enum class OpenFailure : u8 {
    None,
    Host, // the room couldn't be opened: the relay server or the online service can't be reached
    Join, // the room couldn't be entered: a wrong or old code most of the time
};

struct MatchServiceConfig {
    u64 contentHash = 0;
    bool acceptOtherBuilds = false; // for tests (--any-build)
    bool sameInputOnly = false;     // host: only players with the host's input kind (project setting mixInputKinds off)
    bool encrypt = true;            // direct UDP packets are encrypted (project setting netEncrypt)
    std::string gameName;           // LAN room announcements (only the same game shows in the list)
    u16 defaultPort = 27015;        // when host/join don't give a port (game project setting)
    u32 defaultMaxPlayers = 4;
    u32 inputDelay = 3;          // ticks
    bool loopbackOnly = false;   // 127.0.0.1 only (same-PC tests, editor multiplayer play)
    bool announceRooms = true;   // the host sends LAN room announcements (off for editor play)
    u64 seed = 0;                // if 0, the current time per match. If given, the first match uses this value, the next +1 (test reproduction)
    online::Service* online = nullptr; // Steam lobby (IP/LAN only if absent or init failed)
    std::string relayUrl; // relay server rooms for host and join(code); empty: none
#if MEALKIT_HAS_NET
    net::NetConditions conditions; // network condition simulation (--net-lag/--net-jitter/--net-loss)
#endif
    session::AutoDelay autoDelay;      // automatic input delay adjustment (inputDelay fixed if off)
    f32 awayPause = 5.0f;              // host: how long a match waits for a player whose app is in the background (s)
    BuildInfo build;        // this build (peers with a different simulation version are rejected; the game version is only shown)
    u64 contentParts[static_cast<u32>(session::ContentPart::Count)] = {}; // content hash components (rejection reasons)
    std::vector<session::PackInfo> packs; // mounted packs (id, version), listed in a rejection
    std::string playerName; // name shown in the lobby (if empty, the online account name, or failing that this computer's user name)
};

// One LAN room in the join menu
struct RoomEntry {
    std::string address;  // passed to join as is ("IP:port")
    std::string hostName;
    u32 players = 0, maxPlayers = 0;
    bool compatible = true; // same build and game data (otherwise the connection is rejected)
    bool sameBuild = true;  // same simulation version and determinism group
    std::string version;    // the host's game version
    std::string tag;        // the host's setRoomTag
};

class MatchService {
public:
    MatchService() = default;
    ~MatchService();
    MatchService(const MatchService&) = delete;
    MatchService& operator=(const MatchService&) = delete;

    void init(const MatchServiceConfig& config);
    const MatchServiceConfig& config() const { return m_config; }
    // The current session (GameContext::session): a local one for solo play and replays, the network one otherwise. The reference stays the same
    session::Session& session() { return m_active; }
    const session::Session& session() const { return m_active; }
#if MEALKIT_HAS_NET
    net::LockstepSession& network() { return m_net; } // host/join setup and tests
#endif
    // false in builds without the net module (preset solo): host/join fail with a message, the menu can hide them
    static constexpr bool multiplayerAvailable() { return MEALKIT_HAS_NET != 0; }
    // Player settings that reach both sessions
    void setCrossplay(bool allowed);
    void setLocalInputKind(session::InputKind kind);
    // Players on this PC, 1 to session::kMaxLocalPlayers (split screen, a shared camera): in the menu or the lobby, for this and later sessions.
    // False (nothing changed): more than the game takes (MatchServiceConfig::defaultMaxPlayers), no space in the room, or a match is running
    bool setLocalPlayers(u32 count);
    u32 localPlayers() const { return m_local.localPlayerCount(); }

    // From the menu (only when there's no session). false on failure, reason in error()
    bool playOffline();                                // solo: starts at the lobby (pick a loadout and start)
    bool host(u16 port = 0, u32 maxPlayers = 0);       // a relay room if one is configured, else IP/LAN (0 = default)
    bool hostDirect(u16 port = 0, u32 maxPlayers = 0); // IP/LAN room even with a relay (--host)
    bool hostOnline(u32 maxPlayers = 0);               // online friends lobby (Steam). Only when onlineAvailable
    // "address[:port]" (the address from the LAN room list too), or a room code where joinsByCode: six digits, also written "123 456"
    bool join(const std::string& address);
    bool joinOnline(u64 lobbyId);
    // A saved replay straight into a match (no network, my input is discarded). When the match ends and returnToLobby is called, back to the menu (game/InputRecord.h)
    bool playReplay(const InputRecording& recording);
    bool isReplay() const { return m_active.isReplay(); }
    // In the lobby (host). matchData is the match setting decided by the game
    bool start(u32 matchData = 0);
    // After the match (host): everyone back to the lobby
    void returnToLobby();
    // Anywhere: close the session and go to the menu
    void leave();
    // The game's [Quit]: the shipping exe closes its window, editor play stops (the editor window stays). Games call this
    // instead of ctx.window.close(), which in the editor is the editor's own window
    void quit() { m_quit = true; }
    bool takeQuit() {
        const bool q = m_quit;
        m_quit = false;
        return q;
    }

    bool onlineAvailable() const;
    bool usesOnline() const { return m_online; }
    bool usesRelay() const { return m_relayed; } // this session is in a relay room
    // The code others type to come in (relay room, Epic lobby), 0 if this room has none: a direct room or a Steam lobby
    u64 roomCode() const;
    bool joinsByCode() const;     // join takes room codes: a relay is configured (its rooms, then) or the online service has codes
    void inviteFriends();         // friend invite window of the online lobby
    bool hasInviteWindow() const; // there is such a window for this room

    MatchPhase phase() const;
    const std::string& error() const { return m_error; }
    OpenFailure openFailure() const { return m_openFailure; }
    bool isHost() const { return m_active.isHost(); }
    bool isOffline() const { return m_active.isOffline(); }
    u16 port() const { return m_port; }

    // People in the lobby whose ping exceeds the input delay cap (bit = player index): they'll stutter during the match. The screen warns
    u32 slowPlayers() const;

    // LAN room search: on while the join menu is open
    void setBrowsing(bool on);
    bool browsing() const;
    const std::vector<RoomEntry>& rooms() const { return m_rooms; }
    // The game's own word for the room it opens or is in (its mode, up to 64 bytes): RoomEntry::tag in others' lists. Guests set it too, since the
    // room is announced by whoever is its host (session().passHost, host migration)
    void setRoomTag(const std::string& tag) { m_roomTag = tag; }

    // The app goes to the background (true) and is back (false): Window::setSuspendHandler. In a match the others wait for awayPause seconds, then go
    // on; who comes back later joins the running match again (phase Connecting, then Running)
    void setAway(bool away);

    // Every frame (before game update): session, online lobby, LAN room announce/search
    void update(f64 now);
    void shutdown();

private:
    bool fail(const std::string& message);
    void resetSessions();
    u64 nextSeed();

    MatchServiceConfig m_config;
    session::LocalSession m_local;
    session::SessionSwitch m_active{m_local};
#if MEALKIT_HAS_NET
    void useNetwork() { m_active.setTarget(m_net); }
    net::LockstepSession m_net;
    net::RoomAnnouncer m_announcer;
    net::RoomFinder m_finder;
    bool hostRelay(u32 maxPlayers);
    bool joinRelay(u64 code);
    void updateRelay();
    void leaveRelay();
    void openFailed(OpenFailure what, const char* message);
    void announceCode();
    net::RelayRoom m_relay;
    u64 m_relayCode = 0;      // the room this session is in, to come back to it when the connection breaks
    bool m_relayBack = false; // on the way back
    f64 m_relayRetry = 0.0;
    u64 m_shownCode = 0;     // browser: the code over the page
    u64 m_announcedCode = 0; // desktop host: the code already said in the chat
#endif
    std::vector<RoomEntry> m_rooms;
    std::string m_error;
    u16 m_port = 0;
    u32 m_maxPlayers = 0;
    std::string m_roomTag;
    bool m_direct = false;   // this session is a room opened or joined by IP
    bool m_loopback = false; // and its socket takes only this PC
    f64 m_announceRetry = 0.0;
    bool m_online = false;      // this session uses an online lobby
    bool m_onlineHost = false;
    bool m_onlineReady = false; // the online service has logged in
    bool m_relayed = false;     // this session uses a relay room
    OpenFailure m_openFailure = OpenFailure::None; // phase Ended until leave
    bool m_quit = false; // quit() was called and nobody took it yet
    f64 m_now = 0.0;
};

} // namespace mealkit::game
