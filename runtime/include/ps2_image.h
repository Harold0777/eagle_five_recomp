#ifndef PS2_IMAGE_H
#define PS2_IMAGE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ps2_image_info {
uint32_t base;
uint32_t size;
} ps2_image_info;

int ps2_image_build(const char *src_path, const char *out_dir,
ps2_image_info *out_info,
char *err, size_t err_cap);

int ps2_image_probe(const char *src_path, char *err, size_t err_cap);

#ifdef __cplusplus
}
#endif

#endif
