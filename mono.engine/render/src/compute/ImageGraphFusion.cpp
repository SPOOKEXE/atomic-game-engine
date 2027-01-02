#include "compute/ImageGraphFusion.hpp"

#include "resources/EngineShaderSources.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>

#include <algorithm>
#include <bit>
#include <format>
#include <iterator>
#include <map>
#include <numeric>
#include <stdexcept>
#include <tuple>
#include <variant>

namespace engine::render {
	namespace {
		namespace ig = imagegraph;

		template <class Kind, size_t Index = 0> constexpr uint32_t KindOf() {
			if constexpr (std::is_same_v<std::variant_alternative_t<Index, ig::Operation>, Kind>)
				return Index;
			else
				return KindOf<Kind, Index + 1>();
		}
		// As `Control[0]` holds them.
		enum : uint32_t {
			SOURCE = KindOf<ig::Source>(),
			SOLID = KindOf<ig::Solid>(),
			RESIZE = KindOf<ig::Resize>(),
			CROP = KindOf<ig::Crop>(),
			TRANSFORM = KindOf<ig::Transform>(),
			FLIP = KindOf<ig::Flip>(),
			BLEND = KindOf<ig::Blend>(),
			NOISE = KindOf<ig::Noise>(),
			VORONOI = KindOf<ig::Voronoi>(),
			GRADIENT = KindOf<ig::Gradient>(),
			WAVE = KindOf<ig::Wave>(),
			RAMP = KindOf<ig::Ramp>(),
			LEVELS = KindOf<ig::Levels>(),
			MATH = KindOf<ig::Math>(),
			CHANNELS = KindOf<ig::Channels>(),
			INVERT = KindOf<ig::Invert>(),
			BLUR = KindOf<ig::Blur>(),
			NORMAL = KindOf<ig::NormalMap>(),
			WARP = KindOf<ig::Warp>(),
			LOOKUP = KindOf<ig::Lookup>(),
			PROJECT = KindOf<ig::Project>(),
			CURVES = KindOf<ig::Curves>(),
			NORMAL_BLEND = KindOf<ig::NormalBlend>(),
			REDUCE = KindOf<ig::Reduce>(),
			SCATTER = KindOf<ig::Scatter>(),
			PHASOR = KindOf<ig::Phasor>(),
			POLAR = KindOf<ig::Polar>()
		};

		bool Generates(uint32_t kind) {
			return kind == NOISE || kind == VORONOI || kind == GRADIENT || kind == WAVE || kind == PHASOR;
		}

		// The parts of a node's numbers that its kind reads and that may move without another shader.
		struct Moving {
			bool Colour = false, Affine = false, Parameters = false, First = false, Second = false;
			// One bit for each component of Region.
			uint32_t Region = 0;
			uint32_t StopPositions = 0, StopColours = 0;

			size_t Count() const {
				return size_t(Colour) + Affine + Parameters + First + Second + (Region != 0) +
					   (StopPositions + 3) / 4 + StopColours;
			}
		};
		Moving MovingOf(const ImageGraphGpuUniforms &node) {
			const auto stops = static_cast<uint32_t>(node.Region[0]);
			switch (node.Control[0]) {
			case SOLID:
				return {.Colour = true};
			case CROP:
				return {.Region = 3};
			case TRANSFORM:
				return {.Affine = true, .Parameters = true};
			case BLEND:
				return {.Parameters = true};
			case NOISE:
			case WAVE:
			case PHASOR:
				return {.First = true, .Second = true, .Region = 1};
			case VORONOI:
				return {.First = true, .Region = 1};
			case SCATTER:
				// The second says whether there is a density.
				return {.First = true, .Second = true, .Region = 1 | 4 | 8};
			case GRADIENT:
			case MATH:
			case NORMAL:
			case WARP:
			case LOOKUP:
			case NORMAL_BLEND:
			case POLAR:
				return {.First = true};
			case LEVELS:
				return {.First = true, .Second = true};
			case RAMP:
				return {.StopPositions = stops, .StopColours = stops};
			case CURVES:
				return {.StopColours = stops};
			case PROJECT:
				return {.First = true, .Second = true, .StopColours = 3};
			default:
				return {};
			}
		}

		// Whether a node reads an input away from its own pixel, so that it needs the image.
		bool Samples(const ImageGraphFusionInput &input, size_t node, size_t slot) {
			const uint32_t kind = input.Numbers[node].Control[0];
			if (DrawsAlone(input.Numbers[node]) || kind == SCATTER) return true;
			if (Generates(kind)) {
				const auto &own = input.Images[node].Extent,
						   &read = input.Images[input.Inputs[node][slot]].Extent;
				return own.Width != read.Width || own.Height != read.Height;
			}
			const bool elsewhere = kind == RESIZE || kind == CROP || kind == TRANSFORM || kind == FLIP ||
								   kind == NORMAL || kind == WARP || kind == LOOKUP || kind == PROJECT;
			return elsewhere && slot == 0;
		}

		const char *FormatName(SDL_GPUTextureFormat format) {
			switch (format) {
			case SDL_GPU_TEXTUREFORMAT_R8_UNORM:
				return "r8";
			case SDL_GPU_TEXTUREFORMAT_R8G8_UNORM:
				return "rg8";
			case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM:
				return "rgba8";
			case SDL_GPU_TEXTUREFORMAT_R16_UNORM:
				return "r16";
			case SDL_GPU_TEXTUREFORMAT_R16G16_UNORM:
				return "rg16";
			case SDL_GPU_TEXTUREFORMAT_R16G16B16A16_UNORM:
				return "rgba16";
			default:
				throw std::logic_error("an image graph node is stored in a format no shader writes");
			}
		}

		// Who reads and writes what, for one input.
		class Cutter {
		  public:
			explicit Cutter(const ImageGraphFusionInput &input)
				: Input(input), Place(input.Images.size(), NOWHERE), Readers(input.Images.size()),
				  Pass(input.Images.size(), 0) {
				for (size_t at = 0; at < input.Order.size(); ++at)
					Place[input.Order[at]] = at;
				for (const size_t node : input.Order)
					for (size_t slot = 0; slot < input.Inputs[node].size(); ++slot)
						Readers[input.Inputs[node][slot]].push_back({node, Samples(input, node, slot)});
			}

			std::vector<ImageGraphFusedPass> Cut() {
				// Each node as late as its readers allow, so a value read once sits beside its reader.
				std::vector<int> level(Input.Images.size(), 0);
				for (auto node = Input.Order.rbegin(); node != Input.Order.rend(); ++node)
					for (const Reader &reader : Readers[*node])
						level[*node] = std::min(
							level[*node],
							level[reader.Node] - int(reader.Sampled || DrawsAlone(Input.Numbers[*node]))
						);
				std::map<std::tuple<int, uint32_t, uint32_t, size_t>, std::vector<size_t>> shares;
				for (const size_t node : Input.Order) {
					const auto &extent = Input.Images[node].Extent;
					// Nobody else shares the pass of a node that is drawn alone.
					const size_t alone = DrawsAlone(Input.Numbers[node]) ? node + 1 : 0;
					shares[{level[node], extent.Width, extent.Height, alone}].push_back(node);
				}
				std::vector<ImageGraphFusedPass> passes;
				for (const auto &[key, nodes] : shares)
					Fill(nodes, passes);
				return passes;
			}

			void Bind(ImageGraphFusedPass &pass) {
				Mark(pass.Nodes);
				for (const uint32_t node : pass.Nodes) {
					if (Leaves(node)) pass.Writes.push_back(node);
					for (size_t slot = 0; slot < Input.Inputs[node].size(); ++slot) {
						const auto read = static_cast<uint32_t>(Input.Inputs[node][slot]);
						if (Comes(node, slot) && std::ranges::find(pass.Reads, read) == pass.Reads.end())
							pass.Reads.push_back(read);
					}
				}
			}

		  private:
			static constexpr size_t NOWHERE = ~size_t(0);
			struct Reader {
				size_t Node;
				bool Sampled;
			};

			void Mark(const auto &nodes) {
				++Current;
				for (const size_t node : nodes)
					Pass[node] = Current;
			}
			// Whether the marked pass has to write this node of its own.
			bool Leaves(size_t node) const {
				return Input.Kept[node] || std::ranges::any_of(Readers[node], [&](const Reader &reader) {
						   return reader.Sampled || Pass[reader.Node] != Current;
					   });
			}
			// Whether the marked pass reads this input from an image.
			bool Comes(size_t node, size_t slot) const {
				return Pass[Input.Inputs[node][slot]] != Current || Samples(Input, node, slot);
			}
			bool Fits(const std::vector<size_t> &nodes) {
				if (nodes.size() > ImageGraphFusionLimits::NODES) return false;
				Mark(nodes);
				size_t writes = 0, numbers = 0;
				std::vector<size_t> reads;
				for (const size_t node : nodes) {
					writes += Leaves(node);
					numbers += MovingOf(Input.Numbers[node]).Count();
					for (size_t slot = 0; slot < Input.Inputs[node].size(); ++slot)
						if (Comes(node, slot)) reads.push_back(Input.Inputs[node][slot]);
				}
				std::ranges::sort(reads);
				reads.erase(std::unique(reads.begin(), reads.end()), reads.end());
				return writes <= ImageGraphFusionLimits::WRITES &&
					   reads.size() <= ImageGraphFusionLimits::READS &&
					   numbers <= ImageGraphFusionLimits::NUMBERS;
			}

			// Puts nodes of one level and size into as few passes as hold them. Nodes that hand each
			// other values stay together where they fit.
			void Fill(const std::vector<size_t> &nodes, std::vector<ImageGraphFusedPass> &passes) {
				std::map<size_t, size_t> parent;
				for (const size_t node : nodes)
					parent[node] = node;
				const auto root = [&](size_t node) {
					while (parent[node] != node)
						node = parent[node];
					return node;
				};
				for (const size_t node : nodes)
					for (size_t slot = 0; slot < Input.Inputs[node].size(); ++slot)
						if (const size_t read = Input.Inputs[node][slot];
							parent.contains(read) && !Samples(Input, node, slot))
							parent[root(node)] = root(read);
				std::vector<std::vector<size_t>> pieces;
				std::map<size_t, size_t> pieceOf;
				for (const size_t node : nodes) {
					const auto [at, fresh] = pieceOf.try_emplace(root(node), pieces.size());
					if (fresh) pieces.emplace_back();
					pieces[at->second].push_back(node);
				}
				std::vector<size_t> open;
				const auto close = [&] {
					if (open.empty()) return;
					std::ranges::sort(open, {}, [&](size_t node) { return Place[node]; });
					auto &taken = passes.emplace_back().Nodes;
					for (const size_t node : open)
						taken.push_back(static_cast<uint32_t>(node));
					open.clear();
				};
				for (const auto &piece : pieces) {
					std::vector<size_t> together = open;
					together.insert(together.end(), piece.begin(), piece.end());
					if (Fits(together)) {
						open = std::move(together);
						continue;
					}
					close();
					// Too much for one pass on its own, so it is cut in drawing order.
					for (const size_t node : piece) {
						open.push_back(node);
						if (open.size() == 1 || Fits(open)) continue;
						open.pop_back();
						close();
						open.push_back(node);
					}
				}
				close();
			}

			const ImageGraphFusionInput &Input;
			std::vector<size_t> Place;
			std::vector<std::vector<Reader>> Readers;
			// Which marking each node was last part of.
			std::vector<uint32_t> Pass;
			uint32_t Current = 0;
		};

		// The call that draws a node, given how each input is reached.
		std::string Call(const ImageGraphFusionInput &input, size_t node, const ImageGraphFusedPass &pass) {
			const ImageGraphGpuUniforms &numbers = input.Numbers[node];
			const auto &inputs = input.Inputs[node];
			const auto value = [&](size_t slot) {
				return slot < inputs.size() ? std::format("v{}", inputs[slot]) : std::string("vec4(0.0)");
			};
			const auto image = [&](size_t slot) {
				return std::format(
					"image{}", std::ranges::find(pass.Reads, uint32_t(inputs[slot])) - pass.Reads.begin()
				);
			};
			const auto place = [&]() -> std::string {
				if (inputs.empty()) return "Centre(pixel)";
				if (Samples(input, node, 0)) return std::format("Position({}, pixel)", image(0));
				return value(0) + ".rg / 255.0";
			};
			switch (numbers.Control[0]) {
			case SOLID:
				return "node.Colour";
			case RESIZE:
				return std::format("Resized({}, pixel)", image(0));
			case CROP:
				return std::format("Cropped({}, pixel)", image(0));
			case TRANSFORM:
				return std::format("Transformed({}, pixel)", image(0));
			case FLIP:
				return std::format("Flipped({}, pixel)", image(0));
			case BLEND:
				return std::format("Blended({}, {}, {})", value(0), value(1), value(2));
			case NOISE:
				return std::format("NoiseAt({})", place());
			case VORONOI:
				return std::format("VoronoiAt({})", place());
			case GRADIENT:
				return std::format("GradientAt({})", place());
			case WAVE:
				return std::format("Grey(WaveAt({}))", place());
			case PHASOR:
				return std::format("Grey(PhasorAt({}))", place());
			case POLAR:
				return "PolarAt(Centre(pixel))";
			case RAMP:
				return std::format("Ramped({})", value(0));
			case LEVELS:
				return std::format("Levelled({})", value(0));
			case MATH:
				return std::format("Calculated({}, {})", value(0), value(1));
			case CHANNELS: {
				std::string picked("vec4(");
				for (size_t channel = 0; channel < 4; ++channel) {
					const int32_t pick = numbers.Region[channel];
					if (channel != 0) picked.append(", ");
					if (pick < 0)
						picked.append(pick == -1 ? "0.0" : "255.0");
					else
						picked.append(value(size_t(pick) >> 2)).append(".").push_back("rgba"[pick & 3]);
				}
				return picked.append(")");
			}
			case INVERT:
				return std::format("Inverted({})", value(0));
			case NORMAL:
				return std::format("NormalAt({}, pixel)", image(0));
			case WARP:
				return std::format("Warped({}, {}, pixel)", image(0), value(1));
			case LOOKUP:
				return std::format("LookedUp({}, {})", image(0), value(1));
			case PROJECT:
				return std::format("Projected({}, {}, {})", image(0), value(1), value(2));
			case CURVES:
				return std::format("Curved({})", value(0));
			case NORMAL_BLEND:
				return std::format("BlendNormals({}, {})", value(0), value(1));
			case SCATTER:
				// Without a density Region says so, and the second image is never read.
				return std::format("Scattered({}, {}, pixel)", image(0), image(inputs.size() > 1 ? 1 : 0));
			default:
				throw std::logic_error("an image graph kind has no fused form");
			}
		}

		// Sets `node` up for one node whose numbers begin at `at` in the block. Reads them in the order
		// that `PackImageGraphNumbers` writes them in.
		std::string Prepare(const ImageGraphGpuUniforms &numbers, size_t at) {
			const Moving moving = MovingOf(numbers);
			std::string text;
			const auto out = std::back_inserter(text);
			const auto &control = numbers.Control;
			std::format_to(
				out,
				"\tnode.Control = uvec4({}u, {}u, {}u, {}u);\n",
				control[0],
				control[1],
				control[2],
				control[3]
			);
			const auto &extents = numbers.Extents;
			std::format_to(
				out,
				"\tnode.Extents = ivec4({}, {}, {}, {});\n",
				extents[0],
				extents[1],
				extents[2],
				extents[3]
			);
			text.append("\tnode.Region = ivec4(");
			for (size_t part = 0; part < 4; ++part) {
				if (part != 0) text.append(", ");
				if ((moving.Region >> part & 1) != 0)
					std::format_to(out, "int(numbers.v[{}][{}])", at, part);
				else
					std::format_to(out, "{}", numbers.Region[part]);
			}
			text.append(");\n");
			at += moving.Region != 0;
			const auto field = [&](bool moves, std::string_view name) {
				if (!moves) return;
				std::format_to(out, "\tnode.{} = uintBitsToFloat(numbers.v[{}]);\n", name, at++);
			};
			field(moving.Colour, "Colour");
			field(moving.Affine, "Affine");
			field(moving.Parameters, "Parameters");
			field(moving.First, "Values[0]");
			field(moving.Second, "Values[1]");
			if (moving.StopPositions != 0) {
				std::format_to(out, "\tstopPositions = {};\n", at);
				at += (moving.StopPositions + 3) / 4;
			}
			if (moving.StopColours != 0) std::format_to(out, "\tstopColours = {};\n", at);
			return text;
		}

		std::string Write(const ImageGraphFusionInput &input, const ImageGraphFusedPass &pass) {
			std::string body;
			const auto main = std::back_inserter(body);
			size_t at = 0;
			// Values that another pass worked out.
			for (size_t binding = 0; binding < pass.Reads.size(); ++binding) {
				const uint32_t read = pass.Reads[binding];
				const bool here = std::ranges::any_of(pass.Nodes, [&](uint32_t node) {
					const auto &inputs = input.Inputs[node];
					for (size_t slot = 0; slot < inputs.size(); ++slot)
						if (inputs[slot] == read && !Samples(input, node, slot)) return true;
					return false;
				});
				if (here) std::format_to(main, "\tvec4 v{} = Read(image{}, pixel);\n", read, binding);
			}
			for (const uint32_t node : pass.Nodes) {
				body.append(Prepare(input.Numbers[node], at));
				at += MovingOf(input.Numbers[node]).Count();
				std::format_to(main, "\tvec4 v{} = Quantize({});\n", node, Call(input, node, pass));
			}
			for (size_t binding = 0; binding < pass.Writes.size(); ++binding) {
				const uint32_t node = pass.Writes[binding];
				const auto &layout = input.Images[node].Storage.Layout;
				std::format_to(
					main,
					"\timageStore(target{}, pixel, vec4(v{}[{}], v{}[{}], v{}[{}], v{}[{}]) / 255.0);\n",
					binding,
					node,
					layout.Source(0),
					node,
					layout.Source(1),
					node,
					layout.Source(2),
					node,
					layout.Source(3)
				);
			}

			std::string text(
				"#version 450\n// Several image graph nodes, written by ImageGraphFusion.cpp.\n"
			);
			const auto out = std::back_inserter(text);
			if (input.Wide) text.append("#define IMAGEGRAPH_WIDE 1\n");
			text.append("layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;\n");
			for (size_t binding = 0; binding < pass.Reads.size(); ++binding)
				std::format_to(
					out, "layout(set = 0, binding = {}) uniform sampler2D image{};\n", binding, binding
				);
			for (size_t binding = 0; binding < pass.Writes.size(); ++binding)
				std::format_to(
					out,
					"layout(set = 1, binding = {}, {}) writeonly uniform image2D target{};\n",
					binding,
					FormatName(input.Images[pass.Writes[binding]].Storage.Format),
					binding
				);
			std::format_to(
				out,
				"layout(set = 2, binding = 0, std140) uniform Numbers {{ uvec4 v[{}]; }} numbers;\n",
				std::max<size_t>(at, 1)
			);
			text.append(R"(
struct Node {
	uvec4 Control;
	ivec4 Extents;
	ivec4 Region;
	vec4 Colour;
	vec4 Affine;
	vec4 Parameters;
	vec4 Values[2];
};
Node node;
int stopPositions, stopColours;
float StopPosition(int index) {
	return uintBitsToFloat(numbers.v[stopPositions + index / 4][index % 4]);
}
vec4 StopColour(int index) {
	return uintBitsToFloat(numbers.v[stopColours + index]);
}
)");
			text.append(IMAGEGRAPH_KINDS_GLSL);
			const auto &extent = input.Images[pass.Nodes.front()].Extent;
			std::format_to(
				out,
				"\nvoid main() {{\n\tivec2 pixel = ivec2(gl_GlobalInvocationID.xy);\n"
				"\tif (any(greaterThanEqual(pixel, ivec2({}, {})))) return;\n",
				extent.Width,
				extent.Height
			);
			return text.append(body).append("}\n");
		}
	}

	bool DrawsAlone(const ImageGraphGpuUniforms &numbers) {
		return numbers.Control[0] == SOURCE || numbers.Control[0] == BLUR || numbers.Control[0] == REDUCE;
	}

	uint64_t ImageGraphFusionKey(const ImageGraphFusionInput &input) {
		uint64_t key = 14695981039346656037ull;
		const auto fold = [&](uint64_t word) { key = (key ^ word) * 1099511628211ull ^ key >> 32; };
		fold(input.Wide);
		for (const size_t node : input.Order) {
			const ImageGraphGpuUniforms &numbers = input.Numbers[node];
			const Moving moving = MovingOf(numbers);
			fold(node << 1 | uint64_t(input.Kept[node] != 0));
			for (const uint32_t word : numbers.Control)
				fold(word);
			for (const int32_t word : numbers.Extents)
				fold(static_cast<uint32_t>(word));
			for (size_t part = 0; part < 4; ++part)
				fold((moving.Region >> part & 1) != 0 ? 0 : static_cast<uint32_t>(numbers.Region[part]));
			fold(uint64_t(input.Images[node].Storage.Format) << 32 | input.Images[node].Storage.Selection());
		}
		return key;
	}

	std::vector<ImageGraphFusedPass> FuseImageGraph(const ImageGraphFusionInput &input) {
		ENGINE_PROFILE_CAT("imagegraph fuse", core::ProfileCategory::Images);
		ENGINE_DELTA("render.imagegraph.fuse");
		Cutter cutter(input);
		std::vector<ImageGraphFusedPass> passes = cutter.Cut();
		for (ImageGraphFusedPass &pass : passes) {
			cutter.Bind(pass);
			// One node gains nothing over the shader that is there already.
			if (pass.Nodes.size() > 1) pass.Source = Write(input, pass);
		}
		return passes;
	}

	void PackImageGraphNumbers(
		const ImageGraphFusedPass &pass,
		std::span<const ImageGraphGpuUniforms> numbers,
		std::vector<std::array<uint32_t, 4>> &out
	) {
		out.clear();
		const auto put = [&](const std::array<float, 4> &value) {
			out.push_back(std::bit_cast<std::array<uint32_t, 4>>(value));
		};
		for (const uint32_t node : pass.Nodes) {
			const ImageGraphGpuUniforms &own = numbers[node];
			const Moving moving = MovingOf(own);
			if (moving.Region != 0) out.push_back(std::bit_cast<std::array<uint32_t, 4>>(own.Region));
			if (moving.Colour) put(own.Colour);
			if (moving.Affine) put(own.Affine);
			if (moving.Parameters) put(own.Parameters);
			if (moving.First) put(own.Values[0]);
			if (moving.Second) put(own.Values[1]);
			for (size_t row = 0; row < (moving.StopPositions + 3) / 4; ++row)
				put(own.StopPositions[row]);
			for (size_t stop = 0; stop < moving.StopColours; ++stop)
				put(own.StopColours[stop]);
		}
		// A block is never empty.
		if (out.empty()) out.push_back({});
	}
}
