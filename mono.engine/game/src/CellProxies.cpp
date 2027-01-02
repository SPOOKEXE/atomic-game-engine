#include <engine/assets/Builtin.hpp>
#include <engine/assets/CellBundle.hpp>
#include <engine/assets/ProxyMesh.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/CellProxies.hpp>
#include <engine/game/Game.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <set>
#include <utility>

namespace engine::game {

	namespace {
		using core::Name;
		using core::Vector3;
		using ecs::Entity;
		using ecs::NULL_ENTITY;
		using ecs::Store;
		using world::CellCoordinate;

		constexpr std::string_view FOLDER = "CellProxies";
		constexpr std::string_view SOURCE_ATTRIBUTE = "ProxySource";
		// Moves when equal input would give another proxy.
		constexpr uint32_t PROXY_VERSION = 1;
		// The height in pixels and the field of view a proxy is made sharp for.
		constexpr float VIEW_PIXELS = 1'440.0f;
		constexpr float VIEW_SLOPE = 0.7f;
		// A part that covers fewer pixels than this where its proxy takes over is
		// left out of it.
		constexpr float SMALLEST_PIXELS = 1.5f;

		// One part that stands still and can be seen.
		struct Piece {
			core::CFrame Frame;
			Vector3 HalfExtent;
			Name Mesh;
			Name Texture;
			std::array<float, 3> Colour{};
			std::array<float, 3> Surface{};
			assets::ProxyAlpha Alpha = assets::ProxyAlpha::Overlay;
		};

		assets::ProxyAlpha AlphaOf(scene::AlphaMode mode) {
			switch (mode) {
			case scene::AlphaMode::Overlay:
				return assets::ProxyAlpha::Overlay;
			case scene::AlphaMode::Transparency:
				return assets::ProxyAlpha::Cutout;
			case scene::AlphaMode::TintMask:
				return assets::ProxyAlpha::TintMask;
			case scene::AlphaMode::Opaque:
				break;
			}
			return assets::ProxyAlpha::Ignored;
		}

		// What is in every streamed cell, in tree order. A part that moves by itself
		// is not in the picture of where it was.
		std::map<CellCoordinate, std::vector<Piece>> ReadPieces(const Store &store) {
			std::map<CellCoordinate, std::vector<Piece>> cells;
			scene::EachStreamedRoot(store, [&](Entity root) {
				const auto *member = store.Get<scene::CellMember>(root);
				if (member == nullptr || world::IsGroup(member->Home)) return;
				std::vector<Piece> *pieces = nullptr;
				const auto take = [&](Entity part) {
					const auto *visual = store.Get<scene::Visual>(part);
					const auto *transform = store.Get<scene::Transform>(part);
					const auto *bounds = store.Get<scene::Bounds>(part);
					if (visual == nullptr || transform == nullptr || bounds == nullptr) return;
					if (!visual->Visible || visual->Transparency >= 0.5f || store.Has<scene::Simulated>(part))
						return;
					Piece piece{
						transform->Frame, bounds->HalfExtent, visual->Mesh, {}, {}, {1.0f, 1.0f, 1.0f}
					};
					piece.Colour = {visual->Tint.R, visual->Tint.G, visual->Tint.B};
					if (const auto *look = store.Get<scene::SurfaceAppearance>(part)) {
						piece.Texture = look->ColourMap;
						piece.Surface = {look->Colour.R, look->Colour.G, look->Colour.B};
						piece.Alpha = AlphaOf(look->Mode);
					}
					if (pieces == nullptr) pieces = &cells[member->Home];
					pieces->push_back(piece);
				};
				take(root);
				store.EachDescendant(root, take);
			});
			return cells;
		}

		// Places count from the cell's own corner, so a world whose origin has moved
		// is still the same.
		assets::ContentHash HashOf(const std::vector<Piece> &pieces, const Vector3 &corner) {
			core::ByteWriter writer;
			writer.WriteUInt32(PROXY_VERSION);
			const auto vector = [&](const Vector3 &value) {
				writer.WriteFloat(value.X);
				writer.WriteFloat(value.Y);
				writer.WriteFloat(value.Z);
			};
			for (const Piece &piece : pieces) {
				vector(piece.Frame.Position - corner);
				writer.WriteFloat(piece.Frame.QuaternionX);
				writer.WriteFloat(piece.Frame.QuaternionY);
				writer.WriteFloat(piece.Frame.QuaternionZ);
				writer.WriteFloat(piece.Frame.QuaternionW);
				vector(piece.HalfExtent);
				writer.WriteString(piece.Mesh.IsValid() ? piece.Mesh.Text() : std::string_view{});
				writer.WriteString(piece.Texture.IsValid() ? piece.Texture.Text() : std::string_view{});
				for (size_t channel = 0; channel < 3; channel++) {
					writer.WriteFloat(piece.Colour[channel]);
					writer.WriteFloat(piece.Surface[channel]);
				}
				writer.WriteUInt8(static_cast<uint8_t>(piece.Alpha));
			}
			return assets::Hasher::Of(writer.Bytes());
		}

		// What a proxy's part says it was made from: the contents, then how.
		std::string SourceText(const assets::ContentHash &contents, const std::string &options) {
			return contents.ToHex() + "-" + options;
		}
		std::string SourceOf(const Store &store, Entity part) {
			ecs::AttributeValue value;
			if (!store.Alive(part) || !ecs::GetAttribute(store, part, Name(SOURCE_ATTRIBUTE), value) ||
				value.Type != ecs::PropertyType::String)
				return {};
			return value.String;
		}

		// Texels to a metre that make a picture as sharp as the screen at a distance.
		float DensityAt(float range) {
			return std::clamp(VIEW_PIXELS / (2.0f * VIEW_SLOPE * std::max(range, 1.0f)), 0.05f, 32.0f);
		}

		// Everything besides its contents that a proxy depends on, as its part says it.
		std::string OptionsTextOf(const scene::StreamingSettings &settings, const CellProxyOptions &options) {
			core::ByteWriter writer;
			writer.WriteUInt32(options.CellTriangles);
			writer.WriteUInt32(options.CellSide);
			writer.WriteUInt32(options.FarTriangles);
			writer.WriteUInt32(options.FarSide);
			writer.WriteFloat(options.TexelsPerPixel);
			writer.WriteFloat(DensityAt(settings.StreamingRange));
			writer.WriteFloat(DensityAt(settings.FarPlaceholderRange));
			return assets::Hasher::Of(writer.Bytes()).ToHex().substr(0, 8);
		}

		CellCoordinate BlockOf(const CellCoordinate &cell, int32_t cells) {
			const auto down = [cells](int32_t at) { return at >= 0 ? at / cells : (at + 1) / cells - 1; };
			return {down(cell.X), down(cell.Y), down(cell.Z)};
		}

		// The names a proxy is published under, without their extension. They follow
		// from the bytes, so one name never means two pictures, whichever world or
		// options they came from.
		std::string ContentStem(
			std::string_view world, const CellCoordinate &at, bool far, const assets::ContentHash &bytes
		) {
			std::string name = assets::CellBundleName(world, {at.X, at.Y, at.Z});
			name.resize(name.size() - std::string_view(".acell").size());
			return name + (far ? ".far." : ".near.") + bytes.ToHex().substr(0, 16);
		}

		// The files a baked proxy's part needs: its mesh, and the picture beside it.
		std::vector<std::string> ContentOf(const Store &store, Entity part) {
			const auto *visual = store.Get<scene::Visual>(part);
			if (visual == nullptr || !visual->Mesh.IsValid()) return {};
			std::string mesh(visual->Mesh.Text());
			constexpr std::string_view MESH = ".amesh";
			if (!mesh.ends_with(MESH)) return {mesh};
			std::string picture = mesh.substr(0, mesh.size() - MESH.size()) + ".atex";
			return {std::move(mesh), std::move(picture)};
		}

		// One proxy that has to be made.
		struct Job {
			CellCoordinate Coordinate;
			bool Far = false;
			std::vector<const std::vector<Piece> *> Cells;
			assets::ContentHash Contents;
			// Where the proxy's own coordinates start, near what is in it.
			Vector3 Origin;
		};

		struct Row {
			Entity Instance;
			CellCoordinate Coordinate;
		};
	}

	struct CellProxyBaker::State {
		uint64_t World = 0;
		std::string Place;
		CellProxySources Sources;
		CellProxyOptions Options;
		std::string OptionsText;
		float NearDensity = 1.0f;
		float FarDensity = 1.0f;
		std::map<CellCoordinate, std::vector<Piece>> Pieces;
		std::vector<Row> Rows;
		// Blocks with more than one cell in them, which are the ones that get a proxy.
		std::set<CellCoordinate> Blocks;
		std::vector<Job> Jobs;
		size_t Done = 0;
		std::map<Name, assets::MeshData> Builtins;
		std::set<std::string> Missing;
		CellProxyReport Report;

		const assets::MeshData *MeshOf(Name name) {
			assets::BuiltinMesh builtin = assets::BuiltinMesh::Cube;
			// A part with no mesh is drawn as a cube.
			if (!name.IsValid() || assets::BuiltinFromName(name.Text(), builtin)) {
				const auto [found, made] = Builtins.try_emplace(name);
				if (made) found->second = assets::MakeBuiltin(builtin);
				return &found->second;
			}
			const assets::MeshData *mesh = Sources.Mesh ? Sources.Mesh(name) : nullptr;
			if (mesh == nullptr) Missing.emplace(name.Text());
			return mesh;
		}
		const assets::TextureData *TextureOf(Name name) {
			if (!name.IsValid()) return nullptr;
			const assets::TextureData *texture = Sources.Texture ? Sources.Texture(name) : nullptr;
			if (texture == nullptr) Missing.emplace(name.Text());
			return texture;
		}

		std::vector<assets::ProxyPiece> Resolve(const Job &job) {
			std::vector<assets::ProxyPiece> out;
			for (const std::vector<Piece> *cell : job.Cells)
				for (const Piece &piece : *cell) {
					const assets::MeshData *mesh = MeshOf(piece.Mesh);
					if (mesh == nullptr) continue;
					assets::ProxyPiece made;
					made.Mesh = mesh;
					made.Frame = piece.Frame;
					made.Frame.Position = piece.Frame.Position - job.Origin;
					made.Middle = (mesh->Minimum + mesh->Maximum) * 0.5f;
					// As a drawn part: its mesh's box is stretched over its own.
					const Vector3 extent = (mesh->Maximum - mesh->Minimum) * 0.5f;
					const auto stretch = [](float half, float mine) {
						return mine > 1e-6f ? half / mine : half * 2.0f;
					};
					made.Scale = {
						stretch(piece.HalfExtent.X, extent.X),
						stretch(piece.HalfExtent.Y, extent.Y),
						stretch(piece.HalfExtent.Z, extent.Z)
					};
					made.Colour = piece.Colour;
					made.Surface = piece.Surface;
					made.Alpha = piece.Alpha;
					const size_t runs = std::max<size_t>(mesh->Submeshes.size(), 1);
					for (size_t run = 0; run < runs; run++) {
						Name texture = piece.Texture;
						if (!texture.IsValid() && run < mesh->Submeshes.size() &&
							!mesh->Submeshes[run].Texture.empty())
							texture = Name(mesh->Submeshes[run].Texture);
						made.Textures.push_back(TextureOf(texture));
					}
					out.push_back(std::move(made));
				}
			return out;
		}

		// Whether a proxy still is what a bake would make, with its files in place.
		bool IsCurrent(const Store &store, Entity part, const assets::ContentHash &contents) const {
			if (Options.All || SourceOf(store, part) != SourceText(contents, OptionsText)) return false;
			return !Sources.Exists || std::ranges::all_of(ContentOf(store, part), Sources.Exists);
		}

		// Nothing when there is nothing in it large enough to see.
		BakedProxy Make(const Job &job, std::span<const assets::ProxyPiece> pieces) const {
			assets::ProxyOptions options;
			options.MaximumTriangles = job.Far ? Options.FarTriangles : Options.CellTriangles;
			options.MaximumSide = job.Far ? Options.FarSide : Options.CellSide;
			options.TexelsPerMetre = (job.Far ? FarDensity : NearDensity) * Options.TexelsPerPixel;
			options.SmallestPiece = SMALLEST_PIXELS / (job.Far ? FarDensity : NearDensity);
			BakedProxy out;
			out.Coordinate = job.Coordinate;
			out.Far = job.Far;
			out.Source = job.Contents;
			assets::ProxyMesh proxy;
			const bool made = assets::BuildProxyMesh(pieces, options, {}, proxy);
			out.SourceTriangles = proxy.SourceTriangles;
			if (!made) return out;
			core::ByteWriter unnamed, mesh, picture;
			if (!assets::Mesh::Write(unnamed, proxy.Mesh) || !assets::Texture::Write(picture, proxy.Picture))
				return out;
			assets::Hasher bytes;
			bytes.Update(unnamed.Bytes());
			bytes.Update(picture.Bytes());
			const std::string stem = ContentStem(Place, job.Coordinate, job.Far, bytes.Finish());
			out.PictureContent = stem + ".atex";
			for (assets::Submesh &run : proxy.Mesh.Submeshes)
				run.Texture = out.PictureContent;
			if (!assets::Mesh::Write(mesh, proxy.Mesh)) return out;
			out.MeshContent = stem + ".amesh";
			out.MeshBytes.assign(mesh.Bytes().begin(), mesh.Bytes().end());
			out.PictureBytes.assign(picture.Bytes().begin(), picture.Bytes().end());
			out.Centre = job.Origin + (proxy.Mesh.Minimum + proxy.Mesh.Maximum) * 0.5f;
			out.Size = proxy.Mesh.Maximum - proxy.Mesh.Minimum;
			out.HasHoles = proxy.HasHoles;
			out.Pieces = proxy.Pieces;
			out.Triangles = uint32_t(proxy.Mesh.Indices.size() / 3);
			out.Side = proxy.Picture.Width;
			return out;
		}
	};

	Entity CellProxyFolder(const Store &store) {
		const Entity workspace = scene::WorkspaceOf(store);
		if (workspace == NULL_ENTITY) return NULL_ENTITY;
		Entity folder = NULL_ENTITY;
		store.EachChild(workspace, [&](Entity child) {
			if (folder == NULL_ENTITY && store.InstanceNameOf(child) == Name(FOLDER)) folder = child;
		});
		return folder;
	}

	CellProxyBaker::CellProxyBaker(
		Store &store, std::string_view world, CellProxySources sources, const CellProxyOptions &options
	)
		: Held(std::make_unique<State>()) {
		ENGINE_PROFILE_CAT("game.ReadCellProxies", core::ProfileCategory::ECS);
		RegisterGameClasses();
		State &state = *Held;
		state.World = store.Identity();
		state.Place = world;
		state.Sources = std::move(sources);
		state.Options = options;
		const scene::StreamingSettings settings = scene::StreamingSettingsOf(store);
		state.NearDensity = DensityAt(settings.StreamingRange);
		state.FarDensity = DensityAt(settings.FarPlaceholderRange);
		state.OptionsText = OptionsTextOf(settings, options);

		const Entity folder = CellProxyFolder(store);
		const auto mine = [&](Entity part) {
			return folder != NULL_ENTITY && store.ParentOf(part) == folder;
		};
		scene::StreamingIndex index;
		scene::BuildStreamingIndex(store, index);
		state.Pieces = ReadPieces(store);
		std::map<CellCoordinate, std::vector<CellCoordinate>> blocks;
		std::map<CellCoordinate, assets::ContentHash> contents;
		std::map<CellCoordinate, Entity> far;
		for (size_t at = 0; at < index.Rows.size(); at++) {
			const Entity row = index.Rows[at];
			const auto &declared = *store.Get<scene::StreamingCellDeclaration>(row);
			const auto found = state.Pieces.find(declared.Coordinate);
			if (declared.Policy == world::CellPolicy::AlwaysLoaded || world::IsGroup(declared.Coordinate))
				continue;
			if (declared.Placeholder != NULL_ENTITY && store.Alive(declared.Placeholder) &&
				!mine(declared.Placeholder)) {
				state.Report.ByHand++;
				continue;
			}
			state.Rows.push_back({row, declared.Coordinate});
			if (found == state.Pieces.end()) continue;
			const core::AABB box = index.Grid.BoundsOf(declared.Coordinate);
			contents[declared.Coordinate] = HashOf(found->second, box.Minimum);
			if (options.FarCells > 1) {
				const CellCoordinate block = BlockOf(declared.Coordinate, options.FarCells);
				blocks[block].push_back(declared.Coordinate);
				if (declared.FarPlaceholder != NULL_ENTITY) far.emplace(block, declared.FarPlaceholder);
			}
			if (state.IsCurrent(store, declared.Placeholder, contents[declared.Coordinate])) {
				state.Report.Unchanged++;
				continue;
			}
			state.Jobs.push_back(
				{declared.Coordinate,
				 false,
				 {&found->second},
				 contents[declared.Coordinate],
				 (box.Minimum + box.Maximum) * 0.5f}
			);
		}
		for (const auto &[block, cells] : blocks) {
			// A block of one cell would be that cell again.
			if (cells.size() < 2) continue;
			state.Blocks.insert(block);
			Job job{block, true, {}, {}, {}};
			assets::Hasher hasher;
			core::AABB box = index.Grid.BoundsOf(cells.front());
			for (const CellCoordinate &cell : cells) {
				job.Cells.push_back(&state.Pieces.at(cell));
				hasher.Update(std::as_bytes(std::span(contents.at(cell).Digest)));
				box = box.Union(index.Grid.BoundsOf(cell));
			}
			job.Contents = hasher.Finish();
			job.Origin = (box.Minimum + box.Maximum) * 0.5f;
			const auto had = far.find(block);
			if (had != far.end() && state.IsCurrent(store, had->second, job.Contents)) {
				state.Report.Unchanged++;
				continue;
			}
			state.Jobs.push_back(std::move(job));
		}
	}

	CellProxyBaker::~CellProxyBaker() = default;

	size_t CellProxyBaker::Total() const {
		return Held->Jobs.size();
	}

	size_t CellProxyBaker::Done() const {
		return Held->Done;
	}

	const CellProxyReport &CellProxyBaker::Report() const {
		return Held->Report;
	}

	void CellProxyBaker::Advance(size_t proxies) {
		ENGINE_PROFILE_CAT("game.BakeCellProxies", core::ProfileCategory::ECS);
		State &state = *Held;
		const size_t first = state.Done;
		const size_t count = std::min(proxies, state.Jobs.size() - first);
		if (count == 0) return;
		// The sources are asked on this thread, and only read on the others.
		std::vector<std::vector<assets::ProxyPiece>> pieces(count);
		for (size_t at = 0; at < count; at++)
			pieces[at] = state.Resolve(state.Jobs[first + at]);
		std::vector<BakedProxy> made(count);
		parallel::Jobs::For(
			count,
			1,
			[&](size_t from, size_t to) {
				for (size_t at = from; at < to; at++)
					made[at] = state.Make(state.Jobs[first + at], pieces[at]);
			},
			2
		);
		for (BakedProxy &proxy : made) {
			state.Report.Bytes += proxy.MeshBytes.size() + proxy.PictureBytes.size();
			if (!proxy.Far) state.Report.SourceTriangles += proxy.SourceTriangles;
			state.Report.Baked.push_back(std::move(proxy));
		}
		state.Done += count;
		state.Report.Missing.clear();
		for (const std::string &name : state.Missing)
			state.Report.Missing.emplace_back(name);
	}

	bool CellProxyBaker::Finish(Store &store, const CellProxyEdits &edits, std::string &error) {
		State &state = *Held;
		if (store.Identity() != state.World) {
			error = "that is another world";
			return false;
		}
		if (state.Done != state.Jobs.size()) {
			error = "the bake has not finished";
			return false;
		}
		if (!std::ranges::all_of(state.Rows, [&](const Row &row) {
				return store.Has<scene::StreamingCellDeclaration>(row.Instance);
			})) {
			error = "the world changed while it was baked";
			return false;
		}
		const auto destroy = [&](Entity part) {
			if (edits.Destroy)
				edits.Destroy(part);
			else
				(void)store.DestroyInstance(part);
		};
		const auto refer = [&](Entity row, std::string_view property, Entity target) {
			if (edits.Refer)
				edits.Refer(row, Name(property), target);
			else
				(void)store.RestoreReference(row, Name(property), target);
		};
		Entity folder = CellProxyFolder(store);
		const auto needsFolder = [](const BakedProxy &proxy) { return !proxy.MeshContent.empty(); };
		if (folder == NULL_ENTITY && std::ranges::any_of(state.Report.Baked, needsFolder)) {
			folder = store.CreateInstance(ecs::Classes::Find(Name("Folder")), FOLDER);
			const Name always("AlwaysLoaded");
			if (!store.SetParent(folder, scene::WorkspaceOf(store)) ||
				!store.SetProperty(folder, Name("StreamingMode"), &always, sizeof(always))) {
				error = "the world has no Workspace";
				return false;
			}
			if (edits.Created) edits.Created(folder);
		}

		const auto place = [&](const BakedProxy &proxy) {
			const CellCoordinate &at = proxy.Coordinate;
			const Entity part = store.CreateInstance(
				ecs::Classes::Find(Name("MeshPart")),
				std::string(proxy.Far ? "Block " : "Cell ") + std::to_string(at.X) + "," +
					std::to_string(at.Y) + "," + std::to_string(at.Z)
			);
			(void)store.SetParent(part, folder);
			const auto set = [&](std::string_view property, const auto &value) {
				(void)store.SetProperty(part, Name(property), &value, sizeof(value));
			};
			set("Anchored", true);
			for (const std::string_view off : {"CanCollide", "CanTouch", "CanQuery", "Visible"})
				set(off, false);
			set("Locked", true);
			set("MeshId", Name(proxy.MeshContent));
			set("AlphaMode", Name(proxy.HasHoles ? "Transparency" : "Opaque"));
			set("AlphaCutoff", 0.5f);
			set("Size", proxy.Size);
			set("CFrame", core::CFrame(proxy.Centre));
			ecs::AttributeValue source;
			source.Type = ecs::PropertyType::String;
			source.String = SourceText(proxy.Source, state.OptionsText);
			(void)ecs::SetAttribute(store, part, Name(SOURCE_ATTRIBUTE), source);
			if (edits.Created) edits.Created(part);
			return part;
		};

		// What every cell should name, by what it names now.
		std::map<CellCoordinate, Entity> near, far;
		std::set<uint64_t> kept;
		for (const BakedProxy &proxy : state.Report.Baked)
			(proxy.Far ? far : near)[proxy.Coordinate] =
				proxy.MeshContent.empty() ? NULL_ENTITY : place(proxy);
		for (const Row &row : state.Rows) {
			const auto declared = *store.Get<scene::StreamingCellDeclaration>(row.Instance);
			const bool occupied = state.Pieces.contains(row.Coordinate);
			// What a row names stays unless this bake made it again, or it no longer
			// has anything to stand for.
			const auto follow = [&](const std::map<CellCoordinate, Entity> &made,
									const CellCoordinate &at,
									bool wanted,
									Entity now,
									std::string_view property) {
				Entity want = wanted ? now : NULL_ENTITY;
				if (const auto found = made.find(at); wanted && found != made.end()) want = found->second;
				if (want != now) refer(row.Instance, property, want);
				if (want != NULL_ENTITY) kept.insert(want.Id);
			};
			follow(near, row.Coordinate, occupied, declared.Placeholder, "Placeholder");
			const CellCoordinate block = BlockOf(row.Coordinate, std::max(state.Options.FarCells, 1));
			follow(
				far,
				block,
				occupied && state.Blocks.contains(block),
				declared.FarPlaceholder,
				"FarPlaceholder"
			);
		}
		if (folder == NULL_ENTITY) return true;
		std::vector<Entity> gone;
		store.EachChild(folder, [&](Entity part) {
			if (!kept.contains(part.Id)) gone.push_back(part);
		});
		state.Report.Removed = uint32_t(gone.size());
		for (const Entity part : gone)
			destroy(part);
		return true;
	}

	bool
	WriteBakedProxies(const std::filesystem::path &baked, const CellProxyReport &report, std::string &error) {
		for (const BakedProxy &proxy : report.Baked) {
			if (proxy.MeshContent.empty()) continue;
			for (const auto &[name, bytes] :
				 {std::pair{&proxy.MeshContent, &proxy.MeshBytes},
				  std::pair{&proxy.PictureContent, &proxy.PictureBytes}}) {
				const std::filesystem::path path = baked / *name;
				std::error_code code;
				std::filesystem::create_directories(path.parent_path(), code);
				// Beside, then over, so a stopped bake leaves whole files.
				const std::filesystem::path partial = path.string() + ".partial";
				{
					std::ofstream file(partial, std::ios::binary | std::ios::trunc);
					file.write(
						reinterpret_cast<const char *>(bytes->data()),
						static_cast<std::streamsize>(bytes->size())
					);
					if (!file.flush()) {
						error = "could not write " + path.string();
						return false;
					}
				}
				std::filesystem::rename(partial, path, code);
				if (code) {
					error = "could not write " + path.string();
					return false;
				}
			}
		}
		return true;
	}

	std::vector<std::string>
	MissingProxyContent(const Store &store, const std::function<bool(std::string_view)> &exists) {
		std::vector<std::string> missing;
		if (const Entity folder = CellProxyFolder(store); folder != NULL_ENTITY && exists)
			store.EachChild(folder, [&](Entity part) {
				for (std::string &name : ContentOf(store, part))
					if (!exists(name)) missing.push_back(std::move(name));
			});
		std::ranges::sort(missing);
		const auto twice = std::ranges::unique(missing);
		missing.erase(twice.begin(), twice.end());
		return missing;
	}

	std::vector<CellCoordinate> StaleCellProxies(Store &store, const CellProxyOptions &options) {
		std::vector<CellCoordinate> stale;
		const std::string how = OptionsTextOf(scene::StreamingSettingsOf(store), options);
		const Entity folder = CellProxyFolder(store);
		const std::map<CellCoordinate, std::vector<Piece>> pieces = ReadPieces(store);
		scene::StreamingIndex index;
		scene::BuildStreamingIndex(store, index);
		for (const Entity row : index.Rows) {
			const auto &declared = *store.Get<scene::StreamingCellDeclaration>(row);
			if (declared.Policy == world::CellPolicy::AlwaysLoaded || world::IsGroup(declared.Coordinate))
				continue;
			const bool standing = declared.Placeholder != NULL_ENTITY && store.Alive(declared.Placeholder);
			if (standing && (folder == NULL_ENTITY || store.ParentOf(declared.Placeholder) != folder))
				continue;
			const auto found = pieces.find(declared.Coordinate);
			const bool same =
				found == pieces.end()
					? !standing
					: SourceOf(store, declared.Placeholder) ==
						  SourceText(
							  HashOf(found->second, index.Grid.BoundsOf(declared.Coordinate).Minimum), how
						  );
			if (!same) stale.push_back(declared.Coordinate);
		}
		return stale;
	}
}
