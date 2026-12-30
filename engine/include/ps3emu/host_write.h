/* host_write.h -- a write of the game's into a file of this PC. A disk that is full has to be said here: the game looks at the answer, seldom at
 * the number of bytes, and never at what closing a file says. But the end of a large write (its last bytes, less than a block) still lies in the
 * C library's buffer when fwrite returns, so it is sent off at once. Test: runtime/syscalls/tests/test_host_write.c */
#pragma once
#include <stdint.h>
#include <stdio.h>

#define HOST_WRITE_ENOSPC 0x80010023u           /* CELL_ENOSPC: no space left */

/* -> how many bytes; fewer than asked for: the answer to the game is HOST_WRITE_ENOSPC (EIO would be a disc that was taken out) */
static inline size_t host_write(FILE* f, const void* from, size_t bytes)
{
    const size_t n = fwrite(from, 1, bytes, f);
    return n == bytes && bytes >= 4096 && fflush(f) ? 0 : n;
}
