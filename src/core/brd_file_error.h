#pragma once

/*
 * brd_file_error.h — portable classification of file I/O failures.
 *
 * Platforms keep their native error (Win32 DWORD, POSIX errno, NSError)
 * for logs and unknown-code fallbacks, and map it to this kind for
 * consistent user-facing reasons and cross-platform tests. The enum carries
 * no OS types, allocation or UI text.
 */

typedef enum {
    BRD_FILE_ERR_NONE = 0,
    BRD_FILE_ERR_NOT_FOUND,
    BRD_FILE_ERR_PATH_NOT_FOUND,
    BRD_FILE_ERR_ACCESS_DENIED,
    BRD_FILE_ERR_CANNOT_CREATE,
    BRD_FILE_ERR_IN_USE,
    BRD_FILE_ERR_DISK_FULL,
    BRD_FILE_ERR_READ_ONLY,
    BRD_FILE_ERR_TOO_LARGE,
    BRD_FILE_ERR_BAD_NAME,
    BRD_FILE_ERR_NAME_TOO_LONG,
    BRD_FILE_ERR_READ_FAILED,
    BRD_FILE_ERR_WRITE_FAILED,
    BRD_FILE_ERR_DEVICE_NOT_READY,
    BRD_FILE_ERR_NETWORK,
    BRD_FILE_ERR_OUT_OF_MEMORY,
    BRD_FILE_ERR_EXISTS,
    BRD_FILE_ERR_IS_DIRECTORY,
    BRD_FILE_ERR_OTHER,
} BrdFileErrorKind;
