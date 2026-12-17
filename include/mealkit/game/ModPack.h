#pragma once

#include "mealkit/platform/Pack.h"

#include <string>
#include <vector>

// `<game> --make-mod <folder> [--mod-out <file.pak>]` (docs/DECISIONS.md 2026-12-16 "Making a mod needs only the game"; docs/MODDING.md).
// Packs a mod folder into a mod pack, in every build (no development build needed):
//   <folder>/assets/...   the content, packed under the same paths
//   <folder>/mod.info     optional manifest (platform/Pack.h PackManifest keys: id, version, title, order, requires); the id defaults to the folder name
// Anything else in the folder is refused (a mod only carries assets/, the project file has settings like the relay address). glTF models and
// cameras and HDR environments are kinds the cook step converts and shipping builds can't read as they are: run `mealkit_modcook <folder>` first
// (runCookMod below), which writes "<file>.mkmodel", ".mkcam" and ".mkenv" beside them; those are packed and the sources are left out.
// Writes <out> (default <id>.pak in the current folder) and <out>.info (mod.info, or just the id). The report names the files that the
// simulation reads: with those, everyone in a match needs the pack; without, it is view-only and peers may differ.
namespace mealkit::game {

struct ModPackReport {
    std::string pack;                   // the pack written
    std::string id, version;
    size_t files = 0;
    std::vector<std::string> scripts;   // packed assets/scripts/*.wasm (file names; written to the .pak.info "scripts" line for the Manager)
    std::vector<std::string> simFiles;  // packed paths the simulation reads (scenes, tuning, tables, dialogue, game.compose)
};

// false and a reason (nothing written) if the folder isn't a valid mod
bool makeModPack(const std::string& folder, const std::string& outPack, ModPackReport& report, std::string& error);

// What --make-mod runs: makeModPack and the printed report. Exit code (0 = written)
int runMakeMod(const std::string& folder, const std::string& outPack);

// True for packed paths the simulation reads (scenes, tuning, tables, dialogue, game.compose): they join the content hash
bool readBySimulation(const std::string& path);

// Mod dependencies (PackManifest::needs; docs/DECISIONS.md 2026-12-16 "Mod dependencies"). Decides which of the candidate mods mount and in what order:
// a mod mounts only when every id it needs is mounted (a game pack or an earlier mod) at the version it asks for, and after those mods; the rest keep
// the order they came in (manifest order, then id). A mod whose need is missing, too old, switched off or itself skipped is rejected with the reason,
// and so is every mod of a circular need
struct ModCandidate {
    PackManifest manifest;
    std::string file;
};
struct ModRejected {
    ModCandidate mod;
    std::string reason;
};
struct ModPlan {
    std::vector<ModCandidate> order;
    std::vector<ModRejected> rejected;
};
// candidates: in their load order; mounted: the packs mounted already (the game's); disabled: ids switched off (only to word a reason)
ModPlan planMods(const std::vector<ModCandidate>& candidates, const std::vector<PackManifest>& mounted, const std::vector<std::string>& disabled);

// What the mod cook tool (tools/ModCook.cpp, `mealkit_modcook <mod folder>`) runs: cooks the glTF, glb and HDR files under <folder>/assets into their
// ".mkmodel", ".mkcam" and ".mkenv" siblings (asset/Cooked.h), skipping ones that are up to date. Only in development builds (they hold the glTF reader).
// Exit code (0 = all cooked)
int runCookMod(const std::string& folder);

// `<game> --new-mod <name>`: writes <name>/mod.info (every key, with comments) and <name>/assets/ in the current folder. Refuses a name that
// isn't a valid mod id or a folder that exists. Exit code (0 = written)
int runNewMod(const std::string& name);

// What the game did with each pack of the user's mods folder (docs/MODDING.md "Look at what is installed"). mountGamePacks fills it
struct ModStatus {
    std::string file;                   // the .pak
    std::string id, version, title;     // from the manifest (id: the file name when there is none)
    int order = 0;
    bool mounted = false;
    bool disabled = false;              // its id is in mods/disabled.txt
    std::string reason;                 // why it was skipped or disabled
    size_t files = 0;                   // mounted entries
    std::vector<std::string> scripts;   // the assets/scripts/*.wasm among them (view scripts: they run only on this player's screen)
    std::vector<std::string> simFiles;  // the ones the simulation reads: everyone in a match needs this pack
    std::vector<std::string> replaces;  // the game's own files it replaces
    std::vector<std::string> conflicts; // files an earlier mod also has, "<path> (<id>)": this mod wins
    std::string source;                 // where it came from: blank = the user's mods folder, "workshop" = a subscribed Steam Workshop item
    u64 workshopId = 0;                 // source "workshop": the item (a Workshop item that hasn't arrived yet has no file: see `reason`)
};
std::vector<ModStatus>& modStatuses();
// Ids in <modsFolder>/disabled.txt (one per line, '#' starts a comment); empty without the file
std::vector<std::string> readDisabledMods(const std::string& modsFolder);
// After the packs are mounted: fills files, simFiles, replaces and conflicts of each mounted mod, and warns about conflicts. The first
// gamePacks mounted packs are the game's own, the rest are the mounted mods in modStatuses() order
void describeMods(size_t gamePacks);

// `<game> --publish-mod <file.pak> [--workshop-id N] [--workshop-preview <image>] [--workshop-note <text>] [--workshop-public]` (docs/MODDING.md
// "Steam Workshop"): uploads a pack made by --make-mod (and its .pak.info) to the Steam Workshop and exits. Without --workshop-id a new item is made and its
// id printed: keep it, and pass it next time to update the same item. A new item is private (only its author sees it) until --workshop-public.
// Needs the Steam client running and a build with the Steam backend. Exit code (0 = uploaded)
struct PublishModOptions {
    std::string pack;
    u64 workshopId = 0;
    std::string preview, note;
    bool visible = false;
};
int runPublishMod(const PublishModOptions& options);

// `<game> --list-mods`: the mods folder as modStatuses() describes it. Exit code 0
int runListMods(const std::string& modsFolder);
// `<game> --extract-asset <path|folder|all> [--extract-to <folder>]`: writes the game's own files under assets/ out of its pack, the game's version (mods
// are not mounted), under <folder>/assets/... (default ./extracted), so the folder can be edited and made into a mod with --make-mod. spec: "all", a
// folder ("assets/ui" or "ui") or one file; a file already in <folder> is kept and counted as skipped. Needs a game pack. false and a reason if
// nothing matches or a file can't be written
struct ExtractReport {
    size_t written = 0, skipped = 0;
};
bool extractAssets(const std::string& spec, const std::string& outFolder, ExtractReport& report, std::string& error);
int runExtractAsset(const std::string& spec, const std::string& outFolder);
// `<game> --list-moddable`: the game's own files under assets/ that a mod can replace, simulation files marked. In a dev folder (no pack) says so
int runListModdable();

} // namespace mealkit::game
