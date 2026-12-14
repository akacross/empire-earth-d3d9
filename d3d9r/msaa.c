/* Drawing goes straight to the back buffer, the way DX7 did. The off-screen target (multisampling and
 * render scale) is not part of this build: those options were removed. The hooks stay so a read or a
 * Present still has one place to resolve, and that place does nothing. */
#include "d9r.h"

DevState *ms_back_dev(const void *backsurf)
{
    for (int i = 0; i < MAX_SCREENS; i++) if (g_ras.st[i].dev && g_ras.st[i].back == backsurf) return &g_ras.st[i];
    return NULL;
}

void rs_size(const DevState *s, unsigned *w, unsigned *h)
{
    *w = s->bbw;
    *h = s->bbh;
}

void rs_rect(const DevState *s, RECT *r)
{
    (void)s;
    (void)r;
}

IDirect3DSurface9 *rs_sample(DevState *s)
{
    return s->back ? s->back->d3dsurf : NULL;
}

void ms_gpu_(DevState *s) { (void)s; }
void ms_read_(DevState *s) { (void)s; }
void ms_drop(DevState *s) { (void)s; }
void ms_frame(DevState *s) { (void)s; }
