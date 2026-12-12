#include "TextShapeCache.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <span>
#include <string>
#include <unordered_map>

namespace engine::gui::detail {

	namespace {
		// About a screen of distinct labels several times over.
		constexpr size_t CAPACITY = 8192;

		template <class Value> struct Cache {
			uint64_t Package = 0;
			std::unordered_map<std::string, Value> Entries;

			// Forgets everything for a new package or when full.
			void Prepare(uint64_t signature) {
				if (Package != signature || Entries.size() >= CAPACITY) {
					Entries.clear();
					Package = signature;
				}
			}
		};

		template <class T> void Append(std::string &key, T value) {
			char bytes[sizeof(T)];
			std::memcpy(bytes, &value, sizeof(T));
			key.append(bytes, sizeof(T));
		}

		// The count goes first, so a feature cannot read as text.
		void AppendFeatures(std::string &key, std::span<const TextFeature> features) {
			Append(key, static_cast<uint8_t>(std::min(features.size(), MAXIMUM_TEXT_FEATURES)));
			for (const TextFeature &feature :
				 features.first(std::min(features.size(), MAXIMUM_TEXT_FEATURES))) {
				Append(key, feature.Tag);
				Append(key, feature.Value);
			}
		}
	}

	ShapedText LayoutTextCached(
		const FontPackage &package,
		const TextShapeRequest &request,
		float width,
		bool wrapped,
		TextTruncate truncate,
		float lineHeight
	) {
		thread_local Cache<ShapedText> cache;
		cache.Prepare(package.Signature());
		std::string key;
		key.reserve(request.Text.size() + 24);
		Append(key, static_cast<uint8_t>(request.Role));
		Append(key, static_cast<uint8_t>(request.Direction));
		Append(key, request.PixelSize);
		Append(key, width);
		Append(key, wrapped);
		Append(key, static_cast<uint8_t>(truncate));
		Append(key, lineHeight);
		AppendFeatures(key, request.Features);
		key.append(request.Text);
		if (const auto found = cache.Entries.find(key); found != cache.Entries.end()) {
			return found->second;
		}
		ShapedText shaped = LayoutText(package, request, width, wrapped, truncate, lineHeight);
		cache.Entries.emplace(std::move(key), shaped);
		return shaped;
	}

	float ShapedAdvanceCached(const FontPackage &package, const TextShapeRequest &request) {
		thread_local Cache<float> cache;
		cache.Prepare(package.Signature());
		std::string key;
		key.reserve(request.Text.size() + 8);
		Append(key, static_cast<uint8_t>(request.Role));
		Append(key, static_cast<uint8_t>(request.Direction));
		Append(key, request.PixelSize);
		AppendFeatures(key, request.Features);
		key.append(request.Text);
		if (const auto found = cache.Entries.find(key); found != cache.Entries.end()) {
			return found->second;
		}
		const ShapedText shaped = ShapeText(package, request);
		const float advance = shaped.Status == TextShapeStatus::Ok ? shaped.Advance : 0.0f;
		cache.Entries.emplace(std::move(key), advance);
		return advance;
	}
}
