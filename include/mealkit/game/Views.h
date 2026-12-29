#pragma once

#include "mealkit/game/GameInstance.h"
#include "mealkit/platform/Gamepad.h"
#include "mealkit/render/DrawList.h"
#include "mealkit/render/Renderer.h"

#include <functional>
#include <vector>

// Several players on one PC (docs/CODING_MODEL.md "Several players on one PC"): the views of a frame and who plays with which gamepad.
// How many players there are is the session's (MatchService::setLocalPlayers), how many views a match has is the game's (GameInstance::viewCount).
namespace mealkit::game {

class Frontend;

static_assert(kMaxLocalPlayers <= render::kMaxViews);

// The view's part of `whole`: 1 all of it, 2 left and right halves, 3 and 4 quarters (with 3 the last one stays empty), a thin gap in between
render::Viewport splitArea(const render::Viewport& whole, u32 view, u32 count);

// Which gamepad each local player has: a slot, or -1. The first player has keyboard and mouse, so the others get gamepads first (the first player's
// too, if there is no other) and the first player only one that is left. Who has one keeps it while it stays connected. `pads` starts as all -1
void assignPads(const bool (&connected)[Gamepads::kSlots], u32 players, i32 (&pads)[kMaxLocalPlayers]);

// The views of one frame. The shipping exe and editor play build them in the same way:
//   views.build(*game, ctx, front, time, [&](render::FrameParams& frame, render::DrawList& list) { effects, decals ... });
//   if (views.draw(renderer)) { front.renderUi(renderer); ... renderer.endFrame(); }
class FrameViews {
public:
    // Asks the game for every view: ctx.view and ctx.viewport say which. finish: what the engine adds to a view before Frontend::afterBuildFrame
    using Finish = std::function<void(render::FrameParams& frame, render::DrawList& list)>;
    void build(GameInstance& game, GameContext& ctx, Frontend& front, f64 now, const Finish& finish);
    // One view that isn't a match's (the editor's scene): clear() empties and hands it out
    void clear();

    u32 count() const { return m_count; }
    render::FrameParams& frame(u32 view = 0) { return m_views[view].frame; }
    render::DrawList& list(u32 view = 0) { return m_views[view].list; }
    // beginFrame, every view, and the frame stays open for UI and endFrame. False: no frame now (minimized)
    bool draw(render::Renderer& renderer);

private:
    struct View {
        render::FrameParams frame;
        render::DrawList list;
        // With several views the game fills the same memory for each: what its FrameParams pointed at
        std::vector<render::ReflectionProbe> probes;
        std::vector<render::Ripple> ripples;
        std::vector<render::WaterArea> waterAreas;
    };
    View m_views[kMaxLocalPlayers];
    u32 m_count = 1;
};

} // namespace mealkit::game
