#ifndef GDL_FILE_SERVICE_H
#define GDL_FILE_SERVICE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int gdl_file_service_ready(void);
int32_t gdl_file_read(const char* directory, const char* name, uint32_t offset,
                      int32_t length, void* destination);
int32_t gdl_file_write(const char* directory, const char* name, uint32_t offset,
                       int32_t length, const void* source);
int32_t gdl_file_size(const char* directory, const char* name);
int32_t gdl_file_exists(const char* directory, const char* name);
typedef void (*gdl_file_read_completion)(int32_t status, int32_t bytes,
                                           uint32_t offset, void* opaque);
int gdl_file_read_async(const char* directory, const char* name, uint32_t offset,
                        int32_t length, void* destination,
                        gdl_file_read_completion completion, void* opaque);
int gdl_file_service_pump(void);
const char* gdl_file_service_last_error(void);

#ifdef __cplusplus
}

#include <filesystem>
namespace gdl {
class IdeController;
void file_service_attach(const std::filesystem::path& image, IdeController* controller);
void file_service_detach(IdeController* controller);
}
#endif

#endif
