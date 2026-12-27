// How painted masks are registered, saved and shown.
//
// The paint of an instance is one hidden text property, so whatever carries
// properties carries it: a saved document, an undo record, a clone, a shared
// edit. The names and colours are a property of Workspace the same way.

#include "SurfaceMaskCodec.hpp"
#include "SurfaceMaskGrid.hpp"
#include "editable/SavedBlob.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/SurfaceMasks.hpp>

#include <array>
#include <bit>
#include <string>

namespace engine::scene {
	namespace {
		using ecs::Classes;
		using ecs::ClassId;
		using ecs::PropertyDescriptor;

		constexpr std::string_view PAINT_PREFIX = "surface-masks:";
		constexpr std::string_view PACKED_PAINT_PREFIX = "surface-masks-zstd:";
		constexpr std::string_view PATCH_PREFIX = "surface-mask-patch:";
		constexpr std::string_view PACKED_PATCH_PREFIX = "surface-mask-patch-zstd:";
		constexpr std::string_view COLOURS_PREFIX = "surface-mask-colours:";
		constexpr std::string_view PACKED_COLOURS_PREFIX = "surface-mask-colours-zstd:";
		// The most bytes the paint of one instance is: a varying key, a mark and
		// the weights for each tile, and the heads of the layers.
		constexpr size_t PAINT_LIMIT =
			MAXIMUM_MASK_TILES * (10 + 1 + sizeof(MaskTile)) + MAXIMUM_SURFACE_MASKS * 256 + 64;
		constexpr size_t COLOURS_LIMIT = MAXIMUM_NAMED_MASKS * 160 + 64;

		void WriteMaskRows(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *rows = static_cast<const SurfaceMasks *>(source);
			for (size_t index = 0; index < count; index++)
				detail::WriteSurfaceMasks(writer, rows[index], detail::MaskForm::Peer);
		}
		void ReadMaskRows(core::ByteReader &reader, void *destination, size_t count) {
			auto *rows = static_cast<SurfaceMasks *>(destination);
			for (size_t index = 0; index < count; index++)
				if (!detail::ReadSurfaceMasks(reader, rows[index], detail::MaskForm::Peer)) reader.Fail();
		}
		// Moves whenever `WriteMaskRows` would write other bytes, because every change to a
		// layer takes a revision of its own. Replication compares it in place of the paint,
		// which is megabytes on a painted hillside.
		uint64_t MaskContentRevision(const void *value) {
			const auto &masks = *static_cast<const SurfaceMasks *>(value);
			uint64_t key = masks.Layers.size();
			const auto mix = [&key](uint64_t part) {
				key ^= part + 0x9E3779B97F4A7C15ull + (key << 6) + (key >> 2);
			};
			for (const float part :
				 {masks.CellSize, masks.PaintedSize.X, masks.PaintedSize.Y, masks.PaintedSize.Z})
				mix(std::bit_cast<uint32_t>(part));
			for (const SurfaceMaskLayer &layer : masks.Layers) {
				mix(layer.Mask.Id());
				mix(layer.Revision);
				mix(layer.Keys.size());
			}
			return key;
		}
		void WriteTables(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *tables = static_cast<const SurfaceMaskTable *>(source);
			for (size_t index = 0; index < count; index++)
				detail::WriteSurfaceMaskRows(writer, tables[index]);
		}
		void ReadTables(core::ByteReader &reader, void *destination, size_t count) {
			auto *tables = static_cast<SurfaceMaskTable *>(destination);
			for (size_t index = 0; index < count; index++)
				if (!detail::ReadSurfaceMaskRows(reader, tables[index])) reader.Fail();
		}

		bool WearsMasks(const ecs::Store &store, ecs::Entity instance) {
			return store.Get<SurfaceMasks>(instance) != nullptr;
		}

		PropertyDescriptor MaskProperty(std::string_view name) {
			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = ecs::PropertyType::String;
			property.Size = sizeof(std::string);
			property.Kind = ecs::PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<SurfaceMasks>()});
			property.Writes = property.Reads;
			return property;
		}

		// Reads the paint in a saved text of either kind.
		bool ReadPaint(
			const std::string &text,
			std::string_view prefix,
			std::string_view packed,
			detail::MaskForm form,
			SurfaceMasks &masks
		) {
			std::vector<std::byte> bytes;
			if (!detail::DecodeSavedBlob(text, prefix, packed, PAINT_LIMIT, bytes)) return false;
			core::ByteReader reader(bytes);
			return detail::ReadSurfaceMasks(reader, masks, form) && reader.Remaining() == 0;
		}

		// Puts saved paint on an instance. A layer that is what was there keeps its
		// revision, so undoing one mask's stroke reports no other mask as changed.
		bool RestorePaint(ecs::Store &store, ecs::Entity instance, const std::string &text) {
			if (!CanWearMasks(store, instance)) return false;
			const SurfaceMasks *held = store.Get<SurfaceMasks>(instance);
			if (text.empty()) {
				if (held != nullptr) store.Remove<SurfaceMasks>(instance);
				return true;
			}
			SurfaceMasks masks;
			if (text.starts_with(PATCH_PREFIX) || text.starts_with(PACKED_PATCH_PREFIX))
				return ReadPaint(text, PATCH_PREFIX, PACKED_PATCH_PREFIX, detail::MaskForm::Patch, masks) &&
					   detail::ApplyMaskPatch(store, instance, masks);
			if (!ReadPaint(text, PAINT_PREFIX, PACKED_PAINT_PREFIX, detail::MaskForm::File, masks))
				return false;
			const bool sameGrid =
				held != nullptr && held->CellSize == masks.CellSize && held->PaintedSize == masks.PaintedSize;
			for (SurfaceMaskLayer &layer : masks.Layers) {
				if (!RegisterSurfaceMask(store, layer.Mask)) return false;
				const SurfaceMaskLayer *was = sameGrid ? held->Find(layer.Mask) : nullptr;
				const bool same = was != nullptr && was->Keys == layer.Keys && was->Tiles == layer.Tiles;
				layer.Revision = same ? was->Revision : detail::TakeMaskRevision(store);
			}
			store.Set(instance, masks);
			return true;
		}

		PropertyDescriptor PaintProperty() {
			PropertyDescriptor property = MaskProperty("SurfaceMasks");
			property.Kind = ecs::PropertyKind::Structural;
			property.Scriptable = false;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) {
				std::string &text = *static_cast<std::string *>(out);
				text.clear();
				if (const SurfaceMasks *masks = store.Get<SurfaceMasks>(instance))
					text = detail::SaveMasks(*masks);
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) {
				return RestorePaint(store, instance, *static_cast<const std::string *>(value));
			};
			return property;
		}

		PropertyDescriptor NamesProperty() {
			PropertyDescriptor property = MaskProperty("SurfaceMaskNames");
			property.Writable = false;
			property.DocumentWritable = false;
			property.Writes = &ecs::ComponentSet::Intern({});
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) {
				std::string &text = *static_cast<std::string *>(out);
				text.clear();
				if (const SurfaceMasks *masks = store.Get<SurfaceMasks>(instance)) {
					for (const SurfaceMaskLayer &layer : masks->Layers) {
						if (!text.empty()) text += ", ";
						text += layer.Mask.Text();
					}
				}
				return true;
			};
			property.Set = [](ecs::Store &, ecs::Entity, const void *) { return false; };
			return property;
		}

		PropertyDescriptor CellSizeProperty() {
			PropertyDescriptor property = MaskProperty("MaskCellSize");
			property.Kind = ecs::PropertyKind::Structural;
			property.Type = ecs::PropertyType::Float;
			property.Size = sizeof(float);
			// The paint's own text says it.
			property.DocumentWritable = false;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) {
				const SurfaceMasks *masks = store.Get<SurfaceMasks>(instance);
				*static_cast<float *>(out) = masks != nullptr ? masks->CellSize : DEFAULT_MASK_CELL_SIZE;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) {
				return SetMaskCellSize(store, instance, *static_cast<const float *>(value));
			};
			return property;
		}

		PropertyDescriptor ColoursProperty() {
			PropertyDescriptor property = MaskProperty("SurfaceMaskColors");
			property.Kind = ecs::PropertyKind::Resource;
			property.Scriptable = false;
			property.Get = [](const ecs::Store &store, ecs::Entity, void *out) {
				std::string &text = *static_cast<std::string *>(out);
				text.clear();
				const SurfaceMaskTable *table = store.Resource<SurfaceMaskTable>();
				if (table == nullptr || table->Rows.empty()) return true;
				// The count of revisions belongs to the run, and would make every
				// save of the same world another text.
				SurfaceMaskTable named;
				named.Rows = table->Rows;
				core::ByteWriter writer;
				detail::WriteSurfaceMaskRows(writer, named);
				text = detail::EncodeSavedBlob(PACKED_COLOURS_PREFIX, writer.Bytes());
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity, const void *value) {
				const std::string &text = *static_cast<const std::string *>(value);
				SurfaceMaskTable table;
				if (!text.empty()) {
					std::vector<std::byte> bytes;
					if (!detail::DecodeSavedBlob(
							text, COLOURS_PREFIX, PACKED_COLOURS_PREFIX, COLOURS_LIMIT, bytes
						))
						return false;
					core::ByteReader reader(bytes);
					if (!detail::ReadSurfaceMaskRows(reader, table) || reader.Remaining() != 0) return false;
				}
				const SurfaceMaskTable *held = store.Resource<SurfaceMaskTable>();
				table.NextRevision = held != nullptr ? held->NextRevision : 1;
				store.SetResource(table);
				return true;
			};
			return property;
		}

		constexpr ecs::PropertyDoc WEARER_PROPERTY_DOCS[] = {
			{"SurfaceMasks",
			 "The painted surface masks as saved text, for documents; scripts use MaskService."},
			{"SurfaceMaskNames", "Read-only: the names of the surface masks painted here, by text."},
			{"MaskCellSize",
			 "The side of one painted cell in metres, 0.05 to 16. Smaller cells draw finer edges and cost "
			 "more memory; changing it lays the paint over the new cells."},
		};
		constexpr ecs::PropertyDoc WORLD_PROPERTY_DOCS[] = {
			{"SurfaceMaskColors",
			 "The world's surface mask names and colours as saved text, for documents; scripts use "
			 "MaskService."},
		};
	}

	namespace detail {
		std::string SaveMasks(const SurfaceMasks &masks) {
			core::ByteWriter writer;
			WriteSurfaceMasks(writer, masks, MaskForm::File);
			return EncodeSavedBlob(PACKED_PAINT_PREFIX, writer.Bytes());
		}

		std::string SavePatch(const SurfaceMasks &patch) {
			core::ByteWriter writer;
			WriteSurfaceMasks(writer, patch, MaskForm::Patch);
			return EncodeSavedBlob(PACKED_PATCH_PREFIX, writer.Bytes());
		}
	}

	void RegisterSurfaceMaskComponents() {
		ecs::Components::Register<SurfaceMasks>(
			"scene.SurfaceMasks", WriteMaskRows, ReadMaskRows, 0, MaskContentRevision
		);
		ecs::Components::Register<SurfaceMaskTable>("scene.SurfaceMaskTable", WriteTables, ReadTables);
	}

	void RegisterSurfaceMaskProperties(ClassId part, ClassId terrain, ClassId workspace) {
		for (const ClassId wearer : {part, terrain}) {
			Classes::Computed(wearer, PaintProperty());
			Classes::Computed(wearer, NamesProperty());
			Classes::Computed(wearer, CellSizeProperty());
			for (const std::string_view property : {"SurfaceMasks", "SurfaceMaskNames", "MaskCellSize"}) {
				(void)Classes::SetPropertiesTag(wearer, property, core::Name("Surface Masks"));
				(void)Classes::SetApplies(wearer, property, WearsMasks);
			}
			Classes::Document(wearer, WEARER_PROPERTY_DOCS);
		}
		Classes::Computed(workspace, ColoursProperty());
		(void)Classes::SetPropertiesTag(workspace, "SurfaceMaskColors", core::Name("Surface Masks"));
		Classes::Document(workspace, WORLD_PROPERTY_DOCS);
	}
}
