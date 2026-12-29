#include "mealkit/game/WordFilter.h"

#include "mealkit/core/Log.h"
#include "mealkit/platform/Paths.h"

#include <algorithm>

namespace mealkit::game {
namespace {

bool isHangul(u32 c) { return (c >= 0xAC00 && c <= 0xD7A3) || (c >= 0x3131 && c <= 0x318E); }
bool isDigit(u32 c) { return c >= '0' && c <= '9'; }
bool isSpace(u32 c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == 0xA0 || c == 0x3000 || (c >= 0x2000 && c <= 0x200A); }
// Not seen, so not there: zero width characters, soft hyphen, variation selectors, combining accents
bool isNothing(u32 c) {
    return (c >= 0x200B && c <= 0x200F) || c == 0x2060 || c == 0xFEFF || c == 0xAD || (c >= 0xFE00 && c <= 0xFE0F) || (c >= 0x300 && c <= 0x36F);
}
bool isSign(u32 c) { return (c < 0x80 && !isDigit(c) && !(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z')) || (c >= 0xA1 && c <= 0xBF) || (c >= 0x2010 && c <= 0x206F) || c == 0x3001 || c == 0x3002; }
bool isLetter(u32 c) { return !isDigit(c) && !isSpace(c) && !isSign(c) && !isNothing(c); }

// Lower case without accents
u32 fold(u32 c) {
    if (c >= 0xFF01 && c <= 0xFF5E) c -= 0xFEE0; // full width
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c < 0xC0) return c;
    if (c <= 0xFF) { // Latin-1: 0xC0 to 0xDF as capitals of 0xE0 to 0xFF
        static constexpr char kPlain[] = "aaaaaaaceeeeiiiidnooooo\0ouuuuyty";
        static_assert(sizeof(kPlain) == 33);
        if (c == 0xDF) return 's';
        const char p = kPlain[(c - 0xC0) % 32];
        return p ? static_cast<u32>(p) : c;
    }
    if (c >= 0x100 && c <= 0x17F) { // Latin Extended-A
        static constexpr char kPlain[] = "aaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiiiiijjkkkllllllllllnnnnnnnnnoooooooorrrrrrssssssssttttttuuuuuuuuuuuuwwyyyzzzzzzs";
        static_assert(sizeof(kPlain) == 129);
        return static_cast<u32>(kPlain[c - 0x100]);
    }
    if (c >= 0x391 && c <= 0x3A9) return c + 32;  // Greek
    if (c >= 0x410 && c <= 0x42F) return c + 32;  // Cyrillic
    if (c >= 0x400 && c <= 0x40F) return c + 80;
    return c;
}

// A sign or digit written for a letter
bool standsFor(u32 raw, u32 letter) {
    switch (raw) {
    case '0': return letter == 'o';
    case '1': return letter == 'i' || letter == 'l';
    case '!': case '|': return letter == 'i' || letter == 'l';
    case '3': return letter == 'e';
    case '4': case '@': return letter == 'a';
    case '5': case '$': return letter == 's';
    case '7': case '+': return letter == 't';
    case '8': return letter == 'b';
    case '9': return letter == 'g';
    default: return false;
    }
}

u32 decode(std::string_view text, size_t& at) { // a broken byte counts as itself
    const u8 first = static_cast<u8>(text[at]);
    const u32 size = first < 0x80 ? 1 : (first >> 5) == 6 ? 2 : (first >> 4) == 14 ? 3 : (first >> 3) == 30 ? 4 : 1;
    if (size == 1 || at + size > text.size()) return ++at, first;
    u32 c = first & (0x7Fu >> size);
    for (u32 i = 1; i < size; ++i) {
        const u8 next = static_cast<u8>(text[at + i]);
        if ((next & 0xC0) != 0x80) return ++at, first;
        c = c << 6 | (next & 0x3F);
    }
    at += size;
    return c;
}

} // namespace

std::vector<WordFilter::Letter> WordFilter::read(std::string_view text) {
    std::vector<Letter> out;
    for (size_t at = 0; at < text.size();) {
        Letter l;
        l.at = static_cast<u32>(at);
        l.raw = decode(text, at);
        l.size = static_cast<u32>(at) - l.at;
        l.folded = fold(l.raw);
        if (l.raw >= 0xFF01 && l.raw <= 0xFF5E) l.raw -= 0xFEE0;
        out.push_back(l);
    }
    return out;
}

void WordFilter::add(std::string_view line) {
    if (const size_t comment = line.find('#'); comment != line.npos) line = line.substr(0, comment);
    while (!line.empty() && static_cast<u8>(line.front()) <= ' ') line.remove_prefix(1);
    while (!line.empty() && static_cast<u8>(line.back()) <= ' ') line.remove_suffix(1);
    Entry e;
    if (line.starts_with('!')) e.allowed = true, line.remove_prefix(1);
    if (line.starts_with('*')) e.openStart = true, line.remove_prefix(1);
    if (line.ends_with('*')) e.openEnd = true, line.remove_suffix(1);
    for (const Letter& l : read(line))
        if (!isNothing(l.raw) && !isSpace(l.raw)) {
            e.letters.push_back(l.folded);
            e.hangul = e.hangul || isHangul(l.folded);
        }
    if (e.letters.empty()) return;
    m_entries.push_back(std::move(e));
}

void WordFilter::addText(const std::string& text) {
    for (size_t from = 0; from <= text.size();) {
        const size_t end = std::min(text.find('\n', from), text.size());
        std::string_view line(text.data() + from, end - from);
        if (from == 0 && line.starts_with("\xEF\xBB\xBF")) line.remove_prefix(3);
        if (!line.starts_with("@format")) add(line);
        from = end + 1;
    }
}

void WordFilter::loadProject() {
    clear();
    std::vector<std::string> folders;
    if (const std::string own = findAsset("assets/strings"); !own.empty()) folders.push_back(own + "/words");
    if (const std::string modules = findAsset("modules"); !modules.empty())
        for (const std::string& m : listDirectories(modules)) folders.push_back(modules + "/" + m + "/assets/strings/words");
    for (const std::string& folder : folders) addFolder(folder);
}

void WordFilter::addFolder(const std::string& folder) {
    for (const std::string& name : listFiles(folder, ".txt")) {
        std::string text;
        if (readTextFile(folder + "/" + name, text)) addText(text);
        else MEALKIT_WARN("Cannot read %s/%s", folder.c_str(), name.c_str());
    }
}

size_t WordFilter::match(const std::vector<Letter>& text, size_t from, const Entry& entry) {
    const auto letterAt = [&](size_t i) { return i < text.size() && isLetter(text[i].raw); };
    const auto same = [](const Letter& l, u32 letter) { return l.folded == letter || standsFor(l.raw, letter); };
    if (!same(text[from], entry.letters[0])) return 0;
    if (!entry.openStart) {
        size_t before = from;
        while (before > 0 && isNothing(text[before - 1].raw)) --before;
        if (before > 0 && isLetter(text[before - 1].raw)) return 0;
    }
    size_t at = from;
    // Letters with spaces between them count only one by one ("w o r d"): two words that happen to meet don't
    u32 piece = 0, pieces = 1;
    bool longPiece = false;
    for (size_t i = 0; i < entry.letters.size(); ++i) {
        const u32 letter = entry.letters[i];
        if (i > 0) { // what may be between two letters
            bool spaces = false;
            while (at < text.size() && !same(text[at], letter)) {
                const u32 c = text[at].raw;
                const bool digit = entry.hangul && isDigit(c) && !isDigit(text[at - 1].raw);
                if (isSpace(c)) spaces = true;
                else if (!isNothing(c) && !isSign(c) && !digit) return 0;
                ++at;
            }
            if (spaces) {
                longPiece = longPiece || piece > 1;
                ++pieces;
                piece = 0;
            }
        }
        if (at >= text.size()) return 0;
        ++at;
        ++piece;
        // Repeated on and on ("wooord"). Not with signs that may stand for it: "word!" ends with a sign
        if (i + 1 == entry.letters.size() || entry.letters[i + 1] != letter)
            while (at < text.size() && text[at].folded == letter) ++at;
    }
    longPiece = longPiece || piece > 1;
    if (pieces > 1 && (longPiece || letterAt(at) || (from > 0 && isLetter(text[from - 1].raw)))) return 0;
    if (!entry.openEnd) {
        size_t after = at;
        while (after < text.size() && isNothing(text[after].raw)) ++after;
        if (letterAt(after)) return 0;
    }
    return at;
}

bool WordFilter::mark(const std::vector<Letter>& text, std::vector<u8>& hidden) const {
    std::vector<u8> allowed(text.size(), 0);
    hidden.assign(text.size(), 0);
    bool any = false;
    for (const bool pass : {true, false})
        for (const Entry& e : m_entries) {
            if (e.allowed != pass) continue;
            for (size_t i = 0; i < text.size(); ++i) {
                const size_t end = match(text, i, e);
                if (end == 0) continue;
                if (!pass && std::all_of(allowed.begin() + static_cast<std::ptrdiff_t>(i), allowed.begin() + static_cast<std::ptrdiff_t>(end), [](u8 a) { return a != 0; })) continue;
                std::vector<u8>& to = pass ? allowed : hidden;
                std::fill(to.begin() + static_cast<std::ptrdiff_t>(i), to.begin() + static_cast<std::ptrdiff_t>(end), u8{1});
                any = any || !pass;
            }
        }
    return any;
}

bool WordFilter::finds(const std::string& text) const {
    std::vector<u8> hidden;
    return !m_entries.empty() && mark(read(text), hidden);
}

std::string WordFilter::clean(const std::string& text) const {
    if (m_entries.empty() || text.empty()) return text;
    const std::vector<Letter> letters = read(text);
    std::vector<u8> hidden;
    if (!mark(letters, hidden)) return text;
    std::string out;
    for (size_t i = 0; i < letters.size(); ++i) {
        if (hidden[i] && isNothing(letters[i].raw)) continue;
        if (hidden[i] && !isSpace(letters[i].raw)) out += '*';
        else out.append(text, letters[i].at, letters[i].size);
    }
    return out;
}

} // namespace mealkit::game
