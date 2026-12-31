#pragma once

#include "mealkit/core/SystemRegistry.h"
#include "mealkit/game/GameData.h"

#include <mkcontract/Write.h>

#include <string>
#include <string_view>
#include <vector>

// <game>_headless --check-files: what only the game's own code can say about its data files. The editor and MkQA check the text of these files;
// whether a tuning line names a field that exists, or a system of game.compose is in the build, takes the game.
// Prints what the tools' --check-files prints (mkcontract/Write.h), so MkQA reads it the same way.
namespace mealkit::game {

// Lines of a .tuning file that say nothing to `type`. A name it doesn't have is a warning (the line is ignored: often a field that was removed), a
// value that doesn't fit is an error.
std::vector<mkcontract::Finding> checkTuningText(const reflect::TypeInfo& type, std::string_view text);

// assets/game.compose against the systems of this build, and assets/tables/flow.table (when the game declares it) against both. One entry for each file
std::vector<mkcontract::CheckedFile> checkComposition(const std::vector<systems::Info>& systems, const reflect::TableList* tables);

// All of it: game.tuning with its presets, and the composition. Exit code: 0 no error, 1 errors or no project folder
int checkDataFiles(const GameTypes& types, const std::vector<systems::Info>& systems);

} // namespace mealkit::game
