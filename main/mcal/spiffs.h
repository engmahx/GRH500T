#ifndef _SPIFFS_H
#define _SPIFFS_H

#ifdef __cplusplus
extern "C" {
#endif

void spiffs_init(void);
void copy_file_sd_to_spiffs(const char *src_path, const char *dst_path);
bool file_exists(const char *path);
#ifdef __cplusplus
} /*extern "C"*/
#endif

#endif
