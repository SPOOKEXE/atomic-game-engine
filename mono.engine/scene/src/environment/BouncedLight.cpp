#include "../PropertyTags.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/environment/BouncedLight.hpp>

#include <algorithm>
#include <cmath>
#include <string_view>
#include <vector>

namespace engine::scene {
	namespace {
		constexpr std::array<std::string_view, 3> QUALITIES{"Off", "Half", "Full"};
		constexpr float MOST_METRES = 10000.0f, MOST_LIGHT = 16.0f;

		BouncedLightQuality AuthoredOn(const ecs::Store &store, ecs::Entity lighting) {
			const auto *settings = store.Get<BouncedLightSettings>(lighting);
			return settings == nullptr ? BouncedLightQuality::Off : settings->Quality;
		}

		// `Lighting.BouncedLight`, by member name. Reads `Off` for a service that has never been
		// given a choice, and the first write adds the component. A joined machine's scripts set it
		// for that machine alone.
		ecs::PropertyDescriptor QualityProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("BouncedLight");
			property.Type = ecs::PropertyType::Enum;
			property.EnumName = core::Name("BouncedLightQuality");
			property.Size = sizeof(core::Name);
			property.Kind = ecs::PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<BouncedLightSettings>()});
			property.Writes = property.Reads;
			property.ReplicaLocalWrite = true;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const size_t index = static_cast<size_t>(BouncedLightOn(store, instance));
				if (index >= QUALITIES.size()) return false;
				*static_cast<core::Name *>(out) = core::Name(QUALITIES[index]);
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				const core::Name named = *static_cast<const core::Name *>(value);
				for (size_t index = 0; index < QUALITIES.size(); index++)
					if (named == core::Name(QUALITIES[index])) {
						const auto quality = static_cast<BouncedLightQuality>(index);
						if (store.AdoptOnly())
							store.SetResource(LocalBouncedLight{AuthoredOn(store, instance), quality});
						else
							ecs::WriteComponent(store, instance, BouncedLightSettings{quality});
						return true;
					}
				return false;
			};
			return property;
		}

		bool FiniteLight(const core::Vector3 &value) {
			return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
		}

		// What a file or another machine brings keeps to the limits of the properties.
		bool Settle(LightProbes &row) {
			if (!FiniteLight(row.Size) || !std::isfinite(row.Spacing) || !std::isfinite(row.Intensity) ||
				!std::isfinite(row.Fade))
				return false;
			for (float *const side : {&row.Size.X, &row.Size.Y, &row.Size.Z})
				*side = std::clamp(*side, MINIMUM_PROBE_SPACING, MOST_METRES);
			row.Spacing = std::clamp(row.Spacing, MINIMUM_PROBE_SPACING, MAXIMUM_PROBE_SPACING);
			row.Intensity = std::clamp(row.Intensity, 0.0f, MOST_LIGHT);
			row.Fade = std::clamp(row.Fade, 0.0f, MOST_METRES);
			return true;
		}

		constexpr ecs::PropertyDoc VOLUME_DOCS[] = {
			{"Size",
			 "Metres of the box in which its probes light things, round its Position. Make it as big as the "
			 "room, "
			 "from wall to wall."},
			{"Spacing",
			 "Metres between two probes, 0.25 to 100. They stand further apart where the box would hold more "
			 "than 16384. Bake again after a change."},
			{"Intensity", "Multiplies the baked light, 0 to 16."},
			{"Fade",
			 "Metres inside the sides of the box over which its light fades in. 0 for a room, whose walls "
			 "are the "
			 "sides."},
			{"Baked",
			 "The picture that holds the baked light. The bake sets it. A script may name another of the "
			 "same "
			 "Size and Spacing, one of the night for one of the day."},
			{"Enabled", "Whether its probes light anything. Off, the flat Ambient does."},
		};
		constexpr ecs::PropertyDoc LIGHTING_DOCS[] = {
			{"BouncedLight",
			 "Whether light that comes off the surfaces in the picture lights those beside them: Off, Half "
			 "or "
			 "Full resolution."},
		};
	}

	core::Vector3 ProbeGrid::PlaceOf(uint32_t probe) const {
		const uint32_t x = probe % Counts[0], y = probe / Counts[0] % Counts[1],
					   z = probe / (Counts[0] * Counts[1]);
		return {
			(float(x) - float(Counts[0] - 1) * 0.5f) * Spacing.X,
			(float(y) - float(Counts[1] - 1) * 0.5f) * Spacing.Y,
			(float(z) - float(Counts[2] - 1) * 0.5f) * Spacing.Z,
		};
	}

	ProbeGrid ProbeGridOf(const core::Vector3 &size, float spacing) {
		ProbeGrid grid;
		float apart = std::clamp(
			std::isfinite(spacing) ? spacing : MAXIMUM_PROBE_SPACING,
			MINIMUM_PROBE_SPACING,
			MAXIMUM_PROBE_SPACING
		);
		const std::array<float, 3> sides{size.X, size.Y, size.Z};
		for (;; apart *= 1.02f) {
			uint64_t total = 1;
			for (size_t axis = 0; axis < 3; ++axis) {
				// A hair less, so that a box of whole steps gets no step more.
				const float steps = std::ceil(std::max(sides[axis], 0.0f) / apart - 1e-3f);
				grid.Counts[axis] = uint32_t(std::clamp(steps, 1.0f, float(MAXIMUM_PROBES)));
				total *= grid.Counts[axis];
			}
			if (total <= MAXIMUM_PROBES) break;
		}
		grid.Spacing = {
			std::max(size.X, 0.0f) / float(grid.Counts[0]),
			std::max(size.Y, 0.0f) / float(grid.Counts[1]),
			std::max(size.Z, 0.0f) / float(grid.Counts[2]),
		};
		return grid;
	}

	LightProbeState LightProbeStateOf(const core::CFrame &frame, const LightProbes &probes) {
		return {
			frame,
			probes.Size,
			ProbeGridOf(probes.Size, probes.Spacing).Counts,
			probes.Intensity,
			probes.Fade,
			probes.Baked
		};
	}

	size_t ResolveLightProbes(const ecs::Store &store, std::span<LightProbeState> out) {
		struct Found {
			LightProbeState State;
			float Apart;
			ecs::Entity Source;
		};
		static thread_local std::vector<Found> found;
		found.clear();
		const_cast<ecs::Store &>(store)
			.Query<const LightProbes, const Transform>()
			.Without<OutsideWorld>()
			.Each([&](ecs::Entity entity, const LightProbes &probes, const Transform &place) {
				if (!probes.Enabled || !probes.Baked.IsValid() || probes.Intensity <= 0.0f) return;
				const core::Vector3 apart = ProbeGridOf(probes.Size, probes.Spacing).Spacing;
				found.push_back({
					LightProbeStateOf(place.Frame, probes),
					std::max({apart.X, apart.Y, apart.Z}),
					entity,
				});
			});
		std::ranges::sort(found, [](const Found &left, const Found &right) {
			return left.Apart != right.Apart ? left.Apart < right.Apart : left.Source.Id < right.Source.Id;
		});
		const size_t count = std::min(found.size(), out.size());
		for (size_t index = 0; index < count; ++index)
			out[index] = found[index].State;
		return count;
	}

	ecs::ClassId LightProbeVolumeClass() {
		static const ecs::ClassId klass =
			(RegisterSceneClasses(), ecs::Classes::Find(core::Name("LightProbeVolume")));
		return klass;
	}

	BouncedLightQuality BouncedLightOn(const ecs::Store &store, ecs::Entity lighting) {
		const BouncedLightQuality authored = AuthoredOn(store, lighting);
		const auto *local = store.Resource<LocalBouncedLight>();
		return local != nullptr && local->Authored == authored ? local->Value : authored;
	}

	void RegisterBouncedLightComponents() {
		ecs::Components::Register<BouncedLightSettings>(
			"scene.BouncedLightSettings",
			[](core::ByteWriter &writer, const void *source, size_t count) {
				writer.WriteRaw(source, count * sizeof(BouncedLightSettings));
			},
			[](core::ByteReader &reader, void *destination, size_t count) {
				auto *const rows = static_cast<BouncedLightSettings *>(destination);
				if (!reader.ReadRaw(rows, count * sizeof(BouncedLightSettings))) return;
				for (BouncedLightSettings &row : std::span(rows, count))
					if (size_t(row.Quality) >= QUALITIES.size()) {
						row = {};
						reader.Fail();
					}
			}
		);
		ecs::Components::Register<LightProbes>(
			"scene.LightProbes",
			[](core::ByteWriter &writer, const void *source, size_t count) {
				for (const LightProbes &row : std::span(static_cast<const LightProbes *>(source), count)) {
					for (const float value :
						 {row.Size.X, row.Size.Y, row.Size.Z, row.Spacing, row.Intensity, row.Fade})
						writer.WriteFloat(value);
					writer.WriteName(row.Baked);
					writer.WriteUInt32(row.Enabled ? 1u : 0u);
				}
			},
			[](core::ByteReader &reader, void *destination, size_t count) {
				for (LightProbes &row : std::span(static_cast<LightProbes *>(destination), count)) {
					for (float *const value :
						 {&row.Size.X, &row.Size.Y, &row.Size.Z, &row.Spacing, &row.Intensity, &row.Fade})
						*value = reader.ReadFloat();
					row.Baked = reader.ReadName();
					row.Enabled = reader.ReadUInt32() != 0;
					if (Settle(row)) continue;
					row = {};
					reader.Fail();
				}
			}
		);
	}

	void RegisterBouncedLightProperties(ecs::ClassId lighting) {
		ecs::EnumTable::Register("BouncedLightQuality", QUALITIES);
		ecs::Classes::Computed(lighting, QualityProperty());
		TagProperty(lighting, "BouncedLight", "Rendering");
		ecs::Classes::Document(lighting, LIGHTING_DOCS);
	}

	void RegisterLightProbeVolumeClass(ecs::ClassId pvInstance) {
		const ecs::ClassId klass = ecs::Classes::Register(
			"LightProbeVolume", pvInstance, std::array{ecs::Components::Of<LightProbes>()}
		);
		ecs::PropertyDescriptor size;
		size.Name = core::Name("Size");
		size.Type = ecs::PropertyType::Vector3;
		size.Size = sizeof(core::Vector3);
		size.Kind = ecs::PropertyKind::Computed;
		size.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<LightProbes>()});
		size.Writes = size.Reads;
		size.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const auto *probes = store.Get<LightProbes>(instance);
			if (probes == nullptr) return false;
			*static_cast<core::Vector3 *>(out) = probes->Size;
			return true;
		};
		size.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			const auto *probes = store.Get<LightProbes>(instance);
			if (probes == nullptr) return false;
			LightProbes next = *probes;
			next.Size = *static_cast<const core::Vector3 *>(value);
			if (!Settle(next)) return false;
			return ecs::WriteField<&LightProbes::Size>(store, instance, next.Size);
		};
		ecs::Classes::Computed(klass, size);
		ecs::Classes::ClampedProperty<&LightProbes::Spacing, MINIMUM_PROBE_SPACING, MAXIMUM_PROBE_SPACING>(
			klass, "Spacing"
		);
		ecs::Classes::ClampedProperty<&LightProbes::Intensity, 0.0f, MOST_LIGHT>(klass, "Intensity");
		ecs::Classes::ClampedProperty<&LightProbes::Fade, 0.0f, MOST_METRES>(klass, "Fade");
		ecs::Classes::Property<&LightProbes::Baked>(klass, "Baked");
		ecs::Classes::Property<&LightProbes::Enabled>(klass, "Enabled");
		ecs::Classes::Document(klass, VOLUME_DOCS);
		TagDeclaredProperties(klass, core::Name("Lighting"));
		TagProperty(klass, "Size", "Geometry");
		TagProperty(klass, "Enabled", "Behavior");
	}
}
