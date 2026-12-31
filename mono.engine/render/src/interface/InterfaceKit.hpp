#pragma once

// What every interface pass of one renderer has in common: the fonts, the glyph
// atlases, the samplers and the pipelines.
//
// None of it depends on what a pass draws, and all of it takes long to make, so a
// pass for a world behind a doorway borrows it instead of making it again. The
// renderer keeps one for each window format and glyph size and closes it with the
// device. A pass that is still alive then finds `Device` null.
//
// Used only by the thread that owns the renderer.

#include "pipeline/TargetPipelines.hpp"

#include <engine/assets/ContentHash.hpp>
#include <engine/effects/InterfaceParticles.hpp>
#include <engine/gui/ShapedText.hpp>
#include <engine/render/interface/GlyphAtlas.hpp>
#include <engine/render/interface/ShapedGlyphAtlas.hpp>

#include <SDL3/SDL_gpu.h>

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace engine::render {

	// One fragment shader's pipelines: for the screen, and for canvases in the
	// world, in the window's format and in HDR, behind things and on top.
	struct InterfacePipelines {
		SDL_GPUGraphicsPipeline *Screen = nullptr;
		SDL_GPUGraphicsPipeline *Spatial = nullptr;
		SDL_GPUGraphicsPipeline *SpatialTop = nullptr;
		SDL_GPUGraphicsPipeline *HdrSpatial = nullptr;
		SDL_GPUGraphicsPipeline *HdrSpatialTop = nullptr;
		SDL_GPUGraphicsPipeline *HdrCapture = nullptr;
	};

	class InterfaceKit : public std::enable_shared_from_this<InterfaceKit> {
	  public:
		// @param device    The renderer's device.
		// @param format    The window's format, which the pipelines are built for.
		// @param pixelSize The em size the glyphs are baked at.
		// @param fonts     The package text is shaped with, shared with the renderer's
		//                  other kits. Null starts a new and empty one.
		// @return Null when a shader, a pipeline, a sampler or the atlas failed. The
		//         log says which.
		static std::shared_ptr<InterfaceKit> Create(
			SDL_GPUDevice *device,
			SDL_GPUTextureFormat format,
			float pixelSize,
			std::shared_ptr<gui::FontPackage> fonts = nullptr
		);

		InterfaceKit() = default;
		~InterfaceKit() {
			Close();
		}
		InterfaceKit(const InterfaceKit &) = delete;
		InterfaceKit &operator=(const InterfaceKit &) = delete;

		// Releases everything while the device is still there.
		void Close();

		// The pipelines of `interface.frag` with this blend, built when first asked
		// for. Null when the device refuses them.
		const InterfacePipelines *Blend(effects::ParticleBlend blend);

		// The pipelines of an authored fragment shader, one set for every pass that
		// uses the same code. They go when the last pass lets go of them.
		//
		// @param name Names the shader in the log.
		std::shared_ptr<const InterfacePipelines>
		Variant(const assets::ContentHash &code, std::span<const uint32_t> spirv, std::string_view name);

		// The glyphs of shaped text, after dropping those of a package that has been
		// replaced.
		ShapedGlyphAtlas &ShapedGlyphs();
		// Sends the pages of shaped glyphs that changed to the device, ahead of the
		// frame that is being recorded: a frame that is given up must not take glyphs
		// with it that other passes count on.
		//
		// @param bytes Raised by what was sent.
		bool UploadShapedGlyphs(uint64_t &bytes);
		// Null for a page that was never sent.
		SDL_GPUTexture *ShapedPage(uint16_t page) const {
			return page < ShapedPages.size() ? ShapedPages[page].Texture : nullptr;
		}

		SDL_GPUDevice *Device = nullptr;
		SDL_GPUTextureFormat Format = SDL_GPU_TEXTUREFORMAT_INVALID;
		TargetPipelines Graphics;
		GlyphAtlas Glyphs;
		// Null when no typeface could be read.
		SDL_GPUTexture *AtlasTexture = nullptr;
		SDL_GPUSampler *Sampler = nullptr;
		// The nearest-filter twin, for `gui::ResampleMode::Pixelated`.
		SDL_GPUSampler *PixelSampler = nullptr;
		std::shared_ptr<gui::FontPackage> Fonts;
		// Stamps the glyph pages a frame draws from. What one pass of a frame draws
		// may not be emptied for another, so it moves on once a frame.
		uint64_t Frame = 1;

	  private:
		// Every world's text shares them, so there may be more than one pass needs.
		static constexpr uint16_t MAXIMUM_SHAPED_PAGES = 2 * ShapedGlyphAtlas::MAXIMUM_PAGES;
		struct SentPage {
			SDL_GPUTexture *Texture = nullptr;
			uint64_t Revision = 0;
		};
		bool SendShapedPage(SDL_GPUCopyPass *copy, uint16_t page, uint64_t &bytes);

		bool Open(SDL_GPUDevice *device, SDL_GPUTextureFormat format, float pixelSize);
		bool UploadAtlas();
		// Builds all or nothing, and takes the fragment shader either way.
		bool Build(SDL_GPUShader *fragment, effects::ParticleBlend blend, InterfacePipelines &out);
		void Release(const InterfacePipelines &set);

		// By `ParticleBlend`. The first draws everything but particles.
		std::array<InterfacePipelines, 3> Blends;
		ShapedGlyphAtlas Shaped{16.0f, MAXIMUM_SHAPED_PAGES};
		uint64_t ShapedFonts = 0; // The signature of the package `Shaped` was drawn from.
		std::vector<SentPage> ShapedPages;
		std::map<assets::ContentHash, std::weak_ptr<const InterfacePipelines>> Variants;
	};
}
