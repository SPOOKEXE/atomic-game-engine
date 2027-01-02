// Which vertices of a ribbon stream cross again, and what a view of them signs.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/render/View.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Part.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstring>
#include <resources/RibbonUploads.hpp>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.ribbon-uploads")
TEST_DEPENDS("engine.effects.face-images")

using namespace engine;

namespace {
	// A world of parts with an image on each.
	struct Wall {
		explicit Wall(const std::string &name, int count) : Store(name) {
			for (int at = 0; at < count; at++) {
				scene::PartDesc part;
				part.Frame.Position = {static_cast<float>(at % 50) * 2.0f, static_cast<float>(at / 50), 0.0f};
				Parts.push_back(scene::MakePart(Store, part));
				const ecs::Entity decal =
					Store.CreateInstance(ecs::Classes::Find(core::Name("Decal")), "Sign");
				REQUIRE(Store.SetParent(decal, Parts.back()));
			}
		}

		void Move(size_t part) {
			scene::Transform moved = *Store.Get<scene::Transform>(Parts[part]);
			moved.Frame.Position.Z += 1.0f;
			Store.Set(Parts[part], moved);
		}

		// @param behind How many vertices of something else follow, as weather does.
		const effects::RibbonBuffer &Build(size_t behind) {
			effects::BuildRibbons(Store, {}, 0.0f, Ribbons);
			for (size_t at = 0; at < behind; at++)
				Ribbons.Vertices.push_back({{static_cast<float>(++Weather), 0, 0}, {}, 0});
			if (behind > 0) {
				Ribbons.Runs.emplace_back().Count = static_cast<uint32_t>(behind);
				Ribbons.Runs.back().First = static_cast<uint32_t>(Ribbons.Vertices.size() - behind);
			}
			return Ribbons;
		}

		ecs::Store Store;
		std::vector<ecs::Entity> Parts;
		effects::RibbonBuffer Ribbons;
		uint32_t Weather = 0;
	};

	// The device's buffer, written as the renderer writes it.
	struct Device {
		// @return How many vertices crossed.
		size_t Take(const effects::RibbonBuffer &stream, bool known = true) {
			size_t crossed = 0;
			const auto count = static_cast<uint32_t>(stream.Vertices.size());
			const auto ranges = Uploads.Plan(count, known ? &stream.Faces : nullptr);
			// Other memory when all of it is replaced.
			if (Uploads.Replaces()) std::ranges::fill(Held, effects::RibbonVertex{{-1, -1, -1}, {}, 0});
			if (Held.size() < count) Held.resize(count);
			for (const auto &range : ranges) {
				std::copy_n(stream.Vertices.begin() + range.First, range.Count, Held.begin() + range.First);
				crossed += range.Count;
			}
			Uploads.Commit();
			CHECK(
				std::memcmp(Held.data(), stream.Vertices.data(), count * sizeof(effects::RibbonVertex)) == 0
			);
			return crossed;
		}

		render::RibbonUploads Uploads;
		std::vector<effects::RibbonVertex> Held;
	};

	constexpr size_t CHUNK = effects::FACE_IMAGE_CHUNK * 4;
}

TEST_CASE("only the changed chunks of the face images and what is behind them cross", "[render][ribbons]") {
	effects::RegisterEffectClasses();
	Wall wall("ribbon-uploads.wall", 1000), other("ribbon-uploads.other", 300);
	Device device;
	CHECK(device.Take(wall.Build(0)) == 4000);
	CHECK(device.Take(wall.Build(0)) == 0);
	CHECK(device.Take(wall.Build(40)) == 40);
	wall.Move(5);
	CHECK(device.Take(wall.Build(40)) == CHUNK + 40);
	// The first and the last chunk, which is not a full one.
	wall.Move(5);
	wall.Move(999);
	CHECK(device.Take(wall.Build(8)) == CHUNK + 4000 - 3 * CHUNK + 8);

	// Another world takes the places of the first two chunks and its weather some more.
	CHECK(device.Take(other.Build(900)) == 2100);
	CHECK(device.Take(wall.Build(0)) == 4000);
	// A stream nobody knows about crosses whole, and so does the next one.
	CHECK(device.Take(wall.Build(0), false) == 4000);
	CHECK(device.Take(wall.Build(0)) == 4000);

	// What was planned and never sent is planned again.
	wall.Move(300);
	const effects::RibbonBuffer &moved = wall.Build(0);
	CHECK(device.Uploads.Plan(4000, &moved.Faces).size() == 1);
	CHECK(device.Take(moved) == CHUNK);
	device.Uploads.Forget();
	CHECK(device.Take(moved) == 4000);
}

TEST_CASE("a view signs its face images by what they are", "[render][ribbons][presentation]") {
	effects::RegisterEffectClasses();
	Wall wall("ribbon-uploads.signed", 600);
	const auto sign = [](const effects::RibbonBuffer &ribbons, bool known) {
		render::View view;
		view.RibbonVertices = ribbons.Vertices;
		view.RibbonRuns = ribbons.Runs;
		if (known) view.RibbonFaces = &ribbons.Faces;
		return render::ScenePresentationSignaturesOf(view, {}).Particles;
	};
	for (const bool known : {true, false}) {
		INFO("known " << known);
		const uint64_t still = sign(wall.Build(0), known);
		CHECK(still != 0);
		CHECK(sign(wall.Build(0), known) == still);
		wall.Move(400);
		const uint64_t moved = sign(wall.Build(0), known);
		CHECK(moved != still);
		// Weather is other weather in every picture.
		const uint64_t wet = sign(wall.Build(4), known);
		CHECK(wet != moved);
		CHECK(sign(wall.Build(4), known) != wet);
		CHECK(sign(wall.Build(0), known) == moved);
		wall.Store.DestroyInstance(wall.Parts.back());
		wall.Parts.pop_back();
		CHECK(sign(wall.Build(0), known) != moved);
	}
}
