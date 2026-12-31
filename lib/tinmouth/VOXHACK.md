# Tinmouth in VoxHack

Tinmouth, a small speech synthesizer for games (CC0 1.0, public domain),
copied unchanged from https://github.com/MrEveryDay98/tinmouth (commit
389a067, 2026-12-31): `tinmouth.h` and its `LICENSE`.

`src/client/sound/voice_speech.cpp` compiles it and speaks lines with it: in
the engine (`voice_synth.cpp`, sounds named `nhv_tin:...`) and in the VoxHack
Editor's preview tool (`tools/voicetool.cpp` of the game's repository).
