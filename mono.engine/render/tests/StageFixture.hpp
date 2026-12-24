#pragma once

// A small scene of flat panels drawn by a whole frame document on a real device,
// with any of its half float images read back. For the nodes whose picture is
// the thing under test.

#include "RenderFixture.hpp"
#include "resources/ResourceImageQueue.hpp"

#include <engine/graph/PipelineDocument.hpp>

#include <glm/common.hpp>
#include <glm/exponential.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/packing.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

namespace engine::render::test {

	// Turns a panel, which faces +Z, to face up.
	inline const glm::quat UPWARDS = glm::angleAxis(-std::numbers::pi_v<float> / 2, glm::vec3(1, 0, 0));

	// A capture node for the end of a document, which `Stage::Capture` names.
	inline std::string ExportNode(std::string_view node, std::string_view image) {
		return "node \"" + std::string(node) + "\" \"capture\" frame\nreads \"" + std::string(image) +
			   "\" \"source\"\nset \"capture.mode\" \"every-frame\"\n";
	}

	// Puts lines before the frame's output, with the view's own nodes.
	inline std::string BeforeOutput(std::string text, std::string_view lines) {
		const size_t output = text.find("node \"output\"");
		REQUIRE(output != std::string::npos);
		return text.insert(output, lines);
	}

	// Builds a document the way a saved one arrives: read, written and read again.
	inline graph::RenderGraph BuildFrame(const std::string &text) {
		graph::PipelineDocument document, again;
		core::Name offender;
		REQUIRE(graph::Read(text, document, offender) == graph::PipelineDocumentStatus::Ok);
		REQUIRE(graph::Read(graph::Write(document), again, offender) == graph::PipelineDocumentStatus::Ok);
		graph::RenderGraph graph;
		const graph::PipelineDocumentStatus built = graph::Build(again, graph, offender);
		INFO(offender.Text());
		REQUIRE(built == graph::PipelineDocumentStatus::Ok);
		return graph;
	}

	// A frame the engine ships, by its profile's name, with its last HDR image as `image-export`.
	// `settings` follow its last node, so they are for that one or name their own.
	inline std::string Preset(const char *name, std::string_view settings = {}) {
		const graph::PipelineDocument *document = graph::BuiltinFrame(core::Name(name));
		REQUIRE(document != nullptr);
		return graph::Write(*document) + std::string(settings) + ExportNode("image-export", "upscaled");
	}

	// The default frame, the same way.
	inline std::string Raster() {
		return graph::Write(graph::DefaultPbrDocument()) + ExportNode("image-export", "wormholed");
	}

	struct HdrImage {
		uint32_t Width = 0, Height = 0;
		std::vector<glm::vec4> Pixels;
		glm::vec3 At(uint32_t x, uint32_t y) const {
			return Pixels[size_t(y) * Width + x];
		}

		// Writes `name`.ppm, as displayed, into the folder `ATOMIC_STAGE_SHOTS` names, for
		// somebody to look at. Does nothing without it.
		void Save(std::string name) const {
			const char *const folder = std::getenv("ATOMIC_STAGE_SHOTS");
			if (folder == nullptr) return;
			std::ranges::replace(name, ' ', '-');
			std::ofstream out(std::string(folder) + "/" + name + ".ppm", std::ios::binary);
			out << "P6\n" << Width << " " << Height << "\n255\n";
			for (const glm::vec4 &pixel : Pixels)
				for (int channel = 0; channel < 3; ++channel)
					out.put(
						char(std::lround(
							std::pow(std::clamp(pixel[channel], 0.0f, 1.0f), 1.0f / 2.2f) * 255.0f
						))
					);
		}
	};

	// Root mean square error of the displayed value over the pixels `counts` picks.
	inline float DisplayError(
		const HdrImage &image,
		const HdrImage &truth,
		const std::function<bool(uint32_t, uint32_t)> &counts = [](uint32_t, uint32_t) { return true; }
	) {
		REQUIRE(image.Width == truth.Width);
		REQUIRE(image.Height == truth.Height);
		const auto shown = [](glm::vec3 light) {
			return glm::pow(glm::clamp(light, glm::vec3(0.0f), glm::vec3(1.0f)), glm::vec3(1.0f / 2.2f));
		};
		double sum = 0.0;
		size_t count = 0;
		for (uint32_t y = 0; y < image.Height; ++y)
			for (uint32_t x = 0; x < image.Width; ++x) {
				if (!counts(x, y)) continue;
				const glm::vec3 apart = shown(image.At(x, y)) - shown(truth.At(x, y));
				sum += glm::dot(apart, apart) / 3.0f;
				++count;
			}
		REQUIRE(count > 0);
		return static_cast<float>(std::sqrt(sum / double(count)));
	}

	struct Stage {
		FixtureDevice Fixture;
		SceneTarget Target;
		render::View View;
		std::vector<scene::DrawInstance> Rows;
		std::vector<SceneLight> Lights;
		// Draws world interface over the scene, or null.
		FrameOverlayHook *Interface = nullptr;

		Stage(uint32_t width, uint32_t height) : Target{width, height} {
			Fixture.Initialise();
			assets::TextureData white;
			white.Width = white.Height = 1;
			white.Format = assets::TextureFormat::RGBA8;
			white.Pixels.assign(4, std::byte{255});
			REQUIRE(Fixture.Render.AddTexture(core::Name("stage.white"), white));
			white.Pixels.assign(4, std::byte{0});
			REQUIRE(Fixture.Render.AddTexture(core::Name("stage.black"), white));
			assets::MeshData panel;
			panel.Vertices = {
				{{-0.5f, -0.5f, 0}, {0, 0, 1}, {0, 1}},
				{{0.5f, -0.5f, 0}, {0, 0, 1}, {1, 1}},
				{{0.5f, 0.5f, 0}, {0, 0, 1}, {1, 0}},
				{{-0.5f, 0.5f, 0}, {0, 0, 1}, {0, 0}}
			};
			panel.Indices = {0, 1, 2, 0, 2, 3};
			panel.ComputeBounds();
			REQUIRE(Fixture.Render.AddMesh(core::Name("stage.panel"), panel));
			View.World = 73;
			View.WorldName = core::Name("world:stage");
			View.Target = &Target;
			View.Pipeline = core::Name("stage");
			View.OverrideLighting = true;
			View.Camera.FieldOfViewRadians = std::numbers::pi_v<float> / 2;
			View.Lighting.Ambient = View.Lighting.OutdoorAmbient = View.Lighting.Direct = {0, 0, 0};
		}

		void Use(const std::string &document) {
			REQUIRE(Fixture.Render.SetPipeline(View.Pipeline, BuildFrame(document)));
		}

		scene::DrawInstance &Add(glm::vec3 at, glm::quat turn, glm::vec2 size, core::Color3 colour) {
			scene::DrawInstance row;
			row.Source = Rows.size() + 1;
			row.Mesh = core::Name("stage.panel");
			row.Texture = core::Name("stage.white");
			row.Frame = core::CFrame({at.x, at.y, at.z}, turn);
			row.HalfExtent = {size.x * 0.5f, size.y * 0.5f, 0.5f};
			row.Tint = colour;
			row.SpecularFactor = 0;
			return Rows.emplace_back(row);
		}

		// @param damaged Whether the scene is said to have changed.
		FrameResult Draw(bool damaged = true) {
			View.Instances = Rows;
			View.Lights = Lights;
			View.Damage.Scene = damaged;
			OverlayImage overlay;
			return Fixture.Render.Render(std::span(&View, 1), overlay, Interface, false);
		}

		// Draws one more frame and reads the image a capture node reads: half floats, or bytes in
		// every channel.
		HdrImage Capture(const char *node) {
			const uint64_t token =
				QueueResourceImage(Fixture.Render, View.Pipeline, core::Name(node), View.Slot);
			REQUIRE(token != 0);
			Draw();
			for (int tries = 0; tries < 10000; ++tries) {
				const auto captured = TakeResourceImage(Fixture.Render, token);
				if (!captured) {
					SDL_Delay(1);
					continue;
				}
				REQUIRE(captured->Status == ResourceImageStatus::Ok);
				HdrImage image{captured->Width, captured->Height, {}};
				if (captured->Format == ResourceImageFormat::R8_UNorm) {
					for (uint32_t y = 0; y < image.Height; ++y)
						for (uint32_t x = 0; x < image.Width; ++x)
							image.Pixels.emplace_back(
								std::to_integer<int>(captured->Pixels[y * captured->RowStride + x]) / 255.0f
							);
					return image;
				}
				// Four halves a pixel, or two for a motion image.
				const size_t words = captured->Format == ResourceImageFormat::RG16_Float ? 1 : 2;
				for (uint32_t y = 0; y < image.Height; ++y)
					for (uint32_t x = 0; x < image.Width; ++x) {
						uint32_t pairs[2]{};
						std::memcpy(
							pairs, &captured->Pixels[y * captured->RowStride + x * words * 4], words * 4
						);
						image.Pixels.emplace_back(
							glm::unpackHalf2x16(pairs[0]), glm::unpackHalf2x16(pairs[1])
						);
					}
				return image;
			}
			FAIL("no capture of " << node);
			return {};
		}
	};
}
