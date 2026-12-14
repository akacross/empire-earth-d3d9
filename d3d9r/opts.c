/* Device-loss bookkeeping for the text blender. The optional picture settings (antialiasing, render
 * scale, shader water, gamma, anisotropy, borderless, frame cap) are not in this build. */
#include "d9r.h"

void opt_device_reset(void)
{
    textblend_device_gone();
}
