#include "AssetProfiler.hpp"

#include "AssetProfilerSort.hpp"

#include <engine/assets/AssetKind.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/resources/TextureTable.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <imgui.h>
#include <string>
#include <studio/Editor.hpp>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {
	std::string Readable(uint64_t bytes) {
		static constexpr const char *UNITS[] = {"B", "KB", "MB", "GB", "TB"};
		double scaled = static_cast<double>(bytes);
		size_t unit = 0;
		while (scaled >= 1024.0 && unit + 1 < std::size(UNITS)) {
			scaled /= 1024.0;
			unit++;
		}
		char text[32];
		std::snprintf(text, sizeof(text), unit == 0 ? "%.0f %s" : "%.1f %s", scaled, UNITS[unit]);
		return text;
	}
}

namespace studio {
	AssetFootprint MeshFootprint(const engine::assets::MeshData &mesh) {
		const uint64_t bytes =
			static_cast<uint64_t>(mesh.Vertices.size()) * sizeof(engine::assets::MeshVertex) +
			static_cast<uint64_t>(mesh.Indices.size()) * sizeof(uint32_t);
		return {.DecodedBytes = bytes, .CpuResidentBytes = bytes, .GpuResidentBytes = bytes};
	}

	AssetFootprint TextureFootprint(const engine::assets::TextureData &texture) {
		uint64_t decoded = texture.Pixels.size();
		for (const std::vector<std::byte> &level : texture.Mips) {
			decoded += level.size();
		}

		const uint64_t gpu = engine::render::TextureResidentBytes(texture);
		return {.DecodedBytes = decoded, .CpuResidentBytes = 0, .GpuResidentBytes = gpu};
	}

	std::vector<AssetProfileSortRow> AssetProfileRows(
		std::vector<AssetProfileSortRow> delivered,
		std::span<const engine::render::AssetResidencyStatistics> resident
	) {
		using engine::assets::AssetKind;
		std::unordered_map<std::string_view, size_t> meshes;
		std::unordered_map<std::string_view, size_t> textures;
		for (size_t index = 0; index < delivered.size(); index++) {
			if (delivered[index].Kind == engine::assets::Describe(AssetKind::Mesh))
				meshes.emplace(delivered[index].Name, index);
			else if (delivered[index].Kind == engine::assets::Describe(AssetKind::Texture))
				textures.emplace(delivered[index].Name, index);
		}
		for (const engine::render::AssetResidencyStatistics &held : resident) {
			auto &known = held.Texture ? textures : meshes;
			const auto [found, made] = known.try_emplace(held.Name.Text(), delivered.size());
			if (made)
				delivered.push_back(
					{.Name = held.Name.Text(),
					 .Kind = engine::assets::Describe(held.Texture ? AssetKind::Texture : AssetKind::Mesh),
					 .Delivered = false}
				);
			AssetProfileSortRow &row = delivered[found->second];
			row.GpuResidentBytes = held.DeviceBytes;
			// The mesh table keeps the same bytes on the host.
			if (!held.Texture) row.CpuResidentBytes = held.DeviceBytes;
			row.ResidentInstances = held.ResidentInstances;
			row.StagedInstances = held.StagedInstances;
			row.StagedBytes = held.StagedBytes;
		}
		return delivered;
	}

	void SortAssetProfiles(std::vector<AssetProfileSortRow> &rows, std::span<const AssetProfileSort> sorts) {
		// The content map does not promise an iteration order. Establishing the
		// name order first keeps rows with equal measured values still between
		// frames, then each stable pass applies one requested column.
		std::stable_sort(
			rows.begin(), rows.end(), [](const AssetProfileSortRow &left, const AssetProfileSortRow &right) {
				return left.Name < right.Name;
			}
		);

		for (auto sort = sorts.rbegin(); sort != sorts.rend(); ++sort) {
			std::stable_sort(
				rows.begin(),
				rows.end(),
				[sort](const AssetProfileSortRow &left, const AssetProfileSortRow &right) {
					auto less = [sort](const AssetProfileSortRow &first, const AssetProfileSortRow &second) {
						switch (sort->Column) {
						case AssetProfileColumn::Asset:
							return first.Name < second.Name;
						case AssetProfileColumn::Kind:
							return first.Kind < second.Kind;
						case AssetProfileColumn::Pulled:
							return first.PulledBytes < second.PulledBytes;
						case AssetProfileColumn::Decoded:
							return first.DecodedBytes < second.DecodedBytes;
						case AssetProfileColumn::Cpu:
							return first.CpuResidentBytes < second.CpuResidentBytes;
						case AssetProfileColumn::Gpu:
							return first.GpuResidentBytes < second.GpuResidentBytes;
						case AssetProfileColumn::Updates:
							return first.Updates < second.Updates;
						case AssetProfileColumn::Resident:
							return first.ResidentInstances < second.ResidentInstances;
						case AssetProfileColumn::Delta:
							return first.StagedBytes != second.StagedBytes
									   ? first.StagedBytes < second.StagedBytes
									   : first.StagedInstances < second.StagedInstances;
						case AssetProfileColumn::TotalResident:
							return first.CpuResidentBytes + first.GpuResidentBytes <
								   second.CpuResidentBytes + second.GpuResidentBytes;
						}
						return false;
					};
					return sort->Ascending ? less(left, right) : less(right, left);
				}
			);
		}
	}

	void Editor::RecordContentAssetPull(
		const engine::core::Name &name, engine::assets::AssetKind kind, uint64_t bytes
	) {
		if (!name.IsValid()) {
			return;
		}
		ContentAssetProfile &profile = ContentAssetProfiles[name.Id()];
		profile.Name = name;
		profile.Kind = kind;
		profile.PulledBytes += bytes;
	}

	void Editor::RecordContentAssetFootprint(
		const engine::core::Name &name,
		uint64_t decodedBytes,
		uint64_t cpuResidentBytes,
		uint64_t gpuResidentBytes
	) {
		const auto found = ContentAssetProfiles.find(name.Id());
		if (found == ContentAssetProfiles.end()) {
			return;
		}
		ContentAssetProfile &profile = found->second;
		profile.DecodedBytes = decodedBytes;
		profile.CpuResidentBytes = cpuResidentBytes;
		profile.GpuResidentBytes = gpuResidentBytes;
		profile.Updates++;
	}

	void Editor::RecordContentAssetFailure(const engine::core::Name &name) {
		const auto found = ContentAssetProfiles.find(name.Id());
		if (found != ContentAssetProfiles.end()) {
			found->second.Failures++;
		}
	}

	void Editor::ForgetContentPulls() {
		for (auto &[id, profile] : ContentAssetProfiles) {
			(void)id;
			profile.PulledBytes = 0;
			profile.Updates = 0;
			profile.Failures = 0;
		}
		std::erase_if(ContentAssetProfiles, [](const auto &entry) { return entry.second.DecodedBytes == 0; });
	}

	void Editor::DrawAssetProfiler() {
		if (!ShowAssetProfiler) {
			return;
		}
		if (!BeginPanel("Asset Profiler", &ShowAssetProfiler)) {
			ImGui::End();
			return;
		}

		std::vector<AssetProfileSortRow> rows;
		rows.reserve(ContentAssetProfiles.size());
		for (const auto &[id, profile] : ContentAssetProfiles) {
			(void)id;
			rows.push_back(
				{.Name = profile.Name.Text(),
				 .Kind = engine::assets::Describe(profile.Kind),
				 .PulledBytes = profile.PulledBytes,
				 .DecodedBytes = profile.DecodedBytes,
				 .CpuResidentBytes = profile.CpuResidentBytes,
				 .GpuResidentBytes = profile.GpuResidentBytes,
				 .Updates = profile.Updates,
				 .Failures = profile.Failures}
			);
		}
		const size_t delivered = rows.size();
		rows = AssetProfileRows(std::move(rows), Renderer.AssetResidencies());

		uint64_t pulled = 0;
		uint64_t cpu = 0;
		uint64_t gpu = 0;
		for (const AssetProfileSortRow &row : rows) {
			pulled += row.PulledBytes;
			cpu += row.CpuResidentBytes;
			gpu += row.GpuResidentBytes;
		}
		ImGui::Text(
			"%zu assets, %zu delivered  pulled %s  cpu %s  gpu %s",
			rows.size(),
			delivered,
			Readable(pulled).c_str(),
			Readable(cpu).c_str(),
			Readable(gpu).c_str()
		);
		if (rows.empty()) {
			ImGui::TextWrapped(
				"No mesh or texture is loaded yet. Open a viewport on a scene, or press Play."
			);
			ImGui::End();
			return;
		}
		ImGui::TextDisabled(
			"All open worlds together. Terrain, instance rows and render targets are in the GPU heap panel."
		);

		if (ImGui::BeginTable(
				"asset-profile",
				9,
				ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
					ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_Sortable | ImGuiTableFlags_SortMulti |
					ImGuiTableFlags_SortTristate
			)) {
			ImGui::TableSetupColumn("asset", ImGuiTableColumnFlags_WidthStretch);
			ImGui::TableSetupColumn("kind");
			ImGui::TableSetupColumn("pulled");
			ImGui::TableSetupColumn("decoded");
			ImGui::TableSetupColumn("cpu");
			ImGui::TableSetupColumn("gpu");
			ImGui::TableSetupColumn("updates");
			ImGui::TableSetupColumn("resident");
			ImGui::TableSetupColumn("delta");
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableHeadersRow();
			std::vector<AssetProfileSort> sorts;
			if (const ImGuiTableSortSpecs *specs = ImGui::TableGetSortSpecs(); specs != nullptr) {
				sorts.reserve(specs->SpecsCount);
				for (int index = 0; index < specs->SpecsCount; index++) {
					const ImGuiTableColumnSortSpecs &spec = specs->Specs[index];
					sorts.push_back(
						{.Column = static_cast<AssetProfileColumn>(spec.ColumnIndex),
						 .Ascending = spec.SortDirection == ImGuiSortDirection_Ascending}
					);
				}
			}
			const std::array defaultSort{
				AssetProfileSort{.Column = AssetProfileColumn::TotalResident, .Ascending = false}
			};
			const std::span<const AssetProfileSort> requested =
				sorts.empty() ? std::span<const AssetProfileSort>(defaultSort)
							  : std::span<const AssetProfileSort>(sorts);
			SortAssetProfiles(rows, requested);
			const auto bytes = [](uint64_t value, bool known) {
				ImGui::TableNextColumn();
				if (known)
					ImGui::TextUnformatted(Readable(value).c_str());
				else
					ImGui::TextDisabled("-");
			};
			ImGuiListClipper clipper;
			clipper.Begin(static_cast<int>(rows.size()));
			while (clipper.Step()) {
				for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; index++) {
					const AssetProfileSortRow &row = rows[static_cast<size_t>(index)];
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(row.Name.data(), row.Name.data() + row.Name.size());
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(row.Kind.data(), row.Kind.data() + row.Kind.size());
					bytes(row.PulledBytes, row.Delivered);
					bytes(row.DecodedBytes, row.Delivered);
					bytes(row.CpuResidentBytes, true);
					bytes(row.GpuResidentBytes, true);
					ImGui::TableNextColumn();
					if (row.Delivered)
						ImGui::Text("%u", row.Updates);
					else
						ImGui::TextDisabled("-");
					ImGui::TableNextColumn();
					ImGui::Text("%u", row.ResidentInstances);
					ImGui::TableNextColumn();
					ImGui::Text("%u / %s", row.StagedInstances, Readable(row.StagedBytes).c_str());
					if (row.Failures > 0) {
						ImGui::SameLine();
						ImGui::TextDisabled("%u failed", row.Failures);
					}
				}
			}
			ImGui::EndTable();
		}
		ImGui::End();
	}
}
