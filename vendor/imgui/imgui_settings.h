#pragma once
#include "imgui.h"
#include <string>
#include <algorithm>
#include <string>
#include <cctype>

namespace font
{
	inline ImFont* icomoon_logo = nullptr;
	inline ImFont* description_font = nullptr;
	inline ImFont* esp_font = nullptr;
	inline ImFont* tab = nullptr;
	inline ImFont* tab_icons = nullptr;
	inline ImFont* tab_icons_small = nullptr;
	inline ImFont* regular_m = nullptr;
	inline ImFont* regular_l = nullptr;
	inline ImFont* icomoon_page = nullptr;
	inline ImFont* small_font = nullptr;
	inline ImFont* inter_semibold = nullptr;
	inline ImFont* s_inter_semibold = nullptr;
	inline ImFont* inter_medium = nullptr;
	inline ImFont* icon_notify = nullptr;
	inline ImFont* bold_font = nullptr;
	inline ImFont* font_black = nullptr;
}

namespace utils
{
	inline float CalculateTextWidthWithoutColorCodes(const ImFont* font, const char* text_begin, const char* text_end = nullptr) {
		if (!text_end)
			text_end = text_begin + strlen(text_begin);

		float text_width = 0.0f;
		const char* s = text_begin;

		while (s < text_end) {
			if (*s == '^' && (s + 1) < text_end && *(s + 1) >= '0' && *(s + 1) <= '9') {
				s += 2;
				continue;
			}

			unsigned int c = (unsigned int)*s;
			if (c < 0x80) {
				s += 1;
			}
			else {
				s += ImTextCharFromUtf8(&c, s, text_end);
				if (c == 0)
					break;
			}

			const ImFontGlyph* glyph = font->FindGlyph((ImWchar)c);
			if (glyph) {
				text_width += glyph->AdvanceX;
			}
		}

		return text_width;
	}

	inline ImColor GetColorWithAlpha(ImColor color, float alpha)
	{
		return ImColor(color.Value.x, color.Value.y, color.Value.z, alpha);
	}

	inline ImVec2 center_text(ImVec2 min, ImVec2 max, const char* text)
	{
		return min + (max - min) / 2 - ImGui::CalcTextSize(text) / 2;
	}

	inline ImColor GetDarkColor(const ImColor& color)
	{
		float r, g, b, a;
		r = color.Value.x;
		g = color.Value.y;
		b = color.Value.z;
		a = 255;

		float darkPercentage = 0.2f;
		float darkR = r * darkPercentage;
		float darkG = g * darkPercentage;
		float darkB = b * darkPercentage;

		return ImColor(darkR, darkG, darkB, a);
	}
	inline ImVec4 ImColorToImVec4(const ImColor& color)
	{
		return ImVec4(color.Value.x, color.Value.y, color.Value.z, color.Value.w);
	}

}

inline std::string selected_category = "WIDGETS";

inline char search_input[50] = { "" };
inline bool search_active;

static std::string ToLower(std::string s) {
	std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
		return static_cast<char>(std::tolower(c));
		});
	return s;
}

inline bool ContainsCaseInsensitive(const std::string& haystack, const std::string& needle) {
	if (needle.empty())
		return true;               
	auto hay = ToLower(haystack);
	auto ned = ToLower(needle);
	return hay.find(ned) != std::string::npos;
}

inline bool tab_is_changed = true;
inline float tab_offset = 0.f;
inline int stored_tab = 0;
inline std::string stored_category = "";

inline namespace c
{
	inline ImColor dark_color(14, 12, 14, 255);
	inline ImColor second_color(18, 14, 16, 255);
	inline ImColor background_color(30, 20, 22, 255);
	inline ImColor stroke_color(92, 34, 40, 255);
	inline ImColor window_bg_color(16, 13, 15, 240);

	inline ImVec4 accent = ImColor(255, 74, 74, 255);
	inline ImVec4 separator = ImColor(92, 34, 40, 255);

	inline namespace anim
	{
		inline float  speed = 0.3f;
		inline ImColor active = ImColor(255, 74, 74, 255);
		inline ImColor default_color = ImColor(34, 24, 26, 255);
	}

	inline namespace bg
	{
		inline ImVec4 background = ImColor(24, 17, 19, 255);
		inline ImVec2 size = ImVec2(1120, 540);
		inline float   rounding = 14.f;
	}

	inline namespace child
	{
		inline ImVec4 background = ImColor(17, 14, 16, 255);
		inline ImVec4 stroke = ImColor(92, 34, 40, 155);
		inline float   rounding = 7.f;
	}

	namespace page
	{
		inline ImVec4 background_active = ImColor(18, 14, 16, 255);
		inline ImVec4 background = ImColor(14, 12, 14, 255);
		inline ImVec4 text_hov = ImColor(34, 24, 26, 255);
		inline ImVec4 text = ImColor(235, 239, 241, 255);
		inline float   rounding = 5.f;
	}

	inline namespace elements
	{
		inline ImVec4 background_hovered = ImColor(45, 22, 26, 255);
		inline ImVec4 background = ImColor(18, 14, 16, 255);
		inline float   rounding = 4.f;
	}

	inline namespace checkbox
	{
		inline ImVec4 mark = ImColor(48, 18, 22, 255);
	}

	inline namespace text
	{
		inline namespace label
		{
			inline ImColor active = ImColor(240, 240, 255, 255);
			inline ImColor hovered = ImColor(220, 220, 240, 255);
			inline ImColor default_color = ImColor(151, 155, 176, 255);
		}

		inline namespace description
		{
			inline ImColor active = ImColor(180, 180, 180, 255);
			inline ImColor hovered = ImColor(21, 37, 35, 255);
			inline ImColor default_color = ImColor(151, 155, 176, 255);
		}
	}

	namespace label = text::label;
	namespace description = text::description;
}
