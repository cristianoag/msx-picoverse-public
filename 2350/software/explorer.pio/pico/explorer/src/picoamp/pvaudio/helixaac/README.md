# helixaac: the Helix fixed-point AAC decoder (PicoAmp, as in PicoTube)

RealNetworks' Helix AAC decoder (2005), as kept in pschatzmann/arduino-libhelix
(src/libhelix-aac), under the RealNetworks Public Source License (RPSL.txt) like
picomp3lib next to it. Taken as it is but for:

- ConfigHelix.h of our own: AAC-LC only, no SBR (HE-AAC), no Arduino;
- built with -DARDUINO for its plain-C ARM paths (no Arduino code is used);
- aacdec.h: no #error for an unknown platform (pva_decode.c includes it as plain C);
- helix_malloc / helix_free from pva_decode.c: the MP3 decoder's pool, shared
  (one decoder at a time).

The SBR sources are left out.
