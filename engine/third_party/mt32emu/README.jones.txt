libmt32emu from Munt (https://github.com/munt/munt), version 2.8.6, commit f5b968c4. LGPL 2.1 or later: see
COPYING.LESSER.txt. Unchanged except: config.h written by hand (static build, C++ API, internal resampler), and the
tests, the C interface and the libsoxr / libsamplerate adapters left out; and Synth::openSynthetic added (Synth.h,
Synth.cpp: open() split into openImpl, a SyntheticControlMap layout), which opens the emulator with a control image and
PCM samples the program makes itself, so the game's own timbres can play through Munt's synthesis without ROM files
(src/mt32_synth.cpp, syntheticImage).
The emulator needs the Roland MT-32 ROM images (MT32_CONTROL.ROM, MT32_PCM.ROM), which are not included.
