#define _FILE_OFFSET_BITS 64

#include "ps2_image.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#define ps2_mkdir(p) _mkdir(p)
#else
#include <sys/stat.h>
#include <unistd.h>
#define ps2_mkdir(p) mkdir((p), 0755)
#endif

#define ISO_SECTOR_SIZE 2048u
#define ISO_MAX_ROOT_SZ (1u << 20)
#define ELF_MAX_FILE_SZ (64u << 20)
#define IMG_MAX_MEM_SZ  (32u << 20)
#define ELF_NAME        "SLUS_208.51"

#define EM_MIPS 8u
#define PT_LOAD 1u

static void set_err(char *err, size_t cap, const char *fmt, ...) {
va_list ap;
if (!err || cap == 0) return;
va_start(ap, fmt);
vsnprintf(err, cap, fmt, ap);
va_end(ap);
}

static int seek64(FILE *fp, uint64_t off) {
#ifdef _WIN32
return _fseeki64(fp, (__int64)off, SEEK_SET);
#else
return fseeko(fp, (off_t)off, SEEK_SET);
#endif
}

static uint16_t rd_le16(const uint8_t *p) {
return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd_le32(const uint8_t *p) {
return (uint32_t)p[0]
| ((uint32_t)p[1] << 8)
| ((uint32_t)p[2] << 16)
| ((uint32_t)p[3] << 24);
}

static int iso_name_matches(const uint8_t *raw, size_t len, const char *target) {
size_t i = 0;
while (i < len && raw[i] != ';') {
if (target[i] == '\0') return 0;
if (toupper((unsigned char)raw[i]) != toupper((unsigned char)target[i]))
return 0;
i++;
}
return target[i] == '\0';
}

static int iso_find_elf(FILE *fp, uint32_t *out_lba, uint32_t *out_size,
char *err, size_t err_cap) {
uint8_t pvd[ISO_SECTOR_SIZE];
uint32_t root_lba, root_size;
uint8_t *root_buf;
size_t off = 0;

if (seek64(fp, 16ull * ISO_SECTOR_SIZE) != 0 ||
fread(pvd, 1, ISO_SECTOR_SIZE, fp) != ISO_SECTOR_SIZE ||
memcmp(pvd + 1, "CD001", 5) != 0) {
set_err(err, err_cap, "not a valid ISO9660 image");
return -1;
}

root_lba  = rd_le32(pvd + 156 + 2);
root_size = rd_le32(pvd + 156 + 10);
if (root_size == 0 || root_size > ISO_MAX_ROOT_SZ) {
set_err(err, err_cap, "invalid ISO root directory (size=%u)", root_size);
return -1;
}

root_buf = (uint8_t *)malloc(root_size);
if (!root_buf) {
set_err(err, err_cap, "out of memory reading ISO root");
return -1;
}

if (seek64(fp, (uint64_t)root_lba * ISO_SECTOR_SIZE) != 0 ||
fread(root_buf, 1, root_size, fp) != root_size) {
free(root_buf);
set_err(err, err_cap, "failed to read ISO root directory");
return -1;
}

while (off + 33 <= root_size) {
uint8_t rec_len = root_buf[off];
if (rec_len == 0) {
off = ((off / ISO_SECTOR_SIZE) + 1) * ISO_SECTOR_SIZE;
continue;
}
if (off + rec_len > root_size) break;

uint8_t name_len = root_buf[off + 32];
if (33u + name_len <= rec_len &&
iso_name_matches(root_buf + off + 33, name_len, ELF_NAME)) {
*out_lba  = rd_le32(root_buf + off + 2);
*out_size = rd_le32(root_buf + off + 10);
free(root_buf);
return 0;
}
off += rec_len;
}

free(root_buf);
set_err(err, err_cap, "%s not found in ISO root (expected NTSC-U Ace Combat 5)", ELF_NAME);
return -1;
}

static int load_elf_bytes(const char *src_path, uint8_t **out_buf, size_t *out_len,
char *err, size_t err_cap) {
FILE *fp = fopen(src_path, "rb");
uint8_t magic[4];
uint64_t elf_off = 0;
uint32_t elf_size = 0;
uint8_t *buf;

if (!fp) {
set_err(err, err_cap, "cannot open '%s': %s", src_path, strerror(errno));
return -1;
}

if (fread(magic, 1, 4, fp) != 4) {
fclose(fp);
set_err(err, err_cap, "file is too small or unreadable");
return -1;
}

if (memcmp(magic, "\x7f" "ELF", 4) == 0) {
long sz;
if (fseek(fp, 0, SEEK_END) != 0 || (sz = ftell(fp)) <= 0) {
fclose(fp);
set_err(err, err_cap, "cannot determine ELF file size");
return -1;
}
elf_off = 0;
elf_size = (uint32_t)sz;
} else {
uint32_t lba = 0;
if (iso_find_elf(fp, &lba, &elf_size, err, err_cap) != 0) {
fclose(fp);
return -1;
}
elf_off = (uint64_t)lba * ISO_SECTOR_SIZE;
}

if (elf_size < 52 || elf_size > ELF_MAX_FILE_SZ) {
fclose(fp);
set_err(err, err_cap, "unexpected ELF size (%u bytes)", elf_size);
return -1;
}

buf = (uint8_t *)malloc(elf_size);
if (!buf) {
fclose(fp);
set_err(err, err_cap, "out of memory allocating ELF buffer");
return -1;
}

if (seek64(fp, elf_off) != 0 || fread(buf, 1, elf_size, fp) != elf_size) {
free(buf);
fclose(fp);
set_err(err, err_cap, "short read while extracting %s", ELF_NAME);
return -1;
}

fclose(fp);
*out_buf = buf;
*out_len = elf_size;
return 0;
}

static int elf_to_flat_image(const uint8_t *elf, size_t elf_len,
uint8_t **out_img, uint32_t *out_base, uint32_t *out_size,
char *err, size_t err_cap) {
uint16_t e_machine, e_phentsize, e_phnum;
uint32_t e_phoff;
uint32_t base = UINT32_MAX, top = 0;
int load_count = 0;
uint8_t *img;

if (elf_len < 52 || memcmp(elf, "\x7f" "ELF", 4) != 0) {
set_err(err, err_cap, "not an ELF file");
return -1;
}
if (elf[4] != 1 || elf[5] != 1) {
set_err(err, err_cap, "expected 32-bit little-endian ELF");
return -1;
}

e_machine   = rd_le16(elf + 0x12);
e_phoff     = rd_le32(elf + 0x1C);
e_phentsize = rd_le16(elf + 0x2A);
e_phnum     = rd_le16(elf + 0x2C);

if (e_machine != EM_MIPS) {
set_err(err, err_cap, "not a MIPS ELF (e_machine=%u)", e_machine);
return -1;
}
if (e_phentsize < 32 || e_phnum == 0 ||
(uint64_t)e_phoff + (uint64_t)e_phentsize * e_phnum > elf_len) {
set_err(err, err_cap, "invalid ELF program header table");
return -1;
}

for (uint16_t i = 0; i < e_phnum; i++) {
const uint8_t *ph = elf + e_phoff + (size_t)i * e_phentsize;
uint32_t p_type   = rd_le32(ph + 0);
uint32_t p_offset = rd_le32(ph + 4);
uint32_t p_vaddr  = rd_le32(ph + 8);
uint32_t p_filesz = rd_le32(ph + 16);
uint32_t p_memsz  = rd_le32(ph + 20);

if (p_type != PT_LOAD || p_memsz == 0) continue;
if (p_filesz > p_memsz || (uint64_t)p_offset + p_filesz > elf_len) {
set_err(err, err_cap, "corrupt PT_LOAD segment %u", i);
return -1;
}
if (p_vaddr < base) base = p_vaddr;
if (p_vaddr + p_memsz > top) top = p_vaddr + p_memsz;
load_count++;
}

if (load_count == 0 || top <= base || (top - base) > IMG_MAX_MEM_SZ) {
set_err(err, err_cap, "invalid PT_LOAD memory span");
return -1;
}

img = (uint8_t *)calloc(1, top - base);
if (!img) {
set_err(err, err_cap, "out of memory allocating image (%u bytes)", top - base);
return -1;
}

for (uint16_t i = 0; i < e_phnum; i++) {
const uint8_t *ph = elf + e_phoff + (size_t)i * e_phentsize;
uint32_t p_type   = rd_le32(ph + 0);
uint32_t p_offset = rd_le32(ph + 4);
uint32_t p_vaddr  = rd_le32(ph + 8);
uint32_t p_filesz = rd_le32(ph + 16);
uint32_t p_memsz  = rd_le32(ph + 20);

if (p_type != PT_LOAD || p_memsz == 0) continue;
if (p_filesz > 0) {
memcpy(img + (p_vaddr - base), elf + p_offset, p_filesz);
}
}

*out_img  = img;
*out_base = base;
*out_size = top - base;
return 0;
}

int ps2_image_probe(const char *src_path, char *err, size_t err_cap) {
FILE *fp = fopen(src_path, "rb");
uint8_t hdr[20];
uint32_t lba = 0, sz = 0;

if (!fp) {
set_err(err, err_cap, "cannot open '%s': %s", src_path, strerror(errno));
return -1;
}
if (fread(hdr, 1, sizeof(hdr), fp) != sizeof(hdr)) {
fclose(fp);
set_err(err, err_cap, "file is too small");
return -1;
}
if (memcmp(hdr, "\x7f" "ELF", 4) == 0) {
int ok = (hdr[4] == 1 && hdr[5] == 1 && rd_le16(hdr + 0x12) == EM_MIPS);
fclose(fp);
if (!ok) set_err(err, err_cap, "not a 32-bit little-endian MIPS ELF");
return ok ? 0 : -1;
}
if (iso_find_elf(fp, &lba, &sz, err, err_cap) != 0) {
fclose(fp);
return -1;
}
fclose(fp);
return 0;
}

int ps2_image_build(const char *src_path, const char *out_dir,
ps2_image_info *out_info,
char *err, size_t err_cap) {
uint8_t *elf = NULL, *img = NULL;
size_t elf_len = 0;
uint32_t base = 0, size = 0;
char tmp_path[1024], final_path[1024];
FILE *fp;
const char *dir = (out_dir && *out_dir) ? out_dir : ".";

if (load_elf_bytes(src_path, &elf, &elf_len, err, err_cap) != 0)
return -1;

if (elf_to_flat_image(elf, elf_len, &img, &base, &size, err, err_cap) != 0) {
free(elf);
return -1;
}
free(elf);

(void)ps2_mkdir(dir);
snprintf(tmp_path,   sizeof(tmp_path),   "%s/ps2_image.bin.tmp", dir);
snprintf(final_path, sizeof(final_path), "%s/ps2_image.bin",     dir);

fp = fopen(tmp_path, "wb");
if (!fp) {
free(img);
set_err(err, err_cap, "cannot write '%s': %s", tmp_path, strerror(errno));
return -1;
}
if (fwrite(img, 1, size, fp) != size || fclose(fp) != 0) {
remove(tmp_path);
free(img);
set_err(err, err_cap, "failed writing '%s'", tmp_path);
        return -1;
    }
    free(img);

#ifdef _WIN32
    remove(final_path);
#endif
    if (rename(tmp_path, final_path) != 0) {
        remove(tmp_path);
        set_err(err, err_cap, "cannot rename temp image to '%s'", final_path);
        return -1;
    }

    if (out_info) {
        out_info->base = base;
        out_info->size = size;
    }
    return 0;
}
