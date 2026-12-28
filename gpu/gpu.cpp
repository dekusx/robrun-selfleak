#define _CRT_SECURE_NO_WARNINGS
#include "gpu/gpu.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include <d3d11.h>
#include <dxgi1_3.h>
#include <d2d1_1.h>
#include <d2d1helper.h>
#include <dwrite_3.h>
#include <dcomp.h>
#include <d3dcompiler.h>
#include <wincodec.h>

#include "draw/esp-font.hpp"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "dcomp.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "windowscodecs.lib")

int g_gpu_ready = 0;

struct cham_vertex {
	float x, y, z, r, g, b, a, u, v;
};

struct ch_params {
	float texel[2];
	float radius;
	float opacity;
	float col[4];
};

static HWND g_hwnd = nullptr;
static ID2D1Bitmap* g_icons = nullptr;
static int g_icons_w = 0;
static int g_icons_h = 0;
static ID2D1Bitmap* g_logo = nullptr;
static int g_logo_w = 0;
static int g_logo_h = 0;
static int g_w = 0;
static int g_h = 0;

static ID3D11Device* g_dev = nullptr;
static ID3D11DeviceContext* g_ctx = nullptr;
static IDXGISwapChain1* g_swap = nullptr;
static HANDLE g_frame_event = nullptr;
static UINT g_swap_flags = 0;
static volatile LONG g_frame_granted = 0;
static IDCompositionDevice* g_dcomp = nullptr;
static IDCompositionTarget* g_dtarget = nullptr;
static IDCompositionVisual* g_dvisual = nullptr;

static ID2D1Factory1* g_d2df = nullptr;
static ID2D1Device* g_d2ddev = nullptr;
static ID2D1DeviceContext* g_d2dc = nullptr;
static ID2D1Bitmap1* g_target = nullptr;

static IDWriteFactory5* g_dwf = nullptr;
static IDWriteFontCollection1* g_fontcoll = nullptr;
static IDWriteInMemoryFontFileLoader* g_memloader = nullptr;
static const wchar_t* g_font_family = nullptr;
static wchar_t g_font_family_buf[64];
static DWRITE_FONT_WEIGHT g_font_weight = DWRITE_FONT_WEIGHT_NORMAL;
static IDWriteTextFormat* g_fmt = nullptr;
static float g_fmt_px = 13.0f;

static ID2D1SolidColorBrush* g_brush = nullptr;
static RGBA g_brush_col = 0;
static int g_brush_valid = 0;

static RGBA g_pen_col = 0xFFFFFFFFu;
static float g_pen_w = 1.0f;
static int g_batch = 0;

static ID3D11Texture2D* g_chtex = nullptr;
static ID3D11ShaderResourceView* g_chsrv = nullptr;
static ID3D11SamplerState* g_chsmp = nullptr;
static ID3D11VertexShader* g_vs = nullptr;
static ID3D11PixelShader* g_ps = nullptr;
static ID3D11Buffer* g_cb = nullptr;
static ID3D11BlendState* g_blend = nullptr;
static ID3D11RasterizerState* g_rast = nullptr;
static ID3D11DepthStencilState* g_nodepth = nullptr;
static ID3D11DepthStencilState* g_depth_on = nullptr;
static ID3D11RenderTargetView* g_color_rtv = nullptr;
static ID3D11Texture2D* g_depth = nullptr;
static ID3D11DepthStencilView* g_dsv = nullptr;
static int g_depth_w = 0;
static int g_depth_h = 0;
static int g_chw = 0;
static int g_chh = 0;
static int g_ch_ok = 0;

static std::vector<cham_vertex> g_mesh_vertices;
static ID3D11VertexShader* g_mesh_vs = nullptr;
static ID3D11PixelShader* g_mesh_ps = nullptr;
static ID3D11InputLayout* g_mesh_layout = nullptr;
static ID3D11Texture2D* g_mesh_tex = nullptr;
static ID3D11ShaderResourceView* g_mesh_tex_srv = nullptr;
static ID3D11SamplerState* g_mesh_tex_smp = nullptr;
static const unsigned char* g_mesh_tex_key = nullptr;
static int g_mesh_tex_w = 0;
static int g_mesh_tex_h = 0;
static int g_mesh_tex_bound = 0;
static ID3D11Buffer* g_mesh_buffer = nullptr;
static unsigned g_mesh_buffer_bytes = 0;

static void ensure_gpu_dlls() {
	static bool loaded = false;
	if (loaded)
		return;

	LoadLibraryW(L"ole32.dll");
	LoadLibraryW(L"d3d11.dll");
	LoadLibraryW(L"d2d1.dll");
	LoadLibraryW(L"dwrite.dll");
	LoadLibraryW(L"dcomp.dll");
	LoadLibraryW(L"d3dcompiler_47.dll");
	loaded = true;
}

static void release_target() {
	if (g_target) {
		g_target->Release();
		g_target = nullptr;
	}
}

static void ensure_batch() {
	if (g_batch || !g_d2dc)
		return;

	g_d2dc->BeginDraw();
	g_d2dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
	g_d2dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
	g_d2dc->SetTransform(D2D1::Matrix3x2F::Identity());
	g_batch = 1;
}

static ID2D1SolidColorBrush* brush_for(RGBA c) {
	if (g_brush_valid && g_brush_col == c && g_brush)
		return g_brush;

	if (g_brush) {
		g_brush->Release();
		g_brush = nullptr;
	}

	float r = ((c >> 16) & 0xFF) / 255.0f;
	float g = ((c >> 8) & 0xFF) / 255.0f;
	float b = (c & 0xFF) / 255.0f;
	float a = ((c >> 24) & 0xFF) / 255.0f;
	if (FAILED(g_d2dc->CreateSolidColorBrush(D2D1::ColorF(r, g, b, a), &g_brush))) {
		g_brush = nullptr;
		g_brush_valid = 0;
		return nullptr;
	}

	g_brush_col = c;
	g_brush_valid = 1;
	return g_brush;
}

static int font_from_memory() {
	IDWriteFontFile* file = nullptr;
	IDWriteFontSetBuilder1* b = nullptr;
	IDWriteFontSet* set = nullptr;
	if (!g_memloader) {
		if (FAILED(g_dwf->CreateInMemoryFontFileLoader(&g_memloader)) || !g_memloader)
			return 0;

		if (FAILED(g_dwf->RegisterFontFileLoader(g_memloader))) {
			g_memloader->Release();
			g_memloader = nullptr;
			return 0;
		}
	}

	if (FAILED(g_memloader->CreateInMemoryFontFileReference(g_dwf, kEspFont, KESPFONT_SIZE, nullptr, &file)) || !file)
		return 0;

	if (SUCCEEDED(g_dwf->CreateFontSetBuilder(&b)) && b) {
		if (SUCCEEDED(b->AddFontFile(file)) && SUCCEEDED(b->CreateFontSet(&set)) && set && SUCCEEDED(g_dwf->CreateFontCollectionFromFontSet(set, &g_fontcoll)) && g_fontcoll && g_fontcoll->GetFontFamilyCount() > 0) {
			IDWriteFontFamily* family = nullptr;
			IDWriteLocalizedStrings* names = nullptr;
			if (SUCCEEDED(g_fontcoll->GetFontFamily(0, &family)) && family) {
				if (SUCCEEDED(family->GetFamilyNames(&names)) && names && SUCCEEDED(names->GetString(0, g_font_family_buf, _countof(g_font_family_buf))) && g_font_family_buf[0]) {
					g_font_family = g_font_family_buf;
					g_font_weight = DWRITE_FONT_WEIGHT_SEMI_BOLD;
				}

				if (names)
					names->Release();

				family->Release();
			}

			if (g_font_family != g_font_family_buf) {
				g_fontcoll->Release();
				g_fontcoll = nullptr;
			}
		}
	}

	if (set)
		set->Release();

	if (b)
		b->Release();

	file->Release();
	return g_fontcoll != nullptr;
}

static void font_from_file() {
	char exe[MAX_PATH]{};
	char path[MAX_PATH * 2]{};
	GetModuleFileNameA(nullptr, exe, sizeof(exe) - 1);
	char* slash = strrchr(exe, '\\');
	if (slash)
		*(slash + 1) = 0;

	snprintf(path, sizeof(path), "%sTTNormsTrlCnd-Medium.otf", exe);

	wchar_t wpath[MAX_PATH * 2];
	MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, MAX_PATH * 2);
	if (GetFileAttributesW(wpath) == INVALID_FILE_ATTRIBUTES)
		return;

	IDWriteFontFile* file = nullptr;
	if (FAILED(g_dwf->CreateFontFileReference(wpath, nullptr, &file)))
		return;

	IDWriteFontSetBuilder1* b = nullptr;
	IDWriteFontSet* set = nullptr;
	if (SUCCEEDED(g_dwf->CreateFontSetBuilder(&b)) && b) {
		if (SUCCEEDED(b->AddFontFile(file)) && SUCCEEDED(b->CreateFontSet(&set)) && set && SUCCEEDED(g_dwf->CreateFontCollectionFromFontSet(set, &g_fontcoll)) && g_fontcoll) {
			wcsncpy(g_font_family_buf, L"TT Norms Std Trl Cnd", _countof(g_font_family_buf) - 1);
			g_font_family = g_font_family_buf;
			g_font_weight = DWRITE_FONT_WEIGHT_MEDIUM;
		}
	}

	if (set)
		set->Release();

	if (b)
		b->Release();

	file->Release();
}

static int make_format(float px) {
	if (g_fmt) {
		g_fmt->Release();
		g_fmt = nullptr;
	}

	HRESULT hr = E_FAIL;
	if (g_fontcoll && g_font_family)
		hr = g_dwf->CreateTextFormat(g_font_family, g_fontcoll, g_font_weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px, L"en-us", &g_fmt);

	if (FAILED(hr) || !g_fmt)
		hr = g_dwf->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px, L"en-us", &g_fmt);

	if (FAILED(hr) || !g_fmt)
		return 0;

	g_fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
	g_fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
	g_fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
	g_fmt_px = px;
	return 1;
}

void gpu_font(float px) {
	if (px < 6.0f)
		px = 6.0f;

	if (px > 96.0f)
		px = 96.0f;

	if (g_fmt && fabsf(px - g_fmt_px) < 0.5f)
		return;

	make_format(px);
}

static void text_run(float x, float y, const wchar_t* s, int n, RGBA c, int flags) {
	if (!g_d2dc || !g_fmt || n <= 0)
		return;

	ensure_batch();

	float w = 0.0f;
	IDWriteTextLayout* lay = nullptr;
	if (SUCCEEDED(g_dwf->CreateTextLayout(s, static_cast<UINT32>(n), g_fmt, 4096.0f, 4096.0f, &lay)) && lay) {
		DWRITE_TEXT_METRICS m;
		if (SUCCEEDED(lay->GetMetrics(&m)))
			w = m.width;
	}

	float dx = 0.0f;
	if (flags & RT_CENTER)
		dx = -w * 0.5f;
	else if (flags & RT_RIGHT)
		dx = -w;

	D2D1_RECT_F rc = D2D1::RectF(x + dx, y, x + dx + 4096.0f, y + g_fmt_px * 3.0f);
	if (flags & RT_OUTLINE) {
		RGBA halo = 0xC0000000u;
		ID2D1SolidColorBrush* hb = brush_for(halo);
		if (hb) {
			static const float ox[4] = { -1.0f, 1.0f, 0.0f, 0.0f };
			static const float oy[4] = { 0.0f, 0.0f, -1.0f, 1.0f };
			for (int i = 0; i < 4; i++) {
				D2D1_RECT_F r2 = D2D1::RectF(rc.left + ox[i], rc.top + oy[i], rc.right + ox[i], rc.bottom + oy[i]);
				g_d2dc->DrawTextLayout(D2D1::Point2F(r2.left, r2.top), lay, hb, D2D1_DRAW_TEXT_OPTIONS_NONE);
			}

			g_brush_valid = 0;
		}
	}

	ID2D1SolidColorBrush* fb = brush_for(c);
	if (fb)
		g_d2dc->DrawTextLayout(D2D1_POINT_2F{ rc.left, rc.top }, lay, fb, D2D1_DRAW_TEXT_OPTIONS_NONE);

	if (lay)
		lay->Release();
}

void r_text_w(float x, float y, const wchar_t* s, int len, RGBA c, int flags) {
	text_run(x, y, s, len, c, flags);
}

void r_text(float x, float y, const char* utf8, RGBA c, int flags) {
	if (!utf8 || !*utf8)
		return;

	wchar_t buf[512];
	int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, buf, 512);
	if (n <= 0)
		return;

	text_run(x, y, buf, n - 1, c, flags);
}

float r_text_height() {
	return g_fmt_px * 1.30f;
}

float r_text_width(const char* utf8) {
	if (!utf8 || !*utf8 || !g_dwf || !g_fmt)
		return 0.0f;

	wchar_t buf[512];
	int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, buf, 512);
	if (n <= 0)
		return 0.0f;

	IDWriteTextLayout* lay = nullptr;
	float w = 0.0f;
	if (SUCCEEDED(g_dwf->CreateTextLayout(buf, static_cast<UINT32>(n - 1), g_fmt, 4096.0f, 4096.0f, &lay)) && lay) {
		DWRITE_TEXT_METRICS m;
		if (SUCCEEDED(lay->GetMetrics(&m)))
			w = m.width;

		lay->Release();
	}

	return w;
}

void gpu_pen(RGBA c, float width) {
	g_pen_col = c;
	g_pen_w = width < 1.0f ? 1.0f : width;
}

void r_line(float x1, float y1, float x2, float y2) {
	if (!g_d2dc)
		return;

	ensure_batch();
	ID2D1SolidColorBrush* b = brush_for(g_pen_col);
	if (b)
		g_d2dc->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), b, g_pen_w);
}

void r_line_c(float x1, float y1, float x2, float y2, RGBA c, float w) {
	if (!g_d2dc)
		return;

	ensure_batch();
	ID2D1SolidColorBrush* b = brush_for(c);
	if (b)
		g_d2dc->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), b, w < 1.0f ? 1.0f : w);
}

void r_rect(float x, float y, float w, float h, RGBA c, float stroke) {
	if (!g_d2dc || w <= 0.0f || h <= 0.0f)
		return;

	ensure_batch();
	ID2D1SolidColorBrush* b = brush_for(c);
	if (b)
		g_d2dc->DrawRectangle(D2D1::RectF(x, y, x + w, y + h), b, stroke < 1.0f ? 1.0f : stroke);
}

void r_fill(float x, float y, float w, float h, RGBA c) {
	if (!g_d2dc || w <= 0.0f || h <= 0.0f)
		return;

	ensure_batch();
	ID2D1SolidColorBrush* b = brush_for(c);
	if (b)
		g_d2dc->FillRectangle(D2D1::RectF(x, y, x + w, y + h), b);
}

void r_fill_round(float x, float y, float w, float h, float radius, RGBA c) {
	if (!g_d2dc || w <= 0.0f || h <= 0.0f)
		return;

	ensure_batch();
	ID2D1SolidColorBrush* b = brush_for(c);
	if (b)
		g_d2dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), radius, radius), b);
}

void r_round(float x, float y, float w, float h, float radius, RGBA c, float stroke) {
	if (!g_d2dc || w <= 0.0f || h <= 0.0f)
		return;

	ensure_batch();
	ID2D1SolidColorBrush* b = brush_for(c);
	if (b)
		g_d2dc->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), radius, radius), b, stroke < 1.0f ? 1.0f : stroke);
}

void r_ellipse(float cx, float cy, float rx, float ry, RGBA c, float stroke) {
	if (!g_d2dc || rx <= 0.0f)
		return;

	ensure_batch();
	ID2D1SolidColorBrush* b = brush_for(c);
	if (b)
		g_d2dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rx, ry), b, stroke < 1.0f ? 1.0f : stroke);
}

void r_fill_ellipse(float cx, float cy, float rx, float ry, RGBA c) {
	if (!g_d2dc || rx <= 0.0f)
		return;

	ensure_batch();
	ID2D1SolidColorBrush* b = brush_for(c);
	if (b)
		g_d2dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rx, ry), b);
}

void r_fill_tri(float x0, float y0, float x1, float y1, float x2, float y2, RGBA c) {
	if (!g_d2dc || !g_d2df)
		return;

	ID2D1PathGeometry* geo = nullptr;
	ID2D1GeometrySink* sink = nullptr;
	if (FAILED(g_d2df->CreatePathGeometry(&geo)) || !geo)
		return;

	if (FAILED(geo->Open(&sink)) || !sink) {
		geo->Release();
		return;
	}

	sink->BeginFigure(D2D1::Point2F(x0, y0), D2D1_FIGURE_BEGIN_FILLED);
	sink->AddLine(D2D1::Point2F(x1, y1));
	sink->AddLine(D2D1::Point2F(x2, y2));
	sink->EndFigure(D2D1_FIGURE_END_CLOSED);
	sink->Close();
	sink->Release();
	ensure_batch();
	ID2D1SolidColorBrush* b = brush_for(c);
	if (b)
		g_d2dc->FillGeometry(geo, b);

	geo->Release();
}

static int mesh_resources() {
	if (g_mesh_vs && g_mesh_ps && g_mesh_layout)
		return 1;

	if (!g_dev)
		return 0;

	auto vs = "struct I{float3 p:POSITION;float4 c:COLOR;float2 t:TEXCOORD;};struct O{float4 p:SV_POSITION;float4 c:COLOR;float2 t:TEXCOORD;};O main(I i){O o;o.p=float4(i.p,1);o.c=i.c;o.t=i.t;return o;}";
	auto ps = "Texture2D tex:register(t0);SamplerState smp:register(s0);float4 main(float4 p:SV_POSITION,float4 c:COLOR,float2 t:TEXCOORD):SV_TARGET{if(t.x<-0.5)return c;float4 s=tex.Sample(smp,t);return float4(s.rgb*c.rgb,c.a);}";
	const char* vs_src = vs;
	const char* ps_src = ps;

	ID3DBlob* vb = nullptr;
	ID3DBlob* pb = nullptr;
	ID3DBlob* error = nullptr;
	if (FAILED(D3DCompile(vs_src, strlen(vs_src), nullptr, nullptr, nullptr, "main", "vs_5_0", 0, 0, &vb, &error))) {
		if (error)
			error->Release();

		return 0;
	}

	if (FAILED(D3DCompile(ps_src, strlen(ps_src), nullptr, nullptr, nullptr, "main", "ps_5_0", 0, 0, &pb, &error))) {
		if (error)
			error->Release();

		vb->Release();
		return 0;
	}

	D3D11_INPUT_ELEMENT_DESC layout[3] = {
		{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 28, D3D11_INPUT_PER_VERTEX_DATA, 0 },
	};
	HRESULT a = g_dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), nullptr, &g_mesh_vs);
	HRESULT b = g_dev->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), nullptr, &g_mesh_ps);
	HRESULT c = g_dev->CreateInputLayout(layout, 3, vb->GetBufferPointer(), vb->GetBufferSize(), &g_mesh_layout);
	vb->Release();
	pb->Release();
	if (SUCCEEDED(a) && SUCCEEDED(b) && SUCCEEDED(c))
		return 1;

	if (g_mesh_vs) {
		g_mesh_vs->Release();
		g_mesh_vs = nullptr;
	}

	if (g_mesh_ps) {
		g_mesh_ps->Release();
		g_mesh_ps = nullptr;
	}

	if (g_mesh_layout) {
		g_mesh_layout->Release();
		g_mesh_layout = nullptr;
	}

	return 0;
}

int r_fill_triangles(const float* xy, int vertex_count, const unsigned short* indices, int triangle_count, RGBA color) {
	if (!xy || !indices || vertex_count <= 0 || triangle_count <= 0 || g_w <= 0 || g_h <= 0 || !mesh_resources())
		return 0;

	float alpha = ((color >> 24) & 255) / 255.0f;
	float r = ((color >> 16) & 255) / 255.0f * alpha;
	float g = ((color >> 8) & 255) / 255.0f * alpha;
	float b = (color & 255) / 255.0f * alpha;
	int drawn = 0;

	for (int i = 0; i < triangle_count; ++i) {
		int ia = indices[i * 3];
		int ib = indices[i * 3 + 1];
		int ic = indices[i * 3 + 2];
		if (ia >= vertex_count || ib >= vertex_count || ic >= vertex_count)
			continue;

		float ax = xy[ia * 2];
		float ay = xy[ia * 2 + 1];
		float bx = xy[ib * 2];
		float by = xy[ib * 2 + 1];
		float cx = xy[ic * 2];
		float cy = xy[ic * 2 + 1];
		if (!std::isfinite(ax) || !std::isfinite(ay) || !std::isfinite(bx) || !std::isfinite(by) || !std::isfinite(cx) || !std::isfinite(cy))
			continue;

		if (fabsf(ax) > g_w * 4.0f || fabsf(bx) > g_w * 4.0f || fabsf(cx) > g_w * 4.0f || fabsf(ay) > g_h * 4.0f || fabsf(by) > g_h * 4.0f || fabsf(cy) > g_h * 4.0f)
			continue;

		if (g_mesh_vertices.size() + 3 > 400000)
			break;

		g_mesh_vertices.push_back({ ax * 2 / g_w - 1, 1 - ay * 2 / g_h, 0.5f, r, g, b, alpha, -1.0f, -1.0f });
		g_mesh_vertices.push_back({ bx * 2 / g_w - 1, 1 - by * 2 / g_h, 0.5f, r, g, b, alpha, -1.0f, -1.0f });
		g_mesh_vertices.push_back({ cx * 2 / g_w - 1, 1 - cy * 2 / g_h, 0.5f, r, g, b, alpha, -1.0f, -1.0f });
		++drawn;
	}

	return drawn;
}

static cham_vertex make_mesh_vertex(float x, float y, float z, RGBA color) {
	float alpha = ((color >> 24) & 255) / 255.0f;
	if (z < 0.0f)
		z = 0.0f;

	if (z > 1.0f)
		z = 1.0f;

	return { x * 2 / g_w - 1, 1 - y * 2 / g_h, z, ((color >> 16) & 255) / 255.0f * alpha, ((color >> 8) & 255) / 255.0f * alpha, (color & 255) / 255.0f * alpha, alpha, -1.0f, -1.0f };
}

void r_mesh_tri_t(float x0, float y0, float z0, RGBA c0, float u0, float v0, float x1, float y1, float z1, RGBA c1, float u1, float v1, float x2, float y2, float z2, RGBA c2, float u2, float v2) {
	if (g_w <= 0 || g_h <= 0 || !mesh_resources())
		return;

	if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(z0) || !std::isfinite(x1) || !std::isfinite(y1) || !std::isfinite(z1) || !std::isfinite(x2) || !std::isfinite(y2) || !std::isfinite(z2))
		return;

	if (fabsf(x0) > g_w * 4.0f || fabsf(x1) > g_w * 4.0f || fabsf(x2) > g_w * 4.0f || fabsf(y0) > g_h * 4.0f || fabsf(y1) > g_h * 4.0f || fabsf(y2) > g_h * 4.0f)
		return;

	if (g_mesh_vertices.size() + 3 > 1200000)
		return;

	cham_vertex a = make_mesh_vertex(x0, y0, z0, c0);
	cham_vertex b = make_mesh_vertex(x1, y1, z1, c1);
	cham_vertex c = make_mesh_vertex(x2, y2, z2, c2);
	a.u = u0;
	a.v = v0;
	b.u = u1;
	b.v = v1;
	c.u = u2;
	c.v = v2;
	g_mesh_vertices.push_back(a);
	g_mesh_vertices.push_back(b);
	g_mesh_vertices.push_back(c);
}

void gpu_mesh_texture(const unsigned char* rgba, int w, int h) {
	if (!rgba || w <= 0 || h <= 0 || w > 4096 || h > 4096) {
		g_mesh_tex_bound = 0;
		return;
	}

	if (g_mesh_tex_srv && g_mesh_tex_key == rgba && g_mesh_tex_w == w && g_mesh_tex_h == h) {
		g_mesh_tex_bound = 1;
		return;
	}

	if (!g_dev) {
		g_mesh_tex_bound = 0;
		return;
	}

	if (g_mesh_tex_srv) {
		g_mesh_tex_srv->Release();
		g_mesh_tex_srv = nullptr;
	}

	if (g_mesh_tex) {
		g_mesh_tex->Release();
		g_mesh_tex = nullptr;
	}

	D3D11_TEXTURE2D_DESC td{};
	td.Width = static_cast<UINT>(w);
	td.Height = static_cast<UINT>(h);
	td.MipLevels = 1;
	td.ArraySize = 1;
	td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	td.SampleDesc.Count = 1;
	td.Usage = D3D11_USAGE_IMMUTABLE;
	td.BindFlags = D3D11_BIND_SHADER_RESOURCE;

	D3D11_SUBRESOURCE_DATA init{};
	init.pSysMem = rgba;
	init.SysMemPitch = static_cast<UINT>(w) * 4;
	if (FAILED(g_dev->CreateTexture2D(&td, &init, &g_mesh_tex))) {
		g_mesh_tex_bound = 0;
		return;
	}

	if (FAILED(g_dev->CreateShaderResourceView(g_mesh_tex, nullptr, &g_mesh_tex_srv))) {
		g_mesh_tex->Release();
		g_mesh_tex = nullptr;
		g_mesh_tex_bound = 0;
		return;
	}

	if (!g_mesh_tex_smp) {
		D3D11_SAMPLER_DESC sd{};
		sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
		sd.MaxLOD = D3D11_FLOAT32_MAX;
		g_dev->CreateSamplerState(&sd, &g_mesh_tex_smp);
	}

	g_mesh_tex_key = rgba;
	g_mesh_tex_w = w;
	g_mesh_tex_h = h;
	g_mesh_tex_bound = 1;
}

void r_mesh_tri_c(float x0, float y0, float z0, RGBA c0, float x1, float y1, float z1, RGBA c1, float x2, float y2, float z2, RGBA c2) {
	if (g_w <= 0 || g_h <= 0 || !mesh_resources())
		return;

	if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(z0) || !std::isfinite(x1) || !std::isfinite(y1) || !std::isfinite(z1) || !std::isfinite(x2) || !std::isfinite(y2) || !std::isfinite(z2))
		return;

	if (fabsf(x0) > g_w * 4.0f || fabsf(x1) > g_w * 4.0f || fabsf(x2) > g_w * 4.0f || fabsf(y0) > g_h * 4.0f || fabsf(y1) > g_h * 4.0f || fabsf(y2) > g_h * 4.0f)
		return;

	if (g_mesh_vertices.size() + 3 > 1200000)
		return;

	g_mesh_vertices.push_back(make_mesh_vertex(x0, y0, z0, c0));
	g_mesh_vertices.push_back(make_mesh_vertex(x1, y1, z1, c1));
	g_mesh_vertices.push_back(make_mesh_vertex(x2, y2, z2, c2));
}

void r_mesh_tri(float x0, float y0, float z0, float x1, float y1, float z1, float x2, float y2, float z2, RGBA color) {
	if (g_w <= 0 || g_h <= 0 || !mesh_resources())
		return;

	if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(z0) || !std::isfinite(x1) || !std::isfinite(y1) || !std::isfinite(z1) || !std::isfinite(x2) || !std::isfinite(y2) || !std::isfinite(z2))
		return;

	if (fabsf(x0) > g_w * 4.0f || fabsf(x1) > g_w * 4.0f || fabsf(x2) > g_w * 4.0f || fabsf(y0) > g_h * 4.0f || fabsf(y1) > g_h * 4.0f || fabsf(y2) > g_h * 4.0f)
		return;

	if (g_mesh_vertices.size() + 3 > 1200000)
		return;

	float alpha = ((color >> 24) & 255) / 255.0f;
	float r = ((color >> 16) & 255) / 255.0f * alpha;
	float g = ((color >> 8) & 255) / 255.0f * alpha;
	float b = (color & 255) / 255.0f * alpha;
	if (z0 < 0.0f)
		z0 = 0.0f;

	if (z0 > 1.0f)
		z0 = 1.0f;

	if (z1 < 0.0f)
		z1 = 0.0f;

	if (z1 > 1.0f)
		z1 = 1.0f;

	if (z2 < 0.0f)
		z2 = 0.0f;

	if (z2 > 1.0f)
		z2 = 1.0f;

	g_mesh_vertices.push_back({ x0 * 2 / g_w - 1, 1 - y0 * 2 / g_h, z0, r, g, b, alpha, -1.0f, -1.0f });
	g_mesh_vertices.push_back({ x1 * 2 / g_w - 1, 1 - y1 * 2 / g_h, z1, r, g, b, alpha, -1.0f, -1.0f });
	g_mesh_vertices.push_back({ x2 * 2 / g_w - 1, 1 - y2 * 2 / g_h, z2, r, g, b, alpha, -1.0f, -1.0f });
}

static void ensure_depth() {
	if (!g_dev || g_w <= 0 || g_h <= 0)
		return;

	if (g_dsv && g_depth_w == g_w && g_depth_h == g_h)
		return;

	if (g_dsv) {
		g_dsv->Release();
		g_dsv = nullptr;
	}

	if (g_depth) {
		g_depth->Release();
		g_depth = nullptr;
	}

	D3D11_TEXTURE2D_DESC td{};
	td.Width = static_cast<UINT>(g_w);
	td.Height = static_cast<UINT>(g_h);
	td.MipLevels = 1;
	td.ArraySize = 1;
	td.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
	td.SampleDesc.Count = 1;
	td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
	if (FAILED(g_dev->CreateTexture2D(&td, nullptr, &g_depth)))
		return;

	if (FAILED(g_dev->CreateDepthStencilView(g_depth, nullptr, &g_dsv))) {
		g_depth->Release();
		g_depth = nullptr;
		return;
	}

	g_depth_w = g_w;
	g_depth_h = g_h;
}

void gpu_mesh_flush_depth(int use_depth) {
	if (g_mesh_vertices.empty() || !g_ctx || !g_dev || g_batch || !g_rast || !g_nodepth || !g_blend || !g_color_rtv)
		return;

	ensure_depth();
	ID3D11DepthStencilView* dsv = (use_depth && g_dsv && g_depth_on) ? g_dsv : nullptr;
	if (dsv)
		g_ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);

	unsigned bytes = static_cast<unsigned>(g_mesh_vertices.size() * sizeof(cham_vertex));
	if (!g_mesh_buffer || bytes > g_mesh_buffer_bytes) {
		if (g_mesh_buffer) {
			g_mesh_buffer->Release();
			g_mesh_buffer = nullptr;
		}

		g_mesh_buffer_bytes = (bytes + 65535u) & ~65535u;
		D3D11_BUFFER_DESC desc{};
		desc.ByteWidth = g_mesh_buffer_bytes;
		desc.Usage = D3D11_USAGE_DYNAMIC;
		desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		if (FAILED(g_dev->CreateBuffer(&desc, nullptr, &g_mesh_buffer))) {
			g_mesh_buffer_bytes = 0;
			return;
		}
	}

	D3D11_MAPPED_SUBRESOURCE mapped{};
	if (FAILED(g_ctx->Map(g_mesh_buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
		return;

	memcpy(mapped.pData, g_mesh_vertices.data(), bytes);
	g_ctx->Unmap(g_mesh_buffer, 0);

	UINT stride = sizeof(cham_vertex);
	UINT offset = 0;
	float factor[4] = { 0, 0, 0, 0 };
	g_ctx->IASetInputLayout(g_mesh_layout);
	g_ctx->IASetVertexBuffers(0, 1, &g_mesh_buffer, &stride, &offset);
	g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	g_ctx->VSSetShader(g_mesh_vs, nullptr, 0);
	g_ctx->PSSetShader(g_mesh_ps, nullptr, 0);
	{
		ID3D11ShaderResourceView* srv = g_mesh_tex_bound ? g_mesh_tex_srv : nullptr;
		g_ctx->PSSetShaderResources(0, 1, &srv);
		g_ctx->PSSetSamplers(0, 1, &g_mesh_tex_smp);
	}

	g_ctx->RSSetState(g_rast);
	g_ctx->OMSetBlendState(nullptr, factor, 0xFFFFFFFF);
	g_ctx->OMSetRenderTargets(1, &g_color_rtv, dsv);
	g_ctx->OMSetDepthStencilState(dsv ? g_depth_on : g_nodepth, 0);
	g_ctx->Draw(static_cast<UINT>(g_mesh_vertices.size()), 0);
	g_ctx->OMSetRenderTargets(1, &g_color_rtv, nullptr);
	g_ctx->OMSetDepthStencilState(g_nodepth, 0);
	g_mesh_vertices.clear();
}

void gpu_mesh_flush() {
	gpu_mesh_flush_depth(0);
}

static int load_png_bitmap(const unsigned char* png, size_t size, ID2D1Bitmap** out, int* out_w, int* out_h) {
	if (!g_d2dc || !png || !size || !out)
		return 0;

	ensure_gpu_dlls();
	HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	IWICImagingFactory* factory = nullptr;
	IWICStream* stream = nullptr;
	IWICBitmapDecoder* decoder = nullptr;
	IWICBitmapFrameDecode* frame = nullptr;
	IWICFormatConverter* conv = nullptr;
	int ok = 0;

	if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) && SUCCEEDED(factory->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromMemory(const_cast<BYTE*>(png), static_cast<DWORD>(size))) && SUCCEEDED(factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) && SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(factory->CreateFormatConverter(&conv)) && SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
		UINT w = 0;
		UINT h = 0;
		D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
		if (SUCCEEDED(conv->GetSize(&w, &h)) && w && h && w <= 8192 && h <= 8192 && SUCCEEDED(g_d2dc->CreateBitmapFromWicBitmap(conv, &bp, out))) {
			if (out_w)
				*out_w = static_cast<int>(w);

			if (out_h)
				*out_h = static_cast<int>(h);

			ok = 1;
		}
	}

	if (conv)
		conv->Release();

	if (frame)
		frame->Release();

	if (decoder)
		decoder->Release();

	if (stream)
		stream->Release();

	if (factory)
		factory->Release();

	if (com == S_OK)
		CoUninitialize();

	return ok;
}

int gpu_icons_load(const unsigned char* png, size_t size) {
	if (g_icons)
		return 1;

	return load_png_bitmap(png, size, &g_icons, &g_icons_w, &g_icons_h);
}

int gpu_logo_load(const unsigned char* png, size_t size) {
	if (g_logo)
		return 1;

	return load_png_bitmap(png, size, &g_logo, &g_logo_w, &g_logo_h);
}

float gpu_logo_aspect() {
	return (g_logo && g_logo_h > 0) ? static_cast<float>(g_logo_w) / static_cast<float>(g_logo_h) : 0.0f;
}

void r_logo(float x, float y, float w, float h, float alpha) {
	if (!g_d2dc || !g_logo || w <= 0.0f || h <= 0.0f || alpha <= 0.0f)
		return;

	if (alpha > 1.0f)
		alpha = 1.0f;

	ensure_batch();
	D2D1_RECT_F dst = D2D1::RectF(x, y, x + w, y + h);
	D2D1_RECT_F src = D2D1::RectF(0.0f, 0.0f, static_cast<float>(g_logo_w), static_cast<float>(g_logo_h));
	g_d2dc->DrawBitmap(g_logo, dst, alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, src);
}

void r_icon(float x, float y, float w, float h, int sx, int sy, int sw, int sh, float alpha) {
	if (!g_d2dc || !g_icons || w <= 0.0f || h <= 0.0f || sw <= 0 || sh <= 0)
		return;

	if (sx < 0 || sy < 0 || sx + sw > g_icons_w || sy + sh > g_icons_h)
		return;

	if (alpha <= 0.0f)
		return;

	if (alpha > 1.0f)
		alpha = 1.0f;

	ensure_batch();
	D2D1_RECT_F dst = D2D1::RectF(x, y, x + w, y + h);
	D2D1_RECT_F src = D2D1::RectF(static_cast<float>(sx), static_cast<float>(sy), static_cast<float>(sx + sw), static_cast<float>(sy + sh));
	g_d2dc->DrawBitmap(g_icons, dst, alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, src);
}

void r_polyline(const float* xy, int n, RGBA c, float w) {
	if (!g_d2dc || !xy || n < 2)
		return;

	ensure_batch();
	ID2D1SolidColorBrush* b = brush_for(c);
	if (!b)
		return;

	for (int i = 0; i + 1 < n; i++)
		g_d2dc->DrawLine(D2D1::Point2F(xy[i * 2], xy[i * 2 + 1]), D2D1::Point2F(xy[i * 2 + 2], xy[i * 2 + 3]), b, w < 1.0f ? 1.0f : w);
}

static int chams_resources() {
	auto vs = "struct VSOut { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };\nVSOut main(uint id : SV_VertexID) {\n    VSOut o;\n    float2 p = float2((id == 2) ? 3.0 : -1.0, (id == 1) ? 3.0 : -1.0);\n    o.pos = float4(p, 0.0, 1.0);\n    o.uv  = float2((p.x + 1.0) * 0.5, 1.0 - (p.y + 1.0) * 0.5);\n    return o;\n}\n";
	auto ps = "Texture2D tex : register(t0);\nSamplerState smp : register(s0);\ncbuffer P : register(b0) { float2 texel; float radius; float opacity; float4 col; };\nfloat4 main(float4 pos : SV_POSITION, float2 uv : TEXCOORD0) : SV_TARGET {\n    float4 s = tex.Sample(smp, uv);\n    if (s.a > 0.004) return float4(s.rgb, s.a * opacity);\n    if (radius <= 0.0) return float4(0,0,0,0);\n    float m = 0.0;\n    float2 d = float2(texel.x * radius, texel.y * radius);\n    [unroll] for (int i = 0; i < 12; i++) {\n        float a = (float)i * 0.5235988;\n        float2 o = float2(cos(a), sin(a)) * d;\n        m = max(m, tex.Sample(smp, uv + o).a);\n        m = max(m, tex.Sample(smp, uv + o * 0.5).a);\n    }\n    if (m > 0.004) return float4(col.rgb * col.a, col.a);\n    return float4(0,0,0,0);\n}\n";
	const char* vs_src = vs;
	const char* ps_src = ps;

	ID3DBlob* vsb = nullptr;
	ID3DBlob* psb = nullptr;
	ID3DBlob* err = nullptr;
	if (FAILED(D3DCompile(vs_src, strlen(vs_src), nullptr, nullptr, nullptr, "main", "vs_5_0", 0, 0, &vsb, &err))) {
		if (err)
			err->Release();

		return 0;
	}

	if (FAILED(D3DCompile(ps_src, strlen(ps_src), nullptr, nullptr, nullptr, "main", "ps_5_0", 0, 0, &psb, &err))) {
		if (err)
			err->Release();

		vsb->Release();
		return 0;
	}

	g_dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &g_vs);
	g_dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &g_ps);
	vsb->Release();
	psb->Release();

	D3D11_BUFFER_DESC cbd{};
	cbd.ByteWidth = sizeof(ch_params);
	cbd.Usage = D3D11_USAGE_DYNAMIC;
	cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
	g_dev->CreateBuffer(&cbd, nullptr, &g_cb);

	D3D11_SAMPLER_DESC sd{};
	sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
	sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	sd.MaxLOD = D3D11_FLOAT32_MAX;
	g_dev->CreateSamplerState(&sd, &g_chsmp);

	D3D11_BLEND_DESC bd{};
	bd.RenderTarget[0].BlendEnable = TRUE;
	bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
	bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
	bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
	bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
	bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
	bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
	bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
	g_dev->CreateBlendState(&bd, &g_blend);

	D3D11_RASTERIZER_DESC rd{};
	rd.FillMode = D3D11_FILL_SOLID;
	rd.CullMode = D3D11_CULL_NONE;
	rd.ScissorEnable = FALSE;
	rd.DepthClipEnable = TRUE;
	g_dev->CreateRasterizerState(&rd, &g_rast);

	D3D11_DEPTH_STENCIL_DESC dd{};
	dd.DepthEnable = FALSE;
	g_dev->CreateDepthStencilState(&dd, &g_nodepth);
	dd.DepthEnable = TRUE;
	dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
	dd.DepthFunc = D3D11_COMPARISON_LESS;
	g_dev->CreateDepthStencilState(&dd, &g_depth_on);

	return g_vs && g_ps && g_cb && g_chsmp && g_blend && g_rast && g_nodepth && g_depth_on;
}

void gpu_chams_alloc(int w, int h) {
	if (!g_dev)
		return;

	if (g_chtex && g_chw == w && g_chh == h)
		return;

	if (g_chsrv) {
		g_chsrv->Release();
		g_chsrv = nullptr;
	}

	if (g_chtex) {
		g_chtex->Release();
		g_chtex = nullptr;
	}

	if (w <= 0 || h <= 0)
		return;

	D3D11_TEXTURE2D_DESC td{};
	td.Width = static_cast<UINT>(w);
	td.Height = static_cast<UINT>(h);
	td.MipLevels = 1;
	td.ArraySize = 1;
	td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
	td.SampleDesc.Count = 1;
	td.Usage = D3D11_USAGE_DEFAULT;
	td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	if (FAILED(g_dev->CreateTexture2D(&td, nullptr, &g_chtex))) {
		g_chtex = nullptr;
		return;
	}

	g_dev->CreateShaderResourceView(g_chtex, nullptr, &g_chsrv);
	g_chw = w;
	g_chh = h;
	if (!g_ch_ok)
		g_ch_ok = chams_resources();
}

void gpu_chams_upload(const uint32_t* px, int w, int h, int stride, int x0, int y0, int x1, int y1) {
	if (!g_chtex || !px || !g_ctx)
		return;

	if (x0 < 0)
		x0 = 0;

	if (y0 < 0)
		y0 = 0;

	if (x1 > w)
		x1 = w;

	if (y1 > h)
		y1 = h;

	if (x1 <= x0 || y1 <= y0)
		return;

	if (x1 > g_chw)
		x1 = g_chw;

	if (y1 > g_chh)
		y1 = g_chh;

	D3D11_BOX box = { static_cast<UINT>(x0), static_cast<UINT>(y0), 0, static_cast<UINT>(x1), static_cast<UINT>(y1), 1 };
	const uint8_t* src = reinterpret_cast<const uint8_t*>(px) + static_cast<size_t>(y0) * stride + static_cast<size_t>(x0) * 4;
	g_ctx->UpdateSubresource(g_chtex, 0, &box, src, static_cast<UINT>(stride), 0);
}

void gpu_chams_draw(int outline_px, RGBA outline_col, float opacity) {
	if (!g_chtex || !g_chsrv || !g_ch_ok || g_batch)
		return;

	if (opacity <= 0.0f)
		return;

	D3D11_MAPPED_SUBRESOURCE m;
	if (SUCCEEDED(g_ctx->Map(g_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
		auto* p = static_cast<ch_params*>(m.pData);
		p->texel[0] = 1.0f / static_cast<float>(g_chw);
		p->texel[1] = 1.0f / static_cast<float>(g_chh);
		p->radius = static_cast<float>(outline_px < 0 ? 0 : outline_px);
		p->opacity = opacity;
		p->col[0] = ((outline_col >> 16) & 0xFF) / 255.0f;
		p->col[1] = ((outline_col >> 8) & 0xFF) / 255.0f;
		p->col[2] = (outline_col & 0xFF) / 255.0f;
		p->col[3] = ((outline_col >> 24) & 0xFF) / 255.0f;
		g_ctx->Unmap(g_cb, 0);
	}

	ID3D11ShaderResourceView* srv = g_chsrv;
	ID3D11Buffer* cb = g_cb;
	ID3D11SamplerState* smp = g_chsmp;
	ID3D11BlendState* bl = g_blend;
	ID3D11RasterizerState* rs = g_rast;
	ID3D11DepthStencilState* ds = g_nodepth;

	g_ctx->IASetInputLayout(nullptr);
	g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	g_ctx->VSSetShader(g_vs, nullptr, 0);
	g_ctx->PSSetShader(g_ps, nullptr, 0);
	g_ctx->PSSetShaderResources(0, 1, &srv);
	g_ctx->PSSetSamplers(0, 1, &smp);
	g_ctx->PSSetConstantBuffers(0, 1, &cb);
	g_ctx->OMSetBlendState(bl, nullptr, 0xFFFFFFFF);
	g_ctx->OMSetDepthStencilState(ds, 0);
	g_ctx->RSSetState(rs);
	g_ctx->Draw(3, 0);

	g_ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
	g_ctx->OMSetDepthStencilState(nullptr, 0);
	g_ctx->RSSetState(nullptr);
}

static int create_swap() {
	IDXGIDevice* dxdev = nullptr;
	if (FAILED(g_dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxdev))))
		return 0;

	IDXGIAdapter* adapter = nullptr;
	dxdev->GetAdapter(&adapter);
	IDXGIFactory2* fac = nullptr;
	adapter->GetParent(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&fac));

	DXGI_SWAP_CHAIN_DESC1 sd{};
	sd.Width = static_cast<UINT>(g_w);
	sd.Height = static_cast<UINT>(g_h);
	sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
	sd.SampleDesc.Count = 1;
	sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	sd.BufferCount = 2;
	sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
	sd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
	sd.Scaling = DXGI_SCALING_STRETCH;
	sd.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;

	HRESULT hr = fac->CreateSwapChainForComposition(g_dev, &sd, nullptr, &g_swap);
	if (FAILED(hr)) {
		sd.Flags = 0;
		hr = fac->CreateSwapChainForComposition(g_dev, &sd, nullptr, &g_swap);
	}

	g_swap_flags = sd.Flags;
	if (SUCCEEDED(hr) && g_swap && sd.Flags) {
		IDXGISwapChain2* paced = nullptr;
		if (SUCCEEDED(g_swap->QueryInterface(__uuidof(IDXGISwapChain2), reinterpret_cast<void**>(&paced)))) {
			if (SUCCEEDED(paced->SetMaximumFrameLatency(1)))
				g_frame_event = paced->GetFrameLatencyWaitableObject();

			paced->Release();
		}
	}

	fac->Release();
	adapter->Release();
	dxdev->Release();
	return SUCCEEDED(hr) && g_swap;
}

int gpu_init(HWND hwnd, int w, int h) {
	ensure_gpu_dlls();
	g_hwnd = hwnd;
	g_w = w;
	g_h = h;

	D3D_FEATURE_LEVEL lv[] = {
		D3D_FEATURE_LEVEL_11_1,
		D3D_FEATURE_LEVEL_11_0,
		D3D_FEATURE_LEVEL_10_1,
		D3D_FEATURE_LEVEL_10_0
	};
	UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
	HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, lv, ARRAYSIZE(lv), D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx);
	if (FAILED(hr))
		return 0;

	if (!create_swap())
		return 0;

	IDXGIDevice* dxdev = nullptr;
	g_dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxdev));

	D2D1_FACTORY_OPTIONS fo = { D2D1_DEBUG_LEVEL_NONE };
	if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &fo, reinterpret_cast<void**>(&g_d2df))))
		return 0;

	if (FAILED(g_d2df->CreateDevice(dxdev, &g_d2ddev)))
		return 0;

	if (FAILED(g_d2ddev->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &g_d2dc)))
		return 0;

	g_d2dc->SetDpi(96.0f, 96.0f);

	if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory5), reinterpret_cast<IUnknown**>(&g_dwf))))
		return 0;

	if (!font_from_memory())
		font_from_file();

	make_format(13.0f);

	if (FAILED(DCompositionCreateDevice(dxdev, __uuidof(IDCompositionDevice), reinterpret_cast<void**>(&g_dcomp))))
		return 0;

	if (FAILED(g_dcomp->CreateTargetForHwnd(hwnd, TRUE, &g_dtarget)))
		return 0;

	if (FAILED(g_dcomp->CreateVisual(&g_dvisual)))
		return 0;

	g_dvisual->SetContent(g_swap);
	g_dtarget->SetRoot(g_dvisual);
	g_dcomp->Commit();

	if (dxdev)
		dxdev->Release();

	gpu_chams_alloc(w, h);
	g_gpu_ready = 1;
	return 1;
}

void gpu_shutdown() {
	if (g_frame_event) {
		CloseHandle(g_frame_event);
		g_frame_event = nullptr;
	}

	InterlockedExchange(&g_frame_granted, 0);
	release_target();
	if (g_color_rtv) {
		g_color_rtv->Release();
		g_color_rtv = nullptr;
	}

	if (g_dsv) {
		g_dsv->Release();
		g_dsv = nullptr;
	}

	if (g_depth) {
		g_depth->Release();
		g_depth = nullptr;
	}

	if (g_depth_on) {
		g_depth_on->Release();
		g_depth_on = nullptr;
	}

	if (g_mesh_buffer) {
		g_mesh_buffer->Release();
		g_mesh_buffer = nullptr;
		g_mesh_buffer_bytes = 0;
	}

	if (g_mesh_tex_srv) {
		g_mesh_tex_srv->Release();
		g_mesh_tex_srv = nullptr;
	}

	if (g_mesh_tex) {
		g_mesh_tex->Release();
		g_mesh_tex = nullptr;
	}

	if (g_mesh_tex_smp) {
		g_mesh_tex_smp->Release();
		g_mesh_tex_smp = nullptr;
	}

	g_mesh_tex_key = nullptr;
	g_mesh_tex_bound = 0;
	if (g_mesh_layout) {
		g_mesh_layout->Release();
		g_mesh_layout = nullptr;
	}

	if (g_mesh_vs) {
		g_mesh_vs->Release();
		g_mesh_vs = nullptr;
	}

	if (g_mesh_ps) {
		g_mesh_ps->Release();
		g_mesh_ps = nullptr;
	}

	g_mesh_vertices.clear();
	if (g_icons) {
		g_icons->Release();
		g_icons = nullptr;
		g_icons_w = 0;
		g_icons_h = 0;
	}

	if (g_logo) {
		g_logo->Release();
		g_logo = nullptr;
		g_logo_w = 0;
		g_logo_h = 0;
	}

	if (g_brush) {
		g_brush->Release();
		g_brush = nullptr;
	}

	if (g_fmt) {
		g_fmt->Release();
		g_fmt = nullptr;
	}

	if (g_fontcoll) {
		g_fontcoll->Release();
		g_fontcoll = nullptr;
	}

	if (g_dwf) {
		g_dwf->Release();
		g_dwf = nullptr;
	}

	if (g_dvisual) {
		g_dvisual->Release();
		g_dvisual = nullptr;
	}

	if (g_dtarget) {
		g_dtarget->Release();
		g_dtarget = nullptr;
	}

	if (g_dcomp) {
		g_dcomp->Release();
		g_dcomp = nullptr;
	}

	if (g_d2dc) {
		g_d2dc->Release();
		g_d2dc = nullptr;
	}

	if (g_d2ddev) {
		g_d2ddev->Release();
		g_d2ddev = nullptr;
	}

	if (g_d2df) {
		g_d2df->Release();
		g_d2df = nullptr;
	}

	if (g_swap) {
		g_swap->Release();
		g_swap = nullptr;
	}

	if (g_ctx) {
		g_ctx->Release();
		g_ctx = nullptr;
	}

	if (g_dev) {
		g_dev->Release();
		g_dev = nullptr;
	}

	g_gpu_ready = 0;
}

void gpu_size(int w, int h) {
	if (!g_swap || w <= 0 || h <= 0)
		return;

	if (w == g_w && h == g_h)
		return;

	release_target();
	g_batch = 0;
	g_ctx->OMSetRenderTargets(0, nullptr, nullptr);
	if (g_color_rtv) {
		g_color_rtv->Release();
		g_color_rtv = nullptr;
	}

	if (g_dsv) {
		g_dsv->Release();
		g_dsv = nullptr;
	}

	if (g_depth) {
		g_depth->Release();
		g_depth = nullptr;
	}

	g_depth_w = 0;
	g_depth_h = 0;
	if (FAILED(g_swap->ResizeBuffers(0, static_cast<UINT>(w), static_cast<UINT>(h), DXGI_FORMAT_UNKNOWN, g_swap_flags)))
		return;

	g_w = w;
	g_h = h;
	gpu_chams_alloc(w, h);
}

void gpu_begin() {
	if (!g_gpu_ready || !g_swap || g_batch)
		return;

	g_mesh_vertices.clear();
	ID3D11Texture2D* back = nullptr;
	if (FAILED(g_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back))) || !back)
		return;

	if (g_color_rtv) {
		g_color_rtv->Release();
		g_color_rtv = nullptr;
	}

	if (SUCCEEDED(g_dev->CreateRenderTargetView(back, nullptr, &g_color_rtv)) && g_color_rtv) {
		const float clear[4] = { 0, 0, 0, 0 };
		g_ctx->ClearRenderTargetView(g_color_rtv, clear);
		g_ctx->OMSetRenderTargets(1, &g_color_rtv, nullptr);
		D3D11_VIEWPORT vp = { 0, 0, static_cast<float>(g_w), static_cast<float>(g_h), 0, 1 };
		g_ctx->RSSetViewports(1, &vp);
	}

	release_target();
	IDXGISurface* surf = nullptr;
	if (SUCCEEDED(back->QueryInterface(__uuidof(IDXGISurface), reinterpret_cast<void**>(&surf))) && surf) {
		D2D1_BITMAP_PROPERTIES1 bp{};
		bp.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
		bp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
		bp.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
		g_d2dc->CreateBitmapFromDxgiSurface(surf, &bp, &g_target);
		surf->Release();
	}

	back->Release();
	if (g_target)
		g_d2dc->SetTarget(g_target);
}

int gpu_frame_ready() {
	if (!g_frame_event)
		return 1;

	if (InterlockedCompareExchange(&g_frame_granted, 0, 0))
		return 1;

	if (WaitForSingleObject(g_frame_event, 0) != WAIT_OBJECT_0)
		return 0;

	InterlockedExchange(&g_frame_granted, 1);
	return 1;
}

int gpu_present() {
	if (!g_gpu_ready || !g_swap)
		return 0;

	if (g_batch) {
		g_d2dc->SetTarget(nullptr);
		g_d2dc->EndDraw();
		g_batch = 0;
	}

	g_brush_valid = 0;
	HRESULT hr = g_swap->Present(0, DXGI_PRESENT_DO_NOT_WAIT);
	if (FAILED(hr))
		return 0;

	InterlockedExchange(&g_frame_granted, 0);
	return 1;
}
