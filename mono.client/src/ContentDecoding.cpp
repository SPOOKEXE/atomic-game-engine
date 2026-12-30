#include <engine/assets/ContentForm.hpp>
#include <engine/assets/Resample.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/ImageLimits.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/scene/planets/PlanetMap.hpp>

#include <algorithm>
#include <client/ContentDecoding.hpp>
#include <client/Sounds.hpp>
#include <optional>
#include <utility>
#include <vector>

namespace client {

	namespace {
		using engine::assets::AssetKind;

		void DecodeMesh(engine::core::ByteReader &reader, DecodedContent &out) {
			auto mesh = std::make_shared<engine::assets::MeshData>();
			{
				ENGINE_PROFILE_CAT("mesh decode", engine::core::ProfileCategory::Assets);
				if (!engine::assets::Mesh::Read(reader, *mesh)) {
					out.Refusal = "is not a mesh this engine reads";
					return;
				}
			}
			ENGINE_PROFILE_CAT("mesh facts", engine::core::ProfileCategory::Assets);
			out.Facts = engine::script::MeshFactsOf(*mesh);
			out.Mesh = std::move(mesh);
		}

		void DecodeTexture(engine::core::ByteReader &reader, bool dropOversizedMips, DecodedContent &out) {
			ENGINE_PROFILE_CAT("texture decode", engine::core::ProfileCategory::Assets);
			engine::assets::TextureData image;
			if (!engine::assets::Texture::Read(reader, image)) {
				out.Refusal = "is not a texture this engine reads";
				return;
			}
			if (dropOversizedMips && !engine::assets::DropOversizedMips(image)) {
				out.Refusal = "is " + std::to_string(image.Width) + "x" + std::to_string(image.Height) +
							  " with no mip of " + std::to_string(engine::core::MAXIMUM_GAME_IMAGE_SIDE) +
							  " or less";
				return;
			}
			out.Texture = std::move(image);
		}

		void DecodeSound(
			std::span<const std::byte> bytes, const engine::audio::AudioFormat &format, DecodedContent &out
		) {
			ENGINE_PROFILE_CAT("audio decode", engine::core::ProfileCategory::Assets);
			const std::optional<engine::audio::SampleBuffer> samples = DecodeAudio(bytes);
			if (!samples) {
				out.Refusal = "is not audio this engine decodes";
				return;
			}
			out.Samples = std::make_shared<const engine::audio::SampleBuffer>(samples->ConvertTo(format));
		}

		void DecodePlanet(std::span<const std::byte> bytes, DecodedContent &out) {
			ENGINE_PROFILE_CAT("planet map decode", engine::core::ProfileCategory::Assets);
			std::string why;
			out.Planet = engine::scene::PlanetMap::Read(bytes, &why, ContentDecoder::PLANET_SIDE);
			if (out.Planet == nullptr) out.Refusal = "is not a map this engine reads: " + why;
		}
	}

	size_t DecodedContent::Bytes() const {
		size_t bytes = Texture.Pixels.size();
		for (const std::vector<std::byte> &level : Texture.Mips)
			bytes += level.size();
		if (Mesh != nullptr)
			bytes += Mesh->Vertices.size() * sizeof(engine::assets::MeshVertex) +
					 Mesh->Indices.size() * sizeof(uint32_t);
		if (Samples != nullptr) bytes += Samples->Data().size_bytes();
		if (Planet != nullptr) bytes += Planet->Cells().size_bytes();
		return bytes;
	}

	ContentDecoder::ContentDecoder()
		: Scope(
			  "content.decode", engine::parallel::TaskLane::Background, engine::core::ProfileCategory::Assets
		  ) {}

	bool ContentDecoder::Decodes(AssetKind kind, std::string_view name) {
		return kind == AssetKind::Mesh || kind == AssetKind::Texture || kind == AssetKind::Audio ||
			   (kind == AssetKind::Data &&
				engine::assets::FormOfName(name) == engine::assets::ContentForm::Planet);
	}

	void ContentDecoder::Start(engine::delivery::Asset asset, const Options &options) {
		const engine::core::Name name(asset.Name);
		const AssetKind kind = asset.Kind;
		const engine::assets::ContentHash root = asset.Root;
		const size_t encoded = asset.Bytes.size();
		Held.fetch_add(encoded, std::memory_order_relaxed);
		auto decode = [this, name, kind, root, options, bytes = std::move(asset.Bytes)] {
			DecodedContent out;
			out.Name = name;
			out.Kind = kind;
			out.Root = root;
			engine::core::ByteReader reader(bytes);
			if (kind == AssetKind::Mesh)
				DecodeMesh(reader, out);
			else if (kind == AssetKind::Texture)
				DecodeTexture(reader, options.DropOversizedMips, out);
			else if (kind == AssetKind::Data)
				DecodePlanet(bytes, out);
			else
				DecodeSound(bytes, options.Format, out);
			// The encoded bytes go with this task, and `Collect` takes the rest off.
			Held.fetch_add(out.Bytes(), std::memory_order_relaxed);
			Held.fetch_sub(bytes.size(), std::memory_order_relaxed);
			return out;
		};
		Entries.push_back(Entry{name, kind, root, encoded, Scope.Start("content decode", std::move(decode))});
	}

	size_t ContentDecoder::Collect(
		engine::delivery::IntakeBudget &budget, const std::function<void(DecodedContent &)> &give
	) {
		if (Entries.empty()) return 0;
		Scope.Poll();
		size_t given = 0;
		std::vector<engine::core::Name> held;
		for (size_t at = 0; at < Entries.size();) {
			Entry &entry = Entries[at];
			if (!entry.Decoded.Ready() || std::ranges::find(held, entry.Name) != held.end()) {
				held.push_back(entry.Name);
				at++;
				continue;
			}
			const bool forgotten = !entry.Name.IsValid();
			if (!forgotten && !budget.Admits()) {
				budget.Defer();
				break;
			}

			const Entry taken = std::move(entry);
			Entries.erase(Entries.begin() + static_cast<ptrdiff_t>(at));
			DecodedContent content;
			if (taken.Decoded.Failed()) {
				Held.fetch_sub(taken.EncodedBytes, std::memory_order_relaxed);
				content.Name = taken.Name;
				content.Kind = taken.Kind;
				content.Root = taken.Root;
				content.Refusal = "could not be decoded";
			} else {
				content = taken.Decoded.Take();
				Held.fetch_sub(content.Bytes(), std::memory_order_relaxed);
			}
			if (forgotten) continue;
			// Samples and maps are handed over by their pointer, which costs a frame nothing.
			budget.Spend(content.Samples != nullptr || content.Planet != nullptr ? 0 : content.Bytes());
			give(content);
			given++;
		}
		engine::core::Metrics::Count("content.decoded", static_cast<double>(given));
		return given;
	}

	void ContentDecoder::Forget(engine::core::Name name) {
		for (Entry &entry : Entries)
			if (entry.Name == name) entry.Name = {};
	}

	bool ContentDecoder::Holds(engine::core::Name name) const {
		return name.IsValid() && std::ranges::find(Entries, name, &Entry::Name) != Entries.end();
	}

	void ContentDecoder::EachName(const std::function<void(engine::core::Name)> &visit) const {
		for (const Entry &entry : Entries)
			if (entry.Name.IsValid()) visit(entry.Name);
	}

	size_t ContentDecoder::Waiting() const {
		return static_cast<size_t>(std::ranges::count_if(Entries, [](const Entry &entry) {
			return entry.Name.IsValid();
		}));
	}
}
