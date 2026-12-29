#include "Decoders.hpp"
#include "Extension.hpp"
#include "Importers.hpp"

#include <engine/bake/Image.hpp>
#include <engine/bake/Importer.hpp>
#include <engine/bake/RobloxMesh.hpp>

#include <algorithm>
#include <utility>

namespace engine::bake {

	namespace {
		using assets::ContentForm;
		using Bytes = std::span<const std::byte>;

		bool StartsWith(Bytes bytes, std::string_view magic) {
			return bytes.size() >= magic.size() &&
				   std::equal(magic.begin(), magic.end(), bytes.begin(), [](char expected, std::byte held) {
					   return static_cast<std::byte>(expected) == held;
				   });
		}

		// The readers that know no node to blame report a plain reason.
		template <typename Out> auto Plain(bool (*read)(Bytes, Out &, std::string &)) {
			return [read](Bytes bytes, Out &out, ImportNote &failure) {
				std::string reason;
				if (read(bytes, out, reason)) return true;
				failure = {ImportSeverity::Error, {}, std::move(reason)};
				return false;
			};
		}

		auto Magic(std::string_view magic) {
			return [magic](Bytes bytes) { return StartsWith(bytes, magic); };
		}

		// A `.gltf` is JSON, and only the parse tells it from other JSON. The
		// parse says so when it is not.
		bool SniffGltf(Bytes bytes) {
			if (StartsWith(bytes, "glTF")) return true;
			for (const std::byte byte : bytes) {
				const char letter = static_cast<char>(byte);
				if (letter == ' ' || letter == '\t' || letter == '\r' || letter == '\n') continue;
				return letter == '{';
			}
			return false;
		}

		bool SniffFbx(Bytes bytes) {
			return StartsWith(bytes, "Kaydara FBX Binary") || StartsWith(bytes, "; FBX");
		}

		bool ReadRobloxMeshModel(Bytes bytes, ImportedModel &out, std::string &failure) {
			RobloxMesh mesh;
			if (!ReadRobloxMesh(bytes, mesh, failure)) return false;
			ImportedModel model;
			model.Mesh.Indices = std::move(mesh.Indices);
			model.Mesh.Vertices.resize(mesh.Positions.size());
			for (size_t at = 0; at < mesh.Positions.size(); at++) {
				assets::MeshVertex &vertex = model.Mesh.Vertices[at];
				const core::Vector3 &position = mesh.Positions[at];
				const core::Vector3 &normal = mesh.Normals[at];
				vertex.Position[0] = position.X;
				vertex.Position[1] = position.Y;
				vertex.Position[2] = position.Z;
				vertex.Normal[0] = normal.X;
				vertex.Normal[1] = normal.Y;
				vertex.Normal[2] = normal.Z;
				vertex.TexCoord[0] = mesh.UVs[at].X;
				vertex.TexCoord[1] = mesh.UVs[at].Y;
			}
			model.Mesh.ComputeBounds();
			if (!mesh.Bones.empty())
				model.Notes.push_back(
					{ImportSeverity::Warning,
					 {},
					 "its bones have no places of their own; import the model that holds the rig to keep "
					 "them"}
				);
			if (std::any_of(mesh.Colours.begin(), mesh.Colours.end(), [](const core::Color3 &colour) {
					return !(colour == core::Color3{1.0f, 1.0f, 1.0f});
				}))
				model.Notes.push_back(
					{ImportSeverity::Warning, {}, "its vertex colours are left out; a mesh asset holds none"}
				);
			out = std::move(model);
			return true;
		}

		ImporterRegistry MakeBuiltIn() {
			// Last in the table is asked last, and `Add` puts a row in front, so
			// the loosest signature is added first.
			std::vector<Importer> rows(14);
			size_t at = 0;
			const auto model = [&](std::string name,
								   std::vector<std::string> extensions,
								   ContentForm form,
								   auto sniff,
								   auto read) {
				Importer &row = rows[at++];
				row.Name = std::move(name);
				row.Extensions = std::move(extensions);
				row.Form = form;
				row.Sniff = sniff;
				row.Model = read;
			};
			const auto image = [&](std::string name,
								   std::vector<std::string> extensions,
								   ContentForm form,
								   auto sniff,
								   auto read) {
				Importer &row = rows[at++];
				row.Name = std::move(name);
				row.Extensions = std::move(extensions);
				row.Form = form;
				row.Sniff = sniff;
				row.Image = Plain<assets::TextureData>(read);
			};
			model("gltf", {"glb", "gltf"}, ContentForm::Gltf, SniffGltf, Plain<ImportedModel>(ReadGltf));
			// OBJ is text with no header, so nothing but its name finds it.
			model("obj", {"obj"}, ContentForm::Obj, nullptr, Plain<ImportedModel>(ReadObj));
			model("pmx", {"pmx"}, ContentForm::Pmx, Magic("PMX "), Plain<ImportedModel>(ReadPmx));
			model("fbx", {"fbx"}, ContentForm::Fbx, SniffFbx, ReadFbx);
			// A compressed `.blend` starts like any other compressed file.
			model("blend", {"blend"}, ContentForm::Blend, Magic("BLENDER"), ReadBlend);
			model(
				"roblox-mesh",
				{"mesh"},
				ContentForm::Mesh,
				Magic("version "),
				Plain<ImportedModel>(ReadRobloxMeshModel)
			);
			image("png", {"png"}, ContentForm::Png, Magic("\x89PNG\r\n\x1a\n"), ReadPng);
			image("jpeg", {"jpg", "jpeg"}, ContentForm::Jpeg, Magic("\xFF\xD8\xFF"), ReadJpeg);
			// Two letters, checked against the size the header states where the
			// file holds one.
			image("bmp", {"bmp"}, ContentForm::Bmp, Magic("BM"), ReadBmp);
			image("gif", {"gif"}, ContentForm::Gif, Magic("GIF8"), ReadGif);
			image("psd", {"psd", "psb"}, ContentForm::Psd, Magic("8BPS"), ReadPsd);

			// XML has no signature of its own, and a `<?xml` test would claim the
			// next XML format too.
			Importer &svg = rows[at++];
			svg.Name = "svg";
			svg.Extensions = {"svg"};
			svg.Form = ContentForm::Svg;
			svg.Drawing = [](Bytes bytes,
							 uint32_t width,
							 uint32_t height,
							 assets::TextureData &out,
							 ImportNote &failure) {
				std::string reason;
				if (RasterizeSvg(bytes, width, height, out, reason)) return true;
				failure = {ImportSeverity::Error, {}, std::move(reason)};
				return false;
			};

			const auto scene = [&](std::string name, std::vector<std::string> extensions, auto sniff) {
				Importer &row = rows[at++];
				row.Name = std::move(name);
				row.Extensions = std::move(extensions);
				row.Sniff = sniff;
				// One entry reads both encodings and tells them apart itself.
				row.Scene = Plain<RobloxModel>(+[](Bytes bytes, RobloxModel &out, std::string &failure) {
					return ReadRobloxFile(bytes, out, failure);
				});
			};
			scene("roblox", {"rbxm", "rbxl"}, Magic("<roblox!"));
			scene("roblox-xml", {"rbxmx", "rbxlx"}, Magic("<roblox "));

			ImporterRegistry registry;
			for (Importer &row : rows)
				(void)registry.Add(std::move(row));
			return registry;
		}
	}

	const ImporterRegistry &ImporterRegistry::BuiltIn() {
		static const ImporterRegistry registry = MakeBuiltIn();
		return registry;
	}

	bool ImporterRegistry::Add(Importer row) {
		const int readers =
			(row.Model ? 1 : 0) + (row.Image ? 1 : 0) + (row.Drawing ? 1 : 0) + (row.Scene ? 1 : 0);
		if (row.Name.empty() || readers != 1 || (row.Extensions.empty() && !row.Sniff) ||
			Named(row.Name) != nullptr)
			return false;
		Table.insert(Table.begin(), std::move(row));
		return true;
	}

	const Importer *ImporterRegistry::ForName(std::string_view name) const {
		const std::string extension = ExtensionOf(name);
		if (extension.empty()) return nullptr;
		for (const Importer &row : Table)
			if (std::find(row.Extensions.begin(), row.Extensions.end(), extension) != row.Extensions.end())
				return &row;
		return nullptr;
	}

	const Importer *ImporterRegistry::For(std::string_view name, std::span<const std::byte> bytes) const {
		const Importer *claimed = ForName(name);
		if (claimed != nullptr && claimed->Sniff && claimed->Sniff(bytes)) return claimed;
		for (const Importer &row : Table)
			if (row.Sniff && row.Sniff(bytes)) return &row;
		return claimed;
	}

	const Importer *ImporterRegistry::Named(std::string_view importer) const {
		for (const Importer &row : Table)
			if (row.Name == importer) return &row;
		return nullptr;
	}
}
