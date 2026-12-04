#include "ostraps.h"
#include "dlxos.h"
#include "dfs.h"
#include "ostests.h"

#define INDIRECT_TEST_BLOCKS (DFS_INODE_DIRECT_BLOCK_AMT + 2)

// Sparse file layout: write block 0 and the second double-indirect data block
// (block 267 with 1024-byte blocks). Every virtual block between them is a hole.
#define SPARSE_HIGH_VBLOCK(block_size) (DFS_INODE_DIRECT_BLOCK_AMT + (block_size) / sizeof(uint32) + 1)

// These are test inputs. With zero-based byte offsets:
// - A 27-byte write starting at 13 changes bytes 13 through 39 inside block 0.
// - Starting 9 bytes before the boundary splits a 31-byte write into 9 and 22.
// - A 73-byte tail leaves 51 untouched bytes after that second write.
// Both writes leave known bytes on either side to catch accidental overwrites.
#define UNALIGNED_TAIL_BYTES 73
#define IN_BLOCK_PATCH_START 13
#define IN_BLOCK_PATCH_BYTES 27
#define CROSS_BLOCK_PATCH_BEFORE 9
#define CROSS_BLOCK_PATCH_BYTES 31

enum test_file_kind { UNALIGNED_FILE, INDIRECT_FILE, SPARSE_FILE };

static char unaligned_name[] = "ostests-q4-unaligned";
static char indirect_name[] = "ostests-q4-indirect";
static char sparse_name[] = "ostests-q4-sparse";

// Compare one result and print the operation and offset on failure.
static int CheckResult(const char *operation, int offset, int actual, int expected)
{
    if (actual == expected) {
        return 1;
    }
    printf("Q4 FAIL: %s at offset %d returned %d, expected %d\n",
           operation, offset, actual, expected);
    return 0;
}

// Read the DFS block size from the formatted disk so the tests use its actual boundaries.
static int ReadTestBlockSize(void)
{
    disk_block block;
    dfs_superblock superblock;
    int disk_bytes = DiskBytesPerBlock();

    if (!CheckResult("read superblock", 0,
                     DiskReadBlock(DISK_SUPERBLOCK_DISKB_START, &block), disk_bytes)) {
        return DFS_FAIL;
    }
    bcopy(block.data, (char *)&superblock, sizeof(superblock));
    /* The mounted DFS clears the on-disk valid flag until clean shutdown. */
    // Check that:
    // 1) fileblock size is not smaller than disk block size
    // 2) file block size is not bigger than max blocksize
    // 3) file block size is an integer multiple of disk block size
    if (superblock.block_size < disk_bytes ||
        superblock.block_size > DFS_MAX_BLOCKSIZE || superblock.block_size % disk_bytes != 0) {
        printf("Q4 FAIL: invalid filesystem geometry, block size %d\n", superblock.block_size);
        return DFS_FAIL;
    }
    return superblock.block_size;
}

// Generate the same test byte at this offset on both simulator runs. Multiplying
// by 17 varies adjacent bytes. Adding 37 per DFS block and 1 per 256 bytes
// distinguishes blocks and chunks that would otherwise repeat. Keep the low eight bits.
static unsigned char PatternByte(int offset, int block_size)
{
    return (unsigned char)(offset * 17 + offset / block_size * 37 + offset / 256);
}

// Test block allocation, a full-block write and read, and release of the scratch block.
static int TestRawBlock(int block_size)
{
    dfs_block buffer;
    int blocknum = DfsAllocateBlock();
    int passed;
    int i;

    if (blocknum == DFS_FAIL) {
        printf("Q4 FAIL: allocate scratch DFS block\n");
        return 0;
    }
    // Fill the block with the repeatable byte pattern.
    for (i = 0; i < block_size; i++) {
        buffer.data[i] = PatternByte(i, block_size);
    }
    passed = CheckResult("write scratch DFS block", 0,
                         DfsWriteBlock(blocknum, &buffer), block_size);
    if (passed) {
        // Flip every bit so a read that skips bytes leaves a detectable mismatch.
        for (i = 0; i < block_size; i++) {
            buffer.data[i] = PatternByte(i, block_size) ^ 0xff;
        }
        passed = CheckResult("read scratch DFS block", 0,
                             DfsReadBlock(blocknum, &buffer), block_size);
    }

    // Check that the read restored every original byte.
    for (i = 0; passed && i < block_size; i++) {
        passed = CheckResult("scratch DFS block byte", i,
                             (unsigned char)buffer.data[i], PatternByte(i, block_size));
    }
    return CheckResult("free scratch DFS block", 0, DfsFreeBlock(blocknum), DFS_SUCCESS) && passed;
}

// Return the expected length in bytes. The small file ends partway through its second block.
static int TestFileSize(int block_size, enum test_file_kind kind)
{
    if (kind == UNALIGNED_FILE) {
        return block_size + UNALIGNED_TAIL_BYTES;
    }
    if (kind == SPARSE_FILE) {
        return (SPARSE_HIGH_VBLOCK(block_size) + 1) * block_size;
    }
    return INDIRECT_TEST_BLOCKS * block_size;
}

// Write a range of known bytes and check the byte count. A mask of 0xff flips each byte for an overwrite.
static int WritePattern(int handle, int block_size, int offset, int count, int mask,
                        const char *operation)
{
    dfs_block buffer;
    int i;

    for (i = 0; i < count; i++) {
        buffer.data[i] = PatternByte(offset + i, block_size) ^ mask;
    }
    return CheckResult(operation, offset,
                       DfsInodeWriteBytes(handle, buffer.data, offset, count), count);
}

// Write two full blocks at their virtual byte offsets, leaving the entire gap unwritten.
static int WriteSparseTestFile(int handle, int block_size)
{
    int high_offset = SPARSE_HIGH_VBLOCK(block_size) * block_size;

    return WritePattern(handle, block_size, 0, block_size, 0, "write first sparse block") &&
           WritePattern(handle, block_size, high_offset, block_size, 0, "write double-indirect sparse block");
}

// For the sparse file, write only the endpoints and leave the gap unmapped.
// Test unaligned writes by overwriting one range inside a block and another across its boundary.
// For the indirect-addressing test, write enough full blocks to use two entries in the indirect table.
static int WriteTestFile(int handle, int block_size, enum test_file_kind kind)
{
    int size;
    int offset;
    int count;

    if (kind == SPARSE_FILE) {
        return WriteSparseTestFile(handle, block_size);
    }

    size = TestFileSize(block_size, kind);
    for (offset = 0; offset < size; offset += block_size) {
        count = min(block_size, size - offset);
        if (!WritePattern(handle, block_size, offset, count, 0, "write test file data")) {
            return 0;
        }
    }
    if (kind == UNALIGNED_FILE) {
        return WritePattern(handle, block_size, IN_BLOCK_PATCH_START, IN_BLOCK_PATCH_BYTES, 0xff,
                            "overwrite within block") &&
               WritePattern(handle, block_size, block_size - CROSS_BLOCK_PATCH_BEFORE,
                            CROSS_BLOCK_PATCH_BYTES, 0xff, "overwrite across block boundary");
    }
    return 1;
}

// Compute the final byte at this offset, including either overwrite in the small file.
static unsigned char ExpectedFileByte(int offset, int block_size, enum test_file_kind kind)
{
    int cross_block_start = block_size - CROSS_BLOCK_PATCH_BEFORE;
    unsigned char expected = PatternByte(offset, block_size);

    // The two patch writes flipped every bit. Apply the same flip to the expected
    // byte only inside those ranges. Outside them, the original byte must survive.
    if (kind == UNALIGNED_FILE &&
        ((offset >= IN_BLOCK_PATCH_START && offset < IN_BLOCK_PATCH_START + IN_BLOCK_PATCH_BYTES) ||
         (offset >= cross_block_start && offset < cross_block_start + CROSS_BLOCK_PATCH_BYTES))) {
        expected ^= 0xff;
    }
    return expected;
}

// Check the file length and every byte, including the neighbors of both overwrites.
// Each skipped sparse block must have no disk mapping and read back as zeros.
// Running this again after restart checks that the inode and its data survived shutdown.
static int VerifyTestFile(int handle, int block_size, enum test_file_kind kind, const char *name)
{
    // The second read of the small test file starts and ends off a block boundary.
    int read_step = kind == UNALIGNED_FILE ? block_size - 17 : block_size;
    int size = TestFileSize(block_size, kind);
    dfs_block buffer;
    dfs_block expected;
    int offset;
    int count;
    int i;

    if (!CheckResult(name, 0, DfsInodeFilesize(handle), size)) {
        return 0;
    }
    for (offset = 0; offset < size; offset += count) {
        int hole = kind == SPARSE_FILE && offset >= block_size && offset < size - block_size;
        if (hole && !CheckResult("sparse hole mapping", offset,
                                 DfsInodeTranslateVirtualToFilesys(handle, offset / block_size),
                                 DFS_FAIL)) {
            return 0;
        }
        count = min(read_step, size - offset);
        for (i = 0; i < count; i++) {
            expected.data[i] = hole ? 0 : ExpectedFileByte(offset + i, block_size, kind);
            buffer.data[i] = expected.data[i] ^ 0xff;
        }
        if (!CheckResult(name, offset, DfsInodeReadBytes(handle, buffer.data, offset, count), count)) {
            return 0;
        }

        // Check each individual byte
        for (i = 0; i < count; i++) {
            if (!CheckResult(name, offset + i, (unsigned char)buffer.data[i],
                             (unsigned char)expected.data[i])) {
                return 0;
            }
        }
    }
    return 1;
}

// Delete the test file and check that looking up its name now fails.
static int DeleteTestFile(int handle, char *name)
{
    int result = DfsInodeDelete(handle);

    if (result != DFS_SUCCESS) {
        printf("Q4 FAIL: delete test file %s returned %d, expected %d\n",
               name, result, DFS_SUCCESS);
        return 0;
    }
    result = DfsInodeFilenameExists(name);
    if (result != DFS_FAIL) {
        printf("Q4 FAIL: lookup after deleting test file %s returned handle %d\n", name, result);
        return 0;
    }
    return 1;
}

// Test persistence in two simulator runs. W creates and checks the three files.
// The persistence phase (P) finds those files by name, checks their saved contents, and deletes them.
// Run fdisk once on a test disk, then launch these commands from no-cache/bin.
// Let each simulator exit normally and keep the same disk image between runs.
// dlxsim -x os.dlx.obj -a -D W -u ostests.dlx.obj
// dlxsim -x os.dlx.obj -a -D P -u ostests.dlx.obj
void RunOSTests(void)
{
    int write_phase = dindex(debugstr, 'W') != NULL;
    int persistence_phase = dindex(debugstr, 'P') != NULL;
    int block_size;
    int unaligned;
    int indirect;
    int sparse;

    // Each boot runs exactly one phase. Equal flags mean both or neither were selected.
    if (write_phase == persistence_phase) {
        printf("Q4: select -D W to write test files or -D P to test persistence after restart\n");
        return;
    }
    block_size = ReadTestBlockSize();
    if (block_size == DFS_FAIL) {
        return;
    }
    // Lookups only check for existing files. Only the write run may create them.
    unaligned = DfsInodeFilenameExists(unaligned_name);
    indirect = DfsInodeFilenameExists(indirect_name);
    sparse = DfsInodeFilenameExists(sparse_name);

    // WRITE PHASE
    if (write_phase) {
        if (unaligned != DFS_FAIL || indirect != DFS_FAIL || sparse != DFS_FAIL) {
            printf("Q4 FAIL: test file already exists; run the persistence phase with -D P\n");
            return;
        }
        if (!TestRawBlock(block_size)) {
            return;
        }

        // Recreate files for a write phase test
        unaligned = DfsInodeOpen(unaligned_name);
        indirect = DfsInodeOpen(indirect_name);
        sparse = DfsInodeOpen(sparse_name);
        if (unaligned == DFS_FAIL || indirect == DFS_FAIL || sparse == DFS_FAIL) {
            printf("Q4 FAIL: could not create all three test files\n");
            return;
        }

        if (!WriteTestFile(unaligned, block_size, UNALIGNED_FILE) ||
            !WriteTestFile(indirect, block_size, INDIRECT_FILE) ||
            !WriteTestFile(sparse, block_size, SPARSE_FILE)) {
            return;
        }
        if (!VerifyTestFile(unaligned, block_size, UNALIGNED_FILE, unaligned_name) ||
            !VerifyTestFile(indirect, block_size, INDIRECT_FILE, indirect_name) ||
            !VerifyTestFile(sparse, block_size, SPARSE_FILE, sparse_name)) {
            return;
        }

        printf("Q4 WRITE PASS: scratch block, unaligned writes, %d contiguous blocks and sparse double-indirect file verified\n",
               INDIRECT_TEST_BLOCKS);
        printf("Q4: let the simulator exit normally, then restart with -D P on the same disk\n");
    }

    // PERSISTENCE PHASE
    else if (persistence_phase) {
        // All three test files should already exist.
        if (unaligned == DFS_FAIL || indirect == DFS_FAIL || sparse == DFS_FAIL) {
            printf("Q4 FAIL: test file handles (%s=%d, %s=%d, %s=%d)\n",
                   unaligned_name, unaligned, indirect_name, indirect, sparse_name, sparse);
            return;
        }
        if (!VerifyTestFile(unaligned, block_size, UNALIGNED_FILE, unaligned_name) ||
            !VerifyTestFile(indirect, block_size, INDIRECT_FILE, indirect_name) ||
            !VerifyTestFile(sparse, block_size, SPARSE_FILE, sparse_name)
        ) {
            return;
        }
        if (DeleteTestFile(unaligned, unaligned_name) &&
            DeleteTestFile(indirect, indirect_name) &&
            DeleteTestFile(sparse, sparse_name)
        ) {
            printf("Q4 PERSISTENCE PASS: all three test files matched after restart and were deleted\n");
        }
    }

    return;
}
