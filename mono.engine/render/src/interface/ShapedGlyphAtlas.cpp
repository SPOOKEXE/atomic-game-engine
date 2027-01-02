#include <engine/render/interface/ShapedGlyphAtlas.hpp>

#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <cmath>

namespace engine::render {

	namespace {
		// One library for the process, and never closed. An atlas keeps faces
		// open, and one held by a static (`GuiPainter`'s glyph caches) closes
		// them during exit, after a static library here would already be gone.
		FT_Library FreeType() {
			static const FT_Library library = [] {
				FT_Library opened = nullptr;
				FT_Init_FreeType(&opened);
				return opened;
			}();
			return library;
		}
	}

	ShapedGlyphAtlas::ShapedGlyphAtlas(float pixelSize, uint16_t maximumPages)
		: PixelSize(pixelSize), MaximumPages(maximumPages) {}

	void ShapedGlyphAtlas::FaceCloser::operator()(FT_FaceRec_ *face) const {
		FT_Done_Face(face);
	}

	// The named package face at that raster size, opened on first use and kept
	// open. Faces are dropped when a package with another signature arrives, and
	// one is reopened when its bytes moved. Null when the face is missing or its
	// bytes or size do not load.
	FT_FaceRec_ *
	ShapedGlyphAtlas::Face(const gui::FontPackage &package, core::Name name, uint16_t pixelSize) {
		if (FacePackage != package.Signature()) {
			Faces.clear();
			FacePackage = package.Signature();
		}
		const auto definition = std::find_if(
			package.Faces().begin(), package.Faces().end(), [name](const gui::FontPackageFace &candidate) {
				return candidate.Name == name;
			}
		);
		if (definition == package.Faces().end() || FreeType() == nullptr) return nullptr;
		auto open = std::find_if(Faces.begin(), Faces.end(), [name](const OpenFace &face) {
			return face.Name == name;
		});
		if (open != Faces.end() &&
			(open->Bytes != definition->Bytes.data() || open->Size != definition->Bytes.size())) {
			Faces.erase(open);
			open = Faces.end();
		}
		if (open == Faces.end()) {
			FT_Face opened = nullptr;
			if (FT_New_Memory_Face(
					FreeType(),
					reinterpret_cast<const FT_Byte *>(definition->Bytes.data()),
					static_cast<FT_Long>(definition->Bytes.size()),
					0,
					&opened
				) != 0) {
				return nullptr;
			}
			Faces.push_back(
				OpenFace{
					.Name = name,
					.Bytes = definition->Bytes.data(),
					.Size = definition->Bytes.size(),
					.PixelSize = 0,
					.Face = std::unique_ptr<FT_FaceRec_, FaceCloser>(opened),
				}
			);
			open = Faces.end() - 1;
		}
		if (open->PixelSize != pixelSize) {
			FT_FaceRec_ &face = *open->Face;
			const FT_F26Dot6 em = gui::EmForLine(
				face.units_per_EM, face.ascender, face.descender, static_cast<float>(pixelSize)
			);
			if (FT_Set_Char_Size(&face, 0, em, 72, 72) != 0) {
				open->PixelSize = 0;
				return nullptr;
			}
			open->PixelSize = pixelSize;
		}
		return open->Face.get();
	}

	size_t ShapedGlyphAtlas::KeyHash::operator()(const Key &key) const {
		return (static_cast<size_t>(key.Face.Id()) * 1315423911u + key.Index) * 257u + key.PixelSize;
	}

	ShapedGlyphAtlas::Page *ShapedGlyphAtlas::AllocatePage(uint64_t use) {
		if (Pages.size() < MaximumPages) {
			Pages.push_back(
				Page{
					.Pixels = std::vector<uint8_t>(static_cast<size_t>(PAGE_EXTENT) * PAGE_EXTENT),
					.Keys = {},
					.Shelves = {}
				}
			);
			Pages.back().LastUse = use;
			Pages.back().Revision = Pages.back().Tenancy = ++Revisions;
			PackingPage = static_cast<uint16_t>(Pages.size() - 1);
			return &Pages.back();
		}
		auto victim =
			std::min_element(Pages.begin(), Pages.end(), [use](const Page &left, const Page &right) {
				const uint64_t leftAge = left.LastUse == use ? UINT64_MAX : left.LastUse;
				const uint64_t rightAge = right.LastUse == use ? UINT64_MAX : right.LastUse;
				return leftAge < rightAge;
			});
		// A page referenced by this draw list cannot be replaced until its
		// vertices have been consumed. Drop excess glyphs locally at the cap.
		if (victim->LastUse == use) return nullptr;
		for (const Key &key : victim->Keys)
			Entries.erase(key);
		*victim = Page{
			.Pixels = std::vector<uint8_t>(static_cast<size_t>(PAGE_EXTENT) * PAGE_EXTENT),
			.LastUse = use,
			.Revision = ++Revisions,
			.Tenancy = Revisions,
			.Keys = {},
			.Shelves = {}
		};
		PackingPage = static_cast<uint16_t>(victim - Pages.begin());
		return &*victim;
	}

	std::vector<ShapedAtlasGlyph> ShapedGlyphAtlas::Resolve(
		const gui::FontPackage &package,
		std::span<const gui::ShapedGlyph> glyphs,
		uint64_t use,
		float pixelSize,
		float density
	) {
		std::vector<ShapedAtlasGlyph> resolved;
		resolved.reserve(glyphs.size());
		const float requested = pixelSize > 0.0f ? pixelSize : PixelSize;
		if (!std::isfinite(requested) || requested <= 0.0f || requested > gui::MAXIMUM_SHAPED_PIXEL_SIZE) {
			return resolved;
		}
		for (const gui::ShapedGlyph &shaped : glyphs) {
			const float glyphSize = shaped.PixelSize > 0.0f ? shaped.PixelSize : requested;
			if (!std::isfinite(glyphSize) || glyphSize > gui::MAXIMUM_SHAPED_PIXEL_SIZE) {
				resolved.push_back({});
				continue;
			}
			const float dense = glyphSize > 0.0f && std::isfinite(density)
									? std::max(std::min(density, MAXIMUM_DENSE_SIZE / glyphSize), 1.0f)
									: 1.0f;
			const uint16_t rasterSize = static_cast<uint16_t>(std::lround(glyphSize * dense));
			if (rasterSize == 0) {
				resolved.push_back({});
				continue;
			}
			const Key key{shaped.Face, shaped.Index, rasterSize};
			if (const auto found = Entries.find(key); found != Entries.end()) {
				Pages[found->second.Page].LastUse = use;
				resolved.push_back(found->second.Glyph);
				resolved.back().Density = dense;
				continue;
			}
			if (Blanks.contains(key)) {
				resolved.push_back({});
				continue;
			}
			FT_Face face = Face(package, shaped.Face, rasterSize);
			if (face == nullptr) {
				resolved.push_back({});
				continue;
			}
			// A glyph that does not load or draws no coverage resolves to nothing
			// for as long as its face bytes are the same, so it is remembered.
			const bool loaded = FT_Load_Glyph(face, shaped.Index, FT_LOAD_RENDER) == 0;
			const FT_Bitmap &bitmap = face->glyph->bitmap;
			if (!loaded || bitmap.width == 0 || bitmap.rows == 0 || bitmap.buffer == nullptr ||
				bitmap.pixel_mode != FT_PIXEL_MODE_GRAY || bitmap.width > PAGE_EXTENT - 2 ||
				bitmap.rows > PAGE_EXTENT - 2 || std::abs(bitmap.pitch) < static_cast<int>(bitmap.width)) {
				if (Blanks.size() == MAXIMUM_BLANKS) Blanks.clear();
				Blanks.insert(key);
				resolved.push_back({});
				continue;
			}
			const uint16_t width = static_cast<uint16_t>(bitmap.width);
			const uint16_t height = static_cast<uint16_t>(bitmap.rows);
			Page *page = PackingPage < Pages.size() ? &Pages[PackingPage] : AllocatePage(use);
			if (page == nullptr) {
				resolved.push_back({});
				continue;
			}
			if (page->NextX + width + 1 > PAGE_EXTENT) {
				page->NextX = 1;
				page->NextY = static_cast<uint16_t>(page->NextY + page->RowHeight + 1);
				page->RowHeight = 0;
			}
			if (page->NextY + height + 1 > PAGE_EXTENT) page = AllocatePage(use);
			if (page == nullptr) {
				resolved.push_back({});
				continue;
			}
			const uint16_t pageIndex = static_cast<uint16_t>(page - Pages.data());
			for (uint16_t row = 0; row < height; row++) {
				const size_t sourceRow = bitmap.pitch >= 0 ? row : height - 1 - row;
				std::copy_n(
					bitmap.buffer + sourceRow * static_cast<size_t>(std::abs(bitmap.pitch)),
					width,
					page->Pixels.data() + static_cast<size_t>(page->NextY + row) * PAGE_EXTENT + page->NextX
				);
			}
			ShapedAtlasGlyph glyph{
				pageIndex,
				page->NextX,
				page->NextY,
				width,
				height,
				static_cast<float>(face->glyph->bitmap_left),
				static_cast<float>(-face->glyph->bitmap_top),
				true
			};
			page->NextX = static_cast<uint16_t>(page->NextX + width + 1);
			page->RowHeight = std::max(page->RowHeight, height);
			page->LastUse = use;
			page->Revision = ++Revisions;
			if (page->Shelves.empty() || page->Shelves.back().Top != page->NextY)
				page->Shelves.push_back({.Top = page->NextY});
			page->Shelves.back().Revision = page->Revision;
			page->Keys.push_back(key);
			Entries.emplace(key, Entry{glyph, pageIndex});
			resolved.push_back(glyph);
			resolved.back().Density = dense;
		}
		return resolved;
	}

	uint16_t ShapedGlyphAtlas::PageCount() const {
		return static_cast<uint16_t>(Pages.size());
	}
	const std::vector<uint8_t> &ShapedGlyphAtlas::Coverage(uint16_t page) const {
		static const std::vector<uint8_t> empty;
		return page < Pages.size() ? Pages[page].Pixels : empty;
	}

	uint64_t ShapedGlyphAtlas::Revision(uint16_t page) const {
		return page < Pages.size() ? Pages[page].Revision : 0;
	}

	uint64_t ShapedGlyphAtlas::Tenancy(uint16_t page) const {
		return page < Pages.size() ? Pages[page].Tenancy : 0;
	}

	ShapedGlyphAtlas::Rows ShapedGlyphAtlas::WrittenSince(uint16_t page, uint64_t revision) const {
		if (page >= Pages.size() || Pages[page].Revision == revision) return {};
		const Page &held = Pages[page];
		if (held.Tenancy > revision) return {0, PAGE_EXTENT};
		const auto first =
			std::ranges::find_if(held.Shelves, [&](const Shelf &shelf) { return shelf.Revision > revision; });
		if (first == held.Shelves.end()) return {};
		return {first->Top, static_cast<uint16_t>(held.NextY + held.RowHeight)};
	}

	void ShapedGlyphAtlas::Touch(uint16_t page, uint64_t use) {
		if (page < Pages.size()) Pages[page].LastUse = use;
	}

	void ShapedGlyphAtlas::Clear() {
		Pages.clear();
		Entries.clear();
		Blanks.clear();
		Faces.clear();
		FacePackage = 0;
		PackingPage = UINT16_MAX;
	}
}
