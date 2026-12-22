#include "WorldPartition.hpp"

#include <engine/assets/CellBundle.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>

#include <algorithm>
#include <charconv>
#include <map>
#include <tuple>

namespace engine::game {

	namespace {
		using ecs::Entity;
		using ecs::Store;

		// One line of the block, in the order it is written.
		struct PartitionLine {
			uint32_t Item = 0;
			std::string Component;
			std::string Property;
			std::string Target;

			auto Key() const {
				return std::tie(Item, Component, Property, Target);
			}
		};

		// The most references one document may carry into its cells.
		constexpr size_t MAXIMUM_PARTITION_REFERENCES = 1'000'000;

		void WritePartitions(core::ByteWriter &writer, const void *values, size_t count) {
			const auto *partitions = static_cast<const CellPartition *>(values);
			for (size_t index = 0; index < count; index++) {
				writer.WriteUInt32(static_cast<uint32_t>(partitions[index].References.size()));
				for (const PartitionReference &reference : partitions[index].References) {
					writer.WriteUInt64(reference.Holder.Id);
					writer.WriteName(reference.Property);
					writer.WriteName(reference.Component);
					writer.WriteString(reference.Target);
				}
			}
		}

		void ReadPartitions(core::ByteReader &reader, void *values, size_t count) {
			auto *partitions = static_cast<CellPartition *>(values);
			for (size_t index = 0; index < count; index++) {
				partitions[index].References.clear();
				const uint32_t references = reader.ReadUInt32();
				if (references > MAXIMUM_PARTITION_REFERENCES) {
					reader.Fail();
					return;
				}
				for (uint32_t at = 0; at < references && !reader.Failed(); at++) {
					PartitionReference reference;
					reference.Holder = Entity(reader.ReadUInt64());
					reference.Property = reader.ReadName();
					reference.Component = reader.ReadName();
					reference.Target = reader.ReadString();
					partitions[index].References.push_back(std::move(reference));
				}
			}
		}
	}

	void RegisterCellPartition() {
		ecs::Components::Register<CellPartition>("game.CellPartition", WritePartitions, ReadPartitions);
	}

	std::unordered_set<uint64_t> BakedCellRoots(Store &store) {
		std::map<world::CellCoordinate, bool> baked;
		store.Each<const scene::StreamingCellDeclaration>([&](Entity,
															  const scene::StreamingCellDeclaration &cell) {
			if (cell.IsBaked()) baked.emplace(cell.Coordinate, true);
		});
		std::unordered_set<uint64_t> roots;
		store.Each<const scene::CellMember>([&](Entity root, const scene::CellMember &member) {
			if (baked.contains(member.Home)) roots.insert(root.Id);
		});
		return roots;
	}

	void WritePartition(
		XmlWriter &writer,
		const Store &store,
		const std::vector<InstanceDocumentExternalReference> &references,
		const std::unordered_map<uint64_t, uint32_t> &items
	) {
		std::vector<PartitionLine> lines;
		if (!references.empty()) {
			const AuthoredNames names(store);
			for (const InstanceDocumentExternalReference &reference : references) {
				const std::string_view target = names.Of(reference.Target);
				if (target.empty()) continue;
				lines.push_back(
					{reference.Item,
					 reference.Component.IsValid() ? std::string(reference.Component.Text()) : std::string(),
					 std::string(reference.Property.Text()),
					 std::string(target)}
				);
			}
		}
		// A world still missing its cells keeps what it was read with.
		if (const auto *pending = store.Resource<CellPartition>()) {
			for (const PartitionReference &reference : pending->References) {
				const auto item = items.find(reference.Holder.Id);
				if (item == items.end()) continue;
				lines.push_back(
					{item->second,
					 reference.Component.IsValid() ? std::string(reference.Component.Text()) : std::string(),
					 std::string(reference.Property.Text()),
					 reference.Target}
				);
			}
		}
		std::sort(lines.begin(), lines.end(), [](const PartitionLine &left, const PartitionLine &right) {
			return left.Key() < right.Key();
		});
		writer.Open(PARTITION);
		for (const PartitionLine &line : lines) {
			writer.Open("Reference");
			writer.Attribute("item", std::to_string(line.Item));
			writer.Attribute("property", line.Property);
			if (!line.Component.empty()) writer.Attribute("component", line.Component);
			writer.Text(line.Target);
			writer.Close();
		}
		writer.Close();
	}

	bool ReadPartition(
		const XmlDocument &document,
		const XmlElement &element,
		Store &store,
		const std::unordered_map<uint32_t, Entity> &items,
		std::string &error
	) {
		CellPartition partition;
		if (element.Children.size() > MAXIMUM_PARTITION_REFERENCES) {
			error = "the world refers into its cells too many times";
			return false;
		}
		for (const uint32_t index : element.Children) {
			const XmlElement *child = document.At(index);
			if (child == nullptr || child->Name != "Reference") continue;
			const std::string_view text = child->Attribute("item");
			uint32_t item = 0;
			const auto parsed = std::from_chars(text.data(), text.data() + text.size(), item);
			const auto holder = items.find(item);
			if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() ||
				holder == items.end() || child->Attribute("property").empty() || child->Text.empty() ||
				child->Text.size() > assets::CellBundle::MAXIMUM_NAME_BYTES) {
				error = "a <Partition> reference does not name an instance, a property and a target";
				return false;
			}
			PartitionReference reference;
			reference.Holder = holder->second;
			reference.Property = core::Name(child->Attribute("property"));
			if (child->HasAttribute("component"))
				reference.Component = core::Name(child->Attribute("component"));
			reference.Target = child->Text;
			partition.References.push_back(std::move(reference));
		}
		store.SetResource(std::move(partition));
		return true;
	}
}
