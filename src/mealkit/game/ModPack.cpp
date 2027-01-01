// Mod pack maker (ModPack.h).
#include "mealkit/game/ModPack.h"

#include "mealkit/asset/MaterialInstance.h"
#include "mealkit/core/Log.h"
#include "mealkit/game/GameData.h"
#include "mealkit/platform/Pack.h"
#include "mealkit/platform/Paths.h"
#include "mealkit/render/SurfaceParams.h"

#if MEALKIT_HAS_NET
#include "mealkit/online/Online.h"
#include "mealkit/online/Workshop.h"
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <map>
#include <set>
#include <thread>

namespace mealkit::game {
namespace {

bool endsWith(const std::string& s, const char* suffix) {
    const std::string x(suffix);
    return s.size() >= x.size() && s.compare(s.size() - x.size(), x.size(), suffix) == 0;
}

// Files under a folder, at any depth, as prefix + relative path with '/'. Editor leftovers are skipped
void walk(const std::string& dir, const std::string& prefix, std::vector<std::string>& out) {
    for (const std::string& f : listFiles(dir)) {
        if (f == ".gitkeep" || f == ".DS_Store" || f == "Thumbs.db" || endsWith(f, ".autosave") || endsWith(f, ".tmp")) continue;
        out.push_back(prefix + f);
    }
    for (const std::string& d : listDirectories(dir))
        if (!d.empty() && d[0] != '.') walk(dir + "/" + d, prefix + d + "/", out);
}

// The cook step turns these into .mkmodel/.mkcam/.mkenv and shipping builds read only those
bool needsCook(const std::string& path) {
    for (const char* ext : {".glb", ".gltf", ".vrm", ".hdr"})
        if (endsWith(path, ext)) return true;
    return false;
}

} // namespace

// Files the simulation reads (they join the content hash): scenes, tuning, tables, dialogue, Luau rules, game.compose, a source module's own files
bool readBySimulation(const std::string& path) {
    for (const char* ext : {".scene", ".tuning", ".table", ".dialogue", ".compose", ".navmesh", ".mkmodel", ".luau"}) // a model's collision is part of the content hash
        if (endsWith(path, ext)) return true;
    if (path.find("/dialogue/") != std::string::npos) return true;
    for (const std::string& m : moduleKindFolders())
        if (path.compare(0, m.size() + 8, "assets/" + m + "/") == 0) return true;
    return false;
}

bool makeModPack(const std::string& folderIn, const std::string& outPack, ModPackReport& report, std::string& error) {
    report = ModPackReport{};
    std::string folder = folderIn;
    std::replace(folder.begin(), folder.end(), '\\', '/');
    while (folder.size() > 1 && folder.back() == '/') folder.pop_back();
    if (!directoryExists(folder)) return error = folder + " is not a folder", false;
    if (!directoryExists(folder + "/assets")) return error = folder + " has no assets/ folder (a mod's files go under assets/, like the game's)", false;

    std::vector<std::string> files;
    walk(folder, "", files);
    std::sort(files.begin(), files.end());
    PackWriter pack;
    for (const std::string& rel : files) {
        if (rel == "mod.info") continue;
        if (rel.compare(0, 7, "assets/") != 0)
            return error = rel + ": a mod can only carry files under assets/ (mod.info is the one exception)", false;
        if (needsCook(rel)) { // the cooked siblings (mealkit_modcook) go in, the source stays out
            const bool env = endsWith(rel, ".hdr");
            const auto has = [&](const char* suffix) { return std::binary_search(files.begin(), files.end(), rel + suffix); };
            if (!(env ? has(".mkenv") : has(".mkmodel") || has(".mkcam")))
                return error = rel + ": models, cameras and HDR images are converted when the game is cooked, and a shipping game can't read them as they are. "
                               "Run mealkit_modcook " + folder + " first: it writes the converted files beside them", false;
            const std::string first = rel + (env ? ".mkenv" : has(".mkmodel") ? ".mkmodel" : ".mkcam");
            if (fileWriteTime(folder + "/" + first) < fileWriteTime(folder + "/" + rel))
                return error = rel + " is newer than " + first + ": run mealkit_modcook " + folder + " again", false;
            continue;
        }
        std::string bytes;
        if (!readTextFile(folder + "/" + rel, bytes)) return error = "cannot read " + folder + "/" + rel, false;
        if (asset::MaterialInstance m; endsWith(rel, ".material") && asset::parseMaterialInstance(bytes, m, error))
            for (const asset::MaterialPicture& p : asset::kMaterialPictures) {
                const auto& own = m.*p.path;
                if (!own || own->empty()) continue;
                const std::string picture = folder + "/assets/" + *own, cooked = folder + "/assets/" + render::cookedTexturePath(*own, p.usage);
                if (fileExists(picture) && (!fileExists(cooked) || fileWriteTime(cooked) < fileWriteTime(picture)))
                    return error = rel + ": its picture " + *own + " isn't converted yet. Run mealkit_modcook " + folder + " first", false;
            }
        error.clear();
        pack.add(rel, bytes);
        ++report.files;
        if (readBySimulation(rel)) report.simFiles.push_back(rel);
        if (rel.compare(0, 15, "assets/scripts/") == 0 && endsWith(rel, ".wasm")) report.scripts.push_back(rel.substr(15));
    }
    if (report.files == 0) return error = folder + "/assets has no files", false;

    std::string leaf = folder.substr(folder.find_last_of('/') == std::string::npos ? 0 : folder.find_last_of('/') + 1);
    if (leaf.empty() || leaf == "." || leaf == "..") leaf = "mod";
    PackManifest manifest;
    const std::string infoFile = folder + "/mod.info";
    if (!readManifestFile(infoFile, leaf, manifest, error)) return false;
    if (!validPackId(manifest.id)) // the folder name when mod.info has no id
        return error = "the id \"" + manifest.id + "\" is not valid (1-48 letters, digits, _ . -): give one in mod.info", false;
    report.id = manifest.id;
    report.version = manifest.version;
    report.pack = outPack.empty() ? manifest.id + ".pak" : outPack;
    if (!pack.write(report.pack, error)) return false;
    std::string info = "# written by --make-mod\nid = " + manifest.id + "\n"; // the manifest as it was read, so the id is always there
    if (!manifest.version.empty()) info += "version = " + manifest.version + "\n";
    if (!manifest.title.empty()) info += "title = " + manifest.title + "\n";
    if (manifest.order != 0) info += "order = " + std::to_string(manifest.order) + "\n";
    if (!manifest.needsEngine.empty()) info += "requires = " + manifest.needsEngine + "\n";
    if (!manifest.needs.empty()) {
        std::string list;
        for (const PackNeed& n : manifest.needs) list += (list.empty() ? "" : ", ") + n.id + (n.minVersion.empty() ? "" : " >= " + n.minVersion);
        info += "needs = " + list + "\n";
    }
    if (!report.scripts.empty()) { // informational (readers ignore keys they don't know): lets the Manager say "script" without opening the pack
        std::string list;
        for (const std::string& name : report.scripts) list += (list.empty() ? "" : ", ") + name;
        info += "scripts = " + list + "\n";
    }
    if (!writeTextFile(report.pack + ".info", info)) return error = "cannot write " + report.pack + ".info", false;
    return true;
}

int runMakeMod(const std::string& folder, const std::string& outPack) {
    ModPackReport r;
    std::string error;
    if (!makeModPack(folder, outPack, r, error)) {
        MEALKIT_ERROR("Mod: %s", error.c_str());
        return 1;
    }
    MEALKIT_INFO("Mod: %zu file(s) -> %s (id %s%s%s), manifest %s.info", r.files, r.pack.c_str(), r.id.c_str(), r.version.empty() ? "" : " ", r.version.c_str(), r.pack.c_str());
    if (r.simFiles.empty()) {
        MEALKIT_INFO("Mod: view-only (nothing the simulation reads): players in one match can have different mods");
    } else {
        MEALKIT_WARN("Mod: %zu file(s) are read by the simulation - everyone in a match needs this pack:", r.simFiles.size());
        for (const std::string& f : r.simFiles) MEALKIT_WARN("Mod:   %s", f.c_str());
    }
    return 0;
}

namespace {
size_t g_gamePacks = 0;
} // namespace

ModPlan planMods(const std::vector<ModCandidate>& candidates, const std::vector<PackManifest>& mounted, const std::vector<std::string>& disabled) {
    ModPlan plan;
    std::map<std::string, std::string> available;       // id -> version of what is mounted or still a candidate
    std::map<std::string, std::string> rejectedReason;  // id -> why it was rejected
    std::vector<bool> out(candidates.size(), false);
    for (const PackManifest& m : mounted) available.emplace(m.id, m.version);
    for (const ModCandidate& c : candidates) available.emplace(c.manifest.id, c.manifest.version);
    const auto isDisabled = [&](const std::string& id) { return std::find(disabled.begin(), disabled.end(), id) != disabled.end(); };
    for (bool changed = true; changed;) {
        changed = false;
        for (size_t i = 0; i < candidates.size(); ++i) {
            if (out[i]) continue;
            const PackManifest& m = candidates[i].manifest;
            std::string why;
            for (const PackNeed& n : m.needs) {
                const auto it = available.find(n.id);
                if (it == available.end()) {
                    if (rejectedReason.count(n.id)) why = "needs " + n.id + ", which was skipped";
                    else if (isDisabled(n.id)) why = "needs " + n.id + ", which is switched off";
                    else why = "needs the mod " + n.id + ", which isn't installed";
                } else if (!n.minVersion.empty() && (it->second.empty() || !engineAtLeast(it->second, n.minVersion))) {
                    why = "needs " + n.id + " " + n.minVersion + " or newer (" + (it->second.empty() ? std::string("this one has no version") : "installed: " + it->second) + ")";
                }
                if (!why.empty()) break;
            }
            if (why.empty()) continue;
            out[i] = true;
            rejectedReason[m.id] = why;
            const auto own = available.find(m.id);
            if (own != available.end() && own->second == m.version) available.erase(own);
            plan.rejected.push_back({candidates[i], why});
            changed = true;
        }
    }
    std::set<std::string> placed;
    for (const PackManifest& m : mounted) placed.insert(m.id);
    for (size_t left = 0;;) {
        left = 0;
        size_t next = candidates.size();
        for (size_t i = 0; i < candidates.size(); ++i) {
            if (out[i]) continue;
            ++left;
            if (next != candidates.size()) continue;
            bool ready = true;
            for (const PackNeed& n : candidates[i].manifest.needs) ready = ready && placed.count(n.id);
            if (ready) next = i;
        }
        if (left == 0) break;
        if (next == candidates.size()) { // what is left needs each other
            std::string names;
            for (size_t i = 0; i < candidates.size(); ++i)
                if (!out[i]) names += (names.empty() ? "" : ", ") + candidates[i].manifest.id;
            for (size_t i = 0; i < candidates.size(); ++i)
                if (!out[i]) {
                    out[i] = true;
                    plan.rejected.push_back({candidates[i], "needs itself through a circle of mods (" + names + ")"});
                }
            break;
        }
        out[next] = true;
        placed.insert(candidates[next].manifest.id);
        plan.order.push_back(candidates[next]);
    }
    return plan;
}

int runNewMod(const std::string& name) {
    if (!validPackId(name)) {
        MEALKIT_ERROR("Mod: \"%s\" is not a valid mod name (1-48 letters, digits, _ . -)", name.c_str());
        return 1;
    }
    if (directoryExists(name) || fileExists(name)) {
        MEALKIT_ERROR("Mod: %s already exists", name.c_str());
        return 1;
    }
    if (!createDirectories(name + "/assets")) {
        MEALKIT_ERROR("Mod: cannot create %s/assets", name.c_str());
        return 1;
    }
    const std::string info =
        "# Mod manifest (docs/MODDING.md). Every key is optional; '#' starts a comment.\n"
        "id = " + name + "\n"
        "version = 0.1\n"
        "title = " + name + "\n"
        "# Mods load from the lowest order to the highest; the later one wins when two replace one file\n"
        "order = 0\n"
        "# The engine version the mod needs, like 0.9\n"
        "#requires = 0.9\n"
        "# Other mods this one is built on: they load first, and this one is skipped without them. \"id\" or \"id >= 1.2\"\n"
        "#needs = base-mod, ui-pack >= 1.2\n";
    if (!writeTextFile(name + "/mod.info", info)) {
        MEALKIT_ERROR("Mod: cannot write %s/mod.info", name.c_str());
        return 1;
    }
    MEALKIT_INFO("Mod: wrote %s/mod.info and %s/assets/. Put files under assets/ with the same paths as the game's (`--list-moddable` lists them), then `--make-mod %s`", name.c_str(), name.c_str(), name.c_str());
    return 0;
}

std::vector<ModStatus>& modStatuses() {
    static std::vector<ModStatus> list;
    return list;
}

std::vector<std::string> readDisabledMods(const std::string& modsFolder) {
    std::vector<std::string> ids;
    std::string text;
    if (!readTextFile(modsFolder + "/disabled.txt", text)) return ids;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(pos, end - pos);
        pos = end + 1;
        const size_t hash = line.find('#');
        if (hash != std::string::npos) line.erase(hash);
        const size_t a = line.find_first_not_of(" \t\r"), b = line.find_last_not_of(" \t\r");
        if (a != std::string::npos) ids.push_back(line.substr(a, b - a + 1));
    }
    return ids;
}

void describeMods(size_t gamePacks) {
    g_gamePacks = gamePacks;
    const std::vector<std::vector<std::string>> entries = mountedPackEntries();
    std::map<std::string, std::string> modProvider; // path -> id of the last mod that has it
    std::set<std::string> gameFiles;
    for (size_t i = 0; i < gamePacks && i < entries.size(); ++i) gameFiles.insert(entries[i].begin(), entries[i].end());
    size_t k = gamePacks;
    for (ModStatus& m : modStatuses()) {
        if (!m.mounted) continue;
        if (k >= entries.size()) break;
        m.files = entries[k].size();
        for (const std::string& path : entries[k]) {
            if (readBySimulation(path)) m.simFiles.push_back(path);
            if (path.compare(0, 15, "assets/scripts/") == 0 && endsWith(path, ".wasm")) m.scripts.push_back(path);
            const auto it = modProvider.find(path);
            if (it != modProvider.end()) m.conflicts.push_back(path + " (" + it->second + ")");
            else if (gameFiles.count(path)) m.replaces.push_back(path);
            modProvider[path] = m.id;
        }
        if (!m.conflicts.empty())
            MEALKIT_WARN("Mod %s replaces %zu file(s) that an earlier mod also has (e.g. %s): %s wins", m.id.c_str(), m.conflicts.size(), m.conflicts[0].c_str(), m.id.c_str());
        ++k;
    }
}

bool extractAssets(const std::string& specIn, const std::string& outFolderIn, ExtractReport& report, std::string& error) {
    report = ExtractReport{};
    if (!packsMounted() || g_gamePacks == 0) return error = "this build has no game pack: its assets are already loose files in the project's assets/ folder", false;
    std::string spec = specIn, out = outFolderIn.empty() ? std::string("extracted") : outFolderIn;
    std::replace(spec.begin(), spec.end(), '\\', '/');
    std::replace(out.begin(), out.end(), '\\', '/');
    while (out.size() > 1 && out.back() == '/') out.pop_back();
    while (spec.compare(0, 2, "./") == 0) spec.erase(0, 2);
    while (!spec.empty() && spec.back() == '/') spec.pop_back();
    if (spec.empty()) return error = "give a file, a folder under assets/ or \"all\"", false;
    if (spec.find("..") != std::string::npos || spec[0] == '/' || spec.find(':') != std::string::npos) return error = "\"" + specIn + "\" is not a path under assets/", false;
    if (spec != "all" && spec.compare(0, 7, "assets/") != 0 && spec != "assets") spec = "assets/" + spec;
    const std::vector<std::vector<std::string>> entries = mountedPackEntries();
    std::set<std::string> paths;
    for (size_t i = 0; i < g_gamePacks && i < entries.size(); ++i)
        for (const std::string& p : entries[i])
            if (p.compare(0, 7, "assets/") == 0 && (spec == "all" || spec == "assets" || p == spec || p.compare(0, spec.size() + 1, spec + "/") == 0)) paths.insert(p);
    if (paths.empty()) return error = "no file of the game matches \"" + specIn + "\" (--list-moddable lists them)", false;
    for (const std::string& path : paths) {
        const std::string target = out + "/" + path;
        if (fileExists(target)) {
            ++report.skipped;
            continue;
        }
        std::string bytes;
        if (!readTextFile(packRoot() + "/" + path, bytes)) return error = "cannot read " + path + " from the pack", false;
        const size_t slash = target.find_last_of('/');
        if (!createDirectories(target.substr(0, slash)) || !writeTextFile(target, bytes)) return error = "cannot write " + target, false;
        ++report.written;
    }
    return true;
}

int runExtractAsset(const std::string& spec, const std::string& outFolder) {
    ExtractReport r;
    std::string error;
    if (!extractAssets(spec, outFolder, r, error)) {
        MEALKIT_ERROR("Extract: %s", error.c_str());
        return 1;
    }
    MEALKIT_INFO("Extract: %zu file(s) written to %s", r.written, outFolder.empty() ? "extracted" : outFolder.c_str());
    if (r.skipped) MEALKIT_INFO("Extract: %zu file(s) already there were kept", r.skipped);
    return 0;
}

int runPublishMod(const PublishModOptions& o) {
#if MEALKIT_HAS_NET
    PackManifest manifest;
    std::string error;
    if (!readPackManifest(o.pack, manifest, error)) {
        MEALKIT_ERROR("Publish: %s", error.c_str());
        return 1;
    }
    if (online::Service::backend() != online::Backend::Steam) {
        MEALKIT_ERROR("Publish: this build has no Steam backend (%s), so it has no Workshop", online::Service::backendName());
        return 1;
    }
    online::Service service;
    if (!service.init()) return 1; // says why
    online::WorkshopPublish what;
    what.updateId = o.workshopId;
    what.packFile = o.pack;
    what.title = manifest.title.empty() ? manifest.id : manifest.title;
    what.previewFile = o.preview;
    what.changeNote = o.note;
    what.visible = o.visible;
    if (!online::workshopPublish(what, error)) {
        MEALKIT_ERROR("Publish: %s", error.c_str());
        return 1;
    }
    MEALKIT_INFO("Publish: uploading %s (%s %s)%s", o.pack.c_str(), manifest.id.c_str(), manifest.version.c_str(),
                 o.workshopId ? " as an update" : " as a new item");
    const online::WorkshopPublishResult& r = online::workshopPublishResult();
    for (int waited = 0; r.state == online::WorkshopPublishState::Working; ++waited) {
        service.update();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (waited % 100 == 99) MEALKIT_INFO("Publish: still uploading...");
    }
    if (r.state != online::WorkshopPublishState::Done) {
        MEALKIT_ERROR("Publish: failed: %s", r.error.c_str());
        return 1;
    }
    std::printf("Workshop item %llu: %s\n", static_cast<unsigned long long>(r.id), r.itemUrl.c_str());
    if (!o.workshopId) std::printf("Keep the id: `--workshop-id %llu` updates this item next time.\n", static_cast<unsigned long long>(r.id));
    if (!o.visible) std::printf("It is private (only you see it). Add --workshop-public to show it to everyone.\n");
    if (r.legalAgreement) std::printf("Accept the Steam Workshop terms on the item page before anyone else can see it.\n");
    return 0;
#else
    (void)o;
    MEALKIT_ERROR("Publish: this build has no online services");
    return 1;
#endif
}

int runListMods(const std::string& modsFolder) {
    std::printf("Mods folder: %s\n", modsFolder.empty() ? "(none: this build has no pack, or modsFolder is off)" : modsFolder.c_str());
    const std::vector<ModStatus>& list = modStatuses();
    if (list.empty()) {
        std::printf("No mods installed.\n");
        return 0;
    }
    for (const ModStatus& m : list) {
        const char* state = m.mounted ? "loaded" : m.disabled ? "disabled" : "skipped";
        std::printf("%-8s %s%s%s%s  order %d%s%s\n", state, m.id.c_str(), m.version.empty() ? "" : " ", m.version.c_str(), m.title.empty() ? "" : (" - " + m.title).c_str(), m.order,
                    m.mounted ? (m.simFiles.empty() ? "  view-only" : "  everyone in a match needs it") : "",
                    m.source == "workshop" ? "  [Workshop]" : "");
        if (!m.reason.empty()) std::printf("         %s\n", m.reason.c_str());
        if (!m.mounted) continue;
        std::printf("         %zu file(s), %zu replace the game's, %zu are read by the simulation\n", m.files, m.replaces.size(), m.simFiles.size());
        if (!m.scripts.empty()) {
            std::printf("         %zu script(s), run on this player's screen only:", m.scripts.size());
            for (const std::string& path : m.scripts) std::printf(" %s", path.c_str() + 15);
            std::printf("\n");
        }
        for (const std::string& c : m.conflicts) std::printf("         conflict: %s\n", c.c_str());
    }
    return 0;
}

int runListModdable() {
    if (!packsMounted() || g_gamePacks == 0) {
        std::printf("This build has no game pack (a dev folder reads its assets from the disk): look in the project's assets/ folder.\n");
        return 0;
    }
    const std::vector<std::vector<std::string>> entries = mountedPackEntries();
    std::set<std::string> paths;
    for (size_t i = 0; i < g_gamePacks && i < entries.size(); ++i)
        for (const std::string& p : entries[i])
            if (p.compare(0, 7, "assets/") == 0) paths.insert(p);
    for (const std::string& p : paths) std::printf("%s%s\n", p.c_str(), readBySimulation(p) ? "  [simulation: everyone in a match needs the pack]" : "");
    std::printf("%zu file(s). A file with the same path in a mod replaces it, as a whole.\n", paths.size());
    return 0;
}

} // namespace mealkit::game
