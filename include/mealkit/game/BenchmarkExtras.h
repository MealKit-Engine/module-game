#pragma once

#include <functional>
#include <string>

namespace mealkit::game {

// Lines that a game or an opt-in module (voice chat) adds to the --benchmark report, in benchmark.txt right after the memory lines. The
// function runs when the report is written and returns whole lines ending in a newline ("voice       per active talker: ..."). Register it
// when the game starts; registering the same name twice replaces the first.
void addBenchmarkSection(const std::string& name, std::function<std::string()> make);

} // namespace mealkit::game
