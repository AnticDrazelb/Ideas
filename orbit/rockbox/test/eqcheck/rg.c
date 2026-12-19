/* Rockbox's get_replaygain_int(), copied from lib/rbcodec/metadata/replaygain.c */
#include "shim/rbcodecconfig.h"
#include "fixedpoint.h"
#define FP_BITS         (12)
#define FP_ONE          (1 << FP_BITS)
#define FP_MIN          (-48 * FP_ONE)
#define FP_MAX          ( 17 * FP_ONE)
static long convert_gain(long gain)
{
    gain = MAX(gain, FP_MIN);
    gain = MIN(gain, FP_MAX);
    return fp_factor(gain, FP_BITS) << (24 - FP_BITS);
}
long get_replaygain_int(long int_gain) { return convert_gain(int_gain * FP_ONE / 100); }
