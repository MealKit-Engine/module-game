#include "mealkit/game/ProjectSettings.h"

#include "mealkit/core/Log.h"
#include "mealkit/core/TextFormat.h"
#include "mealkit/platform/Paths.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>

namespace mealkit::game {
namespace {

bool isBlank(char c) { return c == ' ' || c == '\t' || c == '\r'; }

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && isBlank(s[a])) ++a;
    while (b > a && isBlank(s[b - 1])) --b;
    return s.substr(a, b - a);
}

void appendLine(std::string& text, const std::string& key, const std::string& value) {
    text += key;
    if (!value.empty()) text += " " + value;
    text += "\n";
}

reflect::TextFields& overrides() {
    static reflect::TextFields list;
    return list;
}

} // namespace

void addProjectOverride(const std::string& key, const std::string& value) { overrides().emplace_back(key, value); }

bool loadProjectFile(const std::string& path, ProjectFile& out, std::string* error) {
    out = ProjectFile{};
    std::string text;
    if (!readTextFile(path, text)) {
        if (error) *error = "cannot open " + path;
        return false;
    }
    const reflect::TypeInfo& type = reflect::typeOf<ProjectSettings>();
    const size_t prefixLength = std::strlen(kGameSettingsPrefix);
    bool seenKey = false;
    size_t start = 0;
    int lineNo = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        const std::string line = trim(text.substr(start, end - start));
        start = end + 1;
        ++lineNo;
        if (line.empty()) continue;
        if (line[0] == '#') {
            if (!seenKey) out.header += line + "\n";
            continue;
        }
        u32 version = 1; // only version 1 for now, so no migrate
        if (text::readFormatLine(line, text::kProject, path, version)) continue;
        seenKey = true;
        // "path value" or the old "key=value" format
        size_t keyEnd = 0;
        while (keyEnd < line.size() && !isBlank(line[keyEnd]) && line[keyEnd] != '=') ++keyEnd;
        size_t valueStart = keyEnd;
        while (valueStart < line.size() && isBlank(line[valueStart])) ++valueStart;
        if (valueStart < line.size() && line[valueStart] == '=') ++valueStart;
        const std::string key = line.substr(0, keyEnd);
        const std::string value = trim(line.substr(valueStart));

        if (key.compare(0, prefixLength, kGameSettingsPrefix) == 0) {
            out.gameFields.emplace_back(key.substr(prefixLength), value);
        } else if (key == "engineModuleVersion") {
            out.unknownFields.emplace_back(key, value); // one line per pinned module, read by the build (cmake/MealKit.cmake), kept as is
        } else if (!reflect::setFromText(type, &out.settings, key, value)) {
            MEALKIT_WARN("%s:%d: unknown project key '%s' kept as is", path.c_str(), lineNo, key.c_str());
            out.unknownFields.emplace_back(key, value);
        }
    }
    return true;
}

bool saveProjectFile(const std::string& path, const ProjectFile& project) {
    std::string text = project.header.empty()
                           ? "# MealKit project (path value). Edit in the editor via [File] > [Project Settings]. Game items use game.\n"
                           : project.header;
    text += text::formatLine(text::kProject) + "\n";
    reflect::TextFields fields;
    reflect::toText(reflect::typeOf<ProjectSettings>(), &project.settings, fields);
    for (const auto& [key, value] : fields) appendLine(text, key, value);
    for (const auto& [key, value] : project.gameFields) appendLine(text, kGameSettingsPrefix + key, value);
    for (const auto& [key, value] : project.unknownFields) appendLine(text, key, value);
    if (!writeTextFile(path, text)) {
        MEALKIT_ERROR("Cannot write %s", path.c_str());
        return false;
    }
    return true;
}

void applyGameSettings(const ProjectFile& project, const reflect::TypeInfo& gameType, void* gameData) {
    std::string unknown;
    reflect::fromText(gameType, gameData, project.gameFields, &unknown);
    if (!unknown.empty())
        MEALKIT_WARN("Project settings not declared in %s (ignored): %s", gameType.name, unknown.c_str());
}

bool loadGameProject(ProjectFile& out, const reflect::TypeInfo* gameType, void* gameData) {
    const std::string path = findAsset(kProjectFileName);
    std::string error;
    if (path.empty() || !loadProjectFile(path, out, &error)) {
        MEALKIT_WARN("%s not found - using the default project settings", kProjectFileName);
        out = ProjectFile{};
        return false;
    }
    const size_t prefixLength = std::strlen(kGameSettingsPrefix);
    for (const auto& [key, value] : overrides()) {
        if (key.compare(0, prefixLength, kGameSettingsPrefix) == 0) {
            const std::string name = key.substr(prefixLength);
            bool found = false;
            for (auto& field : out.gameFields)
                if (field.first == name) field.second = value, found = true;
            if (!found) out.gameFields.emplace_back(name, value);
        } else if (!reflect::setFromText(reflect::typeOf<ProjectSettings>(), &out.settings, key, value)) {
            MEALKIT_WARN("--project-set: unknown project key '%s' ignored", key.c_str());
        }
    }
    if (gameType && gameData) applyGameSettings(out, *gameType, gameData);
    return true;
}

void applyTickRate(const ProjectSettings& settings) {
    const u32 rate = std::clamp(settings.tickRate, 10u, 120u);
    if (rate != settings.tickRate) MEALKIT_WARN("tickRate %u in mealkit.project is out of range - using %u", settings.tickRate, rate);
    reflect::setTickRate(rate);
}

session::AutoDelay autoDelayOf(const ProjectSettings& s, f32 tickMs) {
    session::AutoDelay a;
    a.enabled = s.inputDelayAuto;
    a.tickMs = tickMs;
    a.minTicks = std::max(1u, static_cast<u32>(static_cast<f32>(s.inputDelayMinMs) / tickMs + 0.5f));
    a.maxTicks = std::max(a.minTicks, static_cast<u32>(static_cast<f32>(s.inputDelayMaxMs) / tickMs + 0.5f));
    return a;
}

std::string userFolder(const ProjectSettings& settings) {
    return userDataDirectory() + "/" + (settings.name.empty() ? std::string("MealKitGame") : settings.name);
}

u64 installId(const std::string& userFolder) {
    if (userFolder.empty()) return 0;
    const std::string file = userFolder + "/install.id";
    std::string text;
    if (readTextFile(file, text))
        if (const u64 id = std::strtoull(text.c_str(), nullptr, 16)) return id;
    std::random_device device;
    u64 id = 0;
    while (id == 0) id = static_cast<u64>(device()) << 32 | device();
    char line[24];
    std::snprintf(line, sizeof(line), "%016llx\n", static_cast<unsigned long long>(id));
    if (!createDirectories(userFolder) || !writeTextFile(file, line)) MEALKIT_WARN("Cannot write %s", file.c_str());
    return id;
}

} // namespace mealkit::game
