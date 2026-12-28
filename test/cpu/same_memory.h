#ifndef SAME_MEMORY_H
#define SAME_MEMORY_H

#include "std_types.h"
#include <string.h>

/*
 * Are the two memories the same? The tests ask after every instruction, so
 * most of their time goes here. The memcmp that Zig links on Windows compares
 * byte by byte and is about 20 times slower than others.
 */
static inline std_bool same_memory(const uint8 *a, const uint8 *b, uint32 size)
{
#ifdef _WIN32
	uint32 i;

	for (i = 0U; i < size; i += 64U) {
		uint64 x[8];
		uint64 y[8];

		memcpy(x, &a[i], sizeof(x));
		memcpy(y, &b[i], sizeof(y));
		if (((x[0] ^ y[0]) | (x[1] ^ y[1]) | (x[2] ^ y[2]) | (x[3] ^ y[3])
			| (x[4] ^ y[4]) | (x[5] ^ y[5]) | (x[6] ^ y[6]) | (x[7] ^ y[7])) != 0U) {
			return FALSE;
		}
	}
	return TRUE;
#else
	return (memcmp(a, b, size) == 0) ? TRUE : FALSE;
#endif
}

#endif
