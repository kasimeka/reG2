// Forced into the netcode packages' sources (net.cmake): they open the game's files as the game's code does
// (compat/crt.hpp, win32_redirect.hpp), "data\\MP1-comp.gmp" with '\' separators and names matched without regard to
// case, as they did when port/net was built into the game. Its own name (port/src/reg2net_game.cpp: compat's
// port_fopen), apart from the packages' reg2client::port_fopen. (They remove no files: crt.hpp's remove() isn't needed.)
#pragma once
#include <stdio.h>

FILE* reg2net_fopen(const char* path, const char* mode);
#define fopen reg2net_fopen
