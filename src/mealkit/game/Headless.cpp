#include "mealkit/game/Headless.h"

#include "mealkit/asset/NavMeshBake.h"
#include "mealkit/asset/SceneNavMesh.h"
#include "mealkit/game/DevCommands.h"
#include "mealkit/physics/PhysicsWorld.h"

#if MEALKIT_HAS_NET
#include "mealkit/net/Relay.h"
#include "mealkit/platform/Socket.h"
#endif
#include "mealkit/platform/Paths.h"
#include "mealkit/platform/System.h"

namespace mealkit::game {

#if MEALKIT_HAS_NET
namespace {

// --relay: enters the room (waiting here, there is nothing else to do) and opens the session over it
bool startRelaySession(HeadlessSession& session, const MatchOptions& o) {
    net::RelayRoom room;
    u64 code = 0;
    if (o.mode == MatchOptions::Mode::Host) {
        room.create(o.relayUrl, o.relayGame);
    } else if (net::parseRoomCode(o.joinAddress, code)) {
        room.join(o.relayUrl, code, o.relayGame);
    } else {
        MEALKIT_ERROR("--relay joins by room code, not '%s'", o.joinAddress.c_str());
        return false;
    }
    const f64 deadline = nowSeconds() + 15.0;
    while (room.state() == net::RelayRoom::State::Connecting && nowSeconds() < deadline) {
        room.update();
        sleepSeconds(0.001);
    }
    if (room.state() != net::RelayRoom::State::InRoom) {
        MEALKIT_ERROR("Could not enter a room on the relay %s", o.relayUrl.c_str());
        return false;
    }
    // The transport keeps the connection after the room object goes
    return room.isOwner() ? session.hostWith(room.createTransport(), o.maxPlayers, o.inputDelay)
                          : session.joinWith(room.createTransport(), room.ownerAddress());
}

} // namespace
#endif

int bakeSceneNavMesh(const physics::PhysicsWorld& physics, const std::string& sceneName, const asset::NavMeshBakeSettings& settings, bool check) {
    const std::string asset = asset::navMeshFileFor(sceneName);
    if (asset.empty() || projectRoot().empty()) {
        MEALKIT_ERROR("Navigation mesh: %s", asset.empty() ? "the match has no scene file" : "no project folder");
        return 1;
    }
    std::vector<Vec3> triangles;
    physics.staticTriangles(triangles);
    const u32 count = static_cast<u32>(triangles.size() / 3);
    asset::NavMeshFile file;
    if (!asset::bakeNavMesh(triangles.data(), count, settings, file.mesh)) {
        MEALKIT_ERROR("Navigation mesh: nothing walkable in scene %s (%u collision triangles), or the navmesh settings of mealkit.project don't work for it",
                      sceneName.c_str(), count);
        return 1;
    }
    file.geometry = asset::navMeshGeometry(triangles);
    file.settings = asset::navMeshSettingsHash(settings);
    const std::string bytes = file.write(), path = projectRoot() + "/" + assetFilePath(asset);
    if (check) {
        std::string old;
        const bool same = readTextFile(path, old) && old == bytes;
        if (!same) MEALKIT_ERROR("assets/%s is %s - bake it again (--bake-navmesh)", asset.c_str(), old.empty() ? "missing" : "out of date");
        std::printf("NAVMESH %s %s polygons %u triangles %u\n", same ? "ok" : "stale", asset.c_str(), file.mesh.polyCount(), count);
        return same ? 0 : 2;
    }
    if (!createDirectories(parentDirectory(path)) || !writeTextFile(path, bytes)) {
        MEALKIT_ERROR("Cannot write %s", path.c_str());
        return 1;
    }
    std::printf("NAVMESH baked %s polygons %u triangles %u bytes %zu\n", asset.c_str(), file.mesh.polyCount(), count, bytes.size());
    return 0;
}

bool startHeadlessSession(HeadlessSession& session, const MatchOptions& o, u64 seed) {
#if MEALKIT_HAS_NET
    if (!o.relayUrl.empty() && !o.dedicated && (o.mode == MatchOptions::Mode::Host || o.mode == MatchOptions::Mode::Join))
        return startRelaySession(session, o);
#endif
    switch (o.mode) {
    case MatchOptions::Mode::Offline: return session.startOffline(seed, o.matchData);
#if MEALKIT_HAS_NET
    case MatchOptions::Mode::Host:
        if (!(o.dedicated ? session.hostDedicated(o.port, o.maxPlayers, o.inputDelay, o.loopbackOnly)
                          : session.host(o.port, o.maxPlayers, o.inputDelay, o.loopbackOnly))) {
            MEALKIT_ERROR("Could not host on port %u", o.port);
            return false;
        }
        return true;
    case MatchOptions::Mode::SteamHost:
    case MatchOptions::Mode::SteamJoin: MEALKIT_ERROR("Steam lobbies need a window (not headless)"); return false;
    case MatchOptions::Mode::Join: {
        net::Address address;
        const bool resolved = net::startup() && net::resolveAddress(o.joinAddress.c_str(), o.port, address);
        net::cleanup();
        if (!resolved) {
            MEALKIT_ERROR("Could not resolve '%s'", o.joinAddress.c_str());
            return false;
        }
        if (!session.join(address)) {
            MEALKIT_ERROR("Could not open a UDP socket");
            return false;
        }
        return true;
    }
#else
    case MatchOptions::Mode::Host:
    case MatchOptions::Mode::Join:
    case MatchOptions::Mode::SteamHost:
    case MatchOptions::Mode::SteamJoin: MEALKIT_ERROR("This build has no multiplayer (engine module net is off)"); return false;
#endif
    }
    return false;
}

namespace {

void printStateValues(const reflect::TypeInfo& type, const void* data, const std::string& prefix) {
    for (const reflect::FieldInfo& f : type.fields) {
        const reflect::ValueInfo& v = *f.value;
        const void* at = static_cast<const u8*>(data) + f.offset;
        const std::string path = prefix + f.name;
        if (v.kind == reflect::Kind::Struct && v.type) {
            printStateValues(*v.type, at, path + ".");
        } else if (v.kind == reflect::Kind::Array && v.element && v.element->kind == reflect::Kind::Struct && v.element->type) {
            for (u32 i = 0; i < v.count; ++i) printStateValues(*v.element->type, static_cast<const u8*>(at) + i * v.element->size, path + "[].");
        } else if (v.enumNames.empty() && (v.kind == reflect::Kind::Bool || v.kind == reflect::Kind::Int || v.kind == reflect::Kind::UInt ||
                                           v.kind == reflect::Kind::Float)) {
            const std::string text = v.kind == reflect::Kind::Bool ? (*static_cast<const bool*>(at) ? "1" : "0") : reflect::formatScalar(v, at);
            std::printf("STATE %s %s\n", path.c_str(), text.c_str());
        }
    }
}

} // namespace

void printFinalState(const reflect::TypeInfo& type, const void* state) { printStateValues(type, state, ""); }

namespace {

std::string scalarText(const reflect::ValueInfo& v, const void* at) {
    return v.kind == reflect::Kind::Bool ? (*static_cast<const bool*>(at) ? "1" : "0") : reflect::formatScalar(v, at);
}

void traceValues(std::FILE* file, const reflect::TypeInfo& type, const void* data, const std::string& prefix) {
    for (const reflect::FieldInfo& f : type.fields) {
        const reflect::ValueInfo& v = *f.value;
        const void* at = static_cast<const u8*>(data) + f.offset;
        const std::string path = prefix + f.name;
        if (v.kind == reflect::Kind::Struct && v.type) {
            traceValues(file, *v.type, at, path + ".");
        } else if (v.kind == reflect::Kind::Array && v.element && v.element->kind == reflect::Kind::Struct && v.element->type) {
            for (u32 i = 0; i < v.count; ++i)
                traceValues(file, *v.element->type, static_cast<const u8*>(at) + i * v.element->size, path + "[" + std::to_string(i) + "].");
        } else if (v.kind == reflect::Kind::Array && v.element) {
            for (u32 i = 0; i < v.count; ++i)
                if (const std::string text = scalarText(*v.element, static_cast<const u8*>(at) + i * v.element->size); !text.empty())
                    std::fprintf(file, "%s[%u] %s\n", path.c_str(), i, text.c_str());
        } else if (v.kind == reflect::Kind::Container && v.ops) { // Pool, ComponentStore: the live slots, by label when the container has one
            for (u32 slot = 0; slot < v.ops->capacity(at); ++slot) {
                if (!v.ops->live(at, slot)) continue;
                const reflect::ValueInfo* item = v.ops->element ? v.ops->element(at, slot) : v.element;
                if (!item || item->kind != reflect::Kind::Struct || !item->type) continue;
                const std::string label = v.ops->label ? v.ops->label(at, slot) : std::to_string(slot);
                traceValues(file, *item->type, v.ops->item(at, slot), path + "[" + label + "].");
            }
        } else if (const std::string text = scalarText(v, at); !text.empty()) { // positions, ids and colors too
            std::fprintf(file, "%s %s\n", path.c_str(), text.c_str());
        }
    }
}

} // namespace

std::FILE* openStateTrace(const std::string& path) {
    std::FILE* file = std::fopen(path.c_str(), "wb");
    if (!file) MEALKIT_ERROR("Cannot write state trace %s", path.c_str());
    return file;
}

void writeStateTrace(std::FILE* file, u32 tick, const reflect::TypeInfo& type, const void* state) {
    std::fprintf(file, "T %u\n", tick);
    traceValues(file, type, state, "");
}

void printQuery(u32 tick, u64 hash, bool desynced, const reflect::TypeInfo& stateType, const void* state, const reflect::TypeInfo& tuningType,
                const void* tuning, const std::vector<std::string>& paths) {
    char head[96];
    std::snprintf(head, sizeof head, "{\"tick\":%u,\"hash\":\"%016llx\",\"desync\":%s,", tick, static_cast<unsigned long long>(hash), desynced ? "true" : "false");
    std::printf("QUERY %s\"state\":%s,\"tuning\":%s}\n", head, devFieldsJson(stateType, state, paths).c_str(), devFieldsJson(tuningType, tuning, paths).c_str());
    std::fflush(stdout);
}

void printFinal(u32 tick, u64 hash, bool desynced) {
    std::printf("FINAL tick=%u hash=%016llx desync=%d\n", tick, static_cast<unsigned long long>(hash), desynced ? 1 : 0);
    std::fflush(stdout);
}

} // namespace mealkit::game
