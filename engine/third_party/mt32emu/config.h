/* Fixed configuration for the copy of libmt32emu (Munt) built into Jones: a static library with the C++ API only.
 * Munt is LGPL 2.1 or later (COPYING.LESSER.txt here); from github.com/munt/munt, mt32emu 2.8.6 (commit f5b968c). */
#ifndef MT32EMU_CONFIG_H
#define MT32EMU_CONFIG_H

#define MT32EMU_VERSION      "2.8.6"
#define MT32EMU_VERSION_MAJOR 2
#define MT32EMU_VERSION_MINOR 8
#define MT32EMU_VERSION_PATCH 6

#define MT32EMU_EXPORTS_TYPE 0
#define MT32EMU_WITH_VERSION_TAGGING 0
#undef MT32EMU_RUNTIME_VERSION_CHECK

#define MT32EMU_WITH_INTERNAL_RESAMPLER 1

#endif
