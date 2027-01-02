#pragma once

// Bounded coverage pages for glyph identities emitted by gui::ShapeText.
//
// This cache only rasterizes and packs. Placement stays the shaped glyph's X,
// Y and advances, so an atlas miss never becomes a second text measurement.
// A full page is evicted as one unit, which makes residency fixed and avoids a
// fragmented free-list that could grow without bound. Glyphs that draw no
// coverage (spaces and other blanks) are remembered apart from the pages, and
// each face stays open between misses while its package's bytes are the same.

#include <engine/gui/ShapedText.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct FT_FaceRec_;

namespace engine::render {

	// Packed coverage location for one shaped glyph.
	struct ShapedAtlasGlyph {
		uint16_t Page = 0;	  // Coverage page index.
		uint16_t X = 0;		  // Left pixel coordinate.
		uint16_t Y = 0;		  // Top pixel coordinate.
		uint16_t Width = 0;	  // Coverage width in pixels.
		uint16_t Height = 0;  // Coverage height in pixels.
		float OffsetX = 0.0f; // Raster offset along X.
		float OffsetY = 0.0f; // Raster offset along Y.
		bool Present = false; // Whether coverage was packed.
		float Density = 1.0f; // Coverage pixels per pixel of the text's own size.
		// Compares the packed glyph location and raster offsets.
		bool operator==(const ShapedAtlasGlyph &) const = default;
	};

	// Bounded coverage atlas for shaped text glyphs.
	class ShapedGlyphAtlas {
	  public:
		static constexpr uint16_t PAGE_EXTENT = 1024; // Page width and height in pixels.
		static constexpr uint16_t MAXIMUM_PAGES = 4;  // Maximum resident pages unless asked for more.

		// The em size past which a dense screen's text is enlarged rather than
		// rasterised at its own pixels, so a title does not fill the atlas.
		static constexpr float MAXIMUM_DENSE_SIZE = 192.0f;

		// Creates an atlas with its default raster size, which grows to `maximumPages`.
		explicit ShapedGlyphAtlas(float pixelSize, uint16_t maximumPages = MAXIMUM_PAGES);

		// Resolves each shaped glyph in order. `FontPackage` owns the bytes used
		// for rasterization and must outlive this call. `density` is how many target
		// pixels one pixel of the text covers; each glyph answers the one it got.
		std::vector<ShapedAtlasGlyph> Resolve(
			const gui::FontPackage &package,
			std::span<const gui::ShapedGlyph> glyphs,
			uint64_t use,
			float pixelSize = 0.0f,
			float density = 1.0f
		);

		// Returns resident coverage pages.
		uint16_t PageCount() const;
		// Returns one page's alpha coverage.
		const std::vector<uint8_t> &Coverage(uint16_t page) const;
		// Returns a stamp that changes whenever that page's coverage changes and
		// is never reused by this atlas, so an uploader can skip unchanged pages.
		// Zero for a page that does not exist.
		uint64_t Revision(uint16_t page) const;
		// Returns a stamp that changes only when that page is emptied for other
		// glyphs, so a mesh kept from an earlier frame can tell whether its glyphs
		// are still where it found them. Zero for a page that does not exist.
		uint64_t Tenancy(uint16_t page) const;
		// Rows of a page, `End` one past the last.
		struct Rows {
			uint16_t First = 0;
			uint16_t End = 0;
			bool operator==(const Rows &) const = default;
		};
		// Returns the rows of a page that hold everything written to it after it had
		// the stamp `revision`: all of them when it was emptied since, and none when it
		// has that stamp still. An uploader that sent the page then sends only these.
		Rows WrittenSince(uint16_t page, uint64_t revision) const;
		// Keeps a page from being emptied for the rest of `use`, as resolving one of
		// its glyphs does.
		void Touch(uint16_t page, uint64_t use);

		// Drops all coverage and open faces when the bytes behind a face identity
		// change. A face name alone cannot identify a rasterized glyph.
		void Clear();

	  private:
		struct Key {
			core::Name Face;
			uint32_t Index = 0;
			uint16_t PixelSize = 0;
			bool operator==(const Key &) const = default;
		};
		struct KeyHash {
			size_t operator()(const Key &key) const;
		};
		struct Entry {
			ShapedAtlasGlyph Glyph;
			uint16_t Page = 0;
		};
		// A row of glyphs, and the page's stamp after the last one was put in it.
		struct Shelf {
			uint16_t Top = 0;
			uint64_t Revision = 0;
		};
		struct Page {
			std::vector<uint8_t> Pixels;
			uint16_t NextX = 1;
			uint16_t NextY = 1;
			uint16_t RowHeight = 0;
			uint64_t LastUse = 0;
			uint64_t Revision = 0;
			uint64_t Tenancy = 0;
			std::vector<Key> Keys;
			// From the top down. Only the last one still takes glyphs.
			std::vector<Shelf> Shelves;
		};
		struct FaceCloser {
			void operator()(FT_FaceRec_ *face) const;
		};
		// One package face opened from its bytes, at the raster size it was last
		// set to. Bytes and Size tie it to the memory it reads.
		struct OpenFace {
			core::Name Name;
			const std::byte *Bytes = nullptr;
			size_t Size = 0;
			uint16_t PixelSize = 0;
			std::unique_ptr<FT_FaceRec_, FaceCloser> Face;
		};

		// Blank glyphs remembered before the set is emptied and refilled.
		static constexpr size_t MAXIMUM_BLANKS = 4096;

		Page *AllocatePage(uint64_t use);
		FT_FaceRec_ *Face(const gui::FontPackage &package, core::Name name, uint16_t pixelSize);
		float PixelSize;
		uint16_t MaximumPages;
		uint16_t PackingPage = UINT16_MAX;
		uint64_t Revisions = 0;
		std::vector<Page> Pages;
		std::unordered_map<Key, Entry, KeyHash> Entries;
		std::unordered_set<Key, KeyHash> Blanks;
		uint64_t FacePackage = 0;
		std::vector<OpenFace> Faces;
	};
}
