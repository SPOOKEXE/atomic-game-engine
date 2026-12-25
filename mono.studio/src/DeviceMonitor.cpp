// The Virtual Devices panel: which devices a running world has, what they last
// carried and what was refused.
//
// Read only. A device belongs to the script that made it.

#include "DeviceMonitor.hpp"

#include "EditorState.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/script/VirtualDeviceService.hpp>
#include <engine/world/Universe.hpp>

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <imgui.h>
#include <studio/Editor.hpp>
#include <variant>

namespace studio {
	namespace {
		using engine::ecs::Entity;
		using engine::ecs::Store;
		using engine::scene::VirtualDevice;
		using engine::scene::VirtualDeviceField;
		using engine::scene::VirtualDeviceObservedRange;
		using engine::scene::VirtualDeviceRegistry;
		using engine::scene::VirtualDeviceStatus;

		const ImVec4 PROBLEM{1.0f, 0.45f, 0.35f, 1.0f};
		const ImVec4 QUIET{0.63f, 0.63f, 0.67f, 1.0f};

		std::string NumberText(double number) {
			char text[32];
			std::snprintf(text, sizeof(text), "%.4g", number);
			return text;
		}

		DeviceFieldRow FieldRow(const VirtualDevice &device, const VirtualDeviceField &field, size_t index) {
			DeviceFieldRow row;
			row.Name = field.Name;
			row.Type = engine::scene::Describe(field.Type);
			row.Default = DeviceValueText(field.Default);
			if (device.Current != nullptr && index < device.Current->Values.size())
				row.Value = DeviceValueText(device.Current->Values[index]);
			if (index < device.Observed.size() && device.Observed[index].Seen) {
				const VirtualDeviceObservedRange &seen = device.Observed[index];
				row.Seen = NumberText(seen.Minimum) + " to " + NumberText(seen.Maximum);
				row.AtLimit = (field.Minimum && seen.Minimum <= *field.Minimum) ||
							  (field.Maximum && seen.Maximum >= *field.Maximum);
			}
			if (field.Minimum || field.Maximum) {
				row.Allowed = (field.Minimum ? NumberText(*field.Minimum) : "any") + " to " +
							  (field.Maximum ? NumberText(*field.Maximum) : "any");
			}
			row.About = field.Units;
			if (!field.Space.empty()) row.About += (row.About.empty() ? "" : ", ") + field.Space;
			if (field.Optional) row.About += row.About.empty() ? "optional" : ", optional";
			return row;
		}

		void Cell(const std::string &text) {
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(text.c_str());
		}

		void Cell(uint64_t number, bool problem = false) {
			ImGui::TableNextColumn();
			if (problem && number > 0)
				ImGui::TextColored(PROBLEM, "%" PRIu64, number);
			else
				ImGui::Text("%" PRIu64, number);
		}

		bool BeginRows(const char *id, float height, std::initializer_list<const char *> columns) {
			const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp |
										  ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH;
			if (!ImGui::BeginTable(id, static_cast<int>(columns.size()), flags, ImVec2(0.0f, height)))
				return false;
			for (const char *column : columns)
				ImGui::TableSetupColumn(column);
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableHeadersRow();
			return true;
		}
	}

	std::string DeviceValueText(const engine::scene::VirtualDeviceValue &value) {
		char text[160];
		if (const auto *flag = std::get_if<bool>(&value)) return *flag ? "true" : "false";
		if (const auto *number = std::get_if<double>(&value)) return NumberText(*number);
		if (const auto *flat = std::get_if<engine::core::Vector2>(&value)) {
			std::snprintf(text, sizeof(text), "%.4g, %.4g", flat->X, flat->Y);
			return text;
		}
		if (const auto *solid = std::get_if<engine::core::Vector3>(&value)) {
			std::snprintf(text, sizeof(text), "%.4g, %.4g, %.4g", solid->X, solid->Y, solid->Z);
			return text;
		}
		const auto &pose = std::get<engine::scene::VirtualPose>(value);
		const engine::core::Vector3 &at = pose.Frame.Position;
		std::snprintf(
			text,
			sizeof(text),
			"%.4g, %.4g, %.4g%s%s",
			at.X,
			at.Y,
			at.Z,
			pose.PositionValid ? "" : "  no position",
			pose.OrientationValid ? "" : "  no orientation"
		);
		return text;
	}

	void ReadDeviceMonitor(const Store &store, DeviceMonitor &monitor) {
		monitor.Devices.clear();
		monitor.Fields.clear();
		monitor.Definitions = 0;
		const auto *registry = store.Resource<VirtualDeviceRegistry>();
		if (registry == nullptr) {
			monitor.Picked = engine::ecs::NULL_ENTITY;
			return;
		}
		monitor.Definitions = registry->Definitions().size();
		const auto *ingress = store.Resource<engine::script::VirtualDeviceIngress>();
		const uint64_t tick = store.Time().Tick;
		for (const VirtualDevice &device : registry->Devices()) {
			DeviceRow &row = monitor.Devices.emplace_back();
			row.Handle = device.Handle;
			row.Name = device.DefinitionName + "/" + device.Options.Name;
			row.Player = device.Options.LocalPlayer;
			row.Status = device.Status;
			row.Reason = device.StatusReason;
			row.HasSample = device.HasSample;
			row.Age = tick >= device.LastCommitTick ? tick - device.LastCommitTick : 0;
			row.Counters = device.Diagnostics;
			row.Source = device.Options.ExternalSource;
			row.Profile = device.Options.Profile.Name;
			if (ingress != nullptr) {
				row.Waiting = ingress->Pending(device.Handle);
				row.WaitingBytes = ingress->PendingBytes(device.Handle);
			}
		}
		const VirtualDevice *picked = registry->Find(monitor.Picked);
		if (picked == nullptr && !registry->Devices().empty()) picked = &registry->Devices().front();
		monitor.Picked = picked == nullptr ? engine::ecs::NULL_ENTITY : picked->Handle;
		if (picked == nullptr || picked->Schema == nullptr) return;
		for (size_t index = 0; index < picked->Schema->Fields.size(); index++)
			monitor.Fields.push_back(FieldRow(*picked, picked->Schema->Fields[index], index));
	}

	void Editor::DrawVirtualDevices() {
		if (!ShowVirtualDevices) return;
		if (!BeginPanel("Virtual Devices", &ShowVirtualDevices)) {
			ImGui::End();
			return;
		}
		DeviceMonitor &monitor = State->Devices;
		if (!(monitor.World == Active)) {
			monitor.World = Active;
			monitor.Picked = engine::ecs::NULL_ENTITY;
		}
		monitor.Devices.clear();
		if (Universe != nullptr && Active.IsValid())
			Universe->Enter(Active, [&](Store &store) { ReadDeviceMonitor(store, monitor); });
		if (monitor.Devices.empty()) {
			ImGui::Text("%zu definitions, no devices in this world.", monitor.Definitions);
			ImGui::End();
			return;
		}

		ImGui::Text("%zu devices  %zu definitions", monitor.Devices.size(), monitor.Definitions);
		const float half = std::max(ImGui::GetContentRegionAvail().y * 0.5f, 80.0f);
		if (BeginRows(
				"virtual devices",
				half,
				{"Device",
				 "Player",
				 "Status",
				 "Age",
				 "Waiting",
				 "Taken",
				 "Rejected",
				 "Reordered",
				 "Refused",
				 "Dropped",
				 "Cancelled",
				 "Source"}
			)) {
			for (const DeviceRow &row : monitor.Devices) {
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::PushID(static_cast<int>(row.Handle.Id));
				if (ImGui::Selectable(
						row.Name.c_str(), row.Handle == monitor.Picked, ImGuiSelectableFlags_SpanAllColumns
					))
					monitor.Picked = row.Handle;
				ImGui::PopID();
				if (row.Counters.LastRefusal != engine::scene::VirtualDeviceRefusal::None)
					ImGui::SetItemTooltip(
						"%s: %s",
						engine::scene::Describe(row.Counters.LastRefusal).data(),
						row.Counters.LastMessage.c_str()
					);
				Cell(row.Player);
				ImGui::TableNextColumn();
				ImGui::TextColored(
					row.Status == VirtualDeviceStatus::Connected ? ImGui::GetStyleColorVec4(ImGuiCol_Text)
																 : QUIET,
					"%s%s%s",
					engine::scene::Describe(row.Status).data(),
					row.Reason.empty() ? "" : "  ",
					row.Reason.c_str()
				);
				if (row.HasSample)
					Cell(row.Age);
				else
					Cell(std::string("-"));
				Cell(row.Waiting);
				if (row.Waiting > 0) ImGui::SetItemTooltip("%zu bytes", row.WaitingBytes);
				Cell(row.Counters.Accepted);
				Cell(row.Counters.Rejected, true);
				Cell(row.Counters.Reordered, true);
				Cell(row.Counters.Refused, true);
				Cell(row.Counters.Dropped);
				Cell(row.Counters.Cancellations);
				Cell(row.Source.empty() ? std::string("script") : row.Source);
			}
			ImGui::EndTable();
		}
		if (BeginRows(
				"virtual device fields",
				ImGui::GetContentRegionAvail().y,
				{"Field", "Type", "Value", "Default", "Seen", "Allowed", "About"}
			)) {
			for (const DeviceFieldRow &row : monitor.Fields) {
				ImGui::TableNextRow();
				Cell(row.Name);
				Cell(row.Type);
				Cell(row.Value);
				Cell(row.Default);
				ImGui::TableNextColumn();
				if (row.AtLimit)
					ImGui::TextColored(PROBLEM, "%s", row.Seen.c_str());
				else
					ImGui::TextUnformatted(row.Seen.c_str());
				Cell(row.Allowed);
				Cell(row.About);
			}
			ImGui::EndTable();
		}
		ImGui::End();
	}
}
