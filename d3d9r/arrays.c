/* Vertex arrays (standard: 32-byte vertices without colour; colour: 36-byte Vtx) and polygon arrays. */
#include "d9r.h"
#include <stdlib.h>
#include <math.h>

#define VA ((VArray *)self)
#define PA ((PArray *)self)

typedef struct { float x, y, z, nx, ny, nz, u, v; } SVtx;
_Static_assert(sizeof(SVtx) == 32, "standard vertex");

unsigned g_va_new, g_va_calls;

void *va_new(unsigned long type, unsigned long n)
{
    g_va_new++;
    if (type > 1) { d9log("CreateVertexArray: unknown type %lu", type); return NULL; }
    VArray *a = calloc(1, sizeof *a);
    a->color = type == 1;
    a->base.vt = a->color ? cva_vtbl : sva_vtbl;
    a->count = n;
    a->data = calloc(n ? n : 1, a->color ? sizeof(Vtx) : sizeof(SVtx));
    if (a->color) for (unsigned long i = 0; i < n; i++) ((Vtx *)a->data)[i].color = 0xffffffff;
    return a;
}

void *pa_new(unsigned long n)
{
    PArray *p = calloc(1, sizeof *p);
    p->base.vt = pa_vtbl;
    p->count = n;
    p->idx = calloc(n ? n * 3 : 1, sizeof(uint16_t));
    return p;
}

#define c8 d7_c255   /* DX7 0x1000eb90, 0x1000ec2c, 0x1000ecba */
/* DX7 GetColor/GetOpacity (0x1000ea65, 0x1000eb0c): the byte times the float 1/255 (0x3b808081), rounded once */
static inline float c8f(uint32_t b) { return (float)((double)b * (double)0.003921568859368563f); }

/* accessors shared by both kinds: position, normal and uv are at the same offsets */
static inline float *vp(VArray *a, unsigned long i)
{
    g_va_calls++;
    return (float *)(a->data + i * (a->color ? sizeof(Vtx) : sizeof(SVtx)));
}
static inline float *vuv(VArray *a, unsigned long i) { g_va_calls++; return a->color ? &((Vtx *)a->data)[i].u : &((SVtx *)a->data)[i].u; }

static void *TC vx_dtor(void *self, unsigned flags) { if (flags & 1) { free(VA->data); free(self); } return self; }
static void TC vx_copy(void *self, const VArray *o)
{
    unsigned long n = o->count < VA->count ? o->count : VA->count;
    if (o->color == VA->color) { memcpy(VA->data, o->data, n * (VA->color ? sizeof(Vtx) : sizeof(SVtx))); return; }
    for (unsigned long i = 0; i < n; i++) {
        memcpy(vp(VA, i), vp((VArray *)o, i), 24);
        float *a = vuv(VA, i), *b = vuv((VArray *)o, i);
        a[0] = b[0]; a[1] = b[1];
        if (VA->color) ((Vtx *)VA->data)[i].color = 0xffffffff;
    }
}
static void TC vx_getcolor(void *self, GEColor *c, unsigned long i)
{
    DWORD col = VA->color ? ((Vtx *)VA->data)[i].color : 0xffffffff;
    c->r = c8f((col >> 16) & 255); c->g = c8f((col >> 8) & 255); c->b = c8f(col & 255);
}
static void TC vx_getnormal(void *self, GE3DPoint *n, unsigned long i) { float *p = vp(VA, i); *n = (GE3DPoint){p[3], p[4], p[5]}; }
static float TC vx_getopacity(void *self, unsigned long i)
{
    return VA->color ? c8f(((Vtx *)VA->data)[i].color >> 24) : 1.0f;
}
static void TC vx_getpoint(void *self, GE3DPoint *o, unsigned long i) { float *p = vp(VA, i); *o = (GE3DPoint){p[0], p[1], p[2]}; }
static unsigned long TC vx_getsize(void *self) { return VA->count; }
static void TC vx_gettc(void *self, GETexCoord *t, unsigned long i) { float *u = vuv(VA, i); *t = (GETexCoord){u[0], u[1]}; }
static unsigned long TC vx_gettype(void *self) { return VA->color ? 1 : 0; }
static void TC vx_setcolor(void *self, const GEColor *c, unsigned long i)
{
    if (!VA->color) return;
    DWORD *col = &((Vtx *)VA->data)[i].color;
    *col = c8(c->r) << 16 | c8(c->g) << 8 | (*col & 0xff000000) | c8(c->b);
}
static void TC vx_setnormal(void *self, const GE3DPoint *n, unsigned long i) { float *p = vp(VA, i); p[3] = n->x; p[4] = n->y; p[5] = n->z; }
static void TC vx_setopacity(void *self, float a, unsigned long i)
{
    if (!VA->color) return;
    DWORD *col = &((Vtx *)VA->data)[i].color;
    *col = (*col & 0x00ffffff) | c8(a) << 24;
}
static void TC vx_setpoint(void *self, const GE3DPoint *o, unsigned long i) { float *p = vp(VA, i); p[0] = o->x; p[1] = o->y; p[2] = o->z; }
static void TC vx_settc(void *self, const GETexCoord *t, unsigned long i) { float *u = vuv(VA, i); u[0] = t->u; u[1] = t->v; }
static void TC vx_setvertex(void *self, const GEColor *c, const GE3DPoint *p, const GE3DPoint *n, const GETexCoord *t, float a, unsigned long i)
{
    vx_setpoint(self, p, i); vx_setnormal(self, n, i); vx_settc(self, t, i);
    if (VA->color) ((Vtx *)VA->data)[i].color = c8(a) << 24 | c8(c->r) << 16 | c8(c->g) << 8 | c8(c->b);
}
static unsigned long TC vx_sizeof(void *self) { return VA->count * (VA->color ? sizeof(Vtx) : sizeof(SVtx)) + 8; }

#define VA_SLOTS(pre, s11)                                                                         \
    void *TC SLOT(pre, 0)(void *self, unsigned f) { return vx_dtor(self, f); }                    \
    void TC SLOT(pre, 1)(void *self, const VArray *o) { vx_copy(self, o); }                         \
    void TC SLOT(pre, 2)(void *self, GEColor *c, unsigned long i) { vx_getcolor(self, c, i); }     \
    void TC SLOT(pre, 3)(void *self, GE3DPoint *n, unsigned long i) { vx_getnormal(self, n, i); }   \
    float TC SLOT(pre, 4)(void *self, unsigned long i) { return vx_getopacity(self, i); }          \
    void TC SLOT(pre, 5)(void *self, GE3DPoint *p, unsigned long i) { vx_getpoint(self, p, i); }    \
    unsigned long TC SLOT(pre, 6)(void *self) { return vx_getsize(self); }                         \
    void TC SLOT(pre, 7)(void *self, GETexCoord *t, unsigned long i) { vx_gettc(self, t, i); }      \
    unsigned long TC SLOT(pre, 8)(void *self) { return vx_gettype(self); }                         \
    void TC SLOT(pre, 9)(void *self, const GEColor *c, unsigned long i) { vx_setcolor(self, c, i); } \
    void TC SLOT(pre, 10)(void *self, const GE3DPoint *n, unsigned long i) { vx_setnormal(self, n, i); } \
    s11                                                                                            \
    void TC SLOT(pre, 12)(void *self, const GE3DPoint *p, unsigned long i) { vx_setpoint(self, p, i); } \
    void TC SLOT(pre, 13)(void *self, const GETexCoord *t, unsigned long i) { vx_settc(self, t, i); } \
    void TC SLOT(pre, 14)(void *self, const GEColor *c, const GE3DPoint *p, const GE3DPoint *n,     \
                          const GETexCoord *t, float a, unsigned long i) { vx_setvertex(self, c, p, n, t, a, i); } \
    unsigned long TC SLOT(pre, 15)(void *self) { return vx_sizeof(self); }

VA_SLOTS(sva, void TC SLOT(sva, 11)(void *self, const GEColor *c, unsigned long i) { vx_setcolor(self, c, i); })
VA_SLOTS(cva, void TC SLOT(cva, 11)(void *self, float a, unsigned long i) { vx_setopacity(self, a, i); })

void *TC SLOT(pa, 0)(void *self, unsigned f) { if (f & 1) { free(PA->idx); free(self); } return self; }
unsigned long TC SLOT(pa, 1)(void *self) { return PA->count; }
unsigned long TC SLOT(pa, 2)(void *self, unsigned long i) { return PA->idx[i * 3]; }
unsigned long TC SLOT(pa, 3)(void *self, unsigned long i) { return PA->idx[i * 3 + 1]; }
unsigned long TC SLOT(pa, 4)(void *self, unsigned long i) { return PA->idx[i * 3 + 2]; }
void TC SLOT(pa, 5)(void *self, unsigned long i, unsigned long v) { PA->idx[i * 3] = (uint16_t)v; }
void TC SLOT(pa, 6)(void *self, unsigned long i, unsigned long v) { PA->idx[i * 3 + 1] = (uint16_t)v; }
void TC SLOT(pa, 7)(void *self, unsigned long i, unsigned long v) { PA->idx[i * 3 + 2] = (uint16_t)v; }
void TC SLOT(pa, 8)(void *self, unsigned long i, unsigned long a, unsigned long b, unsigned long c)
{ PA->idx[i * 3] = (uint16_t)a; PA->idx[i * 3 + 1] = (uint16_t)b; PA->idx[i * 3 + 2] = (uint16_t)c; }
unsigned long TC SLOT(pa, 9)(void *self) { return PA->count * 6 + 12; }   /* DX7 0x10002b7b: 16-byte object + count*3 indices */
