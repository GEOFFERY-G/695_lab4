#ifndef __DFS_H__
#define __DFS_H__

#include "dfs_shared.h"
#include "disk.h"

#define DFS_MAX_INODES_ARR_SIZE 256

// WARN: Not sure if this is legal to assume. The handout says
// "The DLXOS File System uses a configurable block size, with the
// restriction that the file system block size must be an integer
// multiple of the physical block size." We don't really know that
// physical block size is 256, so theoretically, we shouldn't know
// this?
// Use one physical block as the lower bound when sizing the array.
#define DFS_MAX_FBV_BYTES ((DFS_MAX_FILESYSTEM_SIZE / DISK_BLOCKSIZE + 7) / 8)
#define DFS_CACHE_NUM_SLOTS 32
#define DFS_CACHE_NUM_HISTORY 4096
#define DFS_CACHE_BUSY_WINDOW 4
#define DFS_CACHE_AGING_PERIOD (128 * DFS_CACHE_NUM_SLOTS)

void DfsModuleInit();
void DfsInvalidate();
int DfsOpenFileSystem();
int DfsCloseFileSystem();

/* Block Functions */
int DfsAllocateBlock();
int DfsFreeBlock(uint32 blocknum);
int DfsReadBlock(uint32 blocknum, dfs_block *b);
int DfsWriteBlock(uint32 blocknum, dfs_block *b);

int DfsReadBlockUncached(uint32 blocknum, dfs_block *b);
int DfsWriteBlockUncached(uint32 blocknum, dfs_block *b);

/* Buffer Cache Functions */
int DfsCacheHit(uint32 blocknum);
int DfsCacheAllocateSlot(uint32 blocknum);
int DfsCacheFlush();

/* Inode Function */
int DfsFilenameLength(const char *filename);
int DfsInodeFilenameExists(const char *filename);
int DfsInodeOpen(const char *filename);
int DfsInodeDelete(uint32 handle);
int DfsInodeDeleteByFilename(const char *filename);
int DfsInodeRename(const char *oldname, const char *newname);
int DfsInodeReadBytes(uint32 handle, void *mem, int start_byte, int num_bytes);
int DfsInodeWriteBytes(uint32 handle, void *mem, int start_byte, int num_bytes);
int DfsInodeFilesize(uint32 handle);
int DfsInodeAllocateVirtualBlock(uint32 handle, uint32 virtual_blocknum);
int DfsInodeTranslateVirtualToFilesys(uint32 handle, uint32 virtual_blocknum);

#endif // __DFS_H__
