// See `engine/scene/foliage/FoliageField.hpp`.

#include "../PropertyTags.hpp"
#include "../editable/SavedBlob.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/foliage/FoliageField.hpp>
#include <engine/scene/foliage/FoliageShade.hpp>
#include <engine/scene/foliage/Trample.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <mutex>
#include <string>
#include <type_traits>
#include <utility>

namespace engine::scene {
	namespace {
		// The reach of an authored plant from its field, in metres.
		constexpr float MAXIMUM_REACH = 1'000'000.0f;

		// Marks the packed form of a row of fields, so a later layout can tell.
		constexpr uint32_t FIELD_FORMAT = 0x31474C46; // "FLG1"
		constexpr std::string_view RAW_BATCHES = "atomic-foliage-raw-1:";
		constexpr std::string_view PACKED_BATCHES = "atomic-foliage-1:";

		// The largest encoded field: every plant, every batch's header and name.
		constexpr uint32_t MAXIMUM_NAME_BYTES = 256;
		constexpr uint32_t MAXIMUM_FIELD_BYTES = 256 + MAX_FOLIAGE_INSTANCES * FOLIAGE_INSTANCE_BYTES +
												 MAX_FOLIAGE_BATCHES * (MAXIMUM_NAME_BYTES + 8);

		bool FoliageVectorValid(const core::Vector3 &value) {
			return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z) &&
				   std::abs(value.X) <= MAXIMUM_REACH && std::abs(value.Y) <= MAXIMUM_REACH &&
				   std::abs(value.Z) <= MAXIMUM_REACH;
		}

		bool FoliagePlantValid(const FoliageInstance &plant) {
			return FoliageVectorValid(plant.Position) && std::isfinite(plant.Scale) && plant.Scale > 0.0f &&
				   plant.Scale <= 1000.0f;
		}

		int16_t PackFoliageSigned(float value) {
			return static_cast<int16_t>(std::lround(std::clamp(value, -1.0f, 1.0f) * 32767.0f));
		}

		uint32_t PackFoliageByte(float value) {
			return static_cast<uint32_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
		}

		// Only an author's own instance is written: a replica is told what it holds.
		bool FoliageMutable(const ecs::Store &store, ecs::Entity field) {
			return store.Get<FoliageField>(field) != nullptr &&
				   (!store.AdoptOnly() ||
					(ecs::Store::IsPredicted(field) && ecs::IsClientLocalInstance(store, field)));
		}

		void WriteFoliagePlants(core::ByteWriter &writer, std::span<const FoliageInstance> plants) {
			for (const FoliageInstance &plant : plants) {
				writer.WriteFloat(plant.Position.X);
				writer.WriteFloat(plant.Position.Y);
				writer.WriteFloat(plant.Position.Z);
				writer.WriteFloat(plant.Scale);
				for (const int16_t part : plant.Rotation)
					writer.WriteInt16(part);
				writer.WriteUInt32(plant.Tint);
				writer.WriteUInt16(plant.WindWeight);
				writer.WriteUInt16(plant.WindPhase);
			}
		}

		bool ReadFoliagePlants(core::ByteReader &reader, size_t count, std::vector<FoliageInstance> &plants) {
			if (count > reader.Remaining() / FOLIAGE_INSTANCE_BYTES) return false;
			plants.resize(count);
			for (FoliageInstance &plant : plants) {
				plant.Position.X = reader.ReadFloat();
				plant.Position.Y = reader.ReadFloat();
				plant.Position.Z = reader.ReadFloat();
				plant.Scale = reader.ReadFloat();
				for (int16_t &part : plant.Rotation)
					part = reader.ReadInt16();
				plant.Tint = reader.ReadUInt32();
				plant.WindWeight = reader.ReadUInt16();
				plant.WindPhase = reader.ReadUInt16();
				if (!FoliagePlantValid(plant)) return false;
			}
			return !reader.Failed();
		}

		void WriteFoliageBatches(core::ByteWriter &writer, std::span<const FoliageBatch> batches) {
			writer.WriteUInt32(static_cast<uint32_t>(batches.size()));
			for (const FoliageBatch &batch : batches) {
				writer.WriteName(batch.Species);
				writer.WriteUInt32(static_cast<uint32_t>(batch.Count()));
				WriteFoliagePlants(writer, *batch.Instances);
			}
		}

		// Reads into `out` whole or not at all. Bounds and keys are made again, so a
		// file cannot state a box its plants are not in.
		bool ReadFoliageBatches(core::ByteReader &reader, std::vector<FoliageBatch> &out) {
			const uint32_t count = reader.ReadUInt32();
			if (reader.Failed() || count > MAX_FOLIAGE_BATCHES) return false;
			std::vector<FoliageBatch> batches;
			batches.reserve(count);
			size_t total = 0;
			for (uint32_t index = 0; index < count; ++index) {
				const core::Name species = reader.ReadName();
				const uint32_t plants = reader.ReadUInt32();
				total += plants;
				if (reader.Failed() || plants > MAX_FOLIAGE_BATCH_INSTANCES || total > MAX_FOLIAGE_INSTANCES)
					return false;
				std::vector<FoliageInstance> list;
				if (!ReadFoliagePlants(reader, plants, list)) return false;
				FoliageBatch batch = MakeFoliageBatch(species, std::move(list));
				if (batch.Count() == 0) return false;
				batches.push_back(std::move(batch));
			}
			out = std::move(batches);
			return true;
		}

		bool FoliageWithinLimits(std::span<const FoliageBatch> batches) {
			if (batches.size() > MAX_FOLIAGE_BATCHES) return false;
			size_t total = 0;
			for (const FoliageBatch &batch : batches) {
				if (batch.Count() == 0 || batch.Count() > MAX_FOLIAGE_BATCH_INSTANCES || batch.Key == 0)
					return false;
				total += batch.Count();
			}
			return total <= MAX_FOLIAGE_INSTANCES;
		}

		void WriteFoliageFields(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *fields = static_cast<const FoliageField *>(source);
			for (size_t index = 0; index < count; ++index) {
				const FoliageField &field = fields[index];
				writer.WriteUInt32(FIELD_FORMAT);
				writer.WriteBool(field.Enabled);
				writer.WriteName(field.Generator);
				writer.WriteUInt64(field.Seed);
				writer.WriteFloat(field.Size.X);
				writer.WriteFloat(field.Size.Y);
				writer.WriteFloat(field.Size.Z);
				writer.WriteFloat(field.Density);
				WriteFoliageBatches(writer, field.Batches);
			}
		}

		void ReadFoliageFields(core::ByteReader &reader, void *destination, size_t count) {
			auto *fields = static_cast<FoliageField *>(destination);
			for (size_t index = 0; index < count; ++index) {
				FoliageField field;
				if (reader.ReadUInt32() != FIELD_FORMAT) {
					reader.Fail();
					return;
				}
				field.Enabled = reader.ReadBool();
				field.Generator = reader.ReadName();
				field.Seed = reader.ReadUInt64();
				field.Size = {reader.ReadFloat(), reader.ReadFloat(), reader.ReadFloat()};
				field.Density = reader.ReadFloatWithin(0.0f, 100.0f, 1.0f);
				if (reader.Failed() || !ReadFoliageBatches(reader, field.Batches)) {
					reader.Fail();
					return;
				}
				// A script may have set this to anything. That is a field that places
				// nothing sensible, not a file that does not load.
				if (!FoliageVectorValid(field.Size)) field.Size = FoliageField{}.Size;
				fields[index] = std::move(field);
			}
		}

		// Moves whenever the bytes above would, without walking the plants.
		uint64_t FoliageFieldRevision(const void *value) {
			const auto &field = *static_cast<const FoliageField *>(value);
			uint64_t key = MixSignature(field.Enabled ? 1 : 2, field.Generator.Id());
			key = MixSignature(key, field.Seed);
			key = MixSignature(key, std::bit_cast<uint32_t>(field.Size.X));
			key = MixSignature(key, std::bit_cast<uint32_t>(field.Size.Y));
			key = MixSignature(key, std::bit_cast<uint32_t>(field.Size.Z));
			key = MixSignature(key, std::bit_cast<uint32_t>(field.Density));
			for (const FoliageBatch &batch : field.Batches)
				key = MixSignature(key, batch.Key);
			return key;
		}

		void WriteFoliageSpecies(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *rows = static_cast<const FoliageSpecies *>(source);
			for (size_t index = 0; index < count; ++index) {
				const FoliageSpecies &species = rows[index];
				for (const core::Name &mesh : species.Meshes)
					writer.WriteName(mesh);
				for (const float distance : species.LodDistances)
					writer.WriteFloat(distance);
				for (const float value :
					 {species.ImpostorDistance,
					  species.CullDistance,
					  species.WindStrength,
					  species.WindFlutter,
					  species.BendStrength,
					  species.AlphaCutoff,
					  species.Translucency,
					  species.Roughness})
					writer.WriteFloat(value);
				writer.WriteBool(species.CastShadow);
				for (const float value :
					 {species.Spacing,
					  species.MinimumScale,
					  species.MaximumScale,
					  species.MaximumSlope,
					  species.AlignToGround,
					  species.Sink,
					  species.ColourVariation,
					  species.CrownShade,
					  species.TrailSeconds})
					writer.WriteFloat(value);
			}
		}

		// Holds each number to the range of its property, which is what a script is held to.
		void ReadFoliageSpecies(core::ByteReader &reader, void *destination, size_t count) {
			auto *rows = static_cast<FoliageSpecies *>(destination);
			const auto read = [&](float &value, float low, float high) {
				value = reader.ReadFloatWithin(low, high, value);
			};
			for (size_t index = 0; index < count; ++index) {
				FoliageSpecies &species = rows[index] = FoliageSpecies{};
				for (core::Name &mesh : species.Meshes)
					mesh = reader.ReadName();
				for (float &distance : species.LodDistances)
					read(distance, 0.0f, std::numeric_limits<float>::max());
				read(species.ImpostorDistance, -1.0f, 1000000.0f);
				read(species.CullDistance, 0.0f, 1000000.0f);
				read(species.WindStrength, 0.0f, 10.0f);
				read(species.WindFlutter, 0.0f, 1.0f);
				read(species.BendStrength, 0.0f, 1.0f);
				read(species.AlphaCutoff, 0.0f, 1.0f);
				read(species.Translucency, 0.0f, 1.0f);
				read(species.Roughness, 0.0f, 1.0f);
				species.CastShadow = reader.ReadBool();
				read(species.Spacing, 0.01f, 10000.0f);
				read(species.MinimumScale, 0.01f, 100.0f);
				read(species.MaximumScale, 0.01f, 100.0f);
				read(species.MaximumSlope, 0.0f, 90.0f);
				read(species.AlignToGround, 0.0f, 1.0f);
				read(species.Sink, -10.0f, 10.0f);
				read(species.ColourVariation, 0.0f, 1.0f);
				species.CrownShade = FoliageShadeOf(reader.ReadFloat());
				read(species.TrailSeconds, 0.0f, MAXIMUM_TRAIL_SECONDS);
			}
		}

		struct FoliageGenerators {
			std::mutex Lock;
			std::map<uint32_t, FoliageGenerator> Functions;
		};

		FoliageGenerators &FoliageGeneratorTable() {
			static FoliageGenerators table;
			return table;
		}

		// The authored batches as saved text, for a document. Scripts have the byte
		// methods instead.
		ecs::PropertyDescriptor FoliagePlantsProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("Plants");
			property.Type = ecs::PropertyType::String;
			property.Size = sizeof(std::string);
			property.Scriptable = false;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<FoliageField>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const auto *field = store.Get<FoliageField>(instance);
				if (field == nullptr) return false;
				auto &text = *static_cast<std::string *>(out);
				text.clear();
				if (field->Batches.empty()) return true;
				core::ByteWriter writer;
				WriteFoliageBatches(writer, field->Batches);
				text = detail::EncodeSavedBlob(PACKED_BATCHES, writer.Bytes());
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				const std::string &text = *static_cast<const std::string *>(value);
				std::vector<FoliageBatch> batches;
				if (!text.empty()) {
					std::vector<std::byte> bytes;
					if (!detail::DecodeSavedBlob(
							text, RAW_BATCHES, PACKED_BATCHES, MAXIMUM_FIELD_BYTES, bytes
						))
						return false;
					core::ByteReader reader(bytes);
					if (!ReadFoliageBatches(reader, batches) || reader.Remaining() != 0) return false;
				}
				return SetFoliageBatches(store, instance, std::move(batches));
			};
			return property;
		}

		template <size_t Level> ecs::PropertyDescriptor SpeciesMeshProperty(const char *name) {
			ecs::PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = ecs::PropertyType::Name;
			property.Size = sizeof(core::Name);
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<FoliageSpecies>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const auto *species = store.Get<FoliageSpecies>(instance);
				if (species == nullptr) return false;
				*static_cast<core::Name *>(out) = species->Meshes[Level];
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				return ecs::EditComponent<FoliageSpecies>(store, instance, [&](FoliageSpecies &species) {
					species.Meshes[Level] = *static_cast<const core::Name *>(value);
					return true;
				});
			};
			return property;
		}

		template <size_t Level> ecs::PropertyDescriptor SpeciesDistanceProperty(const char *name) {
			ecs::PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = ecs::PropertyType::Float;
			property.Size = sizeof(float);
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<FoliageSpecies>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const auto *species = store.Get<FoliageSpecies>(instance);
				if (species == nullptr) return false;
				*static_cast<float *>(out) = species->LodDistances[Level];
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				const float metres = *static_cast<const float *>(value);
				const auto *species = store.Get<FoliageSpecies>(instance);
				if (species == nullptr || !std::isfinite(metres)) return false;
				const float reach = std::max(metres, 0.0f);
				if (species->LodDistances[Level] != reach)
					store.GetMutableImmediate<FoliageSpecies>(instance)->LodDistances[Level] = reach;
				return true;
			};
			return property;
		}

		int64_t FoliageTileOf(float metres) {
			return static_cast<int64_t>(std::floor(metres / FOLIAGE_TILE_METRES));
		}

		using FoliageTile = std::pair<int64_t, int64_t>;

		FoliageTile FoliageTileOf(const core::Vector3 &position) {
			return {FoliageTileOf(position.X), FoliageTileOf(position.Z)};
		}
	}

	FoliageInstance MakeFoliageInstance(
		const core::CFrame &frame, float scale, const core::Color3 &tint, float windWeight, float windPhase
	) {
		const glm::quat turn = frame.Rotation();
		FoliageInstance plant;
		plant.Position = frame.Position;
		plant.Scale = scale;
		plant.Rotation = {
			PackFoliageSigned(turn.x),
			PackFoliageSigned(turn.y),
			PackFoliageSigned(turn.z),
			PackFoliageSigned(turn.w)
		};
		plant.Tint = PackFoliageByte(tint.R) | PackFoliageByte(tint.G) << 8 | PackFoliageByte(tint.B) << 16 |
					 0xFF000000u;
		plant.WindWeight = static_cast<uint16_t>(std::lround(std::clamp(windWeight, 0.0f, 1.0f) * 65535.0f));
		plant.WindPhase = static_cast<uint16_t>(
			static_cast<uint32_t>((windPhase - std::floor(windPhase)) * 65536.0f) & 0xFFFFu
		);
		return plant;
	}

	core::CFrame FoliageInstanceFrame(const FoliageInstance &instance) {
		const auto part = [&](size_t index) { return float(instance.Rotation[index]) / 32767.0f; };
		const glm::quat turn = glm::normalize(glm::quat(part(3), part(0), part(1), part(2)));
		return core::CFrame(instance.Position, turn);
	}

	FoliageBatch MakeFoliageBatch(core::Name species, std::vector<FoliageInstance> instances) {
		FoliageBatch batch;
		if (!species.IsValid() || instances.empty() || instances.size() > MAX_FOLIAGE_BATCH_INSTANCES ||
			!std::ranges::all_of(instances, FoliagePlantValid))
			return batch;
		// A turn of no length has no direction, and drawing would divide by it.
		for (FoliageInstance &plant : instances)
			if (plant.Rotation == std::array<int16_t, 4>{}) plant.Rotation[3] = 32767;
		batch.Species = species;
		batch.Minimum = batch.Maximum = instances.front().Position;
		batch.SmallestScale = instances.front().Scale;
		uint64_t key = MixSignature(species.Id(), instances.size());
		for (const FoliageInstance &plant : instances) {
			const core::Vector3 &at = plant.Position;
			batch.Minimum = {
				std::min(batch.Minimum.X, at.X),
				std::min(batch.Minimum.Y, at.Y),
				std::min(batch.Minimum.Z, at.Z)
			};
			batch.Maximum = {
				std::max(batch.Maximum.X, at.X),
				std::max(batch.Maximum.Y, at.Y),
				std::max(batch.Maximum.Z, at.Z)
			};
			batch.SmallestScale = std::min(batch.SmallestScale, plant.Scale);
			batch.LargestScale = std::max(batch.LargestScale, plant.Scale);
			std::array<uint64_t, FOLIAGE_INSTANCE_BYTES / 8> words{};
			std::memcpy(words.data(), &plant, sizeof(plant));
			for (const uint64_t word : words)
				key = MixSignature(key, word * 0x9E3779B97F4A7C15ull);
		}
		batch.Key = key == 0 ? 1 : key;
		batch.Instances = std::make_shared<const std::vector<FoliageInstance>>(std::move(instances));
		return batch;
	}

	std::vector<FoliageBatch> BatchFoliage(core::Name species, std::vector<FoliageInstance> instances) {
		std::erase_if(instances, [](const FoliageInstance &plant) { return !FoliagePlantValid(plant); });
		// Stable, so the same plants in the same order always give the same batches.
		std::stable_sort(
			instances.begin(), instances.end(), [](const FoliageInstance &a, const FoliageInstance &b) {
				return FoliageTileOf(a.Position) < FoliageTileOf(b.Position);
			}
		);
		std::vector<FoliageBatch> batches;
		for (size_t first = 0; first < instances.size();) {
			const FoliageTile tile = FoliageTileOf(instances[first].Position);
			size_t last = first;
			while (last < instances.size() && last - first < MAX_FOLIAGE_BATCH_INSTANCES &&
				   FoliageTileOf(instances[last].Position) == tile)
				++last;
			FoliageBatch batch = MakeFoliageBatch(
				species,
				std::vector<FoliageInstance>(
					instances.begin() + ptrdiff_t(first), instances.begin() + ptrdiff_t(last)
				)
			);
			if (batch.Count() != 0) batches.push_back(std::move(batch));
			first = last;
		}
		return batches;
	}

	std::span<const FoliageBatch> FoliageBatchesOf(const ecs::Store &store, ecs::Entity field) {
		const auto *settings = store.Get<FoliageField>(field);
		if (settings == nullptr) return {};
		if (!settings->Generator.IsValid()) return settings->Batches;
		const auto *built = store.Get<FoliageBuilt>(field);
		return built == nullptr ? std::span<const FoliageBatch>{} : built->Batches;
	}

	float FoliageDetail(uint32_t shown, float scale) {
		constexpr float MEANT_FOR = 1440.0f, LEAST = 0.5f;
		const float lines = float(shown) * std::sqrt(std::clamp(scale, 0.0f, 1.0f));
		return std::clamp(lines / MEANT_FOR, LEAST, 1.0f);
	}

	size_t FoliageCount(const ecs::Store &store, ecs::Entity field) {
		size_t count = 0;
		for (const FoliageBatch &batch : FoliageBatchesOf(store, field))
			count += batch.Count();
		return count;
	}

	FoliageSpeciesTable::FoliageSpeciesTable(ecs::Store &store) {
		store.Each<const FoliageSpecies>([&](ecs::Entity entity, const FoliageSpecies &species) {
			Entries[store.InstanceNameOf(entity).Id()].push_back({entity, store.ParentOf(entity), &species});
		});
		for (auto &[name, entries] : Entries)
			std::ranges::sort(entries, {}, [](const Entry &entry) { return entry.Instance.Id; });
	}

	const FoliageSpecies *FoliageSpeciesTable::Find(ecs::Entity field, const core::Name &name) const {
		const auto found = name.IsValid() ? Entries.find(name.Id()) : Entries.end();
		if (found == Entries.end()) return nullptr;
		const auto own = std::ranges::find(found->second, field, &Entry::Parent);
		const bool child = field != ecs::NULL_ENTITY && own != found->second.end();
		return child ? own->Species : found->second.front().Species;
	}

	const FoliageSpecies *FindFoliageSpecies(ecs::Store &store, ecs::Entity field, const core::Name &name) {
		return FoliageSpeciesTable(store).Find(field, name);
	}

	bool SetFoliageBatches(ecs::Store &store, ecs::Entity field, std::vector<FoliageBatch> batches) {
		if (!FoliageMutable(store, field) || !FoliageWithinLimits(batches)) return false;
		store.GetMutable<FoliageField>(field)->Batches = std::move(batches);
		return true;
	}

	bool AddFoliage(
		ecs::Store &store,
		ecs::Entity field,
		const core::Name &species,
		std::vector<FoliageInstance> instances
	) {
		if (!FoliageMutable(store, field) || !species.IsValid()) return false;
		std::map<FoliageTile, std::vector<FoliageInstance>> added;
		// Plants mostly come tile after tile, so the last one is asked first.
		FoliageTile tileOfLast;
		std::vector<FoliageInstance> *last = nullptr;
		for (const FoliageInstance &plant : instances) {
			if (!FoliagePlantValid(plant)) continue;
			const FoliageTile tile = FoliageTileOf(plant.Position);
			if (last == nullptr || tile != tileOfLast) {
				last = &added[tile];
				tileOfLast = tile;
			}
			last->push_back(plant);
		}
		if (added.empty()) return instances.empty();

		std::vector<FoliageBatch> batches;
		// A batch that lies in one of those tiles gives up its plants to the new
		// one, so a brush that adds three plants a stroke does not leave a batch of
		// three each time. A full one is left alone.
		for (const FoliageBatch &batch : store.Get<FoliageField>(field)->Batches) {
			const FoliageTile tile = FoliageTileOf(batch.Minimum);
			const auto here = batch.Species == species && tile == FoliageTileOf(batch.Maximum) &&
									  batch.Count() < MAX_FOLIAGE_BATCH_INSTANCES
								  ? added.find(tile)
								  : added.end();
			if (here == added.end())
				batches.push_back(batch);
			else
				here->second.insert(here->second.begin(), batch.Instances->begin(), batch.Instances->end());
		}
		for (auto &[tile, plants] : added) {
			// All of one tile and all valid, so there is nothing for `BatchFoliage` to sort.
			if (plants.size() <= MAX_FOLIAGE_BATCH_INSTANCES) {
				batches.push_back(MakeFoliageBatch(species, std::move(plants)));
				continue;
			}
			for (size_t first = 0; first < plants.size(); first += MAX_FOLIAGE_BATCH_INSTANCES) {
				const size_t end = std::min(first + MAX_FOLIAGE_BATCH_INSTANCES, plants.size());
				batches.push_back(MakeFoliageBatch(
					species,
					std::vector<FoliageInstance>(
						plants.begin() + ptrdiff_t(first), plants.begin() + ptrdiff_t(end)
					)
				));
			}
		}
		return SetFoliageBatches(store, field, std::move(batches));
	}

	size_t EraseFoliage(
		ecs::Store &store,
		ecs::Entity field,
		const core::Vector3 &centre,
		float radius,
		const core::Name &species
	) {
		if (!FoliageMutable(store, field) || !(radius > 0.0f)) return 0;
		const auto *placed = store.Get<Transform>(field);
		const core::Vector3 at = placed == nullptr ? centre : placed->Frame.PointToObjectSpace(centre);
		const auto gone = [&](const FoliageInstance &plant) {
			return (plant.Position - at).Magnitude() <= radius;
		};
		size_t erased = 0;
		std::vector<FoliageBatch> batches;
		for (const FoliageBatch &batch : store.Get<FoliageField>(field)->Batches) {
			const bool near = batch.Minimum.X - radius <= at.X && batch.Maximum.X + radius >= at.X &&
							  batch.Minimum.Z - radius <= at.Z && batch.Maximum.Z + radius >= at.Z;
			if (!near || (species.IsValid() && batch.Species != species) ||
				std::ranges::none_of(*batch.Instances, gone)) {
				batches.push_back(batch);
				continue;
			}
			std::vector<FoliageInstance> kept;
			for (const FoliageInstance &plant : *batch.Instances)
				if (!gone(plant)) kept.push_back(plant);
			erased += batch.Count() - kept.size();
			if (!kept.empty()) batches.push_back(MakeFoliageBatch(batch.Species, std::move(kept)));
		}
		if (erased != 0) (void)SetFoliageBatches(store, field, std::move(batches));
		return erased;
	}

	std::vector<std::byte> PackFoliageInstances(std::span<const FoliageInstance> instances) {
		core::ByteWriter writer(instances.size() * FOLIAGE_INSTANCE_BYTES);
		WriteFoliagePlants(writer, instances);
		return writer.TakeBytes();
	}

	bool ReadFoliageInstances(std::span<const std::byte> bytes, std::vector<FoliageInstance> &out) {
		if (bytes.size() % FOLIAGE_INSTANCE_BYTES != 0 ||
			bytes.size() > MAX_FOLIAGE_INSTANCES * FOLIAGE_INSTANCE_BYTES)
			return false;
		// The packed form is the struct itself on a little-endian machine, which is
		// every one this engine builds for. A script waits here with all its plants,
		// so they are not read a field at a time.
		static_assert(std::endian::native == std::endian::little);
		static_assert(std::is_trivially_copyable_v<FoliageInstance>);
		std::vector<FoliageInstance> plants(bytes.size() / FOLIAGE_INSTANCE_BYTES);
		if (!plants.empty()) std::memcpy(plants.data(), bytes.data(), bytes.size());
		if (!std::ranges::all_of(plants, FoliagePlantValid)) return false;
		out = std::move(plants);
		return true;
	}

	void RegisterFoliageGenerator(const core::Name &name, FoliageGenerator generator) {
		if (!name.IsValid()) return;
		FoliageGenerators &table = FoliageGeneratorTable();
		const std::lock_guard<std::mutex> held(table.Lock);
		if (generator)
			table.Functions[name.Id()] = std::move(generator);
		else
			table.Functions.erase(name.Id());
	}

	uint64_t
	FoliageRecipe(const FoliageField &field, const core::CFrame &frame, const world::WorldPoint &place) {
		uint64_t recipe = MixSignature(field.Generator.Id(), field.Seed);
		for (const float value : {field.Size.X, field.Size.Y, field.Size.Z, field.Density})
			recipe = MixSignature(recipe, std::bit_cast<uint32_t>(value));
		const glm::quat turn = frame.Rotation();
		for (const float value : {turn.x, turn.y, turn.z, turn.w})
			recipe = MixSignature(recipe, std::bit_cast<uint32_t>(value));
		for (const double value : {place.X, place.Y, place.Z})
			recipe = MixSignature(recipe, static_cast<uint64_t>(std::llround(value * 100.0)));
		return recipe == 0 ? 1 : recipe;
	}

	size_t BuildFoliage(ecs::Store &store, size_t maximumFields) {
		struct Stale {
			ecs::Entity Field;
			uint64_t Recipe;
			core::CFrame Frame;
			world::WorldPoint Place;
		};
		std::vector<Stale> stale;
		const world::WorldOrigin origin = world::WorldOriginOf(store);
		store.Each<const FoliageField, const FoliageBuilt, const Transform>([&](ecs::Entity entity,
																				const FoliageField &field,
																				const FoliageBuilt &built,
																				const Transform &placed) {
			if (!field.Generator.IsValid()) {
				// Its authored batches show again, so what a generator left goes.
				if (built.Recipe != 0) stale.push_back({entity, 0, placed.Frame, {}});
				return;
			}
			const world::WorldPoint place = world::WorldPointOf(origin, placed.Frame.Position);
			const uint64_t recipe = FoliageRecipe(field, placed.Frame, place);
			if (recipe != built.Recipe) stale.push_back({entity, recipe, placed.Frame, place});
		});
		if (stale.empty()) return 0;
		ENGINE_PROFILE_CAT("build foliage", core::ProfileCategory::Terrain);
		ENGINE_DELTA("scene.foliage.fields.build");
		std::ranges::sort(stale, {}, [](const Stale &row) { return row.Field.Id; });
		if (stale.size() > maximumFields) stale.resize(maximumFields);
		for (const Stale &row : stale) {
			FoliageBuilt next{row.Recipe, {}};
			if (row.Recipe != 0) {
				const FoliageField &settings = *store.Get<FoliageField>(row.Field);
				FoliageGenerator generator;
				{
					FoliageGenerators &table = FoliageGeneratorTable();
					const std::lock_guard<std::mutex> held(table.Lock);
					const auto found = table.Functions.find(settings.Generator.Id());
					if (found != table.Functions.end()) generator = found->second;
				}
				if (!generator)
					ENGINE_WARN(
						"foliage: no generator named '{}' on this host, so its field shows nothing",
						settings.Generator.Text()
					);
				else
					next.Batches = generator({store, row.Field, settings, row.Frame, row.Place});
				if (!FoliageWithinLimits(next.Batches)) {
					ENGINE_WARN(
						"foliage: generator '{}' gave an empty batch or more than {} batches or {} plants",
						settings.Generator.Text(),
						MAX_FOLIAGE_BATCHES,
						MAX_FOLIAGE_INSTANCES
					);
					next.Batches.clear();
				}
			}
			store.Set(row.Field, std::move(next));
		}
		return stale.size();
	}

	void InvalidateFoliage(ecs::Store &store, ecs::Entity field) {
		const auto *settings = store.Get<FoliageField>(field);
		if (settings == nullptr || !settings->Generator.IsValid()) return;
		if (auto *built = store.GetMutable<FoliageBuilt>(field)) built->Recipe = 0;
	}

	ecs::ClassId FoliageFieldClass() {
		return ecs::Classes::Find(core::Name("FoliageField"));
	}

	ecs::ClassId FoliageSpeciesClass() {
		return ecs::Classes::Find(core::Name("FoliageSpecies"));
	}

	void RegisterFoliageComponents() {
		ecs::Components::Register<FoliageField>(
			"scene.FoliageField",
			WriteFoliageFields,
			ReadFoliageFields,
			MAXIMUM_FIELD_BYTES,
			FoliageFieldRevision
		);
		// Built again wherever it is needed, so a snapshot holds none of it.
		ecs::Components::Register<FoliageBuilt>(
			"scene.FoliageBuilt",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *rows = static_cast<FoliageBuilt *>(destination);
				for (size_t index = 0; index < count; ++index)
					rows[index] = {};
			}
		);
		ecs::Components::Register<FoliageSpecies>(
			"scene.FoliageSpecies", WriteFoliageSpecies, ReadFoliageSpecies
		);
	}

	void RegisterFoliageClasses(ecs::ClassId instance, ecs::ClassId pvInstance) {
		const ecs::ClassId field = ecs::Classes::Register(
			"FoliageField",
			pvInstance,
			std::array{ecs::Components::Of<FoliageField>(), ecs::Components::Of<FoliageBuilt>()}
		);
		ecs::Classes::Property<&FoliageField::Enabled>(field, "Enabled");
		ecs::Classes::Property<&FoliageField::Generator>(field, "Generator");
		ecs::Classes::Property<&FoliageField::Seed>(field, "Seed");
		ecs::Classes::Property<&FoliageField::Size>(field, "Size");
		ecs::Classes::ClampedProperty<&FoliageField::Density, 0.0f, 100.0f>(field, "Density");
		ecs::Classes::Computed(field, FoliagePlantsProperty());
		TagDeclaredProperties(field, core::Name("Foliage"));
		TagProperty(field, "Enabled", "Behavior");
		constexpr ecs::PropertyDoc FIELD_DOCS[] = {
			{"Enabled", "Whether the field's plants are drawn."},
			{"Generator",
			 "Name of the registered function that places the plants. Empty shows the plants painted or "
			 "added by a script, which are saved and replicated; a generator's are rebuilt on each machine."},
			{"Seed", "What the generator starts its random streams from."},
			{"Size", "The box the generator fills, centred on the field, in metres."},
			{"Density", "Multiplies how many plants the generator places."},
			{"Plants", "The authored plants, packed as text for a saved file."},
		};
		ecs::Classes::Document(field, FIELD_DOCS);

		const ecs::ClassId species = ecs::Classes::Register(
			"FoliageSpecies", instance, std::array{ecs::Components::Of<FoliageSpecies>()}
		);
		ecs::Classes::Computed(species, SpeciesMeshProperty<0>("MeshId"));
		ecs::Classes::Computed(species, SpeciesMeshProperty<1>("Lod1MeshId"));
		ecs::Classes::Computed(species, SpeciesMeshProperty<2>("Lod2MeshId"));
		ecs::Classes::Computed(species, SpeciesMeshProperty<3>("Lod3MeshId"));
		ecs::Classes::Computed(species, SpeciesDistanceProperty<0>("Lod1Distance"));
		ecs::Classes::Computed(species, SpeciesDistanceProperty<1>("Lod2Distance"));
		ecs::Classes::Computed(species, SpeciesDistanceProperty<2>("Lod3Distance"));
		ecs::Classes::ClampedProperty<&FoliageSpecies::ImpostorDistance, -1.0f, 1000000.0f>(
			species, "ImpostorDistance"
		);
		ecs::Classes::ClampedProperty<&FoliageSpecies::CullDistance, 0.0f, 1000000.0f>(
			species, "CullDistance"
		);
		ecs::Classes::ClampedProperty<&FoliageSpecies::WindStrength, 0.0f, 10.0f>(species, "WindStrength");
		ecs::Classes::ClampedProperty<&FoliageSpecies::WindFlutter, 0.0f, 1.0f>(species, "WindFlutter");
		ecs::Classes::ClampedProperty<&FoliageSpecies::BendStrength, 0.0f, 1.0f>(species, "BendStrength");
		ecs::Classes::ClampedProperty<&FoliageSpecies::TrailSeconds, 0.0f, MAXIMUM_TRAIL_SECONDS>(
			species, "TrailSeconds"
		);
		ecs::Classes::ClampedProperty<&FoliageSpecies::AlphaCutoff, 0.0f, 1.0f>(species, "AlphaCutoff");
		ecs::Classes::ClampedProperty<&FoliageSpecies::Translucency, 0.0f, 1.0f>(species, "Translucency");
		ecs::Classes::ClampedProperty<&FoliageSpecies::Roughness, 0.0f, 1.0f>(species, "Roughness");
		ecs::Classes::Computed(
			species, FoliageShadeProperty<FoliageSpecies, &FoliageSpecies::CrownShade>("CrownShade")
		);
		ecs::Classes::Property<&FoliageSpecies::CastShadow>(species, "CastShadow");
		TagDeclaredProperties(species, core::Name("Rendering"));
		for (const std::string_view property :
			 {"MeshId",
			  "Lod1MeshId",
			  "Lod2MeshId",
			  "Lod3MeshId",
			  "Lod1Distance",
			  "Lod2Distance",
			  "Lod3Distance",
			  "ImpostorDistance",
			  "CullDistance"})
			TagProperty(species, property, "LOD");
		TagProperty(species, "WindStrength", "Wind");
		TagProperty(species, "WindFlutter", "Wind");
		TagProperty(species, "BendStrength", "Wind");
		TagProperty(species, "TrailSeconds", "Wind");

		ecs::Classes::ClampedProperty<&FoliageSpecies::Spacing, 0.01f, 10000.0f>(species, "Spacing");
		ecs::Classes::ClampedProperty<&FoliageSpecies::MinimumScale, 0.01f, 100.0f>(species, "MinimumScale");
		ecs::Classes::ClampedProperty<&FoliageSpecies::MaximumScale, 0.01f, 100.0f>(species, "MaximumScale");
		ecs::Classes::ClampedProperty<&FoliageSpecies::MaximumSlope, 0.0f, 90.0f>(species, "MaximumSlope");
		ecs::Classes::ClampedProperty<&FoliageSpecies::AlignToGround, 0.0f, 1.0f>(species, "AlignToGround");
		ecs::Classes::ClampedProperty<&FoliageSpecies::Sink, -10.0f, 10.0f>(species, "Sink");
		ecs::Classes::ClampedProperty<&FoliageSpecies::ColourVariation, 0.0f, 1.0f>(
			species, "ColourVariation"
		);
		for (const std::string_view property :
			 {"Spacing",
			  "MinimumScale",
			  "MaximumScale",
			  "MaximumSlope",
			  "AlignToGround",
			  "Sink",
			  "ColourVariation"})
			TagProperty(species, property, "Placement");
		constexpr ecs::PropertyDoc SPECIES_DOCS[] = {
			{"MeshId", "The plant's finest mesh. Its origin is where the plant meets the ground."},
			{"Lod1MeshId", "The next coarser mesh. The first empty level ends the ladder."},
			{"Lod2MeshId", "The mesh after that."},
			{"Lod3MeshId", "The coarsest mesh."},
			{"Lod1Distance",
			 "Metres at which level one takes over, through a lens of 70 degrees in a picture of 1440 lines "
			 "or more. Fewer lines bring it nearer: at 1080 to three quarters, at 720 and below to half. 0 "
			 "works it out from size on screen."},
			{"Lod2Distance", "The same for level two; 0 works it out."},
			{"Lod3Distance", "The same for level three; 0 works it out."},
			{"ImpostorDistance", "Metres at which a flat image takes over; 0 works it out, -1 never."},
			{"CullDistance", "Metres past which the plant is not drawn; 0 never hides it."},
			{"WindStrength", "Metres the top of the plant leans in a wind of 10 m/s."},
			{"WindFlutter", "Metres its leaves shake in the same wind."},
			{"BendStrength", "How far a character who walks through pushes the plant over, 0 to 1."},
			{"TrailSeconds",
			 "Seconds the way of whoever pushed through can still be seen, up to three times as long where "
			 "many went. 0 stands up again within a second."},
			{"AlphaCutoff", "Texture alpha below this is a hole."},
			{"Translucency", "How much light passes through a leaf from behind, 0 to 1."},
			{"Roughness", "Surface roughness, 0 to 1."},
			{"CrownShade",
			 "How much light the plant's leaves stop, for each other and for what is under them: 1 as much "
			 "as "
			 "they do, 0 none."},
			{"CastShadow", "Whether the plant casts sun shadows."},
			{"Spacing", "Least distance between two plants the scatter brush places, in metres."},
			{"MinimumScale", "Smallest random scale the scatter brush gives."},
			{"MaximumScale", "Largest random scale the scatter brush gives."},
			{"MaximumSlope", "Steepest ground the scatter brush places it on, in degrees from level."},
			{"AlignToGround", "0 stands upright, 1 leans with the ground."},
			{"Sink", "Metres the plant is pushed into the ground."},
			{"ColourVariation", "How far the random tint strays from white, 0 to 1."},
		};
		ecs::Classes::Document(species, SPECIES_DOCS);
	}
}
