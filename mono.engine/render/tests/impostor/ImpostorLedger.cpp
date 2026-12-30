// When an impostor is baked and when it is not, over thousands of frames without a device:
// once for each thing that looks different, whoever asks for it and however its textures
// stream, and never by turns for two that want one place.

#include "../foliage/FoliageShapes.hpp"
#include "ContentHash.hpp"
#include "impostor/ImpostorLibrary.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

using namespace engine;
using namespace engine::render;
using namespace engine::render::test;

TEST_SUITE_ID("engine.render.impostorledger");
TEST_DEPENDS("engine.render.meshtable")

namespace {
	// Crates that differ in one number, which is enough to be others.
	assets::MeshData CrateOf(int number) {
		assets::MeshData mesh = FoliageCrateShape().Mesh;
		mesh.Vertices.front().TexCoord[0] += float(number) * 0.01f;
		return mesh;
	}

	core::Name CrateName(int number) {
		return core::Name("ledger.crate" + std::to_string(number));
	}

	// What something in view asks for.
	struct Wish {
		core::Name Mesh;
		core::Name Owner{};
		double Worth = 100.0;
		uint64_t Recipe = 1;
		bool Blurred = false;
	};

	// The library without its device: a bake is three frames, its check is compared for five
	// more while the next is baked, and what it finds is made up.
	struct Trial {
		// Few, so that not many meshes fill them.
		static constexpr size_t PLACES = 16;

		explicit Trial(size_t places = PLACES) {
			Ledger.Offer(places);
		}

		MeshTable Meshes;
		ImpostorLedger Ledger;
		uint64_t Frame = 0;
		int Bakes = 0, Checks = 0, Row = 0, Compared = 0;
		// How many of the last frame's wishes were shown as an impostor.
		size_t Shown = 0;
		ImpostorMatch Finds{.Outline = 0.9f, .Worst = 0.85f, .Colour = 0.01f, .Shade = 0.05f, .Cover = 1.0f};

		void Know(int number, core::Name owner = {}) {
			REQUIRE(Meshes.Add(CrateName(number), CrateOf(number), owner));
		}

		void Show(std::span<const Wish> wishes, int frames = 1) {
			for (int frame = 0; frame < frames; ++frame) {
				Ledger.Begin(++Frame);
				Ask(wishes);
				Work();
			}
		}
		void Show(const Wish &wish, int frames = 1) {
			Show({&wish, 1}, frames);
		}

		// Frames of a view in whose mirror alone the wish is. The mirror is drawn first
		// whatever there is to do, and then only when the ledger's signature is another.
		//
		// @return How often it was drawn.
		int Mirror(const Wish &wish, int frames) {
			std::optional<uint64_t> drawn;
			int draws = 0;
			for (int frame = 0; frame < frames; ++frame) {
				Ledger.Begin(++Frame);
				if (const uint64_t work = Ledger.WorkSignature(); drawn != work) {
					drawn = work;
					++draws;
					Ask({&wish, 1});
				}
				Work();
			}
			return draws;
		}

		// Draws what is wished for and asks for the rest.
		void Ask(std::span<const Wish> wishes) {
			Shown = 0;
			for (const Wish &wish : wishes) {
				const MeshEntry &mesh = Meshes.Resolve(wish.Mesh, wish.Owner);
				ImpostorSubject subject;
				subject.Key = ContentHash().Add(wish.Mesh.Id()).Add(wish.Owner.Id()).Value();
				subject.Look = 7;
				subject.Recipe = wish.Recipe;
				subject.Blurred = wish.Blurred;
				subject.Mesh = &mesh;
				subject.Worth = wish.Worth;
				Shown += Ledger.Find(subject.Key, mesh.Revision) != nullptr ? 1 : 0;
				Ledger.Want(std::move(subject));
			}
		}

		void Work() {
			Ledger.Read(Meshes);
			if (Ledger.Judging() != nullptr && ++Compared == 5) ++Checks, Ledger.Answer(Finds, {});
			if (const auto *const making = Ledger.Making();
				making != nullptr && making->State == ImpostorLedger::Stage::Checking) {
				if (making->Judged)
					Ledger.Answer();
				else if (Ledger.Judging() == nullptr)
					Compared = 0, Ledger.Judge();
				else
					return;
			}
			if (!Ledger.Sift()) return;
			const ImpostorLedger::Turn turn = Ledger.Next();
			if (turn.Subject == nullptr) return;
			if (turn.Fresh) Row = 0;
			if (++Row < 3) return;
			turn.Of->State = ImpostorLedger::Stage::Checking;
			++Bakes;
		}
	};

	std::vector<Wish> WishesOf(int first, int last, double worth = 100.0, core::Name owner = {}) {
		std::vector<Wish> wishes;
		for (int number = first; number < last; ++number)
			wishes.push_back({.Mesh = CrateName(number), .Owner = owner, .Worth = worth});
		return wishes;
	}
}

TEST_CASE("baking takes what a frame has to spare", "[render][impostor]") {
	// Frames of so long by themselves and so much longer for each row, and never shorter than
	// the screen's. Every ninth is held up by something else.
	struct Machine {
		double Frame, Row, Screen;
	};
	const auto run = [](ImpostorPace &pace, const Machine &machine, int frames) {
		double rows = 0.0;
		for (int frame = 0; frame < frames; ++frame) {
			rows += pace.Rows();
			const double lasts = std::max(machine.Frame + machine.Row * pace.Rows(), machine.Screen);
			pace.Note(frame % 9 == 0 ? lasts * 2.0 : lasts);
		}
		return rows / frames;
	};
	ImpostorPace waits, slow, quick;
	CHECK(waits.Rows() == 1);
	// One that waits for its screen soon bakes as much as it may.
	CHECK(run(waits, {8.0, 0.4, 16.7}, 40) > 2.0);
	CHECK(run(waits, {8.0, 0.4, 16.7}, 400) == double(IMPOSTOR_FRAME_ROWS));
	// One that each row holds up draws one, but for a try now and then.
	CHECK(run(slow, {16.0, 6.0, 0.0}, 2000) < 1.2);
	// One in between stays under a fifth.
	(void)run(quick, {3.0, 0.4, 0.0}, 400);
	const double rows = run(quick, {3.0, 0.4, 0.0}, 2000);
	CHECK(rows > 1.0);
	CHECK(rows < 2.7);
	// A scene that takes longer for good is not taken for the baking.
	(void)run(waits, {24.0, 0.4, 16.7}, 400);
	CHECK(run(waits, {24.0, 0.4, 16.7}, 400) > 3.5);
	// And a slower machine ends the haste within a few frames.
	(void)run(waits, {24.0, 9.0, 16.7}, 40);
	CHECK(waits.Rows() == 1);
}

TEST_CASE("equal meshes have one number whatever they are called", "[render][impostor]") {
	MeshTable meshes;
	const core::Name other("ledger.other-world");
	const auto read = [&](const core::Name &name, core::Name owner, size_t budget) {
		ImpostorMeshReader reader;
		const MeshEntry &mesh = meshes.Resolve(name, owner);
		for (int tries = 0; tries < 100'000; ++tries)
			if (size_t most = budget; reader.Read(meshes, mesh, most)) return reader;
		FAIL("the mesh was never read to its end");
		return reader;
	};
	const assets::MeshData tree = FoliageTreeShape(9).Mesh;
	REQUIRE(meshes.Add(core::Name("ledger.tree"), tree));
	REQUIRE(meshes.Add(core::Name("ledger.same"), tree, other));
	const ImpostorMeshReader whole = read(core::Name("ledger.tree"), {}, size_t(1) << 40);
	CHECK(whole.Content() != 0);
	for (const size_t budget : {size_t(1), size_t(700), IMPOSTOR_FRAME_VERTICES}) {
		INFO("read " << budget << " vertices at a time");
		const ImpostorMeshReader parts = read(core::Name("ledger.same"), other, budget);
		CHECK(parts.Content() == whole.Content());
		CHECK(parts.Box().Centre == whole.Box().Centre);
		CHECK(parts.Box().Half == whole.Box().Half);
	}
	// No vertex is further out than one.
	float furthest = 0.0f;
	for (const assets::MeshVertex &vertex : tree.Vertices) {
		const glm::vec3 at(vertex.Position[0], vertex.Position[1], vertex.Position[2]);
		furthest = std::max(furthest, glm::length((at - whole.Box().Centre) / whole.Box().Half));
	}
	CHECK(furthest == Catch::Approx(1.0f).margin(1e-4));

	// Whatever shows makes another of it.
	int number = 0;
	const auto differs = [&](const assets::MeshData &mesh) {
		const core::Name name("ledger.changed" + std::to_string(++number));
		REQUIRE(meshes.Add(name, mesh));
		INFO("change " << number);
		CHECK(read(name, {}, IMPOSTOR_FRAME_VERTICES).Content() != whole.Content());
	};
	assets::MeshData changed = tree;
	changed.Vertices.back().Normal[1] += 0.5f;
	differs(changed);
	changed = tree;
	changed.Attributes[0].back()[2] += 0.5f;
	differs(changed);
	changed = tree;
	std::swap(changed.Indices.front(), changed.Indices.back());
	differs(changed);
	changed = tree;
	changed.Submeshes.clear();
	assets::Submesh &run = changed.Submeshes.emplace_back();
	run.FirstIndex = 0;
	run.IndexCount = uint32_t(changed.Indices.size());
	run.Texture = "ledger.bark";
	differs(changed);
}

TEST_CASE("an impostor is baked once while nothing changes", "[render][impostor]") {
	Trial trial;
	trial.Know(0);
	Wish wish{.Mesh = CrateName(0)};
	trial.Show(wish, 20);
	CHECK(trial.Shown == 1);
	trial.Show(wish, 3000);
	CHECK(trial.Bakes == 1);
	CHECK(trial.Ledger.WorkSignature() == 0);
	CHECK_FALSE(trial.Ledger.Pending());
	// Not after a long look elsewhere either.
	trial.Show(std::span<const Wish>{}, 5000);
	trial.Show(wish, 300);
	CHECK(trial.Bakes == 1);

	// Another picture on its texture bakes it once more, and it is shown all the while.
	wish.Recipe = 2;
	for (int frame = 0; frame < 300; ++frame) {
		trial.Show(wish);
		REQUIRE(trial.Shown == 1);
	}
	CHECK(trial.Bakes == 2);

	// What was refused is not tried again.
	trial.Finds = {.Outline = 0.4f};
	trial.Know(1);
	trial.Show(Wish{.Mesh = CrateName(1)}, 3000);
	CHECK(trial.Bakes == 3);
	CHECK(trial.Shown == 0);
	CHECK(trial.Ledger.Refused() == 1);
	CHECK(trial.Ledger.Held() == 1);
	CHECK(trial.Ledger.WorkSignature() == 0);
}

TEST_CASE("levels that stream in and out bake an impostor once more at most", "[render][impostor]") {
	Trial trial;
	trial.Know(0);
	Wish wish{.Mesh = CrateName(0), .Blurred = true};
	trial.Show(wish, 500);
	CHECK(trial.Bakes == 1);
	for (int turn = 0; turn < 60; ++turn) {
		wish.Blurred = !wish.Blurred;
		trial.Show(wish, 50);
	}
	CHECK(trial.Bakes == 2);
	CHECK(trial.Shown == 1);
}

TEST_CASE("two panels that take turns keep their impostors", "[render][impostor]") {
	const core::Name other("ledger.other-world");
	{
		// Two worlds that show the same things share them.
		Trial trial;
		for (int number = 0; number < 8; ++number)
			trial.Know(number), trial.Know(number, other);
		const std::vector<Wish> left = WishesOf(0, 8), right = WishesOf(0, 8, 100.0, other);
		for (int turn = 0; turn < 1000; ++turn)
			trial.Show(left), trial.Show(right);
		CHECK(trial.Bakes == 8);
		CHECK(trial.Shown == 8);
		trial.Show(left);
		CHECK(trial.Shown == 8);
	}
	// More than there are places for: some stay meshes, and none is baked by turns.
	Trial trial;
	for (int number = 0; number < 20; ++number)
		trial.Know(number);
	const std::vector<Wish> left = WishesOf(0, 10), right = WishesOf(10, 20);
	for (int turn = 0; turn < 2000; ++turn)
		trial.Show(left), trial.Show(right);
	CHECK(trial.Bakes == int(Trial::PLACES));
	CHECK(trial.Ledger.Held() == Trial::PLACES);
	CHECK(trial.Ledger.WorkSignature() == 0);
}

TEST_CASE("a mesh that is filled again is known again", "[render][impostor]") {
	Trial trial;
	const core::Name pooled("ledger.pooled");
	// As the plants of one spot make way for those of the next and come back.
	for (int turn = 0; turn < 9; ++turn) {
		REQUIRE(trial.Meshes.Add(pooled, CrateOf(turn % 3)));
		trial.Show(Wish{.Mesh = pooled}, 600);
		CHECK(trial.Shown == 1);
	}
	CHECK(trial.Bakes == 3);
	CHECK(trial.Checks == 3);

	// One that moves by itself is left alone until it stands still.
	for (int turn = 0; turn < 300; ++turn) {
		REQUIRE(trial.Meshes.Add(pooled, CrateOf(10 + turn)));
		trial.Show(Wish{.Mesh = pooled});
	}
	CHECK(trial.Bakes == 3);
	CHECK(trial.Ledger.WorkSignature() == 0);
	trial.Show(Wish{.Mesh = pooled}, int(IMPOSTOR_MOST_STILL_FRAMES) + 20);
	CHECK(trial.Bakes == 4);
	CHECK(trial.Shown == 1);
}

TEST_CASE("a still mirror is drawn until its impostors are in it", "[render][impostor]") {
	Trial trial;
	const Wish wish{.Mesh = CrateName(0)};
	// The first time it is baked. When its mesh is filled again with the same it only has to be
	// known again, and the atlas was there all along.
	for (int turn = 0; turn < 4; ++turn) {
		INFO("turn " << turn);
		trial.Know(0);
		const int draws = trial.Mirror(wish, int(IMPOSTOR_MOST_STILL_FRAMES) + 20);
		CHECK(trial.Shown == 1);
		CHECK(trial.Bakes == 1);
		CHECK(trial.Ledger.WorkSignature() == 0);
		// And no longer than that.
		CHECK(draws < 30);
	}
}

TEST_CASE("a place goes to what saves far more, and back without a check", "[render][impostor]") {
	Trial trial;
	const int places = int(Trial::PLACES);
	for (int number = 0; number <= places; ++number)
		trial.Know(number);
	std::vector<Wish> wishes = WishesOf(0, places);
	trial.Show(wishes, 200);
	REQUIRE(trial.Bakes == places);
	CHECK(trial.Shown == size_t(places));

	wishes.push_back({.Mesh = CrateName(places), .Worth = 300.0});
	trial.Show(wishes, 500);
	CHECK(trial.Bakes == places);
	CHECK(trial.Ledger.WorkSignature() == 0);
	wishes.back().Worth = 500.0;
	trial.Show(wishes, 3000);
	CHECK(trial.Bakes == places + 1);
	CHECK(trial.Shown == size_t(places));
	CHECK(trial.Ledger.WorkSignature() == 0);

	// The one that gave way is known, so its picture is only drawn again.
	wishes.pop_back();
	trial.Show(wishes, 200);
	CHECK(trial.Shown == size_t(places));
	CHECK(trial.Bakes == places + 2);
	CHECK(trial.Checks == places + 1);
	CHECK(trial.Ledger.Held() == Trial::PLACES);
}

TEST_CASE("a mixed wood is all impostors while one walks and turns in it", "[render][impostor]") {
	// Seven kinds of tree with six individuals each, and shrubs that are never seen at once.
	constexpr int TREES = 42, LOOKS = 90, SEEN = 60;
	Trial trial(MAXIMUM_IMPOSTORS);
	for (int number = 0; number < LOOKS; ++number)
		trial.Know(number);
	const auto view = [&](int turn) {
		std::vector<Wish> wishes = WishesOf(0, TREES);
		// What a tree saves goes up and down with where one stands.
		for (Wish &wish : wishes)
			wish.Worth *= 1.0 + double((turn * 7 + int(wishes.size())) % 5);
		for (int shrub = 0; shrub < SEEN - TREES; ++shrub)
			wishes.push_back(
				{.Mesh = CrateName(TREES + (turn * 9 + shrub) % (LOOKS - TREES)), .Worth = 30.0}
			);
		return wishes;
	};
	trial.Show(view(0), 400);
	CHECK(trial.Shown == SEEN);
	CHECK(trial.Bakes == SEEN);
	size_t least = TREES;
	for (int turn = 0; turn < 60; ++turn) {
		const std::vector<Wish> wishes = view(turn);
		trial.Show(wishes, 300);
		CHECK(trial.Shown == SEEN);
		CHECK(trial.Ledger.WorkSignature() == 0);
		// The trees keep theirs whatever the shrubs do.
		trial.Show(std::span(wishes).first(TREES));
		least = std::min(least, trial.Shown);
	}
	CHECK(least == TREES);
	CHECK(trial.Ledger.Held() == MAXIMUM_IMPOSTORS);
	CHECK(trial.Ledger.Showing() == TREES);
	CHECK(trial.Ledger.Without() == 0);
	// Each look was only ever compared once.
	CHECK(trial.Checks == LOOKS);

	// Where the device reads no blocks the same wood has a quarter of the places, and nothing
	// is baked by turns for want of them.
	Trial plain(size_t(IMPOSTOR_BUDGET / ImpostorAtlasBytes(false)));
	for (int number = 0; number < TREES; ++number)
		plain.Know(number);
	plain.Show(WishesOf(0, TREES), 3000);
	CHECK(plain.Shown == MAXIMUM_IMPOSTORS / 4);
	CHECK(plain.Bakes == int(MAXIMUM_IMPOSTORS / 4));
	CHECK(plain.Ledger.Showing() == MAXIMUM_IMPOSTORS / 4);
	CHECK(plain.Ledger.Without() == TREES - MAXIMUM_IMPOSTORS / 4);
	CHECK(plain.Ledger.WorkSignature() == 0);
	CHECK(ImpostorAtlasBytes(true) * MAXIMUM_IMPOSTORS <= IMPOSTOR_BUDGET);
	CHECK(ImpostorAtlasBytes(true) * (MAXIMUM_IMPOSTORS + 1) > IMPOSTOR_BUDGET);
}

TEST_CASE("turning among more looks than places comes to rest", "[render][impostor]") {
	// Places for a half, a look less than all of them, and a wide view.
	struct Ring {
		int Looks, Seen, Step;
	};
	for (const Ring &ring : {Ring{32, 6, 5}, Ring{Trial::PLACES + 1, 5, 9}, Ring{40, 14, 3}}) {
		INFO(ring.Looks << " looks, " << ring.Seen << " in view, " << ring.Step << " frames for each");
		Trial trial;
		for (int number = 0; number < ring.Looks; ++number)
			trial.Know(number);
		const auto view = [&](int first) {
			std::vector<Wish> wishes;
			for (int seen = 0; seen < ring.Seen; ++seen)
				wishes.push_back({.Mesh = CrateName((first + seen) % ring.Looks)});
			return wishes;
		};
		// The impostors shown over one turn.
		const auto turn = [&] {
			size_t shown = 0;
			for (int first = 0; first < ring.Looks; ++first)
				trial.Show(view(first), ring.Step), shown += trial.Shown;
			return shown;
		};
		for (int turns = 0; turns < 40; ++turns)
			turn();
		const int settled = trial.Bakes;
		// Each was made once and few of them twice.
		CHECK(settled <= 2 * ring.Looks);
		size_t least = size_t(ring.Looks * ring.Seen);
		for (int turns = 0; turns < 40; ++turns)
			least = std::min(least, turn());
		CHECK(trial.Bakes == settled);
		// Every place is of use all the while.
		CHECK(least == Trial::PLACES * size_t(ring.Seen));

		// Who stops gets all that is in view, though the places are taken.
		const std::vector<Wish> still = view(ring.Looks / 3);
		trial.Show(still, int(IMPOSTOR_PAYS_FRAMES) + 10 * ring.Seen);
		CHECK(trial.Shown == size_t(ring.Seen));
		trial.Show(still);
		CHECK(trial.Ledger.WorkSignature() == 0);
		CHECK(trial.Checks <= ring.Looks);
	}
}
