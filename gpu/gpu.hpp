#ifndef GPU_HPP
#define GPU_HPP

#include <windows.h>
#include <cstddef>
#include <cstdint>

typedef uint32_t RGBA;

#define RRGB(r, g, b)    (0xFF000000u | (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b))
#define RARGB(a, r, g, b) ((static_cast<uint32_t>(a) << 24) | (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b))
#define RCOLORREF(c)     (0xFF000000u | (static_cast<uint32_t>(GetRValue(c)) << 16) | (static_cast<uint32_t>(GetGValue(c)) << 8) | static_cast<uint32_t>(GetBValue(c)))
#define RA(c)            static_cast<int>(((c) >> 24) & 0xFF)

#define RT_LEFT    0
#define RT_CENTER  1
#define RT_RIGHT   2
#define RT_OUTLINE 4

extern int g_gpu_ready;

int gpu_init(HWND hwnd, int w, int h);
void gpu_shutdown();
void gpu_size(int w, int h);

void gpu_begin();
int gpu_present();
int gpu_frame_ready();

void gpu_pen(RGBA c, float width);
void gpu_font(float px);

void r_line(float x1, float y1, float x2, float y2);
void r_line_c(float x1, float y1, float x2, float y2, RGBA c, float w);
void r_rect(float x, float y, float w, float h, RGBA c, float stroke);
void r_fill(float x, float y, float w, float h, RGBA c);
void r_fill_round(float x, float y, float w, float h, float radius, RGBA c);
void r_round(float x, float y, float w, float h, float radius, RGBA c, float stroke);
void r_ellipse(float cx, float cy, float rx, float ry, RGBA c, float stroke);
void r_fill_ellipse(float cx, float cy, float rx, float ry, RGBA c);
void r_fill_tri(float x0, float y0, float x1, float y1, float x2, float y2, RGBA c);
int r_fill_triangles(const float* xy, int vertex_count, const unsigned short* indices, int triangle_count, RGBA color);
void r_mesh_tri(float x0, float y0, float z0, float x1, float y1, float z1, float x2, float y2, float z2, RGBA color);
void r_mesh_tri_c(float x0, float y0, float z0, RGBA c0, float x1, float y1, float z1, RGBA c1, float x2, float y2, float z2, RGBA c2);
void r_mesh_tri_t(float x0, float y0, float z0, RGBA c0, float u0, float v0, float x1, float y1, float z1, RGBA c1, float u1, float v1, float x2, float y2, float z2, RGBA c2, float u2, float v2);
void gpu_mesh_texture(const unsigned char* rgba, int w, int h);
void gpu_mesh_flush();
void gpu_mesh_flush_depth(int use_depth);
void r_polyline(const float* xy, int n, RGBA c, float w);

void r_text(float x, float y, const char* utf8, RGBA c, int flags);
void r_text_w(float x, float y, const wchar_t* s, int len, RGBA c, int flags);
float r_text_width(const char* utf8);
float r_text_height();

int gpu_icons_load(const unsigned char* png, size_t size);
void r_icon(float x, float y, float w, float h, int sx, int sy, int sw, int sh, float alpha);
int gpu_logo_load(const unsigned char* png, size_t size);
float gpu_logo_aspect();
void r_logo(float x, float y, float w, float h, float alpha);

void gpu_chams_alloc(int w, int h);
void gpu_chams_upload(const uint32_t* px, int w, int h, int stride, int x0, int y0, int x1, int y1);
void gpu_chams_draw(int outline_px, RGBA outline_col, float opacity);

#endif
