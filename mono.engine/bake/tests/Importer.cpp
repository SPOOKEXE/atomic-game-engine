// The registry: which row a file belongs to, and a row somebody else adds.

#include "Sweep.hpp"

#include <engine/bake/Importer.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.bake.importer")
TEST_DEPENDS("engine.bake.blend")
TEST_DEPENDS("engine.bake.fbx")
TEST_DEPENDS("engine.bake.psd")

using engine::assets::ContentForm;
using engine::bake::ImportedModel;
using engine::bake::Importer;
using engine::bake::ImporterRegistry;
using engine::bake::ImportNote;

namespace {
	std::span<const std::byte> BytesOf(std::string_view text) {
		return std::as_bytes(std::span(text.data(), text.size()));
	}

	std::string NameFor(const ImporterRegistry &registry, std::string_view name, std::string_view bytes) {
		const Importer *row = registry.For(name, BytesOf(bytes));
		return row == nullptr ? "none" : row->Name;
	}
}

TEST_CASE("each built-in format is found by its bytes and by its name", "[bake][importer]") {
	const ImporterRegistry &registry = ImporterRegistry::BuiltIn();
	struct Case {
		const char *Name;
		std::string_view Bytes;
		const char *Importer;
	};
	using namespace std::string_view_literals;
	const Case cases[] = {
		{"a.glb", "glTF\2\0\0\0"sv, "gltf"},
		{"a.gltf", " \n{\"asset\":{}}", "gltf"},
		{"a.obj", "# made by hand", "obj"},
		{"a.pmx", "PMX \0"sv, "pmx"},
		{"a.fbx", "Kaydara FBX Binary  \0"sv, "fbx"},
		{"a.fbx", "; FBX 7.4.0 project file", "fbx"},
		{"a.blend", "BLENDER-v279", "blend"},
		// Compressed, so only the name says what is inside.
		{"a.blend", "\x28\xB5\x2F\xFD", "blend"},
		{"a.mesh", "version 2.00\n", "roblox-mesh"},
		{"a.png", "\x89PNG\r\n\x1a\n", "png"},
		{"a.jpeg", "\xFF\xD8\xFF\xE0", "jpeg"},
		{"a.bmp", "BM", "bmp"},
		{"a.gif", "GIF89a", "gif"},
		{"a.psb", "8BPS\0\2"sv, "psd"},
		{"a.svg", "<svg/>", "svg"},
		{"a.rbxl", "<roblox!", "roblox"},
		{"a.rbxmx", "<roblox version=\"4\">", "roblox-xml"},
		// Bytes are evidence and a name is a claim.
		{"a.svg", "\x89PNG\r\n\x1a\n", "png"},
		{"photo.jpg", "\x89PNG\r\n\x1a\n", "png"},
		{"no-extension", "PMX ", "pmx"},
		{"v1.obj/rock", "stone", "none"},
		{"sound.wav", "RIFF", "none"},
	};
	for (const Case &each : cases) {
		INFO(each.Name);
		CHECK(NameFor(registry, each.Name, each.Bytes) == each.Importer);
	}

	// A form the content table calls a source of geometry or pictures and that
	// this module can read has its row, and the row says the same form.
	for (const Importer &row : registry.Rows())
		for (const std::string &extension : row.Extensions) {
			INFO(row.Name << " ." << extension);
			CHECK(registry.ForName("x." + extension) == &row);
			if (row.Form == ContentForm::Unknown) continue;
			const ContentForm form = engine::assets::FormOfName("x." + extension);
			CHECK(engine::assets::KindOfForm(form) == engine::assets::KindOfForm(row.Form));
		}
}

TEST_CASE("an importer somebody adds is used, and a broken row is refused", "[bake][importer]") {
	ImporterRegistry registry = ImporterRegistry::BuiltIn();
	Importer point;
	point.Name = "point";
	point.Extensions = {"pt", "obj"};
	point.Model = [](std::span<const std::byte> bytes, ImportedModel &out, ImportNote &failure) {
		if (bytes.empty()) {
			failure.Reason = "empty";
			return false;
		}
		out.Mesh.Vertices.resize(3);
		out.Mesh.Indices = {0, 1, 2};
		return true;
	};
	REQUIRE(registry.Add(point));
	// It wins the extension it shares, and the shared table is untouched.
	CHECK(registry.ForName("a.pt")->Name == "point");
	CHECK(registry.ForName("a.obj")->Name == "point");
	CHECK(ImporterRegistry::BuiltIn().ForName("a.pt") == nullptr);
	CHECK(ImporterRegistry::BuiltIn().ForName("a.obj")->Name == "obj");
	ImportedModel model;
	ImportNote failure;
	REQUIRE(registry.For("a.pt", BytesOf("x"))->Model(BytesOf("x"), model, failure));
	CHECK(model.Mesh.Vertices.size() == 3);

	CHECK_FALSE(registry.Add(point));
	Importer twice = point;
	twice.Name = "twice";
	twice.Image = [](std::span<const std::byte>, engine::assets::TextureData &, ImportNote &) {
		return false;
	};
	CHECK_FALSE(registry.Add(twice));
	Importer unreachable = point;
	unreachable.Name = "unreachable";
	unreachable.Extensions.clear();
	CHECK_FALSE(registry.Add(unreachable));
	Importer empty;
	empty.Name = "empty";
	empty.Extensions = {"e"};
	CHECK_FALSE(registry.Add(empty));
}

TEST_CASE("every built-in reader refuses noise under its own signature", "[bake][importer]") {
	for (const Importer &row : ImporterRegistry::BuiltIn().Rows()) {
		INFO(row.Name);
		for (const std::string_view bytes :
			 {std::string_view(), std::string_view("{"), std::string_view("noise")}) {
			ImportNote failure;
			bool read = false;
			if (row.Model) {
				ImportedModel out;
				read = row.Model(BytesOf(bytes), out, failure);
			} else if (row.Image) {
				engine::assets::TextureData out;
				read = row.Image(BytesOf(bytes), out, failure);
			} else if (row.Drawing) {
				engine::assets::TextureData out;
				read = row.Drawing(BytesOf(bytes), 8, 8, out, failure);
			} else {
				engine::bake::RobloxModel out;
				read = row.Scene(BytesOf(bytes), out, failure);
			}
			CHECK_FALSE(read);
			CHECK_FALSE(failure.Reason.empty());
		}
	}
}
