#include "mealkit/game/MatchService.h"

#include "mealkit/core/Log.h"
#include "mealkit/game/InputRecord.h"
#include "mealkit/platform/System.h"
#if MEALKIT_HAS_NET
#include "mealkit/online/Online.h"
#include "mealkit/platform/Socket.h"
#include "mealkit/platform/WebSocket.h"
#endif

#include <algorithm>
#include <ctime>

namespace mealkit::game {

#if MEALKIT_HAS_NET
namespace {
#ifdef __EMSCRIPTEN__
constexpr bool kBrowser = true; // no UDP: relay rooms only
#else
constexpr bool kBrowser = false;
#endif
// The six digits of a relay room or an Epic lobby as people write them: "123456", "123 456", "123-456", "#123456". 0 = something else (an address)
u64 typedRoomCode(const std::string& text) {
    std::string digits;
    for (const char c : text) {
        if (c >= '0' && c <= '9') digits += c;
        else if (c != ' ' && c != '-' && c != '#') return 0;
    }
    u64 code = 0;
    return digits.size() == 6 && net::parseRoomCode(digits, code) ? code : 0;
}

constexpr const char* kNoRelay = "No relay server for multiplayer (game.relayUrl in mealkit.project)";
} // namespace
#endif

MatchService::~MatchService() { shutdown(); }

void MatchService::init(const MatchServiceConfig& config) {
    shutdown();
    m_config = config;
    std::string name = config.playerName;
#if MEALKIT_HAS_NET
    if (name.empty() && config.online && config.online->available()) name = config.online->displayName();
    m_net.reset();
    m_net.setContentHash(config.contentHash);
    m_net.setAcceptOtherBuilds(config.acceptOtherBuilds);
    m_net.setSameInputOnly(config.sameInputOnly);
    m_net.setConditions(config.conditions);
    m_net.setEncryption(config.encrypt);
    m_net.setAutoDelay(config.autoDelay);
    m_net.setAwayPause(config.awayPause);
    m_net.setContentParts(config.contentParts);
    m_net.setPacks(config.packs);
    m_net.setBuild(config.build.simVersion, config.build.gameVersion);
    if (name.empty()) name = userName();
    m_net.setLocalName(name);
#else
    if (name.empty()) name = userName();
#endif
    m_local.reset();
    m_local.setContentHash(config.contentHash);
    m_local.setLocalName(name);
    m_active.setTarget(m_local);
    m_error.clear();
    m_openFailure = OpenFailure::None;
}

void MatchService::resetSessions() {
#if MEALKIT_HAS_NET
    m_net.reset();
#endif
    m_local.reset();
    m_active.setTarget(m_local);
    m_direct = false;
}

void MatchService::setCrossplay(bool allowed) {
#if MEALKIT_HAS_NET
    m_net.setCrossplay(allowed);
#endif
    m_local.setCrossplay(allowed);
}

void MatchService::setLocalInputKind(session::InputKind kind) {
#if MEALKIT_HAS_NET
    m_net.setLocalInputKind(kind);
#endif
    m_local.setLocalInputKind(kind);
}

bool MatchService::setLocalPlayers(u32 count) {
    if (count == 0 || count > std::min(session::kMaxLocalPlayers, m_config.defaultMaxPlayers)) return false;
    if (m_active.localPlayerCount() != count && !m_active.setLocalPlayers(count)) return false; // the one in use decides
#if MEALKIT_HAS_NET
    m_net.setLocalPlayers(count);
#endif
    m_local.setLocalPlayers(count);
    return true;
}

void MatchService::setAway(bool away) {
#if MEALKIT_HAS_NET
    m_net.setAway(away);
#else
    (void)away;
#endif
}

bool MatchService::fail(const std::string& message) {
    m_error = message;
    MEALKIT_WARN("%s", message.c_str());
    resetSessions();
    m_online = false;
    return false;
}

u64 MatchService::nextSeed() {
    const u64 index = m_active.matchIndex(); // count up to just before the match starting now
    if (m_config.seed) return m_config.seed + index;
    return (static_cast<u64>(std::time(nullptr)) << 8) ^ index;
}

bool MatchService::playOffline() {
    if (m_active.state() != session::SessionState::Idle) return false;
    m_error.clear();
    m_online = false;
    m_openFailure = OpenFailure::None;
    m_active.setTarget(m_local);
    return m_local.openOffline();
}

bool MatchService::playReplay(const InputRecording& recording) {
    if (m_active.state() != session::SessionState::Idle) return false;
    m_error.clear();
    m_online = false;
    m_active.setTarget(m_local);
    return m_local.startReplay(recording.match.seed, recording.match.matchData, recording.match.loadouts,
                                 recording.inputs, recording.hashes);
}

#if MEALKIT_HAS_NET
bool MatchService::host(u16 port, u32 maxPlayers) {
    if (!m_config.relayUrl.empty()) return hostRelay(maxPlayers);
    return hostDirect(port, maxPlayers);
}

bool MatchService::hostDirect(u16 port, u32 maxPlayers) {
    if (m_active.state() != session::SessionState::Idle) return false;
    if (kBrowser) return fail(kNoRelay);
    m_error.clear();
    m_online = false;
    m_openFailure = OpenFailure::None;
    useNetwork();
    m_port = port ? port : m_config.defaultPort;
    m_maxPlayers = maxPlayers ? maxPlayers : m_config.defaultMaxPlayers;
    if (!m_net.host(m_port, m_maxPlayers, m_config.inputDelay, m_config.loopbackOnly))
        return fail("Could not host on port " + std::to_string(m_port) + " (is another game using it?)");
    m_direct = true;
    m_loopback = m_config.loopbackOnly;
    return true;
}

bool MatchService::hostOnline(u32 maxPlayers) {
    if (m_active.state() != session::SessionState::Idle || !onlineAvailable()) return false;
    m_error.clear();
    m_openFailure = OpenFailure::None;
    m_online = true;
    m_onlineHost = true;
    useNetwork();
    m_maxPlayers = maxPlayers ? maxPlayers : m_config.defaultMaxPlayers;
    m_config.online->createLobby(m_maxPlayers); // when ready, update opens the session
    return true;
}

bool MatchService::join(const std::string& address) {
    if (m_active.state() != session::SessionState::Idle) return false;
    // Six digits are a room code: of the relay if one is configured, else of the online service. The rest stays an address
    if (const u64 code = joinsByCode() ? typedRoomCode(address) : 0) return m_config.relayUrl.empty() ? joinOnline(code) : joinRelay(code);
    if (kBrowser)
        return fail(m_config.relayUrl.empty() ? std::string(kNoRelay) : "Enter the room code (numbers only), not '" + address + "'");
    m_error.clear();
    m_online = false;
    m_openFailure = OpenFailure::None;
    useNetwork();
    net::Address to;
    const bool resolved = net::startup() && net::resolveAddress(address.c_str(), m_config.defaultPort, to);
    net::cleanup();
    if (!resolved) return fail("Could not find the address '" + address + "'");
    if (!m_net.join(to)) return fail("Could not open a UDP socket");
    m_direct = true;
    m_loopback = m_config.loopbackOnly || to.ip == net::kLoopbackIp; // the socket is open to this PC only
    return true;
}

bool MatchService::joinOnline(u64 lobbyId) {
    if (m_active.state() != session::SessionState::Idle || !onlineAvailable()) return false;
    m_error.clear();
    m_openFailure = OpenFailure::None;
    m_online = true;
    m_onlineHost = false;
    useNetwork();
    m_config.online->joinLobby(lobbyId);
    return true;
}

bool MatchService::hostRelay(u32 maxPlayers) {
    if (m_active.state() != session::SessionState::Idle) return false;
    m_error.clear();
    m_online = false;
    m_openFailure = OpenFailure::None;
    m_relayed = true;
    useNetwork();
    m_maxPlayers = maxPlayers ? maxPlayers : m_config.defaultMaxPlayers;
    m_relay.create(m_config.relayUrl, m_config.gameName); // update opens the session once in the room
    return true;
}

bool MatchService::joinRelay(u64 code) {
    m_error.clear();
    m_online = false;
    m_openFailure = OpenFailure::None;
    m_relayed = true;
    m_maxPlayers = 0; // joining
    useNetwork();
    m_relay.join(m_config.relayUrl, code, m_config.gameName);
    return true;
}

u64 MatchService::roomCode() const {
    if (m_relayed) return m_relay.code();
    return m_online && m_config.online && online::Service::lobbyCodes() ? m_config.online->lobbyId() : 0;
}

bool MatchService::joinsByCode() const { return !m_config.relayUrl.empty() || (onlineAvailable() && online::Service::lobbyCodes()); }

// The game's message screen says it (phase Ended), not just the log
void MatchService::openFailed(OpenFailure what, const char* message) {
    m_error = message;
    MEALKIT_WARN("%s", message);
    resetSessions();
    m_openFailure = what;
}

// Game screens needn't know about codes, so a desktop host says it in the lobby chat
void MatchService::announceCode() {
    const u64 code = m_net.state() == session::SessionState::Lobby ? roomCode() : 0;
    if (!kBrowser && code && m_net.isHost() && code != m_announcedCode && m_net.sendChat("Room code: " + std::to_string(code)))
        m_announcedCode = code;
}

void MatchService::leaveRelay() {
    // The room goes to the lockstep successor before the session sends its handoff (the transport keeps the connection until then)
    if (m_relayed && m_net.isHost()) m_relay.setOwner(m_net.successorAddress().userId);
    m_relay.leave();
    m_relayed = m_relayBack = false;
    m_relayCode = 0;
    m_announcedCode = 0;
}

void MatchService::updateRelay() {
    m_relay.update();
    if (m_relayed && m_net.state() == session::SessionState::Idle) {
        if (m_relay.state() == net::RelayRoom::State::Failed) {
            const bool hosting = m_maxPlayers != 0;
            leaveRelay();
            if (hosting) openFailed(OpenFailure::Host, "Could not open a room on the relay server");
            else openFailed(OpenFailure::Join, "Could not join the room (wrong code, or the relay server cannot be reached)");
        } else if (m_relay.state() == net::RelayRoom::State::InRoom) {
            if (m_relay.isOwner()) m_net.hostWith(m_relay.createTransport(), m_maxPlayers, m_config.inputDelay);
            else m_net.joinWith(m_relay.createTransport(), m_relay.ownerAddress());
        }
    }
    if (m_relayed && m_relay.state() == net::RelayRoom::State::InRoom) m_relayCode = m_relay.code();
    // The connection to the relay broke in a lobby or match (the app was in the background, the phone went from Wi-Fi to mobile data): back into the same
    // room, and into the match that went on there. The session gives up after a while (phase Ended)
    if (m_relayed && m_relayCode && !m_relayBack && m_relay.state() == net::RelayRoom::State::Failed && m_net.connectionLost()) {
        MEALKIT_WARN("The connection to the relay broke: going back to the room");
        m_relayBack = true;
        m_relayRetry = m_now;
    }
    if (m_relayBack) {
        if (m_net.state() != session::SessionState::Connecting) {
            m_relayBack = false;
        } else if (m_relay.state() == net::RelayRoom::State::InRoom) {
            m_relayBack = false;
            m_net.rejoinWith(m_relay.createTransport(), m_relay.ownerAddress());
        } else if (m_relay.state() == net::RelayRoom::State::Failed && m_now >= m_relayRetry) {
            m_relayRetry = m_now + 1.0;
            m_relay.join(m_config.relayUrl, m_relayCode, m_config.gameName);
        }
    }
    m_net.update(m_now);
    // After host migration: the room's owner is the lockstep host
    if (m_relayed && m_relay.isOwner() && !m_net.isHost() && m_net.hostAddress().userId)
        m_relay.setOwner(m_net.hostAddress().userId);
    const u64 code = m_relayed && m_net.state() == session::SessionState::Lobby ? m_relay.code() : 0;
    if (code != m_shownCode) {
        net::showRoomCode(code); // over the web page; nothing on desktop
        m_shownCode = code;
    }
    announceCode();
}

#else
// Built without the net module (preset solo): the menu's network entries report it instead of failing to build
bool MatchService::host(u16, u32) { return fail("This build has no multiplayer (engine module net is off)"); }
bool MatchService::hostOnline(u32) { return false; }
bool MatchService::join(const std::string&) { return fail("This build has no multiplayer (engine module net is off)"); }
bool MatchService::joinOnline(u64) { return false; }
bool MatchService::hostDirect(u16 port, u32 maxPlayers) { return host(port, maxPlayers); }
u64 MatchService::roomCode() const { return 0; }
bool MatchService::joinsByCode() const { return false; }
#endif

bool MatchService::start(u32 matchData) {
    if (!m_active.isHost() || m_active.state() != session::SessionState::Lobby) return false;
    m_active.startMatch(nextSeed(), matchData);
    return true;
}

void MatchService::returnToLobby() {
    if (m_active.isReplay()) leave(); // replays have no lobby
    else m_active.returnToLobby();
}

void MatchService::leave() {
#if MEALKIT_HAS_NET
    if (m_online && m_config.online) { // when the host leaves, lobby ownership also goes to the lockstep successor (so Steam doesn't pick someone else)
        if (m_net.isHost()) m_config.online->setLobbyOwner(m_net.successorAddress().userId);
        m_config.online->leaveLobby();
    }
    m_announcer.close();
    leaveRelay();
    m_announcedCode = 0;
#endif
    m_online = false;
    m_openFailure = OpenFailure::None;
    resetSessions();
    m_error.clear();
}

#if MEALKIT_HAS_NET
bool MatchService::onlineAvailable() const { return m_config.online && m_config.online->available(); }

void MatchService::inviteFriends() {
    if (m_online && m_config.online) m_config.online->inviteFriends();
}

bool MatchService::hasInviteWindow() const { return m_online && m_config.online && m_config.online->hasInviteWindow(); }
#else
bool MatchService::onlineAvailable() const { return false; }
void MatchService::inviteFriends() {}
bool MatchService::hasInviteWindow() const { return false; }
#endif

MatchPhase MatchService::phase() const {
    switch (m_active.state()) {
    case session::SessionState::Idle:
        if (m_openFailure != OpenFailure::None) return MatchPhase::Ended; // the game shows error() and calls leave
        return m_online || m_relayed ? MatchPhase::Opening : MatchPhase::Menu;
    case session::SessionState::Connecting: return MatchPhase::Connecting;
    case session::SessionState::Lobby: return MatchPhase::Lobby;
    case session::SessionState::Running: return MatchPhase::Running;
    case session::SessionState::Ended: return MatchPhase::Ended;
    }
    return MatchPhase::Menu;
}

u32 MatchService::slowPlayers() const {
    if (!m_config.autoDelay.enabled) return 0;
    u32 mask = 0;
    for (const session::LobbyMember& m : m_active.lobbyMembers())
        if (m.player < 32 && static_cast<f32>(m.pingMs) * 1.25f + m_config.autoDelay.tickMs >
                                 m_config.autoDelay.tickMs * static_cast<f32>(m_config.autoDelay.maxTicks))
            mask |= 1u << m.player;
    return mask;
}

#if MEALKIT_HAS_NET
bool MatchService::browsing() const { return m_finder.isOpen(); }

void MatchService::setBrowsing(bool on) {
    if (on == m_finder.isOpen() || (on && kBrowser)) return; // no LAN search in a browser
    if (on) m_finder.open(m_config.gameName);
    else {
        m_finder.close();
        m_rooms.clear();
    }
}

#else
bool MatchService::browsing() const { return false; }
void MatchService::setBrowsing(bool) {}
#endif

void MatchService::update(f64 now) {
    m_now = now;
    m_local.update(now);
#if !MEALKIT_HAS_NET
    if (m_active.state() == session::SessionState::Ended && m_error.empty()) m_error = m_active.endReason();
#else
    online::Service* online = m_config.online;
    if (online) online->update(); // also before the login: EOS logs in here
    if (online && online->available()) {
        if (!m_onlineReady) {
            m_onlineReady = true;
            online->syncAchievements(); // unlocked while offline
        }
        if (m_online && m_net.state() == session::SessionState::Idle) {
            if (online->lobbyState() == online::LobbyState::Failed) {
                online->leaveLobby();
                m_online = false;
                if (m_onlineHost) openFailed(OpenFailure::Host, "Could not open an online room (see log)");
                else openFailed(OpenFailure::Join, "Could not join the online room (wrong code, or it is gone)");
            } else if (online->lobbyState() == online::LobbyState::InLobby) { // lockstep session to the host's address (platform relay)
                m_net.setUserId(online->localUserId());
                if (online->isLobbyOwner()) {
                    m_net.hostWith(online->createTransport(), m_maxPlayers, m_config.inputDelay);
                    online->inviteFriends();
                } else {
                    m_net.joinWith(online->createTransport(), online->lobbyOwnerAddress());
                }
            }
        }
        if (const u64 invited = online->takeJoinRequest()) { // accepted friend invite: join right away if at the menu
            if (phase() == MatchPhase::Menu) joinOnline(invited);
            else MEALKIT_INFO("Invite to lobby %llu received - leave the current match to join", static_cast<unsigned long long>(invited));
        }
    }

    updateRelay(); // also updates the network session
    if (m_active.state() == session::SessionState::Ended && m_error.empty()) m_error = m_active.endReason();
    // After host migration: if the platform chose me as lobby owner but the lockstep host is someone else, hand it to them
    if (m_online && online && online->isLobbyOwner() && !m_net.isHost() && m_net.hostAddress().userId)
        online->setLobbyOwner(m_net.hostAddress().userId);

    // LAN room announcements: during the lobby of a room opened by IP, from whoever is its host now
    if (m_direct && m_config.announceRooms && !m_announcer.isOpen() && m_net.isHost() && m_net.state() == session::SessionState::Lobby && now >= m_announceRetry) {
        if (!m_announcer.open(!m_loopback)) m_announceRetry = now + 5.0; // with --local, same PC only
    }
    if (m_announcer.isOpen()) {
        if (m_net.isHost() && m_net.state() == session::SessionState::Lobby) {
            net::RoomAnnouncement room;
            room.game = m_config.gameName;
            const std::vector<session::LobbyMember>& members = m_net.lobbyMembers();
            for (const session::LobbyMember& member : members)
                if (member.host) room.hostName = member.name;
            room.simVersion = config().build.simVersion ? config().build.simVersion : session::buildId();
            room.version = config().build.gameVersion;
            room.group = session::determinismGroup();
            room.platform = session::platformName();
            room.crossplay = m_net.crossplay();
            room.contentHash = m_config.contentHash;
            room.port = m_net.localPort();
            room.players = static_cast<u8>(m_net.lobbyPlayerCount());
            room.maxPlayers = static_cast<u8>(m_net.maxPlayers());
            room.tag = m_roomTag;
            m_announcer.update(now, room);
        } else if (m_net.state() != session::SessionState::Running) {
            m_announcer.close();
        }
    }
    if (m_finder.isOpen()) {
        m_finder.update(now);
        m_rooms.clear();
        for (const net::Room& r : m_finder.rooms()) {
            // Crossplay off on either side: rooms on another OS aren't shown (joining would be rejected)
            if (r.platform != session::platformName() && (!r.crossplay || !m_net.crossplay())) continue;
            RoomEntry e;
            e.address = r.address.toString();
            e.hostName = r.hostName;
            e.players = r.players;
            e.maxPlayers = r.maxPlayers;
            e.version = r.version;
            e.tag = r.tag;
            e.sameBuild = r.simVersion == (m_config.build.simVersion ? m_config.build.simVersion : session::buildId()) &&
                          r.group == session::determinismGroup();
            e.compatible = e.sameBuild && r.contentHash == m_config.contentHash;
            m_rooms.push_back(std::move(e));
        }
    }
#endif
}

void MatchService::shutdown() {
#if MEALKIT_HAS_NET
    if (m_online && m_config.online) {
        if (m_net.isHost()) m_config.online->setLobbyOwner(m_net.successorAddress().userId);
        m_config.online->leaveLobby();
    }
    m_online = false;
    leaveRelay();
    if (m_shownCode) net::showRoomCode(0);
    m_shownCode = 0;
    m_announcer.close();
    m_finder.close();
    m_rooms.clear();
    m_net.shutdown();
#endif
    m_local.reset();
    m_active.setTarget(m_local);
}

} // namespace mealkit::game
