#include "dfs_shared.h"
#include "misc.h"
#include "ostraps.h"
#include "dlxos.h"
#include "process.h"
#include "traps.h"
#include "disk.h"
#include "queue.h"
#include "dfs.h"
#include "synch.h"
#include "stdtypes.h"

static dfs_inode inodes[DFS_MAX_INODES_ARR_SIZE]; // all inodes
static dfs_superblock sb; // superblock
static uint8 fbv[DFS_MAX_FBV_BYTES]; // Free block vector

static lock_t mutex_inodes;
static lock_t mutex_fbv;
static lock_t mutex_cache;

// Buffer cache. Protected by mutex_cache.
// Lock order: mutex_inodes, then mutex_fbv, then mutex_cache.
typedef struct dfs_cache_slot {
    uint8 valid;
    uint8 dirty;       // newer than the disk copy
    uint32 blocknum;
    uint32 last_used;  // cache_clock at the most recent access
    uint32 loaded_at;  // cache_clock when the block was loaded
    dfs_block block;
} dfs_cache_slot;

typedef struct dfs_cache_history {
    uint32 count;
    uint32 epoch;
} dfs_cache_history;

static dfs_cache_slot cache[DFS_CACHE_NUM_SLOTS];
static dfs_cache_history cache_history[DFS_CACHE_NUM_HISTORY];
static uint32 cache_references = 0;
static uint32 cache_clock = 0;
static uint32 cache_hits = 0;
static uint32 cache_misses = 0;
static uint32 disk_reads = 0;   // calls to DiskReadBlock
static uint32 disk_writes = 0;  // calls to DiskWriteBlock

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
    mutex_inodes = LockCreate();
    mutex_fbv = LockCreate();
    mutex_cache = LockCreate();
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
    int slot;

    sb.valid = 0;
    // Cached blocks belong to the old filesystem. Drop them without writing.
    LockHandleAcquire(mutex_cache);
    for (slot = 0; slot < DFS_CACHE_NUM_SLOTS; slot++) {
        cache[slot].valid = 0;
    }
    LockHandleRelease(mutex_cache);
}

// Every physical disk access in this file goes through these two, so the
// statistics match the number of DiskReadBlock/DiskWriteBlock calls.
static int DfsDiskRead(uint32 disk_blocknum, disk_block *b) {
    disk_reads++;
    return DiskReadBlock(disk_blocknum, b);
}

static int DfsDiskWrite(uint32 disk_blocknum, disk_block *b) {
    disk_writes++;
    return DiskWriteBlock(disk_blocknum, b);
}


static int DfsWriteSuperblocks(const dfs_superblock *superblock) {
    disk_block block;
    const uint32 last_disk_block = DiskSize() / DiskBytesPerBlock() - 1;

    bzero(block.data, sizeof(block.data));
    bcopy((char*)superblock, block.data, sizeof(*superblock));
    if (DfsDiskWrite(last_disk_block, &block) == DISK_FAIL ||
        DfsDiskWrite(DISK_SUPERBLOCK_DISKB_START, &block) == DISK_FAIL) {
        return DFS_FAIL;
    }
    return DFS_SUCCESS;
}


// Reads directly from disk. DANGEROUS! Bypasses checking validity in FBV.
//
// Primarily needed in order to read in the intial FBV into memory
// during DfsOpenFileSystem.
static int DfsReadBlockFromDisk(uint32 blocknum, dfs_block *b) {
    disk_block block;
    const int disk_bytes = DiskBytesPerBlock();
    uint32 disk_blocknum;
    uint32 offset;

    if (blocknum >= sb.num_blocks) {
        return DFS_FAIL;
    }

    disk_blocknum = blocknum * (sb.block_size / disk_bytes);
    for (offset = 0; offset < sb.block_size; offset += disk_bytes, disk_blocknum++) {
        if (DfsDiskRead(disk_blocknum, &block) != disk_bytes) {
            return DFS_FAIL;
        }
        bcopy(block.data, b->data + offset, disk_bytes);
    }
    return sb.block_size;
}

// Writes block directly to disk. DANGEROUS! Bypasses checking validity in FBV.
//
// Primarily needed in order to zero block before it is given to
// user during allocation.
static int DfsWriteBlockToDisk(uint32 blocknum, dfs_block *b) {
    disk_block block;
    const int disk_bytes = DiskBytesPerBlock();
    uint32 disk_blocknum = blocknum * (sb.block_size / disk_bytes);
    uint32 offset;

    for (offset = 0; offset < sb.block_size; offset += disk_bytes, disk_blocknum++) {
        bcopy(b->data + offset, block.data, disk_bytes);
        if (DfsDiskWrite(disk_blocknum, &block) != disk_bytes) {
            return DFS_FAIL;
        }
    }
    return sb.block_size;
}

// Reads consecutive bytes from disk starting at first_block into dest.
// Warning: Ignores whether block is valid or not
static int DfsBlockReadBytesRangeFromDisk(uint32 first_block, void *dest, uint32 num_bytes) {
    dfs_block block;
    char *out = (char *)dest;
    const uint32 block_count = CEIL_DIV(num_bytes, sb.block_size);
    uint32 offset;

    if (first_block > sb.num_blocks || block_count > sb.num_blocks - first_block) {
        return DFS_FAIL;
    }

    for (offset = 0; offset < num_bytes; offset += sb.block_size) {
        const uint32 blocknum = first_block + offset / sb.block_size;
        const uint32 remaining = num_bytes - offset;
        const uint32 copy_size = min(remaining, sb.block_size);

        if (DfsReadBlockFromDisk(blocknum, &block) == DFS_FAIL) {
            return DFS_FAIL;
        }
        bcopy(block.data, out + offset, copy_size);
    }

    return DFS_SUCCESS;
}

static int DfsBlockWriteBytesRange(uint32 first_block, const void *src, uint32 num_bytes) {
    dfs_block block;
    const char *in = (const char *)src;
    uint32 offset = 0;

    if (num_bytes != 0 && (sb.block_size == 0 || sb.block_size > sizeof(block.data))) {
        return DFS_FAIL;
    }

    while (offset < num_bytes) {
        const uint32 blocknum = first_block + offset / sb.block_size;
        const uint32 remaining = num_bytes - offset;
        const uint32 copy_size = min(remaining, sb.block_size);

        // Preserve the bytes past the end of a partial final block.
        if (copy_size < sb.block_size && DfsReadBlockUncached(blocknum, &block) == DFS_FAIL) {
            return DFS_FAIL;
        }
        bcopy((char *)(in + offset), block.data, copy_size);
        if (DfsWriteBlockUncached(blocknum, &block) == DFS_FAIL) {
            return DFS_FAIL;
        }
        offset += copy_size;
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
        printf("DfsOpenFileSystem (%d) - Error: A valid file system is already open.\n", GetCurrentPid());
        GracefulExit();
    }

//Basic steps:
// Read superblock from disk.  Note this is using the disk read rather
// than the DFS read function because the DFS read requires a valid
// filesystem in memory already, and the filesystem cannot be valid
// until we read the superblock. Also, we don't know the block size
// until we read the superblock, either.
    if (DfsDiskRead(DISK_SUPERBLOCK_DISKB_START, &superblock) == DISK_FAIL) {
        return DFS_FAIL;
    }
    bcopy(superblock.data, (char*)&sb, sizeof(sb));
    if (!sb.valid) {
        return DFS_FAIL;
    }
    DfsInvalidate();

// All other blocks are sized by virtual block size:
// Read inodes
// Read free block vector
    {
        dfs_block block;
        const uint32 inode_bytes = sb.num_inodes * sizeof(dfs_inode);
        const uint32 fbv_bytes = CEIL_DIV(sb.num_blocks, 8);

        if (sb.num_inodes > DFS_MAX_INODES_ARR_SIZE || fbv_bytes > sizeof(fbv) ||
            sb.block_size == 0 || sb.block_size > sizeof(block.data) ||
            sb.block_size % DiskBytesPerBlock() != 0 ||
            sb.num_blocks < 2 || sb.num_blocks > DiskSize() / sb.block_size) {
            printf("DfsOpenFileSystem (%d) - Error: Disk not formatted correctly.\n", GetCurrentPid());
            return DFS_FAIL;
        }

        // Use ..FromDisk to bypass FBV check for if the block is allocated. This is needed because the
        // FBV is not in memory yet
        if (DfsBlockReadBytesRangeFromDisk(sb.inode_block, inodes, inode_bytes) == DFS_FAIL ||
            DfsBlockReadBytesRangeFromDisk(sb.fbv_block, fbv, fbv_bytes) == DFS_FAIL) {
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
    const uint32 fbv_bytes = CEIL_DIV(sb.num_blocks, 8);
    const uint32 inode_bytes = sb.num_inodes * sizeof(dfs_inode);

    if (!sb.valid) {
        return DFS_FAIL;
    }
    if (DfsCacheFlush() == DFS_FAIL ||
        DfsBlockWriteBytesRange(sb.fbv_block, fbv, fbv_bytes) == DFS_FAIL ||
        DfsBlockWriteBytesRange(sb.inode_block, inodes, inode_bytes) == DFS_FAIL ||
        DfsWriteSuperblocks(&sb) == DFS_FAIL) {
        return DFS_FAIL;
    }
    DfsInvalidate();
    return DFS_SUCCESS;
}


//-----------------------------------------------------------------
// DfsAllocateBlock allocates a DFS block for use. Remember to use
// locks where necessary. The block is zeroed before it is marked in use.
//-----------------------------------------------------------------
int DfsAllocateBlock() {
// Check that file system has been validly loaded into memory
// Find the first free block using the free block vector (FBV), mark it in use
// Return handle to block
    uint32 blocknum;
    int result = DFS_FAIL;

    if (!sb.valid || LockHandleAcquire(mutex_fbv) != SYNC_SUCCESS) {
        return DFS_FAIL;
    }

    for (blocknum = 0; blocknum < sb.num_blocks; blocknum++) {
        const uint32 byte_index = blocknum / 8;
        const uint8 mask = 1u << (blocknum % 8);

        if ((fbv[byte_index] & mask) == 0) {
            dfs_block zero;

            bzero(zero.data, sb.block_size);
            if (DfsWriteBlockToDisk(blocknum, &zero) != DFS_FAIL) {
                fbv[byte_index] |= mask;
                result = blocknum;
                LockHandleAcquire(mutex_cache);
                cache_history[blocknum % DFS_CACHE_NUM_HISTORY].count = 0;
                LockHandleRelease(mutex_cache);
            }
            break;
        }
    }
    LockHandleRelease(mutex_fbv);

    if (blocknum == sb.num_blocks) {
        printf("DfsAllocateBlock (%d) - Error: No free block in FBV", GetCurrentPid());
    }
    return result;
}


// Drop cached blocks that are no longer allocated. Their contents are dead, so
// keeping them would waste slots and disk writes, and a reused block number
// would start out with the previous owner's data. The caller holds mutex_fbv.
static void DfsCacheDropFreedLocked() {
    int slot;

    LockHandleAcquire(mutex_cache);
    for (slot = 0; slot < DFS_CACHE_NUM_SLOTS; slot++) {
        const uint32 blocknum = cache[slot].blocknum;

        if (cache[slot].valid && (fbv[blocknum / 8] & (1u << (blocknum % 8))) == 0) {
            cache[slot].valid = 0;
        }
    }
    LockHandleRelease(mutex_cache);
}

//-----------------------------------------------------------------
// DfsFreeBlock deallocates a DFS block.
//-----------------------------------------------------------------

int DfsFreeBlock(uint32 blocknum) {
    const uint32 byte_index = blocknum / 8;
    const uint8 mask = 1u << (blocknum % 8);

    if (!sb.valid) {
        return DFS_FAIL;
    }

    if (blocknum > sb.num_blocks-1) {
        return DFS_FAIL;
    }

    LockHandleAcquire(mutex_fbv);
    fbv[byte_index] &= invert(mask);
    DfsCacheDropFreedLocked();
    LockHandleRelease(mutex_fbv);
    return DFS_SUCCESS;
}


// Keep the bitmap locked on success so the block cannot be freed during I/O.
static int DfsLockAcquireIfAllocated(lock_t mutex, uint32 blocknum) {
    const uint8 mask = 1u << (blocknum % 8);

    if (!sb.valid || blocknum >= sb.num_blocks ||
        LockHandleAcquire(mutex) != SYNC_SUCCESS) {
        return DFS_FAIL;
    }
    if ((fbv[blocknum / 8] & mask) == 0) {
        LockHandleRelease(mutex);
        return DFS_FAIL;
    }
    return DFS_SUCCESS;
}

//-----------------------------------------------------------------
// DfsReadBlockUncached reads an allocated DFS block from the disk
// (which could span multiple physical disk blocks).  The block
// must be allocated in order to read from it.  Returns DFS_FAIL
// on failure, and the number of bytes read on success.
//-----------------------------------------------------------------

int DfsReadBlockUncached(uint32 blocknum, dfs_block *b) {
    int result;

    if (b == NULL || DfsLockAcquireIfAllocated(mutex_fbv, blocknum) == DFS_FAIL) {
        return DFS_FAIL;
    }
    result = DfsReadBlockFromDisk(blocknum, b);
    LockHandleRelease(mutex_fbv);
    return result;
}

//-----------------------------------------------------------------
// DfsWriteBlockUncached writes to an allocated DFS block on the disk
// (which could span multiple physical disk blocks).  The block
// must be allocated in order to write to it.  Returns DFS_FAIL
// on failure, and the number of bytes written on success.
//-----------------------------------------------------------------

int DfsWriteBlockUncached(uint32 blocknum, dfs_block *b) {
    int result;

    if (b == NULL || DfsLockAcquireIfAllocated(mutex_fbv, blocknum) == DFS_FAIL) {
        return DFS_FAIL;
    }

    result = DfsWriteBlockToDisk(blocknum, b);
    LockHandleRelease(mutex_fbv);
    return result;
}

////////////////////////////////////////////////////////////////////////////////
// Buffer cache: write-back, adaptive replacement
////////////////////////////////////////////////////////////////////////////////

//-----------------------------------------------------------------
// DfsCacheHit returns the slot holding blocknum, or DFS_FAIL if it
// is not cached. The caller holds mutex_cache.
//-----------------------------------------------------------------
int DfsCacheHit(uint32 blocknum) {
    int slot;

    for (slot = 0; slot < DFS_CACHE_NUM_SLOTS; slot++) {
        if (cache[slot].valid && cache[slot].blocknum == blocknum) {
            return slot;
        }
    }
    return DFS_FAIL;
}

static uint32 DfsCacheAgedCount(uint32 blocknum) {
    const dfs_cache_history *history = &cache_history[blocknum % DFS_CACHE_NUM_HISTORY];
    const uint32 age = cache_references / DFS_CACHE_AGING_PERIOD - history->epoch;

    return age < 32 ? history->count >> age : 0;
}

static void DfsCacheCountReference(uint32 blocknum) {
    dfs_cache_history *history = &cache_history[blocknum % DFS_CACHE_NUM_HISTORY];

    cache_references++;
    history->count = DfsCacheAgedCount(blocknum) + 1;
    history->epoch = cache_references / DFS_CACHE_AGING_PERIOD;
}

static int DfsCacheIsBusy(int slot) {
    return cache_clock + 1 - cache[slot].last_used <= DFS_CACHE_BUSY_WINDOW;
}

// The caller holds mutex_cache, and every slot is valid.
static int DfsCacheChooseVictim() {
    int slot;
    int victim = DFS_FAIL;
    uint32 victim_count = 0;

    for (slot = 0; slot < DFS_CACHE_NUM_SLOTS; slot++) {
        uint32 count;

        if (DfsCacheIsBusy(slot)) continue;
        count = DfsCacheAgedCount(cache[slot].blocknum);
        if (victim == DFS_FAIL || count < victim_count ||
            (count == victim_count && cache[slot].loaded_at > cache[victim].loaded_at)) {
            victim = slot;
            victim_count = count;
        }
    }
    return victim;
}

//-----------------------------------------------------------------
// DfsCacheAllocateSlot assigns a slot to blocknum, evicting a block
// if no slot is empty. A dirty victim is written to disk first. The
// caller holds mutex_cache and must fill in the slot's data. Returns
// the slot, or DFS_FAIL if the victim could not be written.
//-----------------------------------------------------------------
int DfsCacheAllocateSlot(uint32 blocknum) {
    int slot;

    for (slot = 0; slot < DFS_CACHE_NUM_SLOTS; slot++) {
        if (!cache[slot].valid) break;
    }
    if (slot == DFS_CACHE_NUM_SLOTS) {
        slot = DfsCacheChooseVictim();
        dbprintf('C', "Cache: evict block %d (dirty=%d) from slot %d\n",
                 cache[slot].blocknum, cache[slot].dirty, slot);
        // mutex_fbv is already held, so use the version that does not take it.
        if (cache[slot].dirty &&
            DfsWriteBlockToDisk(cache[slot].blocknum, &cache[slot].block) == DFS_FAIL) {
            return DFS_FAIL;
        }
    }
    cache[slot].valid = 1;
    cache[slot].dirty = 0;
    cache[slot].blocknum = blocknum;
    return slot;
}

//-----------------------------------------------------------------
// DfsCacheFlush writes every dirty block to disk and empties the
// cache. A block that cannot be written stays cached. Returns
// DFS_FAIL if any write failed, and DFS_SUCCESS otherwise.
//-----------------------------------------------------------------
int DfsCacheFlush() {
    int slot;
    int result = DFS_SUCCESS;

    if (!sb.valid || LockHandleAcquire(mutex_cache) != SYNC_SUCCESS) {
        return DFS_FAIL;
    }
    for (slot = 0; slot < DFS_CACHE_NUM_SLOTS; slot++) {
        if (!cache[slot].valid) continue;
        if (cache[slot].dirty) {
            dbprintf('C', "Cache: flush dirty block %d from slot %d\n",
                     cache[slot].blocknum, slot);
            if (DfsWriteBlockToDisk(cache[slot].blocknum, &cache[slot].block) == DFS_FAIL) {
                result = DFS_FAIL;
                continue;
            }
        }
        cache[slot].valid = 0;
    }
    LockHandleRelease(mutex_cache);
    return result;
}

// Return part/total in thousandths of a percent (0 to 100000). This is long
// division, because part * 100000 overflows 32 bits after 42949 accesses.
static uint32 DfsCacheRate(uint32 part, uint32 total) {
    uint32 rate = 0;
    int digit;

    for (digit = 0; digit < 5; digit++) {
        part *= 10;
        rate = rate * 10 + part / total;
        part %= total;
    }
    return rate;
}

static void DfsCachePrintStats() {
    const uint32 hit_rate = DfsCacheRate(cache_hits, cache_hits + cache_misses);
    const uint32 miss_rate = 100000 - hit_rate;

    printf("Cache Miss: Hit Rate = %d.%03d%%, Miss Rate = %d.%03d%%, Disk Reads = %d, Disk Writes = %d\n",
           hit_rate / 1000, hit_rate % 1000, miss_rate / 1000, miss_rate % 1000,
           disk_reads, disk_writes);
}

// Return the slot holding blocknum, loading it from disk on a miss. Counts one
// hit or one miss. The caller holds mutex_fbv and mutex_cache.
static int DfsCacheGetLocked(uint32 blocknum) {
    int slot = DfsCacheHit(blocknum);

    if (slot != DFS_FAIL) {
        cache_hits++;
        if (!DfsCacheIsBusy(slot)) DfsCacheCountReference(blocknum);
        dbprintf('C', "Cache: hit block %d in slot %d\n", blocknum, slot);
    } else {
        cache_misses++;
        slot = DfsCacheAllocateSlot(blocknum);
        if (slot == DFS_FAIL) return DFS_FAIL;
        if (DfsReadBlockFromDisk(blocknum, &cache[slot].block) == DFS_FAIL) {
            cache[slot].valid = 0;
            return DFS_FAIL;
        }
        dbprintf('C', "Cache: loaded block %d into slot %d\n", blocknum, slot);
        DfsCachePrintStats();
        cache[slot].loaded_at = cache_clock + 1;
        DfsCacheCountReference(blocknum);
    }
    cache[slot].last_used = ++cache_clock;
    return slot;
}

//-----------------------------------------------------------------
// DfsReadBlock reads an allocated DFS block through the cache.
// Returns DFS_FAIL on failure, and the number of bytes read on
// success.
//-----------------------------------------------------------------
int DfsReadBlock(uint32 blocknum, dfs_block *b) {
    int slot;
    int result = DFS_FAIL;

    if (b == NULL || DfsLockAcquireIfAllocated(mutex_fbv, blocknum) == DFS_FAIL) {
        return DFS_FAIL;
    }
    if (LockHandleAcquire(mutex_cache) == SYNC_SUCCESS) {
        slot = DfsCacheGetLocked(blocknum);
        if (slot != DFS_FAIL) {
            bcopy(cache[slot].block.data, b->data, sb.block_size);
            result = sb.block_size;
        }
        LockHandleRelease(mutex_cache);
    }
    LockHandleRelease(mutex_fbv);
    return result;
}

//-----------------------------------------------------------------
// DfsWriteBlock writes an allocated DFS block into the cache and
// marks it dirty. It reaches the disk on eviction or flush. Returns
// DFS_FAIL on failure, and the number of bytes written on success.
//-----------------------------------------------------------------
int DfsWriteBlock(uint32 blocknum, dfs_block *b) {
    int slot;
    int result = DFS_FAIL;

    if (b == NULL || DfsLockAcquireIfAllocated(mutex_fbv, blocknum) == DFS_FAIL) {
        return DFS_FAIL;
    }
    if (LockHandleAcquire(mutex_cache) == SYNC_SUCCESS) {
        slot = DfsCacheGetLocked(blocknum);
        if (slot != DFS_FAIL) {
            bcopy(b->data, cache[slot].block.data, sb.block_size);
            cache[slot].dirty = 1;
            result = sb.block_size;
        }
        LockHandleRelease(mutex_cache);
    }
    LockHandleRelease(mutex_fbv);
    return result;
}


////////////////////////////////////////////////////////////////////////////////
// Inode-based functions
////////////////////////////////////////////////////////////////////////////////

// Return the length of a nonempty name that fits in an inode, or DFS_FAIL.
int DfsFilenameLength(const char *filename) {
    int length;

    if (filename == NULL || filename[0] == '\0') return DFS_FAIL;
    for (length = 1; length < DFS_MAX_FILENAME_LENGTH; length++) {
        if (filename[length] == '\0') return length;
    }
    return DFS_FAIL;
}

// The caller must hold mutex_inodes and pass a validated filename length.
static int DfsInodeFilenameExistsLocked(const char *filename, int length) {
    uint32 i;
    for (i = 0; i < sb.num_inodes; i++) {
        if (inodes[i].valid &&
            dstrncmp(inodes[i].filename, filename, length) == 0 &&
            inodes[i].filename[length] == '\0'
        ) {
            return i;
        }
    }
    return DFS_FAIL;
}

//-----------------------------------------------------------------
// DfsInodeFilenameExists looks through all the inuse inodes for
// the given filename. If the filename is found, return the handle
// of the inode. If it is not found, return DFS_FAIL.
//-----------------------------------------------------------------

int DfsInodeFilenameExists(const char *filename) {
    int length;
    int handle;

    if (!sb.valid || filename == NULL) {
        return DFS_FAIL;
    }
    length = dstrlen(filename);
    if (length >= DFS_MAX_FILENAME_LENGTH || LockHandleAcquire(mutex_inodes) != SYNC_SUCCESS) {
        return DFS_FAIL;
    }

    handle = DfsInodeFilenameExistsLocked(filename, length);
    LockHandleRelease(mutex_inodes);
    return handle;
}


//-----------------------------------------------------------------
// DfsInodeOpen: search the list of all inuse inodes for the
// specified filename. If the filename exists, return the handle
// of the inode. If it does not, allocate a new inode for this
// filename and return its handle. Return DFS_FAIL on failure.
// Remember to use locks whenever you allocate a new inode.
//-----------------------------------------------------------------

int DfsInodeOpen(const char *filename) {
    uint32 i;
    int length;
    int handle;

    if (!sb.valid || filename == NULL) {
        return DFS_FAIL;
    }
    length = dstrlen(filename);
    if (length >= DFS_MAX_FILENAME_LENGTH || LockHandleAcquire(mutex_inodes) != SYNC_SUCCESS) {
        return DFS_FAIL;
    }

    handle = DfsInodeFilenameExistsLocked(filename, length);
    if (handle != DFS_FAIL) {
        LockHandleRelease(mutex_inodes);
        return handle;
    }

    for (i = 0; i < sb.num_inodes; i++) {
        if (!inodes[i].valid) {
            bzero((char *)&inodes[i], sizeof(inodes[i]));
            dstrcpy(inodes[i].filename, filename);
            inodes[i].valid = 1;
            handle = i;
            break;
        }
    }
    LockHandleRelease(mutex_inodes);
    return handle;
}


int DfsInodeRename(const char *oldname, const char *newname) {
    int old_length = DfsFilenameLength(oldname);
    int new_length = DfsFilenameLength(newname);
    int handle;
    int result = DFS_FAIL;

    if (old_length == DFS_FAIL || new_length == DFS_FAIL || !sb.valid) return DFS_FAIL;
    if (LockHandleAcquire(mutex_inodes) != SYNC_SUCCESS) return DFS_FAIL;
    if (!sb.valid) goto done;

    handle = DfsInodeFilenameExistsLocked(oldname, old_length);
    if (handle == DFS_FAIL || DfsInodeFilenameExistsLocked(newname, new_length) != DFS_FAIL) {
        goto done;
    }
    dstrcpy(inodes[handle].filename, newname);
    result = DFS_SUCCESS;
done:
    LockHandleRelease(mutex_inodes);
    return result;
}

// Holds blocks that need to be invalidated when deleting a inode.
// Protected by mutex_inodes. Too big for the kernel stack.
static uint8 inode_delete_blocks[DFS_MAX_FBV_BYTES];

// Adds blocknum to inode_delete_blocks to mark it for deletion by DfsCommitInodeDeleteLocked.
// The caller holds mutex_inodes while collecting blocks for deletion.
static int DfsCollectDeleteBlockLocked(uint32 blocknum) {
    uint32 byte_index;
    uint8 mask;

    if (blocknum == 0) {
        return DFS_SUCCESS;
    }
    if (blocknum >= sb.num_blocks) {
        return DFS_FAIL;
    }

    byte_index = blocknum / 8;
    mask = 1u << (blocknum % 8);

    if (inode_delete_blocks[byte_index] & mask) {
        // Inode shouldn't map same block twice. This is harmless for this
        // function, the block would be freed either way, but it is a good
        // way to catch bugs.
        return DFS_FAIL;
    }
    inode_delete_blocks[byte_index] |= mask;
    return DFS_SUCCESS;
}

// Walks down mapping tree with head = blocknum and adds blocks to inode_delete_blocks
// for deletion by DfsCommitInodeDeleteLocked.
// level=1 -> Single Indirect ... level=n -> nth Indirect
// The caller holds mutex_inodes.
static int DfsCollectIndirectDeleteBlocksLocked(uint32 blocknum, int level) {
    dfs_block table;
    uint32 offset;

    if (blocknum == 0) {
        return DFS_SUCCESS;
    }
    if (DfsReadBlock(blocknum, &table) == DFS_FAIL) {
        return DFS_FAIL;
    }

    // Collect children (and children of children...) for deletion
    for (offset = 0; offset < sb.block_size; offset += sizeof(uint32)) {
        uint32 child;
        int result;

        bcopy(table.data + offset, (char *)&child, sizeof(child));
        if (level == 1) {
            result = DfsCollectDeleteBlockLocked(child);
        } else {
            result = DfsCollectIndirectDeleteBlocksLocked(child, level - 1);
        }
        if (result == DFS_FAIL) {
            return DFS_FAIL;
        }
    }

    // Mark parent block for deletion
    return DfsCollectDeleteBlockLocked(blocknum);
}

// Delete blocks marked by inode_delete_blocks.
//
// Deletion Steps:
// 1. Invalidate blocks in FBV
// 2. Clear inode
//
// The caller holds mutex_inodes. Use the same lock order as the block reads.
static int DfsCommitInodeDeleteLocked(dfs_inode *inode, uint32 fbv_bytes) {
    uint32 i;
    int result = DFS_FAIL;

    if (!sb.valid) {
        return DFS_FAIL;
    }

    if (LockHandleAcquire(mutex_fbv) != SYNC_SUCCESS) {
        return DFS_FAIL;
    }

    for (i = 0; i < fbv_bytes; i++) {
        if ((fbv[i] & inode_delete_blocks[i]) != inode_delete_blocks[i]) {
            goto done;
        }
    }

    // Remove from FBV
    for (i = 0; i < fbv_bytes; i++) {
        fbv[i] &= invert(inode_delete_blocks[i]);
    }
    DfsCacheDropFreedLocked();
    bzero((char *)inode, sizeof(*inode));
    result = DFS_SUCCESS;

done:
    LockHandleRelease(mutex_fbv);
    return result;
}

//-----------------------------------------------------------------
// DfsInodeDelete de-allocates any data blocks used by this inode,
// including the indirect addressing block if necessary, then mark
// the inode as no longer in use. Use locks when modifying the
// "valid" flag in an inode.Return DFS_FAIL on failure, and
// DFS_SUCCESS on success.
//-----------------------------------------------------------------

// The caller holds mutex_inodes through the lookup and block deallocation.
static int DfsInodeDeleteLocked(uint32 handle) {
    uint32 i;
    uint32 fbv_bytes;
    dfs_inode *inode;
    if (!sb.valid || handle >= sb.num_inodes) {
        return DFS_FAIL;
    }

    inode = &inodes[handle];
    if (!inode->valid) {
        return DFS_SUCCESS;
    }

    fbv_bytes = CEIL_DIV(sb.num_blocks, 8); // size of fbv

    // inode_delete_blocks stores all the blocks that need to be invalidated.
    // You need to wait until after all blocks are known before invalidating
    // in case there is a failure.
    bzero((char *)inode_delete_blocks, fbv_bytes);
    for (i = 0; i < DFS_INODE_DIRECT_BLOCK_AMT; i++) {
        if (DfsCollectDeleteBlockLocked(inode->blocks[i]) == DFS_FAIL) {
            return DFS_FAIL;
        }
    }
    if (DfsCollectIndirectDeleteBlocksLocked(inode->i_blocks, 1) == DFS_FAIL ||
        DfsCollectIndirectDeleteBlocksLocked(inode->ii_blocks, 2) == DFS_FAIL) {
        return DFS_FAIL;
    }

    // Once all blocks that need to be invalidated are known (stored in
    // inode_delete_blocks) go ahead and invalidate all of them.
    return DfsCommitInodeDeleteLocked(inode, fbv_bytes);
}

int DfsInodeDelete(uint32 handle) {
    int result;
    if (!sb.valid || LockHandleAcquire(mutex_inodes) != SYNC_SUCCESS) return DFS_FAIL;
    result = DfsInodeDeleteLocked(handle);
    LockHandleRelease(mutex_inodes);
    return result;
}

int DfsInodeDeleteByFilename(const char *filename) {
    int length = DfsFilenameLength(filename);
    int handle;
    int result = DFS_FAIL;

    if (length == DFS_FAIL || !sb.valid) return DFS_FAIL;
    if (LockHandleAcquire(mutex_inodes) != SYNC_SUCCESS) return DFS_FAIL;
    if (sb.valid) {
        handle = DfsInodeFilenameExistsLocked(filename, length);
        if (handle != DFS_FAIL) result = DfsInodeDeleteLocked(handle);
    }
    LockHandleRelease(mutex_inodes);
    return result;
}


// On success, the caller must release the supplied inode lock.
static dfs_inode *DfsAcquireLockIfValidInode(lock_t mutex, uint32 handle) {
    if (!sb.valid || LockHandleAcquire(mutex) != SYNC_SUCCESS) {
        return NULL;
    }
    if (!sb.valid || handle >= sb.num_inodes || !inodes[handle].valid) {
        LockHandleRelease(mutex);
        return NULL;
    }
    return &inodes[handle];
}

static int DfsInodeAllocateVirtualBlockLocked(dfs_inode *inode, uint32 virtual_blocknum);
static int DfsInodeLookupVirtualBlockLocked(const dfs_inode *inode, uint32 virtual_blocknum);


//-----------------------------------------------------------------
// DfsInodeReadBytes reads num_bytes from the file represented by
// the inode handle, starting at virtual byte start_byte, copying
// the data to the address pointed to by mem. Return DFS_FAIL on
// failure, and the number of bytes read on success.
//-----------------------------------------------------------------

int DfsInodeReadBytes(uint32 handle, void *mem, int start_byte, int num_bytes) {
    dfs_inode *inode;
    dfs_block block;
    char *out = (char *)mem;
    uint32 position;
    uint32 remaining;
    int result = DFS_FAIL;

    if (start_byte < 0 || num_bytes < 0 || (num_bytes > 0 && mem == NULL)) {
        return DFS_FAIL;
    }
    inode = DfsAcquireLockIfValidInode(mutex_inodes, handle);
    if (inode == NULL) {
        return DFS_FAIL;
    }

    position = start_byte;
    if (position >= inode->size) {
        result = 0;
        goto done;
    }
    remaining = min(inode->size - position, num_bytes);

    while (remaining > 0) {
        uint32 offset = position % sb.block_size;
        uint32 count = min(sb.block_size - offset, remaining);
        int blocknum = DfsInodeLookupVirtualBlockLocked(inode, position / sb.block_size);

        if (blocknum == 0) {
            // A seek followed by a write can leave unmapped blocks before EOF.
            bzero(out, count);
        } else {
            if (blocknum == DFS_FAIL || DfsReadBlock(blocknum, &block) == DFS_FAIL) {
                goto done;
            }
            bcopy(block.data + offset, out, count);
        }
        out += count;
        position += count;
        remaining -= count;
    }
    result = position - (uint32)start_byte;

done:
    LockHandleRelease(mutex_inodes);
    return result;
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
    dfs_inode *inode;
    dfs_block block;
    char *src = (char *)mem;
    uint32 position;
    uint32 remaining;
    uint32 entries_per_table;
    uint32 max_bytes;
    int result = DFS_FAIL;

    if (start_byte < 0 || num_bytes < 0 || (num_bytes > 0 && mem == NULL)) {
        return DFS_FAIL;
    }
    inode = DfsAcquireLockIfValidInode(mutex_inodes, handle);
    if (inode == NULL) {
        return DFS_FAIL;
    }

    if (num_bytes == 0) {
        result = 0;
        goto done;
    }
    position = start_byte;
    remaining = num_bytes;
    entries_per_table = sb.block_size / sizeof(uint32);
    max_bytes = sb.block_size *
        (DFS_INODE_DIRECT_BLOCK_AMT + entries_per_table + entries_per_table * entries_per_table);
    if (position + remaining > max_bytes) {
        goto done;
    }

    while (remaining > 0) {
        uint32 virtual_blocknum = position / sb.block_size;
        uint32 offset = position % sb.block_size;
        uint32 count = min(sb.block_size - offset, remaining);
        int blocknum = DfsInodeLookupVirtualBlockLocked(inode, virtual_blocknum);

        if (blocknum == DFS_FAIL) {
            goto done;
        }
        if (blocknum == 0) {
            blocknum = DfsInodeAllocateVirtualBlockLocked(inode, virtual_blocknum);
            if (blocknum == DFS_FAIL) {
                goto done;
            }
            if (count < sb.block_size) {
                // DfsAllocateBlock already initialized the new block to zero.
                bzero(block.data, sb.block_size);
            }
        } else if (count < sb.block_size && DfsReadBlock(blocknum, &block) == DFS_FAIL) {
            goto done;
        }
        bcopy(src, block.data + offset, count);
        if (DfsWriteBlock(blocknum, &block) == DFS_FAIL) {
            goto done;
        }

        src += count;
        position += count;
        remaining -= count;
        // A later block can fail after this part of the write succeeds.
        if (position > inode->size) {
            inode->size = position;
        }
    }
    result = num_bytes;

done:
    LockHandleRelease(mutex_inodes);
    return result;
}


//-----------------------------------------------------------------
// DfsInodeFilesize simply returns the size of an inode's file.
// This is defined as the maximum virtual byte number that has
// been written to the inode thus far. Return DFS_FAIL on failure.
//-----------------------------------------------------------------

int DfsInodeFilesize(uint32 handle) {
    if (handle >= sb.num_inodes || !inodes[handle].valid) {
        return DFS_FAIL;
    }
    return inodes[handle].size;
}


// The caller holds mutex_inodes. slots[0] selects an entry in the root table.
// depth is the number of indirect tables on the path to the data block.
static int DfsInodeAllocateIndirectBlockLocked(uint32 *root, const uint32 *slots,
                                              int depth) {
    dfs_block table;
    uint32 existing_table = *root;
    uint32 new_path[3] = {0}; // Up to two tables, with the data block at index depth.
    uint32 slot_offset;
    uint32 block_to_link;
    uint32 stored_block;
    int existing_level;
    int first_missing_level;
    int level;
    int data_block;
    int blocknum;


    // Level 0 = table stored inside inode
    // Level 1 = ...
    // 1. Find the existing table with an empty entry, if there is a root.
    for (existing_level = 0; existing_table != 0; existing_level++) {
        uint32 child;

        if (DfsReadBlock(existing_table, &table) == DFS_FAIL) {
            return DFS_FAIL;
        }
        slot_offset = slots[existing_level] * sizeof(child);
        bcopy(table.data + slot_offset, (char *)&child, sizeof(child));
        if (child == 0) {
            break;
        }
        if (existing_level == depth - 1) {
            // data block is already valid
            return DFS_FAIL;
        }
        existing_table = child;
    }
    first_missing_level = (existing_table == 0) ? 0 : existing_level + 1;

    // 2. Allocate the data block and the missing tables before writing any links.
    data_block = DfsAllocateBlock();
    if (data_block == DFS_FAIL) {
        return DFS_FAIL;
    }
    new_path[depth] = data_block;

    for (level = first_missing_level; level < depth; level++) {
        blocknum = DfsAllocateBlock();
        if (blocknum == DFS_FAIL) {
            goto fail;
        }
        new_path[level] = blocknum;
    }

    // Each new table points to the next block on the still-detached path.
    for (level = first_missing_level; level < depth; level++) {
        slot_offset = slots[level] * sizeof(uint32);
        bzero(table.data, sb.block_size);
        bcopy((char *)&new_path[level + 1], table.data + slot_offset, sizeof(uint32));
        if (DfsWriteBlock(new_path[level], &table) == DFS_FAIL) {
            goto fail;
        }
    }

    // 3. Publish the first new block through the inode or the existing table.
    block_to_link = new_path[first_missing_level];
    if (existing_table == 0) {
        *root = block_to_link;
        return data_block;
    }

    // Writing new tables reused the buffer. Reload the existing table if needed.
    if (first_missing_level < depth && DfsReadBlock(existing_table, &table) == DFS_FAIL) {
        goto fail;
    }
    slot_offset = slots[existing_level] * sizeof(block_to_link);
    bcopy((char *)&block_to_link, table.data + slot_offset, sizeof(block_to_link));
    if (DfsWriteBlock(existing_table, &table) != DFS_FAIL) {
        return data_block;
    }

    // 4. A write can fail after the slot reached disk. Read it back before freeing.
    if (DfsReadBlock(existing_table, &table) == DFS_FAIL) {
        return DFS_FAIL;
    }
    bcopy(table.data + slot_offset, (char *)&stored_block, sizeof(stored_block));
    if (stored_block == block_to_link) {
        return data_block;
    }
    if (stored_block != 0) {
        return DFS_FAIL;
    }

fail:
    for (level = first_missing_level; level <= depth; level++) {
        if (new_path[level] != 0) {
            DfsFreeBlock(new_path[level]);
        }
    }
    return DFS_FAIL;
}

// The caller holds mutex_inodes.
static int DfsInodeAllocateVirtualBlockLocked(dfs_inode *inode, uint32 virtual_blocknum) {
    int result = DFS_FAIL;
    uint32 entries_per_table;
    uint32 index;
    uint32 slots[2];

    if (virtual_blocknum < DFS_INODE_DIRECT_BLOCK_AMT) {
        // Direct block mapping
        if (inode->blocks[virtual_blocknum] == 0) {
            result = DfsAllocateBlock();
            if (result != DFS_FAIL) {
                inode->blocks[virtual_blocknum] = result;
            }
        }
        return result;
    }

    entries_per_table = sb.block_size / sizeof(uint32);
    index = virtual_blocknum - DFS_INODE_DIRECT_BLOCK_AMT;
    if (index < entries_per_table) {
        slots[0] = index; // index into first indirect table
        result = DfsInodeAllocateIndirectBlockLocked(&inode->i_blocks, slots, 1);
    } else {
        index -= entries_per_table;
        if (index < entries_per_table * entries_per_table) {
            slots[0] = index / entries_per_table; // index into first indirect table
            slots[1] = index % entries_per_table; // index into second indirect table
            result = DfsInodeAllocateIndirectBlockLocked(&inode->ii_blocks, slots, 2);
        }
    }

    return result;
}


//-----------------------------------------------------------------
// DfsInodeAllocateVirtualBlock allocates and maps a new data block,
// allocating indirect tables as needed. Returns the block number
// on success or DFS_FAIL on failure.
//-----------------------------------------------------------------
int DfsInodeAllocateVirtualBlock(uint32 handle, uint32 virtual_blocknum) {
    dfs_inode *inode = DfsAcquireLockIfValidInode(mutex_inodes, handle);
    int result;

    if (inode == NULL) {
        return DFS_FAIL;
    }
    result = DfsInodeAllocateVirtualBlockLocked(inode, virtual_blocknum);
    LockHandleRelease(mutex_inodes);
    return result;
}


// The caller holds mutex_inodes. Zero denotes an unmapped virtual block.
static int DfsInodeLookupVirtualBlockLocked(const dfs_inode *inode, uint32 virtual_blocknum) {
    dfs_block table;
    uint32 blocknum;
    uint32 entries_per_table;
    uint32 index;
    uint32 slots[2];
    int depth = 0;
    int level;

    if (virtual_blocknum < DFS_INODE_DIRECT_BLOCK_AMT) {
        // Direct block mapping
        blocknum = inode->blocks[virtual_blocknum];
    } else {
        entries_per_table = sb.block_size / sizeof(uint32);
        index = virtual_blocknum - DFS_INODE_DIRECT_BLOCK_AMT;
        if (index < entries_per_table) {
            // Single Indirect
            blocknum = inode->i_blocks;
            slots[0] = index;
            depth = 1;
        } else {
            // Double Indirect
            index -= entries_per_table;
            if (index >= entries_per_table * entries_per_table) {
                return DFS_FAIL;
            }
            blocknum = inode->ii_blocks;
            slots[0] = index / entries_per_table;
            slots[1] = index % entries_per_table;
            depth = 2;
        }
    }

    // Each indirect table supplies the block number for the next level.
    for (level = 0; level < depth; level++) {
        if (blocknum == 0) {
            return 0;
        }
        if (DfsReadBlock(blocknum, &table) == DFS_FAIL) {
            return DFS_FAIL;
        }
        bcopy(table.data + slots[level] * sizeof(blocknum), (char *)&blocknum,
              sizeof(blocknum));
    }

    if (blocknum != 0) {
        if (DfsLockAcquireIfAllocated(mutex_fbv, blocknum) == DFS_FAIL) {
            return DFS_FAIL;
        }
        LockHandleRelease(mutex_fbv);
    }
    return blocknum;
}


//-----------------------------------------------------------------
// DfsInodeTranslateVirtualToFilesys translates the
// virtual_blocknum to the corresponding file system block using
// the inode identified by handle. Return DFS_FAIL on failure.
//-----------------------------------------------------------------
int DfsInodeTranslateVirtualToFilesys(uint32 handle, uint32 virtual_blocknum) {
    dfs_inode *inode = DfsAcquireLockIfValidInode(mutex_inodes, handle);
    int blocknum;

    if (inode == NULL) {
        return DFS_FAIL;
    }
    blocknum = DfsInodeLookupVirtualBlockLocked(inode, virtual_blocknum);
    LockHandleRelease(mutex_inodes);
    return blocknum == 0 ? DFS_FAIL : blocknum;
}
