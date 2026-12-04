#include "dfs_shared.h"
#include "files_shared.h"
#include "ostraps.h"
#include "dlxos.h"
#include "process.h"
#include "dfs.h"
#include "files.h"
#include "synch.h"

// DFS takes byte offsets as signed 32-bit ints on DLX, so the largest offset is 2^31 - 1.
#define FILE_MAX_POSITION 0x7fffffff

static int find_handle_locked(const char *filename, int length);
static int find_free_handle_locked(void);
static int open_inode_for_mode(const char *filename, char mode);
static file_descriptor *acquire_lock_if_owned_descriptor(lock_t lock, int handle);

static file_descriptor fds[FILE_MAX_OPEN_FILES];
static lock_t mutex_fd = INVALID_LOCK;

void FileModuleInit(void)
{
    mutex_fd = LockCreate();
}

// STUDENT: put your file-level functions here
int FileOpen(const char *filename, const char *mode)
{
    int handle;
    int inode;
    int size;
    int length = DfsFilenameLength(filename);
    file_descriptor *fd;
    int result = FILE_FAIL;

    if (length == DFS_FAIL || mode == NULL) return FILE_FAIL;
    if (dindex("rwa", *mode) == NULL || mode[1] != '\0') return FILE_FAIL;

    if (LockHandleAcquire(mutex_fd) != SYNC_SUCCESS) {
        return FILE_FAIL;
    }

    if (find_handle_locked(filename, length) != FILE_FAIL) goto done;
    handle = find_free_handle_locked();
    if (handle == FILE_FAIL) goto done;

    inode = open_inode_for_mode(filename, *mode);
    if (inode == DFS_FAIL) goto done;

    size = DfsInodeFilesize(inode);
    if (size == DFS_FAIL) goto done;

    fd = &fds[handle];
    dstrcpy(fd->filename, filename);
    fd->inode = inode;
    fd->mode = *mode;
    fd->pid = GetCurrentPid();
    fd->pos = (*mode == 'a') ? size : 0;
    fd->eof = (*mode == 'a') || (size == 0);
    fd->valid = 1;
    result = handle;

done:
    LockHandleRelease(mutex_fd);
    return result;
}

int FileClose(int handle)
{
    int result = FILE_FAIL;

    if (handle < 0 || handle >= FILE_MAX_OPEN_FILES) return FILE_FAIL;
    if (LockHandleAcquire(mutex_fd) != SYNC_SUCCESS) return FILE_FAIL;

    if (fds[handle].valid && fds[handle].pid == GetCurrentPid()) {
        fds[handle].valid = 0;
        result = FILE_SUCCESS;
    }
    LockHandleRelease(mutex_fd);
    return result;
}

int FileRead(int handle, void *mem, int num_bytes)
{
    file_descriptor *fd;
    int count;
    int size;
    int result = FILE_FAIL;

    if (num_bytes < 0 ||
        num_bytes > FILE_MAX_READWRITE_BYTES || (num_bytes > 0 && mem == NULL)) {
        return FILE_FAIL;
    }
    fd = acquire_lock_if_owned_descriptor(mutex_fd, handle);
    if (fd == NULL) return FILE_FAIL;
    if (fd->eof) goto done;

    size = DfsInodeFilesize(fd->inode);
    if (size == DFS_FAIL) goto done;

    count = DfsInodeReadBytes(fd->inode, mem, (int)fd->pos, num_bytes);
    if (count == DFS_FAIL) goto done;
    fd->pos += count;
    if (fd->pos >= (uint32)size) fd->eof = 1;
    result = count;

done:
    LockHandleRelease(mutex_fd);
    return result;
}

int FileWrite(int handle, void *mem, int num_bytes)
{
    file_descriptor *fd;
    int count;
    int result = FILE_FAIL;

    if (num_bytes < 0 ||
        num_bytes > FILE_MAX_READWRITE_BYTES || (num_bytes > 0 && mem == NULL)) {
        return FILE_FAIL;
    }
    fd = acquire_lock_if_owned_descriptor(mutex_fd, handle);
    if (fd == NULL) return FILE_FAIL;
    if (fd->mode == 'r') goto done;

    count = DfsInodeWriteBytes(fd->inode, mem, (int)fd->pos, num_bytes);
    if (count == DFS_FAIL) goto done;
    fd->pos += count;
    result = count;

done:
    LockHandleRelease(mutex_fd);
    return result;
}

int FileSeek(int handle, int num_bytes, int from_where)
{
    file_descriptor *fd;
    int base;
    int size;
    int new_pos;
    int result = FILE_FAIL;

    fd = acquire_lock_if_owned_descriptor(mutex_fd, handle);
    if (fd == NULL) return FILE_FAIL;

    switch (from_where) {
    case FILE_SEEK_SET:
        base = 0;
        break;
    case FILE_SEEK_CUR:
        base = (int)fd->pos;
        break;
    case FILE_SEEK_END:
        size = DfsInodeFilesize(fd->inode);
        if (size == DFS_FAIL) goto done;
        base = size;
        break;
    default:
        goto done;
    }

    // Bounds Check
    if ((num_bytes < 0 && num_bytes < -base) ||
        (num_bytes > 0 && base > FILE_MAX_POSITION - num_bytes)) goto done;

    new_pos = base + num_bytes;
    fd->pos = (uint32)new_pos;
    // Every successful seek clears EOF, even when positioned at the end of the file.
    fd->eof = 0;
    result = FILE_SUCCESS;

done:
    LockHandleRelease(mutex_fd);
    return result;
}

int FileDelete(char *filename)
{
    int length = DfsFilenameLength(filename);
    int handle;
    int result = FILE_FAIL;

    if (length == DFS_FAIL) return FILE_FAIL;
    if (LockHandleAcquire(mutex_fd) != SYNC_SUCCESS) return FILE_FAIL;

    handle = find_handle_locked(filename, length);
    if (handle != FILE_FAIL && fds[handle].pid != GetCurrentPid()) goto done;
    if (DfsInodeDeleteByFilename(filename) != DFS_SUCCESS) goto done;

    if (handle != FILE_FAIL) fds[handle].valid = 0;
    result = FILE_SUCCESS;
done:
    LockHandleRelease(mutex_fd);
    return result;
}

int FileRename(char *oldname, char *newname)
{
    int length = DfsFilenameLength(oldname);
    int handle;
    int result = FILE_FAIL;

    if (length == DFS_FAIL) return FILE_FAIL;
    if (LockHandleAcquire(mutex_fd) != SYNC_SUCCESS) return FILE_FAIL;

    handle = find_handle_locked(oldname, length);
    if (handle != FILE_FAIL && fds[handle].pid != GetCurrentPid()) goto done;
    if (DfsInodeRename(oldname, newname) != DFS_SUCCESS) goto done;

    if (handle != FILE_FAIL) dstrcpy(fds[handle].filename, newname);
    result = FILE_SUCCESS;
done:
    LockHandleRelease(mutex_fd);
    return result;
}

// HELPERS
static int find_handle_locked(const char *filename, int length)
{
    int h;
    for (h = 0; h < FILE_MAX_OPEN_FILES; h++) {
        if (fds[h].valid && dstrncmp(fds[h].filename, filename, length) == 0 &&
            fds[h].filename[length] == '\0') {
            return h;
        }
    }
    return FILE_FAIL;
}

// On success the caller holds lock and must release it after using the descriptor.
static file_descriptor *acquire_lock_if_owned_descriptor(lock_t lock, int handle)
{
    if (handle < 0 || handle >= FILE_MAX_OPEN_FILES ||
        LockHandleAcquire(lock) != SYNC_SUCCESS) {
        return NULL;
    }
    if (!fds[handle].valid || fds[handle].pid != GetCurrentPid()) {
        LockHandleRelease(lock);
        return NULL;
    }
    return &fds[handle];
}

static int find_free_handle_locked(void)
{
    int h;
    for (h = 0; h < FILE_MAX_OPEN_FILES; h++) {
        if (!fds[h].valid) return h;
    }
    return FILE_FAIL;
}

static int open_inode_for_mode(const char *filename, char mode)
{
    if (mode == 'r') return DfsInodeFilenameExists(filename);
    if (mode == 'w') {
        int existing = DfsInodeFilenameExists(filename);
        if (existing != DFS_FAIL && DfsInodeDelete(existing) == DFS_FAIL) {
            return DFS_FAIL;
        }
    }
    return DfsInodeOpen(filename);
}
