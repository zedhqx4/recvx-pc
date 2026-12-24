/* Experimental security-camera scanline tuning.
 * The values are read from resolutionsacanlines.txt at startup and on window focus.
 */
#pragma once

typedef struct PcScanlineTestConfig
{
    int enabled;
    float y_offset;
    float band_height;
    float band_period;
    int band_count;
    float vertical_scale;
    int alpha;
} PcScanlineTestConfig;

const PcScanlineTestConfig* pcScanlineTestGetConfig(void);
