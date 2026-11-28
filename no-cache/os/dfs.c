#include "dfs_shared.h"
#include "ostraps.h"
#include "usertraps.h"
#include "dlxos.h"
#include "traps.h"
#include "queue.h"
#include "disk.h"
#include "dfs.h"
#include "synch.h"
#include "stdtypes.h"

static dfs_inode inodes[DFS_MAX_INODES_ARR_SIZE]; // all inodes
static dfs_superblock sb; // superblock
static uint32 fbv[DFS_MAX_FBV_SIZE]; // Free block vector

static lock_t mutex_inodes;
static lock_t mutex_fbv;

static uint32 negativeone = 0xFFFFFFFF;
static inline uint32 invert(uint32 n) { return n ^ negativeone; }

// You have already been told about the most likely places where you should use locks. You may use
// additional locks if it is really necessary.

// STUDENT: put your file system level functions below.
// Some skeletons are provided. You can implement additional functions.

///////////////////////////////////////////////////////////////////
// Non-inode functions first
///////////////////////////////////////////////////////////////////

//-----------------------------------------------------------------
// DfsModuleInit is called at boot time to initialize things and
// open the file system for use.
//-----------------------------------------------------------------

//TODO: Verify this
void DfsModuleInit() {
// You essentially set the file system as invalid and then open
// using DfsOpenFileSystem().
    DfsInvalidate();
    DfsOpenFileSystem();
}

//-----------------------------------------------------------------
// DfsInavlidate marks the current version of the filesystem in
// memory as invalid.  This is really only useful when formatting
// the disk, to prevent the current memory version from overwriting
// what you already have on the disk when the OS exits.
// Syscall for dfs_invalidate()
//-----------------------------------------------------------------
void DfsInvalidate() {
    sb.valid = 0;
}


static int DfsWriteSuperblocks(const dfs_superblock *superblock) {
    disk_block block;
    const uint32 last_disk_block = DiskSize() / DiskBytesPerBlock() - 1;

    bzero(block.data, sizeof(block.data));
    bcopy((char*)superblock, block.data, sizeof(*superblock));
    if (DiskWriteBlock(last_disk_block, &block) == DISK_FAIL ||
        DiskWriteBlock(DISK_SUPERBLOCK_DISKB_START, &block) == DISK_FAIL) {
        return DFS_FAIL;
    }
    return DFS_SUCCESS;
}


static int DfsBlockReadBytesRange(uint32 first_block, void *dest, uint32 num_bytes) {
    dfs_block block;
    char *out = (char *)dest;
    uint32 offset;

    for (offset = 0; offset < num_bytes; offset += sb.block_size) {
        const uint32 blocknum = first_block + offset / sb.block_size;
        const uint32 remaining = num_bytes - offset;
        const uint32 copy_size = remaining < sb.block_size
            ? remaining : sb.block_size;

        if (DfsReadBlock(blocknum, &block) == DFS_FAIL) {
            return DFS_FAIL;
        }
        bcopy(block.data, out + offset, copy_size);
    }

    return DFS_SUCCESS;
}

//-------------------------------------------------------------------
// DfsOpenFileSystem loads the file system metadata from the disk
// into memory.  Returns DFS_SUCCESS on success, and DFS_FAIL on
// failure.
//-------------------------------------------------------------------

int DfsOpenFileSystem() {
   disk_block superblock;

// Check that filesystem is not already open
    if (sb.valid) {
        printf("DfsOpenFileSystem (%d) - Error: A valid file system is already open.\n", getpid());
        GracefulExit();
    }

//Basic steps:
// Read superblock from disk.  Note this is using the disk read rather
// than the DFS read function because the DFS read requires a valid
// filesystem in memory already, and the filesystem cannot be valid
// until we read the superblock. Also, we don't know the block size
// until we read the superblock, either.
    if (DiskReadBlock(DISK_SUPERBLOCK_DISKB_START, &superblock) == DISK_FAIL) {
        return DFS_FAIL;
    }
    bcopy(superblock.data, (char*)&sb, sizeof(sb));
    if (!sb.valid) {
        return DFS_FAIL;
    }

// All other blocks are sized by virtual block size:
// Read inodes
// Read free block vector
    {
        dfs_block block;
        const uint32 inode_bytes = sb.num_inodes * sizeof(dfs_inode);
        const uint32 fbv_bytes = (sb.num_blocks + 7) / 8;

        if (sb.num_inodes > DFS_MAX_INODES_ARR_SIZE ||
            sb.block_size == 0 || sb.block_size > sizeof(block.data) ||
            sb.block_size % DiskBytesPerBlock() != 0 ||
            sb.num_blocks < 2 || sb.num_blocks > DiskSize() / sb.block_size) {
            printf("DfsOpenFileSystem (%d) - Error: Disk not formatted correctly.\n", getpid());
            sb.valid = 0;
            return DFS_FAIL;
        }

        if (DfsBlockReadBytesRange(sb.inode_block, inodes, inode_bytes) == DFS_FAIL ||
                DfsBlockReadBytesRange(sb.fbv_block, fbv, fbv_bytes) == DFS_FAIL) {
            sb.valid = 0;
            return DFS_FAIL;
        }
    }

// Change superblock to be invalid, write back to disk, then change
// it back to be valid in memory
    sb.valid = 0;
    if (DfsWriteSuperblocks(&sb) == DFS_FAIL) {
        return DFS_FAIL;
    }
    sb.valid = 1;
    return DFS_SUCCESS;
}


//-------------------------------------------------------------------
// DfsCloseFileSystem writes the current memory version of the
// filesystem metadata to the disk, and invalidates the memory's
// version.
//-------------------------------------------------------------------
int DfsCloseFileSystem() {
    if(DfsWriteSuperblocks(&sb) == DFS_FAIL) {
        return DFS_FAIL;
    }
    DfsInvalidate();
    return DFS_SUCCESS;
}


//-----------------------------------------------------------------
// DfsAllocateBlock allocates a DFS block for use. Remember to use
// locks where necessary.
//-----------------------------------------------------------------
int DfsAllocateBlock() {
// Check that file system has been validly loaded into memory
// Find the first free block using the free block vector (FBV), mark it in use
// Return handle to block
    if (!sb.valid) {
        return DFS_FAIL;
    }

    return DFS_SUCCESS;
}


//-----------------------------------------------------------------
// DfsFreeBlock deallocates a DFS block.
//-----------------------------------------------------------------

int DfsFreeBlock(uint32 blocknum) {

}


//-----------------------------------------------------------------
// DfsReadBlock reads an allocated DFS block from the disk
// (which could span multiple physical disk blocks).  The block
// must be allocated in order to read from it.  Returns DFS_FAIL
// on failure, and the number of bytes read on success.
//-----------------------------------------------------------------

int DfsReadBlock(uint32 blocknum, dfs_block *b) {


}


//-----------------------------------------------------------------
// DfsWriteBlock writes to an allocated DFS block on the disk
// (which could span multiple physical disk blocks).  The block
// must be allocated in order to write to it.  Returns DFS_FAIL
// on failure, and the number of bytes written on success.
//-----------------------------------------------------------------

int DfsWriteBlock(uint32 blocknum, dfs_block *b){

}


////////////////////////////////////////////////////////////////////////////////
// Inode-based functions
////////////////////////////////////////////////////////////////////////////////

//-----------------------------------------------------------------
// DfsInodeFilenameExists looks through all the inuse inodes for
// the given filename. If the filename is found, return the handle
// of the inode. If it is not found, return DFS_FAIL.
//-----------------------------------------------------------------

int DfsInodeFilenameExists(char *filename) {

}


//-----------------------------------------------------------------
// DfsInodeOpen: search the list of all inuse inodes for the
// specified filename. If the filename exists, return the handle
// of the inode. If it does not, allocate a new inode for this
// filename and return its handle. Return DFS_FAIL on failure.
// Remember to use locks whenever you allocate a new inode.
//-----------------------------------------------------------------

int DfsInodeOpen(char *filename) {

}


//-----------------------------------------------------------------
// DfsInodeDelete de-allocates any data blocks used by this inode,
// including the indirect addressing block if necessary, then mark
// the inode as no longer in use. Use locks when modifying the
// "inuse" flag in an inode.Return DFS_FAIL on failure, and
// DFS_SUCCESS on success.
//-----------------------------------------------------------------

int DfsInodeDelete(uint32 handle) {

}


//-----------------------------------------------------------------
// DfsInodeReadBytes reads num_bytes from the file represented by
// the inode handle, starting at virtual byte start_byte, copying
// the data to the address pointed to by mem. Return DFS_FAIL on
// failure, and the number of bytes read on success.
//-----------------------------------------------------------------

int DfsInodeReadBytes(uint32 handle, void *mem, int start_byte, int num_bytes) {

}


//-----------------------------------------------------------------
// DfsInodeWriteBytes writes num_bytes from the memory pointed to
// by mem to the file represented by the inode handle, starting at
// virtual byte start_byte. Note that if you are only writing part
// of a given file system block, you'll need to read that block
// from the disk first. Return DFS_FAIL on failure and the number
// of bytes written on success.
//-----------------------------------------------------------------

int DfsInodeWriteBytes(uint32 handle, void *mem, int start_byte, int num_bytes) {


}


//-----------------------------------------------------------------
// DfsInodeFilesize simply returns the size of an inode's file.
// This is defined as the maximum virtual byte number that has
// been written to the inode thus far. Return DFS_FAIL on failure.
//-----------------------------------------------------------------

int DfsInodeFilesize(uint32 handle) {

}


//-----------------------------------------------------------------
// DfsInodeAllocateVirtualBlock allocates a new filesystem block
// for the given inode, storing its blocknumber at index
// virtual_blocknumber in the translation table. If the
// virtual_blocknumber resides in the indirect address space, and
// there is not an allocated indirect addressing table, allocate it.
// Return DFS_FAIL on failure, and the newly allocated file system
// block number on success.
//-----------------------------------------------------------------

int DfsInodeAllocateVirtualBlock(uint32 handle, uint32 virtual_blocknum) {


}



//-----------------------------------------------------------------
// DfsInodeTranslateVirtualToFilesys translates the
// virtual_blocknum to the corresponding file system block using
// the inode identified by handle. Return DFS_FAIL on failure.
//-----------------------------------------------------------------

int DfsInodeTranslateVirtualToFilesys(uint32 handle, uint32 virtual_blocknum) {

}
