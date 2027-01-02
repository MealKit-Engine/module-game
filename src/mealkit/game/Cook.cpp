#include "mealkit/game/Cook.h"

#include "mealkit/game/ModPack.h"

#include "mealkit/asset/Cooked.h"
#include "mealkit/asset/MaterialInstance.h"
#include "mealkit/asset/SceneNavMesh.h"
#include "mealkit/render/Environment.h"
#include "mealkit/render/Sprites.h"
#include "mealkit/render/SurfaceCook.h"
#include "mealkit/render/SurfaceParams.h"
#include "mealkit/render/TextureCache.h"
#include "mealkit/core/Log.h"
#include "mealkit/game/GameData.h"
#include "mealkit/game/ProjectSettings.h"
#include "mealkit/platform/Image.h"
#include "mealkit/platform/Pack.h"
#include "mealkit/platform/Paths.h"

#if MEALKIT_HAS_AUDIO
#include "mealkit/audio/Audio.h"
#endif

#if MEALKIT_ASSET_IMPORT
#include <vorbis/vorbisenc.h>
#endif
#if MEALKIT_ASSET_IMPORT && MEALKIT_COOK_OPUS // set by the engine from audio 0.1.13 on
#include <opus.h>
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <numeric>
#include <set>
#include <string_view>
#include <thread>
#include <vector>

namespace mealkit::game {

void eventFileNames(std::string_view text, std::vector<std::string>& out) {
    constexpr const char* kBlank = " \t\r";
    const auto trimmed = [&](std::string_view s) {
        const size_t first = s.find_first_not_of(kBlank);
        return first == std::string_view::npos ? std::string_view() : s.substr(first, s.find_last_not_of(kBlank) - first + 1);
    };
    const auto rest = [&](std::string_view s) { // after the first word
        const size_t blank = s.find_first_of(kBlank);
        return blank == std::string_view::npos ? std::string_view() : trimmed(s.substr(blank));
    };
    for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find('\n', at), text.size());
        const std::string_view line = trimmed(text.substr(at, end - at));
        at = end + 1;
        if (line.empty() || line.front() == '#' || line.front() == '@') continue;
        const std::string_view value = rest(line);
        for (const std::string_view name : {value, rest(value)}) {
            if (name.find('.') == std::string_view::npos) continue;
            std::string file(name);
            std::replace(file.begin(), file.end(), '\\', '/');
            if (file.compare(0, 7, "assets/") == 0) file.erase(0, 7);
            out.push_back(std::move(file));
        }
    }
}

namespace {
constexpr std::string_view kVoices = "voices/";

std::vector<std::string> splitWords(std::string_view text) {
    std::vector<std::string> out;
    constexpr const char* kBlank = " \t\r\n";
    for (size_t at = text.find_first_not_of(kBlank); at < text.size(); at = text.find_first_not_of(kBlank, at)) {
        const size_t end = std::min(text.find_first_of(kBlank, at), text.size());
        out.emplace_back(text.substr(at, end - at));
        at = end;
        if (at == text.size()) break;
    }
    return out;
}

// "voices/en/a.wav" -> "en" and "a.wav". false: not in a language's folder
bool voiceFile(std::string_view asset, std::string_view& language, std::string_view& name) {
    if (asset.compare(0, kVoices.size(), kVoices) != 0) return false;
    asset.remove_prefix(kVoices.size());
    const size_t slash = asset.find('/');
    if (slash == std::string_view::npos) return false;
    language = asset.substr(0, slash);
    name = asset.substr(slash + 1);
    return true;
}
} // namespace

void addVoiceFiles(const std::vector<std::string>& all, const std::vector<std::string>& languages, std::vector<std::string>& refs) {
    std::set<std::string> wanted; // without "voices/"
    for (const std::string& r : refs)
        if (r.compare(0, kVoices.size(), kVoices) == 0) wanted.insert(r.substr(kVoices.size()));
    if (wanted.empty()) return;
    std::string_view language, name;
    for (const std::string& f : all)
        if (voiceFile(f, language, name) && wanted.count(std::string(name)) &&
            (languages.empty() || std::find(languages.begin(), languages.end(), language) != languages.end()))
            refs.push_back(f);
}

std::vector<std::string> missingClips(std::string_view text, const std::vector<std::string>& all, const std::vector<std::string>& languages) {
    std::set<std::string> known(all.begin(), all.end());
    std::string_view language, name;
    for (const std::string& f : all)
        if (voiceFile(f, language, name) && (languages.empty() || std::find(languages.begin(), languages.end(), language) != languages.end()))
            known.insert(std::string(kVoices) + std::string(name));
    const auto soundFile = [](std::string_view s) {
        for (const std::string_view ext : {".wav", ".ogg", ".flac", ".mp3"})
            if (s.size() >= ext.size() && s.substr(s.size() - ext.size()) == ext) return true;
        return false;
    };
    constexpr const char* kBlank = " \t\r";
    const auto word = [&](std::string_view& s) { // takes the first word and the blanks after it
        s.remove_prefix(std::min(s.find_first_not_of(kBlank), s.size()));
        const size_t end = std::min(s.find_first_of(kBlank), s.size());
        const std::string_view out = s.substr(0, end);
        s.remove_prefix(end);
        s.remove_prefix(std::min(s.find_first_not_of(kBlank), s.size()));
        return out;
    };
    std::vector<std::string> out;
    std::string block;
    for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find('\n', at), text.size());
        std::string_view line = text.substr(at, end - at);
        at = end + 1;
        const size_t last = line.find_last_not_of(kBlank);
        line = last == std::string_view::npos ? std::string_view() : line.substr(0, last + 1);
        std::string_view value = line;
        const std::string_view key = word(value);
        if (key.empty() || key.front() == '#' || key.front() == '@') continue;
        if (key == "event" || key == "preset" || key == "music") {
            block = std::string(key) + " " + std::string(value);
            continue;
        }
        const std::string_view part = key.substr(key.rfind('.') + 1); // "grass.clips"
        std::vector<std::string> names;
        if (part == "clips" || part == "stems") {
            while (!value.empty()) names.emplace_back(word(value));
        } else if (key == "clip") { // "clip <id> <file>": to the end of the line
            word(value);
            names.emplace_back(value);
        }
        for (std::string& n : names) {
            std::replace(n.begin(), n.end(), '\\', '/');
            if (n.compare(0, 7, "assets/") == 0) n.erase(0, 7);
            if (soundFile(n) && !known.count(n)) out.push_back(block + ": " + n);
        }
    }
    return out;
}

bool parseSoundCodec(std::string_view text, SoundCodec& out) {
    const std::vector<std::string> words = splitWords(text);
    u32 value = 0;
    if (words.size() == 2) {
        for (const char c : words[1]) {
            if (c < '0' || c > '9' || value > 999) return false;
            value = value * 10 + static_cast<u32>(c - '0');
        }
        if (words[0] == "vorbis" && value >= 1 && value <= 10) out = {SoundCodec::Kind::Vorbis, value};
        else if (words[0] == "opus" && value >= 16 && value <= 256) out = {SoundCodec::Kind::Opus, value};
        else return false;
        return true;
    }
    if (words.size() != 1) return false;
    if (words[0] == "none") out = {SoundCodec::Kind::Keep, 0};
    else if (words[0] == "adpcm") out = {SoundCodec::Kind::Adpcm, 0};
    else return false;
    return true;
}

std::string soundCodecText(const SoundCodec& codec) {
    switch (codec.kind) {
    case SoundCodec::Kind::Vorbis: return "vorbis " + std::to_string(codec.value);
    case SoundCodec::Kind::Opus: return "opus " + std::to_string(codec.value);
    case SoundCodec::Kind::Adpcm: return "adpcm";
    case SoundCodec::Kind::Keep: break;
    }
    return "none";
}

std::map<std::string, SoundCodec> clipCodecs(std::string_view events, const std::vector<std::string>& all, const SoundCodec& platform, const SoundCodec& music,
                                             std::vector<std::string>& messages) {
    struct Block {
        std::string kind, name, base;
        std::string compress; // as written, empty = not said here
        std::vector<std::string> files;
    };
    std::vector<Block> blocks;
    for (size_t at = 0; at < events.size();) {
        const size_t end = std::min(events.find('\n', at), events.size());
        const std::string_view line = events.substr(at, end - at);
        at = end + 1;
        const std::vector<std::string> words = splitWords(line);
        if (words.empty() || words[0][0] == '#' || words[0][0] == '@') continue;
        const std::string& key = words[0];
        if (key == "event" || key == "preset" || key == "music" || key == "mixbus" || key == "snapshot") {
            blocks.push_back({key, words.size() > 1 ? words[1] : std::string(), {}, {}, {}});
            continue;
        }
        if (blocks.empty()) continue;
        Block& b = blocks.back();
        if (key == "base" && words.size() > 1) b.base = words[1];
        else if (key == "compress") {
            b.compress.clear();
            for (size_t i = 1; i < words.size(); ++i) b.compress += (i > 1 ? " " : "") + words[i];
            if (b.compress.empty()) b.compress = "auto";
        } else {
            eventFileNames(line, b.files); // "clip <id> <file>", names with spaces
            for (size_t i = 1; i < words.size(); ++i) eventFileNames("x " + words[i], b.files);
            std::erase_if(b.files, [](const std::string& f) { return f.size() < 5 || f.compare(f.size() - 4, 4, ".wav") != 0; }); // others are packed as they are
        }
    }
    const auto presetOf = [&](const std::string& name) -> const Block* {
        for (const Block& b : blocks)
            if (b.kind == "preset" && b.name == name) return &b;
        return nullptr;
    };
    // What an event says, or else its presets. Files a preset names belong to the events that use it
    struct Wish {
        std::vector<std::pair<std::string, SoundCodec>> said; // event, codec
        bool byDefault = false, inMusic = false;
    };
    std::map<std::string, Wish> wishes; // by clip name as in the file
    std::set<std::string> reported;
    const auto complain = [&](const std::string& text) {
        if (reported.insert(text).second) messages.push_back(text);
    };
    for (const Block& b : blocks) {
        if (b.kind == "music") {
            for (const std::string& f : b.files) wishes[f].inMusic = true;
            continue;
        }
        if (b.kind != "event") continue;
        std::string text = b.compress;
        std::vector<std::string> files = b.files;
        std::string next = b.base;
        for (int depth = 0; depth < 16 && !next.empty(); ++depth) { // presets of presets; a ring ends here
            const Block* p = presetOf(next);
            if (!p) break;
            if (text.empty()) text = p->compress;
            files.insert(files.end(), p->files.begin(), p->files.end());
            next = p->base;
        }
        SoundCodec codec;
        bool said = !text.empty() && text != "auto";
        if (said && (!parseSoundCodec(text, codec) || codec.kind == SoundCodec::Kind::Adpcm)) {
            complain("event " + b.name + ": compress is auto, none, vorbis 1-10 or opus 16-256, not '" + text + "'");
            said = false;
        }
        std::sort(files.begin(), files.end());
        files.erase(std::unique(files.begin(), files.end()), files.end());
        for (const std::string& f : files) {
            if (said) wishes[f].said.emplace_back(b.name, codec);
            else wishes[f].byDefault = true;
        }
    }
    std::map<std::string, SoundCodec> out;
    std::string_view language, name;
    for (const std::string& asset : all) {
        auto at = wishes.find(asset);
        if (at == wishes.end() && voiceFile(asset, language, name)) at = wishes.find(std::string(kVoices) + std::string(name));
        if (at == wishes.end()) continue;
        const Wish& w = at->second;
        SoundCodec best = platform;
        if (!w.said.empty()) {
            const std::string* who = &w.said[0].first;
            best = w.said[0].second;
            const auto also = [&](const std::string& event, const SoundCodec& c) {
                if (c.kind == best.kind) {
                    if (c.value > best.value) best = c, who = &event;
                } else if (c.kind == SoundCodec::Kind::Keep) best = c, who = &event;
                else if (best.kind != SoundCodec::Kind::Keep) complain(at->first + ": event " + *who + " wants " + soundCodecText(best) + ", event " + event + " " + soundCodecText(c) + "; the first counts");
            };
            for (const auto& [event, codec] : w.said) also(event, codec);
            if (w.byDefault && platform.kind == best.kind && platform.value > best.value) best = platform;
            if (w.byDefault && platform.kind == SoundCodec::Kind::Keep) best = platform;
        }
        if (w.inMusic && best.kind == SoundCodec::Kind::Opus) best = music;
        if (!(best == platform)) out[asset] = best;
    }
    return out;
}

#if MEALKIT_ASSET_IMPORT
namespace {

bool endsWith(std::string_view s, std::string_view suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}
bool startsWith(std::string_view s, std::string_view prefix) { return s.compare(0, prefix.size(), prefix) == 0; }

// Files under a folder (any depth), as prefix + relative path with '/'
void walk(const std::string& dir, const std::string& prefix, std::vector<std::string>& out) {
    for (const std::string& f : listFiles(dir)) {
        if (f == ".gitkeep" || endsWith(f, ".autosave") || endsWith(f, ".tmp")) continue;
        out.push_back(prefix + f);
    }
    for (const std::string& d : listDirectories(dir)) walk(dir + "/" + d, prefix + d + "/", out);
}

// Binary kinds: not scanned for references
bool binary(std::string_view p) {
    for (const char* ext : {".glb", ".vrm", ".png", ".jpg", ".jpeg", ".wav", ".ogg", ".hdr", ".otf", ".ttf", ".mkprobe", ".bin", ".cube", ".navmesh"})
        if (endsWith(p, ext)) return true;
    return false;
}

// A source the cook step converts: glTF/glb/vrm (a model, an animation file, camera clips or several of these) and Radiance HDR (an environment). Each result is an entry
// "<source path><suffix>" (asset/Cooked.h); shared by cookGame and the mod cook (runCookMod)
struct CookedEntry {
    std::string suffix, bytes;
    bool compress = true; // RGB9E5 texels barely compress
};
bool convertible(std::string_view p) { return endsWith(p, ".glb") || endsWith(p, ".gltf") || endsWith(p, ".vrm") || endsWith(p, ".hdr"); }

// false and a reason if nothing could be made of it
bool cookSource(const std::string& file, std::vector<CookedEntry>& out, std::string& error) {
    out.clear();
    if (endsWith(file, ".hdr")) {
        render::EnvironmentMap env;
        std::string bytes;
        if (!render::loadEnvironment(file, env, error)) return false;
        const std::string cache = render::environmentCacheFile(file);
        if (cache.empty() || !readTextFile(cache, bytes)) return error = "cannot read the baked cache", false;
        out.push_back({asset::kCookedEnvironmentSuffix, std::move(bytes), false});
        return true;
    }
    asset::CookedModel model;
    std::string modelError, cameraError;
    const bool isModel = asset::importModel(file, model, &render::loadCompressedTexture, modelError);
    if (isModel) out.push_back({asset::kCookedModelSuffix, asset::writeCookedModel(model), true});
    std::vector<asset::CameraClip> clips;
    const bool isCamera = asset::loadCameraClips(file, clips, cameraError);
    if (isCamera) out.push_back({asset::kCookedCameraSuffix, asset::writeCameraClips(clips), true});
    if (!isModel && !isCamera) return error = modelError, false;
    return true;
}

// The pictures a material instance names, compressed for what it uses them for: packed path → bytes. Shipping builds can't compress them.
// false and a reason if one can't be read (ofMod: that is the game's then, and left out); files that aren't material instances have none
bool cookMaterialPictures(const std::string& dir, const std::string& text, bool ofMod, std::map<std::string, std::string>& out, std::string& error) {
    asset::MaterialInstance instance;
    std::string ignored; // the game and the tools report a broken one
    if (!asset::parseMaterialInstance(text, instance, ignored)) return true;
    for (const asset::MaterialPicture& p : asset::kMaterialPictures) {
        const auto& path = instance.*p.path;
        if (!path || path->empty()) continue;
        const std::string packed = assetFilePath(render::cookedTexturePath(*path, p.usage));
        if (out.count(packed)) continue;
        const std::string file = dir + "/" + assetFilePath(*path);
        if (ofMod && !fileExists(file)) continue;
        std::string image, why = "cannot read the file";
        asset::CompressedTexture texture;
        if (!readTextFile(file, image) || !render::loadCompressedTexture(image.data(), image.size(), p.usage, texture, why))
            return error = std::string(p.key) + " " + *path + ": " + why, false;
        out[packed] = render::compressedTextureBytes(texture);
    }
    return true;
}

// Data the engine opens by fixed name or by folder, always packed (small text and fonts)
bool alwaysPacked(std::string_view p) {
    std::string_view local = p;
    if (startsWith(local, "modules/")) { // modules/<name>/<asset path>
        const size_t slash = local.find('/', 8);
        local = slash == std::string_view::npos ? std::string_view() : local.substr(slash + 1);
    }
    for (const char* ext : {".table", ".tuning", ".bindings", ".events", ".feedback", ".anim", ".cutscene", ".dialogue", ".compose", ".ui", ".fx", ".otf", ".ttf"})
        if (endsWith(local, ext)) return true;
    return startsWith(local, "strings/") || startsWith(local, "fonts/") || startsWith(local, "hrtf/"); // hrtf/: directions for headphones (audio/Hrtf.h)
}

// Words of a text that could be asset paths
void words(std::string_view text, std::vector<std::string>& out) {
    const auto pathChar = [](unsigned char c) {
        return c >= 0x80 || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' ||
               c == '/' || c == '-' || c == '\\';
    };
    for (size_t i = 0; i < text.size();) {
        while (i < text.size() && !pathChar(static_cast<unsigned char>(text[i]))) ++i;
        const size_t start = i;
        while (i < text.size() && pathChar(static_cast<unsigned char>(text[i]))) ++i;
        if (i - start < 3) continue;
        std::string w(text.substr(start, i - start));
        std::replace(w.begin(), w.end(), '\\', '/');
        if (startsWith(w, "assets/")) w.erase(0, 7);
        if (w.find('.') != std::string::npos) out.push_back(std::move(w));
    }
}

// The space-separated entries of a project setting (folders have no dot, so not words())
std::vector<std::string> entries(std::string_view text) {
    std::vector<std::string> out;
    while (!text.empty()) {
        const size_t space = text.find(' ');
        std::string w(text.substr(0, space));
        std::replace(w.begin(), w.end(), '\\', '/');
        while (!w.empty() && w.back() == '/') w.pop_back();
        if (!w.empty()) out.push_back(std::move(w));
        text = space == std::string_view::npos ? std::string_view() : text.substr(space + 1);
    }
    return out;
}

// A packFolders entry: a relative folder inside the project, not assets/ (that goes by reference) or build output
bool packableFolder(std::string_view folder) {
    if (folder.front() == '/' || folder.find(':') != std::string_view::npos) return false;
    const std::string_view first = folder.substr(0, folder.find('/'));
    if (first == "assets" || first == "build" || first == "export") return false;
    for (std::string_view rest = folder; !rest.empty();) {
        const size_t slash = rest.find('/');
        const std::string_view part = rest.substr(0, slash);
        if (part == "." || part == "..") return false;
        rest = slash == std::string_view::npos ? std::string_view() : rest.substr(slash + 1);
    }
    return true;
}

// String literals in game source code ("ui/hud.ui")
void literals(std::string_view text, std::vector<std::string>& out) {
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '"') continue;
        const size_t end = text.find_first_of("\"\n", i + 1);
        if (end == std::string_view::npos) break;
        if (text[end] == '"') {
            std::string w(text.substr(i + 1, end - i - 1));
            if (startsWith(w, "assets/")) w.erase(0, 7);
            if (!w.empty()) out.push_back(std::move(w));
        }
        i = end;
    }
}

void sourceFiles(const std::string& dir, std::vector<std::string>& out) {
    if (!directoryExists(dir)) return;
    for (const std::string& f : listFiles(dir))
        if (endsWith(f, ".cpp") || endsWith(f, ".h")) out.push_back(dir + "/" + f);
    for (const std::string& d : listDirectories(dir)) sourceFiles(dir + "/" + d, out);
}

// ---- Browser cook (--cook-web) ----

u32 readU32(const std::string& b, size_t at) {
    return static_cast<u32>(static_cast<u8>(b[at])) | static_cast<u32>(static_cast<u8>(b[at + 1])) << 8 |
           static_cast<u32>(static_cast<u8>(b[at + 2])) << 16 | static_cast<u32>(static_cast<u8>(b[at + 3])) << 24;
}
u16 readU16(const std::string& b, size_t at) {
    return static_cast<u16>(static_cast<u8>(b[at]) | static_cast<u8>(b[at + 1]) << 8);
}
void putU32(std::string& out, u32 v) {
    for (int i = 0; i < 4; ++i) out += static_cast<char>((v >> (8 * i)) & 0xFF);
}
void putU16(std::string& out, u16 v) {
    out += static_cast<char>(v & 0xFF);
    out += static_cast<char>(v >> 8);
}

// PCM or float WAV → interleaved samples in -1..1. false for other formats (ADPCM, µ-law: packed as they are)
bool decodeWav(const std::string& b, std::vector<float>& samples, u32& channels, u32& rate) {
    if (b.size() < 12 || b.compare(0, 4, "RIFF") != 0 || b.compare(8, 4, "WAVE") != 0) return false;
    u16 format = 0, bits = 0;
    channels = rate = 0;
    size_t dataAt = 0, dataSize = 0;
    for (size_t at = 12; at + 8 <= b.size();) {
        const u32 size = readU32(b, at + 4);
        const size_t body = at + 8;
        if (b.compare(at, 4, "fmt ") == 0 && size >= 16 && body + 16 <= b.size()) {
            format = readU16(b, body);
            channels = readU16(b, body + 2);
            rate = readU32(b, body + 4);
            bits = readU16(b, body + 14);
            if (format == 0xFFFE && size >= 26 && body + 26 <= b.size()) format = readU16(b, body + 24); // extensible: sub format
        } else if (b.compare(at, 4, "data") == 0) {
            dataAt = body;
            dataSize = std::min<size_t>(size, b.size() - body);
        }
        at = body + size + (size & 1);
    }
    if (!dataAt || !channels || channels > 2 || !rate) return false;
    const bool pcm = format == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32);
    if (!pcm && !(format == 3 && bits == 32)) return false;
    const size_t bytes = bits / 8, count = dataSize / bytes / channels * channels;
    samples.resize(count);
    const unsigned char* d = reinterpret_cast<const unsigned char*>(b.data() + dataAt);
    for (size_t i = 0; i < count; ++i, d += bytes) {
        float v = 0.0f;
        if (format == 3) std::memcpy(&v, d, 4);
        else if (bits == 8) v = (d[0] - 128) / 128.0f;
        else if (bits == 16) v = static_cast<i16>(d[0] | d[1] << 8) / 32768.0f;
        else if (bits == 24) v = static_cast<i32>(static_cast<u32>(d[0] << 8 | d[1] << 16 | d[2] << 24)) / 2147483648.0f;
        else v = static_cast<i32>(static_cast<u32>(d[0] | d[1] << 8 | d[2] << 16 | d[3] << 24)) / 2147483648.0f;
        samples[i] = v;
    }
    return true;
}

// Integer-ratio downsample with a windowed-sinc low-pass (cut-off a little under the new Nyquist)
std::vector<float> decimate(const std::vector<float>& in, u32 channels, u32 factor) {
    constexpr int kHalf = 24;
    const float cutoff = 0.45f / static_cast<float>(factor);
    float taps[2 * kHalf + 1];
    float sum = 0.0f;
    for (int k = -kHalf; k <= kHalf; ++k) {
        const float x = static_cast<float>(k);
        const float sinc = k == 0 ? 2.0f * cutoff : std::sin(6.2831853f * cutoff * x) / (3.14159265f * x);
        const float window = 0.42f + 0.5f * std::cos(3.14159265f * x / kHalf) + 0.08f * std::cos(6.2831853f * x / kHalf); // Blackman
        sum += taps[k + kHalf] = sinc * window;
    }
    for (float& t : taps) t /= sum;
    const size_t frames = in.size() / channels, outFrames = (frames + factor - 1) / factor;
    std::vector<float> out(outFrames * channels);
    for (size_t o = 0; o < outFrames; ++o)
        for (u32 c = 0; c < channels; ++c) {
            const i64 center = static_cast<i64>(o * factor);
            float acc = 0.0f;
            for (int k = -kHalf; k <= kHalf; ++k) {
                const i64 f = center + k;
                if (f >= 0 && f < static_cast<i64>(frames)) acc += taps[k + kHalf] * in[static_cast<size_t>(f) * channels + c];
            }
            out[o * channels + c] = acc;
        }
    return out;
}

// IMA ADPCM (WAVE_FORMAT_DVI_ADPCM 0x11), the layout miniaudio's WAV reader decodes: per block and channel a 4-byte header
// (first sample, step index), then 4-bit codes, low nibble first, in 4-byte groups per channel (8 samples) when stereo
constexpr int kImaSteps[89] = {7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,    28,
                               31,    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,   118,
                               130,   143,   157,   173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,   494,
                               544,   598,   658,   724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,
                               2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,
                               9493,  10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
constexpr int kImaIndex[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

struct ImaState {
    int predictor = 0, index = 0;
    u8 encode(int sample) {
        int diff = sample - predictor, step = kImaSteps[index], vp = step >> 3;
        u8 code = 0;
        if (diff < 0) code = 8, diff = -diff;
        if (diff >= step) code |= 4, diff -= step, vp += step;
        step >>= 1;
        if (diff >= step) code |= 2, diff -= step, vp += step;
        step >>= 1;
        if (diff >= step) code |= 1, vp += step;
        predictor = std::clamp(predictor + ((code & 8) ? -vp : vp), -32768, 32767);
        index = std::clamp(index + kImaIndex[code & 7], 0, 88);
        return code;
    }
};

std::string encodeImaWav(const std::vector<float>& samples, u32 channels, u32 rate) {
    constexpr u32 kBlockAlignMono = 512; // bytes per channel and block
    const u32 blockAlign = kBlockAlignMono * channels;
    const u32 perBlock = (blockAlign - 4 * channels) * 8 / (4 * channels) + 1; // frames per block
    const size_t frames = samples.size() / channels;
    std::vector<i16> pcm(samples.size());
    for (size_t i = 0; i < samples.size(); ++i) pcm[i] = static_cast<i16>(std::lround(std::clamp(samples[i], -1.0f, 1.0f) * 32767.0f));
    const auto at = [&](size_t frame, u32 c) { return frame < frames ? pcm[frame * channels + c] : 0; };
    std::string data;
    ImaState state[2];
    for (size_t start = 0; start < frames; start += perBlock) {
        const size_t inBlock = std::min<size_t>(perBlock, frames - start);
        for (u32 c = 0; c < channels; ++c) {
            state[c].predictor = at(start, c); // the header sample is the block's first frame
            putU16(data, static_cast<u16>(static_cast<i16>(state[c].predictor)));
            data += static_cast<char>(state[c].index);
            data += '\0';
        }
        const size_t coded = inBlock - 1, groups = (coded + 7) / 8; // 8 frames per 4-byte group and channel
        for (size_t g = 0; g < groups; ++g)
            for (u32 c = 0; c < channels; ++c)
                for (int k = 0; k < 8; k += 2) {
                    const size_t f = start + 1 + g * 8 + k;
                    const u8 lo = state[c].encode(at(f, c)), hi = state[c].encode(at(f + 1, c));
                    data += static_cast<char>(lo | hi << 4);
                }
    }
    std::string out = "RIFF";
    putU32(out, static_cast<u32>(4 + (8 + 20) + (8 + 4) + 8 + data.size() + (data.size() & 1)));
    out += "WAVEfmt ";
    putU32(out, 20);
    putU16(out, 0x11);
    putU16(out, static_cast<u16>(channels));
    putU32(out, rate);
    putU32(out, static_cast<u32>(static_cast<u64>(rate) * blockAlign / perBlock)); // bytes per second
    putU16(out, static_cast<u16>(blockAlign));
    putU16(out, 4);
    putU16(out, 2);
    putU16(out, static_cast<u16>(perBlock));
    out += "fact";
    putU32(out, 4);
    putU32(out, static_cast<u32>(frames));
    out += "data";
    putU32(out, static_cast<u32>(data.size()));
    out += data;
    if (data.size() & 1) out += '\0';
    return out;
}

// A sound for the browser: IMA ADPCM, at most 24 kHz
constexpr u32 kWebAudioRate = 24000;
std::string encodeAdpcm(std::vector<float> samples, u32 channels, u32 rate) {
    const u32 factor = (rate + kWebAudioRate - 1) / kWebAudioRate;
    if (factor > 1) samples = decimate(samples, channels, factor);
    return encodeImaWav(samples, channels, rate / factor);
}

// Interleaved samples -> an Ogg Vorbis file at quality 1..10. The stream serial number is fixed, so the same input gives the same bytes
bool encodeOgg(const std::vector<float>& samples, u32 channels, u32 rate, u32 quality, std::string& out) {
    vorbis_info info;
    vorbis_info_init(&info);
    if (vorbis_encode_init_vbr(&info, static_cast<long>(channels), static_cast<long>(rate),
                               static_cast<float>(std::min(quality, 10u)) / 10.0f) != 0) {
        vorbis_info_clear(&info);
        return false;
    }
    vorbis_comment comment;
    vorbis_comment_init(&comment);
    vorbis_dsp_state dsp;
    vorbis_block block;
    ogg_stream_state stream;
    vorbis_analysis_init(&dsp, &info);
    vorbis_block_init(&dsp, &block);
    ogg_stream_init(&stream, 1);
    out.clear();
    ogg_page page;
    const auto append = [&] {
        out.append(reinterpret_cast<const char*>(page.header), static_cast<size_t>(page.header_len));
        out.append(reinterpret_cast<const char*>(page.body), static_cast<size_t>(page.body_len));
    };
    ogg_packet header, comments, books;
    vorbis_analysis_headerout(&dsp, &comment, &header, &comments, &books);
    ogg_stream_packetin(&stream, &header);
    ogg_stream_packetin(&stream, &comments);
    ogg_stream_packetin(&stream, &books);
    while (ogg_stream_flush(&stream, &page) != 0) append(); // audio starts on a fresh page

    const size_t frames = samples.size() / channels;
    for (size_t at = 0;;) {
        const int n = static_cast<int>(std::min<size_t>(1024, frames - at));
        if (n > 0) {
            float** buffer = vorbis_analysis_buffer(&dsp, n);
            for (int i = 0; i < n; ++i)
                for (u32 c = 0; c < channels; ++c) buffer[c][i] = samples[(at + static_cast<size_t>(i)) * channels + c];
        }
        vorbis_analysis_wrote(&dsp, n); // 0 marks the end of the stream
        while (vorbis_analysis_blockout(&dsp, &block) == 1) {
            vorbis_analysis(&block, nullptr);
            vorbis_bitrate_addblock(&block);
            ogg_packet packet;
            while (vorbis_bitrate_flushpacket(&dsp, &packet) == 1) {
                ogg_stream_packetin(&stream, &packet);
                while (ogg_stream_pageout(&stream, &page) != 0) append();
            }
        }
        if (n == 0) break;
        at += static_cast<size_t>(n);
    }
    while (ogg_stream_flush(&stream, &page) != 0) append();

    ogg_stream_clear(&stream);
    vorbis_block_clear(&block);
    vorbis_dsp_clear(&dsp);
    vorbis_comment_clear(&comment);
    vorbis_info_clear(&info);
    return true;
}

#if MEALKIT_COOK_OPUS
constexpr u32 kOpusRate = 48000;

// To 48 kHz with a windowed sinc. The ratio is exact (phases), so the length in seconds stays the same to half a frame
std::vector<float> resampleForOpus(const std::vector<float>& in, u32 channels, u32 rate) {
    if (rate == kOpusRate) return in;
    const u32 g = std::gcd(rate, kOpusRate), step = rate / g, phases = kOpusRate / g; // in frames per out frame: step / phases
    const double cutoff = 0.5 * std::min(1.0, static_cast<double>(kOpusRate) / rate) * 0.95; // cycles per in frame
    const int half = static_cast<int>(std::ceil(12.0 / cutoff));
    std::vector<float> taps(static_cast<size_t>(phases) * 2 * half);
    for (u32 p = 0; p < phases; ++p) {
        float* row = &taps[static_cast<size_t>(p) * 2 * half];
        double sum = 0.0;
        for (int k = 0; k < 2 * half; ++k) {
            const double x = k - half + 1 - static_cast<double>(p) / phases; // from the wanted place to this in frame
            const double a = 6.283185307179586 * cutoff * x;
            const double sinc = std::fabs(a) < 1e-9 ? 1.0 : std::sin(a) / a;
            const double w = std::fabs(x) >= half ? 0.0 : 0.42 + 0.5 * std::cos(3.141592653589793 * x / half) + 0.08 * std::cos(6.283185307179586 * x / half);
            sum += sinc * w;
            row[k] = static_cast<float>(sinc * w);
        }
        for (int k = 0; k < 2 * half; ++k) row[k] = static_cast<float>(row[k] / sum);
    }
    const u64 frames = in.size() / channels;
    const u64 outFrames = std::max<u64>(1, (frames * phases + step / 2) / step);
    std::vector<float> out(outFrames * channels);
    for (u64 o = 0; o < outFrames; ++o) {
        const u64 at = o * step;
        const i64 first = static_cast<i64>(at / phases) - half + 1;
        const float* row = &taps[static_cast<size_t>(at % phases) * 2 * half];
        for (u32 c = 0; c < channels; ++c) {
            float acc = 0.0f;
            for (int k = 0; k < 2 * half; ++k)
                if (const i64 f = first + k; f >= 0 && f < static_cast<i64>(frames)) acc += row[k] * in[static_cast<size_t>(f) * channels + c];
            out[o * channels + c] = acc;
        }
    }
    return out;
}

// Interleaved samples -> an Ogg Opus file (RFC 7845) in frames of 20 ms. The stream serial number is fixed, so the same input gives the same bytes.
// Pre-skip and the last granule position make the decoded length the one of the input, for loops
bool encodeOpus(const std::vector<float>& source, u32 channels, u32 rate, u32 kbps, std::string& out, std::string& error) {
    const std::vector<float> samples = resampleForOpus(source, channels, rate);
    int status = OPUS_OK;
    OpusEncoder* encoder = opus_encoder_create(static_cast<opus_int32>(kOpusRate), static_cast<int>(channels), OPUS_APPLICATION_AUDIO, &status);
    if (!encoder || status != OPUS_OK) {
        error = "the Opus encoder didn't start";
        return false;
    }
    opus_int32 skip = 0;
    opus_encoder_ctl(encoder, OPUS_SET_BITRATE(static_cast<opus_int32>(kbps) * 1000));
    opus_encoder_ctl(encoder, OPUS_SET_COMPLEXITY(10));
    opus_encoder_ctl(encoder, OPUS_GET_LOOKAHEAD(&skip));

    std::string head = "OpusHead", tags = "OpusTags";
    head += '\1'; // version
    head += static_cast<char>(channels);
    putU16(head, static_cast<u16>(skip));
    putU32(head, rate); // of the source, for information
    putU16(head, 0);    // gain
    head += '\0';       // mono or stereo
    constexpr std::string_view kVendor = "MealKit";
    putU32(tags, static_cast<u32>(kVendor.size()));
    tags += kVendor;
    putU32(tags, 0);

    out.clear();
    ogg_stream_state stream;
    ogg_stream_init(&stream, 1);
    ogg_page page;
    const auto append = [&] {
        out.append(reinterpret_cast<const char*>(page.header), static_cast<size_t>(page.header_len));
        out.append(reinterpret_cast<const char*>(page.body), static_cast<size_t>(page.body_len));
    };
    i64 number = 0;
    const auto packet = [&](unsigned char* data, size_t bytes, i64 granule, bool last) {
        ogg_packet p{};
        p.packet = data;
        p.bytes = static_cast<long>(bytes);
        p.b_o_s = number == 0;
        p.e_o_s = last;
        p.granulepos = granule;
        p.packetno = number++;
        ogg_stream_packetin(&stream, &p); // copies
    };
    for (std::string* each : {&head, &tags}) { // a page of its own for each
        packet(reinterpret_cast<unsigned char*>(each->data()), each->size(), 0, false);
        while (ogg_stream_flush(&stream, &page) != 0) append();
    }
    constexpr u64 kFrame = 960;
    const u64 frames = samples.size() / channels, total = static_cast<u64>(skip) + frames;
    std::vector<float> block(kFrame * channels);
    unsigned char coded[1500];
    bool ok = true;
    for (u64 at = 0; at < total && ok; at += kFrame) {
        for (u64 i = 0; i < kFrame; ++i)
            for (u32 c = 0; c < channels; ++c) block[i * channels + c] = at + i < frames ? samples[(at + i) * channels + c] : 0.0f;
        const opus_int32 bytes = opus_encode_float(encoder, block.data(), static_cast<int>(kFrame), coded, static_cast<opus_int32>(sizeof(coded)));
        ok = bytes > 0;
        if (!ok) break;
        packet(coded, static_cast<size_t>(bytes), static_cast<i64>(std::min(at + kFrame, total)), at + kFrame >= total);
        while (ogg_stream_pageout(&stream, &page) != 0) append();
    }
    while (ogg_stream_flush(&stream, &page) != 0) append();
    ogg_stream_clear(&stream);
    opus_encoder_destroy(encoder);
    if (!ok) error = "the Opus encoder failed";
    return ok;
}
#endif

// The game's own library decides (audio 0.1.13). A template, so that an older audio module still compiles
template <class Audio>
bool playsOpus() {
    if constexpr (requires { Audio::playsOpus(); }) return Audio::playsOpus();
    else return false;
}
#if MEALKIT_HAS_AUDIO
using GameAudio = audio::Engine;
#else
struct GameAudio {};
#endif

// PNG "mkSz" chunk (ancillary, private, safe to copy): the picture's size before the browser cook halved it, as two big-endian
// u32 (width, height). render::SpriteTextures reports that size, so sprites sized from their texture keep their size on screen
u32 crc32(const unsigned char* p, size_t n, u32 crc = 0xFFFFFFFFu) {
    for (size_t i = 0; i < n; ++i) {
        crc ^= p[i];
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc;
}
void putBe32(std::string& out, u32 v) {
    for (int i = 3; i >= 0; --i) out += static_cast<char>((v >> (8 * i)) & 0xFF);
}

// Half the pixels per side (2x2 average with alpha weighting, so transparent pixels' colour doesn't bleed into edges), written
// as PNG with the original size in mkSz. tempFile is a scratch path. false to keep the original
bool halfPng(const std::string& file, const std::string& tempFile, std::string& out) {
    Image src;
    if (!loadImage(file, 0, src) || src.width < 2 || src.height < 2) return false;
    Image dst;
    dst.width = (src.width + 1) / 2;
    dst.height = (src.height + 1) / 2;
    dst.rgba.resize(static_cast<size_t>(dst.width) * dst.height * 4);
    for (u32 y = 0; y < dst.height; ++y)
        for (u32 x = 0; x < dst.width; ++x) {
            u32 alpha = 0, n = 0, color[3] = {};
            for (u32 sy = y * 2; sy < std::min(y * 2 + 2, src.height); ++sy)
                for (u32 sx = x * 2; sx < std::min(x * 2 + 2, src.width); ++sx) {
                    const u8* p = &src.rgba[(static_cast<size_t>(sy) * src.width + sx) * 4];
                    for (int c = 0; c < 3; ++c) color[c] += p[c] * p[3];
                    alpha += p[3];
                    ++n;
                }
            u8* q = &dst.rgba[(static_cast<size_t>(y) * dst.width + x) * 4];
            for (int c = 0; c < 3; ++c) q[c] = static_cast<u8>(alpha ? (color[c] + alpha / 2) / alpha : 0);
            q[3] = static_cast<u8>((alpha + n / 2) / n);
        }
    std::string png;
    const bool written = savePng(tempFile, dst) && readTextFile(tempFile, png);
    std::remove(tempFile.c_str());
    if (!written || png.size() < 33 || png.compare(12, 4, "IHDR") != 0) return false;
    std::string chunk;
    putBe32(chunk, 8);
    chunk += "mkSz";
    putBe32(chunk, src.width);
    putBe32(chunk, src.height);
    putBe32(chunk, crc32(reinterpret_cast<const unsigned char*>(chunk.data() + 4), 12) ^ 0xFFFFFFFFu);
    out = png.substr(0, 33) + chunk + png.substr(33); // right after IHDR
    return true;
}

// Runs work(i) for i in [0, count) on all cores
template <class F>
void parallelFor(size_t count, F&& work) {
    std::atomic<size_t> next{0};
    const unsigned threads = std::max(1u, std::min<unsigned>(std::thread::hardware_concurrency(), 16));
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < threads; ++t)
        pool.emplace_back([&] {
            for (size_t i; (i = next++) < count;) work(i);
        });
    for (std::thread& t : pool) t.join();
}

const char* targetName(CookTarget target) { return target == CookTarget::Web ? "web" : target == CookTarget::Android ? "android" : target == CookTarget::Ios ? "ios" : "desktop"; }

f64 megabytes(u64 bytes) { return static_cast<f64>(bytes) / (1024.0 * 1024.0); }

} // namespace

bool encodeSound(const std::string& wav, const SoundCodec& codec, std::string& out, std::string& error) {
    if (codec.kind == SoundCodec::Kind::Keep) {
        out = wav;
        return true;
    }
    std::vector<float> samples;
    u32 channels = 0, rate = 0;
    if (!decodeWav(wav, samples, channels, rate) || samples.empty()) {
        error = "not a plain PCM or float WAV with one or two channels";
        return false;
    }
    switch (codec.kind) {
    case SoundCodec::Kind::Adpcm: out = encodeAdpcm(std::move(samples), channels, rate); return true;
    case SoundCodec::Kind::Vorbis:
        if (encodeOgg(samples, channels, rate, codec.value, out)) return true;
        error = "Vorbis can't encode " + std::to_string(rate) + " Hz at quality " + std::to_string(codec.value);
        return false;
    case SoundCodec::Kind::Opus:
#if MEALKIT_COOK_OPUS
        return encodeOpus(samples, channels, rate, codec.value, out, error);
#else
        error = "this engine has no Opus encoder";
        return false;
#endif
    case SoundCodec::Kind::Keep: break;
    }
    return false;
}

bool cookGame(const std::string& outPack, CookTarget target) {
    const bool web = target == CookTarget::Web;
    if (!render::setMobileTextures(target == CookTarget::Android || target == CookTarget::Ios)) {
        MEALKIT_WARN("Cook: this build can't make ASTC textures for phones (MKRHI_ASTC)");
        return false;
    }
    const std::string projectFile = findAsset(kProjectFileName);
    if (projectFile.empty()) {
        MEALKIT_WARN("Cook: %s not found", kProjectFileName);
        return false;
    }
    const std::string projectDir = parentDirectory(projectFile);
    ProjectFile project;
    std::string error;
    if (!loadProjectFile(projectFile, project, &error)) {
        MEALKIT_WARN("Cook: %s: %s", projectFile.c_str(), error.c_str());
        return false;
    }

    // Every asset (paths relative to assets, module assets as modules/<name>/...)
    std::vector<std::string> all;
    walk(projectDir + "/assets", "", all);
    for (const std::string& m : listDirectories(projectDir + "/modules"))
        if (directoryExists(projectDir + "/modules/" + m + "/assets")) walk(projectDir + "/modules/" + m + "/assets", "modules/" + m + "/", all);
    const std::set<std::string> exists(all.begin(), all.end());

    std::set<std::string> reached;
    std::deque<std::string> queue;
    const auto reach = [&](const std::string& p, const char* from) {
        if (exists.count(p)) {
            if (reached.insert(p).second) queue.push_back(p);
            return true;
        }
        bool folder = false; // packInclude folders
        for (const std::string& f : all)
            if (startsWith(f, p + "/")) {
                folder = true;
                if (reached.insert(f).second) queue.push_back(f);
            }
        if (!folder && from) MEALKIT_WARN("Cook: %s names %s, which is not under assets/", from, p.c_str());
        return folder;
    };
    // Files only a source module's code knows: nothing here can tell which are used. Its module.txt goes along, so the shipped game finds the
    // same folders for its content hash
    const std::vector<std::string> moduleFolders = moduleKindFolders();
    const auto ofModule = [&](const std::string& p) {
        return std::any_of(moduleFolders.begin(), moduleFolders.end(), [&](const std::string& m) { return startsWith(p, m + "/") || startsWith(p, "modules/" + m + "/" + m + "/"); });
    };
    for (const std::string& f : all)
        if (alwaysPacked(f) || ofModule(f) || startsWith(f, "rules/")) reach(f, nullptr); // rules/: main.luau and what it requires
    reach(project.settings.scene, "the start scene");
    std::vector<std::string> listed;
    words(project.settings.scenes, listed);
    for (const std::string& s : listed) reach(s, "scenes");
    listed.clear();
    for (const std::string& w : entries(project.settings.packInclude)) reach(startsWith(w, "assets/") ? w.substr(7) : w, "packInclude");
    // packFolders files (paths relative to the project); assets their text names are reached like any other reference
    std::set<std::string> extra;
    for (const std::string& m : moduleFolders) extra.insert("modules/" + m + "/module.txt");
    for (const std::string& folder : entries(project.settings.packFolders)) {
        if (!packableFolder(folder) || !directoryExists(projectDir + "/" + folder)) {
            MEALKIT_WARN("Cook: packFolders names %s, which is not a project folder outside assets/, build/ and export/", folder.c_str());
            continue;
        }
        std::vector<std::string> files;
        walk(projectDir + "/" + folder, folder + "/", files);
        extra.insert(files.begin(), files.end());
    }
    for (const std::string& p : extra) {
        std::string text;
        if (binary(p) || !readTextFile(projectDir + "/" + p, text)) continue;
        std::vector<std::string> refs;
        words(text, refs);
        for (const std::string& r : refs) reach(r, nullptr);
    }
    // Sound codecs. Without the settings the bytes are those of shippedSoundQuality, and ADPCM for browsers
    const u32 quality = std::min(project.settings.shippedSoundQuality, 10u);
    const SoundCodec usual = web ? SoundCodec{SoundCodec::Kind::Adpcm, 0} : quality > 0 ? SoundCodec{SoundCodec::Kind::Vorbis, quality} : SoundCodec{};
    SoundCodec platformCodec = usual;
    {
        const std::string& own = web ? project.settings.soundCodecWeb : target == CookTarget::Android ? project.settings.soundCodecAndroid : project.settings.soundCodecDesktop;
        const std::string& text = target == CookTarget::Android && own.empty() ? project.settings.soundCodecDesktop : own;
        if (!text.empty() && !parseSoundCodec(text, platformCodec)) {
            MEALKIT_WARN("Cook: the sound codec for %s is '%s': none, vorbis 1-10, opus 16-256 or adpcm", targetName(target), text.c_str());
            return false;
        }
    }
    std::string soundEvents; // every .events file

    const std::vector<std::string> voiceLanguages = entries(project.settings.voiceLanguages);
    std::set<std::string> uiImages; // named by a .ui file: stay PNGs, the UI unpacks its images anyway
    while (!queue.empty()) {
        const std::string p = queue.front();
        queue.pop_front();
        if (endsWith(p, ".glb") || endsWith(p, ".gltf") || endsWith(p, ".vrm")) { // only the import settings beside a model name its animation and material files, what it holds and its trails' pictures
            const std::string settings = projectDir + "/" + assetFilePath(p) + asset::kImportSuffix;
            std::string text;
            std::vector<std::string> problems; // importing the model reports them
            if (fileExists(settings) && readTextFile(settings, text)) {
                const asset::ImportOptions options = asset::readImportOptions(text, settings, problems);
                for (const std::string& a : options.animations) reach(a, (p + asset::kImportSuffix).c_str());
                for (const asset::ImportMaterial& m : options.materials) reach(m.file, (p + asset::kImportSuffix).c_str());
                for (const asset::ImportEffect& e : options.effects) {
                    if (!e.model.empty()) reach(e.model, (p + asset::kImportSuffix).c_str());
                    if (!e.picture.empty()) reach(e.picture, (p + asset::kImportSuffix).c_str());
                }
            }
        }
        if (binary(p) || endsWith(p, ".gltf")) continue;
        if (endsWith(p, ".scene")) reach(asset::navMeshFileFor(fileStem(p)), nullptr); // no text names it: it goes by the scene's name
        std::string text;
        if (!readTextFile(projectDir + "/" + assetFilePath(p), text)) continue;
        std::vector<std::string> refs;
        words(text, refs);
        if (endsWith(p, ".events")) {
            eventFileNames(text, refs);
            soundEvents += text + "\n";
            for (const std::string& missing : missingClips(text, all, voiceLanguages))
                MEALKIT_WARN("Cook: %s, %s is not under assets/, or in none of the languages of voiceLanguages (a file name with a space needs a line of its own: clip <id> <file>)", p.c_str(), missing.c_str());
        }
        addVoiceFiles(all, voiceLanguages, refs);
        if (asset::MaterialInstance m; endsWith(p, asset::kMaterialInstanceSuffix) && asset::parseMaterialInstance(text, m, error)) // packed compressed, below
            for (const asset::MaterialPicture& picture : asset::kMaterialPictures)
                if (const auto& own = m.*picture.path) std::erase(refs, *own);
        if (endsWith(p, ".ui")) uiImages.insert(refs.begin(), refs.end());
        for (const std::string& r : refs) reach(r, nullptr);
    }

    std::map<std::string, std::string> webBytes; // asset → bytes to pack instead of the file: webHalfTextures PNGs at half size
    std::map<std::string, std::string> soundBytes; // asset → bytes to pack instead of the WAV, under the same path (the decoder goes by content)
    {
        std::vector<std::string> jobs, messages;
        std::vector<SoundCodec> codecs;
        const SoundCodec musicCodec = platformCodec.kind == SoundCodec::Kind::Opus ? usual : platformCodec;
        const std::map<std::string, SoundCodec> special = clipCodecs(soundEvents, all, platformCodec, musicCodec, messages);
        for (const std::string& m : messages) MEALKIT_WARN("Cook: %s", m.c_str());
        size_t opus = 0;
        for (const std::string& p : reached) {
            if (!endsWith(p, ".wav")) continue;
            const auto at = special.find(p);
            const SoundCodec codec = at == special.end() ? platformCodec : at->second;
            if (codec.kind == SoundCodec::Kind::Keep) continue;
            opus += codec.kind == SoundCodec::Kind::Opus;
            jobs.push_back(p);
            codecs.push_back(codec);
        }
        if (opus && !playsOpus<GameAudio>()) {
            MEALKIT_WARN("Cook: %zu sound file(s) are to be Opus, which this game can't play. In its CMakeLists.txt, after mealkit_add_game: "
                         "if(TARGET mealkit_audio_opus) target_link_libraries(${game_target} PRIVATE mealkit_audio_opus) endif()", opus);
            return false;
        }
        std::vector<std::string> results(jobs.size());
        std::vector<char> done(jobs.size(), 0);
        std::vector<u64> sizes(jobs.size(), 0);
        parallelFor(jobs.size(), [&](size_t i) {
            std::string bytes;
            if (!readTextFile(projectDir + "/" + assetFilePath(jobs[i]), bytes)) return;
            sizes[i] = bytes.size();
            std::string why; // another kind of WAV goes in as it is
            done[i] = encodeSound(bytes, codecs[i], results[i], why) && results[i].size() < bytes.size();
        });
        struct Total {
            size_t files = 0;
            u64 before = 0, after = 0;
        };
        std::map<std::string, Total> totals; // by codec
        std::vector<std::pair<u64, size_t>> largest; // packed size, job
        for (size_t i = 0; i < jobs.size(); ++i) {
            largest.emplace_back(done[i] ? results[i].size() : sizes[i], i);
            if (!done[i]) continue;
            Total& t = totals[soundCodecText(codecs[i])];
            ++t.files;
            t.before += sizes[i];
            t.after += results[i].size();
        }
        for (const auto& [codec, t] : totals)
            MEALKIT_INFO("Cook (%s): %zu of %zu WAV files as %s, %.1f MB -> %.1f MB", targetName(target), t.files, jobs.size(), codec.c_str(), megabytes(t.before), megabytes(t.after));
        std::sort(largest.begin(), largest.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });
        if (largest.size() > 10) largest.resize(10);
        for (const auto& [bytes, i] : largest)
            MEALKIT_INFO("Cook (%s):   %8.2f MB  %s  %s", targetName(target), megabytes(bytes), done[i] ? soundCodecText(codecs[i]).c_str() : "as it is", jobs[i].c_str());
        for (size_t i = 0; i < jobs.size(); ++i)
            if (done[i]) soundBytes[jobs[i]] = std::move(results[i]);
    }
    // compressedSprites PNGs as BC7 (phones: ASTC) under the same path (render::SpriteTextures goes by content). Not for browsers, which
    // download the pack and may lack BC7
    std::map<std::string, std::string> spriteBytes;
    if (render::setCompressedSprites(project.settings.compressedSprites); !web && !project.settings.compressedSprites.empty()) {
        std::vector<std::string> jobs;
        for (const std::string& p : reached)
            if (endsWith(p, ".png") && render::isCompressedSprite(p) && !uiImages.count(p)) jobs.push_back(p);
        std::vector<std::string> results(jobs.size()), errors(jobs.size());
        std::vector<char> done(jobs.size(), 0);
        std::vector<u64> sizes(jobs.size(), 0);
        parallelFor(jobs.size(), [&](size_t i) {
            std::string png;
            if (!readTextFile(projectDir + "/" + assetFilePath(jobs[i]), png)) return; // the pack loop reports it
            sizes[i] = png.size();
            done[i] = render::compressedSpriteBytes(png, results[i], errors[i]);
        });
        u64 before = 0, after = 0;
        for (size_t i = 0; i < jobs.size(); ++i) {
            if (!errors[i].empty()) MEALKIT_WARN("Cook: %s %s (packed as PNG)", jobs[i].c_str(), errors[i].c_str());
            if (!done[i]) continue;
            before += sizes[i];
            after += results[i].size();
            spriteBytes[jobs[i]] = std::move(results[i]);
        }
        MEALKIT_INFO("Cook: %zu of %zu sprite images compressed, %.1f MB of PNG -> %.1f MB before packing", spriteBytes.size(), jobs.size(),
                     static_cast<double>(before) / (1024.0 * 1024.0), static_cast<double>(after) / (1024.0 * 1024.0));
    }
    if (web) {
        std::vector<std::string> halves;
        for (const std::string& w : entries(project.settings.webHalfTextures)) halves.push_back(startsWith(w, "assets/") ? w.substr(7) : w);
        std::vector<std::string> jobs;
        for (const std::string& p : reached) {
            const bool half = endsWith(p, ".png") &&
                              std::any_of(halves.begin(), halves.end(), [&](const std::string& h) { return p == h || startsWith(p, h + "/"); });
            if (half) jobs.push_back(p);
        }
        if (const std::string folder = parentDirectory(outPack); !folder.empty()) createDirectories(folder); // scratch PNGs go beside the pack
        std::vector<std::string> results(jobs.size());
        std::vector<char> done(jobs.size(), 0);
        std::vector<u64> sizes(jobs.size(), 0);
        parallelFor(jobs.size(), [&](size_t i) {
            const std::string file = projectDir + "/" + assetFilePath(jobs[i]);
            std::string bytes;
            if (!readTextFile(file, bytes)) return;
            sizes[i] = bytes.size();
            done[i] = halfPng(file, outPack + "." + std::to_string(i) + ".tmp.png", results[i]) && results[i].size() < bytes.size();
        });
        u64 before = 0, after = 0;
        for (size_t i = 0; i < jobs.size(); ++i) {
            if (!done[i]) continue;
            before += sizes[i];
            after += results[i].size();
            webBytes[jobs[i]] = std::move(results[i]);
        }
        MEALKIT_INFO("Cook (web): %zu of %zu PNG files made smaller, %.1f MB -> %.1f MB", webBytes.size(), jobs.size(),
                     static_cast<double>(before) / (1024.0 * 1024.0), static_cast<double>(after) / (1024.0 * 1024.0));
    }

    // Browser chunks: chunk number per asset from webChunks (numbered by the order listed, then by subfolder name)
    std::map<std::string, u32> chunkOf; // asset → chunk
    std::map<std::string, u32> chunkIds; // chunk name → number
    if (web)
        for (std::string w : entries(project.settings.webChunks)) {
            if (startsWith(w, "assets/")) w = w.substr(7);
            const bool each = endsWith(w, "/*");
            if (each) w.resize(w.size() - 2);
            if (w.empty()) continue;
            for (const std::string& p : reached) {
                if (chunkOf.count(p) || !(each ? startsWith(p, w + "/") : p == w || startsWith(p, w + "/"))) continue;
                std::string name = fileName(w);
                if (each) {
                    const std::string rest = p.substr(w.size() + 1);
                    const size_t slash = rest.find('/');
                    if (slash == std::string::npos) continue; // a file directly in the folder stays in the pack
                    name = rest.substr(0, slash);
                }
                const auto id = chunkIds.emplace(name, static_cast<u32>(chunkIds.size() + 1)).first->second;
                chunkOf[p] = id;
            }
        }

    // Cook and pack
    PackWriter pack;
    u32 failed = 0;
    // What the packed models give their surface shaders: texture paths are only known per material
    std::map<std::string, std::vector<asset::SurfaceValue>> surfaceValues; // by shader name
    std::map<std::string, std::string> materialPictures;
    for (const std::string& p : reached) {
        const std::string packed = assetFilePath(p);
        const auto chunkIt = chunkOf.find(p);
        const u32 chunk = chunkIt == chunkOf.end() ? 0 : chunkIt->second;
        const std::string file = projectDir + "/" + packed;
        if (convertible(p)) {
            std::vector<CookedEntry> cooked;
            if (!cookSource(file, cooked, error)) {
                MEALKIT_WARN("Cook: %s: %s", p.c_str(), error.c_str());
                ++failed;
                continue;
            }
            for (CookedEntry& e : cooked) {
                if (asset::CookedModel model; e.suffix == asset::kCookedModelSuffix && asset::readCookedModel(e.bytes, model, error))
                    for (const asset::MaterialNotes& note : model.notes)
                        if (!note.surface.empty())
                            surfaceValues[note.surface].insert(surfaceValues[note.surface].end(), note.surfaceValues.begin(), note.surfaceValues.end());
                pack.add(packed + e.suffix, e.bytes, e.compress, chunk);
            }
            continue;
        }
        if (const auto it = webBytes.find(p); it != webBytes.end()) {
            pack.add(packed, it->second, false, chunk); // PNGs don't shrink further
            continue;
        }
        if (const auto it = soundBytes.find(p); it != soundBytes.end()) {
            pack.add(packed, it->second, false, chunk);
            continue;
        }
        if (const auto it = spriteBytes.find(p); it != spriteBytes.end()) {
            pack.add(packed, it->second, true, chunk);
            spriteBytes.erase(it); // the pack holds a copy, and there can be gigabytes
            continue;
        }
        std::string bytes;
        if (!readTextFile(file, bytes)) {
            MEALKIT_WARN("Cook: cannot read %s", file.c_str());
            ++failed;
            continue;
        }
        if (endsWith(p, asset::kMaterialInstanceSuffix) && !cookMaterialPictures(projectDir, bytes, false, materialPictures, error)) {
            MEALKIT_WARN("Cook: %s: %s", p.c_str(), error.c_str());
            ++failed;
        }
        const bool compressed = endsWith(p, ".png") || endsWith(p, ".jpg") || endsWith(p, ".jpeg") || endsWith(p, ".ogg");
        pack.add(packed, bytes, !compressed, chunk);
    }
    for (const auto& [packed, bytes] : materialPictures) pack.add(packed, bytes);
    // Surface shaders: named inside models (mealkit_surface), so all of them ship, compiled. A broken one fails the cook
    if (!web) {
        const std::string shaders = projectDir + "/assets/shaders";
        for (const std::string& f : listFiles(shaders)) {
            if (endsWith(f, render::kParticleShaderSuffix)) { // named in effects
                std::string cooked;
                if (!render::cookParticleShader(shaders + "/" + f, cooked, error)) {
                    MEALKIT_WARN("Cook: assets/shaders/%s: %s", f.c_str(), error.c_str());
                    return false;
                }
                pack.add("assets/shaders/" + f + render::kCookedParticleSuffix, cooked);
                continue;
            }
            if (!endsWith(f, ".surface.hlsl")) continue;
            std::string cooked;
            if (!render::cookSurfaceShader(shaders + "/" + f, cooked, error)) {
                MEALKIT_WARN("Cook: assets/shaders/%s: %s", f.c_str(), error.c_str());
                return false;
            }
            pack.add("assets/shaders/" + f + render::kCookedSurfaceSuffix, cooked);
            // Its texture parameters: the file's defaults and what materials chose, compressed like model textures
            std::string source;
            std::vector<render::SurfaceParam> params;
            readTextFile(shaders + "/" + f, source);
            if (!render::parseSurfaceParams(source, f, params, error)) continue; // the compile above reported it
            const std::vector<asset::SurfaceValue>& values = surfaceValues[f.substr(0, f.size() - std::string_view(".surface.hlsl").size())];
            for (const render::SurfaceParam& p : params) {
                if (!p.texture) continue;
                std::set<std::string> paths;
                if (!p.path.empty()) paths.insert(p.path);
                for (const asset::SurfaceValue& v : values)
                    if (v.name == p.name && !v.path.empty()) paths.insert(v.path);
                for (const std::string& path : paths) {
                    std::string image;
                    asset::CompressedTexture texture;
                    if (!readTextFile(projectDir + "/assets/" + path, image) ||
                        !render::loadCompressedTexture(image.data(), image.size(), p.usage, texture, error)) {
                        MEALKIT_WARN("Cook: assets/%s (texture of %s): %s", path.c_str(), f.c_str(), error.empty() ? "cannot read" : error.c_str());
                        return false;
                    }
                    pack.add("assets/" + render::cookedTexturePath(path, p.usage), render::compressedTextureBytes(texture));
                }
            }
        }
    }
    for (const std::string& p : extra) {
        std::string bytes;
        if (!readTextFile(projectDir + "/" + p, bytes)) {
            MEALKIT_WARN("Cook: cannot read %s", p.c_str());
            ++failed;
            continue;
        }
        const bool compressed = endsWith(p, ".png") || endsWith(p, ".jpg") || endsWith(p, ".jpeg") || endsWith(p, ".ogg");
        pack.add(p, bytes, !compressed);
    }
    // Project settings without the dev PC lines (like the old Export copy)
    {
        std::string text, kept;
        readTextFile(projectFile, text);
        for (size_t pos = 0; pos < text.size();) {
            size_t end = text.find('\n', pos);
            if (end == std::string::npos) end = text.size();
            const std::string_view line = std::string_view(text).substr(pos, end - pos);
            const size_t start = line.find_first_not_of(" \t");
            const std::string_view key = start == std::string_view::npos ? std::string_view() : line.substr(start, line.find_first_of(" \t=", start) - start);
            if (key != "engine" && key != "engineVersion") (kept += line) += '\n';
            pos = end + 1;
        }
        pack.add(kProjectFileName, kept);
    }

    // Asset paths in code that weren't reached (opened by path string: add them to packInclude)
    std::vector<std::string> sources;
    for (const char* dir : {"source", "samples"}) sourceFiles(projectDir + "/" + dir, sources);
    for (const std::string& m : listDirectories(projectDir + "/modules")) sourceFiles(projectDir + "/modules/" + m + "/source", sources);
    std::set<std::string> warned;
    for (const std::string& s : sources) {
        std::string text;
        if (!readTextFile(s, text)) continue;
        std::vector<std::string> found;
        literals(text, found);
        for (const std::string& f : found)
            if (exists.count(f) && !reached.count(f) && warned.insert(f).second)
                MEALKIT_WARN("Cook: %s names assets/%s, which nothing else references - not packed (add it to packInclude in "
                             "Project Settings)", s.c_str(), f.c_str());
    }

    if (!pack.write(outPack, error)) {
        MEALKIT_WARN("Cook: %s", error.c_str());
        return false;
    }
    char hash[24];
    std::snprintf(hash, sizeof(hash), "%016llx", static_cast<unsigned long long>(pack.contentHash()));
    std::string manifest = "# MealKit pack manifest (written by --cook)\ncontent " + std::string(hash) + "\nfiles " +
                           std::to_string(pack.count()) + "\n";
    for (const std::string& p : reached) manifest += "asset " + p + "\n";
    for (const std::string& p : extra) manifest += "file " + p + "\n";
    writeTextFile(outPack + ".txt", manifest);
    MEALKIT_INFO("Cook: %zu of %zu assets -> %s (%zu entries, %.1f MB before compression, content %s)%s", reached.size(), all.size(),
                 outPack.c_str(), pack.count(), static_cast<double>(pack.bytes()) / (1024.0 * 1024.0), hash,
                 failed ? " - some assets failed, see above" : "");
    if (!chunkIds.empty())
        MEALKIT_INFO("Cook (web): %zu of the assets in %zu chunk files beside the pack (webChunks)", chunkOf.size(), chunkIds.size());
    return true;
}

// mealkit_modcook <mod folder>: writes the cooked siblings of the glTF, glb, vrm and HDR files under <folder>/assets ("tree.glb" -> "tree.glb.mkmodel", ".mkcam";
// "sky.hdr" -> "sky.hdr.mkenv"), which --make-mod packs in place of the sources. A sibling at least as new as its source is left alone
int runCookMod(const std::string& folderIn) {
    std::string folder = folderIn;
    std::replace(folder.begin(), folder.end(), '\\', '/');
    while (folder.size() > 1 && folder.back() == '/') folder.pop_back();
    if (!directoryExists(folder + "/assets")) {
        MEALKIT_ERROR("ModCook: %s has no assets/ folder", folder.c_str());
        return 1;
    }
    std::vector<std::string> files;
    walk(folder + "/assets", "assets/", files);
    size_t made = 0, current = 0, failed = 0;
    for (const std::string& rel : files) {
        if (endsWith(rel, asset::kMaterialInstanceSuffix)) { // its pictures, every time: unchanged ones come from the cache
            std::map<std::string, std::string> pictures;
            std::string text, error = "cannot read the file";
            bool ok = readTextFile(folder + "/" + rel, text) && cookMaterialPictures(folder, text, true, pictures, error);
            for (const auto& [packed, bytes] : pictures)
                if (ok && !writeTextFile(folder + "/" + packed, bytes)) ok = false, error = "cannot write " + packed;
            if (!ok) MEALKIT_ERROR("ModCook: %s: %s", rel.c_str(), error.c_str()), ++failed;
            else if (!pictures.empty()) ++made;
            continue;
        }
        if (!convertible(rel)) continue;
        const std::string file = folder + "/" + rel;
        bool upToDate = false; // a model has a .mkmodel, camera clips a .mkcam, a glTF with both has both
        for (const char* suffix : {asset::kCookedEnvironmentSuffix, asset::kCookedModelSuffix, asset::kCookedCameraSuffix})
            if (fileExists(file + suffix) && fileWriteTime(file + suffix) >= fileWriteTime(file)) upToDate = true;
        // Import settings are baked into the cooked model: newer ones, or ones deleted since, cook it again
        if (const std::string cookedModel = file + asset::kCookedModelSuffix; upToDate && fileExists(cookedModel)) {
            const std::string settings = file + asset::kImportSuffix;
            std::string bytes, ignored;
            asset::CookedModel model;
            if (!readTextFile(cookedModel, bytes) || !asset::readCookedModel(bytes, model, ignored)) upToDate = false; // also one of an earlier engine's format
            else if (fileExists(settings)) upToDate = fileWriteTime(cookedModel) >= fileWriteTime(settings);
            else upToDate = model.collision.kind == asset::CollisionKind::Hull && model.scale == 1.0f && model.attachPoints.empty() && model.animations.empty() && model.instances.empty();
        }
        if (upToDate) {
            ++current;
            continue;
        }
        std::vector<CookedEntry> cooked;
        std::string error;
        if (!cookSource(file, cooked, error)) {
            MEALKIT_ERROR("ModCook: %s: %s", rel.c_str(), error.c_str());
            ++failed;
            continue;
        }
        for (const CookedEntry& e : cooked) {
            if (!writeTextFile(file + e.suffix, e.bytes)) {
                MEALKIT_ERROR("ModCook: cannot write %s%s", rel.c_str(), e.suffix.c_str());
                ++failed;
            }
        }
        ++made;
    }
    MEALKIT_INFO("ModCook: %zu file(s) cooked, %zu already up to date%s", made, current, failed ? ", some failed (see above)" : "");
    if (made + current == 0 && failed == 0) MEALKIT_INFO("ModCook: nothing to cook: no .glb, .gltf, .vrm or .hdr under %s/assets", folder.c_str());
    return failed ? 1 : 0;
}

#else

bool encodeSound(const std::string&, const SoundCodec&, std::string&, std::string& error) {
    error = "encoding needs a development build";
    return false;
}

bool cookGame(const std::string&, CookTarget) {
    MEALKIT_WARN("--cook needs a development build (build.bat), shipping builds don't read source assets");
    return false;
}

int runCookMod(const std::string&) {
    MEALKIT_ERROR("ModCook needs a development build: shipping builds don't read glTF or HDR files");
    return 1;
}

#endif

} // namespace mealkit::game
