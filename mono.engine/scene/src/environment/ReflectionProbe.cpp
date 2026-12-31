#include "../PropertyTags.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/environment/ReflectionProbe.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <string_view>
#include <vector>

namespace engine::scene {
	namespace {
		constexpr float LEAST_METRES = 0.25f, MOST_METRES = 10000.0f, MOST_LIGHT = 16.0f;

		// Brings a row into its limits, or says false for numbers that mean nothing.
		bool Settle(ReflectionProbe &row) {
			for (const float value :
				 {row.Size.X,
				  row.Size.Y,
				  row.Size.Z,
				  row.Offset.X,
				  row.Offset.Y,
				  row.Offset.Z,
				  row.Intensity,
				  row.Fade})
				if (!std::isfinite(value)) return false;
			const std::array sides{&row.Size.X, &row.Size.Y, &row.Size.Z};
			const std::array offsets{&row.Offset.X, &row.Offset.Y, &row.Offset.Z};
			for (size_t axis = 0; axis < 3; ++axis) {
				*sides[axis] = std::clamp(*sides[axis], LEAST_METRES, MOST_METRES);
				// Off the sides, so that every way out of the box has a length.
				const float most = *sides[axis] * 0.49f;
				*offsets[axis] = std::clamp(*offsets[axis], -most, most);
			}
			row.Intensity = std::clamp(row.Intensity, 0.0f, MOST_LIGHT);
			row.Fade = std::clamp(row.Fade, 0.0f, MOST_METRES);
			row.Resolution = ReflectionResolution(row.Resolution);
			return true;
		}

		// A property whose write keeps the whole row in its limits.
		template <auto Member, ecs::PropertyType Type, class Value>
		ecs::PropertyDescriptor SettledProperty(const char *name) {
			ecs::PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = Type;
			property.Size = sizeof(Value);
			property.Kind = ecs::PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<ReflectionProbe>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const auto *probe = store.Get<ReflectionProbe>(instance);
				if (probe == nullptr) return false;
				*static_cast<Value *>(out) = Value(probe->*Member);
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				return ecs::EditComponent<ReflectionProbe>(store, instance, [value](ReflectionProbe &next) {
					const Value asked = *static_cast<const Value *>(value);
					if constexpr (Type == ecs::PropertyType::Int32)
						next.*Member = ReflectionResolution(asked);
					else
						next.*Member = asked;
					return Settle(next);
				});
			};
			return property;
		}

		constexpr ecs::PropertyDoc REFLECTION_PROBE_DOCS[] = {
			{"Size",
			 "Metres of the box whose shining things it is for, round its Position. Make it the room, from "
			 "wall to wall: what is reflected is taken to lie on its sides."},
			{"Offset",
			 "Metres from the middle of the box to where the picture is taken from. Move it when something "
			 "stands in the middle. Bake again after a change."},
			{"Resolution",
			 "Texels along a side of the picture: 64, 128, 256 or 512. Bake again after a change."},
			{"Intensity", "Multiplies the baked light, 0 to 16."},
			{"Fade",
			 "Metres inside the sides of the box over which its reflections fade in. 0 for a room, whose "
			 "walls are the sides."},
			{"Baked",
			 "The picture of what is round the probe. The bake sets it. A script may name another one, with "
			 "the lamps on for one with them off."},
			{"Enabled", "Whether anything reflects its picture."},
		};
	}

	uint32_t ReflectionResolution(int64_t asked) {
		return std::bit_ceil(
			uint32_t(std::clamp<int64_t>(asked, MINIMUM_REFLECTION_RESOLUTION, MAXIMUM_REFLECTION_RESOLUTION))
		);
	}

	ReflectionProbeState ReflectionProbeStateOf(const core::CFrame &frame, const ReflectionProbe &probe) {
		return {frame, probe.Size, probe.Offset, probe.Intensity, probe.Fade, probe.Baked};
	}

	size_t ResolveReflectionProbes(const ecs::Store &store, std::span<ReflectionProbeState> out) {
		struct Found {
			ReflectionProbeState State;
			float Room;
			ecs::Entity Source;
		};
		static thread_local std::vector<Found> found;
		found.clear();
		const_cast<ecs::Store &>(store)
			.Query<const ReflectionProbe, const Transform>()
			.Without<OutsideWorld>()
			.Each([&](ecs::Entity entity, const ReflectionProbe &probe, const Transform &place) {
				if (!probe.Enabled || !probe.Baked.IsValid() || probe.Intensity <= 0.0f) return;
				found.push_back({
					ReflectionProbeStateOf(place.Frame, probe),
					probe.Size.X * probe.Size.Y * probe.Size.Z,
					entity,
				});
			});
		std::ranges::sort(found, [](const Found &left, const Found &right) {
			return left.Room != right.Room ? left.Room < right.Room : left.Source.Id < right.Source.Id;
		});
		const size_t count = std::min(found.size(), out.size());
		for (size_t index = 0; index < count; ++index)
			out[index] = found[index].State;
		return count;
	}

	ecs::ClassId ReflectionProbeClass() {
		static const ecs::ClassId klass =
			(RegisterSceneClasses(), ecs::Classes::Find(core::Name("ReflectionProbe")));
		return klass;
	}

	void RegisterReflectionProbeComponent() {
		ecs::Components::Register<ReflectionProbe>(
			"scene.ReflectionProbe",
			[](core::ByteWriter &writer, const void *source, size_t count) {
				for (const ReflectionProbe &row :
					 std::span(static_cast<const ReflectionProbe *>(source), count)) {
					for (const float value :
						 {row.Size.X,
						  row.Size.Y,
						  row.Size.Z,
						  row.Offset.X,
						  row.Offset.Y,
						  row.Offset.Z,
						  row.Intensity,
						  row.Fade})
						writer.WriteFloat(value);
					writer.WriteUInt32(row.Resolution);
					writer.WriteName(row.Baked);
					writer.WriteUInt32(row.Enabled ? 1u : 0u);
				}
			},
			[](core::ByteReader &reader, void *destination, size_t count) {
				for (ReflectionProbe &row : std::span(static_cast<ReflectionProbe *>(destination), count)) {
					for (float *const value :
						 {&row.Size.X,
						  &row.Size.Y,
						  &row.Size.Z,
						  &row.Offset.X,
						  &row.Offset.Y,
						  &row.Offset.Z,
						  &row.Intensity,
						  &row.Fade})
						*value = reader.ReadFloat();
					row.Resolution = reader.ReadUInt32();
					row.Baked = reader.ReadName();
					row.Enabled = reader.ReadUInt32() != 0;
					if (Settle(row)) continue;
					row = {};
					reader.Fail();
				}
			}
		);
	}

	void RegisterReflectionProbeClass(ecs::ClassId pvInstance) {
		const ecs::ClassId klass = ecs::Classes::Register(
			"ReflectionProbe", pvInstance, std::array{ecs::Components::Of<ReflectionProbe>()}
		);
		using enum ecs::PropertyType;
		ecs::Classes::Computed(
			klass, SettledProperty<&ReflectionProbe::Size, Vector3, core::Vector3>("Size")
		);
		ecs::Classes::Computed(
			klass, SettledProperty<&ReflectionProbe::Offset, Vector3, core::Vector3>("Offset")
		);
		ecs::Classes::Computed(
			klass, SettledProperty<&ReflectionProbe::Resolution, Int32, int32_t>("Resolution")
		);
		ecs::Classes::ClampedProperty<&ReflectionProbe::Intensity, 0.0f, MOST_LIGHT>(klass, "Intensity");
		ecs::Classes::ClampedProperty<&ReflectionProbe::Fade, 0.0f, MOST_METRES>(klass, "Fade");
		ecs::Classes::Property<&ReflectionProbe::Baked>(klass, "Baked");
		ecs::Classes::Property<&ReflectionProbe::Enabled>(klass, "Enabled");
		ecs::Classes::Document(klass, REFLECTION_PROBE_DOCS);
		TagDeclaredProperties(klass, core::Name("Lighting"));
		TagProperty(klass, "Size", "Geometry");
		TagProperty(klass, "Offset", "Geometry");
		TagProperty(klass, "Enabled", "Behavior");
	}
}
