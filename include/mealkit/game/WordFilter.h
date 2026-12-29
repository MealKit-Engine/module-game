#pragma once

#include "mealkit/core/Types.h"

#include <string>
#include <string_view>
#include <vector>

// Hides bad words in what players write (chat, names). View side only: every player's own copy does it, with their own setting
// (settings gameplay.chatFilter), and what is sent stays as typed.
//
// The words are the project's: assets/strings/words/<language>.txt, and the same file of its source modules. All languages count at once, because
// people write in each other's. One entry per line, "#" starts a comment:
//   word        this word alone ("word" in "sword" stays)
//   word*       words that begin with it; *word words that end with it; *word* anywhere (what Korean needs: words take endings)
//   !word       never hidden, also inside an entry above (*cum* and !cucumber)
// Found whatever the case and the accents, with signs or single spaces between the letters (w.o.r.d, w o r d), letters repeated (wooord), and
// digits or signs for letters (w0rd). In Korean also with a digit between two syllables.
namespace mealkit::game {

class WordFilter {
public:
    void clear() { m_entries.clear(); }
    void add(std::string_view line);          // one line as in the file
    void addText(const std::string& text);    // a whole file
    void loadProject();                       // the project's lists and its modules', instead of what was there
    void addFolder(const std::string& folder); // every <language>.txt in it
    bool empty() const { return m_entries.empty(); }
    u32 size() const { return static_cast<u32>(m_entries.size()); }

    std::string clean(const std::string& text) const; // "*" for every letter of a bad word
    bool finds(const std::string& text) const;

private:
    struct Entry {
        std::vector<u32> letters; // folded
        bool openStart = false, openEnd = false, allowed = false, hangul = false;
    };
    struct Letter { // one code point of a text
        u32 raw = 0, folded = 0;
        u32 at = 0, size = 0; // bytes
    };
    static std::vector<Letter> read(std::string_view text);
    static size_t match(const std::vector<Letter>& text, size_t from, const Entry& entry); // where it ends, 0: no
    bool mark(const std::vector<Letter>& text, std::vector<u8>& hidden) const;

    std::vector<Entry> m_entries;
};

} // namespace mealkit::game
