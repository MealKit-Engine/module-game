// Mod pack maker (ModPack.h).
#include "mealkit/game/ModPack.h"

#include "mealkit/core/Log.h"
#include "mealkit/platform/Pack.h"
#include "mealkit/platform/Paths.h"

#include <algorithm>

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
    for (const char* ext : {".glb", ".gltf", ".hdr"})
        if (endsWith(path, ext)) return true;
    return false;
}

// Files the simulation reads (they join the content hash): scenes, tuning, tables, dialogue, game.compose
bool readBySimulation(const std::string& path) {
    for (const char* ext : {".scene", ".tuning", ".table", ".dialogue", ".compose"})
        if (endsWith(path, ext)) return true;
    return path.find("/dialogue/") != std::string::npos;
}

} // namespace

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
        if (needsCook(rel))
            return error = rel + ": models, cameras and HDR images are converted when the game is cooked, and a shipping game can't read them as they are. "
                                 "This version of --make-mod can't carry them yet", false;
        std::string bytes;
        if (!readTextFile(folder + "/" + rel, bytes)) return error = "cannot read " + folder + "/" + rel, false;
        pack.add(rel, bytes);
        ++report.files;
        if (readBySimulation(rel)) report.simFiles.push_back(rel);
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

} // namespace mealkit::game
