// Faces without a renderer: expressions and mouth shapes come in at the same
// pace at any frame rate, a line is said on the world's clock, blinks are the
// same everywhere, clip curves drive what weights they name, and hostile rows
// are refused. The same weights move a mesh's vertices for whoever asks.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/AnimatorSamples.hpp>
#include <engine/scene/characters/Faces.hpp>
#include <engine/scene/characters/MotionMatching.hpp>
#include <engine/scene/deform/MeshDeformers.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/meshes/MorphTargets.hpp>
#include <engine/scene/meshes/PosedMesh.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.scene.faces")
TEST_DEPENDS("engine.scene.animation")

using namespace engine;
using Catch::Approx;
using core::Name;

namespace scene_faces_test {
	struct Head {
		ecs::Store Store{"faces"};
		ecs::Entity Part, Face;

		Head() {
			scene::RegisterSceneClasses();
			Part = Store.CreateInstance(ecs::Classes::Find(Name("MeshPart")), "Head");
			Face = Store.CreateInstance(ecs::Classes::Find(Name("FaceController")), "Face");
			REQUIRE(Store.SetParent(Face, Part));
		}

		scene::FaceController &Row() {
			return *Store.GetMutable<scene::FaceController>(Face);
		}
		void Run(float seconds, float step) {
			for (int frame = 0; frame < static_cast<int>(std::lround(seconds / step)); frame++) {
				Store.AdvanceTick(step);
				(void)scene::UpdateFaces(Store);
			}
		}
		float Weight(std::string_view target) const {
			for (const scene::MorphWeight &shown : scene::ShownMorphWeights(Store, Part))
				if (shown.Target.Text() == target) return shown.Weight;
			return 0.0f;
		}
	};

	template <class Row> std::vector<std::byte> Written(const Row &row) {
		core::ByteWriter writer;
		const auto &type = ecs::Components::Describe(ecs::Components::Of<Row>());
		type.Write(writer, &row, 1);
		return {writer.Bytes().begin(), writer.Bytes().end()};
	}
	// Reads a row back. False when it was refused.
	template <class Row> bool ReadBack(std::span<const std::byte> bytes, Row &row) {
		core::ByteReader reader(bytes);
		ecs::Components::Describe(ecs::Components::Of<Row>()).Read(reader, &row, 1);
		return !reader.Failed() && reader.AtEnd();
	}
}

TEST_CASE("a face blends, talks and blinks the same at any frame rate", "[animation][faces]") {
	using namespace scene_faces_test;
	const auto smile = [](float step) {
		Head head;
		head.Row().Expression = Name("Smile");
		head.Run(0.08f, step);
		return head.Weight("mouthSmileLeft");
	};
	// Half way in after `ExpressionTime`, however it was cut up.
	CHECK(smile(0.08f / 2) == Approx(0.4f).margin(0.02));
	CHECK(smile(0.08f / 2) == Approx(smile(0.08f / 16)).margin(0.01));

	Head head;
	head.Row().Expression = Name("Smile");
	head.Run(2.0f, 1.0f / 60.0f);
	CHECK(head.Weight("mouthSmileRight") == Approx(0.8f).margin(1e-3));
	CHECK(head.Weight("jawOpen") == 0.0f);

	// A line: each shape holds from its cue to the next, over the smile, and
	// the mouth is let go at the end. Cues may come in any order.
	const std::array cues{scene::FaceCue{0.5f, Name("ou"), 1.0f}, scene::FaceCue{0.0f, Name("aa"), 1.0f}};
	REQUIRE(scene::SayOnFace(head.Store, head.Face, cues, 1.0f));
	head.Run(0.4f, 1.0f / 60.0f);
	CHECK(head.Weight("jawOpen") == Approx(0.6f).margin(0.02));
	CHECK(scene::SpeechTimeOf(head.Store, head.Face).value_or(-1) == Approx(0.4f).margin(0.02));
	head.Run(0.4f, 1.0f / 60.0f);
	CHECK(head.Weight("mouthPucker") == Approx(0.8f).margin(0.02));
	CHECK(head.Weight("jawOpen") == Approx(0.15f).margin(0.02));
	CHECK(head.Weight("mouthSmileLeft") > 0.7f);
	head.Run(0.6f, 1.0f / 60.0f);
	CHECK_FALSE(scene::SpeechTimeOf(head.Store, head.Face));
	CHECK(head.Weight("mouthPucker") == Approx(0.0f).margin(0.01));

	// Weights set by hand are what the face adds to, and a shape of one's own
	// replaces the built-in one of its name.
	REQUIRE(scene::SetMorphWeight(head.Store, head.Part, Name("browInnerUp"), 0.25f));
	const std::array own{scene::MorphWeight{Name("mouthSmileLeft"), 0.3f}};
	REQUIRE(scene::SetFacePose(head.Store, head.Face, Name("Smile"), own));
	head.Run(1.0f, 1.0f / 60.0f);
	CHECK(head.Weight("browInnerUp") == 0.25f);
	CHECK(head.Weight("mouthSmileLeft") == Approx(0.3f).margin(1e-3));
	CHECK(head.Weight("mouthSmileRight") == Approx(0.0f).margin(1e-3));

	// A clip's curves reach the targets they name, by how much of the pose
	// their tracks make up.
	const ecs::Entity animator = head.Store.CreateInstance(scene::AnimatorClass(), "Animator");
	REQUIRE(head.Store.SetParent(animator, head.Part));
	scene::AnimatorSamples samples;
	samples.Animators[animator].Curves = {{Name("browInnerUp"), 1.0f, 0.5f}, {Name("jawOpen"), 0.4f, 1.0f}};
	head.Store.SetResource(samples);
	head.Run(0.1f, 1.0f / 60.0f);
	CHECK(head.Weight("browInnerUp") == Approx(0.625f));
	CHECK(head.Weight("jawOpen") == Approx(0.4f).margin(0.01));

	// Blinks: about as many as asked for, and the same for one seed.
	int blinks = 0;
	bool shut = false, differs = false;
	for (int at = 0; at < 60 * 240; at++) {
		const double seconds = at / 240.0;
		const float lid = scene::BlinkAt(7, 15, seconds);
		REQUIRE((lid >= 0.0f && lid <= 1.0f));
		CHECK(lid == scene::BlinkAt(7, 15, seconds));
		differs = differs || lid != scene::BlinkAt(8, 15, seconds);
		if (lid > 0.9f && !shut) blinks++;
		shut = lid > 0.9f || (shut && lid > 0.1f);
	}
	CHECK(blinks == 15);
	CHECK(differs);
	CHECK(scene::BlinkAt(7, 0, 3.0) == 0.0f);

	// Every shape the set names is one of ARKit's by spelling: a base name, or
	// one with its side.
	std::set<std::string> names;
	for (const scene::FacePose &pose : scene::BuiltInFacePoses())
		names.emplace(pose.Name.Text());
	CHECK(names.size() == scene::BuiltInFacePoses().size());
	for (const char *viseme :
		 {"sil", "PP", "FF", "TH", "DD", "kk", "CH", "SS", "nn", "RR", "aa", "E", "ih", "oh", "ou"})
		CHECK(names.contains(viseme));
}

// A crowd that stands still costs a look at each face, and one that speaks costs its own.
TEST_CASE("a face that shows what it is asked for is not worked out again", "[animation][faces]") {
	using namespace scene_faces_test;
	Head head;
	ecs::Store &store = head.Store;
	std::vector<ecs::Entity> parts, faces;
	for (int index = 0; index < 50; index++) {
		parts.push_back(store.CreateInstance(ecs::Classes::Find(Name("MeshPart")), "Head"));
		faces.push_back(store.CreateInstance(ecs::Classes::Find(Name("FaceController")), "Face"));
		REQUIRE(store.SetParent(faces.back(), parts.back()));
		store.GetMutable<scene::FaceController>(faces.back())->Expression = Name("Smile");
	}
	const auto worked = [&](int frames) {
		const auto before = *store.Resource<scene::MorphPoses>();
		for (int frame = 0; frame < frames; frame++) {
			store.ClearChanges();
			head.Run(1.0f / 60.0f, 1.0f / 60.0f);
		}
		const auto &after = *store.Resource<scene::MorphPoses>();
		return std::pair(after.Worked - before.Worked, after.Gathered - before.Gathered);
	};
	const auto shown = [&](size_t index, std::string_view target) {
		for (const scene::MorphWeight &weight : scene::ShownMorphWeights(store, parts[index]))
			if (weight.Target.Text() == target) return weight.Weight;
		return 0.0f;
	};
	head.Run(5.0f, 1.0f / 60.0f);
	CHECK(shown(0, "mouthSmileLeft") == Approx(0.8f));
	CHECK(worked(60) == std::pair<uint64_t, uint64_t>(0, 0));

	// A write is answered at once, and what hangs under other things does not look
	// for its animator again.
	store.GetMutable<scene::FaceController>(faces[3])->ExpressionWeight = 0.5f;
	CHECK(worked(300).second == 0);
	CHECK(shown(3, "mouthSmileLeft") == Approx(0.4f));
	CHECK(shown(4, "mouthSmileLeft") == Approx(0.8f));
	CHECK(worked(10).first == 0);
	REQUIRE(scene::SetMorphWeight(store, parts[5], Name("jawOpen"), 0.25f));
	(void)worked(1);
	CHECK(shown(5, "jawOpen") == 0.25f);
	CHECK(worked(10).first == 0);

	// A line keeps one face busy while it lasts, and lets the mouth go after it.
	const std::array cues{scene::FaceCue{0.0f, Name("aa"), 1.0f}};
	REQUIRE(scene::SayOnFace(store, faces[7], cues, 0.5f));
	(void)worked(20);
	CHECK(shown(7, "jawOpen") > 0.5f);
	CHECK(worked(5).first == 5);
	(void)worked(300);
	CHECK(shown(7, "jawOpen") == Approx(0.0f).margin(1e-3));
	CHECK(worked(10).first == 0);

	// Blinks close and open, and cost nothing between them.
	store.GetMutable<scene::FaceController>(faces[9])->BlinkRate = 60.0f;
	(void)worked(1);
	float shut = 0.0f;
	uint64_t busy = 0;
	for (int frame = 0; frame < 120; frame++) {
		busy += worked(1).first;
		shut = std::max(shut, shown(9, "eyeBlinkLeft"));
	}
	CHECK(shut > 0.5f);
	CHECK(busy > 0);
	CHECK(busy < 60);
	store.GetMutable<scene::FaceController>(faces[9])->BlinkRate = 0.0f;
	(void)worked(1);
	CHECK(shown(9, "eyeBlinkLeft") == 0.0f);

	// A curve that starts and stops again, an animator that comes later, a face that
	// moves to another part and one that is gone.
	const ecs::Entity animator = store.CreateInstance(scene::AnimatorClass(), "Animator");
	REQUIRE(store.SetParent(animator, parts[11]));
	scene::AnimatorSamples samples;
	samples.Animators[animator].Curves = {{Name("jawOpen"), 0.4f, 1.0f}};
	store.SetResource(samples);
	// A look at the tree works every part out once, and the curve three times.
	CHECK(worked(3) == std::pair<uint64_t, uint64_t>(51 + 2, 1));
	CHECK(shown(11, "jawOpen") == Approx(0.4f));
	store.SetResource(scene::AnimatorSamples{});
	(void)worked(1);
	CHECK(shown(11, "jawOpen") == 0.0f);
	CHECK(worked(10).first == 0);
	REQUIRE(store.SetParent(faces[13], parts[14]));
	(void)worked(1);
	CHECK(shown(13, "mouthSmileLeft") == 0.0f);
	store.Destroy(faces[15]);
	store.Destroy(parts[16]);
	(void)worked(1);
	CHECK(shown(15, "mouthSmileLeft") == 0.0f);
	CHECK_FALSE(store.Resource<scene::MorphPoses>()->Parts.contains(parts[16]));
}

TEST_CASE("morph targets move a mesh, and bad rows are refused", "[animation][faces][meshes]") {
	using namespace scene_faces_test;
	Head head;
	ecs::Store &store = head.Store;
	const ecs::Entity mesh = store.CreateInstance(ecs::Classes::Find(Name("EditableMesh")), "Shape");
	scene::EditableMesh geometry;
	geometry.Positions = {{-1, -1, -1}, {1, -1, -1}, {1, 1, 1}, {-1, 1, 1}};
	geometry.Normals.assign(4, core::Vector3{0, 1, 0});
	geometry.Indices = {0, 1, 2, 0, 2, 3};
	geometry.Revision = 1;
	store.Set(mesh, geometry);
	const std::array raise{scene::MorphVertex{3, {0, 0.5f, 0}, {}}, scene::MorphVertex{2, {0, 1, 0}, {}}};
	REQUIRE(scene::SetMorphShape(store, mesh, Name("Raise"), raise));
	CHECK(store.Get<scene::EditableMesh>(mesh)->Revision == 2);
	// A vertex it does not have, a vertex twice, a move that is no number.
	const std::array missing{scene::MorphVertex{4, {0, 1, 0}, {}}};
	const std::array twice{scene::MorphVertex{1, {0, 1, 0}, {}}, scene::MorphVertex{1, {0, 1, 0}, {}}};
	const std::array nan{scene::MorphVertex{1, {0, NAN, 0}, {}}};
	CHECK_FALSE(scene::SetMorphShape(store, mesh, Name("Bad"), missing));
	CHECK_FALSE(scene::SetMorphShape(store, mesh, Name("Bad"), twice));
	CHECK_FALSE(scene::SetMorphShape(store, mesh, Name("Bad"), nan));
	CHECK_FALSE(scene::SetMorphShape(store, head.Part, Name("Bad"), raise));

	scene::Visual visual;
	visual.Mesh = scene::EditableMeshContentName(store, mesh);
	store.Set(head.Part, visual);
	store.Set(head.Part, scene::Bounds{{1, 1, 1}});
	REQUIRE(scene::MorphShapesOf(store, head.Part).size() == 1);
	std::vector<core::Vector3> rest, moved;
	REQUIRE(scene::PoseMesh(store, head.Part, rest));
	REQUIRE(scene::SetMorphWeight(store, head.Part, Name("Raise"), 0.5f));
	CHECK_FALSE(scene::SetMorphWeight(store, head.Part, Name("Raise"), NAN));
	REQUIRE(scene::PoseMesh(store, head.Part, moved));
	CHECK((moved[0] - rest[0]).Magnitude() == 0.0f);
	CHECK((moved[2] - rest[2]).Y == Approx(0.5f));
	CHECK((moved[3] - rest[3]).Y == Approx(0.25f));

	// The device gets the same weights, and stops hearing of the part when the
	// last one goes.
	scene::MeshDeformRows rows;
	scene::CollectMeshDeformers(store, rows);
	REQUIRE(rows.Rows.size() == 1);
	REQUIRE(rows.Rows[0].Morphs.size() == 1);
	CHECK(rows.Rows[0].Morphs[0].Weight == 0.5f);
	store.DestroyInstance(head.Face);
	REQUIRE(scene::SetMorphWeight(store, head.Part, Name("Raise"), std::nullopt));
	(void)scene::UpdateFaces(store);
	scene::CollectMeshDeformers(store, rows);
	CHECK(rows.Rows.empty());

	// Every row goes over the wire whole or not at all.
	const auto whole = [](const auto &row) {
		using Row = std::decay_t<decltype(row)>;
		const std::vector<std::byte> bytes = Written(row);
		Row back;
		REQUIRE(ReadBack(bytes, back));
		CHECK(Written(back) == bytes);
		for (size_t length = 0; length < bytes.size(); length++) {
			Row cut;
			CHECK_FALSE(ReadBack<Row>(std::span(bytes).first(length), cut));
		}
	};
	whole(*store.Get<scene::MorphTargets>(mesh));
	whole(scene::MorphWeights{{{Name("jawOpen"), 0.5f}, {Name("tongueOut"), -1.0f}}});
	whole(scene::FacePoses{{{Name("Wink"), {{Name("eyeBlinkLeft"), 1.0f}}}}});
	scene::FaceSpeech speech;
	speech.StartTick = 9;
	speech.Step = 1.0f / 60.0f;
	speech.Duration = 2.0f;
	speech.Cues = {{0.0f, Name("aa"), 1.0f}, {1.0f, Name("oh"), 0.5f}};
	whole(speech);
	scene::FaceController row;
	row.Expression = Name("Sad");
	row.BlinkRate = 12.0f;
	whole(row);

	// A script cannot set these, so a row that has them comes back as if one had
	// tried: a weight past one, a time that runs backwards, blinks without end.
	scene::FaceController far = row, kept;
	far.ExpressionWeight = std::numeric_limits<float>::infinity();
	far.VisemeWeight = -1e30f;
	far.ExpressionTime = -1.0f;
	far.VisemeTime = 1e30f;
	far.BlinkRate = 1e30f;
	REQUIRE(ReadBack(Written(far), kept));
	CHECK(kept.ExpressionWeight == 1.0f);
	CHECK(kept.VisemeWeight == 0.0f);
	CHECK(kept.ExpressionTime == 0.0f);
	CHECK(kept.VisemeTime == 10.0f);
	CHECK(kept.BlinkRate == 120.0f);
	far.VisemeTime = NAN;
	CHECK_FALSE(ReadBack(Written(far), kept));

	// The same for a motion matching track.
	scene::MotionMatcher matcher;
	matcher.Database = head.Part;
	matcher.DesiredVelocity = {1, 2, 3};
	matcher.DesiredFacing = {4, 5, 6};
	matcher.FollowCharacter = false;
	whole(matcher);
	matcher.SearchInterval = -1.0f;
	matcher.TransitionTime = 1e30f;
	matcher.Responsiveness = 0.0f;
	matcher.ChangeThreshold = -std::numeric_limits<float>::infinity();
	scene::MotionMatcher followed;
	REQUIRE(ReadBack(Written(matcher), followed));
	CHECK(followed.Database == head.Part);
	CHECK(followed.DesiredFacing.Z == 6.0f);
	CHECK_FALSE(followed.FollowCharacter);
	CHECK(followed.SearchInterval == 0.0f);
	CHECK(followed.TransitionTime == 2.0f);
	CHECK(followed.Responsiveness == 0.01f);
	CHECK(followed.ChangeThreshold == 0.0f);
	matcher.Responsiveness = NAN;
	CHECK_FALSE(ReadBack(Written(matcher), followed));

	// Bytes never come without a revision, which says nothing was decoded yet.
	const scene::MotionDatabase unnumbered{{std::byte{1}, std::byte{2}}, 0};
	scene::MotionDatabase library;
	REQUIRE(ReadBack(Written(unnumbered), library));
	CHECK(library.Data == unnumbered.Data);
	CHECK(library.Revision == 1);
	REQUIRE(ReadBack(Written(scene::MotionDatabase{}), library));
	CHECK(library.Revision == 0);

	scene::MorphWeights wild{{{Name("jawOpen"), std::numeric_limits<float>::infinity()}}};
	scene::MorphWeights back;
	CHECK_FALSE(ReadBack(Written(wild), back));
	// A count far past the bytes behind it.
	std::vector<std::byte> lying = Written(*store.Get<scene::MorphTargets>(mesh));
	lying[0] = std::byte{0xFF};
	lying[1] = std::byte{0xFF};
	scene::MorphTargets none;
	CHECK_FALSE(ReadBack(lying, none));
	CHECK(none.Shapes.empty());
}
