#include "mealkit/game/Cook.h"

#include "mealkit/game/ModPack.h"

#include "mealkit/asset/Cooked.h"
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

#if MEALKIT_ASSET_IMPORT
#include <vorbis/vorbisenc.h>
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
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
    for (const char* ext : {".glb", ".png", ".jpg", ".jpeg", ".wav", ".ogg", ".hdr", ".otf", ".ttf", ".mkprobe", ".bin", ".cube"})
        if (endsWith(p, ext)) return true;
    return false;
}

// A source the cook step converts: glTF/glb (a model, camera clips or both) and Radiance HDR (an environment). Each result is an entry
// "<source path><suffix>" (asset/Cooked.h); shared by cookGame and the mod cook (runCookMod)
struct CookedEntry {
    std::string suffix, bytes;
    bool compress = true; // RGB9E5 texels barely compress
};
bool convertible(std::string_view p) { return endsWith(p, ".glb") || endsWith(p, ".gltf") || endsWith(p, ".hdr"); }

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

// A WAV for the browser: IMA ADPCM, at most 24 kHz. false to keep the original (not plain PCM/float, or not smaller)
constexpr u32 kWebAudioRate = 24000;
bool webWav(const std::string& bytes, std::string& out) {
    std::vector<float> samples;
    u32 channels = 0, rate = 0;
    if (!decodeWav(bytes, samples, channels, rate) || samples.empty()) return false;
    const u32 factor = (rate + kWebAudioRate - 1) / kWebAudioRate;
    if (factor > 1) samples = decimate(samples, channels, factor);
    out = encodeImaWav(samples, channels, rate / factor);
    return out.size() < bytes.size();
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

// A WAV for the desktop pack: Ogg Vorbis. false to keep the original (not plain PCM/float, or not smaller)
bool oggWav(const std::string& bytes, u32 quality, std::string& out) {
    std::vector<float> samples;
    u32 channels = 0, rate = 0;
    if (!decodeWav(bytes, samples, channels, rate) || samples.empty()) return false;
    return encodeOgg(samples, channels, rate, quality, out) && out.size() < bytes.size();
}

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

} // namespace

bool cookGame(const std::string& outPack, bool web) {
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
        if (alwaysPacked(f) || ofModule(f)) reach(f, nullptr);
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
    const std::vector<std::string> voiceLanguages = entries(project.settings.voiceLanguages);
    std::set<std::string> uiImages; // named by a .ui file: stay PNGs, the UI unpacks its images anyway
    while (!queue.empty()) {
        const std::string p = queue.front();
        queue.pop_front();
        if (binary(p) || endsWith(p, ".gltf")) continue;
        std::string text;
        if (!readTextFile(projectDir + "/" + assetFilePath(p), text)) continue;
        std::vector<std::string> refs;
        words(text, refs);
        if (endsWith(p, ".events")) {
            eventFileNames(text, refs);
            for (const std::string& missing : missingClips(text, all, voiceLanguages))
                MEALKIT_WARN("Cook: %s, %s is not under assets/, or in none of the languages of voiceLanguages (a file name with a space needs a line of its own: clip <id> <file>)", p.c_str(), missing.c_str());
        }
        addVoiceFiles(all, voiceLanguages, refs);
        if (endsWith(p, ".ui")) uiImages.insert(refs.begin(), refs.end());
        for (const std::string& r : refs) reach(r, nullptr);
    }

    // Browser cook: WAVs as IMA ADPCM at 24 kHz, webHalfTextures PNGs at half size (all cores; the pack loop below takes the results)
    std::map<std::string, std::string> webBytes; // asset → bytes to pack instead of the file
    std::map<std::string, std::string> oggBytes; // asset → Ogg bytes to pack instead of the WAV
    // Desktop cook: WAVs as Ogg Vorbis under the same path (the decoder goes by content, not by name)
    if (const u32 quality = project.settings.shippedSoundQuality; !web && quality > 0) {
        std::vector<std::string> jobs;
        for (const std::string& p : reached)
            if (endsWith(p, ".wav")) jobs.push_back(p);
        std::vector<std::string> results(jobs.size());
        std::vector<char> done(jobs.size(), 0);
        std::vector<u64> sizes(jobs.size(), 0);
        parallelFor(jobs.size(), [&](size_t i) {
            std::string bytes;
            if (!readTextFile(projectDir + "/" + assetFilePath(jobs[i]), bytes)) return;
            sizes[i] = bytes.size();
            done[i] = oggWav(bytes, quality, results[i]);
        });
        u64 before = 0, after = 0;
        size_t made = 0;
        for (size_t i = 0; i < jobs.size(); ++i) {
            if (!done[i]) continue;
            ++made;
            before += sizes[i];
            after += results[i].size();
            oggBytes[jobs[i]] = std::move(results[i]);
        }
        MEALKIT_INFO("Cook: %zu of %zu WAV files as Ogg Vorbis q%u, %.1f MB -> %.1f MB", made, jobs.size(), quality,
                     static_cast<double>(before) / (1024.0 * 1024.0), static_cast<double>(after) / (1024.0 * 1024.0));
    }
    // Desktop cook: compressedSprites PNGs as BC7 under the same path (render::SpriteTextures goes by content). Not for browsers, which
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
        MEALKIT_INFO("Cook: %zu of %zu sprite images as BC7, %.1f MB of PNG -> %.1f MB before packing", spriteBytes.size(), jobs.size(),
                     static_cast<double>(before) / (1024.0 * 1024.0), static_cast<double>(after) / (1024.0 * 1024.0));
    }
    if (web) {
        std::vector<std::string> halves;
        for (const std::string& w : entries(project.settings.webHalfTextures)) halves.push_back(startsWith(w, "assets/") ? w.substr(7) : w);
        std::vector<std::string> jobs;
        for (const std::string& p : reached) {
            const bool half = endsWith(p, ".png") &&
                              std::any_of(halves.begin(), halves.end(), [&](const std::string& h) { return p == h || startsWith(p, h + "/"); });
            if (half || endsWith(p, ".wav")) jobs.push_back(p);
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
            if (endsWith(jobs[i], ".wav")) done[i] = webWav(bytes, results[i]);
            else done[i] = halfPng(file, outPack + "." + std::to_string(i) + ".tmp.png", results[i]) && results[i].size() < bytes.size();
        });
        u64 before = 0, after = 0;
        for (size_t i = 0; i < jobs.size(); ++i) {
            if (!done[i]) continue;
            before += sizes[i];
            after += results[i].size();
            webBytes[jobs[i]] = std::move(results[i]);
        }
        MEALKIT_INFO("Cook (web): %zu of %zu WAV/PNG files made smaller, %.1f MB -> %.1f MB", webBytes.size(), jobs.size(),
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
            pack.add(packed, it->second, false, chunk); // PNG and ADPCM don't shrink further
            continue;
        }
        if (const auto it = oggBytes.find(p); it != oggBytes.end()) {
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
        const bool compressed = endsWith(p, ".png") || endsWith(p, ".jpg") || endsWith(p, ".jpeg") || endsWith(p, ".ogg");
        pack.add(packed, bytes, !compressed, chunk);
    }
    // Surface shaders: named inside models (mealkit_surface), so all of them ship, compiled. A broken one fails the cook
    if (!web) {
        const std::string shaders = projectDir + "/assets/shaders";
        for (const std::string& f : listFiles(shaders)) {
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

// mealkit_modcook <mod folder>: writes the cooked siblings of the glTF, glb and HDR files under <folder>/assets ("tree.glb" -> "tree.glb.mkmodel", ".mkcam";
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
        if (!convertible(rel)) continue;
        const std::string file = folder + "/" + rel;
        bool upToDate = false; // a model has a .mkmodel, camera clips a .mkcam, a glTF with both has both
        for (const char* suffix : {asset::kCookedEnvironmentSuffix, asset::kCookedModelSuffix, asset::kCookedCameraSuffix})
            if (fileExists(file + suffix) && fileWriteTime(file + suffix) >= fileWriteTime(file)) upToDate = true;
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
    if (made + current == 0 && failed == 0) MEALKIT_INFO("ModCook: nothing to cook: no .glb, .gltf or .hdr under %s/assets", folder.c_str());
    return failed ? 1 : 0;
}

#else

bool cookGame(const std::string&, bool) {
    MEALKIT_WARN("--cook needs a development build (build.bat), shipping builds don't read source assets");
    return false;
}

int runCookMod(const std::string&) {
    MEALKIT_ERROR("ModCook needs a development build: shipping builds don't read glTF or HDR files");
    return 1;
}

#endif

} // namespace mealkit::game
