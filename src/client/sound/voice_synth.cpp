// VoxHack: lines spoken live (see voice_synth.h).

#include "voice_synth.h"
#include "midi_render.h"
#include "voice_speech.h"
#include "log.h"
#include "settings.h"
#include "filesys.h"
#include "porting.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <vector>

namespace sound {

static const char TIN_PREFIX[] = "nhv_tin:";
// (what demos recorded before 2027 have)
static const char SAM_PREFIX[] = "nhv_sam:";
static const char ANIMALESE_PREFIX[] = "nhv_animalese:";
static const char BEEPS_PREFIX[] = "nhv_beeps:";

static bool isAnimaleseName(const std::string &name)
{
	return name.compare(0, sizeof(ANIMALESE_PREFIX) - 1, ANIMALESE_PREFIX) == 0;
}

static bool isBeepsName(const std::string &name)
{
	return name.compare(0, sizeof(BEEPS_PREFIX) - 1, BEEPS_PREFIX) == 0;
}

static bool isOldSamName(const std::string &name)
{
	return name.compare(0, sizeof(SAM_PREFIX) - 1, SAM_PREFIX) == 0;
}

bool isVoiceName(const std::string &name)
{
	return name.compare(0, sizeof(TIN_PREFIX) - 1, TIN_PREFIX) == 0 || isAnimaleseName(name)
			|| isBeepsName(name) || isOldSamName(name);
}

// ---------------------------------------------------------------- Animalese
// (see voice_synth.h) Its letters: A to Z one after another, 0.15 s each, in
// a WAV file (8 or 16 bit, mono), read again whenever it changes
struct AnimaleseLetters {
	std::vector<float> pcm;  // -1..1
	int rate = 0;
	size_t slot = 0;         // samples a letter
};

static bool readWav(const std::string &data, AnimaleseLetters &out)
{
	if (data.size() < 12 || data.compare(0, 4, "RIFF") != 0 || data.compare(8, 4, "WAVE") != 0)
		return false;
	auto u16 = [&](size_t at) { return (unsigned)(unsigned char)data[at] | (unsigned)(unsigned char)data[at + 1] << 8; };
	auto u32 = [&](size_t at) { return u16(at) | u16(at + 2) << 16; };
	int channels = 0, bits = 0;
	size_t at = 12;
	while (at + 8 <= data.size()) {
		size_t len = u32(at + 4), body = at + 8;
		len = std::min(len, data.size() - body);
		if (data.compare(at, 4, "fmt ") == 0 && len >= 16) {
			if (u16(body) != 1)  // (PCM only)
				return false;
			channels = u16(body + 2), out.rate = (int)u32(body + 4), bits = u16(body + 14);
		} else if (data.compare(at, 4, "data") == 0 && channels > 0) {
			int bytes = bits / 8;
			if ((bits != 8 && bits != 16) || out.rate <= 0)
				return false;
			size_t frame = (size_t)bytes * channels;
			for (size_t i = body; i + frame <= body + len; i += frame) {
				// (the first channel)
				out.pcm.push_back(bits == 8 ? ((unsigned char)data[i] - 128) / 128.0f
						: (short)u16(i) / 32768.0f);
			}
			out.slot = (size_t)(0.15 * out.rate);
			return out.slot > 0 && !out.pcm.empty();
		}
		at = body + len + (len & 1);
	}
	return false;
}

static const AnimaleseLetters *animaleseLetters()
{
	static AnimaleseLetters letters;
	static std::filesystem::file_time_type loaded_time;
	static bool tried = false;
	std::string path = porting::path_share + DIR_DELIM + "games" + DIR_DELIM + "voxhack" + DIR_DELIM
			+ "mods" + DIR_DELIM + "nhv_sounds" + DIR_DELIM + "animalese" + DIR_DELIM + "animalese.wav";
	std::error_code ec;
	auto t = std::filesystem::last_write_time(path, ec);
	if (!tried || (!ec && t != loaded_time)) {
		tried = true;
		loaded_time = t;
		letters = AnimaleseLetters();
		std::ifstream f(path, std::ios::binary);
		std::ostringstream ss;
		if (f)
			ss << f.rdbuf();
		if (!readWav(ss.str(), letters)) {
			letters = AnimaleseLetters();
			warningstream << "Audio: no Animalese letters in " << path << std::endl;
		}
	}
	return letters.pcm.empty() ? nullptr : &letters;
}

// what's said, letter by letter: 'A'..'Z' (and '0'..'9', not spelled
// out), or ' ' a letter's silence. (speech.lua times the letters shown on
// screen the same way: speech.times)
static std::string animaleseScript(const std::string &text, bool shorten, bool spell_digits = true)
{
	static const char *const DIGITS[] = {"zero", "one", "two", "three", "four", "five", "six", "seven",
			"eight", "nine"};
	std::string out, word;
	auto endWord = [&]() {
		if (shorten && word.size() > 1)
			word = std::string(1, word.front()) + word.back();
		out += word;
		word.clear();
	};
	auto gap = [&](size_t n) {
		endWord();
		// (no gap at the start, and none piled on another: the longer)
		if (out.empty())
			return;
		size_t have = 0;
		while (have < out.size() && out[out.size() - 1 - have] == ' ')
			have++;
		for (; have < n; have++)
			out += ' ';
	};
	for (size_t i = 0; i < text.size(); i++) {
		char c = text[i];
		if (c == '{') {
			// ({PHONEMES}: not for Animalese)
			size_t e = text.find('}', i);
			i = e == std::string::npos ? text.size() : e;
		} else if (std::isalpha((unsigned char)c)) {
			word += (char)std::toupper((unsigned char)c);
		} else if (std::isdigit((unsigned char)c) && !spell_digits) {
			word += c;
		} else if (std::isdigit((unsigned char)c)) {
			for (const char *d = DIGITS[c - '0']; *d; d++)
				word += (char)std::toupper((unsigned char)*d);
		} else if (c == '\'' && !word.empty()) {
			// (don't, it's: one word)
		} else if (c == '.' || c == '!' || c == '?') {
			gap(7);  // (a pause: speech.lua types to the same)
		} else if (c == ',' || c == ';' || c == ':' || c == '-') {
			gap(4);
		} else if (!shorten) {
			gap(1);  // (shortened, the words run together)
		} else {
			endWord();
		}
	}
	endWord();
	while (!out.empty() && out.back() == ' ')
		out.pop_back();
	return out;
}

static std::vector<short> animaleseSpeak(const std::string &name)
{
	size_t bar = name.find('|');
	const AnimaleseLetters *lib = animaleseLetters();
	if (bar == std::string::npos || !lib)
		return {};
	// pitch, length (percent), shorten, then the effect chain
	int v[3] = {100, 100, 0};
	std::string effects;
	{
		std::istringstream ss(name.substr(sizeof(ANIMALESE_PREFIX) - 1, bar - (sizeof(ANIMALESE_PREFIX) - 1)));
		std::string f;
		for (int i = 0; i < 4 && std::getline(ss, f, ','); i++) {
			if (i < 3)
				v[i] = std::atoi(f.c_str());
			else
				effects = f;
		}
	}
	std::string script = animaleseScript(name.substr(bar + 1), v[2] != 0);
	if (script.find_first_not_of(' ') == std::string::npos)
		return {};
	const int out_rate = nhvvoice::RATE;
	// each letter read faster (higher) or slower (lower) than recorded, for
	// 75 ms (its length in percent), never past its own sound
	float step = std::clamp(v[0], 25, 400) / 100.0f * lib->rate / out_rate;
	size_t letter = (size_t)(0.075 * out_rate * std::clamp(v[1], 25, 400) / 100.0f);
	const size_t fade = (size_t)(out_rate * 3 / 1000);
	std::vector<float> x;
	x.reserve(script.size() * letter);
	for (char c : script) {
		size_t at = x.size();
		x.resize(at + letter, 0.0f);
		if (c < 'A' || c > 'Z')
			continue;
		size_t start = lib->slot * (size_t)(c - 'A');
		size_t n = std::min(letter, (size_t)((lib->slot - 1) / step));
		for (size_t i = 0; i < n; i++) {
			float pos = i * step;
			size_t k = (size_t)pos;
			float fr = pos - k;
			size_t a = std::min(start + k, lib->pcm.size() - 1), b = std::min(a + 1, lib->pcm.size() - 1);
			float s = lib->pcm[a] * (1 - fr) + lib->pcm[b] * fr;
			// (soft edges: no click between letters)
			float g = std::min(1.0f, std::min((float)i / fade, (float)(n - 1 - i) / fade));
			x[at + i] = s * g * 26000.0f;
		}
	}
	if (!effects.empty())
		nhvvoice::applyEffectChain(x, effects);
	std::vector<short> pcm(x.size());
	for (size_t i = 0; i < x.size(); i++)
		pcm[i] = (short)std::clamp(x[i], -32768.0f, 32767.0f);
	return pcm;
}

// ---------------------------------------------------------------- Tinmouth
// the pronunciation dictionary (the file the setting nhv_voice_dict names),
// read again whenever it changes
static std::shared_ptr<const nhvvoice::Dictionary> dictionary()
{
	static std::mutex mutex;
	static std::shared_ptr<const nhvvoice::Dictionary> dict = std::make_shared<nhvvoice::Dictionary>();
	static std::string loaded_path;
	static std::filesystem::file_time_type loaded_time;
	std::lock_guard<std::mutex> lock(mutex);
	std::string path = g_settings->exists("nhv_voice_dict") ? g_settings->get("nhv_voice_dict") : "";
	std::error_code ec;
	auto t = path.empty() ? std::filesystem::file_time_type() : std::filesystem::last_write_time(path, ec);
	if (path != loaded_path || (!ec && t != loaded_time)) {
		std::ostringstream ss;
		std::ifstream f(path, std::ios::binary);
		if (f)
			ss << f.rdbuf();
		dict = std::make_shared<nhvvoice::Dictionary>(ss.str());
		loaded_path = path;
		loaded_time = ec ? std::filesystem::file_time_type() : t;
	}
	return dict;
}

// a voice of an old demo's ("speed,pitch,throat,mouth,...", of 255, then the
// effects), as near as Tinmouth has it - as the voice casting's speakers
// were brought over
static nhvvoice::Settings oldSettings(const std::string &fields)
{
	float v[4] = {72, 64, 128, 128};
	nhvvoice::Settings s;
	std::istringstream ss(fields);
	std::string f;
	for (int i = 0; i < 9 && std::getline(ss, f, ','); i++) {
		if (i < 4)
			v[i] = std::clamp((float)std::atoi(f.c_str()), 1.0f, 255.0f);
		else if (i == 8)
			s.effects = f;
	}
	s.speed = 7200 / v[0];
	s.pitch = 110 * std::pow(64 / v[1], 0.75f);
	s.throat = std::clamp(100 * std::pow(v[2] / 128, 0.6f), 70.0f, 140.0f);
	s.mouth = std::clamp(100 * std::pow(v[3] / 128, 0.6f), 70.0f, 140.0f);
	s.crush = 4;
	return s;
}

// the line a name holds, said: its PCM (empty if it can't be)
static std::vector<short> tinSpeak(const std::string &name)
{
	size_t bar = name.find('|'), colon = name.find(':') + 1;
	if (bar == std::string::npos || colon > bar)
		return {};
	std::string fields = name.substr(colon, bar - colon);
	nhvvoice::Settings s = isOldSamName(name) ? oldSettings(fields) : nhvvoice::parseSettings(fields);
	return nhvvoice::speak(name.substr(bar + 1), s, dictionary().get());
}

// ---------------------------------------------------------------- beeps
// (see voice_synth.h) A square wave a character: vowels a hollower "boop"
// (a wider pulse, lower), the rest a "beep", each its own few semitones
// from the speaker's pitch
static std::vector<short> beepsSpeak(const std::string &name)
{
	size_t bar = name.find('|');
	if (bar == std::string::npos)
		return {};
	int v[3] = {100, 100, 0};
	std::string effects;
	{
		std::istringstream ss(name.substr(sizeof(BEEPS_PREFIX) - 1, bar - (sizeof(BEEPS_PREFIX) - 1)));
		std::string f;
		for (int i = 0; i < 4 && std::getline(ss, f, ','); i++) {
			if (i < 3)
				v[i] = std::atoi(f.c_str());
			else
				effects = f;
		}
	}
	std::string script = animaleseScript(name.substr(bar + 1), v[2] != 0, false);
	if (script.find_first_not_of(' ') == std::string::npos)
		return {};
	const int out_rate = nhvvoice::RATE;
	const float base = 520.0f * std::clamp(v[0], 25, 400) / 100.0f;
	size_t letter = (size_t)(0.075 * out_rate * std::clamp(v[1], 25, 400) / 100.0f);
	// (each note held most of its letter: a short gap between beeps)
	size_t held = letter * 7 / 10, attack = out_rate * 2 / 1000;
	std::vector<float> x;
	x.reserve(script.size() * letter);
	for (char c : script) {
		size_t at = x.size();
		x.resize(at + letter, 0.0f);
		if (c == ' ')
			continue;
		bool vowel = std::strchr("AEIOUY", c) != nullptr;
		// (-3 to +3 semitones, the same for the same character; a boop lower)
		int semi = ((unsigned char)c * 7 + 3) % 7 - 3 - (vowel ? 2 : 0);
		float freq = base * std::pow(2.0f, semi / 12.0f);
		float duty = vowel ? 0.5f : 0.25f;
		float phase = 0;
		for (size_t i = 0; i < held; i++) {
			phase += freq / out_rate;
			phase -= std::floor(phase);
			float s = phase < duty ? 1.0f : -1.0f;
			// (a quick start, then fading out over its last part)
			float g = std::min(1.0f, (float)i / attack);
			if (i > held / 2)
				g *= (float)(held - i) / (held - held / 2);
			x[at + i] = s * g * 7000.0f;
		}
	}
	if (!effects.empty())
		nhvvoice::applyEffectChain(x, effects);
	std::vector<short> pcm(x.size());
	for (size_t i = 0; i < x.size(); i++)
		pcm[i] = (short)std::clamp(x[i], -32768.0f, 32767.0f);
	return pcm;
}

float voiceSeconds(const std::string &name)
{
	if (isAnimaleseName(name))
		return (float)animaleseSpeak(name).size() / nhvvoice::RATE;
	if (isBeepsName(name))
		return (float)beepsSpeak(name).size() / nhvvoice::RATE;
	return (float)tinSpeak(name).size() / nhvvoice::RATE;
}

// a line's sound, as any other's
static std::shared_ptr<ISoundDataOpen> openVoicePCM(const char *who, const std::vector<short> &pcm)
{
	OggFileDecodeInfo info;
	info.name_for_logging = who;
	info.is_stereo = false;
	info.format = AL_FORMAT_MONO16;
	info.bytes_per_sample = 2;
	info.freq = nhvvoice::RATE;
	info.length_samples = (ALuint)pcm.size();
	info.length_seconds = (f32)pcm.size() / nhvvoice::RATE;
	actionstream << "Audio: " << who << " said a line (" << info.length_seconds << " s)" << std::endl;
	return openPCMData(info, pcm);
}

std::shared_ptr<ISoundDataOpen> openVoice(const std::string &name)
{
	if (isAnimaleseName(name)) {
		std::vector<short> pcm = animaleseSpeak(name);
		return pcm.empty() ? nullptr : openVoicePCM("Animalese", pcm);
	}
	if (isBeepsName(name)) {
		std::vector<short> pcm = beepsSpeak(name);
		return pcm.empty() ? nullptr : openVoicePCM("Beeps", pcm);
	}
	std::vector<short> pcm = tinSpeak(name);
	if (pcm.empty()) {
		warningstream << "Audio: couldn't say \"" << name.substr(name.find('|') + 1) << "\"" << std::endl;
		return nullptr;
	}
	return openVoicePCM("Tinmouth", pcm);
}

} // namespace sound
