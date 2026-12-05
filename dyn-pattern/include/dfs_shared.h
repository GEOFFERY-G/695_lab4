#ifndef __DFS_SHARED__
#define __DFS_SHARED__

#include "stdtypes.h"

#define DFS_MAX_FILESYSTEM_SIZE 0x4000000  // 64MB

#define DFS_FAIL -1
#define DFS_SUCCESS 1

#define DISK_BOOT_DISKB_START   0
#define DISK_SUPERBLOCK_DISKB_START  1

typedef struct dfs_superblock {
    // STUDENT: put superblock internals here
    uint32 block_size;
    uint32 num_blocks;
    uint32 inode_block;
    uint32 num_inodes;
    uint32 fbv_block;
    uint8 valid;
} dfs_superblock;

#define DFS_MAX_BLOCKSIZE 1024  // Must be an integer multiple of the disk blocksize

typedef struct dfs_block {
    char data[DFS_MAX_BLOCKSIZE];
} dfs_block;


#define DFS_MAX_FILENAME_LENGTH 72 // 128 - 17 (size of inode w/o filename)
#define DFS_INODE_DIRECT_BLOCK_AMT 10
typedef struct dfs_inode {
    // STUDENT: put inode structure internals here
    // IMPORTANT: sizeof(dfs_inode) MUST return 128 in order to fit in enough
    // inodes in the filesystem (and to make your life easier).  To do this,
    // adjust the maximumm length of the filename until the size of the overall inode
    // is 128 bytes.
    uint32 size;      // maximum byte written to file
    uint32 blocks[DFS_INODE_DIRECT_BLOCK_AMT];
    uint32 i_blocks;  // single indirect table (32 bptrs)
    uint32 ii_blocks; // double indirect table (32*32 = 1024 bptrs)
    uint8 valid;
    char filename[DFS_MAX_FILENAME_LENGTH];
} dfs_inode;


#endif
