#include "mealkit/game/GameData.h"

#include "mealkit/asset/ModelCache.h"
#include "mealkit/asset/RootMotion.h"
#include "mealkit/asset/SceneNavMesh.h"
#include "mealkit/core/Log.h"
#include "mealkit/data/Tables.h"
#include "mealkit/platform/Paths.h"

#include <algorithm>
#include <string_view>

namespace mealkit::game {
namespace {

// Curves the simulation moves characters by, when the game declared the table (MEALKIT_TABLE(asset::RootMotionRow, ...)). 0 = none
u64 hashRootMotions(asset::ModelCache& models, const reflect::TableList* tables) {
    if (!tables) return 0;
    for (const reflect::TableInfo& t : *tables) {
        if (std::string_view(t.rowType->name) != reflect::typeOf<asset::RootMotionRow>().name) continue; // by name: the list may come from the game DLL
        asset::RootMotions motions;
        if (!motions.load(models, t.path)) return 0;
        Hasher h;
        motions.hash(h);
        return h.value;
    }
    return 0;
}

} // namespace

std::string loadTuning(const reflect::TypeInfo& type, void* data, const std::string& path) {
    const std::string file = path.empty() ? findAsset(kDefaultTuningAsset) : path;
    if (file.empty() || !fileExists(file)) {
        MEALKIT_WARN("Tuning file %s not found - using the defaults in %s",
                     path.empty() ? kDefaultTuningAsset : path.c_str(), type.name);
        return {};
    }
    std::string error;
    if (!reflect::loadTextFile(type, data, file, text::kTuning, &error)) {
        MEALKIT_ERROR("Cannot read tuning %s: %s", file.c_str(), error.c_str());
        return {};
    }
    return file;
}

void LiveTuning::open(const reflect::TypeInfo& type, const std::string& path) {
    m_value = reflect::Instance(type);
    m_path = path.empty() ? findAsset(kViewTuningAsset) : path;
    if (m_path.empty()) { // not there yet: read when it appears next to game.tuning
        const std::string gameTuning = findAsset(kDefaultTuningAsset);
        if (!gameTuning.empty()) m_path = parentDirectory(gameTuning) + "/view.tuning";
    }
    m_writeTime = 0;
    m_nextCheck = 0.0;
    reload();
}

void LiveTuning::close() {
    m_value = {};
    m_path.clear();
}

void LiveTuning::reload() {
    m_writeTime = m_path.empty() ? 0 : fileWriteTime(m_path);
    if (m_writeTime == 0) return; // no file: defaults as is
    reflect::Instance fresh(*m_value.type()); // read into a fresh value so deleted lines revert to defaults
    std::string error;
    if (!reflect::loadTextFile(*m_value.type(), fresh.data(), m_path, text::kTuning, &error)) {
        MEALKIT_WARN("Cannot read %s: %s", m_path.c_str(), error.c_str());
        return;
    }
    m_value = std::move(fresh);
}

bool LiveTuning::poll(f64 now) {
    if (!m_value.type() || m_path.empty() || now < m_nextCheck) return false;
    m_nextCheck = now + 0.25;
    if (fileWriteTime(m_path) == m_writeTime) return false;
    reload();
    MEALKIT_INFO("Reloaded %s", m_path.c_str());
    return true;
}

bool loadMatchData(const GameTypes& types, const MatchDataOptions& options, asset::ModelCache& models, MatchData& out) {
    out.gameProject = types.projectSettingsType ? reflect::Instance(*types.projectSettingsType) : reflect::Instance();
    if (options.project) {
        out.project = *options.project;
        if (types.projectSettingsType) applyGameSettings(out.project, *types.projectSettingsType, out.gameProject.data());
    } else {
        loadGameProject(out.project, types.projectSettingsType, out.gameProject.data());
    }
    applyTickRate(out.project.settings); // time fields (seconds in tuning/scenes/tables) are read with this tick rate
    asset::ModelKindSettings kinds[asset::kModelKindCount];
    modelKindSettings(out.project.settings, kinds);
    models.setKindSettings(kinds);
    models.setProbeLimit(out.project.settings.probeMaxCount);
    if (options.scene) {
        out.scene = *options.scene;
    } else {
        const std::string scenePath =
            options.scenePath.empty() ? findAsset(startSceneAsset(out.project.settings)) : options.scenePath;
        if (!scenePath.empty()) {
            std::string error;
            if (!scene::load(out.scene, scenePath, &error)) {
                MEALKIT_ERROR("Cannot load scene %s: %s", scenePath.c_str(), error.c_str());
                return false;
            }
            MEALKIT_INFO("Scene: %s (%zu entities)", scenePath.c_str(), out.scene.entities.size());
        } else {
            out.scene = scene::makeDefault();
            if (out.project.settings.scene.empty()) {
                MEALKIT_INFO("No start scene set - using the built-in arena");
            } else {
                MEALKIT_WARN("Start scene '%s' not found (mealkit.project 'scene') - using the built-in arena instead",
                             startSceneAsset(out.project.settings).c_str());
            }
        }
    }
    out.tuning = types.tuningType ? reflect::Instance(*types.tuningType) : reflect::Instance();
    if (types.tuningType) loadTuning(*types.tuningType, out.tuning.data(), options.tuningPath);
    out.contentHash = contentHash(out.scene, models, types.objectTypes, types.tuningType, out.tuning.data(),
                                  {&reflect::typeOf<ProjectSettings>(), &out.project.settings},
                                  {types.projectSettingsType, out.gameProject.data()}, types.tables);
    // Per component (to report which one differs; the combined hash is the one above)
    u64* parts = out.contentParts;
    parts[static_cast<u32>(session::ContentPart::Scene)] = out.scene.contentHash(types.objectTypes) ^ asset::hashSceneNavMesh(out.scene);
    parts[static_cast<u32>(session::ContentPart::Models)] = models.hashModels(out.scene) ^ hashRootMotions(models, types.tables);
    Hasher tuningHash, projectHash, tablesHash;
    if (types.tuningType) reflect::hashStruct(*types.tuningType, out.tuning.data(), tuningHash);
    reflect::hashStruct(reflect::typeOf<ProjectSettings>(), &out.project.settings, projectHash, reflect::kFieldView);
    if (types.projectSettingsType) reflect::hashStruct(*types.projectSettingsType, out.gameProject.data(), projectHash, reflect::kFieldView);
    if (types.tables) data::hashTables(*types.tables, tablesHash);
    parts[static_cast<u32>(session::ContentPart::Tuning)] = tuningHash.value;
    parts[static_cast<u32>(session::ContentPart::Project)] = projectHash.value;
    parts[static_cast<u32>(session::ContentPart::Tables)] = tablesHash.value;
    parts[static_cast<u32>(session::ContentPart::Dialogue)] = hashSimFiles();
    return true;
}

std::vector<std::string> moduleKindFolders() {
    std::vector<std::string> out;
    const std::string modules = findAsset("modules");
    if (modules.empty()) return out;
    for (const std::string& m : listDirectories(modules))
        if (fileExists(modules + "/" + m + "/module.txt") && std::find(std::begin(kKindFolders), std::end(kKindFolders), m) == std::end(kKindFolders)) out.push_back(m);
    std::sort(out.begin(), out.end());
    return out;
}

u64 hashSimFiles() {
    Hasher h;
    std::vector<std::string> kinds(std::begin(kSimFileFolders), std::end(kSimFileFolders));
    for (std::string& m : moduleKindFolders()) kinds.push_back(std::move(m));
    for (const std::string& kind : kinds)
        for (const AssetFile& f : listAssetFiles(kind, nullptr)) {
            if (f.asset.ends_with(".gitkeep")) continue; // keeps an empty kind folder in git: not content
            std::string text;
            readTextFile(f.path, text);
            text.erase(std::remove(text.begin(), text.end(), '\r'), text.end()); // same hash for CRLF and LF checkouts
            h.bytes(f.asset.data(), f.asset.size());
            h.add(static_cast<u64>(text.size()));
            h.bytes(text.data(), text.size());
        }
    // assets/game.compose (module composition): only when there is one, so other projects' hashes don't change
    if (const std::string path = findAssetFile("game.compose"); !path.empty()) {
        std::string text;
        readTextFile(path, text);
        text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
        h.add(static_cast<u64>(text.size()));
        h.bytes(text.data(), text.size());
    }
    return h.value;
}

u64 contentHash(const scene::Scene& scene, asset::ModelCache& models, const scene::TypeList* gameTypes,
                const reflect::TypeInfo* tuningType, const void* tuning, reflect::View project,
                reflect::View gameProject, const reflect::TableList* tables) {
    Hasher h;
    h.add(scene.contentHash(gameTypes));
    h.add(models.hashModels(scene));
    if (tuningType && tuning) reflect::hashStruct(*tuningType, tuning, h);
    if (project.type && project.data) reflect::hashStruct(*project.type, project.data, h, reflect::kFieldView);
    if (gameProject.type && gameProject.data)
        reflect::hashStruct(*gameProject.type, gameProject.data, h, reflect::kFieldView);
    if (tables) data::hashTables(*tables, h);
    h.add(hashSimFiles());
    if (const u64 navMesh = asset::hashSceneNavMesh(scene)) h.add(navMesh); // only when there is one, so other projects' hashes don't change
    if (const u64 motions = hashRootMotions(models, tables)) h.add(motions);
    return h.value;
}

} // namespace mealkit::game
