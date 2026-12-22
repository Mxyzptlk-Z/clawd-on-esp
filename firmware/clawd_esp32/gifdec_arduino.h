#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <esp_heap_caps.h>

#define LV_USE_GIF 1
#define LV_COLOR_DEPTH 16
#define LV_FS_SEEK_SET 0
#define LV_FS_SEEK_CUR 1
#define LV_FS_RES_OK 0
#define LV_FS_MODE_RD 0

typedef int lv_fs_res_t;
typedef struct { int unused; } lv_fs_file_t;
static inline lv_fs_res_t lv_fs_open(lv_fs_file_t *, const void *, int) { return -1; }
static inline lv_fs_res_t lv_fs_read(lv_fs_file_t *, void *, size_t, size_t *) { return -1; }
static inline lv_fs_res_t lv_fs_seek(lv_fs_file_t *, size_t, int) { return -1; }
static inline lv_fs_res_t lv_fs_tell(lv_fs_file_t *, uint32_t *) { return -1; }
static inline lv_fs_res_t lv_fs_close(lv_fs_file_t *) { return LV_FS_RES_OK; }

static inline void *lv_mem_alloc(size_t n) {
  void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p ? p : malloc(n);
}
static inline void *lv_mem_realloc(void *p, size_t n) {
  void *q = heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return q ? q : realloc(p, n);
}
static inline void lv_mem_free(void *p) { free(p); }
#define LV_LOG_WARN(...) do {} while (0)

typedef struct {
  uint16_t full;
} lv_color_t;
static inline lv_color_t lv_color_make(uint8_t r, uint8_t g, uint8_t b) {
  lv_color_t c;
  c.full = (uint16_t)(((uint16_t)(r & 0xF8) << 8) | ((uint16_t)(g & 0xFC) << 3) | (b >> 3));
  return c;
}

typedef struct gd_Palette {
  int size;
  uint8_t colors[0x100 * 3];
} gd_Palette;

typedef struct gd_GCE {
  uint16_t delay;
  uint8_t tindex;
  uint8_t disposal;
  int input;
  int transparency;
} gd_GCE;

typedef struct gd_GIF {
  lv_fs_file_t fd;
  const char *data;
  uint8_t is_file;
  uint32_t f_rw_p;
  int32_t anim_start;
  uint16_t width, height;
  uint16_t depth;
  int32_t loop_count;
  gd_GCE gce;
  gd_Palette *palette;
  gd_Palette lct, gct;
  void (*plain_text)(struct gd_GIF *, uint16_t, uint16_t, uint16_t, uint16_t, uint8_t, uint8_t, uint8_t, uint8_t);
  void (*comment)(struct gd_GIF *);
  void (*application)(struct gd_GIF *, char[8], char[3]);
  uint16_t fx, fy, fw, fh;
  uint8_t bgindex;
  uint8_t *canvas;
  uint8_t *frame;
} gd_GIF;

#ifdef __cplusplus
extern "C" {
#endif

gd_GIF *gd_open_gif_file(const char *fname);
gd_GIF *gd_open_gif_data(const void *data);
void gd_render_frame(gd_GIF *gif, uint8_t *buffer);
int gd_get_frame(gd_GIF *gif);
void gd_rewind(gd_GIF *gif);
void gd_close_gif(gd_GIF *gif);

#ifdef __cplusplus
}
#endif
