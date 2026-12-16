#pragma once

#include <string>
#include <vector>

// `<game> --make-mod <folder> [--mod-out <file.pak>]` (docs/DECISIONS.md 2026-12-16 "Making a mod needs only the game"; docs/MODDING.md).
// Packs a mod folder into a mod pack, in every build (no development build needed):
//   <folder>/assets/...   the content, packed under the same paths
//   <folder>/mod.info     optional manifest (platform/Pack.h PackManifest keys: id, version, title, order, requires); the id defaults to the folder name
// Anything else in the folder is refused (a mod only carries assets/, the project file has settings like the relay address). So are
// kinds the cook step converts and shipping builds can't read as they are: glTF models and cameras, HDR environments (cook the game instead).
// Writes <out> (default <id>.pak in the current folder) and <out>.info (mod.info, or just the id). The report names the files that the
// simulation reads: with those, everyone in a match needs the pack; without, it is view-only and peers may differ.
namespace mealkit::game {

struct ModPackReport {
    std::string pack;                   // the pack written
    std::string id, version;
    size_t files = 0;
    std::vector<std::string> simFiles;  // packed paths the simulation reads (scenes, tuning, tables, dialogue, game.compose)
};

// false and a reason (nothing written) if the folder isn't a valid mod
bool makeModPack(const std::string& folder, const std::string& outPack, ModPackReport& report, std::string& error);

// What --make-mod runs: makeModPack and the printed report. Exit code (0 = written)
int runMakeMod(const std::string& folder, const std::string& outPack);

} // namespace mealkit::game
