// VoxHack: what the live voice says and how it sounds (see voice_speech.h).

#include "voice_speech.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <sstream>
#include <unordered_map>

#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#endif
#define TINMOUTH_IMPLEMENTATION
#include "../../../lib/tinmouth/tinmouth.h"
#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif

namespace nhvvoice {

namespace {

std::string lower(std::string s)
{
	for (char &c : s)
		c = (char)std::tolower((unsigned char)c);
	return s;
}

std::string trim(const std::string &s)
{
	size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
	return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

// Tinmouth's word list (tm_set_words) is one for all its voices, and lines
// are said on more than one thread (the sounds', the game's: how long a
// line takes): one at a time
std::mutex g_say;

// ---------------------------------------------------------------- effects
// A chain like "echo:delay=250:decay=0.4/reverb:room=60:mix=35", applied in
// order. Every parameter has a default, so "reverb" alone works too. The
// VoxHack Editor (voicecast.py EFFECTS) lists the same effects and parameters.
using Params = std::unordered_map<std::string, float>;

float param(const Params &p, const char *key, float def, float lo, float hi)
{
	auto it = p.find(key);
	float v = it == p.end() || !std::isfinite(it->second) ? def : it->second;
	return std::clamp(v, lo, hi);
}

const float PI = 3.14159265f;

// a delay line read with fractional delays (chorus, vibrato)
float tap(const std::vector<float> &x, float pos)
{
	if (pos < 0)
		return 0;
	size_t i = (size_t)pos;
	if (i + 1 >= x.size())
		return i < x.size() ? x[i] : 0;
	float f = pos - i;
	return x[i] * (1 - f) + x[i + 1] * f;
}

void echo(std::vector<float> &x, const Params &p)
{
	size_t d = (size_t)(param(p, "delay", 250, 20, 1500) / 1000 * RATE);
	float decay = param(p, "decay", 0.4f, 0.05f, 0.95f);
	int repeats = (int)param(p, "repeats", 3, 1, 8);
	size_t n = x.size();
	x.resize(n + d * repeats, 0);
	std::vector<float> dry(x.begin(), x.begin() + n);
	float g = 1;
	for (int k = 1; k <= repeats; k++) {
		g *= decay;
		for (size_t i = 0; i < n; i++)
			x[i + d * k] += dry[i] * g;
	}
}

// a small Freeverb-style room: four damped combs, then two all-passes
void reverb(std::vector<float> &x, const Params &p)
{
	float room = param(p, "room", 60, 0, 100) / 100, mix = param(p, "mix", 35, 0, 100) / 100;
	float feedback = 0.7f + 0.27f * room, damp = 0.45f - 0.25f * room;
	size_t tail = (size_t)((0.3f + 2.7f * room) * RATE);
	size_t n = x.size();
	x.resize(n + tail, 0);
	static const int COMB[] = {558, 594, 638, 678}, ALL[] = {278, 220};
	std::vector<float> wet(x.size(), 0);
	for (int c : COMB) {
		std::vector<float> buf(c, 0);
		float low = 0;
		for (size_t i = 0, j = 0; i < x.size(); i++, j = (j + 1) % c) {
			float out = buf[j];
			low = out * (1 - damp) + low * damp;
			buf[j] = x[i] + low * feedback;
			wet[i] += out * 0.25f;
		}
	}
	for (int a : ALL) {
		std::vector<float> buf(a, 0);
		for (size_t i = 0, j = 0; i < wet.size(); i++, j = (j + 1) % a) {
			float b = buf[j];
			float out = -wet[i] + b;
			buf[j] = wet[i] + b * 0.5f;
			wet[i] = out;
		}
	}
	for (size_t i = 0; i < x.size(); i++)
		x[i] = x[i] * (1 - mix * 0.5f) + wet[i] * mix * 1.6f;
}

void chorus(std::vector<float> &x, const Params &p)
{
	float depth = param(p, "depth", 3, 0.5f, 15) / 1000 * RATE, rate = param(p, "rate", 0.8f, 0.05f, 8);
	float mix = param(p, "mix", 50, 0, 100) / 100, base = 0.02f * RATE;
	std::vector<float> dry = x;
	for (size_t i = 0; i < x.size(); i++) {
		float t = (float)i / RATE;
		float a = tap(dry, i - base - depth * (0.5f + 0.5f * std::sin(2 * PI * rate * t)));
		float b = tap(dry, i - base * 1.4f - depth * (0.5f + 0.5f * std::sin(2 * PI * rate * 1.3f * t + 1.7f)));
		x[i] = dry[i] * (1 - mix * 0.5f) + (a + b) * 0.5f * mix;
	}
}

void vibrato(std::vector<float> &x, const Params &p)
{
	float depth = param(p, "depth", 2, 0.2f, 10) / 1000 * RATE, rate = param(p, "rate", 5, 0.5f, 20);
	std::vector<float> dry = x;
	for (size_t i = 0; i < x.size(); i++)
		x[i] = tap(dry, i - depth * (1 + std::sin(2 * PI * rate * i / RATE)));
}

void tremolo(std::vector<float> &x, const Params &p)
{
	float rate = param(p, "rate", 6, 0.5f, 30), depth = param(p, "depth", 50, 0, 100) / 100;
	for (size_t i = 0; i < x.size(); i++)
		x[i] *= 1 - depth * (0.5f + 0.5f * std::sin(2 * PI * rate * i / RATE));
}

void distortion(std::vector<float> &x, const Params &p)
{
	float g = std::pow(10.0f, param(p, "drive", 12, 0, 40) / 20);
	float norm = std::tanh(g);
	for (float &v : x)
		v = std::tanh(v / 32768 * g) / norm * 32768 * 0.8f;
}

void bitcrush(std::vector<float> &x, const Params &p)
{
	float levels = std::pow(2.0f, param(p, "bits", 6, 1, 16) - 1);
	int hold = (int)param(p, "downsample", 2, 1, 16);
	float held = 0;
	for (size_t i = 0; i < x.size(); i++) {
		if (i % hold == 0)
			held = std::round(x[i] / 32768 * levels) / levels * 32768;
		x[i] = held;
	}
}

// ring modulation: the voice times a tone, a buzzing machine
void robot(std::vector<float> &x, const Params &p)
{
	float f = param(p, "freq", 60, 10, 2000), mix = param(p, "mix", 70, 0, 100) / 100;
	for (size_t i = 0; i < x.size(); i++)
		x[i] = x[i] * (1 - mix) + x[i] * std::sin(2 * PI * f * i / RATE) * mix * 1.4f;
}

// RBJ biquad low/high-pass
void biquad(std::vector<float> &x, float freq, bool high)
{
	float w = 2 * PI * std::clamp(freq, 20.0f, RATE * 0.45f) / RATE, alpha = std::sin(w) / (2 * 0.7071f);
	float c = std::cos(w), a0 = 1 + alpha;
	float b0 = (high ? (1 + c) : (1 - c)) / 2, b1 = high ? -(1 + c) : (1 - c), b2 = b0;
	float a1 = -2 * c, a2 = 1 - alpha;
	float x1 = 0, x2 = 0, y1 = 0, y2 = 0;
	for (float &v : x) {
		float y = (b0 * v + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2) / a0;
		x2 = x1, x1 = v, y2 = y1, y1 = y;
		v = y;
	}
}

void applyEffects(std::vector<float> &x, const std::string &chain)
{
	size_t i = 0;
	while (i < chain.size()) {
		size_t e = chain.find('/', i);
		e = e == std::string::npos ? chain.size() : e;
		std::string item = chain.substr(i, e - i);
		i = e + 1;
		// "type:key=value:key=value"
		Params p;
		std::string type;
		size_t a = 0;
		while (a <= item.size()) {
			size_t b = item.find(':', a);
			b = b == std::string::npos ? item.size() : b;
			std::string part = item.substr(a, b - a);
			size_t eq = part.find('=');
			if (type.empty() && eq == std::string::npos)
				type = lower(part);
			else if (eq != std::string::npos)
				p[lower(part.substr(0, eq))] = std::strtof(part.c_str() + eq + 1, nullptr);
			a = b + 1;
		}
		if (type == "echo") echo(x, p);
		else if (type == "reverb") reverb(x, p);
		else if (type == "chorus") chorus(x, p);
		else if (type == "vibrato") vibrato(x, p);
		else if (type == "tremolo") tremolo(x, p);
		else if (type == "distortion") distortion(x, p);
		else if (type == "bitcrush") bitcrush(x, p);
		else if (type == "robot") robot(x, p);
		else if (type == "lowpass") biquad(x, param(p, "freq", 3000, 100, 10000), false);
		else if (type == "highpass") biquad(x, param(p, "freq", 300, 20, 5000), true);
		else if (type == "gain") {
			float g = std::pow(10.0f, param(p, "db", 0, -30, 30) / 20);
			for (float &v : x)
				v *= g;
		}
	}
	// whatever the chain did, never clip
	float peak = 0;
	for (float v : x)
		peak = std::max(peak, std::fabs(v));
	if (peak > 32000)
		for (float &v : x)
			v *= 32000 / peak;
	// trim the silent end of echo and reverb tails
	size_t end = x.size();
	while (end > 0 && std::fabs(x[end - 1]) < 40)
		end--;
	x.resize(std::min(x.size(), end + RATE / 20));
}

} // namespace

// ---------------------------------------------------------------- public
void applyEffectChain(std::vector<float> &x, const std::string &chain)
{
	applyEffects(x, chain);
}

Settings parseSettings(const std::string &fields)
{
	Settings s;
	std::istringstream ss(fields);
	std::string f;
	float *const num[] = {&s.pitch, &s.speed, &s.mouth, &s.throat, &s.intonation, &s.breath, &s.wobble,
			nullptr, &s.bright, &s.hiss, nullptr, &s.amount};
	for (int i = 0; i < 13 && std::getline(ss, f, ','); i++) {
		if (i == 7)
			s.crush = std::atoi(f.c_str());
		else if (i == 10)
			s.emotion = f;
		else if (i == 12)
			s.effects = f;
		else if (!f.empty())
			*num[i] = std::strtof(f.c_str(), nullptr);
	}
	return s;
}

Dictionary::Dictionary(const std::string &text)
{
	std::istringstream ss(text);
	std::string line;
	while (std::getline(ss, line)) {
		line = line.substr(0, line.find('#'));
		size_t eq = line.find('=');
		if (eq == std::string::npos)
			continue;
		std::string word = trim(line.substr(0, eq)), say = trim(line.substr(eq + 1));
		// ({PHONEMES}: Tinmouth's list has them as they are)
		say.erase(std::remove_if(say.begin(), say.end(), [](char c) { return c == '{' || c == '}'; }), say.end());
		if (word.empty() || trim(say).empty())
			continue;
		for (char &c : word)
			c = (char)std::toupper((unsigned char)c);
		m_words.push_back(std::make_unique<std::string>(word + "=" + trim(say)));
	}
	for (const auto &w : m_words)
		m_list.push_back(w->c_str());
	m_list.push_back(nullptr);
}

std::string toPhonemes(const std::string &text, const Dictionary *dict)
{
	std::lock_guard<std::mutex> lock(g_say);
	tm_set_words(dict ? dict->list() : nullptr);
	std::vector<char> out(TM_MAX_TEXT);
	tm_text_to_phonemes(text.c_str(), out.data(), (int)out.size());
	tm_set_words(nullptr);
	return trim(out.data());
}

std::vector<short> speak(const std::string &text, const Settings &s, const Dictionary *dict)
{
	if (std::none_of(text.begin(), text.end(), [](unsigned char c) { return std::isalnum(c) || c >= 0x80; }))
		return {};
	tm_voice v;
	tm_voice_default(&v);
	v.pitch = std::clamp(s.pitch, 30.0f, 500.0f);
	v.speed = std::clamp(s.speed, 25.0f, 400.0f) / 100;
	v.mouth = std::clamp(s.mouth, 50.0f, 160.0f) / 100;
	v.throat = std::clamp(s.throat, 50.0f, 160.0f) / 100;
	v.intonation = std::clamp(s.intonation, 0.0f, 200.0f) / 100;
	v.breath = std::clamp(s.breath, 0.0f, 100.0f) / 100;
	v.wobble = std::clamp(s.wobble, 0.0f, 200.0f) / 100;
	v.crush = std::clamp(s.crush, 0, 10);
	v.brightness = std::clamp(s.bright, -100.0f, 100.0f) / 100;
	v.hiss = std::clamp(s.hiss, -100.0f, 100.0f) / 100;
	int emotion = s.emotion.empty() ? -1 : tm_emotion_from_name(s.emotion.c_str());
	v.emotion = emotion < 0 ? TM_NEUTRAL : emotion;
	v.emotion_amount = std::clamp(s.amount, 0.0f, 200.0f) / 100;

	std::vector<float> x;
	{
		std::lock_guard<std::mutex> lock(g_say);
		tm_set_words(dict ? dict->list() : nullptr);
		auto synth = std::make_unique<tm_synth>();  // (big: not on the stack)
		tm_init(synth.get(), RATE, &v);
		tm_say(synth.get(), text.c_str());
		float buf[1024];
		int n;
		while ((n = tm_generate(synth.get(), buf, 1024)) > 0)
			x.insert(x.end(), buf, buf + n);
		tm_set_words(nullptr);
	}
	// louder, to sit with the game's other sounds, its peaks rounded off
	constexpr float GAIN = 2.4f, KNEE = 0.7f;
	for (float &f : x) {
		float a = std::fabs(f) * GAIN;
		if (a > KNEE)
			a = KNEE + (1 - KNEE) * std::tanh((a - KNEE) / (1 - KNEE));
		f = std::copysign(a, f) * 32000;
	}
	if (!s.effects.empty() && !x.empty())
		applyEffects(x, s.effects);
	std::vector<short> pcm(x.size());
	for (size_t i = 0; i < x.size(); i++)
		pcm[i] = (short)std::clamp(x[i], -32768.0f, 32767.0f);
	return pcm;
}

} // namespace nhvvoice
