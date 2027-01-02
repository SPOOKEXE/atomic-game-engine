#include "resources/TextureBand.hpp"
#include "resources/TextureFormatSupport.hpp"

#include <engine/assets/Texture.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Float16.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/imagegraph/Channels.hpp>
#include <engine/imagegraph/Reference.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/compute/ImageGraphMeshes.hpp>
#include <engine/render/resources/TextureTable.hpp>
#include <engine/scene/editable/EditableMesh.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstring>

namespace engine::render {
	namespace {
		const scene::EditableMesh *FindMesh(const ecs::Store &store, std::string_view reference) {
			if (!imagegraph::IsEditableMeshReference(reference)) return nullptr;
			reference.remove_prefix(std::string_view("editable-mesh://").size());
			uint64_t id = 0;
			std::from_chars(reference.data(), reference.data() + reference.size(), id);
			return store.Get<scene::EditableMesh>(ecs::Entity(id));
		}
		uint64_t FoldMeshWord(uint64_t signature, uint64_t word) {
			return (signature ^ word) * 1099511628211ull;
		}
		std::string Hex(uint64_t value) {
			constexpr char DIGITS[] = "0123456789abcdef";
			std::string text(16, '0');
			for (size_t index = 0; index < 16; ++index)
				text[15 - index] = DIGITS[(value >> (index * 4)) & 15];
			return text;
		}
		// Byte graphs upload linear RGBA8 and wide graphs RGBA16F. A half float steps by 1/2048
		// just under one, too coarse for a position a projection reads, so those keep 32 bits.
		assets::TextureFormat TileFormat(const imagegraph::Operation &node, bool wide) {
			if (!wide) return assets::TextureFormat::RGBA8_LINEAR;
			const auto *map = std::get_if<imagegraph::MeshMap>(&node);
			return map != nullptr && map->Map == imagegraph::MeshMapKind::Position
					   ? assets::TextureFormat::RGBA32_FLOAT
					   : assets::TextureFormat::RGBA16_FLOAT;
		}
		assets::TextureData TilePixels(
			uint32_t width, uint32_t height, const std::vector<float> &rgba, assets::TextureFormat format
		) {
			assets::TextureData texture;
			texture.Width = width;
			texture.Height = height;
			texture.Format = format;
			texture.Pixels.resize(rgba.size() * assets::BytesPerPixel(format) / 4);
			if (format == assets::TextureFormat::RGBA32_FLOAT) {
				std::memcpy(texture.Pixels.data(), rgba.data(), texture.Pixels.size());
				return texture;
			}
			const bool wide = format == assets::TextureFormat::RGBA16_FLOAT;
			for (size_t index = 0; index < rgba.size(); ++index) {
				if (wide) {
					const uint16_t half = core::EncodeFloat16(rgba[index]);
					std::memcpy(&texture.Pixels[index * 2], &half, 2);
				} else
					texture.Pixels[index] =
						std::byte(static_cast<uint8_t>(std::lround(rgba[index] * 255.0f)));
			}
			return texture;
		}
	}

	bool
	CopyMeshAttribute(const scene::EditableMesh &mesh, uint32_t channel, imagegraph::MeshAttributeData &out) {
		if (channel >= scene::EDITABLE_ATTRIBUTE_CHANNELS) return false;
		imagegraph::MeshAttributeData data;
		data.UVs.reserve(mesh.UVs.size());
		for (const auto &uv : mesh.UVs)
			data.UVs.push_back({uv.X, uv.Y});
		data.Positions.reserve(mesh.Positions.size());
		for (const auto &position : mesh.Positions)
			data.Positions.push_back({position.X, position.Y, position.Z});
		data.Normals.reserve(mesh.Normals.size());
		for (const auto &normal : mesh.Normals)
			data.Normals.push_back({normal.X, normal.Y, normal.Z});
		data.Values.assign(mesh.Attributes[channel].begin(), mesh.Attributes[channel].end());
		data.Indices = mesh.Indices;
		out = std::move(data);
		return true;
	}

	imagegraph::MeshResolver EditableMeshResolver(const ecs::Store &store) {
		return [&store](
				   const imagegraph::MeshAttribute &node,
				   imagegraph::MeshAttributeData &out,
				   std::string &failure
			   ) {
			const auto *mesh = FindMesh(store, node.Mesh);
			if (mesh == nullptr) {
				failure = "mesh attribute names no editable mesh in this world";
				return false;
			}
			if (!CopyMeshAttribute(*mesh, node.Attribute, out)) {
				failure = "mesh attribute channel is out of range";
				return false;
			}
			return true;
		};
	}

	bool HasMeshAttributes(const imagegraph::Document &document) {
		return std::any_of(document.Nodes.begin(), document.Nodes.end(), [](const imagegraph::Node &node) {
			return imagegraph::MeshReference(node.Value) != nullptr;
		});
	}

	namespace {
		// Identifies a tile across edits of its mesh: node properties and mesh entity.
		uint64_t SlotKey(const imagegraph::Operation &node, core::Name owner, bool wide) {
			const uint64_t key = FoldMeshWord(imagegraph::Fingerprint(node), owner.Id());
			return FoldMeshWord(
				FoldMeshWord(key, std::hash<std::string>{}(*imagegraph::MeshReference(node))), wide
			);
		}
		// Identifies a tile's pixels: its slot and the mesh revision.
		core::Name TileName(
			const imagegraph::Operation &node, const scene::EditableMesh &mesh, core::Name owner, bool wide
		) {
			return core::Name(
				"imagegraph-mesh-attribute/" + Hex(FoldMeshWord(SlotKey(node, owner, wide), mesh.Revision))
			);
		}
		uint64_t UploadKey(core::Name owner, core::Name tile) {
			return (uint64_t(owner.Id()) << 32) | tile.Id();
		}
	}

	bool ImageGraphMeshUploader::Lower(
		const ecs::Store &store,
		core::Name owner,
		imagegraph::Document &resolved,
		std::vector<ImageGraphSourceBinding> &bindings,
		imagegraph::Diagnostic &diagnostic
	) {
		ENGINE_PROFILE_CAT("imagegraph mesh attribute lowering", core::ProfileCategory::Images);
		ENGINE_DELTA("render.imagegraph.meshes.lower");
		const bool wide = resolved.Storage == imagegraph::Precision::Wide;
		// Names are content keys, so forgetting old ones costs a re-lower at worst.
		if (Named.size() > 4096) {
			Named.clear();
			++Forgotten;
		}
		for (auto &node : resolved.Nodes) {
			const auto *reference = imagegraph::MeshReference(node.Value);
			if (reference == nullptr) continue;
			const auto *mesh = FindMesh(store, *reference);
			if (mesh == nullptr) {
				diagnostic = {node.Id, "mesh attribute names no editable mesh in this world"};
				return false;
			}
			const auto request = imagegraph::MeshRequestFor(node.Value);
			const uint32_t channel = request.Attribute;
			const bool valued = imagegraph::MeshReadsValues(node.Value);
			if (valued &&
				(channel >= scene::EDITABLE_ATTRIBUTE_CHANNELS || mesh->Attributes[channel].empty())) {
				diagnostic = {node.Id, "editable mesh has no values in the selected attribute channel"};
				return false;
			}
			const core::Name tile = TileName(node.Value, *mesh, owner, wide);
			Named.insert_or_assign(UploadKey(owner, tile), Tile{node.Value, wide});
			const std::string path(tile.Text());
			const core::ChannelLayout layout = imagegraph::MeshTileLayout(node.Value);
			if (std::none_of(bindings.begin(), bindings.end(), [&](const auto &binding) {
					return binding.Path == path;
				}))
				bindings.push_back(
					{.Path = path,
					 .Texture = tile,
					 .Owner = owner,
					 .Interpretation = imagegraph::SourceInterpretation::Data,
					 .ContentAddressed = true,
					 .Width = request.Width,
					 .Height = request.Height,
					 .Format = TileFormat(node.Value, wide),
					 .Layout = layout}
				);
			node.Value = imagegraph::Source{path, imagegraph::SourceInterpretation::Data};
		}
		diagnostic = {};
		return true;
	}

	uint64_t ImageGraphMeshUploader::LoweringSignature(
		const ecs::Store &store, std::span<const std::string> meshes
	) const {
		uint64_t signature = FoldMeshWord(0xcbf29ce484222325ull, Forgotten);
		for (const auto &reference : meshes) {
			const auto *mesh = FindMesh(store, reference);
			signature = FoldMeshWord(signature, std::hash<std::string>{}(reference));
			signature = FoldMeshWord(signature, mesh == nullptr ? 0 : uint64_t(mesh->Revision) + 1);
		}
		return signature;
	}

	bool ImageGraphMeshUploader::Advance(Renderer &renderer, imagegraph::Diagnostic &diagnostic) {
		diagnostic = {};
		auto &job = *Uploading;
		if (!job.Result.Diagnostic.Message.empty()) {
			diagnostic = std::move(job.Result.Diagnostic);
			Uploading.reset();
			return false;
		}
		// A tile its world dropped leaves a stale row behind.
		std::erase_if(Uploads, [&](const Upload &upload) {
			return upload.Owner == job.Owner && upload.Texture == job.Texture;
		});
		const auto &texture = job.Result.Texture;
		const size_t bytes = size_t(texture.Width) * texture.Height *
							 detail::TextureStorageFor(texture.Format, job.Result.Layout)->BytesPerPixel;
		size_t resident = bytes;
		for (const auto &upload : Uploads)
			resident += upload.Bytes;
		while (resident > BUDGET && !Uploads.empty()) {
			resident -= Uploads.front().Bytes;
			renderer.DropTexture(Uploads.front().Texture, Uploads.front().Owner);
			Uploads.erase(Uploads.begin());
		}
		const auto status =
			AddTextureBand(renderer, job.Texture, texture, BAND_BYTES, job.Owner, job.Result.Layout);
		if (status == TextureBandStatus::Partial) return true;
		const bool added = status == TextureBandStatus::Added;
		if (added) {
			// A mesh never returns to an earlier revision, so the tiles of those are done.
			std::erase_if(Uploads, [&](const Upload &upload) {
				if (upload.Slot != job.Slot) return false;
				renderer.DropTexture(upload.Texture, upload.Owner);
				return true;
			});
			Uploads.push_back({job.Owner, job.Texture, bytes, job.Slot});
		} else if (renderer.TextureHandle(job.Texture, job.Owner) == nullptr)
			diagnostic = {std::string(job.Texture.Text()), "mesh attribute tile upload refused"};
		(void)Work.Start("render.mesh-tile.free", [pixels = std::move(job.Result)] {});
		Uploading.reset();
		return diagnostic.Message.empty();
	}

	bool ImageGraphMeshUploader::Provide(
		const ecs::Store &store,
		Renderer &renderer,
		core::Name owner,
		core::Name tile,
		imagegraph::Diagnostic &diagnostic
	) {
		ENGINE_PROFILE_CAT("imagegraph mesh tile", core::ProfileCategory::Images);
		Work.Poll();
		if (renderer.TextureHandle(tile, owner) != nullptr) return true;
		diagnostic = {};
		// Whoever asked for it, so graphs taking turns never discard each other's work.
		if (Uploading) return Advance(renderer, diagnostic);
		if (Running) {
			if (!Running->Result.Ready()) return true;
			Uploading.emplace(
				Finished{Running->Owner, Running->Texture, Running->Slot, Running->Result.Take()}
			);
			Running.reset();
			return Advance(renderer, diagnostic);
		}
		const auto named = Named.find(UploadKey(owner, tile));
		// The mesh was edited since this graph was lowered; its next lowering renames it.
		if (named == Named.end()) return true;
		const Tile tileNode = named->second;
		const auto *mesh = FindMesh(store, *imagegraph::MeshReference(tileNode.Node));
		if (mesh == nullptr || TileName(tileNode.Node, *mesh, owner, tileNode.Wide) != tile) return true;
		const auto request = imagegraph::MeshRequestFor(tileNode.Node);
		imagegraph::MeshAttributeData data;
		if (!CopyMeshAttribute(*mesh, request.Attribute, data)) {
			diagnostic = {std::string(tile.Text()), "mesh attribute channel is out of range"};
			return false;
		}
		const uint64_t slot = SlotKey(tileNode.Node, owner, tileNode.Wide);
		auto rasterise = [tileNode, request, data = std::move(data)] {
			RasterResult result;
			result.Layout = imagegraph::MeshTileLayout(tileNode.Node);
			try {
				std::vector<float> rgba;
				if (imagegraph::RasteriseMesh(tileNode.Node, data, rgba, result.Diagnostic))
					result.Texture = TilePixels(
						request.Width, request.Height, rgba, TileFormat(tileNode.Node, tileNode.Wide)
					);
			} catch (const std::bad_alloc &) {
				result.Diagnostic = {{}, "mesh attribute raster allocation refused"};
			}
			return result;
		};
		if (size_t(request.Width) * request.Height <= INLINE_PIXELS) {
			Uploading.emplace(Finished{owner, tile, slot, rasterise()});
			return Advance(renderer, diagnostic);
		}
		Running.emplace(
			Raster{owner, tile, slot, Work.Start("render.mesh-tile.raster", std::move(rasterise))}
		);
		diagnostic = {};
		return true;
	}

	void ImageGraphMeshUploader::Forget(Renderer &renderer, core::Name owner) {
		std::erase_if(Uploads, [&](const Upload &upload) {
			if (upload.Owner != owner) return false;
			renderer.DropTexture(upload.Texture, upload.Owner);
			return true;
		});
	}
}
