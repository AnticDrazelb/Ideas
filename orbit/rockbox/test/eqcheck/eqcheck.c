/* Frequency response of Rockbox's own EQ filter code (dsp_filter.c, fixed
 * point) for ORBIT's presets: evaluate each band's coefficients on a grid. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <math.h>
#include <complex.h>
#include "fixedpoint.h"
#include "dsp_filter.h"
#define ORBIT_EQ_SETTINGS
#define ORBIT_EQ_UI
#include "eqpresets.h"

static double band_db(int kind, int fc, int q, int g, double f, double fs)
{
    struct dsp_filter flt;
    unsigned long cut = fp_div(fc, (long)fs, 32);
    if (kind == 0) filter_ls_coefs(cut, q ? q : 1, g, &flt);
    else if (kind == 2) filter_hs_coefs(cut, q ? q : 1, g, &flt);
    else filter_pk_coefs(cut, q ? q : 1, g, &flt);
    /* coefs: b0 b1 b2 -a1 -a2, scaled by 2^(31 - shift) */
    double sc = ldexp(1.0, -(32 - flt.shift));
    double b0 = flt.coefs[0] * sc, b1 = flt.coefs[1] * sc, b2 = flt.coefs[2] * sc;
    double a1 = -flt.coefs[3] * sc, a2 = -flt.coefs[4] * sc;
    double complex z = cexp(-I * 2 * M_PI * f / fs);
    double complex h = (b0 + b1 * z + b2 * z * z) / (1 + a1 * z + a2 * z * z);
    return 20 * log10(cabs(h));
}

int main(int argc, char **argv)
{
    double fs = argc > 1 ? atof(argv[1]) : 44100;
    int nf = 0; double fr[64];
    for (double f = 20; f <= 20000 && nf < 64; f *= pow(2, 1.0 / 3)) fr[nf++] = f;
    for (int p = 0; p < EQ_PRESETS; p++) {
        printf("%s", eq_names[p]);
        for (int i = 0; i < nf; i++) {
            double db = -eq_settings[p].precut / 10.0;
            for (int b = 0; b < 10; b++) {
                int g = eq_settings[p].band[b][2];
                if (!g) continue;
                db += band_db(b == 0 ? 0 : b == 9 ? 2 : 1, eq_settings[p].band[b][0], eq_settings[p].band[b][1], g, fr[i], fs);
            }
            printf(" %.3f", db);
        }
        printf("\n");
    }
    return 0;
}
