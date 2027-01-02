#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Volume.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

TEST_SUITE_ID("engine.scene.volume");

namespace {
	using engine::core::CFrame;
	using engine::core::Vector3;
	using engine::ecs::Store;
	using engine::scene::RegisterSceneClasses;
	using engine::scene::Transform;
	using engine::scene::Volume;
	using engine::scene::VolumeShape;
	using engine::scene::VolumeSight;
	using engine::scene::VolumeState;

	TEST_CASE("volumes resolve into bounded presentation values", "[scene][volume]") {
		RegisterSceneClasses();
		Store store("volume.resolve");
		const auto disabled = store.Create();
		store.Set(disabled, Volume{.Enabled = false});
		store.Set(disabled, Transform{});

		const auto source = store.Create();
		store.Set(
			source,
			Volume{
				.Colour = {0.4f, 0.5f, 0.6f},
				.HalfExtent = {4.0f, 5.0f, 6.0f},
				.Density = -1.0f,
				.Extinction = -2.0f,
				.Falloff = 2.0f,
				.NoiseScale = 0.0f,
				.NoiseStrength = 2.0f,
				.Steps = 100,
				.ShadowSteps = 100,
				.Seed = 73,
				.Shape = VolumeShape::Ellipsoid,
				.Scattering = 2.0f,
			}
		);
		store.Set(source, Transform{.Frame = CFrame{Vector3{3.0f, 2.0f, 1.0f}}});

		std::array<VolumeState, 1> resolved;
		REQUIRE(engine::scene::ResolveVolumes(store, resolved) == 1);
		const VolumeState &volume = resolved.front();
		CHECK(volume.Enabled);
		CHECK(volume.Frame.Position == Vector3{3.0f, 2.0f, 1.0f});
		CHECK(volume.Colour.R == 0.4f);
		CHECK(volume.HalfExtent == Vector3{4.0f, 5.0f, 6.0f});
		CHECK(volume.Density == 0.0f);
		CHECK(volume.Extinction == 0.0f);
		CHECK(volume.Falloff == 1.0f);
		CHECK(volume.NoiseScale == 0.001f);
		CHECK(volume.NoiseStrength == 1.0f);
		CHECK(volume.Steps == 64);
		CHECK(volume.ShadowSteps == 32);
		CHECK(volume.Seed == 73);
		CHECK(volume.Shape == VolumeShape::Ellipsoid);
		CHECK(volume.Scattering == 1.0f);

		// A saved row keeps every field, and one saved before light spread is the plain bytes of
		// a volume without its last field.
		const auto &type =
			engine::ecs::Components::Describe(engine::ecs::Components::Of<engine::scene::Volume>());
		const std::array<Volume, 2> written{
			*store.Get<Volume>(source), Volume{.Seed = 9, .Scattering = 0.4f}
		};
		engine::core::ByteWriter rows;
		type.Write(rows, written.data(), written.size());
		std::array<Volume, 2> read{};
		engine::core::ByteReader input(rows.Bytes());
		type.Read(input, read.data(), read.size());
		CHECK_FALSE(input.Failed());
		CHECK(input.Remaining() == 0);
		CHECK(read[0].Shape == VolumeShape::Ellipsoid);
		CHECK(read[0].Scattering == 2.0f);
		CHECK(read[1].Seed == 9);
		CHECK(read[1].Scattering == 0.4f);
		engine::core::ByteWriter older;
		for (const Volume &row : written)
			older.WriteRaw(&row, sizeof(Volume) - sizeof(float));
		engine::core::ByteReader old(older.Bytes());
		type.Read(old, read.data(), read.size());
		CHECK_FALSE(old.Failed());
		CHECK(old.Remaining() == 0);
		CHECK(read[0].Seed == 73);
		CHECK(read[0].Scattering == 0.0f);
		CHECK(read[1].Seed == 9);
		CHECK(read[1].Enabled);
	}

	// The five sides of a square picture with an open far end, and what it is turned to.
	VolumeSight SightAt(const Vector3 &eye, float yaw, float pitch, float halfAngle = 0.6f) {
		const Vector3 ahead{
			-std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch)
		};
		const Vector3 right{std::cos(yaw), 0.0f, -std::sin(yaw)};
		const Vector3 up = right.Cross(ahead);
		VolumeSight sight{.Eye = eye};
		const auto add = [&](const Vector3 &normal) {
			sight.Sides[sight.SideCount++] = {.Normal = normal, .Distance = -normal.Dot(eye)};
		};
		add(ahead);
		for (const Vector3 &side : {right, right * -1.0f, up, up * -1.0f})
			add(ahead * std::sin(halfAngle) + side * std::cos(halfAngle));
		return sight;
	}

	void Place(Store &store, const Vector3 &at, Volume volume) {
		const auto source = store.Create();
		store.Set(source, volume);
		store.Set(source, Transform{.Frame = CFrame{at}});
	}

	// The density each seed was given, by seed. Zero for one that was left out.
	std::vector<float> Densities(const Store &store, const VolumeSight &sight, size_t seeds) {
		std::array<VolumeState, engine::scene::MAX_SCENE_VOLUMES> chosen;
		const size_t count = engine::scene::ResolveVolumes(store, sight, chosen);
		std::vector<float> densities(seeds, 0.0f);
		for (size_t index = 0; index < count; index++)
			densities[chosen[index].Seed] = chosen[index].Density;
		return densities;
	}

	// The lamp field of Lighting: sixteen halls of fog over one another among 240 small clouds. Half the
	// demo went dark on turning round, because the small clouds beside whatever was in view
	// took the places of the halls the eye stood in.
	TEST_CASE("fog around the eye and in view stays at every angle", "[scene][volume]") {
		RegisterSceneClasses();
		Store store("volume.angles");
		constexpr size_t HALLS = 16, ALL = 256;
		constexpr float DENSITY = 0.3f;
		for (uint32_t index = 0; index < ALL; index++) {
			const float x = (float(index % 16) - 7.5f) * 10.0f;
			const uint32_t row = index / 16;
			Place(
				store,
				{x, 5.0f + float(row % 3) * 2.0f, -36.0f - float(row) * 14.0f},
				Volume{
					.HalfExtent = index < HALLS ? Vector3{41.0f, 10.0f, 60.0f} : Vector3{4.0f, 3.0f, 4.0f},
					.Density = DENSITY,
					.Extinction = 0.42f,
					.Seed = index,
					.Shape = index % 2 == 0 ? VolumeShape::Ellipsoid : VolumeShape::Box,
				}
			);
		}
		// Between the small clouds, inside half of the halls. The second sees halls it is not in,
		// so there the last places change hands as it turns.
		for (const Vector3 &eye : {Vector3{25.0f, 13.0f, -29.0f}, Vector3{0.0f, 13.0f, -60.0f}})
			for (const float pitch : {-1.2f, -0.4f, 0.0f, 0.4f, 1.2f}) {
				std::vector<float> before;
				for (int turn = 0; turn <= 720; turn++) {
					const float yaw = float(turn) * 6.28318531f / 720.0f;
					const std::vector<float> now = Densities(store, SightAt(eye, yaw, pitch), ALL);
					INFO("eye=" << eye.X << " yaw=" << yaw << " pitch=" << pitch);
					for (size_t hall = 0; hall < HALLS; hall++) {
						const float x = (float(hall) - 7.5f) * 10.0f;
						if (std::abs(eye.X - x) < 41.0f) REQUIRE(now[hall] == DENSITY);
					}
					// Half a degree of turning makes no volume come or go.
					if (!before.empty())
						for (size_t index = 0; index < ALL; index++)
							REQUIRE(std::abs(now[index] - before[index]) < DENSITY * 0.25f);
					before = now;
				}
			}
	}

	// The same halls at the size the demo gives them, where the eye stands in more of them than a
	// picture can hold. It walks in through a side and rises out through the roofs.
	TEST_CASE("fog neither jumps nor goes as the eye crosses a volume's edge", "[scene][volume]") {
		RegisterSceneClasses();
		Store store("volume.edges");
		constexpr size_t HALLS = 16, ALL = 256;
		constexpr float DENSITY = 0.3f;
		for (uint32_t index = 0; index < ALL; index++) {
			const uint32_t row = index / 16;
			Place(
				store,
				{(float(index % 16) - 7.5f) * 10.0f,
				 5.0f + float(row % 3) * 2.0f,
				 -36.0f - float(row) * 14.0f},
				Volume{
					.HalfExtent = index < HALLS ? Vector3{82.0f, 20.0f, 120.0f} : Vector3{8.0f, 6.0f, 8.0f},
					.Density = DENSITY,
					.Seed = index,
					.Shape = index % 2 == 0 ? VolumeShape::Ellipsoid : VolumeShape::Box,
				}
			);
		}
		const std::array ways{
			std::pair{Vector3{0.0f, 14.0f, 100.0f}, Vector3{0.0f, 14.0f, -20.0f}},
			std::pair{Vector3{-190.0f, 8.0f, -60.0f}, Vector3{0.0f, 8.0f, -60.0f}},
			std::pair{Vector3{10.0f, 2.0f, -80.0f}, Vector3{10.0f, 45.0f, -80.0f}},
		};
		for (const auto &[from, to] : ways)
			for (const float yaw : {0.0f, 1.9f})
				for (const float pitch : {-1.55f, -0.3f, 1.55f}) {
					std::vector<float> before;
					constexpr int STEPS = 1200;
					for (int step = 0; step <= STEPS; step++) {
						const float share = float(step) / float(STEPS);
						const Vector3 eye{
							from.X + (to.X - from.X) * share,
							from.Y + (to.Y - from.Y) * share,
							from.Z + (to.Z - from.Z) * share
						};
						const std::vector<float> now = Densities(store, SightAt(eye, yaw, pitch), ALL);
						INFO(
							"eye=" << eye.X << "," << eye.Y << "," << eye.Z << " yaw=" << yaw
								   << " pitch=" << pitch
						);
						// Well inside every hall the picture is full of halls.
						if (std::abs(eye.X) < 5.0f && eye.Y < 20.0f && eye.Z < 0.0f) {
							const auto shown = std::count(now.begin(), now.begin() + HALLS, DENSITY);
							REQUIRE(shown + 1 >= std::ptrdiff_t(engine::scene::MAX_SCENE_VOLUMES));
						}
						float change = 0.0f;
						for (size_t index = 0; index < before.size(); index++)
							change = std::max(change, std::abs(now[index] - before[index]));
						REQUIRE(change < DENSITY * 0.25f);
						before = now;
					}
				}
	}

	TEST_CASE("the volumes one picture shows do not depend on how they are stored", "[scene][volume]") {
		RegisterSceneClasses();
		std::array<std::vector<float>, 2> chosen;
		constexpr uint32_t ALL = 40;
		for (const bool reversed : {false, true}) {
			Store store("volume.order");
			for (uint32_t index = 0; index < ALL; index++) {
				const uint32_t seed = reversed ? ALL - 1 - index : index;
				Place(store, {0.0f, 0.0f, -20.0f - 5.0f * float(seed)}, Volume{.Seed = seed});
			}
			chosen[reversed] = Densities(store, SightAt({}, 0.0f, 0.0f), ALL);
		}
		CHECK(chosen[0] == chosen[1]);
		CHECK(chosen[0].front() == Volume{}.Density);
		CHECK(chosen[0].back() == 0.0f);
	}

	TEST_CASE("many volumes that are all alike keep their density", "[scene][volume]") {
		RegisterSceneClasses();
		Store store("volume.alike");
		for (uint32_t index = 0; index < 40; index++)
			Place(store, {0.0f, 0.0f, -20.0f}, Volume{.Seed = index});
		std::array<VolumeState, engine::scene::MAX_SCENE_VOLUMES> chosen;
		REQUIRE(engine::scene::ResolveVolumes(store, SightAt({}, 0.0f, 0.0f), chosen) == chosen.size());
		for (const VolumeState &volume : chosen)
			CHECK(volume.Density == Volume{}.Density);
	}

	TEST_CASE("camera volume selection keeps visible bounded authored media", "[scene][volume]") {
		RegisterSceneClasses();
		Store store("volume.selection");
		// Behind the eye and nearer to it than what it sees, but not around it.
		for (uint32_t index = 0; index < 256; index++) {
			const auto source = store.Create();
			store.Set(source, Volume{.Seed = 1000 + index});
			store.Set(source, Transform{.Frame = CFrame{Vector3{0.0f, 0.0f, 45.0f + float(index)}}});
		}
		for (uint32_t index = 0; index < engine::scene::MAX_SCENE_VOLUMES; index++) {
			const auto source = store.Create();
			store.Set(source, Volume{.Seed = index});
			store.Set(source, Transform{.Frame = CFrame{Vector3{0.0f, 0.0f, -90.0f - float(index)}}});
		}

		std::array<VolumeState, engine::scene::MAX_SCENE_VOLUMES> selected;
		REQUIRE(engine::scene::ResolveVolumes(store, SightAt({}, 0.0f, 0.0f), selected) == selected.size());
		std::array<uint32_t, engine::scene::MAX_SCENE_VOLUMES> selectedSeeds;
		std::transform(
			selected.begin(), selected.end(), selectedSeeds.begin(), [](const VolumeState &volume) {
				return volume.Seed;
			}
		);
		std::sort(selectedSeeds.begin(), selectedSeeds.end());
		for (uint32_t index = 0; index < selectedSeeds.size(); index++)
			CHECK(selectedSeeds[index] == index);
	}

	TEST_CASE("camera selection retains a complete layered tornado stack", "[scene][volume][tornado]") {
		RegisterSceneClasses();
		Store store("volume.tornado");
		constexpr uint32_t LAYERS = 10;
		for (uint32_t index = 0; index < LAYERS; index++) {
			const auto source = store.Create();
			store.Set(source, Volume{.Seed = index});
			store.Set(
				source, Transform{.Frame = CFrame{Vector3{0.0f, 12.0f + float(index) * 24.0f, -80.0f}}}
			);
		}

		std::array<VolumeState, engine::scene::MAX_SCENE_VOLUMES> selected;
		REQUIRE(engine::scene::ResolveVolumes(store, engine::scene::VolumeSight{}, selected) == LAYERS);
		std::array<bool, LAYERS> present{};
		for (const VolumeState &volume : selected) {
			if (volume.Seed < present.size()) present[volume.Seed] = true;
		}
		CHECK(std::all_of(present.begin(), present.end(), [](bool layer) { return layer; }));
	}
}
