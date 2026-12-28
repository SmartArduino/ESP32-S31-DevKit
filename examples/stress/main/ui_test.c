/* Small RGB565 diagnostic overlay. Single accent hue; contact identity is
 * encoded by numeric IDs, not a many-colour palette. */
#include "ui_test.h"
#include "sdkconfig.h"
#include "stress.h"
#include "stress_camera.h"
#include "audio.h"
#include "sd_test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"

#define RGB(r, g, b) ((uint16_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))
#define SURFACE RGB(26, 26, 25)
#define INK     RGB(240, 239, 236)
#define MUTED   RGB(195, 194, 183)
#define ACCENT  RGB(57, 135, 229)
#define BLACK   ((uint16_t)0)
#define TRAIL_LENGTH 40

/* Original 5x7 uppercase diagnostic font, rows stored as five useful bits. */
static const uint8_t s_letters[26][7] = {
    {14,17,17,31,17,17,17}, {30,17,17,30,17,17,30},
    {14,17,16,16,16,17,14}, {30,17,17,17,17,17,30},
    {31,16,16,30,16,16,31}, {31,16,16,30,16,16,16},
    {14,17,16,23,17,17,15}, {17,17,17,31,17,17,17},
    {14,4,4,4,4,4,14},     {7,2,2,2,18,18,12},
    {17,18,20,24,20,18,17}, {16,16,16,16,16,16,31},
    {17,27,21,21,17,17,17}, {17,25,21,19,17,17,17},
    {14,17,17,17,17,17,14}, {30,17,17,30,16,16,16},
    {14,17,17,17,21,18,13}, {30,17,17,30,20,18,17},
    {15,16,16,14,1,1,30},   {31,4,4,4,4,4,4},
    {17,17,17,17,17,17,14}, {17,17,17,17,17,10,4},
    {17,17,17,21,21,21,10}, {17,17,10,4,10,17,17},
    {17,17,10,4,4,4,4},    {31,1,2,4,8,16,31},
};
static const uint8_t s_digits[10][7] = {
    {14,17,19,21,25,17,14}, {4,12,4,4,4,4,14},
    {14,17,1,2,4,8,31},    {30,1,1,14,1,1,30},
    {2,6,10,18,31,2,2},    {31,16,16,30,1,1,30},
    {14,16,16,30,17,17,14}, {31,1,2,4,8,8,8},
    {14,17,17,14,17,17,14}, {14,17,17,15,1,1,14},
};

typedef struct {
    uint16_t x;
    uint16_t y;
    bool start;
} trail_point_t;

typedef struct {
    trail_point_t points[TRAIL_LENGTH];
    unsigned next;
    unsigned count;
} trail_t;

static struct {
    bool paused, any_down, hide_stats;
    unsigned speed_index;
    int64_t last_us;
    int64_t animation_us;
    uint32_t last_sample;
    bool down[TOUCH_MAX_POINTS];
    trail_t trails[TOUCH_MAX_POINTS];
} s_ui;

/* Only the 480-wide stress renderer changes this mask. Keep all touch
 * coordinates in logical pixels and apply the permutation at the store. */
static unsigned s_xor;
static void pixel(uint16_t *fb, int w, int h, int x, int y, uint16_t color)
{
    if (x >= 0 && x < w && y >= 0 && y < h) {
        fb[(size_t)y * w + (x ^ s_xor)] = color;
    }
}

static void rectangle(uint16_t *fb, int w, int h, int x, int y,
                       int rw, int rh, uint16_t color)
{
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + rw > w ? w : x + rw;
    int y1 = y + rh > h ? h : y + rh;
    for (int row = y0; row < y1; ++row) {
        if (x1 <= x0) continue;
        uint16_t *base = fb + (size_t)row * w;
        int left = x0, right = x1;
        /* A solid group is invariant. Only its partial edges need remapping. */
        if (s_xor) {
            while (left < right && (left & 3)) {
                base[left ^ 3] = color;
                ++left;
            }
            while (left < right && (right & 3)) base[(--right) ^ 3] = color;
            if (left == right) continue;
        }
        uint16_t *dst = base + left;
        int n = right - left;
        if ((uintptr_t)dst & 2) {
            *dst++ = color;
            --n;
        }
        uint32_t pair = color | ((uint32_t)color << 16);
        while (n >= 2) {
            memcpy(dst, &pair, sizeof(pair));
            dst += 2;
            n -= 2;
        }
        if (n) *dst = color;
    }
}

static void line(uint16_t *fb, int w, int h, int x0, int y0,
                 int x1, int y1, uint16_t color)
{
    int dx = abs(x1 - x0);
    int sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0);
    int sy = y0 < y1 ? 1 : -1;
    int error = dx + dy;
    while (true) {
        pixel(fb, w, h, x0, y0, color);
        if (x0 == x1 && y0 == y1) break;
        int twice = 2 * error;
        if (twice >= dy) { error += dy; x0 += sx; }
        if (twice <= dx) { error += dx; y0 += sy; }
    }
}

static void circle(uint16_t *fb, int w, int h, int cx, int cy,
                   int radius, uint16_t color)
{
    for (int y = -radius; y <= radius; ++y) {
        for (int x = -radius; x <= radius; ++x) {
            if (x * x + y * y <= radius * radius) {
                pixel(fb, w, h, cx + x, cy + y, color);
            }
        }
    }
}

static uint8_t glyph_row(char ch, int row)
{
    if (ch >= 'a' && ch <= 'z') ch -= 'a' - 'A';
    if (ch >= 'A' && ch <= 'Z') return s_letters[ch - 'A'][row];
    if (ch >= '0' && ch <= '9') return s_digits[ch - '0'][row];
    switch (ch) {
    case '%': {
        static const uint8_t percent[7] = {17,2,2,4,8,8,17};
        return percent[row];
    }
    case '.': return row == 6 ? 4 : 0;
    case ':': return row == 2 || row == 5 ? 4 : 0;
    case '-': return row == 3 ? 14 : 0;
    case '+': return row == 3 ? 14 : (row >= 2 && row <= 4 ? 4 : 0);
    case '/': return 1U << (row < 5 ? row : 4);
    case '=': return row == 2 || row == 4 ? 31 : 0;
    case '?': {
        static const uint8_t mark[7] = {14,17,1,2,4,0,4};
        return mark[row];
    }
    default: return 0;
    }
}

static void text(uint16_t *fb, int w, int h, int x, int y,
                 const char *value, int scale, uint16_t color)
{
    while (*value && x + 5 * scale <= w) {
        for (int row = 0; row < 7; ++row) {
            uint8_t bits = glyph_row(*value, row);
            for (int col = 0; col < 5; ++col) {
                if (bits & (1U << (4 - col))) {
                    rectangle(fb, w, h, x + col * scale, y + row * scale,
                              scale, scale, color);
                }
            }
        }
        x += 6 * scale;
        ++value;
    }
}

#if CONFIG_LCD_STRESS_TEST
static bool s_pixel_fix;
enum { BARS_BUTTON = 11, RATE_BUTTON = 10, SD_BUTTON = 8, MIC_BUTTON = 9, TEST_TOP = 464, TEST_END = 530, PIX_BUTTON = 7, PIX_LEFT = 370, PIX_TOP = 62, PIX_BOTTOM = 100 };

static bool s_toggle_rate;
bool ui_test_take_rate_toggle(void)
{
    bool toggle = s_toggle_rate;
    s_toggle_rate = false;
    return toggle;
}

static bool s_edge_test;

void ui_test_set_edges(bool enabled)
{
    s_edge_test = enabled;
    printf("LCD edge ruler=%d top=cyan bottom=red steps=1px\n", enabled);
}

/* Each successive 24-pixel column reaches one row farther into the
 * image. A wrapped line carries the opposite edge's colour and ruler. */
static void edge_ruler(uint16_t *fb, int w, int h)
{
    static const uint16_t colors[] = {0xf800, 0x07e0, 0x001f};
    static const char *names[] = {"RED", "GREEN", "BLUE"};
    for (int i = 0; i < 3; ++i) {
        rectangle(fb, w, h, 160 * i, 170, 160, 48, colors[i]);
        rectangle(fb, w, h, 160 * i, 218, 160, 30, BLACK);
        text(fb, w, h, 160 * i + 80 - 6 * strlen(names[i]), 226, names[i], 2, 0xffff);
    }
    for (int i = 0; i < 2; ++i) {
        const int label_y = i ? h - 38 : 21;
        const uint16_t color = i ? RGB(255, 32, 32) : RGB(0, 255, 255);
        rectangle(fb, w, h, 0, i ? h - 42 : 0, w, 42, BLACK);
        for (int j = 0; j < 20; ++j) {
            const int rows = j + 1;
            rectangle(fb, w, h, j * 24, i ? h - rows : 0, 24, rows, color);
        }
        text(fb, w, h, 8, label_y, i ? "BOTTOM Y853" : "TOP Y000", 2, color);
        text(fb, w, h, 240, label_y, "1 TO 20 LINES", 2, INK);
    }
}

void ui_test_set_pixel_fix(bool enabled)
{
    s_pixel_fix = enabled;
    printf("CONTROL pix %s\n", enabled ? "fix" : "raw");
}

#endif

static int button_at(uint16_t x, uint16_t y, int w, int h)
{
#if CONFIG_LCD_STRESS_TEST
#if CONFIG_LCD_STRESS_AUDIO
    if (!s_ui.hide_stats && x >= w / 2 + 4 && y < 62) return 5;
#endif
#if CONFIG_LCD_STRESS_CAMERA
    if (!s_ui.hide_stats && x < w / 2 - 4 && y < 62) return 6;
#endif
    if (!s_ui.hide_stats && x < 130 && y >= PIX_TOP && y < PIX_BOTTOM) return RATE_BUTTON;
    if (!s_ui.hide_stats && x >= 264 && x < PIX_LEFT - 4 && y >= PIX_TOP && y < PIX_BOTTOM) return BARS_BUTTON;
    if (!s_ui.hide_stats && x >= PIX_LEFT && y >= PIX_TOP && y < PIX_BOTTOM) return PIX_BUTTON;
    if (!s_ui.hide_stats && y >= TEST_TOP && y < TEST_END) {
        if (x >= 6 && x < 266) return SD_BUTTON;
#if CONFIG_LCD_STRESS_AUDIO
        if (x >= 274 && x < 474) return MIC_BUTTON;
#endif
    }
    int slot = w / 5;
    if (y >= h - 92 && y < h - 14 && x % slot >= 3 && x % slot < slot - 3 &&
        (!s_ui.hide_stats || x / slot == 4)) return x / slot;
    return -1;
#else
    const int top = h - 80;
    const int gap = 12;
    const int width = (w - gap * 4) / 3;
    if (y < top || y >= top + 56) return -1;
    for (int i = 0; i < 3; ++i) {
        int left = gap + i * (width + gap);
        if (x >= left && x < left + width) return i;
    }
    return -1;
#endif
}

static void process_touch(const touch_snapshot_t *sample, int w, int h)
{
    if (!sample->valid || sample->sample_seq == s_ui.last_sample) {
        return; /* Bad packets must not manufacture release/press button edges. */
    }
    s_ui.last_sample = sample->sample_seq;
    bool down[TOUCH_MAX_POINTS] = {false};
    bool action_taken = false;
    for (uint8_t i = 0; i < sample->count && i < TOUCH_MAX_POINTS; ++i) {
        const touch_point_t *p = &sample->points[i];
        if (p->id >= TOUCH_MAX_POINTS || p->x >= w || p->y >= h) continue;
        down[p->id] = true;
        int button = button_at(p->x, p->y, w, h);
        if (!s_ui.down[p->id] && button >= 0 && !action_taken) {
#if CONFIG_LCD_STRESS_TEST
            if (button == 4) s_ui.hide_stats = !s_ui.hide_stats;
            else if (button == SD_BUTTON) sd_stress_toggle();
            else if (button == RATE_BUTTON) s_toggle_rate = true;
            else if (button == BARS_BUTTON) ui_test_set_edges(!s_edge_test);
            else if (button == PIX_BUTTON) ui_test_set_pixel_fix(!s_pixel_fix);
#if CONFIG_LCD_STRESS_AUDIO
            else if (button == MIC_BUTTON) mic_stress_toggle();
            else if (button == 5) audio_stress_toggle();
#endif
#if CONFIG_LCD_STRESS_CAMERA
            else if (button == 6) stress_camera_toggle();
#endif
            else stress_select((load_mode_t)button);
            if (button == LOAD_CLEAR) memset(s_ui.trails, 0, sizeof(s_ui.trails));
#else
            if (button == 0) s_ui.paused = !s_ui.paused;
            if (button == 1) memset(s_ui.trails, 0, sizeof(s_ui.trails));
            if (button == 2) s_ui.speed_index = (s_ui.speed_index + 1) % 3;
#endif
            action_taken = true;
        }
        if (button >= 0) continue;
        trail_t *trail = &s_ui.trails[p->id];
        unsigned previous = (trail->next + TRAIL_LENGTH - 1) % TRAIL_LENGTH;
        if (!s_ui.down[p->id] || !trail->count ||
            trail->points[previous].x != p->x || trail->points[previous].y != p->y) {
            trail->points[trail->next] = (trail_point_t) {
                .x = p->x, .y = p->y, .start = !s_ui.down[p->id],
            };
            trail->next = (trail->next + 1) % TRAIL_LENGTH;
            if (trail->count < TRAIL_LENGTH) ++trail->count;
        }
    }
    s_ui.any_down = sample->count != 0;
    memcpy(s_ui.down, down, sizeof(down));
}

static int bounce(int64_t us, int low, int high, int64_t period_us)
{
    int64_t phase = us % period_us;
    int64_t half = period_us / 2;
    int64_t triangle = phase < half ? phase : period_us - phase;
    return low + (int)((high - low) * triangle / half);
}

typedef enum {
    COUNTER_NONE,
    COUNTER_ADD,
    COUNTER_CLEAR,
} counter_action_t;

typedef struct {
    int x, y, width, height;
} counter_rect_t;

typedef struct {
    uint32_t count;
    uint32_t sequence;
    bool held;
    counter_action_t pressed;
} counter_state_t;

static counter_state_t s_counter;
static bool s_counter_test_ok;

/* The drawing and hit test deliberately share these exact rectangles. */
static counter_rect_t counter_button(counter_action_t action, int w, int h)
{
    return (counter_rect_t) {
        .x = 24, .y = h * (action == COUNTER_ADD ? 400 : 574) / 854,
        .width = w - 48, .height = h * (action == COUNTER_ADD ? 148 : 84) / 854,
    };
}

static counter_action_t counter_hit(uint16_t x, uint16_t y, int w, int h)
{
    for (counter_action_t action = COUNTER_ADD; action <= COUNTER_CLEAR; ++action) {
        counter_rect_t r = counter_button(action, w, h);
        if (x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height) {
            return action;
        }
    }
    return COUNTER_NONE;
}

static counter_action_t counter_input(counter_state_t *state,
                                      const touch_snapshot_t *sample, int w, int h)
{
    if (!sample->valid || sample->count > TOUCH_MAX_POINTS ||
        sample->sample_seq == state->sequence) return COUNTER_NONE;
    for (unsigned i = 0; i < sample->count; ++i) {
        if (sample->points[i].id >= TOUCH_MAX_POINTS ||
            sample->points[i].x >= w || sample->points[i].y >= h) return COUNTER_NONE;
    }
    state->sequence = sample->sample_seq;
    if (!sample->count) {
        state->held = false;
        state->pressed = COUNTER_NONE;
        return COUNTER_NONE;
    }
    if (state->held) return COUNTER_NONE;
    state->held = true;
    for (unsigned i = 0; i < sample->count; ++i) {
        counter_action_t action = counter_hit(sample->points[i].x, sample->points[i].y, w, h);
        if (action != COUNTER_NONE) {
            state->pressed = action;
            if (action == COUNTER_CLEAR) state->count = 0;
            else if (state->count < UINT32_MAX) ++state->count;
            return action; /* One action per contact group, including multitouch. */
        }
    }
    return COUNTER_NONE;
}

static bool counter_self_test(void)
{
    counter_state_t state = {0};
    touch_snapshot_t sample = {.valid = true, .sample_seq = 1, .count = 1};
    sample.points[0] = (touch_point_t) {.x = 240, .y = 450};
    if (counter_input(&state, &sample, 480, 854) != COUNTER_ADD || state.count != 1) return false;
    if (counter_input(&state, &sample, 480, 854) != COUNTER_NONE) return false;
    ++sample.sample_seq;
    counter_input(&state, &sample, 480, 854); /* held */
    sample.valid = false;
    sample.count = 0;
    ++sample.sample_seq;
    counter_input(&state, &sample, 480, 854); /* CRC failure/stale is not release */
    sample.valid = true;
    sample.count = 1;
    ++sample.sample_seq;
    counter_input(&state, &sample, 480, 854);
    if (state.count != 1 || !state.held) return false;
    sample.count = 0;
    ++sample.sample_seq;
    counter_input(&state, &sample, 480, 854);
    sample.count = 2;
    sample.points[1] = (touch_point_t) {.id = 1, .x = 240, .y = 600};
    ++sample.sample_seq;
    counter_input(&state, &sample, 480, 854); /* ADD and CLEAR together: one action */
    if (state.count != 2 || state.pressed != COUNTER_ADD) return false;
    sample.count = 0;
    ++sample.sample_seq;
    counter_input(&state, &sample, 480, 854);
    sample.count = 1;
    sample.points[0].x = 0;
    ++sample.sample_seq;
    counter_input(&state, &sample, 480, 854);
    sample.points[0].x = 240;
    ++sample.sample_seq;
    counter_input(&state, &sample, 480, 854); /* outside drag into ADD */
    sample.points[0].y = 600;
    ++sample.sample_seq;
    counter_input(&state, &sample, 480, 854); /* drag into CLEAR also does nothing */
    if (state.count != 2) return false;
    sample.count = 0;
    ++sample.sample_seq;
    counter_input(&state, &sample, 480, 854);
    sample.count = 1;
    ++sample.sample_seq;
    if (counter_input(&state, &sample, 480, 854) != COUNTER_CLEAR || state.count != 0) return false;
    ++sample.sample_seq;
    if (counter_input(&state, &sample, 480, 854) != COUNTER_NONE) return false;
    sample.count = 0;
    ++sample.sample_seq;
    counter_input(&state, &sample, 480, 854);
    sample.count = 1;
    sample.points[0].y = 450;
    state.count = UINT32_MAX;
    ++sample.sample_seq;
    counter_input(&state, &sample, 480, 854);
    if (state.count != UINT32_MAX) return false;
    /* Invalid bounds/count/ID cannot release a held press. */
    sample.points[0].x = 480;
    ++sample.sample_seq;
    counter_input(&state, &sample, 480, 854);
    sample.count = TOUCH_MAX_POINTS + 1;
    ++sample.sample_seq;
    counter_input(&state, &sample, 480, 854);
    sample.count = 1;
    sample.points[0] = (touch_point_t) {.id = TOUCH_MAX_POINTS, .x = 240, .y = 450};
    ++sample.sample_seq;
    counter_input(&state, &sample, 480, 854);
    if (!state.held || state.count != UINT32_MAX) return false;
    for (counter_action_t action = COUNTER_ADD; action <= COUNTER_CLEAR; ++action) {
        counter_rect_t r = counter_button(action, 480, 854);
        if (counter_hit(r.x, r.y, 480, 854) != action ||
            counter_hit(r.x + r.width - 1, r.y + r.height - 1, 480, 854) != action ||
            counter_hit(r.x - 1, r.y, 480, 854) != COUNTER_NONE ||
            counter_hit(r.x + r.width, r.y, 480, 854) != COUNTER_NONE ||
            counter_hit(r.x, r.y + r.height, 480, 854) != COUNTER_NONE) return false;
    }
    state.sequence = UINT32_MAX;
    sample = (touch_snapshot_t) {.valid = true, .sample_seq = 0};
    counter_input(&state, &sample, 480, 854);
    return !state.held && state.sequence == 0;
}

static const char *counter_status(const touch_snapshot_t *sample,
                                  const touch_init_status_t *tp)
{
    if (!s_counter_test_ok) return "UI SELF TEST FAILED";
    if (!tp->probe_attempted) return "INITIALIZING TOUCH";
    if (!tp->address_acked) return "NO I2C RESPONSE";
    if (!sample->ready) {
        if (tp->error == ESP_ERR_INVALID_RESPONSE &&
            (tp->failed_stage == TOUCH_IO_ADDRESS || tp->failed_stage == TOUCH_IO_RECEIVE)) {
            return "I2C NACK - NOT READY";
        }
        if (tp->capabilities_read && !tp->identity_trusted) return "IDENTITY UNTRUSTED";
        return "TOUCH NOT READY";
    }
    if (!tp->identity_trusted) return "IDENTITY UNTRUSTED";
    if (!sample->valid) {
        if (sample->last_error == ESP_ERR_INVALID_CRC) return "CHECKSUM ERROR";
        if (sample->last_error == ESP_ERR_INVALID_RESPONSE && sample->transfer_error) return "I2C NACK";
        if (sample->last_error != ESP_OK) return "TOUCH DATA ERROR";
        return sample->sample_seq ? "STALE - NO NEW DATA" : "WAITING FOR REPORT";
    }
    return sample->count ? "TOUCH DOWN" : "TOUCH READY";
}

static void render_counter(uint16_t *fb, int w, int h,
                            const touch_snapshot_t *sample,
                            const ui_test_metrics_t *metrics)
{
    const uint16_t paper = RGB(255, 255, 255), ink = RGB(20, 31, 49);
    const uint16_t muted = RGB(83, 97, 116), blue = RGB(22, 88, 184);
    const uint16_t rule = RGB(207, 214, 224);
    counter_action_t action = s_counter_test_ok ? counter_input(&s_counter, sample, w, h) : COUNTER_NONE;
    if (action != COUNTER_NONE) {
        ESP_LOGI("ui_test", "real touch action=%s count=%lu seq=%lu", action == COUNTER_ADD ? "ADD" : "CLEAR",
                 (unsigned long)s_counter.count, (unsigned long)sample->sample_seq);
    }
    rectangle(fb, w, h, 0, 0, w, h, paper);
    text(fb, w, h, 24, 28, "TOUCH TEST", 4, ink);
    text(fb, w, h, w - 60, 36, "S31", 2, muted);
    rectangle(fb, w, h, 24, 88, w - 48, 2, rule);
    text(fb, w, h, 24, 110, counter_status(sample, &metrics->touch_status), 3, ink);
    text(fb, w, h, 24, 166, "COUNT", 2, muted);
    char label[80];
    snprintf(label, sizeof(label), "%lu", (unsigned long)s_counter.count);
    int scale = 10;
    while (scale > 2 && (int)strlen(label) * 6 * scale > w - 48) --scale;
    text(fb, w, h, (w - (int)strlen(label) * 6 * scale) / 2, 210, label, scale, ink);
    if (sample->valid && sample->count) {
        snprintf(label, sizeof(label), "X %u  Y %u  ID %u", sample->points[0].x,
                 sample->points[0].y, sample->points[0].id);
    } else {
        snprintf(label, sizeof(label), "NO ACTIVE TRUSTED TOUCH");
    }
    text(fb, w, h, 24, 316, label, 2, ink);
    snprintf(label, sizeof(label), "POINTS %u  SEQ %lu", sample->valid ? sample->count : 0,
             (unsigned long)sample->sample_seq);
    text(fb, w, h, 24, 348, label, 2, muted);
    for (counter_action_t button = COUNTER_ADD; button <= COUNTER_CLEAR; ++button) {
        counter_rect_t r = counter_button(button, w, h);
        /* Losing data clears visual feedback only, never the logical held latch. */
        bool down = sample->valid && sample->count && s_counter.pressed == button;
        uint16_t fill = button == COUNTER_ADD ? (down ? ink : blue) : (down ? ink : paper);
        rectangle(fb, w, h, r.x, r.y, r.width, r.height, ink);
        rectangle(fb, w, h, r.x + 2, r.y + 2, r.width - 4, r.height - 4, fill);
        const char *title = button == COUNTER_ADD ? "+1" : "CLEAR";
        int size = button == COUNTER_ADD ? 10 : 4;
        text(fb, w, h, (w - (int)strlen(title) * 6 * size) / 2,
             r.y + (r.height - 7 * size) / 2, title, size,
             button == COUNTER_ADD || down ? paper : ink);
    }
    text(fb, w, h, 24, h - 174, "ONE PRESS = ONE ACTION", 2, muted);
    rectangle(fb, w, h, 24, h - 142, w - 48, 1, rule);
    const touch_init_status_t *tp = &metrics->touch_status;
    snprintf(label, sizeof(label), "I2C 55 %s  ERRORS %lu", !tp->probe_attempted ? "INIT" : tp->address_acked ? "ACK" : "NO ACK",
             (unsigned long)sample->errors);
    text(fb, w, h, 24, h - 124, label, 2, ink);
    if (tp->status_valid && tp->capabilities_read) snprintf(label, sizeof(label), "LAST STATUS %02X  F0 %02X", tp->status, tp->capabilities);
    else if (tp->status_valid) snprintf(label, sizeof(label), "LAST STATUS %02X  F0 UNREAD", tp->status);
    else snprintf(label, sizeof(label), "STATUS UNREAD  F0 UNREAD");
    text(fb, w, h, 24, h - 100, label, 2, muted);
    snprintf(label, sizeof(label), "STOP %04X ERR %03X %s", tp->failed_register, (unsigned)tp->error,
             tp->failed_stage == TOUCH_IO_ADDRESS ? "ADDR" : tp->failed_stage == TOUCH_IO_RECEIVE ? "RX" : "CHECK");
    text(fb, w, h, 24, h - 76, label, 2, muted);
    snprintf(label, sizeof(label), "VSYNC %.1F HZ  UI %.1F FPS", (double)metrics->vsync_hz, (double)metrics->ui_fps);
    text(fb, w, h, 24, h - 52, label, 2, muted);
    text(fb, w, h, 24, h - 28, "RGB565 480X854  NO RF", 2, muted);
    if (sample->valid) {
        for (unsigned i = 0; i < sample->count && i < TOUCH_MAX_POINTS; ++i) {
            const touch_point_t *p = &sample->points[i];
            line(fb, w, h, p->x - 12, p->y, p->x + 12, p->y, ink);
            line(fb, w, h, p->x, p->y - 12, p->x, p->y + 12, ink);
            circle(fb, w, h, p->x, p->y, 4, paper);
            circle(fb, w, h, p->x, p->y, 2, blue);
        }
    }
}

void ui_test_static_pattern(uint16_t *fb, int w, int h)
{
    if (!fb || w < 240 || h < 480) return;
    const uint16_t white = RGB(255, 255, 255);
    rectangle(fb, w, h, 0, 0, w, h, BLACK);
    rectangle(fb, w, h, 1, 1, w - 2, 1, white);
    rectangle(fb, w, h, 1, h - 2, w - 2, 1, white);
    rectangle(fb, w, h, 1, 1, 1, h - 2, white);
    rectangle(fb, w, h, w - 2, 1, 1, h - 2, white);
    text(fb, w, h, 24, 40, "STATIC LCD TEST", 3, white);
    text(fb, w, h, 24, 100, "LEFT L", 3, white);
    text(fb, w, h, w - 150, 160, "R 123", 3, white);
    text(fb, w, h, 24, 230, "ABC 012345", 4, white);
    for (int x = 24; x < w - 24; x += 8) rectangle(fb, w, h, x, 320, 1, 100, white);
    rectangle(fb, w, h, 24, h - 310, w - 48, 1, white);
    rectangle(fb, w, h, w / 2, h - 360, 1, 100, white);
    text(fb, w, h, 24, h - 210, "NO CPU REDRAW", 3, white);
    text(fb, w, h, 24, h - 150, "BOTH FRAMES SAME", 2, white);
#if CONFIG_LCD_STATIC_HOLD_ONLY
    text(fb, w, h, 24, h - 90, "STATIC HOLD - TP OFF", 2, white);
#else
    text(fb, w, h, 24, h - 90, "THEN TOUCH COUNTER", 2, white);
#endif
}

void ui_test_init(void)
{
    memset(&s_ui, 0, sizeof(s_ui));
    memset(&s_counter, 0, sizeof(s_counter));
    s_counter_test_ok = counter_self_test();
    ESP_LOGI("ui_test", "counter input self-test %s", s_counter_test_ok ? "PASS" : "FAILED");
}

#if CONFIG_LCD_STRESS_TEST
/* One repeated RGB565 ramp in internal RAM. Shift the source per row
 * instead of evaluating colour interpolation for 409920 pixels per frame. */
enum { RAMP_PERIOD = 768, RAMP_WIDTH = 480 };
static _Alignas(4) uint16_t s_ramp[4][RAMP_PERIOD + RAMP_WIDTH];
static void animate_screen(uint16_t *fb, int w, int h, int64_t now)
{
    static const uint8_t colors[][3] = {
        {8, 33, 96}, {0, 143, 237}, {4, 222, 201}, {9, 95, 118},
        {57, 31, 139}, {183, 52, 213}, {247, 75, 112}, {255, 167, 45},
        {8, 33, 96},
    };
    /* Prepack the four possible phases so the hot path stays one memcpy
     * per row, even when the animation moves by just one pixel. */
    static int cached_mask = -1;
    if (cached_mask != (int)s_xor) {
        for (unsigned k = 0; k < 4; ++k) {
            for (unsigned j = 0; j < RAMP_PERIOD + RAMP_WIDTH; ++j) {
                int i = ((j ^ s_xor) + k) % RAMP_PERIOD;
                const uint8_t *a = colors[i / 96], *b = colors[i / 96 + 1];
                int t = i % 96;
                int r = a[0] + (b[0] - a[0]) * t / 96;
                int g = a[1] + (b[1] - a[1]) * t / 96;
                int blue = a[2] + (b[2] - a[2]) * t / 96;
                s_ramp[k][j] = t == 0 ? 0xffff : t == 1 ? BLACK : RGB(r, g, blue);
            }
        }
        cached_mask = s_xor;
    }
    int phase = (now / 6000) % RAMP_PERIOD;
    for (int y = 0; y < h; ++y) {
        int offset = (RAMP_PERIOD - phase + y / 2) % RAMP_PERIOD;
        memcpy(fb + y * w, s_ramp[offset & 3] + (offset & ~3), RAMP_WIDTH * sizeof(uint16_t));
    }
    /* A full-height bar reveals tearing. Fine horizontal rulings travel in
     * the other direction and make dropped/repeated scan lines visible. */
    for (int y = 63 - (now / 12000) % 64; y < h; y += 64) {
        line(fb, w, h, 0, y, w - 1, y, BLACK);
        line(fb, w, h, 0, y + 1, w - 1, y + 1, 0xffff);
    }
    int x = bounce(now, 5, w - 6, 3000000);
    rectangle(fb, w, h, x - 4, 0, 9, h, BLACK);
    rectangle(fb, w, h, x - 2, 0, 5, h, 0xffff);
}

static void hud_text(uint16_t *fb, int w, int h, int x, int y, const char *label, int scale, uint16_t color)
{
    rectangle(fb, w, h, x - 6, y - 5, strlen(label) * 6 * scale + 10, 7 * scale + 10, RGB(6, 16, 30));
    text(fb, w, h, x, y, label, scale, color);
}

static void render_stress(uint16_t *fb, int w, int h, const touch_snapshot_t *sample,
                          const ui_test_metrics_t *m, int64_t now)
{
    const stress_view_t *v = stress_view();
    const stress_stats_t *t = &v->tp;
    const uint16_t bg = RGB(10, 20, 34), tile = RGB(25, 43, 62);
    const uint16_t aqua = RGB(76, 233, 202), warn = RGB(255, 166, 83), red = RGB(255, 99, 103);
    static const char *labels[] = {"BASE", "CPU", "CPU+RAM", "CLEAR", "HUD"};
    char buf[96];
    touch_snapshot_t event;
    while (stress_pop(&event)) process_touch(&event, w, h);

    s_xor = s_pixel_fix ? 3 : 0;
    animate_screen(fb, w, h, now);
#if CONFIG_LCD_STRESS_CAMERA
    preview_status_t cam = {0};
    if (v->running) cam = stress_camera_draw(fb + 170 * w, now, s_pixel_fix);
    static int64_t rate_time;
    static uint32_t last_frames;
    static float camera_rate;
    if (now - rate_time >= 1000000) {
        camera_rate = (cam.frames - last_frames) * 1000000.0f / (now - rate_time);
        rate_time = now;
        last_frames = cam.frames;
    }
#endif
    if (!s_ui.hide_stats) {
#if CONFIG_LCD_STRESS_CAMERA
        bool stale = cam.phase == CAM_LIVE && now - cam.last_frame_us >= 1000000;
        bool fault = cam.phase == CAM_FAILED || stale || cam.error != ESP_OK;
        if (fault) snprintf(buf, sizeof(buf), "CAM ERR %X", (unsigned)cam.error);
        else if (cam.phase == CAM_LIVE) snprintf(buf, sizeof(buf), "CAM ON %.1f FPS", (double)camera_rate);
        else snprintf(buf, sizeof(buf), "%s", cam.phase == CAM_CONFIG ? "CAM BUSY" :
                      cam.phase == CAM_OFF ? "CAM OFF" : "CAM WAIT");
        rectangle(fb, w, h, 6, 5, 230, 54, fault ? red : cam.phase == CAM_LIVE ? aqua : tile);
        text(fb, w, h, 121 - (int)strlen(buf) * 6, 25, buf, 2, fault || cam.phase == CAM_LIVE ? bg : INK);
#else
        hud_text(fb, w, h, 16, 18, "S31 STRESS", 3, INK);
#endif
#if CONFIG_LCD_STRESS_AUDIO
        static const char *sounds[] = {"SND WAIT", "SND BUSY", "SND ON", "SND OFF", "SND ERR"};
        sound_state_t sound = audio_stress_state();
        rectangle(fb, w, h, 244, 5, 230, 54, sound == SOUND_PLAY ? aqua : sound == SOUND_ERROR ? red : tile);
        text(fb, w, h, 359 - (int)strlen(sounds[sound]) * 6, 25, sounds[sound], 2,
             sound == SOUND_PLAY || sound == SOUND_ERROR ? bg : INK);
#endif
        snprintf(buf, sizeof(buf), "VS%.1f UI%.1f", (double)m->vsync_hz, (double)m->ui_fps);
        hud_text(fb, w, h, 16, 69, buf, 3, aqua);
        rectangle(fb, w, h, 16, 92, 105, 2, aqua);
        snprintf(buf, sizeof(buf), "%lus", (unsigned long)v->seconds);
        hud_text(fb, w, h, 268, 73, buf, strlen(buf) > 7 ? 1 : 2, INK);
        /* Tap the uptime / mini primaries to inspect both axes and colours. */
        rectangle(fb, w, h, 268, 92, 30, 5, 0xf800);
        rectangle(fb, w, h, 298, 92, 30, 5, 0x07e0);
        rectangle(fb, w, h, 328, 92, 30, 5, 0x001f);
        rectangle(fb, w, h, PIX_LEFT, PIX_TOP, w - PIX_LEFT - 6, PIX_BOTTOM - PIX_TOP - 3,
                  s_pixel_fix ? aqua : warn);
        text(fb, w, h, PIX_LEFT + 10, 72, s_pixel_fix ? "PIX FIX" : "PIX RAW", 2, bg);
        snprintf(buf, sizeof(buf), "CPU0 %3u%%  CPU1 %3u%%  DRAW %4.1f MS", v->cpu[0], v->cpu[1], (double)m->compose_ms);
        hud_text(fb, w, h, 16, 103, v->load_failed ? "LOAD TASK OR PSRAM FAILED" : buf, 2, v->load_failed ? red : INK);
        snprintf(buf, sizeof(buf), "LATE %lu  MAX %.2f MS  STALL %lu", (unsigned long)v->vs_late,
                 v->vs_max_us / 1000.0, (unsigned long)v->stalls);
        hud_text(fb, w, h, 16, 129, buf, 2, v->vs_late || v->stalls ? warn : MUTED);

        sd_stress_stats_t sd = sd_stress_stats();
        static const char *phases[] = {"OFF", "MOUNT", "WRITE", "READ", "STOP", "ERR"};
        uint16_t sd_color = sd.phase == SD_FAILED ? red : sd.phase == SD_IDLE ? INK : aqua;
        rectangle(fb, w, h, 6, TEST_TOP, 260, TEST_END - TEST_TOP, tile);
        if (sd.failure) snprintf(buf, sizeof(buf), "SD ERR %s", sd.failure);
        else snprintf(buf, sizeof(buf), "SD %s  N%u E%u", phases[sd.phase], sd.rounds, sd.errors);
        text(fb, w, h, 16, TEST_TOP + 10, buf, 2, sd_color);
        snprintf(buf, sizeof(buf), "W%.2f R%.2f MB/S", (double)sd.write_mbs, (double)sd.read_mbs);
        text(fb, w, h, 16, TEST_TOP + 37, buf, 2, INK);
#if CONFIG_LCD_STRESS_AUDIO
        mic_stats_t mic = mic_stress_stats();
        rectangle(fb, w, h, 274, TEST_TOP, 200, TEST_END - TEST_TOP, tile);
        if (mic.active) {
            snprintf(buf, sizeof(buf), "MIC %d DB", mic.rms_db);
            text(fb, w, h, 286, TEST_TOP + 8, buf, 2, aqua);
            snprintf(buf, sizeof(buf), "PK %d CLIP %u", mic.peak_db, mic.clips > 999 ? 999 : mic.clips);
            text(fb, w, h, 286, TEST_TOP + 30, buf, 2, mic.clips ? warn : INK);
            rectangle(fb, w, h, 286, TEST_TOP + 52, 176, 6, bg);
            rectangle(fb, w, h, 286, TEST_TOP + 52, (mic.rms_db + 96) * 176 / 96, 6,
                      mic.peak_db >= -2 ? red : aqua);
        } else {
            text(fb, w, h, 332, TEST_TOP + 25, mic.failed ? "MIC ERR" : "MIC OFF", 2,
                 mic.failed ? red : INK);
        }
#endif
        bool silent = t->last_ok_us && now - t->last_ok_us > 2500000;
        bool gap = sample->sampled_us && now - sample->sampled_us >= 100000 && s_ui.any_down;
        const char *state = !v->running ? "TP INIT" : !sample->ready ? "TP OFF" :
                            silent ? "NO READ" : t->status ? "TP ERR" : gap ? "TP GAP" : sample->count ? "TOUCH" : "READY";
        snprintf(buf, sizeof(buf), "%s  %u PT  %lu HZ", state, sample->count, (unsigned long)v->report_hz);
        hud_text(fb, w, h, 16, 547, buf, 3, !sample->ready || silent || t->status ? red : gap ? warn : aqua);
        if (v->running && !sample->ready) {
            snprintf(buf, sizeof(buf), "INIT ERR 0X%X REG 0X%04X ACK %d", (unsigned)m->touch_status.error,
                     m->touch_status.failed_register, m->touch_status.address_acked);
        } else if (sample->valid && sample->count) {
            snprintf(buf, sizeof(buf), "ID %u  X %3u  Y %3u   IRQ %lu", sample->points[0].id,
                     sample->points[0].x, sample->points[0].y, (unsigned long)t->irq);
        } else {
            snprintf(buf, sizeof(buf), "IRQ %lu  RPT %lu  SCAN %d", (unsigned long)t->irq,
                     (unsigned long)t->reports, t->have_scan ? (int)t->scan : -1);
        }
        hud_text(fb, w, h, 16, 581, buf, 2, t->scan_same >= 2 ? warn : INK);
        snprintf(buf, sizeof(buf), "DOWN %lu  UP %lu  GAP %lu", (unsigned long)t->downs,
                 (unsigned long)t->ups, (unsigned long)t->gaps);
        hud_text(fb, w, h, 16, 606, buf, 2, t->gaps ? warn : INK);
        snprintf(buf, sizeof(buf), "BAD %lu CRC %lu QDROP %lu MAX %luMS", (unsigned long)t->bad,
                 (unsigned long)t->crc, (unsigned long)t->dropped, (unsigned long)t->max_gap_ms);
        hud_text(fb, w, h, 16, 631, buf, 2, t->bad || t->dropped ? red : MUTED);

        snprintf(buf, sizeof(buf), "RETRY %lu  OK %lu  FAIL %lu", (unsigned long)t->retries,
                 (unsigned long)t->recovered, (unsigned long)t->failed_reports);
        hud_text(fb, w, h, 16, 654, buf, 2, t->failed_reports ? red : t->recovered ? aqua : MUTED);
        snprintf(buf, sizeof(buf), "I2C  TX ERR %lu  RX ERR %lu", (unsigned long)t->tx, (unsigned long)t->rx);
        hud_text(fb, w, h, 16, 677, buf, 2, t->tx || t->rx ? red : INK);
        snprintf(buf, sizeof(buf), "TIMEOUT %lu  WIN %lu  OVER %lu", (unsigned long)t->timeout,
                 (unsigned long)t->window, (unsigned long)t->overrun);
        hud_text(fb, w, h, 16, 700, buf, 2, t->timeout || t->window || t->overrun ? warn : INK);
        snprintf(buf, sizeof(buf), "OK %lu  MAX %lu US  LAST ERR %X", (unsigned long)t->ok,
                 (unsigned long)t->max_io_us, (unsigned)t->last_bus_error);
        hud_text(fb, w, h, 16, 723, buf, 2, silent ? red : MUTED);
        for (int i = 0; i < 5; ++i) {
            int left = i * w / 5, width = w / 5;
            bool active = v->running && i == (int)v->mode;
            rectangle(fb, w, h, left + 3, h - 92, width - 6, 78, active ? aqua : tile);
            text(fb, w, h, left + (width - (int)strlen(labels[i]) * 12) / 2,
                 h - 60, labels[i], 2, active ? bg : i == LOAD_CLEAR ? warn : INK);
        }
    }
    for (unsigned id = 0; id < TOUCH_MAX_POINTS; ++id) {
        const trail_t *tr = &s_ui.trails[id];
        unsigned first = (tr->next + TRAIL_LENGTH - tr->count) % TRAIL_LENGTH;
        for (unsigned i = 0; i < tr->count; ++i) {
            const trail_point_t *p = &tr->points[(first + i) % TRAIL_LENGTH];
            if (!s_ui.hide_stats && (p->y < 158 || p->y > 530)) continue;
            circle(fb, w, h, p->x, p->y, 4, BLACK);
            circle(fb, w, h, p->x, p->y, 3, p->start ? warn : 0xffff);
        }
    }
    for (unsigned i = 0; sample->valid && i < sample->count; ++i) {
        const touch_point_t *p = &sample->points[i];
        circle(fb, w, h, p->x, p->y, 17, BLACK);
        circle(fb, w, h, p->x, p->y, 14, warn);
        snprintf(buf, sizeof(buf), "%u", p->id);
        text(fb, w, h, p->x - 5, p->y - 7, buf, 2, BLACK);
    }
    if (s_ui.hide_stats) return;
    for (int edge = 0; edge < 2; ++edge) {
        int col = edge ? w - 1 : 0, row = edge ? h - 1 : 0;
        line(fb, w, h, col, 0, col, h - 1, INK);
        line(fb, w, h, 0, row, w - 1, row, INK);
    }
}
#endif

void ui_test_render(uint16_t *fb, int w, int h, const touch_snapshot_t *sample,
                    const ui_test_metrics_t *metrics, int64_t now_us)
{
    if (!fb || !sample || !metrics || w < 240 || h < 480) return;
#if CONFIG_LCD_STRESS_TEST
    if (w == 480 && h == 854) {
        render_stress(fb, w, h, sample, metrics, now_us);
        if (s_edge_test) edge_ruler(fb, w, h);
        s_xor = 0;
        return;
    }
#endif
    if (!metrics->camera_enabled) {
        render_counter(fb, w, h, sample, metrics);
        return;
    }
    process_touch(sample, w, h);
    int64_t elapsed = s_ui.last_us ? now_us - s_ui.last_us : 0;
    s_ui.last_us = now_us;
    /* Do not leap across the screen after a debugger pause or I/O stall. */
    if (elapsed > 100000) elapsed = 100000;
    if (!s_ui.paused && elapsed > 0) {
        s_ui.animation_us += elapsed * (1U << s_ui.speed_index);
    }

    rectangle(fb, w, h, 0, 0, w, 180, SURFACE);
    rectangle(fb, w, h, 0, h - 180, w, 180, SURFACE);
    text(fb, w, h, 16, 12, "LCD + TOUCH TEST", 3, INK);
    char value[80];
    snprintf(value, sizeof(value), "VSYNC %5.1F HZ", (double)metrics->vsync_hz);
    text(fb, w, h, 16, 52, value, 2, INK);
    if (metrics->camera_enabled) {
        snprintf(value, sizeof(value), "UI %5.1F FPS   CAM %4.1F FPS",
                 (double)metrics->ui_fps, (double)metrics->camera_fps);
    } else {
        snprintf(value, sizeof(value), "UI %5.1F FPS   STANDALONE", (double)metrics->ui_fps);
    }
    text(fb, w, h, 16, 78, value, 2, INK);
    snprintf(value, sizeof(value), "COMPOSE %4.1F MS  SPEED %uX",
             (double)metrics->compose_ms, 1U << s_ui.speed_index);
    text(fb, w, h, 16, 104, value, 2, MUTED);
    const touch_init_status_t *tp = &metrics->touch_status;
    snprintf(value, sizeof(value), "I2C 0X55 %s",
             !tp->probe_attempted ? "NOT PROBED" : tp->address_acked ? "ACK" : "NO ACK");
    text(fb, w, h, 16, 130, value, 2, INK);
    if (!metrics->camera_enabled) {
        /* Corner targets remain visible without relying on contact color. */
        const int xs[2] = {2, w - 3};
        const int ys[2] = {2, h - 3};
        for (unsigned ix = 0; ix < 2; ++ix) {
            for (unsigned iy = 0; iy < 2; ++iy) {
                int dx = ix ? -10 : 10;
                int dy = iy ? -10 : 10;
                line(fb, w, h, xs[ix], ys[iy], xs[ix] + dx, ys[iy], INK);
                line(fb, w, h, xs[ix], ys[iy], xs[ix], ys[iy] + dy, INK);
            }
        }
    }

    int bar_x = bounce(s_ui.animation_us, 8, w - 88, 1800000);
    rectangle(fb, w, h, 8, 160, w - 16, 4, BLACK);
    rectangle(fb, w, h, bar_x, 156, 80, 12, ACCENT);
    int ball_x = bounce(s_ui.animation_us, 24, w - 24, 2400000);
    int ball_y = bounce(s_ui.animation_us, 210, h - 210, 3200000);
    circle(fb, w, h, ball_x, ball_y, 20, BLACK);
    circle(fb, w, h, ball_x, ball_y, 17, INK);
    circle(fb, w, h, ball_x, ball_y, 14, ACCENT);

    if (metrics->camera_enabled && !metrics->camera_available) {
        rectangle(fb, w, h, 70, h / 2 - 12, w - 140, 24, SURFACE);
        text(fb, w, h, 82, h / 2 - 7, "CAMERA UNAVAILABLE", 2, INK);
    }
    const char *state = !sample->ready ? "TP OFF" :
                        !sample->valid ? "TP WAIT/ERROR" : "TP READY";
    snprintf(value, sizeof(value), "%s  POINTS %u  ERR %lu", state, sample->count,
             (unsigned long)sample->errors);
    text(fb, w, h, 16, h - 163, value, 2, INK);
    if (sample->valid && sample->count) {
        const touch_point_t *p = &sample->points[0];
        snprintf(value, sizeof(value), "ID%u X%u Y%u RAW %u,%u", p->id, p->x, p->y,
                 p->raw_x, p->raw_y);
    } else {
        snprintf(value, sizeof(value), "TOUCH THE SCREEN TO DRAW");
    }
    text(fb, w, h, 16, h - 137, value, 2, MUTED);
    if (tp->error != ESP_OK) {
        snprintf(value, sizeof(value), "INIT 0X%X REG 0X%04X",
                 (unsigned)tp->error, tp->failed_register);
    } else {
        snprintf(value, sizeof(value), "DRAG / MULTITOUCH / CORNERS");
    }
    text(fb, w, h, 16, h - 111, value, 2, MUTED);

    int gap = 12;
    int button_width = (w - gap * 4) / 3;
    const char *labels[3] = {s_ui.paused ? "RUN" : "PAUSE", "CLEAR", "SPEED"};
    for (int i = 0; i < 3; ++i) {
        int left = gap + i * (button_width + gap);
        rectangle(fb, w, h, left, h - 80, button_width, 56, MUTED);
        rectangle(fb, w, h, left + 2, h - 78, button_width - 4, 52, SURFACE);
        text(fb, w, h, left + (button_width - (int)strlen(labels[i]) * 12) / 2,
             h - 60, labels[i], 2, INK);
    }

    /* Bounded traces: every contact has the same hue and an explicit ID marker. */
    for (unsigned id = 0; id < TOUCH_MAX_POINTS; ++id) {
        const trail_t *trail = &s_ui.trails[id];
        unsigned first = (trail->next + TRAIL_LENGTH - trail->count) % TRAIL_LENGTH;
        for (unsigned i = 1; i < trail->count; ++i) {
            const trail_point_t *a = &trail->points[(first + i - 1) % TRAIL_LENGTH];
            const trail_point_t *b = &trail->points[(first + i) % TRAIL_LENGTH];
            if (!b->start) {
                line(fb, w, h, a->x, a->y, b->x, b->y, BLACK);
                line(fb, w, h, a->x, a->y + 1, b->x, b->y + 1, INK);
            }
        }
    }
    for (uint8_t i = 0; sample->valid && i < sample->count && i < TOUCH_MAX_POINTS; ++i) {
        const touch_point_t *p = &sample->points[i];
        int x = p->x;
        int y = p->y;
        circle(fb, w, h, x, y, 14, BLACK);
        circle(fb, w, h, x, y, 12, INK);
        circle(fb, w, h, x, y, 9, ACCENT);
        line(fb, w, h, x - 20, y, x + 20, y, INK);
        line(fb, w, h, x, y - 20, x, y + 20, INK);
        int label_x = x < w - 40 ? x + 16 : x - 32;
        int label_y = y > 24 ? y - 24 : y + 16;
        rectangle(fb, w, h, label_x - 2, label_y - 2, 18, 18, BLACK);
        snprintf(value, sizeof(value), "%u", p->id);
        text(fb, w, h, label_x, label_y, value, 2, INK);
    }
}
