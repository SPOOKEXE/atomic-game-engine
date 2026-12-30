#include "RenderSettings.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "compute/ImageGraphFusion.hpp"
#include "compute/ImageGraphGpu.hpp"
#include "resources/DeviceShaders.hpp"
#include "resources/ShaderPrograms.hpp"

#include <engine/assets/WorkLog.hpp>
#include <engine/core/Clock.hpp>
#include <engine/core/Config.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/GpuFrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/imagegraph/Channels.hpp>
#include <engine/imagegraph/Kernels.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/compute/ImageGraph.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <limits>
#include <numbers>

namespace engine::render {
	namespace imagegraph_gpu_detail {
		uint64_t Key(core::Name owner, core::Name name) {
			return (uint64_t(owner.Id()) << 32) | name.Id();
		}
		bool Refuse(imagegraph::Diagnostic &diagnostic, std::string_view node, std::string_view message) {
			diagnostic = {std::string(node.substr(0, 128)), std::string(message.substr(0, 4096))};
			core::Metrics::Count("render.imagegraph.refusals", 1);
			return false;
		}
		uint64_t Fold(uint64_t signature, uint64_t word) {
			return (signature ^ word) * 1099511628211ull;
		}
		uint64_t Text(uint64_t signature, std::string_view text) {
			for (unsigned char character : text)
				signature = Fold(signature, character);
			return Fold(signature, text.size());
		}
		uint64_t Signature(const imagegraph::Node &node) {
			uint64_t signature = Fold(14695981039346656037ull, imagegraph::Fingerprint(node.Value));
			for (const std::string &input : node.Inputs)
				signature = Text(signature, input);
			return signature;
		}
		const ImageGraphSourceBinding *
		SourceBinding(const ImageGraphGpuDocument &graph, const imagegraph::Source &source) {
			const auto found =
				std::find_if(graph.Sources.begin(), graph.Sources.end(), [&](const auto &binding) {
					return binding.Path == source.Path && binding.Interpretation == source.Interpretation;
				});
			return found == graph.Sources.end() ? nullptr : &*found;
		}
		uint64_t GeometrySignature(const imagegraph::Document &document) {
			uint64_t signature = Fold(14695981039346656037ull, static_cast<uint64_t>(document.Storage));
			for (const auto &node : document.Nodes) {
				signature = Text(Text(signature, node.Id), imagegraph::Kind(node.Value));
				// Kinds after blend size their extent or work from several properties.
				if (node.Value.index() > 6) signature = Fold(signature, imagegraph::Fingerprint(node.Value));
				for (const auto &input : node.Inputs)
					signature = Text(signature, input);
				std::visit(
					[&](const auto &value) {
						using T = std::decay_t<decltype(value)>;
						if constexpr (std::is_same_v<T, imagegraph::Solid> ||
									  std::is_same_v<T, imagegraph::Resize> ||
									  std::is_same_v<T, imagegraph::Crop> ||
									  std::is_same_v<T, imagegraph::Transform>)
							signature = Fold(Fold(signature, value.Width), value.Height);
						// Filter changes alter the admitted pixel-work bound.
						if constexpr (std::is_same_v<T, imagegraph::Resize> ||
									  std::is_same_v<T, imagegraph::Transform>)
							signature = Fold(signature, static_cast<uint64_t>(value.Filter));
					},
					node.Value
				);
			}
			return signature;
		}
		// Beside a kind's options in Control[3] (noise, voronoi, normal map,
		// warp): the node is seamless. Mirrors SEAMLESS in imagegraph-kinds.glsl.
		constexpr uint32_t SEAMLESS_BIT = 256;

		bool OneChannel(assets::TextureFormat format) {
			return format == assets::TextureFormat::R8 || format == assets::TextureFormat::R16_FLOAT ||
				   format == assets::TextureFormat::R32_FLOAT;
		}
		// Whether a source node puts sampled colour back into sRGB.
		bool EncodesSource(assets::TextureFormat format, imagegraph::SourceInterpretation interpretation) {
			return format == assets::TextureFormat::RGBA8 || format == assets::TextureFormat::RGBA4_SRGB ||
				   interpretation == imagegraph::SourceInterpretation::Colour;
		}
		// Channels of a source node's image, given those of the texture it reads.
		core::ChannelLayout SourceLayout(
			assets::TextureFormat format,
			imagegraph::SourceInterpretation interpretation,
			const core::ChannelLayout &texture
		) {
			if (OneChannel(format))
				return interpretation == imagegraph::SourceInterpretation::Data ? core::ChannelLayout::Red()
																				: core::ChannelLayout::Grey();
			if (!EncodesSource(format, interpretation) || texture.From[3] < 0) return texture;
			// Encoding changes colour and leaves alpha, so alpha no longer repeats a colour.
			constexpr int ALPHA = 4;
			return core::ChannelLayout::FromTags(
				std::array<int, 4>{texture.From[0], texture.From[1], texture.From[2], ALPHA}
			);
		}

		bool FloatCoordinate(double value) {
			return std::isfinite(value) && std::abs(value) <= std::numeric_limits<float>::max() &&
				   (value == 0 || std::abs(value) >= std::numeric_limits<float>::denorm_min());
		}
		bool Uniforms(
			const imagegraph::Node &node,
			const imagegraph::ImageExtent &extent,
			const imagegraph::ImageExtent &input,
			assets::TextureFormat sourceFormat,
			ImageGraphGpuUniforms &out,
			imagegraph::Diagnostic &diagnostic
		) {
			out = {};
			out.Control[0] = static_cast<uint32_t>(node.Value.index());
			out.Extents = {
				static_cast<int32_t>(extent.Width),
				static_cast<int32_t>(extent.Height),
				static_cast<int32_t>(input.Width),
				static_cast<int32_t>(input.Height)
			};
			return std::visit(
				[&](const auto &value) {
					using T = std::decay_t<decltype(value)>;
					if constexpr (std::is_same_v<T, imagegraph::Source>) {
						out.Control[2] = EncodesSource(sourceFormat, value.Interpretation);
						// An R8 texture samples as grey, but numeric imports read the missing
						// green and blue of every one-channel asset as zero.
						if (OneChannel(sourceFormat))
							out.Control[2] |=
								value.Interpretation == imagegraph::SourceInterpretation::Data ? 4u : 2u;
					}
					if constexpr (std::is_same_v<T, imagegraph::Solid>)
						for (size_t channel = 0; channel < 4; ++channel)
							out.Colour[channel] = value.Colour[channel];
					if constexpr (std::is_same_v<T, imagegraph::Crop>) out.Region = {value.X, value.Y, 0, 0};
					if constexpr (std::is_same_v<T, imagegraph::Flip>)
						out.Region = {value.Horizontal, value.Vertical, 0, 0};
					const int32_t present = node.Inputs.empty() ? 0 : 1;
					if constexpr (std::is_same_v<T, imagegraph::Blend>) {
						out.Parameters[2] = static_cast<float>(value.Opacity);
						out.Control[3] = static_cast<uint32_t>(value.Mode);
						out.Region = {0, node.Inputs.size() == 3, 0, 0};
					}
					if constexpr (std::is_same_v<T, imagegraph::Resize> ||
								  std::is_same_v<T, imagegraph::Transform> ||
								  std::is_same_v<T, imagegraph::Warp> ||
								  std::is_same_v<T, imagegraph::Lookup> ||
								  std::is_same_v<T, imagegraph::Project>)
						out.Control[1] = value.Filter == imagegraph::Sampling::Bilinear;
					// Generators read an optional Vector input of any size.
					const auto generator = [&](uint32_t seed) {
						out.Region = {
							static_cast<int32_t>(seed),
							present,
							static_cast<int32_t>(input.Width),
							static_cast<int32_t>(input.Height)
						};
					};
					if constexpr (std::is_same_v<T, imagegraph::Noise>) {
						out.Control[3] =
							static_cast<uint32_t>(value.Type) | (value.Seamless ? SEAMLESS_BIT : 0);
						out.Values[0] = {
							static_cast<float>(value.Scale),
							static_cast<float>(value.Octaves),
							static_cast<float>(value.Lacunarity),
							static_cast<float>(value.Gain)
						};
						out.Values[1] = {
							static_cast<float>(
								std::remainder(value.Degrees, 360.0) * std::numbers::pi / 180.0
							),
							static_cast<float>(value.Frequency),
							static_cast<float>(value.Bandwidth),
							static_cast<float>(value.Impulses)
						};
						generator(value.Seed);
					}
					if constexpr (std::is_same_v<T, imagegraph::Voronoi>) {
						out.Control[3] =
							static_cast<uint32_t>(value.Feature) | (value.Seamless ? SEAMLESS_BIT : 0);
						out.Values[0] = {
							static_cast<float>(value.Scale), static_cast<float>(value.Randomness), 0, 0
						};
						generator(value.Seed);
					}
					if constexpr (std::is_same_v<T, imagegraph::Gradient>) {
						out.Control[3] = static_cast<uint32_t>(value.Type);
						out.Values[0] = {
							static_cast<float>(value.StartX),
							static_cast<float>(value.StartY),
							static_cast<float>(value.EndX),
							static_cast<float>(value.EndY)
						};
						generator(0);
					}
					if constexpr (std::is_same_v<T, imagegraph::Wave>) {
						out.Control[3] =
							static_cast<uint32_t>(value.Type) | static_cast<uint32_t>(value.Profile) << 4;
						out.Values[0] = {
							static_cast<float>(value.Scale),
							static_cast<float>(
								std::remainder(value.Degrees, 360.0) * std::numbers::pi / 180.0
							),
							static_cast<float>(value.Phase),
							static_cast<float>(value.Distortion)
						};
						out.Values[1] = {
							static_cast<float>(value.DetailScale), static_cast<float>(value.Detail), 0, 0
						};
						generator(value.Seed);
					}
					if constexpr (std::is_same_v<T, imagegraph::Phasor>) {
						out.Control[3] =
							static_cast<uint32_t>(value.Profile) | (value.Seamless ? SEAMLESS_BIT : 0);
						out.Values[0] = {
							static_cast<float>(value.Scale),
							static_cast<float>(value.Frequency),
							static_cast<float>(value.Bandwidth),
							static_cast<float>(value.Impulses)
						};
						out.Values[1] = {
							static_cast<float>(
								std::remainder(value.Degrees, 360.0) * std::numbers::pi / 180.0
							),
							static_cast<float>(value.Turn * std::numbers::pi / 180.0),
							static_cast<float>(value.TurnScale),
							0
						};
						generator(value.Seed);
					}
					if constexpr (std::is_same_v<T, imagegraph::Polar>)
						out.Values[0] = {
							static_cast<float>(value.CentreX),
							static_cast<float>(value.CentreY),
							static_cast<float>(std::remainder(value.Degrees, 360.0) / 360.0),
							static_cast<float>(value.Radius)
						};
					if constexpr (std::is_same_v<T, imagegraph::Ramp>) {
						out.Control[3] = static_cast<uint32_t>(value.Factor) |
										 static_cast<uint32_t>(value.Interpolation) << 4;
						out.Region = {static_cast<int32_t>(value.Stops.size()), 0, 0, 0};
						for (size_t stop = 0; stop < value.Stops.size(); ++stop) {
							out.StopPositions[stop / 4][stop % 4] =
								static_cast<float>(value.Stops[stop].Position);
							for (size_t channel = 0; channel < 4; ++channel)
								out.StopColours[stop][channel] = value.Stops[stop].Colour[channel];
						}
					}
					if constexpr (std::is_same_v<T, imagegraph::Levels>) {
						out.Control[3] = value.Channels;
						out.Values[0] = {
							static_cast<float>(value.InputMinimum),
							static_cast<float>(value.InputMaximum),
							static_cast<float>(value.OutputMinimum),
							static_cast<float>(value.OutputMaximum)
						};
						out.Values[1] = {static_cast<float>(value.Gamma), value.Clamp ? 1.0f : 0.0f, 0, 0};
					}
					if constexpr (std::is_same_v<T, imagegraph::Math>) {
						out.Control[3] = static_cast<uint32_t>(value.Operation) | uint32_t(value.Channels)
																					  << 4;
						for (size_t channel = 0; channel < 4; ++channel)
							out.Values[0][channel] = static_cast<float>(value.Value[channel]);
						out.Region = {0, node.Inputs.size() == 2, 0, 0};
					}
					if constexpr (std::is_same_v<T, imagegraph::Channels>)
						for (size_t channel = 0; channel < 4; ++channel) {
							const auto &pick = value.Picks[channel];
							out.Region[channel] = pick.Input < 0 ? pick.Input : pick.Input * 4 + pick.Channel;
						}
					if constexpr (std::is_same_v<T, imagegraph::Invert>) out.Control[3] = value.Channels;
					// Control[3] is the blur's pass, so seamless rides in Values.
					if constexpr (std::is_same_v<T, imagegraph::Blur>)
						out.Values[0] = {
							static_cast<float>(value.Radius), value.Seamless ? 1.0f : 0.0f, 0, 0
						};
					if constexpr (std::is_same_v<T, imagegraph::NormalMap>) {
						out.Control[3] = static_cast<uint32_t>(value.Height) | uint32_t(value.FlipY) << 4 |
										 (value.Seamless ? SEAMLESS_BIT : 0);
						out.Values[0][0] = static_cast<float>(value.Strength);
					}
					if constexpr (std::is_same_v<T, imagegraph::Warp>) {
						out.Values[0][0] = static_cast<float>(value.Strength);
						out.Control[3] = value.Seamless ? SEAMLESS_BIT : 0;
					}
					if constexpr (std::is_same_v<T, imagegraph::Lookup>) {
						out.Control[3] = static_cast<uint32_t>(value.Wrap);
						out.Values[0] = {
							static_cast<float>(value.ScaleX),
							static_cast<float>(value.ScaleY),
							static_cast<float>(value.OffsetX),
							static_cast<float>(value.OffsetY)
						};
					}
					if constexpr (std::is_same_v<T, imagegraph::Project>) {
						const auto projector = imagegraph::ProjectorOf(value);
						out.Control[3] = static_cast<uint32_t>(value.Wrap);
						out.Region = {static_cast<int32_t>(value.Shape), node.Inputs.size() == 3, 0, 0};
						out.Values[0] = {
							static_cast<float>(value.Minimum),
							static_cast<float>(value.Maximum),
							static_cast<float>(value.SizeX),
							static_cast<float>(value.SizeY)
						};
						out.Values[1] = {
							static_cast<float>(value.Sharpness),
							static_cast<float>(value.Facing),
							static_cast<float>(projector.Reach),
							0
						};
						const std::array<double, 3> centre{value.CentreX, value.CentreY, value.CentreZ};
						for (size_t row = 0; row < 3; ++row)
							out.StopColours[row] = {
								static_cast<float>(projector.Rows[row][0]),
								static_cast<float>(projector.Rows[row][1]),
								static_cast<float>(projector.Rows[row][2]),
								static_cast<float>(centre[row])
							};
					}
					if constexpr (std::is_same_v<T, imagegraph::Curves>) {
						const auto knots = imagegraph::CurveKnots(value);
						out.Control[3] = value.Channels;
						out.Region = {static_cast<int32_t>(knots.size()), 0, 0, 0};
						for (size_t knot = 0; knot < knots.size(); ++knot)
							for (size_t part = 0; part < 3; ++part)
								out.StopColours[knot][part] = static_cast<float>(knots[knot][part]);
					}
					if constexpr (std::is_same_v<T, imagegraph::NormalBlend>) {
						out.Region = {0, node.Inputs.size() == 2, 0, 0};
						out.Values[0][0] = static_cast<float>(value.Strength);
					}
					if constexpr (std::is_same_v<T, imagegraph::Reduce>) {
						out.Control[3] = static_cast<uint32_t>(value.Map) | uint32_t(value.Channels) << 4;
						out.Region = {0, node.Inputs.size() == 2, 0, 0};
						out.Values[0][0] = static_cast<float>(value.Threshold);
					}
					if constexpr (std::is_same_v<T, imagegraph::Scatter>) {
						const auto radians = [](double degrees) {
							return static_cast<float>(
								std::remainder(degrees, 360.0) * std::numbers::pi / 180.0
							);
						};
						// The stamp is read between its pixels and held at its edges.
						out.Control[1] = 1;
						out.Region = {
							static_cast<int32_t>(value.Seed),
							node.Inputs.size() == 2,
							static_cast<int32_t>(value.Copies),
							static_cast<int32_t>(value.Cells)
						};
						out.Values[0] = {
							static_cast<float>(value.SizeX),
							static_cast<float>(value.SizeY),
							static_cast<float>(value.SizeRandom),
							radians(value.DegreesRandom)
						};
						out.Values[1] = {
							radians(value.Degrees),
							static_cast<float>(value.Depth),
							static_cast<float>(value.Lean),
							static_cast<float>(std::ceil(0.5 * std::hypot(value.SizeX, value.SizeY)))
						};
					}
					if constexpr (std::is_same_v<T, imagegraph::MeshAttribute> ||
								  std::is_same_v<T, imagegraph::MeshCapsules> ||
								  std::is_same_v<T, imagegraph::MeshMap>)
						return Refuse(
							diagnostic, node.Id, "mesh attributes must be lowered to data sources by the host"
						);
					if constexpr (std::is_same_v<T, imagegraph::Transform>) {
						const double radians =
							std::remainder(value.Degrees, 360.0) * std::numbers::pi / 180.0;
						const double cosine = std::cos(radians), sine = std::sin(radians);
						const std::array<double, 4> affine{
							cosine / value.ScaleX,
							sine / value.ScaleX,
							-sine / value.ScaleY,
							cosine / value.ScaleY
						};
						const std::array<double, 2> offset{
							value.PivotX - affine[0] * (value.PivotX + value.TranslateX) -
								affine[1] * (value.PivotY + value.TranslateY),
							value.PivotY - affine[2] * (value.PivotX + value.TranslateX) -
								affine[3] * (value.PivotY + value.TranslateY)
						};
						for (size_t index = 0; index < affine.size(); ++index) {
							if (!FloatCoordinate(affine[index]))
								return Refuse(
									diagnostic, node.Id, "transform exceeds GPU coordinate precision"
								);
							out.Affine[index] = static_cast<float>(affine[index]);
						}
						for (size_t index = 0; index < offset.size(); ++index) {
							if (!FloatCoordinate(offset[index]))
								return Refuse(
									diagnostic, node.Id, "transform exceeds GPU coordinate precision"
								);
							out.Parameters[index] = static_cast<float>(offset[index]);
						}
					}
					return true;
				},
				node.Value
			);
		}
		SDL_GPUTexture *Allocate(
			SDL_GPUDevice *device,
			const ImageGraphGpuImage &image,
			SDL_GPUTextureUsageFlags usage,
			ImageGraphGpuState &state
		) {
			SDL_GPUTextureCreateInfo description{};
			description.type = SDL_GPU_TEXTURETYPE_2D;
			description.format = image.Storage.Format;
			description.usage = usage;
			description.width = image.Extent.Width;
			description.height = image.Extent.Height;
			description.layer_count_or_depth = 1;
			description.num_levels = image.Levels;
			description.sample_count = SDL_GPU_SAMPLECOUNT_1;
			SDL_GPUTexture *texture = gpu::CreateTexture(device, &description, image.Storage.Layout);
			if (texture) {
				state.Profile.AllocatedBytes += image.Extent.Bytes;
				state.Profile.ResidentBytes += image.Extent.Bytes;
				core::Metrics::Count("render.imagegraph.allocated_bytes", image.Extent.Bytes);
			}
			return texture;
		}
		constexpr SDL_GPUTextureUsageFlags INTERMEDIATE_USAGE =
			SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
		constexpr SDL_GPUTextureUsageFlags PUBLICATION_USAGE =
			SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
		constexpr SDL_GPUTextureFormat BYTE_FORMAT = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
		constexpr SDL_GPUTextureFormat WIDE_FORMAT = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_UNORM;
		constexpr std::array<SDL_GPUTextureFormat, ImageGraphGpuState::INTERMEDIATE_FORMATS> INTERMEDIATES{
			BYTE_FORMAT,
			SDL_GPU_TEXTUREFORMAT_R8G8_UNORM,
			SDL_GPU_TEXTUREFORMAT_R8_UNORM,
			WIDE_FORMAT,
			SDL_GPU_TEXTUREFORMAT_R16G16_UNORM,
			SDL_GPU_TEXTUREFORMAT_R16_UNORM
		};
		// The program that writes each of INTERMEDIATES.
		constexpr std::array<const char *, ImageGraphGpuState::INTERMEDIATE_FORMATS> INTERMEDIATE_SHADERS{
			"imagegraph.comp",
			"imagegraph-rg8.comp",
			"imagegraph-r8.comp",
			"imagegraph-wide.comp",
			"imagegraph-rg16.comp",
			"imagegraph-r16.comp"
		};
		// Slot 0 is also the scene publication's target.
		constexpr std::array<SDL_GPUTextureFormat, ImageGraphGpuState::PUBLICATION_FORMATS> PUBLICATIONS{
			SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB,
			SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
			SDL_GPU_TEXTUREFORMAT_R16_FLOAT,
			SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT,
			SDL_GPU_TEXTUREFORMAT_R8_UNORM,
			SDL_GPU_TEXTUREFORMAT_R8G8_UNORM,
			SDL_GPU_TEXTUREFORMAT_R16_UNORM,
			SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT
		};
		// Index of `format`, or the table's size when it is not listed.
		template <size_t Count>
		size_t
		FormatSlot(const std::array<SDL_GPUTextureFormat, Count> &formats, SDL_GPUTextureFormat format) {
			return static_cast<size_t>(std::find(formats.begin(), formats.end(), format) - formats.begin());
		}
		// The smallest storage for `layout` the device can write, or all four channels of `full`.
		template <size_t Count>
		ChannelStorage Stored(
			const std::array<SDL_GPUTextureFormat, Count> &formats,
			const std::array<bool, Count> &usable,
			SDL_GPUTextureFormat full,
			const core::ChannelLayout &layout
		) {
			const ChannelStorage narrow = StoreChannels(full, layout);
			const size_t slot = FormatSlot(formats, narrow.Format);
			return slot < Count && usable[slot] ? narrow : StoreChannels(full, {});
		}
		ImageGraphGpuImage
		Image(const imagegraph::ImageExtent &extent, const ChannelStorage &storage, uint32_t levels = 1) {
			return {
				{extent.Width,
				 extent.Height,
				 static_cast<size_t>(storage.ChainBytes(extent.Width, extent.Height, levels))},
				storage,
				levels
			};
		}
		// What a node's result needs. `full` is BYTE_FORMAT or WIDE_FORMAT.
		ImageGraphGpuImage IntermediateImage(
			const ImageGraphGpuState &state,
			const imagegraph::ImageExtent &extent,
			SDL_GPUTextureFormat full,
			const core::ChannelLayout &layout
		) {
			return Image(extent, Stored(INTERMEDIATES, state.Writable, full, layout));
		}
		// What an output needs. `full` is the PublicationFormat of it.
		ImageGraphGpuImage PublicationImage(
			const ImageGraphGpuState &state,
			const imagegraph::ImageExtent &extent,
			SDL_GPUTextureFormat full,
			const core::ChannelLayout &layout
		) {
			return Image(
				extent,
				Stored(PUBLICATIONS, state.Drawable, full, layout),
				GeneratedLevels(extent.Width, extent.Height)
			);
		}
		// The row pass behind a blur: the blurred image's channels, always wide.
		ImageGraphGpuImage ScratchImage(const ImageGraphGpuState &state, const ImageGraphGpuImage &output) {
			return IntermediateImage(state, output.Extent, WIDE_FORMAT, output.Storage.Layout);
		}
		// Whether an image of this size, family and layout can be written into `resident`. One
		// that keeps more channels than it needs stays, so an animated property that reaches
		// zero or one does not replace a texture every time.
		bool Fits(
			const ImageGraphGpuImage &resident,
			const ImageGraphGpuImage &wanted,
			SDL_GPUTextureFormat full,
			const core::ChannelLayout &layout
		) {
			if (resident.Extent.Width != wanted.Extent.Width ||
				resident.Extent.Height != wanted.Extent.Height)
				return false;
			return resident.Storage == wanted.Storage ||
				   (resident.Storage.Layout.Holds(layout) &&
					StoreChannels(full, resident.Storage.Layout) == resident.Storage);
		}
		SDL_GPUTextureFormat
		PublicationFormat(imagegraph::OutputFormat format, imagegraph::OutputSpace space) {
			if (format == imagegraph::OutputFormat::R16F) return SDL_GPU_TEXTUREFORMAT_R16_FLOAT;
			if (format == imagegraph::OutputFormat::RGBA16F) return SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			return space == imagegraph::OutputSpace::SRGB ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB
														  : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
		}
		// Puts a finished image into its publication and fills the smaller levels. `full` is the output's
		// PublicationFormat.
		bool Publish(
			SDL_GPUCommandBuffer *command,
			const ImageGraphGpuState &state,
			SDL_GPUSampler *sampler,
			SDL_GPUTexture *source,
			const ImageGraphGpuImage &stored,
			SDL_GPUTexture *target,
			const ImageGraphGpuImage &published,
			SDL_GPUTextureFormat full
		) {
			const bool decode = full == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
			if (decode || stored.Storage != published.Storage) {
				if (!RecordImageGraphPublication(
						command,
						state.Publish[FormatSlot(PUBLICATIONS, published.Storage.Format)],
						sampler,
						source,
						target,
						decode,
						{.Stored = published.Storage.Selection()}
					))
					return false;
			} else {
				auto *pass = SDL_BeginGPUCopyPass(command);
				if (!pass) return false;
				SDL_GPUTextureLocation from{}, to{};
				from.texture = source;
				to.texture = target;
				SDL_CopyGPUTextureToTexture(
					pass, &from, &to, published.Extent.Width, published.Extent.Height, 1, false
				);
				SDL_EndGPUCopyPass(pass);
			}
			if (published.Levels > 1) SDL_GenerateMipmapsForGPUTexture(command, target);
			return true;
		}
		void
		Release(SDL_GPUDevice *device, SDL_GPUTexture *texture, size_t bytes, ImageGraphGpuState &state) {
			if (!texture) return;
			gpu::ReleaseTexture(device, texture);
			state.Profile.ResidentBytes -= std::min<uint64_t>(state.Profile.ResidentBytes, bytes);
		}

		// A row of the GPU frame graph: `gpu imagegraph nebula#image`, and what part of it.
		std::string SpanName(core::Name published, std::string_view part) {
			std::string_view graph = published.Text();
			if (const size_t scheme = graph.find("://"); scheme != std::string_view::npos)
				graph.remove_prefix(scheme + 3);
			std::string name("gpu imagegraph ");
			return name.append(graph).append(part);
		}
	}

	bool ImageGraphGpuTimings::Probe(SDL_GPUDevice *device) {
		return std::all_of(Banks.begin(), Banks.end(), [&](VulkanTimestamps &bank) {
			return bank.Probe(device);
		});
	}
	uint32_t ImageGraphGpuTimings::Begin(SDL_GPUCommandBuffer *command) {
		for (uint32_t bank = 0; bank < BANKS; ++bank) {
			const uint32_t slot = Banks[bank].Begin(command);
			if (slot == VulkanTimestamps::NO_SLOT) continue;
			Banks[bank].Mark(command);
			return bank * VulkanTimestamps::SLOTS + slot;
		}
		return NO_SLOT;
	}
	void ImageGraphGpuTimings::Mark(uint32_t slot, SDL_GPUCommandBuffer *command) {
		if (slot < SLOTS) Banks[slot / VulkanTimestamps::SLOTS].Mark(command);
	}
	void ImageGraphGpuTimings::Submitted(uint32_t slot) {
		if (slot < SLOTS) Banks[slot / VulkanTimestamps::SLOTS].Submitted(slot % VulkanTimestamps::SLOTS);
	}
	void ImageGraphGpuTimings::Abandon(uint32_t slot) {
		if (slot < SLOTS) Banks[slot / VulkanTimestamps::SLOTS].Abandon(slot % VulkanTimestamps::SLOTS);
	}
	bool ImageGraphGpuTimings::Pending(uint32_t slot) const {
		return slot < SLOTS && Banks[slot / VulkanTimestamps::SLOTS].Pending(slot % VulkanTimestamps::SLOTS);
	}
	bool ImageGraphGpuTimings::Collect(uint32_t slot, double *times, uint32_t &count) {
		return slot < SLOTS &&
			   Banks[slot / VulkanTimestamps::SLOTS].Collect(slot % VulkanTimestamps::SLOTS, times, count);
	}
	void ImageGraphGpuTimings::Shutdown() {
		for (VulkanTimestamps &bank : Banks)
			bank.Shutdown();
	}

	bool ImageGraphGpuState::Reserve(
		TextureTable &table, core::Name owner, core::Name name, size_t bytes, Reservation &reservation
	) {
		const uint64_t key = imagegraph_gpu_detail::Key(owner, name);
		const auto found = table.Textures.find(key);
		const size_t oldBytes = found == table.Textures.end() ? 0 : found->second.Bytes;
		const size_t retained = table.UploadedBytes - std::min(table.UploadedBytes, oldBytes);
		if (retained > table.MaximumBytes || bytes > table.MaximumBytes - retained) return false;
		const auto [entry, inserted] = table.Textures.try_emplace(key);
		(void)entry;
		reservation = {key, inserted};
		return true;
	}
	void ImageGraphGpuState::Cancel(TextureTable &table, const Reservation &reservation) {
		if (reservation.Inserted) table.Textures.erase(reservation.Key);
	}
	SDL_GPUTexture *ImageGraphGpuState::Commit(
		TextureTable &table,
		const Reservation &reservation,
		SDL_GPUTexture *texture,
		const ImageGraphGpuImage &image,
		imagegraph::OutputSpace space,
		imagegraph::OutputFormat format
	) {
		auto &entry = table.Textures.find(reservation.Key)->second;
		SDL_GPUTexture *retired = entry.Texture == texture ? nullptr : entry.Texture;
		table.UploadedBytes -= std::min(table.UploadedBytes, entry.Bytes);
		table.RetainedCopyBytes -= std::min(table.RetainedCopyBytes, entry.SourcePixels.size());
		entry = {};
		entry.Texture = texture;
		entry.Bytes = image.Extent.Bytes;
		entry.Width = image.Extent.Width;
		entry.Height = image.Extent.Height;
		entry.Layout = image.Storage.Layout;
		entry.Format = format == imagegraph::OutputFormat::R16F		 ? assets::TextureFormat::R16_FLOAT
					   : format == imagegraph::OutputFormat::RGBA16F ? assets::TextureFormat::RGBA16_FLOAT
					   : space == imagegraph::OutputSpace::SRGB		 ? assets::TextureFormat::RGBA8
																	 : assets::TextureFormat::RGBA8_LINEAR;
		entry.Revision = ++table.ContentGeneration;
		table.UploadedBytes += image.Extent.Bytes;
		table.Awaiting.erase(reservation.Key);
		return retired;
	}
	void ImageGraphGpuState::Touch(TextureTable &table, core::Name owner, core::Name name) {
		const auto found = table.Textures.find(imagegraph_gpu_detail::Key(owner, name));
		if (found != table.Textures.end()) found->second.Revision = ++table.ContentGeneration;
	}
	void ImageGraphGpuState::Collect(SDL_GPUDevice *device) {
		for (Pending &pending : PendingSubmissions) {
			if (!pending.Fence || !SDL_QueryGPUFence(device, pending.Fence)) continue;
			SDL_ReleaseGPUFence(device, pending.Fence);
			for (size_t index = 0; index < pending.Count; ++index)
				imagegraph_gpu_detail::Release(device, pending.Retired[index], pending.Bytes[index], *this);
			pending = {};
		}
		const auto now = std::chrono::steady_clock::now();
		std::erase_if(Scratches, [&](const Scratch &scratch) {
			if (now - scratch.Used < Bound.Idle) return false;
			imagegraph_gpu_detail::Release(device, scratch.Texture, scratch.Image.Extent.Bytes, *this);
			return true;
		});
		for (uint32_t slot = 0; slot < ImageGraphGpuTimings::SLOTS; ++slot) {
			if (!Timestamps.Pending(slot)) continue;
			std::array<double, VulkanTimestamps::MARKS> times{};
			uint32_t count = 0;
			if (!Timestamps.Collect(slot, times.data(), count)) continue;
			// The marks are the start, the end of the nodes and, when it published, of the copy.
			if (count >= 2) {
				const TimedWork &timed = TimedWorks[slot];
				const double microseconds = VulkanTimestamps::Between(times.data(), 0, count - 1) / 1000.0;
				const double nodes = VulkanTimestamps::Between(times.data(), 0, 1);
				if (core::GpuFrameGraph::IsEnabled()) {
					using imagegraph_gpu_detail::SpanName;
					core::GpuFrameGraph::Report(
						SpanName(timed.Asset, timed.Sequence != 0 ? "" : " slice"),
						static_cast<float>(nodes / 1.0e6)
					);
					if (count >= 3)
						core::GpuFrameGraph::Report(
							SpanName(timed.Asset, " publish"),
							static_cast<float>(VulkanTimestamps::Between(times.data(), 1, 2) / 1.0e6)
						);
				}
				if (timed.Sequence > Profile.GpuTimingSequence) {
					Profile.GpuTimingSequence = timed.Sequence;
					Profile.GpuMicroseconds = microseconds;
				}
				// The passes ran somewhere between the submission and this reading of
				// their timestamps, which is all the processor's clock knows.
				assets::WorkSample work;
				work.Asset = timed.Asset.Text();
				work.Stage = assets::WorkStage::GpuGraph;
				work.StartNanoseconds = timed.SubmittedNanoseconds;
				work.EndNanoseconds = core::Clock::Nanoseconds();
				work.GpuNanoseconds = static_cast<uint64_t>(microseconds * 1000.0);
				work.BytesOut = timed.Bytes;
				assets::WorkLog::Process().Record(std::move(work));
			}
		}
		Collected = std::chrono::steady_clock::now();
	}
	void ImageGraphGpuState::CollectDue(SDL_GPUDevice *device) {
		const bool full =
			std::all_of(PendingSubmissions.begin(), PendingSubmissions.end(), [](const Pending &pending) {
				return pending.Fence != nullptr;
			});
		if (full || std::chrono::steady_clock::now() - Collected >= Bound.Poll) Collect(device);
	}
	SDL_GPUTexture *ImageGraphGpuState::TakeScratch(SDL_GPUDevice *device, const ImageGraphGpuImage &image) {
		const auto now = std::chrono::steady_clock::now();
		for (Scratch &scratch : Scratches)
			if (scratch.Image == image) {
				scratch.Used = now;
				return scratch.Texture;
			}
		if (Scratches.size() >= MAXIMUM_SCRATCHES) {
			// SDL keeps a released texture alive until the passes that use it complete.
			const auto oldest =
				std::min_element(Scratches.begin(), Scratches.end(), [](const Scratch &a, const Scratch &b) {
					return a.Used < b.Used;
				});
			imagegraph_gpu_detail::Release(device, oldest->Texture, oldest->Image.Extent.Bytes, *this);
			Scratches.erase(oldest);
		}
		SDL_GPUTexture *texture =
			imagegraph_gpu_detail::Allocate(device, image, imagegraph_gpu_detail::INTERMEDIATE_USAGE, *this);
		if (texture) Scratches.push_back({texture, image, now});
		return texture;
	}
	void ImageGraphGpuState::AbandonJob(SDL_GPUDevice *device) {
		for (const auto &pooled : Job.Pool)
			imagegraph_gpu_detail::Release(device, pooled.Texture, pooled.Image.Extent.Bytes, *this);
		Job = {};
	}
	void ImageGraphGpuState::EvictResting(
		SDL_GPUDevice *device, const ImageGraphGpuDocument &keep, size_t wanted
	) {
		const auto fits = [&] {
			return Profile.ResidentBytes <= Bound.Resident &&
				   wanted <= Bound.Resident - Profile.ResidentBytes;
		};
		if (fits()) return;
		const auto now = std::chrono::steady_clock::now();
		std::vector<std::pair<uint64_t, ImageGraphGpuDocument *>> resting;
		for (auto &[key, graph] : Documents) {
			if (&graph == &keep || now - graph.Changed < Bound.Idle) continue;
			if (std::any_of(graph.Nodes.begin(), graph.Nodes.end(), [](const auto &node) {
					return node.Texture != nullptr;
				}))
				resting.emplace_back(key, &graph);
		}
		// Longest resting first; the key breaks ties so the order never follows the hash map.
		std::sort(resting.begin(), resting.end(), [](const auto &a, const auto &b) {
			return a.second->Changed != b.second->Changed ? a.second->Changed < b.second->Changed
														  : a.first < b.first;
		});
		for (const auto &[key, graph] : resting) {
			(void)key;
			if (fits()) return;
			// SDL keeps a released texture alive until submitted readers complete.
			for (auto &node : graph->Nodes) {
				imagegraph_gpu_detail::Release(device, node.Texture, node.Image.Extent.Bytes, *this);
				node.Texture = nullptr;
				node.Image = {};
				node.AcceptedSignature = 0;
			}
		}
	}
	void ImageGraphGpuState::ReleaseDocument(
		SDL_GPUDevice *device, TextureTable &table, ImageGraphGpuDocument &graph
	) {
		if (Job.Graph == &graph) AbandonJob(device);
		// SDL defers native destruction until submitted readers complete. Dropping
		// the public handle now prevents later submissions from reusing it.
		for (auto &node : graph.Nodes)
			imagegraph_gpu_detail::Release(device, node.Texture, node.Image.Extent.Bytes, *this);
		for (const auto &publication : graph.Publications) {
			if (table.Find(publication.Name, graph.Owner) != publication.Texture) continue;
			if (table.Drop(publication.Name, graph.Owner))
				Profile.ResidentBytes -=
					std::min<uint64_t>(Profile.ResidentBytes, publication.Image.Extent.Bytes);
		}
		graph = {};
	}
	ImageGraphProgram::~ImageGraphProgram() {
		if (SDL_GPUComputePipeline *made = Pipeline.exchange(nullptr))
			SDL_ReleaseGPUComputePipeline(Device, made);
	}
	const ImageGraphFusedPlan *ImageGraphGpuState::Fuse(
		SDL_GPUDevice *device,
		const ShaderBinary &binary,
		ImageGraphGpuDocument &graph,
		const ImageGraphFusionInput &input
	) {
		// Without a worker the frame itself would have to wait for the compiler.
		if (input.Order.size() < 2 || parallel::Jobs::WorkerCount() == 0 ||
			!core::Config::Read(settings::IMAGEGRAPH_FUSION).Boolean)
			return nullptr;
		const uint64_t key = ImageGraphFusionKey(input);
		auto plan = std::ranges::find(graph.Fused, key, &ImageGraphFusedPlan::Key);
		if (plan == graph.Fused.end()) {
			if (graph.Fused.size() < MAXIMUM_FUSED)
				plan = graph.Fused.emplace(graph.Fused.end());
			else
				plan = std::ranges::min_element(graph.Fused, {}, &ImageGraphFusedPlan::Used);
			*plan = {.Key = key};
		}
		plan->Used = ++FusedClock;
		if (plan->Refused) return nullptr;
		if (plan->Seen < Bound.FuseAfter) {
			if (++plan->Seen < Bound.FuseAfter) return nullptr;
			plan->Passes = FuseImageGraph(input);
			plan->Refused = std::ranges::all_of(plan->Passes, [](const ImageGraphFusedPass &pass) {
				return pass.Source.empty();
			});
			if (plan->Refused) return nullptr;
			std::erase_if(Programs, [](const auto &entry) { return entry.second.expired(); });
			struct Order {
				std::shared_ptr<ImageGraphProgram> Program;
				std::string Source;
				uint32_t Reads = 0, Writes = 0;
			};
			std::vector<Order> orders;
			for (ImageGraphFusedPass &pass : plan->Passes) {
				auto &program = plan->Programs.emplace_back();
				if (pass.Source.empty()) continue;
				auto &known =
					Programs[ShaderPrograms::KeyOf(ShaderStage::Compute, pass.Source, ShaderEffort::Full)];
				const std::string source = std::exchange(pass.Source, {});
				program = known.lock();
				if (program != nullptr) continue;
				known = program = std::make_shared<ImageGraphProgram>(device);
				orders.push_back(
					{program,
					 source,
					 static_cast<uint32_t>(pass.Reads.size()),
					 static_cast<uint32_t>(pass.Writes.size())}
				);
			}
			if (!Making) Making.emplace("render.imagegraph", parallel::TaskLane::Background);
			// One after another: nothing waits for them, and the frame needs the cores.
			if (!orders.empty())
				(void)Making->Start(
					"render.imagegraph-fuse",
					[device, binary, orders = std::move(orders), &cancelled = Making->CancelFlag()] {
						for (const Order &order : orders) {
							if (cancelled.load()) return;
							const auto words = ShaderPrograms::Shared()->Make(
								ShaderStage::Compute,
								order.Source,
								"imagegraph-fused.comp",
								ShaderEffort::Full
							);
							SDL_GPUComputePipeline *made = nullptr;
							if (!words->Failed) {
								SDL_GPUComputePipelineCreateInfo info{};
								info.code = reinterpret_cast<const uint8_t *>(words->SpirV.data());
								info.code_size = words->SpirV.size() * sizeof(uint32_t);
								info.entrypoint = binary.EntryPoint;
								info.format = binary.Format;
								info.num_samplers = order.Reads;
								info.num_readwrite_storage_textures = order.Writes;
								info.num_uniform_buffers = 1;
								info.threadcount_x = info.threadcount_y = 8;
								info.threadcount_z = 1;
								made = CreateDeviceCompute(device, info);
							}
							// The one-node shader goes on drawing such a graph, so this is no error.
							if (made == nullptr)
								ENGINE_WARN(
									"an image graph keeps one dispatch a node: {}",
									words->Failed ? words->Error : std::string(SDL_GetError())
								);
							order.Program->Refused.store(made == nullptr);
							order.Program->Pipeline.store(made);
						}
					}
				);
		}
		for (const auto &program : plan->Programs) {
			if (program == nullptr || program->Pipeline.load() != nullptr) continue;
			plan->Refused = program->Refused.load();
			return nullptr;
		}
		return &*plan;
	}

	void ImageGraphGpuState::Shutdown(SDL_GPUDevice *device, TextureTable &table) {
		Making.reset();
		AbandonJob(device);
		if (JobFence) SDL_ReleaseGPUFence(device, JobFence);
		JobFence = nullptr;
		JobRetryAt = {};
		for (auto &[key, graph] : Documents) {
			(void)key;
			ReleaseDocument(device, table, graph);
		}
		Documents.clear();
		Programs.clear();
		for (Pending &pending : PendingSubmissions) {
			if (pending.Fence) SDL_ReleaseGPUFence(device, pending.Fence);
			for (size_t index = 0; index < pending.Count; ++index)
				imagegraph_gpu_detail::Release(device, pending.Retired[index], pending.Bytes[index], *this);
			pending = {};
		}
		for (const Scratch &scratch : Scratches)
			imagegraph_gpu_detail::Release(device, scratch.Texture, scratch.Image.Extent.Bytes, *this);
		Scratches.clear();
		Timestamps.Shutdown();
		for (auto *&pipeline : Compute) {
			if (pipeline) SDL_ReleaseGPUComputePipeline(device, pipeline);
			pipeline = nullptr;
		}
		for (auto *&pipeline : Publish) {
			if (pipeline) SDL_ReleaseGPUGraphicsPipeline(device, pipeline);
			pipeline = nullptr;
		}
		Writable = {};
		Drawable = {};
		Profile = {};
		Sequence = 0;
		TimedWorks = {};
		Collected = {};
	}

	SDL_GPUComputePipeline *Renderer::Impl::ImageGraphPipeline(SDL_GPUTextureFormat format) {
		const size_t slot = imagegraph_gpu_detail::FormatSlot(imagegraph_gpu_detail::INTERMEDIATES, format);
		if (slot == imagegraph_gpu_detail::INTERMEDIATES.size()) return nullptr;
		auto *&pipeline = ImageGraphs.Compute[slot];
		if (!pipeline)
			pipeline =
				LoadComputePipeline(imagegraph_gpu_detail::INTERMEDIATE_SHADERS[slot], 4, 0, 1, 0, 8, 8);
		return pipeline;
	}

	bool Renderer::Impl::EnsureImageGraphPipelines() {
		using namespace imagegraph_gpu_detail;
		if (!ImageGraphs.Writable[0]) {
			for (size_t slot = 0; slot < INTERMEDIATES.size(); ++slot)
				ImageGraphs.Writable[slot] = SDL_GPUTextureSupportsFormat(
					Device, INTERMEDIATES[slot], SDL_GPU_TEXTURETYPE_2D, INTERMEDIATE_USAGE
				);
			for (size_t slot = 0; slot < PUBLICATIONS.size(); ++slot)
				ImageGraphs.Drawable[slot] = SDL_GPUTextureSupportsFormat(
					Device, PUBLICATIONS[slot], SDL_GPU_TEXTURETYPE_2D, PUBLICATION_USAGE
				);
		}
		if (!ImageGraphs.Writable[0] || !ImageGraphs.Drawable[0]) return false;
		const bool ready = ImageGraphPipeline(BYTE_FORMAT) != nullptr;
		if (ready && !ImageGraphs.Profile.HasGpuTimings)
			ImageGraphs.Profile.HasGpuTimings = ImageGraphs.Timestamps.Probe(Device);
		if (ready && !ImageGraphs.Instrumented) {
			// Establish bounded metric rows before a successful submit commits ownership.
			for (std::string_view metric :
				 {"render.imagegraph.cache_hits",
				  "render.imagegraph.dispatches",
				  "render.imagegraph.fused_dispatches",
				  "render.imagegraph.command_buffers",
				  "render.imagegraph.published_bytes",
				  "render.imagegraph.allocated_bytes",
				  "render.imagegraph.refusals"})
				core::Metrics::Count(metric, 0);
			ImageGraphs.Instrumented = true;
		}
		return ready && EnsureImageGraphPublication(0);
	}

	bool Renderer::Impl::EnsureImageGraphPublication(size_t slot) {
		if (ImageGraphs.Publish[slot]) return true;
		ImageGraphs.Publish[slot] =
			CreateImagePipeline("imagegraph-publish.frag", 1, 1, imagegraph_gpu_detail::PUBLICATIONS[slot]);
		return ImageGraphs.Publish[slot] != nullptr;
	}

	bool SetImageGraph(
		Renderer &renderer,
		core::Name owner,
		core::Name name,
		const imagegraph::Document &document,
		std::span<const ImageGraphSourceBinding> sources,
		imagegraph::Diagnostic &diagnostic
	) {
		auto &State = RendererAccess::State(renderer);
		RendererAccess::RequireOwningThread(renderer, "SetImageGraph");
		ENGINE_PROFILE_CAT("imagegraph install", core::ProfileCategory::Images);
		using namespace imagegraph_gpu_detail;
		if (!State || !State->Device || !name.IsValid())
			return Refuse(diagnostic, {}, "renderer or graph name unavailable");
		try {
			ImageGraphGpuDocument candidate;
			candidate.Owner = owner;
			if (!imagegraph::ResolveInputs(document, {}, candidate.Document, candidate.Plan, diagnostic))
				return false;
			if (sources.size() > imagegraph::Limits::MaximumNodes)
				return Refuse(diagnostic, {}, "too many resident sources");
			for (size_t index = 0; index < sources.size(); ++index) {
				const auto &source = sources[index];
				if (!source.Texture.IsValid() || source.Path.empty() || source.Path.size() > 4096)
					return Refuse(diagnostic, {}, "invalid resident source binding");
				for (size_t earlier = 0; earlier < index; ++earlier)
					if (sources[earlier].Path == source.Path &&
						sources[earlier].Interpretation == source.Interpretation)
						return Refuse(diagnostic, {}, "duplicate resident source binding");
			}
			candidate.Sources.assign(sources.begin(), sources.end());
			candidate.Nodes.resize(candidate.Document.Nodes.size());
			candidate.Publications.reserve(imagegraph::Limits::MaximumOutputs);
			candidate.GeometrySignature = GeometrySignature(candidate.Document);
			candidate.Executions.resize(candidate.Document.Outputs.size());
			candidate.ExecutionSignatures.resize(candidate.Document.Outputs.size());
			for (size_t index = 0; index < candidate.Nodes.size(); ++index) {
				const auto &node = candidate.Document.Nodes[index];
				candidate.Nodes[index].AuthoredSignature = Signature(node);
				if (const auto *source = std::get_if<imagegraph::Source>(&node.Value))
					if (!SourceBinding(candidate, *source))
						return Refuse(diagnostic, node.Id, "source has no exact resident binding");
			}
			const uint64_t key = Key(owner, name);
			auto found = State->ImageGraphs.Documents.find(key);
			if (found == State->ImageGraphs.Documents.end() &&
				State->ImageGraphs.Documents.size() >= ImageGraphGpuState::MAXIMUM_GRAPHS)
				return Refuse(diagnostic, {}, "resident graph count exceeded");
			if (!State->EnsureImageGraphPipelines())
				return Refuse(diagnostic, {}, "GPU image composition unavailable");
			// Blur and wide precision need rgba16 storage.
			const bool wideAvailable = State->ImageGraphs.Writable[FormatSlot(INTERMEDIATES, WIDE_FORMAT)];
			if (candidate.Document.Storage == imagegraph::Precision::Wide && !wideAvailable)
				return Refuse(diagnostic, {}, "wide precision needs rgba16 storage images");
			for (const auto &node : candidate.Document.Nodes) {
				if (imagegraph::MeshReference(node.Value) != nullptr)
					return Refuse(
						diagnostic, node.Id, "mesh attributes must be lowered to data sources by the host"
					);
				if (std::holds_alternative<imagegraph::Blur>(node.Value) && !wideAvailable)
					return Refuse(diagnostic, node.Id, "blur needs rgba16 storage images");
			}
			if (found == State->ImageGraphs.Documents.end())
				State->ImageGraphs.Documents.emplace(key, std::move(candidate));
			else {
				auto &previous = found->second;
				if (candidate.GeometrySignature == previous.GeometrySignature) {
					for (size_t outputIndex = 0; outputIndex < candidate.Document.Outputs.size();
						 ++outputIndex) {
						const auto &output = candidate.Document.Outputs[outputIndex];
						const auto oldOutput = std::find_if(
							previous.Document.Outputs.begin(),
							previous.Document.Outputs.end(),
							[&](const auto &binding) {
								return binding.Name == output.Name && binding.Node == output.Node;
							}
						);
						if (oldOutput == previous.Document.Outputs.end()) continue;
						const size_t oldIndex =
							static_cast<size_t>(oldOutput - previous.Document.Outputs.begin());
						candidate.Executions[outputIndex] = std::move(previous.Executions[oldIndex]);
						candidate.Executions[outputIndex].Output = outputIndex;
						candidate.ExecutionSignatures[outputIndex] = previous.ExecutionSignatures[oldIndex];
					}
				}
				for (size_t index = 0; index < candidate.Nodes.size(); ++index) {
					const auto old = std::find_if(
						previous.Document.Nodes.begin(),
						previous.Document.Nodes.end(),
						[&](const auto &node) { return node.Id == candidate.Document.Nodes[index].Id; }
					);
					if (old == previous.Document.Nodes.end()) continue;
					auto &resident =
						previous.Nodes[static_cast<size_t>(old - previous.Document.Nodes.begin())];
					candidate.Nodes[index].Texture = std::exchange(resident.Texture, nullptr);
					candidate.Nodes[index].Image = resident.Image;
					candidate.Nodes[index].AcceptedSignature = resident.AcceptedSignature;
				}
				candidate.Publications = std::move(previous.Publications);
				State->ImageGraphs.ReleaseDocument(State->Device, State->Textures, previous);
				previous = std::move(candidate);
			}
			diagnostic = {};
			return true;
		} catch (const std::bad_alloc &) {
			return Refuse(diagnostic, {}, "imagegraph installation allocation refused");
		}
	}

	bool EditImageGraph(
		Renderer &renderer,
		core::Name owner,
		core::Name name,
		const imagegraph::Document &resolved,
		std::span<const size_t> changed
	) {
		auto &State = RendererAccess::State(renderer);
		RendererAccess::RequireOwningThread(renderer, "EditImageGraph");
		using namespace imagegraph_gpu_detail;
		if (!State) return false;
		const auto found = State->ImageGraphs.Documents.find(Key(owner, name));
		if (found == State->ImageGraphs.Documents.end()) return false;
		auto &graph = found->second;
		if (graph.Nodes.size() != resolved.Nodes.size()) return false;
		for (const size_t index : changed)
			if (index >= graph.Nodes.size() ||
				graph.Document.Nodes[index].Value.index() != resolved.Nodes[index].Value.index() ||
				graph.Document.Nodes[index].Id != resolved.Nodes[index].Id)
				return false;
		// The next evaluation finds the new signatures and draws only what they reach. A sliced
		// evaluation of the old values is given up there for the same reason.
		for (const size_t index : changed) {
			auto &node = graph.Document.Nodes[index];
			node.Value = resolved.Nodes[index].Value;
			graph.Nodes[index].AuthoredSignature = Signature(node);
		}
		return true;
	}

	// Starts, continues or finishes the one resident-free evaluation. Every image is
	// allocated from the job's pool as its node begins and returned after its last reader,
	// so the live set stays near Execution.LiveBytes whatever the node count.
	ImageGraphEvaluation Renderer::Impl::AdvanceImageGraphJob(
		const ImageGraphJobRequest &request,
		const imagegraph::ExecutionPlan &execution,
		std::span<SDL_GPUTexture *const> sourceTextures,
		std::span<const assets::TextureFormat> sourceFormats,
		const ImageGraphGpuImage &published,
		imagegraph::Diagnostic &diagnostic
	) {
		using namespace imagegraph_gpu_detail;
		ENGINE_PROFILE_CAT("imagegraph job slice", core::ProfileCategory::Images);
		auto &state = ImageGraphs;
		auto &graph = request.Graph;
		auto &job = state.Job;
		const auto now = std::chrono::steady_clock::now();
		const auto fail = [&](std::string_view node, std::string_view message) {
			state.AbandonJob(Device);
			state.JobRetryAt = now + state.Bound.Idle;
			Refuse(diagnostic, node, message);
			return ImageGraphEvaluation::Refused;
		};
		const bool mine = job.Graph == &graph && job.Published == request.Published;
		if (mine) job.Touched = now;
		if (job.Graph && !mine) {
			if (now - job.Touched < state.Bound.Idle) return ImageGraphEvaluation::Pending;
			state.AbandonJob(Device);
		}
		if (state.JobFence) {
			if (!SDL_QueryGPUFence(Device, state.JobFence)) return ImageGraphEvaluation::Pending;
			SDL_ReleaseGPUFence(Device, state.JobFence);
			state.JobFence = nullptr;
		}
		if (mine && job.Signature != request.Signature) state.AbandonJob(Device);
		if (!job.Graph) {
			if (now < state.JobRetryAt) {
				Refuse(diagnostic, {}, "GPU imagegraph allocation failed; waiting to retry");
				return ImageGraphEvaluation::Refused;
			}
			// Nothing kept from a smaller version of this graph is read again.
			for (auto &node : graph.Nodes) {
				Release(Device, node.Texture, node.Image.Extent.Bytes, state);
				node.Texture = nullptr;
				node.AcceptedSignature = 0;
			}
			// A full texture table is reported before the work rather than after it.
			ImageGraphGpuState::Reservation room;
			if (!state.Reserve(Textures, graph.Owner, request.Published, published.Extent.Bytes, room))
				return fail({}, "texture publication budget exceeded");
			state.Cancel(Textures, room);
			job.Graph = &graph;
			job.Published = request.Published;
			job.Signature = request.Signature;
			job.Execution = execution;
			const auto full =
				graph.Document.Storage == imagegraph::Precision::Wide ? WIDE_FORMAT : BYTE_FORMAT;
			job.Shapes.assign(graph.Nodes.size(), {});
			for (const size_t index : execution.Order)
				job.Shapes[index] =
					IntermediateImage(state, execution.Extents[index], full, state.Layouts[index]);
			job.Images.assign(graph.Nodes.size(), -1);
			job.Readers.assign(graph.Nodes.size(), 0);
			for (const size_t index : execution.Order)
				for (const size_t input : graph.Plan.Inputs[index])
					++job.Readers[input];
			job.Touched = now;
		}
		const size_t target = job.Execution.Target;
		const auto take = [&](const ImageGraphGpuImage &shape) -> int32_t {
			for (size_t index = 0; index < job.Pool.size(); ++index) {
				auto &pooled = job.Pool[index];
				if (!pooled.Free || pooled.Image != shape) continue;
				pooled.Free = false;
				return static_cast<int32_t>(index);
			}
			// Free images of another shape are dropped before the job grows.
			for (auto &pooled : job.Pool) {
				if (!pooled.Free || !pooled.Texture) continue;
				Release(Device, pooled.Texture, pooled.Image.Extent.Bytes, state);
				pooled.Texture = nullptr;
				pooled.Image = {};
			}
			SDL_GPUTexture *texture = Allocate(Device, shape, INTERMEDIATE_USAGE, state);
			if (!texture) return -1;
			job.Pool.push_back({texture, shape, false});
			return static_cast<int32_t>(job.Pool.size() - 1);
		};
		SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(Device);
		if (!command) return fail({}, "GPU command acquisition failed");
		const uint32_t timingSlot = state.Timestamps.Begin(command);
		const auto cancel = [&](std::string_view node, std::string_view message) {
			SDL_CancelGPUCommandBuffer(command);
			state.Timestamps.Abandon(timingSlot);
			return fail(node, message);
		};
		uint64_t budget = state.Bound.SliceWork, dispatches = 0;
		while (budget > 0 && job.Position < job.Execution.Order.size()) {
			const size_t index = job.Execution.Order[job.Position];
			const auto &node = graph.Document.Nodes[index];
			const auto &extent = job.Execution.Extents[index];
			const auto &inputs = graph.Plan.Inputs[index];
			if (const auto *source = std::get_if<imagegraph::Source>(&node.Value);
				source && !sourceTextures[index]) {
				graph.NeededSource = SourceBinding(graph, *source)->Texture;
				break;
			}
			const bool blur = std::holds_alternative<imagegraph::Blur>(node.Value);
			if (job.Images[index] < 0 && (job.Images[index] = take(job.Shapes[index])) < 0)
				return cancel(node.Id, "GPU intermediate allocation failed");
			if (blur && job.Scratch < 0) {
				job.Scratch = take(ScratchImage(state, job.Shapes[index]));
				if (job.Scratch < 0) return cancel(node.Id, "GPU blur scratch allocation failed");
			}
			ImageGraphGpuUniforms uniforms;
			const auto input = inputs.empty() ? extent : job.Execution.Extents[inputs[0]];
			if (!Uniforms(node, extent, input, sourceFormats[index], uniforms, diagnostic)) {
				const imagegraph::Diagnostic refused = diagnostic;
				return cancel(refused.Node, refused.Message);
			}
			std::array<SDL_GPUTexture *, imagegraph::Limits::MaximumInputs> bound{};
			bound.fill(FallbackTexture);
			if (sourceTextures[index]) bound[0] = sourceTextures[index];
			for (size_t slot = 0; slot < inputs.size(); ++slot)
				bound[slot] = job.Pool[size_t(job.Images[inputs[slot]])].Texture;
			const auto *written = &job.Pool[size_t(job.Images[index])];
			if (blur) {
				uniforms.Control[3] = job.Pass;
				const auto &scratch = job.Pool[size_t(job.Scratch)];
				if (job.Pass == 0)
					written = &scratch;
				else
					bound[0] = scratch.Texture;
			}
			const ChannelStorage &storage = written->Image.Storage;
			SDL_GPUComputePipeline *pipeline = ImageGraphPipeline(storage.Format);
			if (!pipeline) return cancel(node.Id, "GPU compute program is unavailable");
			const uint64_t perRow = std::max<uint64_t>(1, job.Execution.Work[index] / extent.Height);
			const uint64_t fits = std::max<uint64_t>(8, budget / perRow / 8 * 8);
			const auto rows = static_cast<uint32_t>(std::min<uint64_t>(fits, extent.Height - job.Row));
			if (!RecordImageGraphNode(
					command,
					pipeline,
					Textures.PixelSampler(),
					bound,
					written->Texture,
					uniforms,
					storage.Selection(),
					job.Row,
					rows
				))
				return cancel(node.Id, "GPU compute recording failed");
			++dispatches;
			budget -= std::min(budget, perRow * rows);
			job.Row += rows;
			if (job.Row < extent.Height) continue;
			job.Row = 0;
			if (blur && job.Pass == 0) {
				job.Pass = 1;
				continue;
			}
			job.Pass = 0;
			if (blur) {
				job.Pool[size_t(job.Scratch)].Free = true;
				job.Scratch = -1;
			}
			for (const size_t read : inputs)
				if (--job.Readers[read] == 0) {
					job.Pool[size_t(job.Images[read])].Free = true;
					job.Images[read] = -1;
				}
			++job.Position;
		}
		state.Timestamps.Mark(timingSlot, command);
		job.Dispatches += dispatches;
		const bool finished = job.Position == job.Execution.Order.size();
		SDL_GPUTexture *publicationTarget = nullptr;
		const auto &binding = graph.Document.Outputs[request.Output];
		if (finished) {
			publicationTarget = Allocate(Device, published, PUBLICATION_USAGE, state);
			if (!publicationTarget) return cancel({}, "GPU output allocation failed");
			const auto &image = job.Pool[size_t(job.Images[target])];
			if (!Publish(
					command,
					state,
					Textures.PixelSampler(),
					image.Texture,
					image.Image,
					publicationTarget,
					published,
					PublicationFormat(binding.Format, binding.Space)
				)) {
				Release(Device, publicationTarget, published.Extent.Bytes, state);
				return cancel({}, "GPU publication recording failed");
			}
			state.Timestamps.Mark(timingSlot, command);
		}
		if (dispatches == 0 && !finished) {
			SDL_CancelGPUCommandBuffer(command);
			state.Timestamps.Abandon(timingSlot);
			return ImageGraphEvaluation::Pending;
		}
		ImageGraphGpuState::Reservation reservation;
		if (finished &&
			!state.Reserve(Textures, graph.Owner, request.Published, published.Extent.Bytes, reservation)) {
			Release(Device, publicationTarget, published.Extent.Bytes, state);
			return cancel({}, "texture publication budget exceeded");
		}
		state.JobFence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
		if (!state.JobFence) {
			if (finished) {
				state.Cancel(Textures, reservation);
				Release(Device, publicationTarget, published.Extent.Bytes, state);
			}
			state.Timestamps.Abandon(timingSlot);
			return fail({}, "GPU submission failed");
		}
		state.Timestamps.Submitted(timingSlot);
		if (timingSlot < ImageGraphGpuTimings::SLOTS)
			state.TimedWorks[timingSlot] = {
				request.Published, core::Clock::Nanoseconds(), finished ? published.Extent.Bytes : 0
			};
		++state.Profile.CommandBuffers;
		state.Profile.ComputeDispatches += dispatches;
		core::Metrics::Count("render.imagegraph.dispatches", dispatches);
		core::Metrics::Count("render.imagegraph.command_buffers", 1);
		diagnostic = {};
		if (!finished) return ImageGraphEvaluation::Pending;
		// SDL keeps a released texture alive until submitted readers complete.
		auto publication =
			std::find_if(graph.Publications.begin(), graph.Publications.end(), [&](const auto &entry) {
				return entry.Name == request.Published;
			});
		const size_t retiredBytes =
			publication == graph.Publications.end() ? 0 : publication->Image.Extent.Bytes;
		Release(
			Device,
			state.Commit(Textures, reservation, publicationTarget, published, binding.Space, binding.Format),
			retiredBytes,
			state
		);
		const ImageGraphGpuPublication entry{
			request.Published,
			publicationTarget,
			published,
			binding.Space,
			binding.Format,
			request.PublicationSignature
		};
		if (publication == graph.Publications.end())
			graph.Publications.push_back(entry);
		else
			*publication = entry;
		state.AbandonJob(Device);
		++ResourceEpoch;
		++state.Profile.Evaluations;
		state.Profile.CopiedBytes += published.Extent.Bytes;
		core::Metrics::Count("render.imagegraph.published_bytes", published.Extent.Bytes);
		return ImageGraphEvaluation::Updated;
	}

	core::Name ImageGraphNeededSource(const Renderer &renderer, core::Name owner, core::Name name) {
		const auto &State = RendererAccess::State(renderer);
		if (!State) return {};
		const auto found = State->ImageGraphs.Documents.find(imagegraph_gpu_detail::Key(owner, name));
		return found == State->ImageGraphs.Documents.end() ? core::Name{} : found->second.NeededSource;
	}

	core::Name ImageGraphMissingSource(const Renderer &renderer, core::Name owner, core::Name name) {
		const auto &State = RendererAccess::State(renderer);
		if (!State) return {};
		const auto found = State->ImageGraphs.Documents.find(imagegraph_gpu_detail::Key(owner, name));
		return found == State->ImageGraphs.Documents.end() ? core::Name{} : found->second.MissingSource;
	}

	ImageGraphEvaluation EvaluateImageGraph(
		Renderer &renderer,
		core::Name owner,
		core::Name name,
		std::string_view output,
		core::Name publishedTexture,
		imagegraph::Diagnostic &diagnostic
	) {
		auto &State = RendererAccess::State(renderer);
		RendererAccess::RequireOwningThread(renderer, "EvaluateImageGraph");
		ENGINE_PROFILE_CAT("imagegraph evaluation", core::ProfileCategory::Images);
		using namespace imagegraph_gpu_detail;
		const auto refuse = [&](std::string_view node, std::string_view message) {
			Refuse(diagnostic, node, message);
			return ImageGraphEvaluation::Refused;
		};
		if (!State || !State->Device || !publishedTexture.IsValid())
			return refuse({}, "renderer or output name unavailable");
		auto &state = State->ImageGraphs;
		state.CollectDue(State->Device);
		const auto found = state.Documents.find(Key(owner, name));
		if (found == state.Documents.end()) return refuse({}, "imagegraph is not installed for this owner");
		auto &graph = found->second;
		size_t outputIndex = 0;
		if (output.empty()) {
			if (graph.Document.Outputs.size() != 1) return refuse({}, "select one named output explicitly");
		} else {
			const auto selected = std::find_if(
				graph.Document.Outputs.begin(), graph.Document.Outputs.end(), [&](const auto &binding) {
					return binding.Name == output;
				}
			);
			if (selected == graph.Document.Outputs.end()) return refuse({}, "selected output does not exist");
			outputIndex = static_cast<size_t>(selected - graph.Document.Outputs.begin());
		}
		graph.NeededSource = {};
		graph.MissingSource = {};
		const size_t targetIndex = graph.Plan.Outputs[outputIndex];
		const auto space = graph.Document.Outputs[outputIndex].Space;
		const auto format = graph.Document.Outputs[outputIndex].Format;
		const auto intermediateFormat =
			graph.Document.Storage == imagegraph::Precision::Wide ? WIDE_FORMAT : BYTE_FORMAT;
		const auto publicationFormat = PublicationFormat(format, space);
		std::array<uint8_t, imagegraph::Limits::MaximumNodes> needed{};
		std::array<uint64_t, imagegraph::Limits::MaximumNodes> signatures{};
		std::array<SDL_GPUTexture *, imagegraph::Limits::MaximumNodes> sourceTextures{};
		std::array<assets::TextureFormat, imagegraph::Limits::MaximumNodes> sourceFormats{};
		needed[targetIndex] = 1;
		for (auto node = graph.Plan.Order.rbegin(); node != graph.Plan.Order.rend(); ++node)
			if (needed[*node])
				for (size_t input : graph.Plan.Inputs[*node])
					needed[input] = 1;
		for (size_t index : graph.Plan.Order) {
			if (!needed[index]) continue;
			uint64_t signature = graph.Nodes[index].AuthoredSignature;
			for (size_t input : graph.Plan.Inputs[index])
				signature = Fold(signature, signatures[input]);
			if (const auto *source = std::get_if<imagegraph::Source>(&graph.Document.Nodes[index].Value)) {
				const auto *binding = SourceBinding(graph, *source);
				sourceTextures[index] = State->Textures.Find(binding->Texture, binding->Owner);
				if (binding->ContentAddressed)
					sourceFormats[index] = binding->Format;
				else if (!sourceTextures[index] ||
						 !State->Textures.FormatOf(binding->Texture, sourceFormats[index], binding->Owner)) {
					graph.MissingSource = binding->Texture;
					return refuse(graph.Document.Nodes[index].Id, "resident source is unavailable");
				}
				if (binding->Owner == owner && binding->Texture == publishedTexture)
					return refuse(
						graph.Document.Nodes[index].Id, "an output cannot be its own resident source"
					);
				signature = Fold(signature, Key(binding->Owner, binding->Texture));
				if (!binding->ContentAddressed)
					signature = Fold(signature, State->Textures.RevisionOf(binding->Texture, binding->Owner));
			}
			signatures[index] = signature;
		}
		auto publication =
			std::find_if(graph.Publications.begin(), graph.Publications.end(), [&](const auto &binding) {
				return binding.Name == publishedTexture;
			});
		const uint64_t publicationSignature =
			Fold(Fold(signatures[targetIndex], static_cast<uint64_t>(space)), static_cast<uint64_t>(format));
		if (publication != graph.Publications.end() &&
			State->Textures.Find(publishedTexture, owner) != publication->Texture)
			return refuse({}, "published output was replaced by another content owner");
		// The target's signature covers its whole cone, resident or not.
		if (publication != graph.Publications.end() && publication->Signature == publicationSignature) {
			++state.Profile.CacheHits;
			core::Metrics::Count("render.imagegraph.cache_hits", 1);
			diagnostic = {};
			return ImageGraphEvaluation::Reused;
		}
		if (publication == graph.Publications.end() &&
			graph.Publications.size() >= imagegraph::Limits::MaximumOutputs)
			return refuse({}, "published output count exceeded");
		if (publication == graph.Publications.end() && State->Textures.Find(publishedTexture, owner))
			return refuse({}, "output name already contains unrelated content");
		// One graph may read another's published output as a source (scripts chain
		// graphs with `imagegraph-instance://key#output`). A chain that leads back to
		// this graph would be feedback that document cycle checks cannot see, so walk
		// from each graph this one reads and refuse when the walk reaches this one.
		const auto publisherOf = [&](core::Name texture,
									 core::Name textureOwner) -> const ImageGraphGpuDocument * {
			for (const auto &[otherKey, other] : state.Documents) {
				(void)otherKey;
				if (other.Owner != textureOwner) continue;
				for (const auto &published : other.Publications)
					if (published.Name == texture) return &other;
			}
			return nullptr;
		};
		for (size_t index : graph.Plan.Order) {
			if (!needed[index] || !sourceTextures[index]) continue;
			const auto *source = std::get_if<imagegraph::Source>(&graph.Document.Nodes[index].Value);
			const auto *binding = source ? SourceBinding(graph, *source) : nullptr;
			const ImageGraphGpuDocument *first =
				binding ? publisherOf(binding->Texture, binding->Owner) : nullptr;
			if (first == nullptr) continue;
			std::vector<const ImageGraphGpuDocument *> pending{first}, seen;
			while (!pending.empty()) {
				const ImageGraphGpuDocument *current = pending.back();
				pending.pop_back();
				if (current == &graph)
					return refuse(
						graph.Document.Nodes[index].Id, "graph sources form a cycle through other graphs"
					);
				if (std::find(seen.begin(), seen.end(), current) != seen.end()) continue;
				seen.push_back(current);
				for (const auto &read : current->Sources)
					if (const auto *next = publisherOf(read.Texture, read.Owner)) pending.push_back(next);
			}
		}
		auto pending = std::find_if(
			state.PendingSubmissions.begin(), state.PendingSubmissions.end(), [](const auto &slot) {
				return slot.Fence == nullptr;
			}
		);
		if (pending == state.PendingSubmissions.end()) return ImageGraphEvaluation::Pending;
		const auto started = std::chrono::steady_clock::now();
		std::array<SDL_GPUTexture *, imagegraph::Limits::MaximumNodes> textures{};
		std::array<ImageGraphGpuUniforms, imagegraph::Limits::MaximumNodes> uniforms{};
		// Which nodes this evaluation works out, and which of them it needs a new texture for.
		std::array<uint8_t, imagegraph::Limits::MaximumNodes> drawn{};
		std::array<uint8_t, imagegraph::Limits::MaximumNodes> allocated{};
		// What each node writes: its resident image where that fits, a new one otherwise.
		std::array<ImageGraphGpuImage, imagegraph::Limits::MaximumNodes> images{};
		imagegraph::ExecutionPlan execution;
		SDL_GPUTexture *publicationTarget = nullptr;
		bool allocatedPublication = false;
		ImageGraphGpuState::Reservation reservation;
		bool reserved = false;
		bool committed = false;
		bool borrowedExecution = false;
		uint64_t executionSignature = Fold(graph.GeometrySignature, targetIndex);
		ImageGraphGpuImage published;
		SDL_GPUCommandBuffer *command = nullptr;
		uint32_t timingSlot = ImageGraphGpuTimings::NO_SLOT;
		const auto cleanup = [&] {
			if (committed) return;
			if (command) {
				SDL_CancelGPUCommandBuffer(command);
				command = nullptr;
			}
			state.Timestamps.Abandon(timingSlot);
			if (reserved) {
				state.Cancel(State->Textures, reservation);
				reserved = false;
			}
			for (size_t index = 0; index < graph.Nodes.size(); ++index) {
				if (allocated[index]) {
					Release(State->Device, textures[index], images[index].Extent.Bytes, state);
					allocated[index] = 0;
				}
			}
			if (allocatedPublication) {
				Release(State->Device, publicationTarget, published.Extent.Bytes, state);
				allocatedPublication = false;
			}
			if (borrowedExecution) {
				graph.Executions[outputIndex] = std::move(execution);
				borrowedExecution = false;
			}
		};
		try {
			std::array<std::array<uint32_t, 2>, imagegraph::Limits::MaximumNodes> sourceShapes{};
			for (size_t index : graph.Plan.Order) {
				const auto *source = std::get_if<imagegraph::Source>(&graph.Document.Nodes[index].Value);
				if (!needed[index] || !source) continue;
				const auto *binding = SourceBinding(graph, *source);
				uint32_t width = binding->Width, height = binding->Height;
				if (!binding->ContentAddressed)
					State->Textures.SizeOf(binding->Texture, width, height, binding->Owner);
				sourceShapes[index] = {width, height};
				executionSignature = Fold(Fold(Fold(executionSignature, index), width), height);
			}
			if (graph.ExecutionSignatures[outputIndex] == executionSignature &&
				!graph.Executions[outputIndex].Order.empty()) {
				execution = std::move(graph.Executions[outputIndex]);
				borrowedExecution = true;
			} else {
				std::vector<imagegraph::SourceExtent> sources;
				sources.reserve(graph.Sources.size());
				for (size_t index : graph.Plan.Order)
					if (needed[index] && sourceShapes[index][0] != 0)
						sources.push_back(
							{graph.Document.Nodes[index].Id, sourceShapes[index][0], sourceShapes[index][1]}
						);
				if (!imagegraph::Prepare(graph.Document, graph.Plan, output, sources, execution, diagnostic))
					return ImageGraphEvaluation::Refused;
			}
			std::array<core::ChannelLayout, imagegraph::Limits::MaximumNodes> sourceLayouts{};
			for (size_t index : execution.Order) {
				const auto *source = std::get_if<imagegraph::Source>(&graph.Document.Nodes[index].Value);
				if (!source) continue;
				const auto *binding = SourceBinding(graph, *source);
				sourceLayouts[index] = SourceLayout(
					sourceFormats[index],
					source->Interpretation,
					binding->ContentAddressed ? binding->Layout
											  : State->Textures.LayoutOf(binding->Texture, binding->Owner)
				);
			}
			imagegraph::ChannelLayouts(graph.Document, graph.Plan, sourceLayouts, state.Layouts);
			std::array<uint8_t, imagegraph::Limits::MaximumNodes> fits{};
			for (size_t index : execution.Order) {
				const auto &resident = graph.Nodes[index];
				const auto &layout = state.Layouts[index];
				images[index] =
					IntermediateImage(state, execution.Extents[index], intermediateFormat, layout);
				if (!Fits(resident.Image, images[index], intermediateFormat, layout)) continue;
				images[index] = resident.Image;
				fits[index] = resident.Texture != nullptr;
			}
			// Only what the output still lacks is drawn. A fused shader leaves nodes without an image,
			// and one of those counts for nothing until a node that is drawn reads it.
			const auto stale = [&](size_t index) {
				return !fits[index] || graph.Nodes[index].AcceptedSignature != signatures[index];
			};
			drawn[targetIndex] = stale(targetIndex);
			for (auto node = execution.Order.rbegin(); node != execution.Order.rend(); ++node) {
				if (!drawn[*node]) continue;
				const bool moved = graph.Nodes[*node].ComputedSignature != signatures[*node];
				for (const size_t input : graph.Plan.Inputs[*node]) {
					drawn[input] |= uint8_t(stale(input));
					auto &read = graph.Nodes[input];
					if (moved && (!drawn[input] || read.ComputedSignature == signatures[input]))
						read.Kept = true;
				}
			}
			std::vector<size_t> drawing;
			drawing.reserve(execution.Order.size());
			std::array<uint8_t, imagegraph::Limits::MaximumNodes> kept{};
			for (size_t index : execution.Order) {
				if (!drawn[index]) continue;
				drawing.push_back(index);
				kept[index] = index == targetIndex || graph.Nodes[index].Kept;
				const auto input = graph.Plan.Inputs[index].empty()
									   ? execution.Extents[index]
									   : execution.Extents[graph.Plan.Inputs[index][0]];
				if (!Uniforms(
						graph.Document.Nodes[index],
						execution.Extents[index],
						input,
						sourceFormats[index],
						uniforms[index],
						diagnostic
					)) {
					cleanup();
					return ImageGraphEvaluation::Refused;
				}
			}
			const ImageGraphFusedPlan *fused = nullptr;
			if (execution.PixelWork <= state.Bound.ResidentWork)
				fused = state.Fuse(
					State->Device,
					State->Binary,
					graph,
					{drawing, graph.Plan.Inputs, uniforms, images, kept, intermediateFormat == WIDE_FORMAT}
				);
			// The nodes whose image this evaluation writes.
			std::array<uint8_t, imagegraph::Limits::MaximumNodes> written{};
			if (fused != nullptr) {
				for (const ImageGraphFusedPass &pass : fused->Passes)
					for (const uint32_t index : pass.Writes)
						written[index] = 1;
			} else
				written = drawn;
			size_t newBytes = 0;
			std::array<ImageGraphGpuImage, ImageGraphGpuState::MAXIMUM_SCRATCHES> newScratches{};
			size_t newScratchCount = 0;
			for (size_t index : drawing) {
				allocated[index] = written[index] && !fits[index];
				if (allocated[index]) newBytes += images[index].Extent.Bytes;
				if (std::holds_alternative<imagegraph::Blur>(graph.Document.Nodes[index].Value)) {
					const auto scratch = ScratchImage(state, images[index]);
					const bool held =
						std::any_of(state.Scratches.begin(), state.Scratches.end(), [&](const auto &spare) {
							return spare.Image == scratch;
						});
					const auto counted = newScratches.begin() + static_cast<ptrdiff_t>(newScratchCount);
					if (!held && newScratchCount < newScratches.size() &&
						std::find(newScratches.begin(), counted, scratch) == counted) {
						newScratches[newScratchCount++] = scratch;
						newBytes += scratch.Extent.Bytes;
					}
				}
			}
			const auto &outputLayout = state.Layouts[targetIndex];
			published =
				PublicationImage(state, execution.Extents[targetIndex], publicationFormat, outputLayout);
			allocatedPublication = publication == graph.Publications.end() || publication->Space != space ||
								   publication->Format != format ||
								   !Fits(publication->Image, published, publicationFormat, outputLayout);
			if (allocatedPublication)
				newBytes += published.Extent.Bytes;
			else
				published = publication->Image;
			if (!State->EnsureImageGraphPublication(FormatSlot(PUBLICATIONS, published.Storage.Format))) {
				cleanup();
				return refuse({}, "GPU output format is unavailable");
			}
			// A graph that keeps changing stays resident and redraws only its moving cone, rather
			// than being sliced from nothing every frame, while a still one holds the budget.
			if (execution.PixelWork <= state.Bound.ResidentWork)
				state.EvictResting(State->Device, graph, newBytes);
			if (execution.PixelWork > state.Bound.ResidentWork ||
				state.Profile.ResidentBytes > state.Bound.Resident ||
				newBytes > state.Bound.Resident - state.Profile.ResidentBytes) {
				const uint64_t signature = Fold(publicationSignature, executionSignature);
				const auto result = State->AdvanceImageGraphJob(
					{graph, publishedTexture, signature, publicationSignature, outputIndex},
					execution,
					sourceTextures,
					sourceFormats,
					published,
					diagnostic
				);
				graph.Executions[outputIndex] = std::move(execution);
				graph.ExecutionSignatures[outputIndex] = executionSignature;
				borrowedExecution = false;
				return result;
			}
			for (size_t index : execution.Order) {
				const auto *source = std::get_if<imagegraph::Source>(&graph.Document.Nodes[index].Value);
				if (!source || sourceTextures[index] || !drawn[index]) continue;
				cleanup();
				graph.NeededSource = SourceBinding(graph, *source)->Texture;
				return ImageGraphEvaluation::Pending;
			}
			// A slice job for this output, left when the graph came to fit, would hold its pool
			// until another job took its place.
			if (state.Job.Graph == &graph && state.Job.Published == publishedTexture)
				state.AbandonJob(State->Device);
			if (!state.Reserve(
					State->Textures, owner, publishedTexture, published.Extent.Bytes, reservation
				)) {
				cleanup();
				return refuse({}, "texture publication budget exceeded");
			}
			reserved = true;
			for (size_t index : execution.Order) {
				if (!allocated[index]) {
					textures[index] = graph.Nodes[index].Texture;
					continue;
				}
				textures[index] = Allocate(State->Device, images[index], INTERMEDIATE_USAGE, state);
				if (!textures[index]) {
					cleanup();
					return refuse(graph.Document.Nodes[index].Id, "GPU intermediate allocation failed");
				}
			}
			publicationTarget = allocatedPublication
									? Allocate(State->Device, published, PUBLICATION_USAGE, state)
									: publication->Texture;
			if (!publicationTarget) {
				cleanup();
				return refuse({}, "GPU output allocation failed");
			}
			command = SDL_AcquireGPUCommandBuffer(State->Device);
			if (!command) {
				cleanup();
				return refuse({}, "GPU command acquisition failed");
			}
			timingSlot = state.Timestamps.Begin(command);
			uint64_t dispatches = 0, fusedDispatches = 0;
			const auto draw = [&](size_t index) {
				std::array<SDL_GPUTexture *, imagegraph::Limits::MaximumInputs> inputs{};
				inputs.fill(State->FallbackTexture);
				if (sourceTextures[index]) inputs[0] = sourceTextures[index];
				for (size_t slot = 0; slot < graph.Plan.Inputs[index].size(); ++slot)
					inputs[slot] = textures[graph.Plan.Inputs[index][slot]];
				const auto record = [&](SDL_GPUTexture *target,
										const ImageGraphGpuImage &image,
										const ImageGraphGpuUniforms &values) {
					SDL_GPUComputePipeline *pipeline = State->ImageGraphPipeline(image.Storage.Format);
					if (!target || !pipeline) return false;
					++dispatches;
					return RecordImageGraphNode(
						command,
						pipeline,
						State->Textures.PixelSampler(),
						inputs,
						target,
						values,
						image.Storage.Selection()
					);
				};
				bool recorded = true;
				if (std::holds_alternative<imagegraph::Blur>(graph.Document.Nodes[index].Value)) {
					// Rows into wide scratch, then columns into the node's own storage.
					const auto image = ScratchImage(state, images[index]);
					SDL_GPUTexture *scratch = state.TakeScratch(State->Device, image);
					ImageGraphGpuUniforms pass = uniforms[index];
					pass.Control[3] = 0;
					recorded = record(scratch, image, pass);
					pass.Control[3] = 1;
					inputs[0] = scratch;
					recorded = recorded && record(textures[index], images[index], pass);
				} else
					recorded = record(textures[index], images[index], uniforms[index]);
				return recorded;
			};
			const auto drawFused = [&](const ImageGraphFusedPass &pass, const ImageGraphProgram &program) {
				std::array<SDL_GPUTexture *, ImageGraphFusionLimits::READS> reads{};
				std::array<SDL_GPUTexture *, ImageGraphFusionLimits::WRITES> writes{};
				for (size_t binding = 0; binding < pass.Reads.size(); ++binding)
					reads[binding] = textures[pass.Reads[binding]];
				for (size_t binding = 0; binding < pass.Writes.size(); ++binding)
					writes[binding] = textures[pass.Writes[binding]];
				PackImageGraphNumbers(pass, uniforms, state.Numbers);
				++dispatches;
				++fusedDispatches;
				return RecordFusedImageGraphPass(
					command,
					program.Pipeline.load(),
					State->Textures.PixelSampler(),
					std::span(reads).first(pass.Reads.size()),
					std::span(writes).first(pass.Writes.size()),
					state.Numbers,
					execution.Extents[pass.Nodes.front()]
				);
			};
			const auto refuseDraw = [&](size_t index) {
				cleanup();
				return refuse(graph.Document.Nodes[index].Id, "GPU compute recording failed");
			};
			if (fused != nullptr) {
				for (size_t at = 0; at < fused->Passes.size(); ++at) {
					const ImageGraphFusedPass &pass = fused->Passes[at];
					const auto &program = fused->Programs[at];
					if (program != nullptr ? !drawFused(pass, *program) : !draw(pass.Nodes.front()))
						return refuseDraw(pass.Nodes.front());
				}
			} else
				for (const size_t index : drawing)
					if (!draw(index)) return refuseDraw(index);
			state.Timestamps.Mark(timingSlot, command);
			if (!Publish(
					command,
					state,
					State->Textures.PixelSampler(),
					textures[targetIndex],
					images[targetIndex],
					publicationTarget,
					published,
					publicationFormat
				)) {
				cleanup();
				return refuse({}, "GPU publication recording failed");
			}
			state.Timestamps.Mark(timingSlot, command);
			SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
			command = nullptr; // SDL consumes the command buffer even when submission fails.
			if (!fence) {
				cleanup();
				return refuse({}, "GPU submission failed");
			}
			pending->Fence = fence;
			state.Timestamps.Submitted(timingSlot);
			if (timingSlot < ImageGraphGpuTimings::SLOTS)
				state.TimedWorks[timingSlot] = {
					publishedTexture, core::Clock::Nanoseconds(), published.Extent.Bytes, ++state.Sequence
				};
			const auto retire = [&](SDL_GPUTexture *texture, size_t bytes) {
				if (!texture) return;
				pending->Retired[pending->Count] = texture;
				pending->Bytes[pending->Count++] = bytes;
			};
			graph.FusedRun = fused != nullptr ? graph.FusedRun + 1 : 0;
			for (size_t index : drawing) {
				auto &resident = graph.Nodes[index];
				resident.ComputedSignature = signatures[index];
				if (!written[index]) {
					// Kept for a while, as a change of what moves brings the one-node shader back.
					if (graph.FusedRun < state.Bound.ReleaseAfter) continue;
					retire(resident.Texture, resident.Image.Extent.Bytes);
					resident.Texture = nullptr;
					resident.AcceptedSignature = 0;
					resident.Image = images[index];
					continue;
				}
				if (allocated[index]) retire(resident.Texture, resident.Image.Extent.Bytes);
				resident.Texture = textures[index];
				resident.Image = images[index];
				resident.AcceptedSignature = signatures[index];
			}
			if (allocatedPublication) {
				const size_t retiredBytes =
					publication == graph.Publications.end() ? 0 : publication->Image.Extent.Bytes;
				retire(
					state.Commit(State->Textures, reservation, publicationTarget, published, space, format),
					retiredBytes
				);
			} else
				state.Touch(State->Textures, owner, publishedTexture);
			if (publication == graph.Publications.end()) {
				graph.Publications.push_back(
					{publishedTexture, publicationTarget, published, space, format, publicationSignature}
				);
			} else
				*publication = {
					publishedTexture, publicationTarget, published, space, format, publicationSignature
				};
			++State->ResourceEpoch;
			++state.Profile.Evaluations;
			++state.Profile.CommandBuffers;
			state.Profile.ComputeDispatches += dispatches;
			state.Profile.FusedDispatches += fusedDispatches;
			state.Profile.CopiedBytes += published.Extent.Bytes;
			state.Profile.CpuRecordingMicroseconds =
				std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - started).count();
			graph.Executions[outputIndex] = std::move(execution);
			graph.ExecutionSignatures[outputIndex] = executionSignature;
			graph.Changed = std::chrono::steady_clock::now();
			committed = true;
			core::Metrics::Count("render.imagegraph.dispatches", dispatches);
			core::Metrics::Count("render.imagegraph.fused_dispatches", fusedDispatches);
			core::Metrics::Count("render.imagegraph.command_buffers", 1);
			core::Metrics::Count("render.imagegraph.published_bytes", published.Extent.Bytes);
			diagnostic = {};
			return ImageGraphEvaluation::Updated;
		} catch (const std::bad_alloc &) {
			// Instrumentation cannot roll back pixels already submitted and committed.
			if (committed) {
				diagnostic = {};
				return ImageGraphEvaluation::Updated;
			}
			cleanup();
			return refuse({}, "imagegraph evaluation allocation refused");
		}
	}

	bool DropImageGraph(Renderer &renderer, core::Name owner, core::Name name) {
		auto &State = RendererAccess::State(renderer);
		RendererAccess::RequireOwningThread(renderer, "DropImageGraph");
		if (!State || !State->Device) return false;
		const auto found = State->ImageGraphs.Documents.find(imagegraph_gpu_detail::Key(owner, name));
		if (found == State->ImageGraphs.Documents.end()) return false;
		State->ImageGraphs.Collect(State->Device);
		State->ImageGraphs.ReleaseDocument(State->Device, State->Textures, found->second);
		State->ImageGraphs.Documents.erase(found);
		++State->ResourceEpoch;
		return true;
	}
	ImageGraphStatistics ImageGraphProfile(Renderer &renderer) {
		auto &State = RendererAccess::State(renderer);
		RendererAccess::RequireOwningThread(renderer, "ImageGraphProfile");
		if (!State || !State->Device) return {};
		State->ImageGraphs.Collect(State->Device);
		return State->ImageGraphs.Profile;
	}
}
