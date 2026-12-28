#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>

#include "features/visuals/hud/hud.hpp"
#include "gpu/gpu.hpp"

#define HUD_PANEL  RARGB(236, 14, 14, 14)
#define HUD_BORDER RARGB(255, 40, 40, 46)
#define HUD_ACCENT RARGB(255, 110, 170, 255)
#define HUD_TITLE  RARGB(255, 240, 240, 242)

void rr_hud_draw_watermark(int vw, int vh, int top) {
	const float pad = 11.0f;
	const float sep_gap = 9.0f;
	const float radius = 6.0f;
	const float h = top ? 26.0f : 30.0f;
	const float sep_h = 12.0f;

	const std::string brand = "RobRun";
	const std::string tag = "External";

	gpu_font(12.5f);
	float brand_w = r_text_width(brand.c_str());
	gpu_font(12.0f);
	float tag_w = r_text_width(tag.c_str());
	float w = pad + brand_w + sep_gap * 2.0f + 1.0f + tag_w + pad;
	float x = (float)vw * 0.5f - w * 0.5f;
	float y = top ? 3.0f : (float)vh - 48.0f;
	if (x < 0.0f)
		x = 0.0f;

	r_fill_round(x, y, w, h, radius, HUD_PANEL);
	r_round(x, y, w, h, radius, HUD_BORDER, 1.0f);

	float cx = x + pad;
	float sep_y = y + (h - sep_h) * 0.5f;
	gpu_font(12.5f);
	float ty = y + (h - r_text_height()) * 0.5f;
	r_text(cx, ty, brand.c_str(), HUD_ACCENT, RT_LEFT);
	cx += brand_w + sep_gap;
	r_fill(cx, sep_y, 1.0f, sep_h, HUD_BORDER);
	cx += 1.0f + sep_gap;
	gpu_font(12.0f);
	ty = y + (h - r_text_height()) * 0.5f;
	r_text(cx, ty, tag.c_str(), HUD_TITLE, RT_LEFT);
}
