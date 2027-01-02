#pragma once

#include "mealkit/core/Types.h"

#include <string>

// Rounds of a headless run (docs/ROADMAP.md "Designer feedback loop"): how long each one was and who won it, for the balance runs.
// A game reports them with one optional function in app/Headless.cpp, read after every tick and outside the simulation:
//   static void round(const World& world, mealkit::game::RoundInfo& out);
// With --final-state an offline run then prints one line per finished round:
//   ROUND <n> ticks <length> winner <side, or - for nobody>[ slots <bits of the winning players>]
namespace mealkit::game {

inline constexpr u32 kNoWinner = 0xFFFFFFFFu; // the same value as matchflow's kNoSide

struct RoundInfo {
    u32 round = 0;           // the first is 1
    bool playing = false;    // a round is running
    u32 winner = kNoWinner;  // of the last finished round: a team, or a player slot without teams
    u32 winners = 0;         // games with teams: the player slots that won it, one bit each (0 = the slot `winner`)
};

class RoundLog {
public:
    // The line of the round that finished on this tick, empty if none did
    std::string afterTick(u32 tick, const RoundInfo& now) {
        std::string line;
        if (m_playing && (!now.playing || now.round != m_round))
            line = "ROUND " + std::to_string(m_round) + " ticks " + std::to_string(tick - m_start) + " winner " +
                   (now.winner == kNoWinner ? std::string("-") : std::to_string(now.winner)) +
                   (now.winners && now.winner != kNoWinner ? " slots " + std::to_string(now.winners) : std::string());
        if (now.playing && (!m_playing || now.round != m_round)) m_start = tick;
        m_playing = now.playing;
        m_round = now.round;
        return line;
    }

private:
    bool m_playing = false;
    u32 m_round = 0, m_start = 0;
};

} // namespace mealkit::game
