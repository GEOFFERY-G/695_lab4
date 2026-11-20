#ifndef __FDISK_H__
#define __FDISK_H__

typedef unsigned int uint32;

#include "dfs_shared.h" // This gets us structures and #define's from main filesystem driver


#define FDISK_INODE_BLOCK_START 1 // Starts after super block (block 0 holds MBR (phys 0) and superblock (phys 1))
#define FDISK_INODE_NUM_BLOCKS 32 // Number of file system blocks to use for inodes

// Where the boot record and superblock reside in the filesystem
#define FDISK_BOOT_FSB_START             0
#define FDISK_INODE_ARR_FSB_START        1
#define FDISK_FBV_FSB_START        33
#define FDISK_DATA_BLOCKS_FSB_START      41
#define FDISK_DUP_SUPERBLOCK_FSB_START   65535

#define FDISK_INODE_ARR_FSB_END FDISK_FBV_FSB_START-1
#define FDISK_FBV_FSB_END       FDISK_DATA_BLOCKS_FSB_START-1
#define FDISK_DATA_BLOCKS_END   FDISK_DUP_SUPERBLOCK_FSB_START-1

// DISK Block
#define FDISK_BOOT_DISKB_START        0
#define FDISK_SUPERBLOCK_DISKB_START  1

#ifndef NULL
#define NULL (void *)0x0
#endif

//STUDENT: define additional parameters here, if any

#define FS_BLOCK_SIZE 1024

#endif
