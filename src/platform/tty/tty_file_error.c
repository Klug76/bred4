#include "platform/tty/tty_file_error.h"

#include <errno.h>

BrdFileErrorKind tty_file_error_kind(uint32_t err, bool writing)
{
    switch (err) {
    case 0: return BRD_FILE_ERR_NONE;
    case ENOENT: return BRD_FILE_ERR_NOT_FOUND;
    case EACCES:
    case EPERM: return BRD_FILE_ERR_ACCESS_DENIED;
    case EISDIR: return BRD_FILE_ERR_IS_DIRECTORY;
    case ENOTDIR: return BRD_FILE_ERR_PATH_NOT_FOUND;
    case EROFS: return BRD_FILE_ERR_READ_ONLY;
    case ENOSPC: return BRD_FILE_ERR_DISK_FULL;
    case EFBIG: return BRD_FILE_ERR_TOO_LARGE;
    case ENAMETOOLONG: return BRD_FILE_ERR_NAME_TOO_LONG;
    case EBUSY:
    case ETXTBSY: return BRD_FILE_ERR_IN_USE;
    case EEXIST: return BRD_FILE_ERR_EXISTS;
    case ENOMEM: return BRD_FILE_ERR_OUT_OF_MEMORY;
    case ENODEV:
    case ENXIO: return BRD_FILE_ERR_DEVICE_NOT_READY;
    case ENETDOWN:
    case ENETUNREACH:
    case ENETRESET:
    case ECONNABORTED:
    case ECONNRESET:
    case EHOSTDOWN:
    case EHOSTUNREACH:
    case ETIMEDOUT: return BRD_FILE_ERR_NETWORK;
    case EIO: return writing ? BRD_FILE_ERR_WRITE_FAILED
                             : BRD_FILE_ERR_READ_FAILED;
    default: return BRD_FILE_ERR_OTHER;
    }
}

const char *tty_file_error_text(BrdFileErrorKind kind)
{
    switch (kind) {
    case BRD_FILE_ERR_NONE:             return "no error";
    case BRD_FILE_ERR_NOT_FOUND:        return "file not found";
    case BRD_FILE_ERR_PATH_NOT_FOUND:   return "path not found";
    case BRD_FILE_ERR_ACCESS_DENIED:    return "access is denied";
    case BRD_FILE_ERR_CANNOT_CREATE:    return "the file could not be created";
    case BRD_FILE_ERR_IN_USE:           return "the file is in use by another program";
    case BRD_FILE_ERR_DISK_FULL:        return "the disk is full";
    case BRD_FILE_ERR_READ_ONLY:        return "the disk or file is write-protected";
    case BRD_FILE_ERR_TOO_LARGE:        return "the file is too large";
    case BRD_FILE_ERR_BAD_NAME:         return "the file name or path is not valid";
    case BRD_FILE_ERR_NAME_TOO_LONG:    return "the file name or path is too long";
    case BRD_FILE_ERR_READ_FAILED:      return "the file could not be read";
    case BRD_FILE_ERR_WRITE_FAILED:     return "the file could not be written";
    case BRD_FILE_ERR_DEVICE_NOT_READY: return "the drive is not ready";
    case BRD_FILE_ERR_NETWORK:          return "the network path is unavailable";
    case BRD_FILE_ERR_OUT_OF_MEMORY:    return "not enough memory";
    case BRD_FILE_ERR_EXISTS:           return "a file with this name already exists";
    case BRD_FILE_ERR_IS_DIRECTORY:     return "the path is a directory";
    case BRD_FILE_ERR_OTHER:
    default:                            return NULL;
    }
}
