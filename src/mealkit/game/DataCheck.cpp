#include "mealkit/game/DataCheck.h"

#include "mealkit/core/Composition.h"
#include "mealkit/core/Log.h"
#include "mealkit/core/TextFormat.h"
#include "mealkit/data/Tables.h"
#include "mealkit/platform/Paths.h"

#include <cstdio>
#include <cstring>

namespace mealkit::game {
namespace {

constexpr const char* kFlowTable = "tables/flow.table";

struct TextLine {
    int number;
    int indent;
    std::string_view word, rest;
};

// Lines that say something (no comment, not blank)
std::vector<TextLine> linesOf(std::string_view text) {
    std::vector<TextLine> out;
    int number = 0;
    for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find('\n', at), text.size());
        std::string_view line = text.substr(at, end - at);
        at = end + 1;
        ++number;
        const size_t first = line.find_first_not_of(" \t\r");
        if (first == std::string_view::npos || line[first] == '#') continue;
        line = line.substr(0, line.find_last_not_of(" \t\r") + 1);
        TextLine l{number, static_cast<int>(first), {}, {}};
        l.word = text::firstWord(line.substr(first), l.rest);
        out.push_back(l);
    }
    return out;
}

// The line a mistake is about, 0 when there is none to name
int lineOf(const systems::Mistake& m, const std::vector<TextLine>& compose) {
    if (m.kind.empty() && m.system.empty()) return 0;
    enum class In { Other, Kind, Order } in = In::Other;
    int found = 0;
    bool inUse = false;
    for (const TextLine& l : compose) {
        if (l.indent == 0) {
            in = l.word == "order" ? In::Order : l.word == "kind" && l.rest == m.kind ? In::Kind : In::Other;
            inUse = false;
            if (in == In::Kind) found = l.number;
        } else if (in == In::Kind && l.word == "use") {
            inUse = l.rest == m.system;
            if (inUse) found = l.number;
        } else if (inUse && !m.name.empty() && l.word == m.name) {
            return l.number;
        } else if (in == In::Order && m.kind.empty() && l.word == m.system) {
            return l.number;
        }
    }
    return found;
}

// "assets/game.compose(3): text" and "game.compose: text" as a finding without the file's name
mkcontract::Finding findingOf(const systems::Mistake& m, const std::string& file, const std::vector<TextLine>& compose) {
    mkcontract::Finding f{true, 0, m.text};
    if (f.text.starts_with(file + "(")) {
        f.line = std::atoi(f.text.c_str() + file.size() + 1);
        if (const size_t end = f.text.find("): "); end != std::string::npos) f.text.erase(0, end + 3);
    } else {
        f.line = lineOf(m, compose);
        if (f.text.starts_with("game.compose: ")) f.text.erase(0, std::strlen("game.compose: "));
    }
    return f;
}

} // namespace

std::vector<mkcontract::Finding> checkTuningText(const reflect::TypeInfo& type, std::string_view text) {
    std::vector<mkcontract::Finding> out;
    reflect::Instance value(type);
    for (const TextLine& l : linesOf(text)) {
        if (l.word.starts_with('@')) continue; // the format line: checked from outside
        const std::string path(l.word), says(l.rest);
        if (reflect::setFromText(type, value.data(), path, says)) continue;
        const reflect::ValueInfo* field = nullptr;
        void* data = nullptr;
        const bool known = reflect::resolvePath(type, value.data(), path, field, data);
        std::string problem;
        reflect::fromText(type, value.data(), {{path, says}}, &problem); // the sentence the game logs
        out.push_back({known, l.number, problem});
    }
    return out;
}

std::vector<mkcontract::CheckedFile> checkComposition(const std::vector<systems::Info>& systems, const reflect::TableList* tables) {
    std::vector<mkcontract::CheckedFile> out;
    const std::string file = projectRoot() + "/assets/game.compose";
    std::string source;
    if (!fileExists(file)) return out;
    out.push_back({"assets/game.compose", {}});
    if (!readTextFile(file, source)) {
        out[0].findings.push_back({true, 0, "cannot read it"});
        return out;
    }
    const std::vector<TextLine> lines = linesOf(source);
    systems::Composition composition;
    std::vector<systems::Mistake> mistakes;
    const std::string name = out[0].file;
    if (!systems::parseComposition(source, name, composition, mistakes)) {
        for (const systems::Mistake& m : mistakes) out[0].findings.push_back(findingOf(m, name, lines));
        return out;
    }
    data::TableData table;
    const std::string flowPath = projectRoot() + "/assets/" + kFlowTable;
    std::string flowText;
    if (tables)
        for (const reflect::TableInfo& info : *tables)
            if (std::strcmp(info.path, kFlowTable) == 0 && std::strcmp(info.rowType->name, "FlowRow") == 0 && readTextFile(flowPath, flowText)) {
                data::loadTableData(*info.rowType, flowPath, table);
                out.push_back({std::string("assets/") + kFlowTable, {}});
            }
    std::vector<const systems::FlowRow*> rows;
    for (const reflect::Instance& row : table.rows) rows.push_back(static_cast<const systems::FlowRow*>(row.data()));
    systems::Runner::check(systems, composition, rows, table.ids, mistakes);
    const std::vector<TextLine> flowLines = linesOf(flowText);
    for (const systems::Mistake& m : mistakes) {
        if (m.row.empty() || out.size() < 2) {
            out[0].findings.push_back(findingOf(m, name, lines));
            continue;
        }
        int line = 0;
        for (const TextLine& l : flowLines)
            if (l.word == m.row) line = l.number;
        out[1].findings.push_back({true, line, m.text});
    }
    return out;
}

int checkDataFiles(const GameTypes& types, const std::vector<systems::Info>& systems) {
    if (projectRoot().empty() || !fileExists(projectRoot() + "/mealkit.project")) {
        MEALKIT_ERROR("--check-files: no project folder (--project <folder>)");
        return 1;
    }
    ProjectFile project;
    reflect::Instance gameProject = types.projectSettingsType ? reflect::Instance(*types.projectSettingsType) : reflect::Instance();
    loadGameProject(project, types.projectSettingsType, gameProject.data());
    applyTickRate(project.settings); // times are read in ticks

    std::vector<mkcontract::CheckedFile> files;
    const std::string assets = projectRoot() + "/assets";
    if (types.tuningType)
        for (const std::string& name : listFiles(assets, ".tuning")) {
            if (name != "game.tuning" && !name.starts_with("game.")) continue; // view values belong to view code, which this exe is built without
            mkcontract::CheckedFile f{"assets/" + name, {}};
            std::string text;
            if (readTextFile(assets + "/" + name, text)) f.findings = checkTuningText(*types.tuningType, text);
            else f.findings.push_back({true, 0, "cannot read it"});
            files.push_back(std::move(f));
        }
    for (mkcontract::CheckedFile& f : checkComposition(systems, types.tables)) files.push_back(std::move(f));

    int errors = 0, warnings = 0;
    for (const mkcontract::CheckedFile& f : files) {
        for (const mkcontract::Finding& finding : f.findings) ++(finding.error ? errors : warnings);
        std::printf("%s", mkcontract::checkedText(f).c_str());
    }
    std::printf("CHECKED %zu file(s), %d error(s), %d warning(s)\n", files.size(), errors, warnings);
    std::fflush(stdout);
    return errors ? 1 : 0;
}

} // namespace mealkit::game
