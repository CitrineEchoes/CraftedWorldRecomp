// The game's zlib data unpacked by libdeflate (inflate.c)
#pragma once
#include <stdbool.h>
#include <stddef.h>
// a whole zlib stream of exactly `size` bytes unpacked. false: not one (damaged, another size...); what is in `out` is then not to be used
bool inflate_zlib(const void *in, size_t in_size, void *out, size_t size);
