#pragma once

// A backend-free ImGui context for panel suites, and a picture of what a panel
// drew.
//
// `SavePanelPicture` rasterises the last frame's draw list on the CPU. It writes
// `<name>.bmp` into the folder `STUDIO_PANEL_PICTURES` names and does nothing
// without it, so a suite can call it every run.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <imgui.h>
#include <imgui_internal.h>
#include <string>
#include <vector>

namespace panelpicture {
	class Context {
	  public:
		explicit Context(ImVec2 size = {1280.0f, 720.0f}) : Handle(ImGui::CreateContext()) {
			ImGuiIO &io = ImGui::GetIO();
			io.DisplaySize = size;
			io.DeltaTime = 1.0f / 60.0f;
			io.IniFilename = nullptr;
			io.LogFilename = nullptr;
			io.Fonts->AddFontDefault();
			io.Fonts->Build();
			ImGuiStyle &style = ImGui::GetStyle();
			ImGui::StyleColorsDark();
			style.Colors[ImGuiCol_WindowBg] = ImVec4(0, 0, 0, 1);
			style.Colors[ImGuiCol_Text] = ImVec4(1, 1, 1, 1);
		}
		~Context() {
			ImGui::DestroyContext(Handle);
		}
		Context(const Context &) = delete;
		Context &operator=(const Context &) = delete;

	  private:
		ImGuiContext *Handle;
	};

	// One frame around `draw`, with the pointer at `mouse`.
	template <class Draw> void Frame(const Draw &draw, ImVec2 mouse = {-1.0f, -1.0f}, bool down = false) {
		ImGuiIO &io = ImGui::GetIO();
		io.AddMousePosEvent(mouse.x, mouse.y);
		io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
		ImGui::NewFrame();
		ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
		ImGui::SetNextWindowSize(io.DisplaySize, ImGuiCond_Always);
		draw();
		ImGui::Render();
	}

	// Moves there, presses and lets go.
	template <class Draw> void Click(const Draw &draw, ImVec2 at) {
		Frame(draw, at);
		Frame(draw, at);
		Frame(draw, at, true);
		Frame(draw, at);
		Frame(draw);
	}

	// The live table with this many columns, or null.
	inline const ImGuiTable *TableOf(int columns) {
		ImGuiContext &g = *GImGui;
		for (int index = 0; index < g.Tables.GetMapSize(); index++) {
			const ImGuiTable *table = g.Tables.TryGetMapData(index);
			if (table != nullptr && table->ColumnsCount == columns && table->LastFrameActive == g.FrameCount)
				return table;
		}
		return nullptr;
	}

	// Where to click a tab, or a point off screen when no bar has it.
	inline ImVec2 TabAt(const char *name) {
		ImGuiContext &g = *GImGui;
		for (int index = 0; index < g.TabBars.GetMapSize(); index++) {
			ImGuiTabBar *bar = g.TabBars.TryGetMapData(index);
			if (bar == nullptr || bar->CurrFrameVisible != g.FrameCount) continue;
			for (ImGuiTabItem &tab : bar->Tabs)
				if (std::string(ImGui::TabBarGetTabName(bar, &tab)) == name)
					return {bar->BarRect.Min.x + tab.Offset + tab.Width * 0.5f, bar->BarRect.GetCenter().y};
		}
		return {-1.0f, -1.0f};
	}

	// The first widget under the open tab bar.
	inline ImVec2 BelowTabs() {
		ImGuiContext &g = *GImGui;
		for (int index = 0; index < g.TabBars.GetMapSize(); index++) {
			const ImGuiTabBar *bar = g.TabBars.TryGetMapData(index);
			if (bar != nullptr && bar->CurrFrameVisible == g.FrameCount)
				return {
					bar->BarRect.Min.x + ImGui::GetFrameHeight(),
					bar->BarRect.Max.y + g.Style.ItemSpacing.y + ImGui::GetFrameHeight() * 0.5f
				};
		}
		return {-1.0f, -1.0f};
	}

	// The middle of a cell's widget, counting rows from the last one drawn, which
	// is zero. Every row must have the height of one framed widget.
	inline ImVec2 CellOf(const ImGuiTable &table, int column, int rowsFromEnd) {
		const ImGuiTableColumn &held = table.Columns[column];
		const float height = ImGui::GetFrameHeight() + ImGui::GetStyle().CellPadding.y * 2.0f;
		return {
			held.WorkMinX + ImGui::GetFrameHeight() * 0.5f,
			table.RowPosY2 - (static_cast<float>(rowsFromEnd) + 0.5f) * height
		};
	}

	// What a texture holds, for a panel that shows one the GPU owns. RGBA, 8 bits each.
	struct Texture {
		ImTextureID Id{};
		int Width = 0;
		int Height = 0;
		const unsigned char *Pixels = nullptr;
	};

	inline void SavePanelPicture(const std::string &name, const Texture &shown = {}) {
		const char *folder = std::getenv("STUDIO_PANEL_PICTURES");
		const ImDrawData *data = ImGui::GetDrawData();
		if (folder == nullptr || data == nullptr) return;
		const int width = static_cast<int>(data->DisplaySize.x);
		const int height = static_cast<int>(data->DisplaySize.y);
		std::vector<float> pixels(static_cast<size_t>(width) * height * 3);
		for (const ImDrawList *list : data->CmdLists) {
			for (const ImDrawCmd &command : list->CmdBuffer) {
				if (command.UserCallback != nullptr) continue;
				const ImTextureData *font = command.TexRef._TexData;
				const bool picture =
					font == nullptr && shown.Pixels != nullptr && command.GetTexID() == shown.Id;
				const unsigned char *pixelsOf = picture			  ? shown.Pixels
												: font != nullptr ? font->Pixels
																  : nullptr;
				if (pixelsOf == nullptr) continue;
				const int atlasWidth = picture ? shown.Width : font->Width;
				const int atlasHeight = picture ? shown.Height : font->Height;
				const int stride = picture ? 4 : font->BytesPerPixel;
				for (unsigned at = 0; at + 2 < command.ElemCount; at += 3) {
					const ImDrawVert *corner[3];
					for (unsigned which = 0; which < 3; which++)
						corner[which] = &list->VtxBuffer[static_cast<int>(
							command.VtxOffset +
							list->IdxBuffer[static_cast<int>(command.IdxOffset + at + which)]
						)];
					const ImVec2 a = corner[0]->pos;
					const ImVec2 b = corner[1]->pos;
					const ImVec2 c = corner[2]->pos;
					const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
					if (std::abs(area) < 1e-6f) continue;
					const int left = static_cast<int>(
						std::max({0.0f, command.ClipRect.x, std::floor(std::min({a.x, b.x, c.x}))})
					);
					const int top = static_cast<int>(
						std::max({0.0f, command.ClipRect.y, std::floor(std::min({a.y, b.y, c.y}))})
					);
					const int right = static_cast<int>(std::min(
						{static_cast<float>(width), command.ClipRect.z, std::ceil(std::max({a.x, b.x, c.x}))}
					));
					const int bottom = static_cast<int>(std::min(
						{static_cast<float>(height), command.ClipRect.w, std::ceil(std::max({a.y, b.y, c.y}))}
					));
					for (int y = top; y < bottom; y++) {
						for (int x = left; x < right; x++) {
							const float px = static_cast<float>(x) + 0.5f;
							const float py = static_cast<float>(y) + 0.5f;
							const float wb = ((px - a.x) * (c.y - a.y) - (py - a.y) * (c.x - a.x)) / area;
							const float wc = ((b.x - a.x) * (py - a.y) - (b.y - a.y) * (px - a.x)) / area;
							const float wa = 1.0f - wb - wc;
							if (wa < 0.0f || wb < 0.0f || wc < 0.0f) continue;
							const float u =
								wa * corner[0]->uv.x + wb * corner[1]->uv.x + wc * corner[2]->uv.x;
							const float v =
								wa * corner[0]->uv.y + wb * corner[1]->uv.y + wc * corner[2]->uv.y;
							const int tx = std::clamp(static_cast<int>(u * atlasWidth), 0, atlasWidth - 1);
							const int ty = std::clamp(static_cast<int>(v * atlasHeight), 0, atlasHeight - 1);
							const unsigned char *stored = pixelsOf + stride * (ty * atlasWidth + tx);
							// A one byte font holds coverage alone.
							const unsigned char texel[4] = {
								stride == 4 ? stored[0] : static_cast<unsigned char>(255),
								stride == 4 ? stored[1] : static_cast<unsigned char>(255),
								stride == 4 ? stored[2] : static_cast<unsigned char>(255),
								stored[stride - 1]
							};
							const auto blend = [&](int shift) {
								return wa * static_cast<float>((corner[0]->col >> shift) & 255u) +
									   wb * static_cast<float>((corner[1]->col >> shift) & 255u) +
									   wc * static_cast<float>((corner[2]->col >> shift) & 255u);
							};
							const float alpha = blend(24) / 255.0f * static_cast<float>(texel[3]) / 255.0f;
							float *pixel = &pixels[(static_cast<size_t>(y) * width + x) * 3];
							for (int channel = 0; channel < 3; channel++) {
								const float colour =
									blend(channel * 8) * static_cast<float>(texel[channel]) / 255.0f;
								pixel[channel] = pixel[channel] * (1.0f - alpha) + colour * alpha;
							}
						}
					}
				}
			}
		}

		const uint32_t row = static_cast<uint32_t>((width * 3 + 3) & ~3);
		std::vector<unsigned char> file(54 + static_cast<size_t>(row) * height);
		const auto word = [&](size_t at, uint32_t value) {
			for (int byte = 0; byte < 4; byte++)
				file[at + byte] = static_cast<unsigned char>(value >> (8 * byte));
		};
		file[0] = 'B';
		file[1] = 'M';
		word(2, static_cast<uint32_t>(file.size()));
		word(10, 54);
		word(14, 40);
		word(18, static_cast<uint32_t>(width));
		word(22, static_cast<uint32_t>(height));
		file[26] = 1;
		file[28] = 24;
		for (int y = 0; y < height; y++)
			for (int x = 0; x < width; x++)
				for (int channel = 0; channel < 3; channel++)
					file[54 + static_cast<size_t>(height - 1 - y) * row + x * 3 + channel] =
						static_cast<unsigned char>(std::clamp(
							pixels[(static_cast<size_t>(y) * width + x) * 3 + (2 - channel)], 0.0f, 255.0f
						));
		std::ofstream(std::string(folder) + "/" + name + ".bmp", std::ios::binary)
			.write(reinterpret_cast<const char *>(file.data()), static_cast<std::streamsize>(file.size()));
	}
}
