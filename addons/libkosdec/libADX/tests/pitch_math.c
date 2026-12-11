/* Copyright (C) 2026 Joseph Black */
/* Compare the two private quantizers before correction, octave scaling
   and endpoint clamping can conceal a one-step error. */
#include "../src/adx_pitch.c"
#include <math.h>
#include <stdio.h>

int main(void) {
    for(unsigned rate = 8000; rate <= 48000; ++rate) {
        int reference = (int)(3072.0 * log2(1411200.0 / rate));
        if(base_note_units(rate) != reference) {
            fprintf(stderr, "pitch base mismatch at %u Hz\n", rate);
            return 1;
        }
    }
    for(unsigned f = 0; f < 1536; ++f) {
        unsigned reference = (unsigned)(1024.0 * (exp2((double)f / 1536.0) - 1.0));
        if(fine_pitch(f) != reference) {
            fprintf(stderr, "fine pitch mismatch at %u\n", f);
            return 1;
        }
    }
    puts("ADX pitch: 40001 source rates and 1536 fine steps match");
    return 0;
}
