#include "mealkit/game/Moderation.h"

#include "mealkit/core/Log.h"
#include "mealkit/game/MatchService.h"
#if MEALKIT_HAS_NET
#include "mealkit/online/Online.h"
#endif
#include "mealkit/platform/Paths.h"
#include "mealkit/session/Session.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace mealkit::game {
namespace {

constexpr const char* kBlockedFile = "/blocked_players.txt"; // "<person as 16 hex digits> <name>" per line
constexpr u32 kReportChatLines = 10;

const char* reasonName(ReportReason reason) {
    static constexpr const char* kNames[] = {"harassment", "cheating", "offensive name", "spam", "other"};
    return kNames[std::min<u32>(static_cast<u32>(reason), 4)];
}

std::string hex(u64 v) {
    char s[17];
    std::snprintf(s, sizeof(s), "%016llx", static_cast<unsigned long long>(v));
    return s;
}

std::string oneLine(std::string text) {
    for (char& c : text)
        if (static_cast<u8>(c) < ' ') c = ' ';
    return text;
}

const session::LobbyMember* memberOf(const session::Session& session, u32 player) {
    for (const session::LobbyMember& m : session.lobbyMembers())
        if (m.player == player) return &m;
    return nullptr;
}

#if MEALKIT_HAS_NET
static_assert(static_cast<u32>(ReportReason::Other) == static_cast<u32>(online::ReportReason::Other));
#endif

} // namespace

std::string reportText(const PlayerReport& report) {
    std::string out = "reason = " + std::string(reasonName(report.reason)) + "\nplayer = " + oneLine(report.name) + "\nperson = " + hex(report.person) +
                      (report.online ? " (platform user id)" : "") + "\ngame = " + report.gameVersion + "\n";
    for (const std::string& line : report.chat) out += "chat = " + oneLine(line) + "\n";
    return out;
}

void Moderation::init(const std::string& userFolder) {
    m_words.loadProject();
    m_folder = userFolder;
    m_blocked.clear();
    std::string text;
    if (userFolder.empty() || !fileExists(userFolder + kBlockedFile) || !readTextFile(userFolder + kBlockedFile, text)) return;
    for (size_t from = 0; from < text.size();) {
        const size_t end = std::min(text.find('\n', from), text.size());
        std::string line = text.substr(from, end - from);
        from = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() < 16 || line[0] == '#' || line[0] == '@') continue;
        Blocked b;
        b.person = std::strtoull(line.substr(0, 16).c_str(), nullptr, 16);
        if (line.size() > 17) b.name = line.substr(17);
        if (b.person != 0 || !b.name.empty()) m_blocked.push_back(std::move(b));
    }
}

void Moderation::save() const {
    if (m_folder.empty()) return;
    std::string text = "@format blocked 1\n";
    for (const Blocked& b : m_blocked) text += hex(b.person) + " " + oneLine(b.name) + "\n";
    if (!createDirectories(m_folder) || !writeTextFile(m_folder + kBlockedFile, text)) MEALKIT_WARN("Cannot write %s%s", m_folder.c_str(), kBlockedFile);
}

bool Moderation::isBlocked(u64 person, const std::string& name) const {
    return std::any_of(m_blocked.begin(), m_blocked.end(), [&](const Blocked& b) { return person != 0 ? b.person == person : b.person == 0 && b.name == name; });
}
bool Moderation::blocked(const session::LobbyMember& member) const { return isBlocked(member.person, member.name); }
bool Moderation::blocked(const session::ChatMessage& message) const { return isBlocked(message.person, message.name); }

u32 Moderation::blockedMask(const session::Session& session) const {
    u32 mask = 0;
    if (m_blocked.empty()) return mask;
    for (const session::LobbyMember& m : session.lobbyMembers())
        if (m.player < session::kMaxPlayers && !session.isLocalPlayer(m.player) && blocked(m)) mask |= 1u << m.player;
    return mask;
}

bool Moderation::setBlocked(const session::Session& session, u32 player, bool on) {
    const session::LobbyMember* m = memberOf(session, player);
    if (!m || session.isLocalPlayer(player)) return false;
    if (on == blocked(*m)) return true;
    if (on) m_blocked.push_back({m->person, m->name});
    else
        std::erase_if(m_blocked, [&](const Blocked& b) { return m->person != 0 ? b.person == m->person : b.person == 0 && b.name == m->name; });
    save();
    return true;
}

void Moderation::unblock(size_t index) {
    if (index >= m_blocked.size()) return;
    m_blocked.erase(m_blocked.begin() + static_cast<std::ptrdiff_t>(index));
    save();
}

ReportResult Moderation::report(const MatchService& match, u32 player, ReportReason reason) {
    const session::Session& session = match.session();
    const session::LobbyMember* m = memberOf(session, player);
    if (!m || session.isLocalPlayer(player)) return ReportResult::None;
    if (std::any_of(m_reported.begin(), m_reported.end(), [&](const Blocked& r) { return r.person == m->person && (r.person != 0 || r.name == m->name); }))
        return ReportResult::Again;
    PlayerReport report;
    report.person = m->person;
    report.online = match.usesOnline();
    report.name = m->name;
    report.reason = reason;
    report.gameVersion = match.config().build.gameVersion;
    for (const session::ChatMessage& c : session.chatLog())
        if (m->person != 0 ? c.person == m->person : c.name == m->name) report.chat.push_back(c.text);
    if (report.chat.size() > kReportChatLines) report.chat.erase(report.chat.begin(), report.chat.end() - kReportChatLines);

    const std::string text = reportText(report);
    bool sent = m_reportTo && m_reportTo(report);
#if MEALKIT_HAS_NET
    if (!sent && report.online && match.config().online) sent = match.config().online->reportPlayer(report.person, static_cast<online::ReportReason>(reason), text);
#endif
    bool saved = false;
    if (!m_folder.empty()) {
        const long long now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        const std::string folder = m_folder + "/reports", file = folder + "/" + std::to_string(now) + ".txt";
        saved = createDirectories(folder) && writeTextFile(file, "@format report 1\n" + text);
        if (saved) MEALKIT_INFO("Report about a player: %s", file.c_str());
        else MEALKIT_WARN("Cannot write %s", file.c_str());
    }
    if (!sent && !saved) return ReportResult::None;
    m_reported.push_back({m->person, m->name});
    return sent ? ReportResult::Sent : ReportResult::Saved;
}

} // namespace mealkit::game
