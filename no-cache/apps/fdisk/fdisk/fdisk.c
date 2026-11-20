#include "dfs_shared.h"
#include "os/disk.h"
#include "usertraps.h"
#include "misc.h"

#include "fdisk.h"

//dfs_superblock sb;
//dfs_inode inodes[DFS_INODE_MAX_NUM];
//uint32 fbv[DFS_FBV_MAX_NUM_WORDS];

int diskblocksize = 0; // These are global in order to speed things up
int disksize = 0;            // (i.e. fewer traps to OS to get the same number)
int num_filesystem_blocks = 0;

int FdiskWriteBlock(uint32 blocknum, dfs_block *b); //You can use your own function. This function
//calls disk_write_block() to write physical blocks to disk

void main (int argc, char *argv[])
{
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

    // Make sure the disk exists before doing anything else
    if (disk_create() == DISK_FAIL) {
        Printf("fdisk (%d): ERROR - Failed to format disk!\n", getpid());
        return;
    }

    // Invalidate Drive
    dfs_superblock sb;
    bzero((char*)&sb, sizeof(sb));
    disk_write_block(FDISK_SUPERBLOCK_DISKB_START, (char*)&sb);

    // Boot (DISKB 0)
    dfs_block zero;
    bzero((char*)&zero, diskblocksize);
    disk_write_block(FDISK_BOOT_DISKB_START, (char*)&zero);


    // Inodes (FSB 1-33)
    const int diskb_ratio = FS_BLOCK_SIZE / diskblocksize;
    int i;
    for (i = FDISK_INODE_ARR_FSB_START; i < FDISK_INODE_NUM_BLOCKS; i++) {
        disk_write_block(i*diskb_ratio, (char*)&zero);
    }

    // FBV (FSB 33-40)
    // Mark Boot, Superblock, Inode Array and FBV as reserved
    int blocks_left_to_reserve = FDISK_FBV_FSB_END + 1;
    dfs_block fbv;

    int j;
    for (j = FDISK_FBV_FSB_START; j <= FDISK_FBV_FSB_END; j++) {
        for (i = 0; i < diskblocksize; i++) {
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
        disk_write_block(j*diskb_ratio, (char*)&fbv);
    }

    // Superblock (DISKB 1)
    // Validates the file system so do last
    sb.valid = 1;
    sb.block_size = FS_BLOCK_SIZE;
    sb.num_blocks = disksize / FS_BLOCK_SIZE;
    sb.inode_block = FDISK_INODE_ARR_FSB_START;
    sb.num_inodes = FDISK_INODE_NUM_BLOCKS;
    sb.freemap_block = FDISK_FBV_FSB_START;
    disk_write_block(FDISK_SUPERBLOCK_DISKB_START, (char*)&sb);

    // Write all inodes as not in use and empty (all zeros)
    // Next, setup free block vector (fbv) and write free block vector to the disk
    // Finally, setup superblock as valid filesystem and write superblock and boot record to disk:
    // boot record is all zeros in the first physical block, and superblock structure goes into the second physical block
    Printf("fdisk (%d): Formatted DFS disk for %d bytes.\n", getpid(), disksize);
}

int FdiskWriteBlock(uint32 blocknum, dfs_block *b) {
    // STUDENT: put your code here
}
