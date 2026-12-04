#include "dfs_shared.h"
#include "files_shared.h"
#include "ostraps.h"
#include "dlxos.h"
#include "process.h"
#include "dfs.h"
#include "files.h"
#include "synch.h"

static int find_handle_locked(const char *filename, int length);
static int find_free_handle_locked(void);
static int open_inode_for_mode(const char *filename, char mode);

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
    return FILE_FAIL;
}

int FileWrite(int handle, void *mem, int num_bytes)
{
    return FILE_FAIL;
}

int FileSeek(int handle, int num_bytes, int from_where)
{
    return FILE_FAIL;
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
    if (mode == 'w') {
        int existing = DfsInodeFilenameExists(filename);
        if (existing != DFS_FAIL && DfsInodeDelete(existing) == DFS_FAIL) {
            return DFS_FAIL;
        }
    }
    return DfsInodeOpen(filename);
}
