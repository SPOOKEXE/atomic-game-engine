// See `engine/scene/environment/SurfaceWetness.hpp`.

#include "../PropertyTags.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/environment/SurfaceWetness.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace engine::scene {
	namespace {
		float Saturate(float value) {
			return std::clamp(value, 0.0f, 1.0f);
		}

		float Mix(float from, float to, float amount) {
			return from + (to - from) * amount;
		}

		float Smoothstep(float edge0, float edge1, float value) {
			const float t = Saturate((value - edge0) / (edge1 - edge0));
			return t * t * (3.0f - 2.0f * t);
		}

		// The rates `StepWetness` and `WetnessAfter` share.
		struct WetnessRates {
			float Fill = 0.0f;
			float Dry = 0.0f;
			float Soak = 0.0f;
			float Absorb = 0.0f;
		};

		// The absorb rate is held at its value for the soak at the step's start:
		// a full soak drinks nothing, so the soak saturates below 1.
		WetnessRates RatesOf(const WetnessInputs &inputs, float soak) {
			WetnessRates rates;
			const float exposure = Saturate(inputs.Exposure);
			const float rate = std::max(inputs.Rate, 0.0f);
			// A beading surface keeps its water as drops instead of a film.
			rates.Fill = WETNESS_FILL_PER_SECOND * exposure * rate * (1.0f - 0.5f * Saturate(inputs.Bead));
			rates.Dry = WETNESS_TIME_CONSTANTS / std::max(inputs.DryTime, 0.001f);
			rates.Soak = WETNESS_TIME_CONSTANTS / std::max(inputs.SoakTime, 0.001f);
			rates.Absorb = std::max(inputs.Absorb, 0.0f) * (1.0f - Saturate(soak));
			return rates;
		}

		// Film and soak `seconds` after `start` with constant rates: the film
		// relaxes to `fill / k`, and the soak integrates the absorbed film.
		WetnessState FilmAndSoak(WetnessState start, const WetnessRates &rates, float seconds) {
			const float k = rates.Fill + rates.Dry + rates.Absorb;
			const float steady = rates.Fill / k;
			const float offset = start.Film - steady;
			const float film = std::exp(-k * seconds);
			const float soak = std::exp(-rates.Soak * seconds);
			const float gap = rates.Soak - k;
			// The two decays meet when soak and film relax at one rate.
			const float shared = std::abs(gap) > 1e-5f ? (film - soak) / gap : seconds * film;
			WetnessState result = start;
			result.Film = steady + offset * film;
			result.Soak =
				start.Soak * soak + rates.Absorb * (steady * (1.0f - soak) / rates.Soak + offset * shared);
			return result;
		}

		// Starts a row that ends with its fluid. The first word of an older row is a
		// `Resolution`, and none is this far below zero.
		constexpr uint32_t FLUID_ROW_MARK = 0x80000001u;
		// Bytes of a row before that, which are the whole of an older one.
		constexpr size_t WATER_ROW_BYTES = offsetof(SurfaceWetness, Color);

		void WriteWetness(core::ByteWriter &writer, const void *source, size_t count) {
			for (const SurfaceWetness &row : std::span(static_cast<const SurfaceWetness *>(source), count)) {
				writer.WriteUInt32(FLUID_ROW_MARK);
				writer.WriteRaw(&row, sizeof(row));
			}
		}

		void ReadWetness(core::ByteReader &reader, void *destination, size_t count) {
			for (SurfaceWetness &row : std::span(static_cast<SurfaceWetness *>(destination), count)) {
				std::array<std::byte, sizeof(SurfaceWetness)> bytes{};
				const SurfaceWetness unset;
				std::memcpy(bytes.data(), &unset, sizeof(unset));
				uint32_t first = reader.ReadUInt32();
				const size_t held = first == FLUID_ROW_MARK ? sizeof(SurfaceWetness) : WATER_ROW_BYTES;
				if (first == FLUID_ROW_MARK) first = reader.ReadUInt32();
				std::memcpy(bytes.data(), &first, sizeof(first));
				(void)reader.ReadRaw(bytes.data() + sizeof(first), held - sizeof(first));
				// Of an unknown row only the switch could be a value its type does not have.
				auto &enabled = bytes[offsetof(SurfaceWetness, Enabled)];
				enabled = enabled != std::byte{} ? std::byte{1} : std::byte{};
				std::memcpy(&row, bytes.data(), sizeof(row));
			}
		}

		ecs::PropertyDescriptor RainExposureExtentProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("RainExposureExtent");
			property.Type = ecs::PropertyType::Float;
			property.Size = sizeof(float);
			property.Kind = ecs::PropertyKind::Resource;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<RainSettings>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity, void *out) -> bool {
				const RainSettings *held = store.Resource<RainSettings>();
				*static_cast<float *>(out) = (held != nullptr ? *held : RainSettings{}).ExposureExtentMetres;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity, const void *value) -> bool {
				const float extent = *static_cast<const float *>(value);
				// Below a few metres the map shows nothing a roof could shelter.
				if (!std::isfinite(extent) || extent < 4.0f) return false;
				store.SetResource(RainSettings{std::min(extent, 4096.0f)});
				return true;
			};
			return property;
		}
	}

	WetnessState StepWetness(WetnessState state, const WetnessInputs &inputs, float seconds) {
		seconds = std::isfinite(seconds) ? std::max(seconds, 0.0f) : 0.0f;
		const WetnessRates rates = RatesOf(inputs, state.Soak);
		WetnessState result = FilmAndSoak(state, rates, seconds);
		result.Soak = Saturate(result.Soak);
		const float arriving = Saturate(inputs.Exposure) * std::max(inputs.Rate, 0.0f);
		const float target = Saturate(arriving);
		// While rain lands, impacts turn the drops over and their density
		// follows the rate both ways; once it stops they only evaporate.
		const float relax =
			target >= state.Drops || arriving > 0.01f ? WETNESS_DROP_RISE_PER_SECOND : rates.Dry;
		result.Drops = target + (state.Drops - target) * std::exp(-relax * seconds);
		result.Clock = arriving > 0.01f ? 0.0f : state.Clock + seconds;
		return result;
	}

	WetnessState WetnessAfter(WetnessState start, const WetnessInputs &inputs, float seconds) {
		return FilmAndSoak(start, RatesOf(inputs, 0.0f), std::max(seconds, 0.0f));
	}

	float StrokeWeight(float distance, float radius) {
		if (!(radius > 0.0f)) return 0.0f;
		return 1.0f - Smoothstep(0.5f * radius, radius, distance);
	}

	WetnessState ApplyStroke(WetnessState state, const WetnessStroke &stroke, float distance) {
		const float weight = StrokeWeight(distance, stroke.Radius);
		if (weight <= 0.0f) return state;
		switch (stroke.Kind) {
		case WetnessStrokeKind::Splash: {
			const float amount = Saturate(stroke.Amount);
			state.Film = std::min(1.0f, state.Film + amount * weight);
			// A splash leaves drops behind as well as a film.
			state.Drops = std::max(state.Drops, 0.6f * amount * weight);
			state.Clock = 0.0f;
			break;
		}
		case WetnessStrokeKind::Wipe:
			state.Film *= 1.0f - weight;
			state.Drops *= 1.0f - weight;
			break;
		}
		return state;
	}

	float PorosityFromRoughness(float roughness) {
		return Saturate((roughness - 0.1f) / 0.7f);
	}

	WetnessFluid WetnessFluidAt(const SurfaceWetness &wetness, float clock) {
		const float age = wetness.AgeTime > 0.0f ? Saturate(clock / wetness.AgeTime) : 0.0f;
		return {
			{Mix(wetness.Color.R, wetness.AgedColor.R, age),
			 Mix(wetness.Color.G, wetness.AgedColor.G, age),
			 Mix(wetness.Color.B, wetness.AgedColor.B, age)},
			Mix(wetness.Gloss, wetness.AgedGloss, age)
		};
	}

	WetSurface ApplyWetness(
		WetSurface surface,
		float wet,
		float soaked,
		float porosity,
		core::Vector3 geometric,
		const WetnessFluid &fluid
	) {
		wet = Saturate(wet);
		soaked = Saturate(soaked);
		porosity = porosity < 0.0f ? PorosityFromRoughness(surface.Roughness) : Saturate(porosity);
		// Lagarde, water drop 3b: porous dielectrics darken toward 0.2; metal does not.
		const float factor = Mix(1.0f, 0.2f, porosity * (1.0f - Saturate(surface.Metalness)));
		const float covered = std::max(wet, soaked);
		const float darkening = Mix(1.0f, factor, covered);
		surface.Albedo = {
			surface.Albedo.R * darkening * Mix(1.0f, fluid.Color.R, covered),
			surface.Albedo.G * darkening * Mix(1.0f, fluid.Color.G, covered),
			surface.Albedo.B * darkening * Mix(1.0f, fluid.Color.B, covered)
		};
		const float smooth = Saturate(fluid.Gloss);
		const float gloss = Mix(1.0f, 1.0f - surface.Roughness, Mix(1.0f, factor, 0.5f * wet * smooth));
		surface.Roughness = 1.0f - gloss;
		const float film = Smoothstep(WET_FILM_THRESHOLD, 1.0f, wet);
		surface.Roughness = Mix(surface.Roughness, 0.05f + 0.85f * (1.0f - smooth), film);
		const core::Vector3 flattened = surface.Normal + (geometric - surface.Normal) * film;
		const float length = flattened.Magnitude();
		if (length > 1e-6f) surface.Normal = flattened / length;
		// A sheer surface lets more through as it soaks.
		surface.Alpha *= 1.0f - 0.5f * soaked * (1.0f - Saturate(surface.Alpha));
		return surface;
	}

	std::array<float, 4> RippleWeights(float rate) {
		std::array<float, 4> weights{};
		for (size_t index = 0; index < weights.size(); ++index)
			weights[index] = Saturate((rate - 0.25f * static_cast<float>(index)) * 4.0f);
		return weights;
	}

	float PuddleWater(float flood, float height, float puddleMask) {
		return std::max(std::min(flood, 1.0f - height), Saturate((flood - puddleMask) / 0.4f));
	}

	float RunningDropThreshold(float bead) {
		return 0.5f + 0.4f * Saturate(bead);
	}

	float RunningDropShare(float slopeSine, float bead) {
		const float threshold = RunningDropThreshold(bead);
		if (!(slopeSine > threshold)) return 0.0f;
		return 0.6f * Saturate((slopeSine - threshold) / (1.0f - threshold));
	}

	std::vector<std::byte> PackWetnessDrops(std::span<const WetnessDrop> drops) {
		std::vector<std::byte> bytes(drops.size() * WETNESS_DROP_FLOATS * sizeof(float));
		size_t at = 0;
		const auto put = [&](float value) {
			const uint32_t bits = std::bit_cast<uint32_t>(value);
			for (size_t shift = 0; shift < 32; shift += 8)
				bytes[at++] = static_cast<std::byte>((bits >> shift) & 0xFFu);
		};
		for (const WetnessDrop &drop : drops) {
			put(drop.UV.X);
			put(drop.UV.Y);
			put(drop.Radius);
			put(drop.Velocity.X);
			put(drop.Velocity.Y);
		}
		return bytes;
	}

	bool ReadWetnessDrops(std::span<const std::byte> bytes, std::vector<WetnessDrop> &out) {
		constexpr size_t stride = WETNESS_DROP_FLOATS * sizeof(float);
		if (bytes.size() % stride != 0) return false;
		out.clear();
		const size_t count = bytes.size() / stride;
		const auto get = [&](size_t at) {
			uint32_t bits = 0;
			for (size_t shift = 0; shift < 4; ++shift)
				bits |= static_cast<uint32_t>(bytes[at + shift]) << (shift * 8);
			return std::bit_cast<float>(bits);
		};
		for (size_t index = 0; index < count && out.size() < MAX_WETNESS_DROPS; ++index) {
			const size_t at = index * stride;
			WetnessDrop drop{{get(at), get(at + 4)}, get(at + 8), {get(at + 12), get(at + 16)}};
			const bool finite = std::isfinite(drop.UV.X) && std::isfinite(drop.UV.Y) &&
								std::isfinite(drop.Radius) && std::isfinite(drop.Velocity.X) &&
								std::isfinite(drop.Velocity.Y);
			if (finite && drop.Radius > 0.0f) out.push_back(drop);
		}
		return true;
	}

	bool AddWetnessStroke(ecs::Store &store, ecs::Entity wetness, const WetnessStroke &stroke) {
		auto *strokes = store.GetMutable<SurfaceWetnessStrokes>(wetness);
		if (strokes == nullptr) return false;
		WetnessStroke queued = stroke;
		queued.Serial = strokes->Next++;
		strokes->Recent[queued.Serial % WETNESS_STROKE_CAPACITY] = queued;
		return true;
	}

	bool SetWetnessDrops(ecs::Store &store, ecs::Entity wetness, std::vector<WetnessDrop> drops) {
		auto *held = store.GetMutable<SurfaceWetnessDrops>(wetness);
		if (held == nullptr) return false;
		if (drops.size() > MAX_WETNESS_DROPS) drops.resize(MAX_WETNESS_DROPS);
		held->Drops = std::move(drops);
		++held->Revision;
		return true;
	}

	std::array<float, 4> SampleWetnessReading(const SurfaceWetnessReading &reading, core::Vector2 uv) {
		const uint32_t rows = WETNESS_READING_SIDE;
		if (reading.Columns == 0 || reading.Cells.size() != size_t(reading.Columns) * rows) return {};
		const float x =
			std::clamp(uv.X * float(WETNESS_READING_SIDE) - 0.5f, 0.0f, float(reading.Columns - 1));
		const float y = std::clamp(uv.Y * float(WETNESS_READING_SIDE) - 0.5f, 0.0f, float(rows - 1));
		const uint32_t left = static_cast<uint32_t>(x), top = static_cast<uint32_t>(y);
		const uint32_t right = std::min(left + 1, reading.Columns - 1), bottom = std::min(top + 1, rows - 1);
		const float across = x - float(left), down = y - float(top);
		const auto cell = [&](uint32_t column, uint32_t row) {
			return reading.Cells[size_t(row) * reading.Columns + column];
		};
		std::array<float, 4> result{};
		for (size_t channel = 0; channel < 4; ++channel) {
			const float upper = Mix(cell(left, top)[channel], cell(right, top)[channel], across);
			const float lower = Mix(cell(left, bottom)[channel], cell(right, bottom)[channel], across);
			result[channel] = Mix(upper, lower, down);
		}
		return result;
	}

	ecs::ClassId SurfaceWetnessClass() {
		return ecs::Classes::Find(core::Name("SurfaceWetness"));
	}

	void RegisterSurfaceWetnessComponents() {
		// Authored rows: saved and sent as they lie in memory; the padding is explicit.
		ecs::Components::Register<SurfaceWetness>("scene.SurfaceWetness", WriteWetness, ReadWetness);
		ecs::Components::Register<RainSettings>("scene.RainSettings");
		// Requests and the reading are this machine's own: nothing is written,
		// and a restored row starts empty.
		ecs::Components::Register<SurfaceWetnessStrokes>(
			"scene.SurfaceWetnessStrokes",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *rows = static_cast<SurfaceWetnessStrokes *>(destination);
				for (size_t index = 0; index < count; index++)
					rows[index] = {};
			}
		);
		ecs::Components::Register<SurfaceWetnessDrops>(
			"scene.SurfaceWetnessDrops",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *rows = static_cast<SurfaceWetnessDrops *>(destination);
				for (size_t index = 0; index < count; index++)
					rows[index] = {};
			}
		);
		ecs::Components::Register<SurfaceWetnessReading>(
			"scene.SurfaceWetnessReading",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *rows = static_cast<SurfaceWetnessReading *>(destination);
				for (size_t index = 0; index < count; index++)
					rows[index] = {};
			}
		);
	}

	void RegisterSurfaceWetnessClasses(ecs::ClassId instance) {
		const std::array components{
			ecs::Components::Of<SurfaceWetness>(),
			ecs::Components::Of<SurfaceWetnessStrokes>(),
			ecs::Components::Of<SurfaceWetnessDrops>(),
			ecs::Components::Of<SurfaceWetnessReading>(),
		};
		const ecs::ClassId wetness = ecs::Classes::Register("SurfaceWetness", instance, components);
		ecs::Classes::Property<&SurfaceWetness::Resolution>(wetness, "Resolution");
		ecs::Classes::Property<&SurfaceWetness::Tiles>(wetness, "Tiles");
		ecs::Classes::ClampedProperty<&SurfaceWetness::Porosity, -1.0f, 1.0f>(wetness, "Porosity");
		ecs::Classes::ClampedProperty<&SurfaceWetness::Absorb, 0.0f, 10.0f>(wetness, "Absorb");
		ecs::Classes::ClampedProperty<&SurfaceWetness::Bead, 0.0f, 1.0f>(wetness, "Bead");
		ecs::Classes::ClampedProperty<&SurfaceWetness::DryTime, 0.1f, 86400.0f>(wetness, "DryTime");
		ecs::Classes::ClampedProperty<&SurfaceWetness::SoakTime, 0.1f, 86400.0f>(wetness, "SoakTime");
		ecs::Classes::Property<&SurfaceWetness::Enabled>(wetness, "Enabled");
		ecs::Classes::Property<&SurfaceWetness::Color>(wetness, "Color");
		ecs::Classes::ClampedProperty<&SurfaceWetness::Gloss, 0.0f, 1.0f>(wetness, "Gloss");
		ecs::Classes::Property<&SurfaceWetness::AgedColor>(wetness, "AgedColor");
		ecs::Classes::ClampedProperty<&SurfaceWetness::AgedGloss, 0.0f, 1.0f>(wetness, "AgedGloss");
		ecs::Classes::ClampedProperty<&SurfaceWetness::AgeTime, 0.0f, MAX_WETNESS_AGE_SECONDS>(
			wetness, "AgeTime"
		);
		TagDeclaredProperties(wetness, core::Name("Rendering"));

		constexpr ecs::PropertyDoc WETNESS_PROPERTY_DOCS[] = {
			{"Resolution", "Wetness texels per UDIM tile side, 64 to 512."},
			{"Tiles", "UDIM tiles along U the wetness covers, 1 to 8."},
			{"Porosity", "How much water darkens the surface, 0 to 1; negative derives it from roughness."},
			{"Absorb", "Share of the surface film drunk into the soak per second, as fabric soaks up drops."},
			{"Bead",
			 "Contact angle, 0 to 1: high beads like patent leather, low spreads like skin or cotton."},
			{"DryTime", "Seconds a full surface film takes to dry to 5%."},
			{"SoakTime", "Seconds soaked-in water takes to dry to 5%."},
			{"Enabled", "Whether the renderer keeps and steps a wetness image for the parent part."},
			{"Color", "The surface's colour is multiplied by this under a full film of fresh fluid."},
			{"Gloss", "How smooth a full film of fresh fluid is, 0 matt to 1 like water."},
			{"AgedColor", "What Color becomes once the fluid is AgeTime old."},
			{"AgedGloss", "What Gloss becomes once the fluid is AgeTime old."},
			{"AgeTime",
			 "Seconds from fresh to aged since fluid last arrived at a place, up to 3600; 0 never ages."},
		};
		ecs::Classes::Document(wetness, WETNESS_PROPERTY_DOCS);
	}

	void RegisterRainWorkspaceProperties(ecs::ClassId workspace) {
		ecs::Classes::Computed(workspace, RainExposureExtentProperty());
		constexpr ecs::PropertyDoc WORKSPACE_RAIN_PROPERTY_DOCS[] = {
			{"RainExposureExtent",
			 "Side of the camera-centred box the rain shelter map covers, in metres, 4 to 4096."},
		};
		ecs::Classes::Document(workspace, WORKSPACE_RAIN_PROPERTY_DOCS);
	}
}
