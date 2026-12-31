// VoxHack: lines spoken live by Tinmouth (lib/tinmouth), a small speech
// synthesizer.
//
// A sound played with a name like
//     nhv_tin:<pitch>,<speed>,<mouth>,<throat>,<intonation>,<breath>,<wobble>,<crush>,
//             <bright>,<hiss>,<emotion>,<amount>,<effects>|<text>
// (voice_speech.h: pitch in Hz, most of the rest in percent; effects like
// "echo:delay=250/reverb:room=60", may be empty) isn't a file: the sound
// manager has Tinmouth read the text there and then (its pronunciation
// dictionary named by the setting nhv_voice_dict) and plays the result like
// any other sound (gain, position, pitch...).
//
// Or the line said in Animalese, a voice a player may choose instead:
//     nhv_animalese:<pitch>,<length>,<shorten>,<effects>|<text>
// every letter a short sound of its own, said quickly one after another
// (Josh Simmons' animalese.js, github.com/Acedio/animalese.js, MIT, done
// again here) from the game's mods/nhv_sounds/animalese/animalese.wav (CC
// BY 4.0): pitch and letter length in percent (100: as recorded, 75 ms a
// letter), shorten 0|1 (each word only its first and last letters), the
// effects as Tinmouth's.
//
// Or in Beeps and boops: an 8-bit beep a character (the same pace and
// gaps as Animalese), each a little higher or lower than the speaker's own
// pitch - the same character always the same note:
//     nhv_beeps:<pitch>,<length>,<shorten>,<effects>|<text>

#pragma once

#include "sound_data.h"
#include <memory>
#include <string>

namespace sound {

// a line to be said
bool isVoiceName(const std::string &name);

// nullptr if it can't be said (or Animalese has no letters)
std::shared_ptr<ISoundDataOpen> openVoice(const std::string &name);

// how long that line takes to say, in seconds (0: it can't be said)
float voiceSeconds(const std::string &name);

} // namespace sound
