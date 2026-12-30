#pragma once

// Which pictures the face images of a stream name, kept from frame to frame.
//
// A world may have a hundred thousand images on faces and a few hundred pictures, most of
// them perhaps still on their way. Asked image by image, a view looks up the same names
// thousands of times to draw nothing. Here a picture is asked for once in a view, and a
// chunk with none at all is passed over as a whole.

#include <engine/core/Name.hpp>
#include <engine/effects/Ribbon.hpp>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::render {
	class FacePictures {
	  public:
		// Takes the images of a stream. Only chunks with a revision not seen here are read.
		//
		// @param images The runs that are face images, without those before and behind them.
		void Keep(std::span<const effects::RibbonRun> images, const effects::FaceImageStretch &faces) {
			// Names nothing uses any more are thrown out with all others, now and then.
			constexpr size_t MOST_NAMES = 1u << 16;
			if (Names.empty() || Names.size() > MOST_NAMES) {
				Names.assign(1, {});
				PlaceOf.clear();
				Revisions.clear();
			}
			const size_t chunks = faces.RunChunks.size();
			Revisions.resize(chunks, 0);
			OfChunk.resize(chunks);
			OfImage.resize(images.size());
			for (size_t chunk = 0; chunk < chunks; ++chunk) {
				const size_t first = chunk * effects::FACE_IMAGE_CHUNK;
				const size_t end = std::min(first + effects::FACE_IMAGE_CHUNK, images.size());
				const uint64_t revision = faces.RunChunks[chunk].Revision;
				if (revision != 0 && Revisions[chunk] == revision) continue;
				Revisions[chunk] = revision;
				std::vector<uint32_t> &named = OfChunk[chunk];
				named.clear();
				for (size_t image = first; image < end; ++image) {
					OfImage[image] = PlaceFor(images[image]);
					named.push_back(OfImage[image]);
				}
				std::sort(named.begin(), named.end());
				named.erase(std::unique(named.begin(), named.end()), named.end());
			}
			Answers.assign(Names.size(), UNASKED);
			Answers[0] = THERE;
		}

		// Whether any image of a chunk can be drawn.
		//
		// @param pictured `bool(core::Name)`, whether there is a picture of that name. It is
		//                 asked on any thread, and may be asked twice.
		// @threadsafe
		bool AnyOf(size_t chunk, const auto &pictured) {
			return std::ranges::any_of(OfChunk[chunk], [&](uint32_t name) { return Has(name, pictured); });
		}
		// Whether an image can be drawn. One that names no picture always is.
		// @threadsafe
		bool Of(size_t image, const auto &pictured) {
			return Has(OfImage[image], pictured);
		}

	  private:
		enum Answer : uint8_t { UNASKED, MISSING, THERE };

		uint32_t PlaceFor(const effects::RibbonRun &image) {
			if (!image.Texture.IsValid() || image.EyePull <= 0.0f) return 0;
			const auto [found, added] = PlaceOf.try_emplace(image.Texture.Id(), uint32_t(Names.size()));
			if (added) Names.push_back(image.Texture);
			return found->second;
		}
		bool Has(uint32_t name, const auto &pictured) {
			const std::atomic_ref answer(Answers[name]);
			uint8_t known = answer.load(std::memory_order_relaxed);
			if (known == UNASKED) {
				known = pictured(Names[name]) ? THERE : MISSING;
				answer.store(known, std::memory_order_relaxed);
			}
			return known == THERE;
		}

		// The first stands for no name, which always can be drawn.
		std::vector<core::Name> Names;
		std::unordered_map<uint32_t, uint32_t> PlaceOf;
		std::vector<uint8_t> Answers;
		std::vector<uint32_t> OfImage;
		std::vector<std::vector<uint32_t>> OfChunk;
		std::vector<uint64_t> Revisions;
	};
}
