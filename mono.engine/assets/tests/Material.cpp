#include <engine/assets/Material.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <string>

TEST_SUITE_ID("engine.assets.material")

using engine::assets::Material;
using engine::assets::MaterialData;
using engine::core::ByteReader;
using engine::core::ByteWriter;

namespace {
	MaterialData RoundTrip(const MaterialData &input, bool &wrote, bool &read) {
		ByteWriter writer;
		wrote = Material::Write(writer, input);

		MaterialData out;
		ByteReader reader(writer.Bytes());
		read = Material::Read(reader, out);
		return out;
	}
}

TEST_CASE("every material field round-trips, maps, channels, factors and shader values", "[assets]") {
	// A material round-trips its colour map.
	{
		MaterialData input;
		input.ColourMap = "materials/ambientcg/Bricks075A_Color.atex";

		bool wrote = false;
		bool read = false;
		const MaterialData out = RoundTrip(input, wrote, read);

		CHECK(wrote);
		CHECK(read);
		CHECK(out.ColourMap == input.ColourMap);
	}

	// A material with no colour map is a material.
	{
		// The null case is representable on purpose: a material somebody authored
		// and has not textured yet is a different fact from no material at all, and
		// refusing this would collapse the two. See `MaterialData::ColourMap`.
		bool wrote = false;
		bool read = false;
		const MaterialData out = RoundTrip(MaterialData{}, wrote, read);

		CHECK(wrote);
		CHECK(read);
		CHECK(out.ColourMap.empty());
	}

	// A material round-trips the version 2 PBR maps.
	{
		// The four `ROADMAP.md` v0.10 published and nothing could name until the
		// G-buffer existed to sample them.
		MaterialData written;
		written.ColourMap = "materials/bricks_colour.atex";
		written.NormalMap = "materials/bricks_normal.atex";
		written.RoughnessMap = "materials/bricks_roughness.atex";
		written.OcclusionMap = "materials/bricks_occlusion.atex";
		written.HeightMap = "materials/bricks_height.atex";

		ByteWriter writer;
		REQUIRE(Material::Write(writer, written));

		ByteReader reader(writer.Bytes());
		MaterialData read;
		REQUIRE(Material::Read(reader, read));

		CHECK(read.ColourMap == written.ColourMap);
		CHECK(read.NormalMap == written.NormalMap);
		CHECK(read.RoughnessMap == written.RoughnessMap);
		CHECK(read.OcclusionMap == written.OcclusionMap);
		CHECK(read.HeightMap == written.HeightMap);
	}

	// A material round-trips its emissive map.
	{
		// The sixth name, and the one with no CC0 source behind it - see
		// `MaterialData::EmissiveMap` for why it is authored rather than fetched.
		MaterialData written;
		written.ColourMap = "signs/neon_colour.atex";
		written.EmissiveMap = "signs/neon_emissive.atex";

		ByteWriter writer;
		REQUIRE(Material::Write(writer, written));

		ByteReader reader(writer.Bytes());
		MaterialData read;
		REQUIRE(Material::Read(reader, read));

		CHECK(read.ColourMap == written.ColourMap);
		CHECK(read.EmissiveMap == written.EmissiveMap);
	}

	// A material round-trips its metalness map.
	{
		MaterialData written;
		written.ColourMap = "metal/colour.atex";
		written.MetalnessMap = "metal/metalness.atex";

		ByteWriter writer;
		REQUIRE(Material::Write(writer, written));

		ByteReader reader(writer.Bytes());
		MaterialData read;
		REQUIRE(Material::Read(reader, read));
		CHECK(read.MetalnessMap == written.MetalnessMap);
	}

	// A material round-trips selected packed PBR channels.
	{
		MaterialData written;
		written.PackedPbrMap = "metal/ormh.atex";
		written.OcclusionChannel = 0;
		written.RoughnessChannel = 1;
		written.MetalnessChannel = 2;

		ByteWriter writer;
		REQUIRE(Material::Write(writer, written));
		ByteReader reader(writer.Bytes());
		MaterialData read;
		REQUIRE(Material::Read(reader, read));
		CHECK(read.PackedPbrMap == written.PackedPbrMap);
		CHECK(read.OcclusionChannel == 0);
		CHECK(read.RoughnessChannel == 1);
		CHECK(read.MetalnessChannel == 2);
		CHECK(read.HeightChannel == 255);
	}

	// A material round-trips bounded scalar PBR factors.
	{
		MaterialData written;
		written.SpecularFactor = 0.35f;
		written.TransmissionFactor = 0.2f;
		written.IndexOfRefraction = 2.4f;
		written.Thickness = 1.25f;
		ByteWriter writer;
		REQUIRE(Material::Write(writer, written));
		ByteReader reader(writer.Bytes());
		MaterialData read;
		REQUIRE(Material::Read(reader, read));
		CHECK(read.SpecularFactor == written.SpecularFactor);
		CHECK(read.TransmissionFactor == written.TransmissionFactor);
		CHECK(read.IndexOfRefraction == written.IndexOfRefraction);
		CHECK(read.Thickness == written.Thickness);

		for (const float invalid : {-0.1f, 1.1f, std::numeric_limits<float>::infinity()}) {
			written.SpecularFactor = invalid;
			ByteWriter rejected;
			CHECK_FALSE(Material::Write(rejected, written));
			CHECK(rejected.Bytes().empty());
		}
	}

	// A material round-trips what it scatters, and one written before it did scatters nothing.
	{
		MaterialData written;
		written.ScatterMap = "beach/scatter.atex";
		written.Scattering = 0.25f;
		written.Sparkle = 0.75f;
		written.SparkleGrains = 900.0f;
		ByteWriter writer;
		REQUIRE(Material::Write(writer, written));
		MaterialData read;
		ByteReader reader(writer.Bytes());
		REQUIRE(Material::Read(reader, read));
		CHECK(read.ScatterMap == written.ScatterMap);
		CHECK(read.Scattering == written.Scattering);
		CHECK(read.Sparkle == written.Sparkle);
		CHECK(read.SparkleGrains == written.SparkleGrains);

		// Version 8 ends where these begin: an empty name's length and three numbers.
		ByteWriter plain;
		REQUIRE(Material::Write(plain, MaterialData{}));
		std::vector<std::byte> older(plain.Bytes().begin(), plain.Bytes().end());
		ByteWriter empty;
		empty.WriteString("");
		older.resize(older.size() - empty.Bytes().size() - 3 * sizeof(float));
		older[4] = std::byte{8};
		ByteReader old(older);
		REQUIRE(Material::Read(old, read));
		CHECK(old.Remaining() == 0);
		CHECK(read.ScatterMap.empty());
		CHECK(read.Scattering == 0.0f);
		CHECK(read.Sparkle == 0.0f);
		CHECK(read.SparkleGrains == 512.0f);

		for (float MaterialData::*const field :
			 {&MaterialData::Scattering, &MaterialData::Sparkle, &MaterialData::SparkleGrains})
			for (const float invalid : {-0.1f, 1.0e5f, std::numeric_limits<float>::quiet_NaN()}) {
				MaterialData refused = written;
				refused.*field = invalid;
				ByteWriter rejected;
				CHECK_FALSE(Material::Write(rejected, refused));
			}
	}

	// A material round-trips its shader and the values it reads.
	{
		MaterialData written;
		written.Shader = "skin";
		written.Texture0 = "skin/detail.atex";
		written.Texture1 = "udim:1001=a;1002=b";
		written.Parameters[0] = 0.5f;
		written.Parameters[15] = -2.0f;
		written.ParameterMask = 0x8001;
		bool wrote = false, read = false;
		const MaterialData out = RoundTrip(written, wrote, read);
		REQUIRE(wrote);
		REQUIRE(read);
		CHECK(out.Shader == written.Shader);
		CHECK(out.Texture0 == written.Texture0);
		CHECK(out.Texture1 == written.Texture1);
		CHECK(out.Parameters[0] == 0.5f);
		CHECK(out.Parameters[15] == -2.0f);
		CHECK(out.ParameterMask == 0x8001);
	}
}

TEST_CASE("anything that is not a material is refused", "[assets]") {
	SECTION("wrong magic") {
		ByteWriter writer;
		writer.WriteUInt32(0x31585441); // Texture's, which is the near miss that matters
		writer.WriteUInt16(1);
		writer.WriteString("x.atex");

		MaterialData out;
		ByteReader reader(writer.Bytes());
		CHECK_FALSE(Material::Read(reader, out));
	}

	SECTION("a version this build does not know") {
		ByteWriter writer;
		writer.WriteUInt32(Material::MAGIC);
		writer.WriteUInt16(Material::VERSION + 1);
		writer.WriteString("x.atex");

		MaterialData out;
		ByteReader reader(writer.Bytes());
		CHECK_FALSE(Material::Read(reader, out));
	}

	SECTION("version zero") {
		ByteWriter writer;
		writer.WriteUInt32(Material::MAGIC);
		writer.WriteUInt16(0);
		writer.WriteString("x.atex");

		MaterialData out;
		ByteReader reader(writer.Bytes());
		CHECK_FALSE(Material::Read(reader, out));
	}

	SECTION("truncated before the name") {
		// **The case `Failed()` exists for.** A truncated file reads back the
		// same empty view an untextured material does, so a reader checking only
		// emptiness would accept this and draw the default with nothing said.
		ByteWriter writer;
		writer.WriteUInt32(Material::MAGIC);
		writer.WriteUInt16(Material::VERSION);

		MaterialData out;
		out.ColourMap = "kept.atex";
		ByteReader reader(writer.Bytes());
		CHECK_FALSE(Material::Read(reader, out));

		// Left alone on refusal, so a caller reusing one across a run of files
		// cannot act on a mixture of the last good material and a bad one.
		CHECK(out.ColourMap == "kept.atex");
	}
}

TEST_CASE("an over-long map name or a truncated material is refused", "[assets]") {
	// A name past the ceiling is refused rather than written.
	{
		// The bound is on both ends: a writer that emitted one would produce a file
		// its own reader refuses, which is a corrupt buffer produced by the writer.
		MaterialData input;
		input.ColourMap = std::string(Material::MAXIMUM_NAME + 1, 'a');

		ByteWriter writer;
		CHECK_FALSE(Material::Write(writer, input));
		CHECK(writer.Bytes().empty());
	}

	// Every material map obeys the name ceiling.
	{
		MaterialData input;
		input.EmissiveMap = std::string(Material::MAXIMUM_NAME + 1, 'e');
		ByteWriter writer;
		CHECK_FALSE(Material::Write(writer, input));
		CHECK(writer.Bytes().empty());

		input.EmissiveMap.clear();
		input.MetalnessMap = std::string(Material::MAXIMUM_NAME + 1, 'm');
		CHECK_FALSE(Material::Write(writer, input));
		CHECK(writer.Bytes().empty());
	}

	// A material truncated after its colour map is refused.
	{
		// **What the always-written maps buy.** A version 2 file that stops after
		// the colour map is a truncation, and it has to fail as one rather than read
		// back as a material whose other four names happen to be empty.
		ByteWriter writer;
		writer.WriteUInt32(Material::MAGIC);
		writer.WriteUInt16(Material::VERSION);
		writer.WriteString("materials/bricks_colour.atex");

		ByteReader reader(writer.Bytes());
		MaterialData read;
		CHECK_FALSE(Material::Read(reader, read));
	}
}

TEST_CASE("an older material version reads with the maps it lacked left empty", "[assets]") {
	// A version 1 material is one with four empty maps.
	{
		// **The older format is not a special case to translate.** A version 1 file
		// is a colour map and nothing else, which is exactly this material with four
		// absent names - so it is read by not reading them. See `Material::VERSION`.
		//
		// Hand-built rather than produced by an older writer, because there is no
		// older writer to run: the point is that bytes already on disk still load.
		ByteWriter writer;
		writer.WriteUInt32(Material::MAGIC);
		writer.WriteUInt16(1);
		writer.WriteString("materials/old_colour.atex");

		ByteReader reader(writer.Bytes());
		MaterialData read;

		// Seeded with rubbish, so "left empty" is a thing this can observe rather
		// than the default it started at.
		read.NormalMap = "not overwritten";

		REQUIRE(Material::Read(reader, read));
		CHECK(read.ColourMap == "materials/old_colour.atex");
		CHECK(read.NormalMap.empty());
		CHECK(read.RoughnessMap.empty());
		CHECK(read.OcclusionMap.empty());
		CHECK(read.HeightMap.empty());
	}

	// A version 2 material is one with no emissive map.
	{
		// **Each version adds fields and never reorders them**, so reading an older
		// file is reading fewer strings rather than a different layout. Version 2 is
		// five names; this checks the sixth is absent rather than misread from
		// whatever followed.
		ByteWriter writer;
		writer.WriteUInt32(Material::MAGIC);
		writer.WriteUInt16(2);
		writer.WriteString("materials/bricks_colour.atex");
		writer.WriteString("materials/bricks_normal.atex");
		writer.WriteString("materials/bricks_roughness.atex");
		writer.WriteString("materials/bricks_occlusion.atex");
		writer.WriteString("materials/bricks_height.atex");

		ByteReader reader(writer.Bytes());
		MaterialData read;
		read.EmissiveMap = "not overwritten";

		REQUIRE(Material::Read(reader, read));
		CHECK(read.NormalMap == "materials/bricks_normal.atex");
		CHECK(read.HeightMap == "materials/bricks_height.atex");
		CHECK(read.EmissiveMap.empty());
	}

	// A version 3 material is one with no metalness map.
	{
		ByteWriter writer;
		writer.WriteUInt32(Material::MAGIC);
		writer.WriteUInt16(3);
		writer.WriteString("materials/colour.atex");
		writer.WriteString("materials/normal.atex");
		writer.WriteString("materials/roughness.atex");
		writer.WriteString("materials/occlusion.atex");
		writer.WriteString("materials/height.atex");
		writer.WriteString("materials/emissive.atex");

		ByteReader reader(writer.Bytes());
		MaterialData read;
		read.MetalnessMap = "not overwritten";
		REQUIRE(Material::Read(reader, read));
		CHECK(read.EmissiveMap == "materials/emissive.atex");
		CHECK(read.MetalnessMap.empty());
	}
}
