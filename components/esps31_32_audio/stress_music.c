#include "stress_music.h"
#include <math.h>
#include <string.h>

/* Original 16-bar keyboard loop, 100 BPM. Each column is an eighth note,
 * in MIDI semitones. Zero sustains the previous melody note. */
enum { STEP = 4800, BARS = 16, STEPS = BARS * 8 };
static const uint8_t melody[BARS][8] = {
    {76, 0, 79, 0, 81, 79, 76, 0}, {74, 0, 0, 71, 74, 0, 76, 0},
    {72, 0, 76, 0, 79, 0, 81, 0}, {77, 0, 0, 76, 74, 0, 72, 0},
    {69, 0, 72, 74, 76, 0, 79, 0}, {76, 0, 74, 0, 72, 0, 71, 0},
    {69, 0, 74, 0, 77, 76, 74, 0}, {71, 0, 0, 74, 79, 0, 74, 0},
    {76, 0, 79, 0, 84, 0, 83, 79}, {81, 0, 0, 79, 76, 0, 72, 0},
    {74, 0, 77, 0, 81, 0, 79, 77}, {76, 0, 0, 72, 67, 0, 71, 0},
    {72, 0, 76, 0, 77, 0, 81, 0}, {79, 0, 0, 76, 74, 0, 72, 0},
    {71, 0, 74, 76, 79, 0, 74, 0}, {72, 0, 0, 0, 67, 0, 72, 0},
};
/* Bass and four broken-chord tones. */
static const uint8_t chords[][5] = {
    {48,55,60,64,71}, {43,55,59,62,69}, {45,57,60,64,67}, {41,53,57,60,64},
    {40,52,55,59,64}, {38,53,57,60,62}, {48,55,60,64,67},
};
static const uint8_t harmony[BARS] = {0,1,2,3,3,4,5,1,0,2,5,4,3,6,1,6};
static const uint8_t pattern[8] = {1,2,3,2,4,3,2,3};
static int16_t wave[512];
static uint32_t pitch[85];
static unsigned step, offset;
typedef struct {
    uint32_t phase, increment;
    int gain, target;
} voice_t;
/* Two voices per part let the previous note ring across the next attack. */
static voice_t voices[3][2];
static unsigned current[3];

void stress_music_start(void)
{
    memset(voices, 0, sizeof(voices));
    memset(current, 0, sizeof(current));
    step = offset = 0;
    for (unsigned i = 0; i < 512; ++i) {
        float x = i * (6.28318530718f / 512);
        wave[i] = (int16_t)(24000 * sinf(x) + 4800 * sinf(2 * x) + 2700 * sinf(3 * x));
    }
    for (int i = 38; i <= 84; ++i)
        pitch[i] = (uint32_t)(440.0f * exp2f((i - 69) / 12.0f) * (4294967296.0f / 16000));
}

static void play(unsigned part, uint8_t note, int gain)
{
    if (!note) return;
    voices[part][current[part]].target = 0;
    current[part] ^= 1;
    voices[part][current[part]] = (voice_t){.increment = pitch[note], .target = gain};
}

void stress_music_render(int16_t *stereo, size_t frames)
{
    for (size_t i = 0; i < frames; ++i) {
        if (!offset) {
            unsigned bar = step / 8, col = step % 8;
            const uint8_t *chord = chords[harmony[bar]];
            if (col == 0 || col == 4) play(0, chord[0], 5100);
            play(1, chord[pattern[col]], (col & 1) ? 3400 : 4100);
            play(2, melody[bar][col], 8400);
            step = (step + 1) % STEPS;
        }
        int sum = 0;
        for (unsigned part = 0; part < 3; ++part) {
            for (unsigned j = 0; j < 2; ++j) {
                voice_t *v = &voices[part][j];
                if (v->gain < v->target) {
                    v->gain += 40;
                    if (v->gain >= v->target) {
                        v->gain = v->target;
                        v->target /= 3;
                    }
                } else if (v->gain > v->target) {
                    v->gain -= v->target ? !(offset % 3) : 6;
                    if (v->gain < 0) v->gain = 0;
                }
                sum += (wave[v->phase >> 23] * v->gain) / 32768;
                v->phase += v->increment;
            }
        }
        stereo[2*i] = stereo[2*i+1] = (int16_t)sum;
        if (++offset == STEP) offset = 0;
    }
}
