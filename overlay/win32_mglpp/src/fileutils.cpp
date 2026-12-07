#include <mgl/system/fileutils.h>

#include "win32_utils.hpp"

#include <windows.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern "C" {

int mgl_load_file(const char *filepath, mgl_filedata *filedata, const mgl_file_load_options *load_options) {
    filedata->data = NULL;
    filedata->size = 0;

    const bool null_terminated = load_options ? load_options->null_terminated : false;
    const std::wstring wide_path = mglwin::utf8_to_wide(filepath);

    HANDLE file = CreateFileW(wide_path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if(file == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "mgl error: failed to open file %s (error %lu)\n", filepath, (unsigned long)GetLastError());
        return -1;
    }

    LARGE_INTEGER file_size;
    if(!GetFileSizeEx(file, &file_size) || file_size.QuadPart < 0) {
        CloseHandle(file);
        return -1;
    }

    if((unsigned long long)file_size.QuadPart > (unsigned long long)SIZE_MAX - (null_terminated ? 1u : 0u)) {
        CloseHandle(file);
        return -1;
    }

    const size_t size = (size_t)file_size.QuadPart;
    unsigned char *data = (unsigned char*)malloc(size + (null_terminated ? 1 : 0));
    if(!data && size + (null_terminated ? 1 : 0) > 0) {
        CloseHandle(file);
        return -1;
    }

    size_t total_read = 0;
    while(total_read < size) {
        const DWORD chunk = (DWORD)((size - total_read) > 0x40000000u ? 0x40000000u : (size - total_read));
        DWORD bytes_read = 0;
        if(!ReadFile(file, data + total_read, chunk, &bytes_read, NULL)) {
            free(data);
            CloseHandle(file);
            return -1;
        }
        if(bytes_read == 0)
            break;
        total_read += bytes_read;
    }
    CloseHandle(file);

    if(total_read != size) {
        free(data);
        return -1;
    }

    if(null_terminated)
        data[size] = '\0';

    filedata->data = data;
    filedata->size = size;
    return 0;
}

void mgl_filedata_free(mgl_filedata *self) {
    free(self->data);
    self->data = NULL;
    self->size = 0;
}

int mgl_mapped_file_load(const char *filepath, mgl_memory_mapped_file *memory_mapped_file, const mgl_memory_mapped_file_load_options *load_options) {
    memory_mapped_file->data = NULL;
    memory_mapped_file->size = 0;
    memory_mapped_file->fd = -1;
    memory_mapped_file->file_handle = NULL;
    memory_mapped_file->mapping_handle = NULL;

    const bool readable = load_options ? load_options->readable : true;
    const bool writable = load_options ? load_options->writable : true;
    if(!readable && !writable)
        return -1;

    DWORD access = 0;
    DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    DWORD mapping_protect = 0;
    DWORD view_access = 0;
    if(readable && writable) {
        access = GENERIC_READ | GENERIC_WRITE;
        mapping_protect = PAGE_READWRITE;
        view_access = FILE_MAP_READ | FILE_MAP_WRITE;
    } else if(readable) {
        access = GENERIC_READ;
        mapping_protect = PAGE_READONLY;
        view_access = FILE_MAP_READ;
    } else {
        access = GENERIC_WRITE;
        mapping_protect = PAGE_READWRITE;
        view_access = FILE_MAP_WRITE;
    }

    const std::wstring wide_path = mglwin::utf8_to_wide(filepath);
    HANDLE file = CreateFileW(wide_path.c_str(), access, share, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if(file == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "mgl error: failed to open file %s (error %lu)\n", filepath, (unsigned long)GetLastError());
        return -1;
    }

    LARGE_INTEGER file_size;
    if(!GetFileSizeEx(file, &file_size) || file_size.QuadPart < 0) {
        CloseHandle(file);
        return -1;
    }

    if(file_size.QuadPart == 0) {
        // Windows cannot create a file mapping for a zero length file.
        CloseHandle(file);
        return -1;
    }

    HANDLE mapping = CreateFileMappingW(file, NULL, mapping_protect, 0, 0, NULL);
    if(!mapping) {
        CloseHandle(file);
        return -1;
    }

    void *data = MapViewOfFile(mapping, view_access, 0, 0, (SIZE_T)file_size.QuadPart);
    if(!data) {
        CloseHandle(mapping);
        CloseHandle(file);
        return -1;
    }

    memory_mapped_file->data = data;
    memory_mapped_file->size = (size_t)file_size.QuadPart;
    memory_mapped_file->fd = -1;
    memory_mapped_file->file_handle = file;
    memory_mapped_file->mapping_handle = mapping;
    return 0;
}

void mgl_mapped_file_unload(mgl_memory_mapped_file *memory_mapped_file) {
    if(memory_mapped_file->data) {
        UnmapViewOfFile(memory_mapped_file->data);
        memory_mapped_file->data = NULL;
    }
    memory_mapped_file->size = 0;

    if(memory_mapped_file->mapping_handle) {
        CloseHandle((HANDLE)memory_mapped_file->mapping_handle);
        memory_mapped_file->mapping_handle = NULL;
    }

    if(memory_mapped_file->file_handle) {
        CloseHandle((HANDLE)memory_mapped_file->file_handle);
        memory_mapped_file->file_handle = NULL;
    }

    memory_mapped_file->fd = -1;
}

}
