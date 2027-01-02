#include "mealkit/game/Views.h"

#include "mealkit/game/Frontend.h"

#include <algorithm>
#include <cmath>

namespace mealkit::game {
namespace {

constexpr f32 kViewGap = 2.0f; // const-ok: pixels between two views

template <class T>
void keep(std::vector<T>& own, const T*& data, u32 count) {
    own.assign(data, data + count);
    data = own.data();
}

} // namespace

render::Viewport splitArea(const render::Viewport& whole, u32 view, u32 count) {
    if (count <= 1) return whole;
    const u32 column = view % 2, row = view / 2;
    // Whole pixels, so neighbours meet at the same edge
    const f32 left = std::floor((whole.width - kViewGap) * 0.5f), top = count > 2 ? std::floor((whole.height - kViewGap) * 0.5f) : whole.height;
    render::Viewport part = whole;
    part.x = whole.x + (column ? left + kViewGap : 0.0f);
    part.width = std::max(1.0f, column ? whole.width - left - kViewGap : left);
    part.y = whole.y + (row ? top + kViewGap : 0.0f);
    part.height = std::max(1.0f, row ? whole.height - top - kViewGap : top);
    return part;
}

void assignPads(const bool (&connected)[Gamepads::kSlots], u32 players, i32 (&pads)[kMaxLocalPlayers]) {
    players = std::clamp(players, 1u, kMaxLocalPlayers);
    bool used[Gamepads::kSlots] = {};
    for (u32 p = 0; p < kMaxLocalPlayers; ++p) {
        if (p >= players || pads[p] < 0 || !connected[pads[p]] || used[pads[p]]) pads[p] = -1;
        else used[pads[p]] = true;
    }
    const auto unused = [&]() -> i32 {
        for (u32 s = 0; s < Gamepads::kSlots; ++s)
            if (connected[s] && !used[s]) return static_cast<i32>(s);
        return -1;
    };
    for (u32 n = 1; n <= players; ++n) { // 1, 2, 3, then the first player
        const u32 p = n % players;
        if (pads[p] >= 0) continue;
        pads[p] = unused();
        if (pads[p] < 0 && p > 0) std::swap(pads[p], pads[0]);
        if (pads[p] >= 0) used[pads[p]] = true;
    }
}

void FrameViews::clear() {
    m_count = 1;
    m_views[0].frame = {};
    m_views[0].list.clear();
}

void FrameViews::build(GameInstance& game, GameContext& ctx, Frontend& front, f64 now, const Finish& finish) {
    const render::Viewport whole = ctx.viewport;
    // The photo camera has the window to itself
    m_count = front.photo().active() ? 1u : std::clamp(game.viewCount(ctx), 1u, kMaxLocalPlayers);
    ctx.viewCount = m_count;
    for (u32 i = 0; i < m_count; ++i) {
        View& v = m_views[i];
        v.frame = {};
        v.list.clear();
        ctx.view = i;
        ctx.viewport = m_count > 1 ? game.viewArea(ctx, whole, i) : whole;
        front.ui().setTagView(i);
        game.buildFrame(ctx, now, v.frame, v.list);
        if (m_count > 1) {
            v.frame.viewport = ctx.viewport;
            keep(v.probes, v.frame.probes, v.frame.probeCount);
            keep(v.ripples, v.frame.ripples, v.frame.rippleCount);
            keep(v.waterAreas, v.frame.waterAreas, v.frame.waterAreaCount);
        }
        if (i == 0) front.playStage(v.frame, ctx.scene); // every view plays the same cutscene
        front.photo().apply(v.frame);
        if (finish) finish(v.frame, v.list);
        front.afterBuildFrame(v.frame, i, m_count);
    }
    ctx.view = 0;
    ctx.viewport = whole;
    front.ui().setTagView(0);
}

bool FrameViews::draw(render::Renderer& renderer) {
    if (!renderer.beginFrame(m_views[0].frame)) return false;
    m_views[0].list.submit(renderer);
    for (u32 i = 1; i < m_count && renderer.nextView(m_views[i].frame); ++i) m_views[i].list.submit(renderer);
    return true;
}

} // namespace mealkit::game
