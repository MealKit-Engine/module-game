#pragma once

#include "mealkit/core/Types.h"
#include "mealkit/game/WordFilter.h"

#include <functional>
#include <string>
#include <vector>

namespace mealkit::session {
class Session;
struct ChatMessage;
struct LobbyMember;
} // namespace mealkit::session

// Keeping a room a decent place, for this player: bad words are hidden (WordFilter), people can be blocked, and reported (manual, "Players who
// misbehave"). GameContext::moderation; view side, nothing of it reaches the simulation or the other players.
//   line.text = ctx.moderation.text(message.text);             chat and names somebody else wrote, before they are shown
//   if (ctx.moderation.blocked(message)) continue;             chat of a blocked player
//   m_voice.setBlockedPlayers(ctx.moderation.blockedMask(ctx.session));   voice of blocked players
// People are known by session::LobbyMember::person: a block lasts after a restart, a new name and in other rooms. Everyone on one PC is one person.
namespace mealkit::game {

class MatchService;

enum class ReportReason : u8 { Harassment, Cheating, Name, Spam, Other, Count }; // as online::ReportReason

struct PlayerReport {
    u64 person = 0;       // who (session::LobbyMember::person)
    bool online = false;  // person is the platform's user id
    std::string name;     // as they are called, not filtered
    ReportReason reason = ReportReason::Other;
    std::vector<std::string> chat; // their last lines, oldest first
    std::string gameVersion;
};
std::string reportText(const PlayerReport& report); // a few readable lines

enum class ReportResult : u8 {
    None,  // no such player, or it is me
    Again, // already reported in this run: nothing was sent
    Saved, // written to reports/ in the user folder: the game's makers get it when the player sends it
    Sent,  // to the platform, or taken by the game's own function (setReportTo)
};

class Moderation {
public:
    // Reads the word lists and, from userFolder, who is blocked ("" = kept for this run only)
    void init(const std::string& userFolder);

    void setFilter(bool on) { m_filter = on; } // the player's setting gameplay.chatFilter
    bool filters() const { return m_filter && !m_words.empty(); }
    std::string text(const std::string& written) const { return filters() ? m_words.clean(written) : written; }
    WordFilter& words() { return m_words; }

    bool blocked(const session::LobbyMember& member) const;
    bool blocked(const session::ChatMessage& message) const;
    u32 blockedMask(const session::Session& session) const; // bit = player index
    // Blocks or unblocks a player of this room and everyone on their PC. False: no such player, or it is me
    bool setBlocked(const session::Session& session, u32 player, bool on);
    struct Blocked {
        u64 person = 0;   // 0: known only by the name
        std::string name; // when they were blocked
    };
    const std::vector<Blocked>& blockedPeople() const { return m_blocked; }
    void unblock(size_t index);

    // To the platform when it takes reports of a player in its lobby, and always as a file too
    ReportResult report(const MatchService& match, u32 player, ReportReason reason);
    // A game with a server of its own: takes the report and says whether it did. Asked before the platform
    void setReportTo(std::function<bool(const PlayerReport&)> to) { m_reportTo = std::move(to); }

private:
    bool isBlocked(u64 person, const std::string& name) const;
    void save() const;

    WordFilter m_words;
    bool m_filter = true;
    std::string m_folder;
    std::vector<Blocked> m_blocked;
    std::vector<Blocked> m_reported; // in this run
    std::function<bool(const PlayerReport&)> m_reportTo;
};

} // namespace mealkit::game
