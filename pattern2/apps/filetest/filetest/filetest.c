#include "usertraps.h"
#include "misc.h"
#include "files_shared.h"

#define TEST_FILE   "filetest.dat"
#define CHUNK_BYTES 1000   // not a multiple of the block size, so writes straddle blocks
#define NUM_CHUNKS  50     // 50000 bytes: needs the indirect table and more than 32 blocks
#define TAIL_BYTES  100

static void check(int ok, char *what) {
    if (!ok) {
        Printf("filetest (%d): FAIL - %s\n", getpid(), what);
        Exit();
    }
    Printf("filetest (%d): ok - %s\n", getpid(), what);
}

// The byte expected at a given file offset. 251 is prime, so blocks do not repeat.
static char pattern(int offset) {
    return (char)(offset % 251);
}

static int matches(char *buf, int offset, int count) {
    int i;
    for (i = 0; i < count; i++) {
        if (buf[i] != pattern(offset + i)) {
            Printf("filetest (%d): mismatch at byte %d\n", getpid(), offset + i);
            return 0;
        }
    }
    return 1;
}

void main(int argc, char *argv[]) {
    char buf[CHUNK_BYTES];
    int file_bytes = NUM_CHUNKS * CHUNK_BYTES;
    int handle;
    int chunk;
    int i;
    int ok;

    // Open, write, close
    handle = file_open(TEST_FILE, "w");
    check(handle != FILE_FAIL, "open for writing");
    ok = 1;
    for (chunk = 0; ok && chunk < NUM_CHUNKS; chunk++) {
        for (i = 0; i < CHUNK_BYTES; i++) {
            buf[i] = pattern(chunk * CHUNK_BYTES + i);
        }
        ok = file_write(handle, buf, CHUNK_BYTES) == CHUNK_BYTES;
    }
    check(ok, "write every chunk");
    check(file_close(handle) == FILE_SUCCESS, "close after writing");

    // Re-open, read the same bytes back
    handle = file_open(TEST_FILE, "r");
    check(handle != FILE_FAIL, "re-open for reading");
    ok = 1;
    for (chunk = 0; ok && chunk < NUM_CHUNKS; chunk++) {
        bzero(buf, CHUNK_BYTES);
        ok = file_read(handle, buf, CHUNK_BYTES) == CHUNK_BYTES &&
             matches(buf, chunk * CHUNK_BYTES, CHUNK_BYTES);
    }
    check(ok, "read back the same bytes");

    // End of file, seek, and mode checks
    check(file_read(handle, buf, 1) == FILE_FAIL, "read at end of file fails");
    check(file_seek(handle, -TAIL_BYTES, FILE_SEEK_END) == FILE_SUCCESS, "seek clears eof");
    check(file_read(handle, buf, CHUNK_BYTES) == TAIL_BYTES &&
          matches(buf, file_bytes - TAIL_BYTES, TAIL_BYTES), "short read at the tail");
    check(file_write(handle, buf, 1) == FILE_FAIL, "write in \"r\" mode fails");
    check(file_close(handle) == FILE_SUCCESS, "close after reading");

    // Append, rename, delete
    handle = file_open(TEST_FILE, "a");
    check(handle != FILE_FAIL, "open for appending");
    buf[0] = pattern(file_bytes);
    check(file_write(handle, buf, 1) == 1, "append one byte");
    check(file_close(handle) == FILE_SUCCESS, "close after appending");

    check(file_rename(TEST_FILE, "filetest.new") == FILE_SUCCESS, "rename");
    check(file_open(TEST_FILE, "r") == FILE_FAIL, "old name is gone");
    handle = file_open("filetest.new", "r");
    check(handle != FILE_FAIL, "open by new name");
    check(file_seek(handle, file_bytes, FILE_SEEK_SET) == FILE_SUCCESS &&
          file_read(handle, buf, CHUNK_BYTES) == 1 &&
          matches(buf, file_bytes, 1), "appended byte survived");
    check(file_close(handle) == FILE_SUCCESS, "close renamed file");
    check(file_delete("filetest.new") == FILE_SUCCESS, "delete");
    check(file_open("filetest.new", "r") == FILE_FAIL, "deleted file is gone");

    Printf("filetest (%d): ALL TESTS PASSED\n", getpid());
}