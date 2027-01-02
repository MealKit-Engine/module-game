#pragma once

#include "mealkit/core/Types.h"

#include <map>
#include <string>
#include <string_view>
#include <vector>

// Cook step (docs/ROADMAP.md stage 4 "Asset cooking + pack files"): `<game>.exe --cook <out.pak>` from a development build.
// build.bat Export runs it before gathering the shipping folder, so the shipping exe gets one pack instead of the assets folder.
//
// What goes in: the start scene, the project's `scenes` and `packInclude` (files or folders), and every data file the engine opens by
// fixed name or folder (tables, tuning, input bindings, sound events, feedback, effects, UI, strings, fonts). From there references are
// followed: any word in a text asset that is the path of an existing asset (scene → models, prefabs, terrain, HDRI, probes; sounds.events
// → clips; .ui → images; .cutscene → camera glTF). Only what's reached is packed; there's no "whole folder" like Unity's Resources.
// The project's `packFolders` (folders outside assets/ the game reads itself) go in whole, and assets their text files name are reached.
// String literals in the game's source code that name an existing asset the cook didn't reach are warned about (add them to packInclude).
//
// How: glTF → .mkmodel (+ .mkcam for cameras), .hdr → .mkenv (asset/Cooked.h), the rest as is, all LZ4 in the pack (platform/Pack.h).
// mealkit.project goes in too (without the engine/engineVersion lines that hold dev PC paths). Next to the pack, <out.pak>.txt has the
// content hash and the file list (MealKitExport.cmake writes the hash into build.txt).
//
// Voices: a clip "voices/a.wav" brings voices/<language>/a.wav of every language, or of the project's `voiceLanguages`.
//
// Sound: plain PCM/float WAVs are packed as Ogg Vorbis at the project's `shippedSoundQuality`, for the browser as IMA ADPCM (same path; the decoder
// goes by content). `soundCodecDesktop`, `soundCodecAndroid` and `soundCodecWeb` choose another codec, and `compress` lines in sounds.events one
// per event (clipCodecs). A WAV that wouldn't get smaller, or isn't plain PCM/float, goes in as it is. Opus needs a game that links
// mealkit_audio_opus. Android uses soundCodecAndroid when the project has it, iOS always the desktop's.
//
// Phones and tablets (--cook-android, --cook-ios): model, material and sprite textures are ASTC 4x4 instead of BC7/BC5, which their
// chips can't read. A desktop's pack plays there too, but each texture is unpacked to four times the memory while loading.
//
// Sprites (not for browsers): PNGs under the project's `compressedSprites` are packed as BC7 (phones: ASTC) with their mips (same path; render/Sprites.h
// SpriteTextures goes by content), except small ones and those a .ui file names. They come from build/cache/textures when made before.
//
// Web (--cook-web, the browser export): the pack is downloaded before the game starts, so it's cooked smaller. Plain PCM/float WAVs
// become IMA ADPCM at 24 kHz or less (about 1/8, same path; miniaudio decodes it), and PNGs under the project's `webHalfTextures`
// get half the pixels per side with their original size in a PNG chunk that render::SpriteTextures reports (render/Sprites.h).
// Files under the project's `webChunks` folders go in chunk files beside the pack (platform/Pack.h "Chunks"): the page starts
// after the pack alone and downloads the chunks while the game runs. "folder" is one chunk; "folder/*" is one per subfolder
// (files directly in it stay in the pack), and subfolders of the same name share one, so "textures/characters/* sounds/characters/*"
// puts each character's pictures and sounds together. Chunks are numbered in the order listed, and download in that order.
namespace mealkit::game {

enum class CookTarget : u8 { Desktop, Android, Web, Ios };

// false if the project can't be read or the pack can't be written (missing referenced files are warnings). Only in builds with
// MEALKIT_ASSET_IMPORT (dev builds); elsewhere it returns false with a message
bool cookGame(const std::string& outPack, CookTarget target = CookTarget::Desktop);

// How a WAV goes into the pack
struct SoundCodec {
    enum class Kind : u8 { Keep, Vorbis, Opus, Adpcm };
    Kind kind = Kind::Keep;
    u32 value = 0; // Vorbis: quality 1..10. Opus: kbit/s 16..256
    bool operator==(const SoundCodec&) const = default;
};
// "none", "vorbis 5", "opus 32", "adpcm"
bool parseSoundCodec(std::string_view text, SoundCodec& out);
std::string soundCodecText(const SoundCodec& codec);

// The clips (of `all`, asset paths) for which the events file asks for another codec than the platform's: `compress` lines of events and their
// presets. A clip of several events gets the best of what they ask for: none, then the higher number; between Vorbis and Opus the first in the
// file. Clips of music never become Opus: they get `music` instead. messages: lines that can't be read, and events that want different codecs
std::map<std::string, SoundCodec> clipCodecs(std::string_view events, const std::vector<std::string>& all, const SoundCodec& platform, const SoundCodec& music,
                                             std::vector<std::string>& messages);

// A plain PCM or float WAV as the cook step packs it. false: error says why (another kind of WAV, no encoder in this build). Development builds only
bool encodeSound(const std::string& wav, const SoundCodec& codec, std::string& out, std::string& error);

// Names in a sound event file that could be files: a line's whole value and what follows its first word ("clip hard sounds/step wood.wav").
// The mixer takes those to the end of the line, so they may have spaces. Lists of clips are split at spaces, as words are in any text
void eventFileNames(std::string_view text, std::vector<std::string>& out);

// A clip named "voices/a.wav" is looked for in voices/<language>/a.wav (audio::Engine::setLanguage): adds those of `all` (asset paths) to refs.
// languages: the folders to ship, empty is all of them
void addVoiceFiles(const std::vector<std::string>& all, const std::vector<std::string>& languages, std::vector<std::string>& refs);

// Sound files a sound event file names that aren't there, as "event step: sounds/a.wav". A name with a space on a line of several clips shows
// up here too: it is two names there. languages: as for addVoiceFiles, a voice only in another one is silent in the shipped game
std::vector<std::string> missingClips(std::string_view text, const std::vector<std::string>& all, const std::vector<std::string>& languages = {});

} // namespace mealkit::game
