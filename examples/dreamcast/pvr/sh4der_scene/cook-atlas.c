/* Emit the fixed ARGB4444 particle sheet on the development PC. */
#include <sh4der/sh4der_impact.h>
#include <stdio.h>

int main(void) {
    for(unsigned y = 0; y < SH4DER_IMPACT_SHEET; ++y) {
        for(unsigned x = 0; x < SH4DER_IMPACT_SHEET; ++x)
            printf("0x%04x,", (unsigned)sh4der_impact_sheet_texel(x, y));
        putchar('\n');
    }
    return ferror(stdout) != 0;
}
