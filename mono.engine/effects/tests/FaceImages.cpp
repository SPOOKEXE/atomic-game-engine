// What the kept quads of `Decal` and `Texture` rows are after anything that can
// change them, beside quads worked out from the store alone.

#include <engine/core/Bytes.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.effects.face-images")

using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector2;
using engine::core::Vector3;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::effects::Decal;
using engine::effects::FACE_IMAGE_CHUNK;
using engine::effects::RibbonBuffer;
using engine::effects::RibbonRun;
using engine::effects::Texture;
namespace scene = engine::scene;

namespace {
	struct ExpectedImage {
		std::array<Vector3, 4> Corners;
		std::array<Vector2, 4> Coordinates;
		Name Image;
		float EyePull = 0.0f;
		bool RepeatV = false;
		uint32_t Alpha = 0;
	};

	template <class FaceImage>
	bool
	Expect(const Store &store, Entity instance, const FaceImage &image, ExpectedImage &out, Vector2 &size) {
		const Entity part = store.ParentOf(instance);
		const auto *const bounds = store.Get<scene::Bounds>(part);
		CFrame drawn;
		if (bounds == nullptr || image.Transparency >= 1.0f || !scene::DrawnCarrier(store, part, drawn))
			return false;
		const Vector3 normal = scene::NormalOf(image.Face);
		const Vector3 right =
			(std::abs(normal.Y) > 0.5f ? Vector3::ZAxis : Vector3::YAxis).Cross(normal).Unit();
		const Vector3 up = normal.Cross(right).Unit();
		const auto reach = [&](const Vector3 &axis) {
			return std::abs(axis.X) * bounds->HalfExtent.X + std::abs(axis.Y) * bounds->HalfExtent.Y +
				   std::abs(axis.Z) * bounds->HalfExtent.Z;
		};
		const auto corner = [&](float across, float along) {
			return drawn.PointToWorldSpace(
				normal * reach(normal) + right * (reach(right) * across) + up * (reach(up) * along)
			);
		};
		out.Corners = {corner(-1, 1), corner(-1, -1), corner(1, 1), corner(1, -1)};
		size = {reach(right) * 2.0f, reach(up) * 2.0f};
		out.Image = image.Image;
		out.EyePull = 0.0005f * (1.0f + 0.1f * static_cast<float>(image.ZIndex));
		out.Alpha = static_cast<uint32_t>(std::lround((1.0f - image.Transparency) * 255.0f));
		return true;
	}

	// Every image that is drawn, in the order of the rows.
	std::vector<ExpectedImage> ExpectedOf(Store &store) {
		std::vector<ExpectedImage> all;
		store.Query<const Decal>().Without<scene::OutsideWorld>().Each([&](Entity entity,
																		   const Decal &decal) {
			ExpectedImage image;
			Vector2 size;
			if (!Expect(store, entity, decal, image, size)) return;
			image.Coordinates = {Vector2{0, 0}, Vector2{0, 1}, Vector2{1, 0}, Vector2{1, 1}};
			all.push_back(image);
		});
		store.Query<const Texture>().Without<scene::OutsideWorld>().Each([&](Entity entity,
																			 const Texture &texture) {
			ExpectedImage image;
			Vector2 size;
			if (!Expect(store, entity, texture, image, size)) return;
			const Vector2 from{
				texture.OffsetStudsU / texture.StudsPerTileU, texture.OffsetStudsV / texture.StudsPerTileV
			};
			const Vector2 to{
				from.X + size.X / texture.StudsPerTileU, from.Y + size.Y / texture.StudsPerTileV
			};
			image.Coordinates = {from, Vector2{from.X, to.Y}, Vector2{to.X, from.Y}, to};
			image.RepeatV = true;
			all.push_back(image);
		});
		return all;
	}

	// Says what is wrong with a built stream, or nothing.
	std::string Fault(Store &store, const RibbonBuffer &built, size_t ribbons) {
		const std::vector<ExpectedImage> expected = ExpectedOf(store);
		const auto &faces = built.Faces;
		if (faces.FirstRun != ribbons) return "the first image is run " + std::to_string(faces.FirstRun);
		if (faces.Runs != expected.size() || built.Runs.size() != ribbons + expected.size())
			return std::to_string(faces.Runs) + " images and not " + std::to_string(expected.size());
		if (faces.RunChunks.size() != (expected.size() + FACE_IMAGE_CHUNK - 1) / FACE_IMAGE_CHUNK)
			return "too many or too few chunks of runs";
		for (size_t index = 0; index < expected.size(); index++) {
			const ExpectedImage &image = expected[index];
			const RibbonRun &run = built.Runs[ribbons + index];
			const std::string which = "image " + std::to_string(index);
			if (run.Count != 4 || run.First + 4 > faces.Vertices) return which + " is not in the head";
			if (run.Texture != image.Image || run.RepeatV != image.RepeatV || run.Additive ||
				run.FaceCamera || std::abs(run.EyePull - image.EyePull) > 1e-7f)
				return which + " has another look";
			const engine::core::AABB &chunk = faces.RunChunks[index / FACE_IMAGE_CHUNK].Box;
			for (size_t at = 0; at < 4; at++) {
				const auto &vertex = built.Vertices[run.First + at];
				if ((vertex.Position - image.Corners[at]).Magnitude() > 1e-3f) return which + " is elsewhere";
				const Vector2 off = vertex.Coordinate - image.Coordinates[at];
				if (std::abs(off.X) > 1e-3f || std::abs(off.Y) > 1e-3f) return which + " is cut otherwise";
				if (vertex.Colour >> 24 != image.Alpha) return which + " shows through otherwise";
				if (!run.Box.Contains(vertex.Position) || !chunk.Contains(vertex.Position))
					return which + " is out of its box";
			}
		}
		return {};
	}

	size_t Changed(const std::vector<uint64_t> &before, const std::vector<uint64_t> &after) {
		size_t count = before.size() > after.size() ? before.size() - after.size() : 0;
		for (size_t at = 0; at < after.size(); at++)
			count += at >= before.size() || before[at] != after[at] ? 1 : 0;
		return count;
	}

	std::vector<uint64_t> RunRevisions(const RibbonBuffer &built) {
		std::vector<uint64_t> revisions;
		for (const auto &chunk : built.Faces.RunChunks)
			revisions.push_back(chunk.Revision);
		return revisions;
	}
}

TEST_CASE("kept face images are what the world says after every change", "[effects][ribbon][face-images]") {
	engine::effects::RegisterEffectClasses();
	Store store("face-images.kept");
	const Vector3 eye{0, 5, 40};
	std::mt19937 dice(20261230);
	const auto roll = [&](uint32_t sides) { return static_cast<uint32_t>(dice() % sides); };
	const auto number = [&] { return 0.25f + 0.25f * static_cast<float>(roll(12)); };
	const auto somewhere = [&] {
		return CFrame{Vector3{number() * 20.0f, number(), number() * 20.0f}} *
			   CFrame::FromAxisAngle(Vector3::YAxis, number());
	};

	std::vector<Entity> parts, images;
	const auto addPart = [&] {
		scene::PartDesc part;
		part.Frame = somewhere();
		part.Size = {number(), number(), number()};
		const Entity made = scene::MakePart(store, part);
		store.Set(made, scene::Rendered{});
		store.Set(made, scene::PreviousTransform{part.Frame});
		parts.push_back(made);
	};
	const auto live = [&](std::vector<Entity> &from) {
		std::erase_if(from, [&](Entity entity) { return !store.Alive(entity); });
		return from[roll(static_cast<uint32_t>(from.size()))];
	};
	const auto dress = [&](Entity image) {
		const auto style = [&](auto &row) {
			row.Image = Name("face-images." + std::to_string(roll(4)));
			row.Face = static_cast<scene::NormalId>(roll(6));
			row.ZIndex = static_cast<int32_t>(roll(10));
			row.Transparency = roll(6) == 0 ? 1.0f : 0.5f;
			row.Colour.R = number() * 0.3f;
		};
		if (auto *const decal = store.GetMutable<Decal>(image)) style(*decal);
		if (auto *const texture = store.GetMutable<Texture>(image)) {
			style(*texture);
			texture->StudsPerTileU = number();
			texture->StudsPerTileV = number();
			texture->OffsetStudsU = number();
		}
	};
	const auto addImage = [&] {
		const Entity image =
			store.CreateInstance(Classes::Find(Name(roll(3) == 0 ? "Decal" : "Texture")), "Image");
		REQUIRE(store.SetParent(image, live(parts)));
		dress(image);
		images.push_back(image);
	};
	for (int count = 0; count < 300; count++)
		addPart();
	for (int count = 0; count < 1200; count++)
		addImage();
	// One strand before them, whose vertices lie behind theirs.
	std::array<Entity, 2> ends;
	for (Entity &end : ends) {
		end = store.CreateInstance(Classes::Find(Name("Attachment")), "End");
		REQUIRE(store.SetParent(end, parts.front()));
	}
	engine::effects::Beam strand;
	strand.Attachment0 = ends[0];
	strand.Attachment1 = ends[1];
	const Entity beam = store.CreateInstance(Classes::Find(Name("Beam")), "Beam");
	store.Set(beam, strand);

	RibbonBuffer often, seldom;
	const auto build = [&](RibbonBuffer &into) {
		const bool strung = store.Alive(beam) && store.Get<engine::effects::Beam>(beam)->Enabled;
		engine::effects::BuildRibbons(store, eye, 0.0f, into);
		return Fault(store, into, strung ? 1 : 0);
	};
	REQUIRE(build(often).empty());

	// Nothing changed, so every chunk is the one it was, also with weather behind.
	{
		const auto vertices = often.Faces.VertexRevisions;
		const auto runs = RunRevisions(often);
		REQUIRE(vertices.size() > 3);
		often.Vertices.resize(often.Vertices.size() + 6);
		often.Runs.emplace_back().Count = 6;
		REQUIRE(build(often).empty());
		CHECK(Changed(vertices, often.Faces.VertexRevisions) == 0);
		CHECK(Changed(runs, RunRevisions(often)) == 0);
		// Nor by a write that says what was there.
		store.Set(parts[7], scene::Transform{*store.Get<scene::Transform>(parts[7])});
		REQUIRE(build(often).empty());
		CHECK(Changed(vertices, often.Faces.VertexRevisions) == 0);
		// One image is one chunk.
		store
			.GetMutable<Texture>(*std::ranges::find_if(
				images,
				[&](Entity image) {
					const auto *const texture = store.Get<Texture>(image);
					return texture != nullptr && texture->Transparency < 1.0f;
				}
			))
			->OffsetStudsV = 3.5f;
		REQUIRE(build(often).empty());
		CHECK(Changed(vertices, often.Faces.VertexRevisions) == 1);
		CHECK(Changed(runs, RunRevisions(often)) == 0);
	}

	// The clock alone moves what moves, and whether it does is up to `Rendered`.
	{
		const Entity part = store.ParentOf(*std::ranges::find_if(images, [&](Entity image) {
			const auto *const decal = store.Get<Decal>(image);
			return decal != nullptr && decal->Transparency < 1.0f;
		}));
		store.ClearChanges();
		store.AdvanceTick(1.0f / 60.0f);
		scene::CapturePreviousTransforms(store);
		store.Set(part, scene::Transform{somewhere()});
		for (const float alpha : {0.25f, 0.5f, 1.0f, 0.75f}) {
			INFO("alpha " << alpha);
			store.SetFrame(1.0f / 240.0f, alpha);
			const auto before = often.Faces.VertexRevisions;
			REQUIRE(build(often) == "");
			CHECK(Changed(before, often.Faces.VertexRevisions) > 0);
		}
		store.Remove<scene::Rendered>(part);
		REQUIRE(build(often) == "");
		store.Set(part, scene::Rendered{});
		REQUIRE(build(often) == "");
	}

	constexpr uint32_t KINDS = 15;
	for (uint32_t round = 0; round < KINDS * 12; round++) {
		const uint32_t kind = round % KINDS;
		const uint32_t times = roll(8) == 0 ? 200 : 1 + roll(4);
		for (uint32_t time = 0; time < times; time++) {
			const Entity part = live(parts), image = live(images);
			switch (kind) {
			case 0:
				store.Set(part, scene::Transform{somewhere()});
				break;
			case 1:
				dress(image);
				break;
			case 2:
				REQUIRE(store.SetParent(image, part));
				break;
			case 3:
				if (time < 4 && images.size() > 300) store.DestroyInstance(image);
				break;
			case 4:
				if (time < 2 && parts.size() > 100 && part != parts.front()) store.DestroyInstance(part);
				break;
			case 5:
				if (time < 4) addImage();
				break;
			case 6:
				if (time < 2) addPart();
				break;
			case 7:
				store.Set(part, scene::Bounds{{number(), number(), number()}});
				break;
			case 8:
				// As storage marks a whole tree, and its return.
				if (roll(2) == 0)
					store.Set(image, scene::OutsideWorld{});
				else
					store.Remove<scene::OutsideWorld>(image);
				break;
			case 9:
				if (roll(2) == 0)
					store.Set(part, scene::Rendered{});
				else
					store.Remove<scene::Rendered>(part);
				break;
			case 10:
				store.Remove<scene::Bounds>(part);
				break;
			case 11:
				// Under nothing at all, and an image on an image's part.
				(void)store.SetParent(image, roll(2) == 0 ? Entity{} : live(images));
				break;
			case 12:
				// An entity that is both, then one or none.
				if (store.Has<Decal>(image))
					store.Remove<Decal>(image);
				else
					store.Set(image, Decal{});
				break;
			case 13:
				store.Set(part, scene::CharacterLimb{});
				break;
			default:
				if (time == 0 && store.Alive(beam))
					store.GetMutable<engine::effects::Beam>(beam)->Enabled = roll(2) == 0;
				break;
			}
		}
		// Some ticks pass unseen, and each clears the marks of what was written.
		for (uint32_t tick = roll(4); tick > 1; tick--) {
			store.ClearChanges();
			store.AdvanceTick(1.0f / 60.0f);
			scene::CapturePreviousTransforms(store);
		}
		// A pose moves its limbs without a report too.
		if (roll(3) == 0)
			store.Query<scene::Transform>().With<scene::CharacterLimb>().EachParallel(
				[&](Entity, scene::Transform &limb) { limb.Frame.Position.Y += 0.125f; }
			);
		if (roll(2) == 0) store.SetFrame(1.0f / 240.0f, 0.25f * static_cast<float>(roll(5)));

		INFO("round " << round << ", kind " << kind << ", " << times << " times");
		REQUIRE(build(often) == "");
		if (roll(5) == 0) REQUIRE(build(seldom) == "");
	}

	SECTION("the world is loaded again") {
		engine::core::ByteWriter writer;
		REQUIRE(store.Save(writer));
		engine::core::ByteReader reader(writer.Bytes());
		REQUIRE(store.Load(reader));
		CHECK(build(often) == "");
	}
	SECTION("a buffer goes to another world and back") {
		Store other("face-images.other");
		const Entity part = scene::MakePart(other, scene::PartDesc{});
		const Entity decal = other.CreateInstance(Classes::Find(Name("Decal")), "Sign");
		REQUIRE(other.SetParent(decal, part));
		engine::effects::BuildRibbons(other, eye, 0.0f, often);
		CHECK(Fault(other, often, 0) == "");
		CHECK(build(often) == "");
		// Its last image goes.
		other.DestroyInstance(part);
		engine::effects::BuildRibbons(other, eye, 0.0f, often);
		CHECK(often.Runs.empty());
		CHECK(often.Faces.Vertices == 0);
	}
	SECTION("a part and an image that were guessed get their real handles") {
		const Entity part = store.CreatePredictedInstance(Classes::Find(Name("Part")), "Guess");
		store.Set(part, scene::Transform{somewhere()});
		store.Set(part, scene::Bounds{{1, 2, 3}});
		const Entity image = store.CreatePredictedInstance(Classes::Find(Name("Decal")), "Guess");
		REQUIRE(store.SetParent(image, part));
		REQUIRE(build(often) == "");
		const Entity real{(uint64_t{1} << 32) | 900'000u}, sign{(uint64_t{1} << 32) | 900'001u};
		REQUIRE(store.Promote(part, real));
		CHECK(build(often) == "");
		REQUIRE(store.Promote(image, sign));
		CHECK(build(often) == "");
		store.Set(real, scene::Transform{somewhere()});
		store.GetMutable<Decal>(sign)->ZIndex = 9;
		CHECK(build(often) == "");
	}
	SECTION("most of the images go") {
		// Enough of them that their places are given back.
		for (int count = 0; count < 9000; count++)
			addImage();
		REQUIRE(build(often) == "");
		const size_t held = often.Vertices.size();
		live(images);
		for (size_t at = 20; at < images.size(); at++)
			store.DestroyInstance(images[at]);
		REQUIRE(build(often) == "");
		REQUIRE(build(often) == "");
		CHECK(often.Vertices.size() < held / 10);
	}
}
