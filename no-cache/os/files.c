#include "dfs_shared.h"
#include "files_shared.h"
#include "ostraps.h"
#include "dlxos.h"
#include "process.h"
#include "dfs.h"
#include "files.h"
#include "synch.h"

static int find_open_slot_locked(const char *filename, int length);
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
    int length = 0;
    file_descriptor *fd;
    int result = FILE_FAIL;

    if (filename == NULL || mode == NULL) return FILE_FAIL;
    if (dindex("rwa", *mode) == NULL || mode[1] != '\0') return FILE_FAIL;

    // Validate length of filename
    while (length < FILE_MAX_FILENAME_LENGTH && filename[length] != '\0') {
        length++;
    }
    if (length == 0 || length == FILE_MAX_FILENAME_LENGTH) return FILE_FAIL;

    if (mutex_fd == INVALID_LOCK || LockHandleAcquire(mutex_fd) != SYNC_SUCCESS) {
        return FILE_FAIL;
    }

    handle = find_open_slot_locked(filename, length);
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
    return FILE_FAIL;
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
    return FILE_FAIL;
}

int FileRename(char *oldname, char *newname)
{
    return FILE_FAIL;
}

// HELPERS
// Return the first free descriptor only if the filename is not already open.
static int find_open_slot_locked(const char *filename, int length)
{
    int h;
    int free_handle = FILE_FAIL;

    for (h = 0; h < FILE_MAX_OPEN_FILES; h++) {
        if (!fds[h].valid) {
            if (free_handle == FILE_FAIL) free_handle = h;
        } else if (dstrncmp(fds[h].filename, filename, length) == 0 &&
                   fds[h].filename[length] == '\0') {
            return FILE_FAIL;
        }
    }
    return free_handle;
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
