#include "dfs_shared.h"
#include "files_shared.h"
#include "usertraps.h"
#include "misc.h"

#include "fdisk.h"

inline static void check_err(int expr, char *msg) {
    if (expr == DISK_FAIL) {
        Printf("fdisk.c (%d): ERROR - ", getpid());
        Printf(msg);
        Exit();
    }
}

//dfs_superblock sb;
//dfs_inode inodes[DFS_INODE_MAX_NUM];
//uint32 fbv[DFS_FBV_MAX_NUM_WORDS];

int diskblocksize = 0; // These are global in order to speed things up
int disksize = 0;            // (i.e. fewer traps to OS to get the same number)
int num_filesystem_blocks = 0;

int FdiskWriteBlock(uint32 fs_blocknum, dfs_block *b);

void main (int argc, char *argv[])
{
    dfs_block zero;
    int i;

    // STUDENT: put your code here. Follow the guidelines below. They are just the main steps.
    // You need to think of the finer details. You can use bzero() to zero out bytes in memory

    //Initializations and argc check
    // TODO: There aren't any right???

    // Need to invalidate filesystem before writing to it to make sure that the OS
    // doesn't wipe out what we do here with the old version in memory
    // You can use dfs_invalidate(); but it will be implemented in Problem 2. You can just do
    // sb.valid = 0

    disksize = disk_size();
    diskblocksize = disk_blocksize();
    num_filesystem_blocks = disksize / FS_BLOCK_SIZE;

    // Invalidate Drive
    dfs_invalidate();

    check_err(disk_create(), "Failed to format disk!\n");

    // Boot (DISKB 0)
    bzero((char*)&zero, sizeof(dfs_block));
    check_err(disk_write_block(DISK_BOOT_DISKB_START, zero.data),
              "Failed to write boot block!\n");

    // Inodes (FSB 1-32)
    for (i = FDISK_INODE_ARR_FSB_START; i < FDISK_INODE_ARR_FSB_START+FDISK_INODE_NUM_BLOCKS; i++) {
        check_err(FdiskWriteBlock(i, &zero),
                  "Failed to write inode table block!\n");
    }

    // FBV (FSB 33-40)
    // Mark Boot, Superblock, Inode Array and FBV as reserved
    {
        int blocks_left_to_reserve;
        int j;
        blocks_left_to_reserve = FDISK_FBV_FSB_END + 1;
        for (j = FDISK_FBV_FSB_START; j <= FDISK_FBV_FSB_END; j++) {
            dfs_block fbv;
            for (i = 0; i < FS_BLOCK_SIZE; i++) {
                if (blocks_left_to_reserve >= 8) {
                    fbv.data[i] = 0xFF;
                    blocks_left_to_reserve -= 8;
                } else if (blocks_left_to_reserve > 0) {
                    fbv.data[i] = 0xFF >> (8 - blocks_left_to_reserve);
                    blocks_left_to_reserve = 0;
                } else {
                    fbv.data[i] = 0x0;
                }
            }
            if (j == FDISK_FBV_FSB_END) {
                // Mark the last filesystem block as reserved for the duplicate superblock.
                fbv.data[FS_BLOCK_SIZE - 1] |= 0x80;
            }
            check_err(FdiskWriteBlock(j, &fbv),
                    "Failed to write free block vector block!\n");
        }
    }

    // Superblock (physical block 1) and duplicate (last physical block)
    // Validates the file system so do last
    {
        dfs_block superblock;
        dfs_superblock sb;
        const uint32 last_disk_block = disksize / diskblocksize - 1;

        bzero((char*)&sb, sizeof(sb));
        sb.valid = 1;
        sb.block_size = FS_BLOCK_SIZE;
        sb.num_blocks = disksize / FS_BLOCK_SIZE;
        sb.inode_block = FDISK_INODE_ARR_FSB_START;
        sb.num_inodes = FDISK_INODE_NUM_BLOCKS * (FS_BLOCK_SIZE / sizeof(dfs_inode));
        sb.fbv_block = FDISK_FBV_FSB_START;

        bzero(superblock.data, sizeof(superblock.data));
        bcopy((char*)&sb, superblock.data, sizeof(sb));
        check_err(
                disk_write_block(last_disk_block, superblock.data),
                "Failed to write duplicate superblock!\n"
                );
        check_err(
                disk_write_block(DISK_SUPERBLOCK_DISKB_START, superblock.data),
                "Failed to write primary superblock!\n"
                );
    }

    // Write all inodes as not in use and empty (all zeros)
    // Next, setup free block vector (fbv) and write free block vector to the disk
    // Finally, setup superblock as valid filesystem and write superblock and boot record to disk:
    // boot record is all zeros in the first physical block, and superblock structure goes into the second physical block
    Printf("fdisk (%d): Formatted DFS disk for %d bytes.\n", getpid(), disksize);
}

int FdiskWriteBlock(uint32 blocknum, dfs_block *b) {
    // STUDENT: put your code here
    int i;
    int rtv;
    int bytes_written = 0;

    int disk_blocknum = blocknum * (FS_BLOCK_SIZE / diskblocksize);
    for (i = 0; i < FS_BLOCK_SIZE / diskblocksize; i++) {
        rtv = disk_write_block(disk_blocknum + i, b->data + i*diskblocksize);
        if (rtv == DISK_FAIL)
            return rtv;
        bytes_written += rtv;
    }
    return bytes_written;
}
