#pragma once

// Delivered meshes, textures, sounds and maps of planets, decoded away from the frame.
//
// A file of a few megabytes takes many milliseconds to read, and a scene names
// hundreds at once. The pool reads them, and the host registers what is ready, a
// bounded number of bytes a frame. The client and Studio both take content in
// this way.
//
// It keeps no names, worlds or device resources. What a decoded asset is given to
// is the host's to decide, on the frame it is handed over.
//
// @tier client

#include <engine/assets/Mesh.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/audio/Graph.hpp>
#include <engine/core/Name.hpp>
#include <engine/delivery/Client.hpp>
#include <engine/delivery/IntakeBudget.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/script/MeshSource.hpp>

#include <atomic>
#include <cstddef>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace engine::scene {
	class PlanetMap;
}

namespace client {

	// One delivered asset, ready to register.
	struct DecodedContent {
		engine::core::Name Name;
		engine::assets::AssetKind Kind = engine::assets::AssetKind::Unknown;
		// What the asset is on the wire, for a host that keeps count.
		engine::assets::ContentHash Root;

		// Why there is nothing here, to follow the asset's name. Empty when there is.
		std::string Refusal;

		// Only what `Kind` names is filled.
		//@{
		std::shared_ptr<const engine::assets::MeshData> Mesh;
		engine::script::MeshFacts Facts;
		engine::assets::TextureData Texture;
		engine::audio::SoundRef Samples;
		// Of the `Data` that is named as one.
		std::shared_ptr<const engine::scene::PlanetMap> Planet;
		//@}

		// How many bytes the decoded content holds.
		size_t Bytes() const;
	};

	// The content that is being decoded. One thread uses it, and its destructor waits
	// for the decodes that are running.
	//
	// @since v0.28
	class ContentDecoder {
	  public:
		// What one frame registers. Registering copies the content to the device's
		// memory, so this is a pacing number like `IntakeBudget::FRAME_BYTES`, for
		// decoded bytes.
		static constexpr size_t FRAME_BYTES = 4u * 1024u * 1024u;

		// How many bytes may wait here, encoded and decoded, before `Full`.
		static constexpr size_t WAITING_BYTES = 64u * 1024u * 1024u;

		// The widest face of a planet's map that is taken: 800 MB of cells.
		static constexpr uint32_t PLANET_SIDE = 4096;

		// How to read an asset.
		struct Options {
			// What the sound graph runs at. It never resamples while it plays.
			engine::audio::AudioFormat Format;
			// Whether a texture drops the mips a game may not use, and is refused when
			// no smaller one is left.
			bool DropOversizedMips = false;
		};

		ContentDecoder();

		// Whether an asset is decoded here. The rest is small, and read where it lands.
		//
		// @param name What it is called, which tells one sort of `Data` from another.
		static bool Decodes(engine::assets::AssetKind kind, std::string_view name = {});

		// Starts decoding an asset that `Decodes` names.
		void Start(engine::delivery::Asset asset, const Options &options);

		// Hands over what is ready until `budget` is spent, in the order the assets
		// came. One that takes long holds up only a newer one of its own name, so the
		// newer of two is the one that stays.
		//
		// @param budget Begun by the caller, who may share it between decoders.
		// @param give   Called for each on this thread. It may call `Forget`.
		// @return How many were handed over.
		size_t
		Collect(engine::delivery::IntakeBudget &budget, const std::function<void(DecodedContent &)> &give);

		// Drops what is under way for a name. It is never handed over.
		void Forget(engine::core::Name name);

		// Whether an asset of this name is under way.
		bool Holds(engine::core::Name name) const;

		// Every name under way, oldest first.
		void EachName(const std::function<void(engine::core::Name)> &visit) const;

		// How many assets are under way.
		size_t Waiting() const;

		// Whether so much waits that a host should leave the next asset with the
		// delivery client, which has it in its cache.
		bool Full() const {
			return Held.load(std::memory_order_relaxed) >= WAITING_BYTES;
		}

	  private:
		struct Entry {
			// Not valid once it was forgotten.
			engine::core::Name Name;
			engine::assets::AssetKind Kind = engine::assets::AssetKind::Unknown;
			engine::assets::ContentHash Root;
			size_t EncodedBytes = 0;
			engine::parallel::Arrival<DecodedContent> Decoded;
		};

		std::deque<Entry> Entries;
		// Written by the decodes, so it is declared before the scope that waits for them.
		std::atomic<size_t> Held{0};
		engine::parallel::TaskScope Scope;
	};
}
