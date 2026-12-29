#pragma once

// Leaves out the rows of a tall inspector that are scrolled out of view.
//
// `ImGuiListClipper` needs rows of one height. An inspector's rows differ, so each is
// drawn once, measured, and from then on takes its room without being read or drawn
// while it is out of view.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <imgui.h>
#include <imgui_internal.h>
#include <unordered_map>

namespace studio::detail {
	class ClippedRows {
	  public:
		// How many rows the last frame drew. Rows left out are not counted.
		size_t Drawn = 0;

		// Starts a frame inside the panel's window. Another subject, width or text size
		// forgets every height, which is also what bounds the table.
		void Begin(uint64_t subject) {
			const ImGuiContext &context = *ImGui::GetCurrentContext();
			const float width = ImGui::GetContentRegionAvail().x;
			const float line = ImGui::GetFrameHeight();
			if (subject != Subject || width != Width || line != Line) {
				Measured.clear();
				Subject = subject;
				Width = width;
				Line = line;
			}
			Frame = context.FrameCount;
			Drawn = 0;
			// A popup belongs to the row that opened it, a keyboard move may land on any
			// row, and a log wants the whole text.
			Skipping = context.OpenPopupStack.empty() && !context.NavAnyRequest && !context.LogEnabled;
			const ImRect &view = context.CurrentWindow->InnerClipRect;
			Top = view.Min.y - line;
			Bottom = view.Max.y + line;
		}

		// One row of the current table. `draw` fills its columns.
		template <typename Draw> void Row(uint64_t key, Draw &&draw) {
			ImGui::TableNextRow();
			const ImGuiTable *table = ImGui::GetCurrentTable();
			if (const float height = HiddenHeight(key, table->RowPosY1); height > 0.0f) {
				ImGui::TableSetColumnIndex(0);
				ImGui::Dummy(ImVec2(0.0f, std::max(height - table->RowCellPaddingY * 2.0f, 0.0f)));
				return;
			}
			const ImGuiID aliveBefore = ImGui::GetCurrentContext()->ActiveIdIsAlive;
			draw();
			Drawn++;
			// Ended here rather than by the next row, so its height is known now. Fetched
			// again, because a table made in between moves the pool this one is in.
			ImGuiTable *ended = ImGui::GetCurrentTable();
			ImGui::TableEndRow(ended);
			Measure(key, ended->RowPosY2 - ended->RowPosY1, aliveBefore);
		}

		// Everything `draw` submits, as one piece outside a table.
		template <typename Draw> void Block(uint64_t key, Draw &&draw) {
			const float top = ImGui::GetCursorScreenPos().y;
			if (const float height = HiddenHeight(key, top); height > 0.0f) {
				ImGui::Dummy(ImVec2(0.0f, std::max(height - ImGui::GetStyle().ItemSpacing.y, 0.0f)));
				return;
			}
			const ImGuiID aliveBefore = ImGui::GetCurrentContext()->ActiveIdIsAlive;
			draw();
			Measure(key, ImGui::GetCursorScreenPos().y - top, aliveBefore);
		}

	  private:
		struct Extent {
			float Height = 0.0f;
			// The last frame an item in it was being edited.
			int HeldFrame = NEVER;
		};

		static constexpr int NEVER = -1000;
		// ImGui reports an edit's end on the frame after the item lets go.
		static constexpr int HELD_FRAMES = 2;

		// The room to leave for `key` at `top`, or zero when it must be drawn: in view,
		// never measured, or holding the item being edited.
		float HiddenHeight(uint64_t key, float top) const {
			if (!Skipping) return 0.0f;
			const auto found = Measured.find(key);
			if (found == Measured.end() || Frame - found->second.HeldFrame <= HELD_FRAMES) return 0.0f;
			const float height = found->second.Height;
			return top + height < Top || top > Bottom ? height : 0.0f;
		}

		void Measure(uint64_t key, float height, ImGuiID aliveBefore) {
			const ImGuiContext &context = *ImGui::GetCurrentContext();
			Extent &extent = Measured[key];
			extent.Height = height;
			if (context.ActiveId != 0 && context.ActiveIdIsAlive == context.ActiveId &&
				aliveBefore != context.ActiveId)
				extent.HeldFrame = Frame;
		}

		std::unordered_map<uint64_t, Extent> Measured;
		uint64_t Subject = 0;
		float Width = 0.0f;
		float Line = 0.0f;
		float Top = 0.0f;
		float Bottom = 0.0f;
		int Frame = 0;
		bool Skipping = false;
	};
}
