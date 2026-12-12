#include <engine/assets/Animation.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.assets.animation")

namespace {
	engine::assets::AnimationData Clip() {
		engine::assets::AnimationData clip;
		clip.Duration = 2.0f;
		clip.Channels = {{1, {{0.0f, {}}, {2.0f, engine::core::CFrame(engine::core::Vector3{4, 0, 0})}}}};
		return clip;
	}
}

TEST_CASE("animation clips round trip", "[assets][animation]") {
	const engine::assets::AnimationData source = Clip();
	engine::core::ByteWriter writer;
	REQUIRE(engine::assets::Animation::Write(writer, source));

	engine::assets::AnimationData read;
	engine::core::ByteReader reader(writer.Bytes());
	REQUIRE(engine::assets::Animation::Read(reader, read));
	REQUIRE(read.Channels.size() == 1);
	CHECK(read.Duration == 2.0f);
	CHECK(read.Channels[0].Joint == 1);
	CHECK(read.Channels[0].Keys[1].Transform.Position.X == 4.0f);
}

TEST_CASE("animation clips reject hostile counts and unordered keys", "[assets][animation]") {
	auto clip = Clip();
	clip.Channels[0].Keys[1].Time = 0.0f;
	CHECK_FALSE(clip.IsValid());

	engine::core::ByteWriter writer;
	writer.WriteUInt32(engine::assets::Animation::MAGIC);
	writer.WriteUInt16(engine::assets::Animation::VERSION);
	writer.WriteFloat(1.0f);
	writer.WriteUInt32(engine::assets::Animation::MAXIMUM_CHANNELS + 1);
	engine::assets::AnimationData read;
	engine::core::ByteReader reader(writer.Bytes());
	CHECK_FALSE(engine::assets::Animation::Read(reader, read));
}

TEST_CASE("animation clips carry markers and curves, and version 1 still loads", "[assets][animation]") {
	auto clip = Clip();
	clip.Markers = {{"Footstep", 0.5f}, {"Footstep", 1.5f}, {"Land", 1.5f}};
	clip.Curves = {{"Plant", {{0.0f, 0.0f}, {2.0f, 1.0f}}}};
	engine::core::ByteWriter writer;
	REQUIRE(engine::assets::Animation::Write(writer, clip));

	engine::assets::AnimationData read;
	engine::core::ByteReader reader(writer.Bytes());
	REQUIRE(engine::assets::Animation::ReadChecked(reader, read) == engine::assets::AnimationReadError::None);
	CHECK(reader.AtEnd());
	REQUIRE(read.Markers.size() == 3);
	CHECK(read.Markers[2].Name == "Land");
	CHECK(read.Markers[2].Time == 1.5f);
	REQUIRE(read.Curves.size() == 1);
	CHECK(read.Curves[0].Keys[1].Value == 1.0f);

	// A version 1 payload is the channels alone.
	engine::core::ByteWriter old;
	old.WriteUInt32(engine::assets::Animation::MAGIC);
	old.WriteUInt16(1);
	old.WriteFloat(2.0f);
	old.WriteUInt32(1);
	old.WriteUInt16(1);
	old.WriteUInt32(1);
	old.WriteFloat(0.0f);
	for (const float value : {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f}) {
		old.WriteFloat(value);
	}
	engine::assets::AnimationData legacy;
	engine::core::ByteReader oldReader(old.Bytes());
	REQUIRE(engine::assets::Animation::Read(oldReader, legacy));
	CHECK(oldReader.AtEnd());
	CHECK(legacy.Markers.empty());
	CHECK(legacy.Channels.size() == 1);

	// A marker past the end fails by name and leaves the output alone.
	clip.Markers.back().Time = 3.0f;
	CHECK_FALSE(clip.IsValid());
	engine::core::ByteWriter bad;
	clip.Markers.back().Time = 1.5f;
	REQUIRE(engine::assets::Animation::Write(bad, clip));
	std::vector<std::byte> bytes(bad.Bytes().begin(), bad.Bytes().end());
	bytes.resize(bytes.size() - 6);
	engine::core::ByteReader truncated(bytes);
	CHECK(
		engine::assets::Animation::ReadChecked(truncated, legacy) ==
		engine::assets::AnimationReadError::Truncated
	);
	CHECK(legacy.Markers.empty());
}
