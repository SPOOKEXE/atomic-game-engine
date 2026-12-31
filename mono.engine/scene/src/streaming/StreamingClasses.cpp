#include "../PropertyTags.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/ShardBirths.hpp>
#include <engine/scene/streaming/ShardCommons.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/ShardPassenger.hpp>
#include <engine/scene/streaming/ShardPiles.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldOrigin.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <span>

namespace engine::scene {

	namespace {
		using ecs::Classes;
		using ecs::Components;
		using ecs::ComponentSet;
		using ecs::PropertyDescriptor;
		using ecs::PropertyKind;
		using ecs::PropertyType;

		constexpr std::array<std::string_view, 3> CELL_POLICIES{
			"Streamed", "AlwaysLoaded", "PresentationOnly"
		};
		constexpr std::array<std::string_view, 5> CELL_SIMULATIONS{
			"Automatic", "AlwaysSimulate", "SuspendWhenEmpty", "UnloadWhenEmpty", "OfflineAdvance"
		};
		constexpr std::array<std::string_view, 3> STREAMING_MODES{"Automatic", "AlwaysLoaded", "Children"};

		constexpr ecs::PropertyDoc STREAMING_SERVICE_PROPERTY_DOCS[] = {
			{"Enabled", "Whether this world is cut into cells. Off, all of it is loaded for everybody."},
			{"CellSize", "Cell edge on each axis, in metres. Bake the cells again after changing it."},
			{"NearRange", "Cells this close to a viewer are loaded before anything else, in metres."},
			{"StreamingRange", "Distance at which a cell is loaded, in metres."},
			{"LeaveRange", "Distance to which a loaded cell is kept, in metres. At least `StreamingRange`."},
			{"SimulationRange",
			 "Distance to anybody within which a cell is simulated, in metres. Counts for cells whose "
			 "`Simulation` lets them rest."},
			{"Simulation",
			 "What a cell does while nobody is within `SimulationRange`, for every cell that leaves its own "
			 "on "
			 "`Automatic`. `Automatic` here is `AlwaysSimulate`."},
			{"AudioRange", "Distance at which the listener asks for cells, in metres."},
			{"OriginDistance",
			 "How far the players may get from the world's origin before the origin moves to them, in "
			 "metres. Positions stay exact near it. 0 never moves it, or with a "
			 "`TerrainPlanet` in the world from 2048 on. Anything under 1024 counts as 1024. See "
			 "`OriginMoved`."},
			{"LookaheadSeconds", "How far ahead a moving viewer is followed, in seconds."},
			{"GraceSeconds", "How long a cell nobody wants stays loaded, in seconds."},
			{"PlaceholderFade",
			 "How long a hidden placeholder takes to appear or go, in seconds. 0 is at once."},
			{"FarPlaceholderRange",
			 "Distance past which cells show the `FarPlaceholder` they share in place of their own, in "
			 "metres."},
			{"MaxActiveCells", "Most cells loaded at once."},
			{"ActivationsPerTick", "Most cells that appear in one tick."},
			{"MemoryBudget", "Most loaded cell content, in mebibytes."},
			{"StagingBudget", "Most decoded content waiting to appear, in mebibytes."},
		};
		constexpr ecs::PropertyDoc STREAMING_CELL_PROPERTY_DOCS[] = {
			{"Coordinate", "Grid position of the cell, in whole cells from the origin."},
			{"Policy",
			 "`Streamed` loads the cell near a viewer. `AlwaysLoaded` never lets it go. "
			 "`PresentationOnly` is scenery that each client builds from its own copy of the bundle."},
			{"Simulation",
			 "What the cell does while nobody is within `SimulationRange`. `Automatic` takes the service's. "
			 "`AlwaysSimulate` keeps it going. `SuspendWhenEmpty` stops its bodies, characters, animations "
			 "and "
			 "scripts where they are. `UnloadWhenEmpty` also takes the cell out of the world once nobody is "
			 "in "
			 "range, and keeps what changed in it. `OfflineAdvance` is that, and `CellResumed` says how long "
			 "it "
			 "was away."},
			{"PriorityBias", "Moves the cell within its priority class. Larger loads first."},
			{"Bundle", "Content name of the cell's baked bundle. Written by a bake."},
			{"BundleRoot", "Content root of that bundle, as 64 lowercase hex characters. Written by a bake."},
			{"ReachMinimum", "Lowest cell the contents touch. Written with the membership."},
			{"ReachMaximum", "Highest cell the contents touch. Written with the membership."},
			{"Placeholder",
			 "An always-loaded instance shown while this cell is not. Its parts with `Visible` off fade in "
			 "and out and are drawn nowhere else. The others are switched on and off."},
			{"FarPlaceholder",
			 "One that several cells share, shown in place of their own while the viewer is past "
			 "`FarPlaceholderRange` and none of them is loaded."},
		};
		constexpr ecs::PropertyDoc STREAMING_MODE_PROPERTY_DOCS[] = {
			{"StreamingMode",
			 "`Automatic` puts the instance in the cell its pivot is in. `AlwaysLoaded` keeps it and "
			 "everything in it out of every cell. `Children` keeps it loaded and places each child on its "
			 "own."},
		};

		world::CellCoordinate CellOfVector(const core::Vector3 &value) {
			return {
				static_cast<int32_t>(value.X), static_cast<int32_t>(value.Y), static_cast<int32_t>(value.Z)
			};
		}

		bool IsCellVector(const core::Vector3 &value) {
			// What a float holds of an `int32_t` without overflowing it.
			constexpr float WHOLE = static_cast<float>(1 << 30);
			for (const float axis : {value.X, value.Y, value.Z})
				if (!std::isfinite(axis) || axis != std::floor(axis) || std::abs(axis) > WHOLE) return false;
			return world::IsValid(CellOfVector(value));
		}

		core::Vector3 VectorOfCell(const world::CellCoordinate &cell) {
			return {static_cast<float>(cell.X), static_cast<float>(cell.Y), static_cast<float>(cell.Z)};
		}

		// A property that is one value of one component, through a getter and a
		// setter that may refuse. A getter written inside a template takes
		// `const auto &`: MSVC drops the const from a parameter that names the
		// template's own type.
		template <class Component, class Value, auto Read, auto Write>
		PropertyDescriptor StreamingField(std::string_view name, PropertyType type) {
			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = type;
			property.Size = sizeof(Value);
			property.Kind = PropertyKind::Computed;
			property.Reads = &ComponentSet::Intern({Components::Of<Component>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) {
				const Component *row = store.Get<Component>(instance);
				*static_cast<Value *>(out) = Read(row == nullptr ? Component{} : *row);
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) {
				const Component *row = store.Get<Component>(instance);
				Component updated = row == nullptr ? Component{} : *row;
				if (!Write(updated, *static_cast<const Value *>(value))) return false;
				ecs::WriteComponent(store, instance, updated);
				return true;
			};
			return property;
		}

		template <auto Member, int32_t Low, int32_t High>
		PropertyDescriptor StreamingCount(std::string_view name) {
			return StreamingField<
				StreamingSettings,
				int32_t,
				[](const StreamingSettings &row) { return row.*Member; },
				[](StreamingSettings &row, const int32_t &value) {
					row.*Member = std::clamp(value, Low, High);
					return true;
				}>(name, PropertyType::Int32);
		}

		template <auto Member> PropertyDescriptor StreamingCoordinate(std::string_view name) {
			return StreamingField<
				StreamingCellDeclaration,
				core::Vector3,
				[](const StreamingCellDeclaration &row) { return VectorOfCell(Member(row)); },
				[](StreamingCellDeclaration &row, const core::Vector3 &value) {
					if (!IsCellVector(value)) return false;
					Member(row) = CellOfVector(value);
					return true;
				}>(name, PropertyType::Vector3);
		}

		template <class Enum>
		bool ParseMember(std::span<const std::string_view> names, core::Name name, Enum &out) {
			for (size_t index = 0; index < names.size(); index++) {
				if (name != core::Name(names[index])) continue;
				out = static_cast<Enum>(index);
				return true;
			}
			return false;
		}

		PropertyDescriptor CellPolicyProperty() {
			PropertyDescriptor property = StreamingField<
				StreamingCellDeclaration,
				core::Name,
				[](const StreamingCellDeclaration &row) {
					return core::Name(CELL_POLICIES[std::min<size_t>(static_cast<size_t>(row.Policy), 2)]);
				},
				[](StreamingCellDeclaration &row, const core::Name &value) {
					return ParseMember(CELL_POLICIES, value, row.Policy);
				}>("Policy", PropertyType::Enum);
			property.EnumName = core::Name("StreamingCellPolicy");
			return property;
		}

		template <class Component> PropertyDescriptor SimulationProperty() {
			PropertyDescriptor property = StreamingField<
				Component,
				core::Name,
				[](const auto &row) {
					return core::Name(
						CELL_SIMULATIONS[std::min<size_t>(static_cast<size_t>(row.Simulation), 4)]
					);
				},
				[](Component &row, const core::Name &value) {
					return ParseMember(CELL_SIMULATIONS, value, row.Simulation);
				}>("Simulation", PropertyType::Enum);
			property.EnumName = core::Name("StreamingCellSimulation");
			return property;
		}

		PropertyDescriptor BundleRootProperty() {
			return StreamingField<
				StreamingCellDeclaration,
				std::string,
				[](const StreamingCellDeclaration &row) {
					constexpr std::string_view DIGITS = "0123456789abcdef";
					std::string text;
					if (row.Root == decltype(row.Root){}) return text;
					for (const uint8_t byte : row.Root) {
						text.push_back(DIGITS[byte >> 4]);
						text.push_back(DIGITS[byte & 15]);
					}
					return text;
				},
				[](StreamingCellDeclaration &row, const std::string &value) {
					decltype(row.Root) root{};
					if (!value.empty()) {
						if (value.size() != root.size() * 2) return false;
						for (size_t index = 0; index < value.size(); index++) {
							const char digit = value[index];
							uint8_t nibble = 0;
							if (digit >= '0' && digit <= '9')
								nibble = static_cast<uint8_t>(digit - '0');
							else if (digit >= 'a' && digit <= 'f')
								nibble = static_cast<uint8_t>(digit - 'a' + 10);
							else
								return false;
							root[index / 2] = static_cast<uint8_t>(root[index / 2] << 4 | nibble);
						}
					}
					row.Root = root;
					return true;
				}>("BundleRoot", PropertyType::String);
		}

		PropertyDescriptor StreamingModeProperty() {
			PropertyDescriptor property;
			property.Name = core::Name("StreamingMode");
			property.Type = PropertyType::Enum;
			property.EnumName = core::Name("StreamingMode");
			property.Size = sizeof(core::Name);
			// Attaches and detaches a row, so an automatic instance carries
			// nothing.
			property.Kind = PropertyKind::Structural;
			property.Reads = &ComponentSet::Intern({Components::Of<StreamingOverride>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) {
				const auto *row = store.Get<StreamingOverride>(instance);
				const size_t mode = row == nullptr ? 0 : std::min<size_t>(static_cast<size_t>(row->Mode), 2);
				*static_cast<core::Name *>(out) = core::Name(STREAMING_MODES[mode]);
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) {
				StreamingOverride row;
				if (!ParseMember(STREAMING_MODES, *static_cast<const core::Name *>(value), row.Mode))
					return false;
				if (row.Mode != StreamingMode::Automatic)
					ecs::WriteComponent(store, instance, row);
				else if (store.Has<StreamingOverride>(instance))
					store.Remove<StreamingOverride>(instance);
				return true;
			};
			return property;
		}

		// Everything before the name is plain numbers.
		constexpr size_t SETTINGS_NUMBERS = offsetof(StreamingSettings, Place);

		void WriteSettings(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *rows = static_cast<const StreamingSettings *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteRaw(&rows[index], SETTINGS_NUMBERS);
				writer.WriteName(rows[index].Place);
			}
		}

		void ReadSettings(core::ByteReader &reader, void *destination, size_t count) {
			auto *rows = static_cast<StreamingSettings *>(destination);
			for (size_t index = 0; index < count; index++) {
				// Read as bytes, because a hostile one is not a `bool`.
				std::array<std::byte, SETTINGS_NUMBERS> numbers{};
				(void)reader.ReadRaw(numbers.data(), numbers.size());
				const size_t enabled = offsetof(StreamingSettings, Enabled);
				const size_t bundles = offsetof(StreamingSettings, SceneryFromBundles);
				const size_t simulation = offsetof(StreamingSettings, Simulation);
				if (numbers[enabled] > std::byte{1} || numbers[bundles] > std::byte{1} ||
					numbers[simulation] > std::byte{CELL_SIMULATIONS.size() - 1}) {
					reader.Fail();
					return;
				}
				std::memcpy(static_cast<void *>(&rows[index]), numbers.data(), numbers.size());
				rows[index].Place = reader.ReadName();
			}
		}

		void WriteCoordinate(core::ByteWriter &writer, const world::CellCoordinate &cell) {
			writer.WriteInt32(cell.X);
			writer.WriteInt32(cell.Y);
			writer.WriteInt32(cell.Z);
		}

		world::CellCoordinate ReadCoordinate(core::ByteReader &reader) {
			world::CellCoordinate cell;
			cell.X = reader.ReadInt32();
			cell.Y = reader.ReadInt32();
			cell.Z = reader.ReadInt32();
			return cell;
		}

		void WriteDeclarations(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *cells = static_cast<const StreamingCellDeclaration *>(source);
			for (size_t index = 0; index < count; index++) {
				const StreamingCellDeclaration &cell = cells[index];
				WriteCoordinate(writer, cell.Coordinate);
				WriteCoordinate(writer, cell.Reach.Minimum);
				WriteCoordinate(writer, cell.Reach.Maximum);
				writer.WriteUInt8(static_cast<uint8_t>(cell.Policy));
				writer.WriteUInt8(static_cast<uint8_t>(cell.Simulation));
				writer.WriteFloat(cell.PriorityBias);
				writer.WriteName(cell.Bundle);
				writer.WriteRaw(cell.Root.data(), cell.Root.size());
				writer.WriteUInt64(cell.Placeholder.Id);
				writer.WriteUInt64(cell.FarPlaceholder.Id);
			}
		}

		void ReadDeclarations(core::ByteReader &reader, void *destination, size_t count) {
			auto *cells = static_cast<StreamingCellDeclaration *>(destination);
			for (size_t index = 0; index < count; index++) {
				StreamingCellDeclaration &cell = cells[index];
				cell.Coordinate = ReadCoordinate(reader);
				cell.Reach.Minimum = ReadCoordinate(reader);
				cell.Reach.Maximum = ReadCoordinate(reader);
				const uint8_t policy = reader.ReadUInt8();
				cell.Policy = static_cast<world::CellPolicy>(policy);
				const uint8_t simulation = reader.ReadUInt8();
				cell.Simulation = static_cast<world::CellSimulation>(simulation);
				cell.PriorityBias = reader.ReadFloat();
				cell.Bundle = reader.ReadName();
				(void)reader.ReadRaw(cell.Root.data(), cell.Root.size());
				cell.Placeholder.Id = reader.ReadUInt64();
				cell.FarPlaceholder.Id = reader.ReadUInt64();
				if (policy > static_cast<uint8_t>(world::CellPolicy::PresentationOnly) ||
					simulation >= CELL_SIMULATIONS.size() || !std::isfinite(cell.PriorityBias) ||
					!world::IsValid(cell.Coordinate) || !world::IsValid(cell.Reach.Minimum) ||
					!world::IsValid(cell.Reach.Maximum))
					reader.Fail();
			}
		}
	}

	void RegisterStreamingComponents() {
		static_assert(sizeof(StreamingSettings) == 76, "StreamingSettings holds no padding");
		Components::Register<StreamingSettings>("scene.StreamingSettings", WriteSettings, ReadSettings);
		Components::Register<StreamingCellDeclaration>(
			"scene.StreamingCellDeclaration", WriteDeclarations, ReadDeclarations
		);
		Components::Register<CellMember>("scene.CellMember");
		Components::Register<CellCoverage>("scene.CellCoverage");
		Components::Register<StreamingOverride>("scene.StreamingOverride");
		// This process's own progress: a snapshot restores a world whose cells
		// have not been asked for yet.
		Components::Register<CellResidency>(
			"scene.CellResidency",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *rows = static_cast<CellResidency *>(destination);
				for (size_t row = 0; row < count; row++)
					rows[row] = {};
			}
		);
		RegisterStreamingLeaseComponents();
		RegisterCellSimulationComponents();
		RegisterWorldOriginComponents();
		RegisterWorldShardComponent();
		RegisterShardGhostComponents();
		RegisterShardPileComponents();
		RegisterShardCommonComponents();
		RegisterShardPassengerComponent();
		RegisterShardBirthComponent();
		RegisterStreamingRegionComponents();
	}

	ecs::ClassId StreamingCellClass() {
		static const ecs::ClassId cell = [] {
			ecs::EnumTable::Register("StreamingCellPolicy", CELL_POLICIES);
			ecs::EnumTable::Register("StreamingCellSimulation", CELL_SIMULATIONS);
			const ecs::ClassId id = Classes::Register(
				"StreamingCell",
				Classes::RegisterInstanceRoot(),
				std::array{Components::Of<StreamingCellDeclaration>()}
			);
			using Cell = StreamingCellDeclaration;
			// A coordinate that moves takes the reach with it, so a cell made by
			// hand covers itself.
			PropertyDescriptor coordinate = StreamingField<
				Cell,
				core::Vector3,
				[](const Cell &row) { return VectorOfCell(row.Coordinate); },
				[](Cell &row, const core::Vector3 &value) {
					if (!IsCellVector(value)) return false;
					row.Coordinate = CellOfVector(value);
					if (!row.Reach.Contains(row.Coordinate)) row.Reach = {row.Coordinate, row.Coordinate};
					return true;
				}>("Coordinate", PropertyType::Vector3);
			Classes::Computed(id, coordinate);
			Classes::Computed(
				id, StreamingCoordinate<[](auto &row) -> auto & { return row.Reach.Minimum; }>("ReachMinimum")
			);
			Classes::Computed(
				id, StreamingCoordinate<[](auto &row) -> auto & { return row.Reach.Maximum; }>("ReachMaximum")
			);
			Classes::Computed(id, CellPolicyProperty());
			Classes::Computed(id, SimulationProperty<Cell>());
			Classes::ClampedProperty<&Cell::PriorityBias, -1'000.0f, 1'000.0f>(id, "PriorityBias");
			Classes::Property<&Cell::Bundle>(id, "Bundle");
			Classes::Computed(id, BundleRootProperty());
			Classes::Property<&Cell::Placeholder>(id, "Placeholder");
			Classes::Property<&Cell::FarPlaceholder>(id, "FarPlaceholder");
			TagDeclaredProperties(id, core::Name("Streaming"));
			Classes::Document(id, STREAMING_CELL_PROPERTY_DOCS);
			return id;
		}();
		return cell;
	}

	void RegisterStreamingClasses(ecs::ClassId service) {
		using Settings = StreamingSettings;
		using world::cell_limits::CELLS_PER_WORLD;
		using world::cell_limits::RANGE;
		Classes::Property<&Settings::Enabled>(service, "Enabled");
		Classes::Computed(
			service,
			StreamingField<
				Settings,
				core::Vector3,
				[](const Settings &row) { return row.CellSize; },
				[](Settings &row, const core::Vector3 &value) {
					if (!world::CellGrid{value}.IsValid()) return false;
					row.CellSize = value;
					return true;
				}>("CellSize", PropertyType::Vector3)
		);
		Classes::ClampedProperty<&Settings::NearRange, 0.0f, RANGE>(service, "NearRange");
		Classes::ClampedProperty<&Settings::StreamingRange, 0.0f, RANGE>(service, "StreamingRange");
		Classes::ClampedProperty<&Settings::LeaveRange, 0.0f, RANGE>(service, "LeaveRange");
		Classes::ClampedProperty<&Settings::SimulationRange, 0.0f, RANGE>(service, "SimulationRange");
		Classes::ClampedProperty<&Settings::AudioRange, 0.0f, RANGE>(service, "AudioRange");
		Classes::ClampedProperty<&Settings::OriginDistance, 0.0f, RANGE>(service, "OriginDistance");
		Classes::ClampedProperty<&Settings::LookaheadSeconds, 0.0f, 10.0f>(service, "LookaheadSeconds");
		Classes::ClampedProperty<&Settings::GraceSeconds, 0.0f, 600.0f>(service, "GraceSeconds");
		Classes::ClampedProperty<&Settings::PlaceholderFade, 0.0f, 10.0f>(service, "PlaceholderFade");
		Classes::ClampedProperty<&Settings::FarPlaceholderRange, 0.0f, RANGE>(service, "FarPlaceholderRange");
		Classes::Computed(
			service,
			StreamingCount<&Settings::MaximumActiveCells, 1, static_cast<int32_t>(CELLS_PER_WORLD)>(
				"MaxActiveCells"
			)
		);
		Classes::Computed(
			service, StreamingCount<&Settings::ActivationsPerTick, 1, 1'024>("ActivationsPerTick")
		);
		Classes::Computed(
			service, StreamingCount<&Settings::MemoryBudgetMegabytes, 1, 65'536>("MemoryBudget")
		);
		Classes::Computed(
			service, StreamingCount<&Settings::StagingBudgetMegabytes, 1, 1'024>("StagingBudget")
		);
		Classes::Computed(service, SimulationProperty<Settings>());
		TagDeclaredProperties(service, core::Name("Streaming"));
		Classes::Document(service, STREAMING_SERVICE_PROPERTY_DOCS);

		ecs::EnumTable::Register("StreamingMode", STREAMING_MODES);
		for (const std::string_view name : {"PVInstance", "Folder"}) {
			const ecs::ClassId owner = Classes::Find(core::Name(name));
			Classes::Computed(owner, StreamingModeProperty());
			TagProperty(owner, "StreamingMode", "Streaming");
			Classes::Document(owner, STREAMING_MODE_PROPERTY_DOCS);
		}
		(void)StreamingCellClass();
		(void)StreamingRegionClass();
	}
}
