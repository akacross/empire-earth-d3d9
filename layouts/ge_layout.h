/* Empire Earth "Low-Level Engine.dll" object layouts, as needed by a replacement renderer.
 *
 * Recovered from the engine's exported constructors, copy constructors and accessors,
 * and from what DX7HRTnLDisplay.dll reads and writes (see analysis/layouts.md).
 * 32-bit MSVC layout: 4-byte pointers, natural alignment, vtable pointer at +0.
 *
 * Ownership rule: every Base part is constructed by the engine's own exported
 * constructor (GERasterizer(UString const&), GEScreen(), GESurface(), ...). A renderer
 * calls those, never fills the base by hand, and puts its own fields after the base.
 */
#ifndef GE_LAYOUT_H
#define GE_LAYOUT_H

#include <stddef.h>
#include <stdint.h>

#define GE_ASSERT_OFS(T, f, o) _Static_assert(offsetof(T, f) == (o), #T "." #f " offset")
#define GE_ASSERT_SIZE(T, s)   _Static_assert(sizeof(T) == (s), #T " size")

typedef void *ge_vtbl;

/* MSVC 6 std::vector<T*>: allocator byte (empty, padded), then first/last/end. */
typedef struct { uint8_t alloc; uint8_t _pad[3]; void **first, **last, **end; } ge_vector;

/* engine UString: 16 bytes, copy-constructed by UString::UString(UString const&) */
typedef struct { ge_vtbl vt; void *data; uint32_t a, b; } ge_ustring;

typedef struct { float r, g, b; } ge_rgb;

/* ---------------------------------------------------------------- GERasterizer (0x68) */
typedef struct GERasterizerBase {
    ge_vtbl   vt;                 /* 0x00 */
    ge_rgb    ambient_color;      /* 0x04 GetAmbientColor returns &this->ambient_color */
    ge_rgb    ambient_scaled;     /* 0x10 ambient_color * ambient_intensity */
    ge_vector screens;            /* 0x1c vector<GEScreenRecord*>, indexed by screen id;
                                    GetScreenCount = last - first */
    uint32_t  unk_2c, unk_30, unk_34; /* 0x2c engine-owned (0x2c points to a 0x30-byte engine object) */
    uint32_t  unk_38;             /* 0x38 engine-owned (passed to an engine init in the ctor) */
    float     ambient_intensity;  /* 0x3c */
    float     water_ripple[3];    /* 0x40 SetWaterRippleEffect(a,b,c) */
    uint32_t  culling;            /* 0x4c SetCulling */
    uint8_t   poly_area_profiling;/* 0x50 */
    uint8_t   activated;          /* 0x51 Activate()/Deactivate() */
    uint8_t   _pad52[2];
    ge_ustring name;              /* 0x54 */
    uint32_t  screen_id;          /* 0x64 SetScreenID */
} GERasterizerBase;
GE_ASSERT_OFS(GERasterizerBase, screens, 0x1c);
GE_ASSERT_OFS(GERasterizerBase, ambient_intensity, 0x3c);
GE_ASSERT_OFS(GERasterizerBase, culling, 0x4c);
GE_ASSERT_OFS(GERasterizerBase, name, 0x54);
GE_ASSERT_SIZE(GERasterizerBase, 0x68);

/* Per-screen record: allocated (0x340 bytes) and constructed by the engine inside
 * GERasterizer::AddValidScreen. Our AddValidScreen override must call the base one.
 * Fields marked [R] are the renderer's job to fill: the engine only reads them. */
typedef struct GEScreenRecord {
    uint8_t  viewport[0x288];     /* 0x000 GEViewport (GetViewport returns the record itself) */
    float    fog_color[3];        /* 0x288 GERFogAttributes copy starts here */
    uint32_t fog_type;            /* 0x294 */
    float    fog_value;           /* 0x298 */
    float    fog_start, fog_end;  /* 0x29c */
    float    fog_unk2a4;          /* 0x2a4 */
    void    *screen;              /* 0x2a8 GEScreen*; GetTextureManager = screen->texture_manager */
    void    *primary;             /* 0x2ac [R] GESurface* front buffer   (ActivateScreen) */
    void    *secondary;           /* 0x2b0 [R] GESurface* back buffer    (ActivateScreen) */
    void    *render_target;       /* 0x2b4 [R] GESurface*                (ActivateScreen, SetRenderTarget) */
    void    *current_texture;     /* 0x2b8 [R] GETexture* last set       (SetTexture) */
    void    *window;              /* 0x2bc [R] GEWindow*                 (ActivateScreen) */
    float    alpha_ref;           /* 0x2c0 */
    /* frame statistics: the renderer accumulates, ShowScene converts and resets [R] */
    float    poly_area_accum;     /* 0x2c4 AddToDrawnPolyArea */
    float    poly_area_per_frame; /* 0x2c8 */
    float    poly_area_per_sec;   /* 0x2cc */
    float    polys_per_frame;     /* 0x2d0 */
    float    polys_per_sec;       /* 0x2d4 */
    float    fps;                 /* 0x2d8 GetFramesPerSecond */
    float    scene_polys_per_frame;/* 0x2dc */
    float    scene_polys_per_sec; /* 0x2e0 */
    float    tex_changes_per_frame;/* 0x2e4 */
    /* render state, set by the engine's base Set* (our overrides call base, then apply) */
    uint32_t alpha_testing;       /* 0x2e8 */
    uint32_t alpha_compare;       /* 0x2ec */
    uint32_t antialiasing;        /* 0x2f0 */
    uint32_t blend_src, blend_dst;/* 0x2f4 */
    uint32_t color_keying;        /* 0x2fc */
    uint32_t dithering;           /* 0x300 */
    uint32_t draw_style;          /* 0x304 */
    uint32_t fog;                 /* 0x308 */
    uint32_t lighting;            /* 0x30c */
    uint32_t projection_mode;     /* 0x310 (Set3DMode reads it) */
    uint32_t shading;             /* 0x314 */
    uint32_t shading_color_source;/* 0x318 */
    uint32_t specular;            /* 0x31c */
    uint32_t zbuffer;             /* 0x320 */
    uint32_t zcompare;            /* 0x324 */
    uint32_t drawn_polys;         /* 0x328 AddToDrawnPolyCount */
    uint32_t frames;              /* 0x32c [R] ++ per ShowScene */
    uint32_t scene_polys;         /* 0x330 [R] += per Draw */
    uint32_t stats_time;          /* 0x334 [R] tick of last stats update */
    uint32_t tex_changes;         /* 0x338 [R] ++ per texture change */
    uint8_t  unk_33c;             /* 0x33c */
    uint8_t  screen_activated;    /* 0x33d [R] GetIsScreenActivated */
    uint8_t  wait_vsync;          /* 0x33e SetWaitForVSync (default 1) */
    uint8_t  _pad33f;
} GEScreenRecord;
GE_ASSERT_OFS(GEScreenRecord, fog_color, 0x288);
GE_ASSERT_OFS(GEScreenRecord, screen, 0x2a8);
GE_ASSERT_OFS(GEScreenRecord, window, 0x2bc);
GE_ASSERT_OFS(GEScreenRecord, fps, 0x2d8);
GE_ASSERT_OFS(GEScreenRecord, alpha_testing, 0x2e8);
GE_ASSERT_OFS(GEScreenRecord, zcompare, 0x324);
GE_ASSERT_OFS(GEScreenRecord, tex_changes, 0x338);
GE_ASSERT_OFS(GEScreenRecord, screen_activated, 0x33d);
GE_ASSERT_SIZE(GEScreenRecord, 0x340);

/* ---------------------------------------------------------------- small bases */
typedef struct GEScreenBase {      /* 0x0c, GEScreen::GEScreen() */
    ge_vtbl  vt;
    void    *texture_manager;     /* 0x04 Get/SetTextureManager */
    uint32_t rasterizer_index;    /* 0x08 Get/SetRasterizerIndex */
} GEScreenBase;
GE_ASSERT_SIZE(GEScreenBase, 0x0c);

typedef struct GESurfaceBase {     /* 0x08, GESurface::GESurface() sets refcount = 1 */
    ge_vtbl  vt;
    int32_t  refcount;            /* 0x04 */
} GESurfaceBase;
GE_ASSERT_SIZE(GESurfaceBase, 0x08);

typedef struct GEMovieBase {       /* 0x08, GEMovie::GEMovie() sets refcount = 1 */
    ge_vtbl  vt;
    int32_t  refcount;
} GEMovieBase;
GE_ASSERT_SIZE(GEMovieBase, 0x08);

typedef struct GEVertexArrayBase  { ge_vtbl vt; } GEVertexArrayBase;   /* 0x04 */
typedef struct GEPolygonArrayBase { ge_vtbl vt; } GEPolygonArrayBase;  /* 0x04 */

/* GEWindow is a concrete engine class (no vtable), 0x1c bytes; the renderer allocates it
 * in CreateAWindow and constructs it with GEWindow(HWND, w, h, flags, bool). */
typedef struct GEWindow {
    void    *hwnd;                /* 0x00 GetOSRepresentation */
    float    origin_x, origin_y;  /* 0x04 GetClientOrigin */
    uint32_t width;               /* 0x0c GetWidth */
    uint32_t height;              /* 0x10 GetHeight */
    uint32_t flags;               /* 0x14 */
    uint8_t  flag18;              /* 0x18 */
    uint8_t  _pad[3];
} GEWindow;
GE_ASSERT_SIZE(GEWindow, 0x1c);


/* ---------------------------------------------------------------- GEModel / GEMaterial
 * Only the fields DX7Rasterizer::DrawModelHierarchy (0x1000432e) and its vertex copiers read.
 * The engine owns and fills these; a renderer only reads them. */
typedef struct GEModel GEModel;
typedef struct GEMaterial {
    uint8_t   _00[0x18];
    ge_rgb    color;              /* 0x18 diffuse = ambient colour */
    void    **textures;           /* 0x24 GETexture*, indexed by screen id */
    uint8_t   _28[4];
    uint32_t *lod_first_poly;     /* 0x2c per LOD: first polygon in that LOD's polygon array */
    uint32_t *lod_poly_count;     /* 0x30 per LOD: polygon count (0 = nothing to draw) */
    uint32_t  first_vertex;       /* 0x34 in every animation frame's vertex array */
    uint32_t  vertex_count;       /* 0x38 */
    uint8_t   _3c[8];
    float     opacity;            /* 0x44 */
} GEMaterial;
GE_ASSERT_OFS(GEMaterial, textures, 0x24);
GE_ASSERT_OFS(GEMaterial, lod_first_poly, 0x2c);
GE_ASSERT_OFS(GEMaterial, vertex_count, 0x38);
GE_ASSERT_OFS(GEMaterial, opacity, 0x44);

struct GEModel {
    uint8_t   _00[0x88];
    float     local_xform[16];    /* 0x88 GETransformation; a child's world = parent world * local */
    uint8_t   _c8[0x34];
    GEModel **children;           /* 0xfc */
    void    **lod_polys;          /* 0x100 GEPolygonArray*, per LOD (0 = most detailed) */
    void    **frames;             /* 0x104 GEVertexArray*, per animation frame (all the same type) */
    GEMaterial **materials;       /* 0x108 */
    uint8_t   _10c[0x1c];
    float     scale;              /* 0x128 multiplied down the hierarchy; given to the visibility test */
    float     opacity;            /* 0x12c */
    float     frame_blend;        /* 0x130 0 = frame only, else lerp(frame, next_frame, blend) */
    uint32_t  frame;              /* 0x134 */
    uint32_t  next_frame;         /* 0x138 */
    uint32_t  child_count;        /* 0x13c */
    uint8_t   _140[4];
    uint32_t  material_count;     /* 0x144 */
    uint8_t   _148[0xc];
    uint32_t  lod_count;          /* 0x154 */
};
GE_ASSERT_OFS(GEModel, local_xform, 0x88);
GE_ASSERT_OFS(GEModel, children, 0xfc);
GE_ASSERT_OFS(GEModel, materials, 0x108);
GE_ASSERT_OFS(GEModel, scale, 0x128);
GE_ASSERT_OFS(GEModel, child_count, 0x13c);
GE_ASSERT_OFS(GEModel, material_count, 0x144);
GE_ASSERT_OFS(GEModel, lod_count, 0x154);

/* GERasterizer::sTransformStack entry (DX7 pushes one per hierarchy level) */
typedef struct { const float *xform; float scale; } GETransformStackEntry;
GE_ASSERT_SIZE(GETransformStackEntry, 8);

/* ---------------------------------------------------------------- DX7 renderer sizes
 * For reference only: a replacement is free to choose its own sizes past the base, because
 * the engine never reads past the base parts (it only calls through the vtables). */
#define DX7_SIZE_TNLRASTERIZER   0x80   /* static global in the DLL; 0x68..0x78 vector<per-screen DX7 state 0x74> */
#define DX7_SIZE_SCREEN          0x44
#define DX7_SIZE_SURFACE         0x60
#define DX7_SIZE_MOVIE           0x60
#define DX7_SIZE_VERTEXARRAY     0x0c
#define DX7_SIZE_POLYGONARRAY    0x10

#endif
