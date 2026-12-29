#pragma once

// Bringing source files into the content store and cooking them, off the frame.
//
// One object does it for the assets panel, a dropped file, the asset picker and
// the control tools. A worker copies, cooks and decodes; the owner's frame asks
// `Poll` for a bounded number of decoded bytes and gives them to the renderer.
// Nothing here draws, so a test drives the same object the panel does.

#include <engine/assets/AssetKind.hpp>
#include <engine/assets/DeliveryProfile.hpp>
#include <engine/assets/LocalStore.hpp>
#include <engine/assets/Material.hpp>
#include <engine/assets/Mesh.hpp>
#include <engine/assets/Shader.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/script/MeshSource.hpp>

#include <assetc/Bake.hpp>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace studio {

	// What a person asked for.
	struct AssetImportRequest {
		// Files and folders to copy into the store's `raw/` and then cook. A
		// folder is walked.
		std::vector<std::filesystem::path> Files;

		// A folder of art to cook in place. Empty means the store's `raw/`.
		std::filesystem::path Folder;

		// What to cook, relative to `Folder` or to `raw/`.
		std::vector<std::string> Sources;

		// Every source in the store that changed. Outputs no source gives any
		// more are removed.
		bool Everything = false;

		// Give the results to this editor and write nothing.
		bool MemoryOnly = false;

		// As `assetc::Settings` has them.
		std::vector<engine::assets::DeliveryProfile> Profiles;
		bool MeshLods = false;
	};

	enum class AssetImportStage : uint8_t {
		Waiting,
		Copying,
		Cooking,
		Loading,
		Done,
		Cancelled,
		Failed,
	};

	// The word a panel and a tool use.
	const char *Describe(AssetImportStage stage);

	// Where a running import is. Read on the owner's thread.
	struct AssetImportProgress {
		uint64_t Ticket = 0;
		AssetImportStage Stage = AssetImportStage::Waiting;
		size_t Done = 0;
		size_t Total = 0;
		// The file being worked on.
		std::string Source;
		// Imports waiting behind this one.
		size_t Queued = 0;
	};

	// How an import ended.
	struct AssetImportResult {
		uint64_t Ticket = 0;
		AssetImportStage Stage = AssetImportStage::Failed;
		// Why nothing ran, when `Stage` is `Failed`.
		std::string Failure;
		// Files copied in, files the store already held, and files refused.
		size_t Copied = 0;
		size_t Duplicates = 0;
		size_t Unreadable = 0;
		// Assets handed to `Poll`'s caller.
		size_t Loaded = 0;
		// Rows carry no payload.
		assetc::Report Report;
		// What `raw/` holds now, read by the worker when it copied files in.
		std::vector<engine::assets::RawEntry> Raw;
	};

	// One line a person can read.
	std::string Summary(const AssetImportResult &result);

	// A cooked asset, read and ready to register.
	struct ReadyAsset {
		std::string Name;
		engine::assets::AssetKind Kind = engine::assets::AssetKind::Unknown;
		// Only the one `Kind` names is filled. Audio keeps its file's bytes.
		engine::assets::TextureData Texture;
		engine::assets::MeshData Mesh;
		engine::script::MeshFacts Facts;
		// arch-waiver ecs-copy: read from the cooked file, before any world
		// has a row for it.
		engine::scene::CollisionShapes Shapes;
		engine::scene::MaterialMaps Material;
		engine::assets::ShaderData Shader;
		std::vector<std::byte> Audio;

		// What it costs a frame to register, in bytes.
		size_t Weight() const;
	};

	// Reads a cooked asset, on any thread.
	//
	// @return `false` for a kind an editor has nothing to do with, such as a
	//         script, and for bytes that are not the asset they claim to be.
	bool ReadCookedAsset(const std::string &name, std::span<const std::byte> bytes, ReadyAsset &out);

	// A material asset as a world records it.
	engine::scene::MaterialMaps MaterialMapsOf(const engine::assets::MaterialData &material);

	// The queue. Everything but the work itself is on the owner's thread.
	class AssetImports {
	  public:
		explicit AssetImports(engine::assets::LocalPaths paths);
		// Stops and waits for the running import.
		~AssetImports();
		AssetImports(const AssetImports &) = delete;
		AssetImports &operator=(const AssetImports &) = delete;

		// Queues an import and returns its ticket. Never waits.
		uint64_t Start(AssetImportRequest request);

		// Stops the running import and forgets the waiting ones. What was
		// already written stays, and is whole.
		void Cancel();

		// Whether anything is running or waiting.
		bool Busy() const;

		// What is running. `Ticket` is zero when nothing is.
		AssetImportProgress Progress() const;

		// The last ticket given out. Zero before the first.
		uint64_t Newest() const {
			return Tickets;
		}

		// How an import ended, or null when it has not or is long forgotten.
		const AssetImportResult *Find(uint64_t ticket) const;

		// The last one that ended, or null.
		const AssetImportResult *Last() const;

		// Moves the queue along, once a frame.
		//
		// @param bytes How much decoded content this frame may take. At least
		//              one asset is given when one is ready, however large.
		// @param take  Called on this thread for each.
		// @return Whether an import ended.
		bool Poll(size_t bytes, const std::function<void(ReadyAsset &)> &take);

	  private:
		struct Job;

		void Next();

		engine::assets::LocalPaths Paths;
		uint64_t Tickets = 0;
		std::deque<std::pair<uint64_t, AssetImportRequest>> Waiting;
		std::unique_ptr<Job> Running;
		// Assets the running import has given out.
		size_t Loaded = 0;
		// Newest last, and bounded.
		std::deque<AssetImportResult> Ended;
	};
}
