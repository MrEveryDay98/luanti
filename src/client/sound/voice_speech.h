// VoxHack: what the live voice says and how it sounds.
//
// A line of text said by Tinmouth (lib/tinmouth: numbers, symbols, accents,
// {PHONEMES} and any length are its own work), in a speaker's voice, with
// the pronunciation dictionary, then effects (echo, reverb, chorus...).
// Used by the engine (voice_synth.cpp) and by the VoxHack Editor's preview
// tool (tools/voicetool.cpp of the game's repository), so both say exactly
// the same. No engine dependencies.

#pragma once

#include <memory>
#include <string>
#include <vector>

namespace nhvvoice {

constexpr int RATE = 22050;  // the sample rate

struct Settings {
	float pitch = 110;       // the voice's own, in Hz
	// percent, each 100 as Tinmouth has it
	float speed = 100, mouth = 100, throat = 100, intonation = 100, wobble = 100;
	float breath = 30;       // percent of the most
	int crush = 0;           // 0-10: rougher
	float bright = 0, hiss = 0;  // -100 to 100
	std::string emotion;     // "calm", "angry"... ("" or unknown: none)
	float amount = 100;      // how much of it, percent (to 200)
	// effects applied in order after it's said:
	// "echo:delay=250:decay=0.4/reverb:room=60:mix=35" (see voice_speech.cpp)
	std::string effects;
};

// a voice as the game writes it in a sound's name:
// "<pitch>,<speed>,<mouth>,<throat>,<intonation>,<breath>,<wobble>,<crush>,
// <bright>,<hiss>,<emotion>,<amount>,<effects>" (left out: as made)
Settings parseSettings(const std::string &fields);

// the pronunciation dictionary: "word = respelling" or "word = {PHONEMES}"
// lines ('#' starts a comment), as Tinmouth takes them
class Dictionary {
public:
	explicit Dictionary(const std::string &text = "");
	const char *const *list() const { return m_list.data(); }

private:
	std::vector<std::unique_ptr<std::string>> m_words;
	std::vector<const char *> m_list;  // (0-ended)
};

// the phonemes Tinmouth reads a text as (to show, and to copy into {...})
std::string toPhonemes(const std::string &text, const Dictionary *dict);

// 16-bit mono PCM at RATE; empty if there was nothing to say
std::vector<short> speak(const std::string &text, const Settings &s, const Dictionary *dict);

// a chain of effects, as Settings::effects, on any sound at RATE (the
// Animalese voice too: voice_synth.h); never clips
void applyEffectChain(std::vector<float> &x, const std::string &chain);

} // namespace nhvvoice
