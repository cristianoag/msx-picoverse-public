// MSX PICOVERSE PROJECT
// (c) 2026 Cristiano Goncalves
// The Retro Hacker
//
// explorer_fh.h - Public interface for the MSX Explorer File Hunter client
//
// This work is licensed  under a "Creative Commons Attribution-NonCommercial-ShareAlike 4.0 International
// License". https://creativecommons.org/licenses/by-nc-sa/4.0/

#ifndef EXPLORER_FH_H
#define EXPLORER_FH_H

// explorer_fh_run result: show the ROM screen of a downloaded entry, then resume.
#define EXPLORER_FH_OPEN_ROM 0xFF

unsigned char explorer_fh_run(unsigned char resume);

#endif
