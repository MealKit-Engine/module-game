# module-game

> **Beta.** MealKit is in beta: interfaces may still change between minor versions.

MealKit engine module `game` (`module.txt`, `type engine`). The engine repository vendors a locked copy in `modules/<name>/` (`modules.lock`, `tools\module.ps1 engine`); a game adds it to its own `modules/` with the engine's `tools\module.ps1 add <name>[@version]`.

Working on it: clone it into the workspace as `module-<name>` (beside `MealKit` or in the workspace `modules/` folder) and build the engine with `tools\module.ps1 engine local on <name>`, then tag a version and `tools\module.ps1 engine bump`. MIT license.

Balance runs (`<game>_headless --seed N --bots M --vary --final-state`) print rounds, events by kind, what each player started with and the state's numbers; MkQA `--balance` and the editor's Balance page add them up.
