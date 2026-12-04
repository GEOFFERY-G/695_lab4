#ifndef __FILES_SHARED__
#define __FILES_SHARED__


#include "dfs_shared.h"
#include "stdtypes.h"

#define FILE_SEEK_SET 1
#define FILE_SEEK_END 2
#define FILE_SEEK_CUR 3

#define FILE_MAX_FILENAME_LENGTH DFS_MAX_FILENAME_LENGTH

#define FILE_MAX_READWRITE_BYTES 4096

typedef struct file_descriptor {
    // STUDENT: put file descriptor info here
    uint8 valid;
    char filename[FILE_MAX_FILENAME_LENGTH];
    int inode;
    uint8 eof;
    char mode;
    uint32 pos;
    int pid;
} file_descriptor;

#define FILE_FAIL -1
#define FILE_EOF -1
#define FILE_SUCCESS 1

#endif
