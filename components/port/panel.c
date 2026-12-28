// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The picture on the Tanmatsu's panel. From the uae4all port's
// components/amiga/port/display.c (itself from tanmatsu-lara and
// tanmatsu-redalert, after TIC-80's Tanmatsu port, MIT), cut down to the
// one path this app needs and changed to separate x and y factors.
//
// The panel is a 480x800 portrait DPI panel that the BSP reports with a
// default rotation of 270 degrees. The P4's Pixel Processing Accelerator
// (PPA) scales and turns the RGB565 source picture in one pass straight into
// the panel driver's back framebuffer; handing that buffer back to the
// driver flips to it instead of copying it. With a quarter turn the PPA's
// output block is (block_h * scale_y) wide and (block_w * scale_x) high in
// panel memory.

#include "panel.h"
#include "panel_refresh.h"

#include <string.h>

#include "bsp/display.h"
#include "driver/ppa.h"
#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static char const TAG[] = "panel";

// The PPA reads and writes through the cache: its buffers start and end on
// a cache line.
#define BUFFER_ALIGNMENT 64

// Handing a buffer to the driver makes the DSI switch to it only when the
// current refresh ends. Until then the old front buffer may still be
// scanned out, so it is not written again before the panel's next refresh
// has started (panel_refresh.c: the driver's on_refresh_done). Without that
// signal: until a full refresh (about 16.7 ms at 60 Hz) has passed since
// the flip.
#define FLIP_SETTLE_US 16800
#define FLIP_SIGNAL_MS 100  // at most, then the fixed wait

static size_t                   s_panel_w, s_panel_h;  // panel memory (portrait)
static esp_lcd_panel_handle_t   s_panel;
static uint16_t*                s_front;
static uint16_t*                s_back;
static ppa_client_handle_t      s_ppa;
static ppa_srm_rotation_angle_t s_rotation = PPA_SRM_ROTATION_ANGLE_270;
static bool                     s_turned   = true;  // a quarter turn: landscape x along panel rows
static int64_t                  s_last_flip;
static view_layout_t            s_last_layout;
static SemaphoreHandle_t        s_sleep_done;
static esp_timer_handle_t       s_sleep_timer;

static void sleep_timer_cb(void* arg) {
    (void)arg;
    xSemaphoreGive(s_sleep_done);
}

// Sleeps to the microsecond without holding the core (a tick is too coarse
// for the flip wait)
static void sleep_us(uint32_t us) {
    if (s_sleep_timer == NULL || us < 50 || esp_timer_start_once(s_sleep_timer, us) != ESP_OK) {
        esp_rom_delay_us(us);
        return;
    }
    xSemaphoreTake(s_sleep_done, portMAX_DELAY);
}

static size_t align_up(size_t n) {
    return (n + BUFFER_ALIGNMENT - 1) & ~(size_t)(BUFFER_ALIGNMENT - 1);
}

uint16_t* panel_alloc_source(void) {
    return heap_caps_aligned_calloc(BUFFER_ALIGNMENT, 1, align_up(VIEW_SRC_MAX_W * VIEW_SRC_MAX_H * sizeof(uint16_t)),
                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

uint16_t* panel_alloc_picture(int w, int h) {
    return heap_caps_aligned_calloc(BUFFER_ALIGNMENT, 1, align_up((size_t)w * (size_t)h * sizeof(uint16_t)),
                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

esp_err_t panel_init(void) {
    bsp_display_color_format_t format     = 0;
    bsp_display_endianness_t   endianness = BSP_DISPLAY_ENDIAN_LITTLE;
    esp_err_t                  res        = bsp_display_get_parameters(&s_panel_w, &s_panel_h, &format, &endianness);
    if (res != ESP_OK) {
        ESP_LOGE(TAG, "no display parameters: %s", esp_err_to_name(res));
        return res;
    }
    if (format != BSP_DISPLAY_COLOR_FORMAT_16_565RGB) {
        ESP_LOGE(TAG, "colour format %d, this app needs RGB565", (int)format);
        return ESP_ERR_NOT_SUPPORTED;
    }
    switch (bsp_display_get_default_rotation()) {
        case BSP_DISPLAY_ROTATION_90:
            s_rotation = PPA_SRM_ROTATION_ANGLE_90;
            s_turned   = true;
            break;
        case BSP_DISPLAY_ROTATION_180:
            s_rotation = PPA_SRM_ROTATION_ANGLE_180;
            s_turned   = false;
            break;
        case BSP_DISPLAY_ROTATION_0:
            s_rotation = PPA_SRM_ROTATION_ANGLE_0;
            s_turned   = false;
            break;
        case BSP_DISPLAY_ROTATION_270:  // the Tanmatsu
        default:
            s_rotation = PPA_SRM_ROTATION_ANGLE_270;
            s_turned   = true;
            break;
    }
    const size_t land_w = s_turned ? s_panel_h : s_panel_w;
    const size_t land_h = s_turned ? s_panel_w : s_panel_h;
    if (land_w != VIEW_PANEL_W || land_h != VIEW_PANEL_H) {
        ESP_LOGE(TAG, "panel %ux%u, the views are made for %dx%d", (unsigned)land_w, (unsigned)land_h, VIEW_PANEL_W,
                 VIEW_PANEL_H);
        return ESP_ERR_NOT_SUPPORTED;
    }
    res = bsp_display_get_panel(&s_panel);
    if (res == ESP_OK) {
        res = esp_lcd_dpi_panel_get_frame_buffer(s_panel, 2, (void**)&s_front, (void**)&s_back);
    }
    if (res != ESP_OK || s_front == NULL || s_back == NULL) {
        ESP_LOGE(TAG, "no access to the panel's two framebuffers: %s", esp_err_to_name(res));
        return res != ESP_OK ? res : ESP_ERR_NOT_SUPPORTED;
    }
    ppa_client_config_t ppa_config = {.oper_type = PPA_OPERATION_SRM, .max_pending_trans_num = 1};
    res                            = ppa_register_client(&ppa_config, &s_ppa);
    if (res != ESP_OK) {
        ESP_LOGE(TAG, "no PPA client: %s", esp_err_to_name(res));
        return res;
    }
    s_sleep_done                       = xSemaphoreCreateBinary();
    const esp_timer_create_args_t args = {.callback = sleep_timer_cb, .name = "flip-wait"};
    if (s_sleep_done == NULL || esp_timer_create(&args, &s_sleep_timer) != ESP_OK) {
        s_sleep_timer = NULL;  // busy-waits instead
    }
    ESP_LOGI(TAG, "panel %ux%u, rotation %d, two buffers", (unsigned)s_panel_w, (unsigned)s_panel_h, (int)s_rotation);
    return ESP_OK;
}

static void clear_buffers(void) {
    const size_t bytes = s_panel_w * s_panel_h * sizeof(uint16_t);
    memset(s_front, 0, bytes);
    memset(s_back, 0, bytes);
    esp_cache_msync(s_front, bytes, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
    esp_cache_msync(s_back, bytes, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
}

static esp_err_t present(const void* pic, const view_layout_t* l, panel_times_t* times, bool yuv);

esp_err_t panel_present(const uint16_t* pic, const view_layout_t* l, panel_times_t* times) {
    return present(pic, l, times, false);
}

esp_err_t panel_present_yuv(const uint8_t* pic, const view_layout_t* l, panel_times_t* times) {
    return present(pic, l, times, true);
}

static esp_err_t present(const void* pic, const view_layout_t* l, panel_times_t* times, bool yuv) {
    memset(times, 0, sizeof(*times));
    if (s_ppa == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    // A new place on the panel: black around it (lores and hires sources of
    // a view land on the same place, and switching between them clears nothing)
    if (l->out_x != s_last_layout.out_x || l->out_y != s_last_layout.out_y || l->out_w != s_last_layout.out_w ||
        l->out_h != s_last_layout.out_h) {
        clear_buffers();
        s_last_layout = *l;
    }
    // Where the landscape block lands in panel memory
    int off_x, off_y;
    switch (s_rotation) {
        case PPA_SRM_ROTATION_ANGLE_270:
            off_x = (int)s_panel_w - (l->out_y + l->out_h);
            off_y = l->out_x;
            break;
        case PPA_SRM_ROTATION_ANGLE_90:
            off_x = l->out_y;
            off_y = (int)s_panel_h - (l->out_x + l->out_w);
            break;
        case PPA_SRM_ROTATION_ANGLE_180:
            off_x = (int)s_panel_w - (l->out_x + l->out_w);
            off_y = (int)s_panel_h - (l->out_y + l->out_h);
            break;
        default:
            off_x = l->out_x;
            off_y = l->out_y;
            break;
    }
    if (off_x < 0 || off_y < 0) {
        return ESP_ERR_INVALID_SIZE;
    }

    int64_t t0 = esp_timer_get_time();
    if (s_last_flip != 0) {
        // The refresh after the last flip: given already when it came while
        // this picture was drawn
        bool freed = panel_refresh_available() && panel_refresh_wait(FLIP_SIGNAL_MS);
        if (!freed) {
            static bool told;
            if (panel_refresh_available() && !told) {
                ESP_LOGW(TAG, "no refresh signal in %d ms: fixed flip wait", FLIP_SIGNAL_MS);
                told = true;
            }
            int64_t wait = FLIP_SETTLE_US - (esp_timer_get_time() - s_last_flip);
            if (wait > 0) {
                sleep_us((uint32_t)wait);
            }
        }
    }
    int64_t t1 = esp_timer_get_time();

    ppa_srm_oper_config_t op = {
        .in =
            {
                .buffer         = pic,
                .pic_w          = (uint32_t)l->src_w,
                .pic_h          = (uint32_t)l->src_h,
                .block_w        = (uint32_t)l->src_w,
                .block_h        = (uint32_t)l->src_h,
                .block_offset_x = 0,
                .block_offset_y = 0,
                .srm_cm         = yuv ? PPA_SRM_COLOR_MODE_YUV420 : PPA_SRM_COLOR_MODE_RGB565,
                // (a video's: MPEG's 16 to 235, BT.601)
                .yuv_range      = PPA_COLOR_RANGE_LIMIT,
                .yuv_std        = PPA_COLOR_CONV_STD_RGB_YUV_BT601,
            },
        .out =
            {
                .buffer         = s_back,
                .buffer_size    = s_panel_w * s_panel_h * sizeof(uint16_t),
                .pic_w          = (uint32_t)s_panel_w,
                .pic_h          = (uint32_t)s_panel_h,
                .block_offset_x = (uint32_t)off_x,
                .block_offset_y = (uint32_t)off_y,
                .srm_cm         = PPA_SRM_COLOR_MODE_RGB565,
            },
        .rotation_angle = s_rotation,
        .scale_x        = l->scale_x,
        .scale_y        = l->scale_y,
        .mode           = PPA_TRANS_MODE_BLOCKING,
    };
    esp_err_t res = ppa_do_scale_rotate_mirror(s_ppa, &op);
    int64_t   t2  = esp_timer_get_time();
    times->flipwait_us = t1 - t0;
    times->ppa_us      = t2 - t1;
    if (res != ESP_OK) {
        return res;
    }
    // For the driver's own buffer this writes the cache back and flips to it
    res = bsp_display_blit(0, 0, s_panel_w, s_panel_h, s_back);
    bsp_display_wait(UINT32_MAX);
    panel_refresh_clear();  // after the flip, not before: an older signal does not count
    s_last_flip    = esp_timer_get_time();
    times->blit_us = s_last_flip - t2;
    if (res != ESP_OK) {
        return res;
    }
    uint16_t* shown = s_back;
    s_back          = s_front;
    s_front         = shown;
    return ESP_OK;
}
