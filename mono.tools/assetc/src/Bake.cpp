#include "CookCache.hpp"
#include "FlipbookSource.hpp"
#include "MaterialSource.hpp"
#include "ModelParts.hpp"
#include "SourceReads.hpp"

#include <engine/assets/ContentHash.hpp>
#include <engine/assets/Material.hpp>
#include <engine/assets/Mesh.hpp>
#include <engine/assets/MeshDecimate.hpp>
#include <engine/assets/MeshOptimize.hpp>
#include <engine/assets/Resample.hpp>
#include <engine/assets/TextureSequence.hpp>
#include <engine/assets/WorkLog.hpp>
#include <engine/bake/Flipbook.hpp>
#include <engine/bake/GifSequence.hpp>
#include <engine/bake/GltfPack.hpp>
#include <engine/bake/ImageGraph.hpp>
#include <engine/bake/Importer.hpp>
#include <engine/bake/Model.hpp>
#include <engine/bake/TextureEncode.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/imagegraph/Reference.hpp>
#include <engine/scene/content/StockShaders.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>

#include <algorithm>
#include <array>
#include <assetc/Bake.hpp>
#include <assetc/ImageGraph.hpp>
#include <assetc/Procedural.hpp>
#include <cmath>
#include <map>
#include <set>
#include <span>
#include <sstream>
#include <string_view>
#include <unordered_map>

namespace assetc {

	namespace fs = std::filesystem;

	namespace {
		using engine::assets::AssetKind;
		using engine::assets::ContentHash;
		using engine::assets::DeliveryProfile;
		using engine::assets::Hasher;
		using engine::assets::TextureData;
		using engine::assets::TextureFormat;
		using engine::assets::WorkScope;
		using engine::assets::WorkStage;
		using engine::bake::Importer;
		using engine::bake::ImportSeverity;

		// Raised when this tool gives other bytes for the same source and
		// settings, so no older cook answers for a newer one.
		constexpr uint32_t COOKER_VERSION = 3;

		// Extensions recognized by the runtime asset catalogue.
		constexpr std::string_view MESH_EXTENSION = ".amesh";
		constexpr std::string_view TEXTURE_EXTENSION = ".atex";
		constexpr std::string_view SEQUENCE_EXTENSION = ".aseq";
		constexpr std::string_view MATERIAL_EXTENSION = ".amat";

		// A source that only describes the picture beside it.
		constexpr std::string_view FLIPBOOK_EXTENSION = ".flipbook";

		// Names that are the hash of what they hold.
		constexpr std::string_view GRAPH_SOURCES = "__imagegraph_sources/";

		std::string Lowered(std::string text) {
			std::transform(text.begin(), text.end(), text.begin(), [](char value) {
				return (value >= 'A' && value <= 'Z') ? static_cast<char>(value - 'A' + 'a') : value;
			});
			return text;
		}

		// Manifest paths use forward slashes on every platform.
		std::string Slashed(std::string text) {
			std::replace(text.begin(), text.end(), '\\', '/');
			return text;
		}

		std::string ExtensionOf(std::string_view path) {
			const size_t dot = path.find_last_of('.');
			if (dot == std::string_view::npos || path.find('/', dot) != std::string_view::npos) {
				return {};
			}
			return Lowered(std::string(path.substr(dot)));
		}

		std::string WithoutExtension(std::string_view path) {
			const size_t dot = path.find_last_of('.');
			if (dot == std::string_view::npos || path.find('/', dot) != std::string_view::npos) {
				return std::string(path);
			}
			return std::string(path.substr(0, dot));
		}

		std::string DirectoryOf(std::string_view path) {
			const size_t slash = path.find_last_of('/');
			return slash == std::string_view::npos ? std::string() : std::string(path.substr(0, slash));
		}

		// **`.mat` is a source and `.amat` is what it bakes to**, the same split
		// `.png` and `.atex` have. What is inside a `.mat` is lines of text
		// somebody or something wrote, and a runtime parses no text.
		bool IsMaterial(std::string_view extension) {
			return extension == ".mat";
		}

		// Whether a map is a texture of the content store, by the whole name it has there:
		// `materials/grass.atex`. A name without a folder, or one that steps with `.` or `..`,
		// means a file near the material.
		bool IsStoreTexture(std::string_view name) {
			if (!name.ends_with(TEXTURE_EXTENSION) || name.find('/') == std::string_view::npos) return false;
			while (!name.empty()) {
				const size_t slash = std::min(name.find('/'), name.size());
				const std::string_view part = name.substr(0, slash);
				if (part.empty() || part == "." || part == "..") return false;
				name.remove_prefix(std::min(slash + 1, name.size()));
			}
			return true;
		}

		const engine::bake::ImporterRegistry &RegistryOf(const Settings &settings) {
			return settings.Importers != nullptr ? *settings.Importers
												 : engine::bake::ImporterRegistry::BuiltIn();
		}

		// Resolves relative references without allowing traversal outside the tree.
		bool Resolve(std::string_view directory, std::string_view relative, std::string &out) {
			std::vector<std::string> parts;

			const auto push = [&parts](std::string_view text) {
				size_t start = 0;
				while (start <= text.size()) {
					const size_t slash = std::min(text.find('/', start), text.size());
					const std::string_view part = text.substr(start, slash - start);
					start = slash + 1;

					if (part.empty() || part == ".") {
						continue;
					}
					if (part == "..") {
						if (parts.empty()) {
							return false;
						}
						parts.pop_back();
						continue;
					}
					parts.emplace_back(part);
				}
				return true;
			};

			if (!push(directory) || !push(relative)) {
				return false;
			}

			out.clear();
			for (const std::string &part : parts) {
				if (!out.empty()) {
					out.push_back('/');
				}
				out += part;
			}
			return !out.empty();
		}

		// Where in the input a file that `source` names is.
		//
		// **The caller's resolver first, because it knows things the tree cannot.**
		// A flattened store has no `tex/` folder beside the model; see
		// `Settings::ResolveTexture`. False only for a name outside the input.
		bool Locate(
			const Settings &settings, const std::string &source, const std::string &named, std::string &out
		) {
			if (settings.ResolveTexture) {
				const bool known = settings.ResolveTexture(source, named, out);
				SourceReads::NoteAnswer(
					source + "\n" + named, known ? std::string_view(out) : std::string_view()
				);
				if (known) return true;
			}
			return Resolve(DirectoryOf(source), named, out);
		}

		std::string NameIn(const engine::bake::ImporterRegistry &registry, std::string_view path) {
			const std::string extension = ExtensionOf(path);
			if (extension == ".imagegraph") return WithoutExtension(path) + std::string(TEXTURE_EXTENSION);
			if (IsMaterial(extension)) return WithoutExtension(path) + std::string(MATERIAL_EXTENSION);
			if (extension == ".rga") return WithoutExtension(path) + ".aproc";
			if (const Importer *row = registry.ForName(path)) {
				if (row->Model) return WithoutExtension(path) + std::string(MESH_EXTENSION);
				if (row->Image || row->Drawing)
					return WithoutExtension(path) + std::string(TEXTURE_EXTENSION);
			}
			return std::string(path);
		}

		// Splits `stones.imagegraph#normal` into the file and the output of it.
		std::pair<std::string, std::string> SplitOutput(std::string_view named) {
			const size_t mark = named.rfind('#');
			if (mark == std::string_view::npos || ExtensionOf(named.substr(0, mark)) != ".imagegraph")
				return {std::string(named), {}};
			return {std::string(named.substr(0, mark)), std::string(named.substr(mark + 1))};
		}

		// The texture one output of a graph with several gives.
		std::string GraphOutputName(std::string_view graph, std::string_view output) {
			return WithoutExtension(graph) + "." + std::string(output) + std::string(TEXTURE_EXTENSION);
		}

		// What the whole input says about one source, or about one output of a graph as
		// `graph.imagegraph#output`.
		struct Roles {
			std::set<std::string> Numeric;
			std::set<std::string> Display;
			// The numeric ones that never shrink: scatter maps hold single grains, which a
			// smaller copy would blend, and a material may ask for it.
			std::set<std::string> Whole;
		};

		// Turns one source into its rows, with every payload in memory.
		//
		// One object a source. Nothing in here writes to the output, so a cook is
		// a function of what it reads.
		class Cook {
		  public:
			// @param called What the work log calls the source.
			Cook(
				const Settings &settings,
				const Roles &roles,
				const std::string &relative,
				const std::string &called
			)
				: Options(settings), Role(roles), Relative(relative), Called(called),
				  Extension(ExtensionOf(relative)), Registry(RegistryOf(settings)),
				  Layout{settings.FlipbookSide, settings.FlipbookFrames, settings.FlipbookFps} {}

			CookResult Run() {
				if (Options.LiveImageGraphs && Relative.starts_with(GRAPH_SOURCES))
					Fail("source art cannot use the reserved live graph dependency directory");
				else if (Extension == ".imagegraph")
					Graph();
				else if (Extension == ".rga")
					Procedural();
				else
					File();
				return std::move(Out);
			}

		  private:
			bool StaticFlipbook() const {
				return Layout.Side != 0 || Layout.Frames != 0;
			}

			// What a `.flipbook` beside the picture says goes before the settings of
			// the run, so one folder can hold sheets of different shapes. False when
			// it failed.
			bool ReadLayout() {
				const std::string beside = WithoutExtension(Relative) + std::string(FLIPBOOK_EXTENSION);
				if (!SourceExists(Options.Input / beside)) return true;
				std::string reason;
				if (!ReadFlipbookSource(ReadSource(Options.Input / beside), Layout, reason))
					return Fail(reason, beside), false;
				return true;
			}

			void Tell(ImportSeverity severity, std::string node, std::string reason) {
				Out.Notes.push_back({severity, Relative, std::move(node), std::move(reason)});
			}

			// The source gave nothing. A row says so, because a caller lists rows.
			void Fail(std::string reason, std::string node = {}) {
				Baked row;
				row.Source = Relative;
				row.Failure = node.empty() ? reason : node + ": " + reason;
				Out.Rows.push_back(std::move(row));
				Out.Payloads.emplace_back();
				Out.Failures++;
				Tell(ImportSeverity::Error, std::move(node), std::move(reason));
			}

			void Refuse(std::string reason) {
				Fail(std::move(reason));
				Out.Failures--;
				Out.Refused++;
			}

			Baked &
			Add(std::string output,
				AssetKind kind,
				std::vector<std::byte> bytes,
				DeliveryProfile profile = DeliveryProfile::Base) {
				Baked row;
				row.Source = Relative;
				row.Output = engine::assets::VariantName(profile, output);
				row.Kind = kind;
				row.Profile = profile;
				row.Bytes = bytes.size();
				Out.Payloads.push_back(Hasher::Of(bytes));
				row.Payload = std::move(bytes);
				Out.Rows.push_back(std::move(row));
				return Out.Rows.back();
			}

			// The name another source's texture has once it is baked. `wanted` is the output
			// of a graph that the reference names, or empty.
			bool TextureName(
				const std::string &resolved,
				const std::string &wanted,
				bool numeric,
				std::string &name,
				std::string &reason
			) const {
				if (ExtensionOf(resolved) != ".imagegraph") {
					name = NameIn(Registry, resolved);
					return true;
				}
				// A graph that is not here yet has the name it would have.
				if (!Options.LiveImageGraphs && !SourceExists(Options.Input / resolved)) {
					name = wanted.empty() ? NameIn(Registry, resolved) : GraphOutputName(resolved, wanted);
					return true;
				}
				engine::imagegraph::Document graph;
				if (!ReadImageGraphProject(Options.Input, Options.Input / resolved, graph, reason))
					return false;
				const std::string &chosen = wanted.empty() ? Options.ImageGraphOutput : wanted;
				const auto output =
					std::find_if(graph.Outputs.begin(), graph.Outputs.end(), [&](const auto &candidate) {
						return chosen.empty() ? graph.Outputs.size() == 1 : candidate.Name == chosen;
					});
				if (output == graph.Outputs.end()) {
					reason = chosen.empty()
								 ? "'" + resolved + "' has several outputs; name one of them after a #"
								 : "'" + resolved + "' has no output '" + chosen + "'";
					return false;
				}
				if (!Options.LiveImageGraphs) {
					if (!Options.ImageGraphOutput.empty() && output->Name != Options.ImageGraphOutput) {
						reason = "this run bakes only the output '" + Options.ImageGraphOutput + "'";
						return false;
					}
					const bool several = Options.ImageGraphOutput.empty() && graph.Outputs.size() > 1;
					name = several ? GraphOutputName(resolved, output->Name) : NameIn(Registry, resolved);
					return true;
				}
				const auto expected =
					numeric ? engine::imagegraph::OutputSpace::Linear : engine::imagegraph::OutputSpace::SRGB;
				if (output->Space != expected) {
					reason = "live graph output space does not match material or model map";
					return false;
				}
				name = "imagegraph://" + WithoutExtension(resolved) + ".aimagegraph#" + output->Name;
				return true;
			}

			bool Cap(TextureData &texture, std::string &reason) const {
				const uint32_t longest = std::max(texture.Width, texture.Height);
				if (Options.MaximumTexture == 0 || longest <= Options.MaximumTexture) return true;
				const double scale = static_cast<double>(Options.MaximumTexture) / longest;
				TextureData resized;
				if (!engine::assets::ResizeImage(
						texture,
						std::max<uint32_t>(1, static_cast<uint32_t>(texture.Width * scale)),
						std::max<uint32_t>(1, static_cast<uint32_t>(texture.Height * scale)),
						resized
					)) {
					reason = "the texture cannot be resized";
					return false;
				}
				texture = std::move(resized);
				return true;
			}

			// Halves a material's number map as often as the run asks. Read by averages of
			// four texels, so the result is the level a mip chain would have next.
			bool Shrink(TextureData &texture, std::string &reason) const {
				if (texture.IsFlipbook()) return true;
				for (uint32_t times = Options.MapShrink; times > 1; times /= 2) {
					if (std::min(texture.Width, texture.Height) / 2 < SMALLEST_SHRUNK_MAP) return true;
					TextureData half;
					if (!engine::assets::ResizeImage(texture, texture.Width / 2, texture.Height / 2, half)) {
						reason = "the map cannot be made smaller";
						return false;
					}
					texture = std::move(half);
				}
				return true;
			}

			// The size cap, then the mip chain. Everything before this changes the
			// pixels the levels are filtered from.
			bool Finish(TextureData &texture, std::string &reason) const {
				const WorkScope work(Called, WorkStage::Mips);
				if (!Cap(texture, reason)) return false;
				if (Options.Mipmaps && texture.Mips.empty() && !engine::assets::BuildMipChain(texture)) {
					reason = "the mip chain cannot be built";
					return false;
				}
				return true;
			}

			// Writes a finished texture and the copies the profiles want of it.
			bool AddTexture(const std::string &name, const TextureData &texture, std::string &reason) {
				engine::core::ByteWriter plain;
				if (!engine::assets::Texture::Write(plain, texture)) {
					reason = "the pipeline produced a texture the format cannot hold";
					return false;
				}
				// Two profiles with one shape share the encoded bytes.
				std::map<std::pair<engine::bake::BlockFamily, uint32_t>, std::vector<std::byte>> made;
				for (const DeliveryProfile profile : Options.Profiles) {
					if (profile == DeliveryProfile::Base) continue;
					const bool phone = profile == DeliveryProfile::Mobile;
					const auto family =
						phone ? engine::bake::BlockFamily::Astc : engine::bake::BlockFamily::Bc;
					const uint32_t cap = phone ? Options.MobileTexture : 0;
					auto [bytes, fresh] = made.try_emplace({family, cap});
					if (fresh && !Encode(texture, family, cap, bytes->second, reason)) return false;
					// No bytes: the copy would be the plain asset over again.
					if (!bytes->second.empty()) Add(name, AssetKind::Texture, bytes->second, profile);
				}
				Add(name, AssetKind::Texture, plain.TakeBytes());
				return true;
			}

			bool Encode(
				const TextureData &texture,
				engine::bake::BlockFamily family,
				uint32_t cap,
				std::vector<std::byte> &out,
				std::string &reason
			) const {
				const WorkScope work(Called, WorkStage::Encode);
				const TextureData *from = &texture;
				TextureData shaped;

				// A smaller copy starts at a level that is already filtered.
				size_t dropped = 0;
				if (cap > 0) {
					while (dropped < texture.Mips.size() &&
						   std::max(
							   engine::assets::MipExtent(texture.Width, static_cast<uint32_t>(dropped)),
							   engine::assets::MipExtent(texture.Height, static_cast<uint32_t>(dropped))
						   ) > cap)
						dropped++;
				}
				// A grid of frames keeps a whole number of pixels in each cell.
				if (dropped > 0 && !texture.IsFlipbook()) {
					shaped = texture;
					shaped.Width = engine::assets::MipExtent(texture.Width, static_cast<uint32_t>(dropped));
					shaped.Height = engine::assets::MipExtent(texture.Height, static_cast<uint32_t>(dropped));
					shaped.Pixels = std::move(shaped.Mips[dropped - 1]);
					shaped.Mips.erase(
						shaped.Mips.begin(), shaped.Mips.begin() + static_cast<ptrdiff_t>(dropped)
					);
					from = &shaped;
				}

				// Blocks are four pixels a side, and Direct3D refuses a base level
				// that is not whole blocks.
				const bool eightBit = from->Format == TextureFormat::RGBA8 ||
									  from->Format == TextureFormat::RGBA8_LINEAR ||
									  from->Format == TextureFormat::R8;
				if (eightBit && !texture.IsFlipbook() && (from->Width % 4 != 0 || from->Height % 4 != 0)) {
					const auto whole = [](uint32_t side) { return std::max<uint32_t>(4, side / 4 * 4); };
					TextureData fitted;
					if (!engine::assets::ResizeImage(
							*from, whole(from->Width), whole(from->Height), fitted
						) ||
						(!texture.Mips.empty() && !engine::assets::BuildMipChain(fitted))) {
						reason = "a device copy of the texture cannot be resized";
						return false;
					}
					shaped = std::move(fitted);
					from = &shaped;
				}

				const TextureFormat format = engine::bake::BlockFormatFor(*from, family);
				TextureData encoded;
				if (format != from->Format) {
					if (!engine::bake::EncodeBlocks(*from, format, encoded)) {
						reason = "a device copy of the texture cannot be compressed";
						return false;
					}
					from = &encoded;
				} else if (dropped == 0 || from == &texture) {
					return true;
				}
				engine::core::ByteWriter writer;
				if (!engine::assets::Texture::Write(writer, *from)) {
					reason = "a device copy of the texture is not one the format can hold";
					return false;
				}
				out = writer.TakeBytes();
				return true;
			}

			void Graph() {
				if (!Options.Content.Allows(engine::assets::FormOfName(Relative)))
					return Refuse("refused: image graph project content is turned off");
				const WorkScope work(Called, WorkStage::Graph);
				const fs::path project = Options.Input / Relative;
				engine::imagegraph::Document document;
				std::string reason;
				if (!ReadImageGraphProject(Options.Input, project, document, reason)) return Fail(reason);
				std::error_code sizeError;
				const auto projectBytes = fs::file_size(project, sizeError);
				if (!sizeError) Out.SourceBytes += projectBytes;
				if (Options.LiveImageGraphs) return LiveGraph(project, document);

				const auto resolver = [&](const engine::imagegraph::Source &source,
										  engine::imagegraph::Image &image,
										  std::string &sourceFailure) {
					return ReadImageGraphSourceFileTyped(
						Options.Input, project, source, Options.Content, image, sourceFailure
					);
				};
				// One output gives the texture the graph is named after. Several give one each.
				const bool several = Options.ImageGraphOutput.empty() && document.Outputs.size() > 1;
				std::vector<std::string_view> outputs;
				if (several)
					for (const auto &output : document.Outputs)
						outputs.push_back(output.Name);
				else
					outputs.push_back(Options.ImageGraphOutput);
				engine::imagegraph::Diagnostic diagnostic;
				std::vector<TextureData> textures;
				if (!engine::bake::BakeImageGraphOutputs(document, outputs, resolver, textures, diagnostic))
					return Fail(diagnostic.Message, diagnostic.Node);
				std::vector<bool> shrinks;
				for (size_t index = 0; index < outputs.size(); ++index) {
					const std::string named(outputs[index]);
					if (several && !engine::imagegraph::IsReferenceToken(named))
						return Fail("an output is part of a file's name, so it needs plain letters", named);
					const std::string only = document.Outputs.size() == 1 ? document.Outputs[0].Name : named;
					const auto read = [&](const std::set<std::string> &role) {
						return role.contains(Relative + "#" + only) || (!several && role.contains(Relative));
					};
					TextureData &texture = textures[index];
					if (read(Role.Numeric) && engine::assets::IsSRGB(texture.Format))
						return Fail(
							"image graph numeric material maps need an explicit linear output", named
						);
					if (read(Role.Display) && !engine::assets::IsSRGB(texture.Format))
						return Fail("image graph display material maps need an explicit sRGB output", named);
					shrinks.push_back(read(Role.Numeric) && !read(Role.Whole));
				}
				for (size_t index = 0; index < outputs.size(); ++index) {
					TextureData &texture = textures[index];
					if (StaticFlipbook()) {
						texture.FlipbookSide = Layout.Side;
						texture.FlipbookFrames = Layout.Frames;
						texture.FlipbookFrameRate = Layout.Fps;
					}
					const std::string name =
						several ? GraphOutputName(Relative, outputs[index]) : NameIn(Registry, Relative);
					if (!Cap(texture, reason) || (shrinks[index] && !Shrink(texture, reason)) ||
						!Finish(texture, reason) || !AddTexture(name, texture, reason))
						return Fail("image graph: " + reason);
				}
			}

			// The graph itself ships, with the exact pixels it samples beside it.
			// Those stay uncompressed on every machine: the graph computes on them.
			void LiveGraph(const fs::path &project, const engine::imagegraph::Document &document) {
				engine::bake::CookedImageGraph cooked;
				std::string reason;
				if (!CookImageGraphProject(
						Options.Input,
						project,
						document,
						WithoutExtension(Relative) + ".aimagegraph",
						Options.Content,
						cooked,
						reason
					))
					return Fail(reason);
				for (const auto &source : cooked.Sources) {
					engine::core::ByteWriter writer;
					if (!engine::assets::Texture::Write(writer, source.Texture))
						return Fail("live graph texture closure cannot be serialized");
					Add(source.Name, AssetKind::Texture, writer.TakeBytes());
				}
				const auto text = std::as_bytes(std::span(cooked.Text.data(), cooked.Text.size()));
				Add(cooked.Name, AssetKind::ImageGraph, {text.begin(), text.end()});
			}

			void Procedural() {
				if (!Options.Content.Allows(engine::assets::FormOfName(Relative)))
					return Refuse("refused: rga content is turned off");
				std::string reason;
				std::vector<uint8_t> artifact;
				if (!ReadProceduralArtifactFile(Options.Input, Relative, artifact, reason))
					return Fail(reason);
				Out.SourceBytes += artifact.size();
				engine::procedural::RegionResult checked;
				engine::procedural::Diagnostic diagnostic;
				engine::procedural::RegionScope scope;
				if (engine::procedural::DecodeRegionResult(artifact, checked, diagnostic) !=
						engine::procedural::Status::Ok ||
					!engine::procedural::ReadRegionKeyScope(checked.KeyBytes, scope))
					return Fail("procedural bake: invalid RGA1 scope");
				engine::bake::ProceduralBake cooked;
				if (!CookProceduralArtifact(artifact, scope, cooked, reason)) return Fail(reason);
				for (auto &mesh : cooked.Meshes)
					Add(mesh.Name, AssetKind::Mesh, std::move(mesh.Bytes));
				Add(NameIn(Registry, Relative), AssetKind::Data, std::move(cooked.DescriptionBytes));
			}

			void File() {
				if (Extension == ".gif") {
					std::error_code sizeError;
					const uintmax_t fileBytes = fs::file_size(Options.Input / Relative, sizeError);
					if (sizeError || fileBytes > engine::assets::TextureSequence::MAXIMUM_PIXEL_BYTES)
						return Fail("GIF source exceeds 256 MiB or is unavailable");
				}
				const std::vector<std::byte> bytes = ReadSource(Options.Input / Relative);
				Out.SourceBytes += bytes.size();
				if (bytes.empty()) return Fail("unreadable or empty");

				// **Before anything is decoded.** The point of a content flag is
				// that the parser is never reached. The name is asked first and
				// the bytes second, so a file that hides one form behind the name
				// of another is refused for what it is.
				if (!Admits(engine::assets::FormOfName(Relative))) return;
				if (IsMaterial(Extension)) return Material(bytes);
				// Facts about the picture beside it, which reads them itself.
				if (Extension == FLIPBOOK_EXTENSION) return;

				const Importer *named = Registry.ForName(Relative);
				if (named == nullptr || named->Scene) {
					// Preserve unknown files unless explicitly disabled. The output
					// tree is also the publisher's input.
					if (Options.CopyUnknown) Add(Relative, engine::assets::KindOfName(Relative), bytes);
					return;
				}
				const Importer *row = Registry.For(Relative, bytes);
				if (row != named && !Admits(row->Form)) return;
				if ((named->Model != nullptr) != (row->Model != nullptr) || row->Scene)
					return Fail("it is named as " + named->Name + " and holds " + row->Name);
				if (row->Model) return Model(*row, bytes);
				Image(*row, bytes);
			}

			bool Admits(engine::assets::ContentForm form) {
				if (Options.Content.Allows(form)) return true;
				Refuse(std::string("refused: ") + engine::assets::Describe(form) + " content is turned off");
				return false;
			}

			void Image(const Importer &row, const std::vector<std::byte> &bytes) {
				const bool numeric = Role.Numeric.contains(Relative);
				const bool display = Role.Display.contains(Relative);
				if (numeric && display)
					return Fail("a texture cannot be both display colour and numeric material data");
				if (!ReadLayout()) return;
				std::string reason;
				if (row.Name == "gif") {
					bool taken = false;
					if (!Sequence(bytes, numeric || display, taken)) return;
					if (taken) return;
				}

				TextureData texture;
				if (!Decode(row, bytes, texture)) return;
				if (!Cap(texture, reason)) return Fail(reason);
				// Metadata after the resize: the grid must divide the size it is
				// kept at.
				if (StaticFlipbook()) {
					if (!engine::bake::MarkFlipbook(texture, Layout.Side, Layout.Frames, Layout.Fps, reason))
						return Fail(reason);
				} else if (Layout.Fps > 0.0f && !engine::bake::RetimeFlipbook(texture, Layout.Fps, reason)) {
					return Fail(reason);
				}
				// The same bytes, read as numbers.
				if (numeric && texture.Format == TextureFormat::RGBA8)
					texture.Format = TextureFormat::RGBA8_LINEAR;
				if (numeric && !Role.Whole.contains(Relative) && !Shrink(texture, reason))
					return Fail(reason);
				if (!Finish(texture, reason) || !AddTexture(NameIn(Registry, Relative), texture, reason))
					Fail(reason);
			}

			// Pixels at the size they are kept at.
			bool Decode(const Importer &row, const std::vector<std::byte> &bytes, TextureData &texture) {
				const WorkScope work(Called, WorkStage::Decode);
				engine::bake::ImportNote refused;
				if (row.Drawing) {
					// **Drawn again at the cap rather than filtered down to it.**
					// Resampling would give edges belonging to the filter instead
					// of to the shapes. Zero asks for the size the drawing states.
					if (!row.Drawing(bytes, 0, 0, texture, refused))
						return Fail(refused.Reason, refused.Node), false;
					const uint32_t longest = std::max(texture.Width, texture.Height);
					if (Options.MaximumTexture == 0 || longest <= Options.MaximumTexture) return true;
					const double scale = static_cast<double>(Options.MaximumTexture) / longest;
					const auto width = std::max<uint32_t>(1, static_cast<uint32_t>(texture.Width * scale));
					const auto height = std::max<uint32_t>(1, static_cast<uint32_t>(texture.Height * scale));
					if (!row.Drawing(bytes, width, height, texture, refused))
						return Fail(refused.Reason, refused.Node), false;
					return true;
				}
				if (!row.Image(bytes, texture, refused)) return Fail(refused.Reason, refused.Node), false;
				return true;
			}

			// A GIF of more frames than a sheet holds becomes an ordered sequence
			// with each source delay intact. False when it failed.
			bool Sequence(const std::vector<std::byte> &bytes, bool material, bool &taken) {
				const WorkScope work(Called, WorkStage::Decode);
				engine::assets::TextureSequenceData sequence;
				std::string reason;
				if (!engine::bake::ReadGifSequence(bytes, sequence, reason))
					return Fail("GIF sequence: " + reason), false;
				taken = sequence.FrameDurations.size() > 256;
				if (!taken) return true;
				if (StaticFlipbook()) return Fail("GIF sequence cannot use a static flipbook layout"), false;
				if (material) return Fail("GIF sequence cannot be a material texture map"), false;
				if (Options.MaximumTexture != 0 &&
					std::max(sequence.Width, sequence.Height) > Options.MaximumTexture)
					return Fail("GIF sequence exceeds the frame dimension limit"), false;
				if (Layout.Fps != 0.0f || !std::isfinite(Layout.Fps)) {
					if (!std::isfinite(Layout.Fps) || Layout.Fps <= 0.0f || Layout.Fps >= 1000.0f)
						return Fail("GIF sequence needs FPS in (0, 1000)"), false;
					sequence.FrameDurations.assign(sequence.FrameDurations.size(), 1.0f / Layout.Fps);
				}
				engine::core::ByteWriter writer;
				if (!engine::assets::TextureSequence::Write(writer, sequence))
					return Fail("GIF sequence cannot be serialized"), false;
				Add(WithoutExtension(Relative) + std::string(SEQUENCE_EXTENSION),
					AssetKind::Animation,
					writer.TakeBytes());
				return true;
			}

			// The declaration of a surface shader: one beside the material, one at
			// the input's root, or a stock one.
			std::optional<std::string> ShaderNamed(std::string_view name) const {
				const std::string file = std::string(name) + ".glsl";
				std::string beside;
				for (const std::string &directory : {DirectoryOf(Relative), std::string()}) {
					if (!Resolve(directory, file, beside) || !SourceExists(Options.Input / beside)) continue;
					const std::vector<std::byte> text = ReadSource(Options.Input / beside);
					return std::string(reinterpret_cast<const char *>(text.data()), text.size());
				}
				if (const auto stock = engine::scene::StockSurfaceShader(name)) return std::string(*stock);
				return std::nullopt;
			}

			void Material(const std::vector<std::byte> &bytes) {
				const MaterialSource source = ReadMaterialSource(bytes);
				engine::assets::MaterialData material;

				std::string slots[2];
				bool sound = ConvertShaderKeys(
					source,
					Relative,
					[this](std::string_view name) { return ShaderNamed(name); },
					material,
					slots,
					Out.Notes
				);

				// **One rule for every map**, and the same `NameIn` a model's
				// texture goes through: a material naming `Bricks_Color.png` and a
				// tree holding `Bricks_Color.atex` have to line up.
				struct Map {
					const char *Key;
					const std::string &Named;
					std::string &Into;
					bool Numeric;
				};
				const Map maps[] = {
					{"colour", source.Colour, material.ColourMap, false},
					{"normal", source.Normal, material.NormalMap, true},
					{"roughness", source.Roughness, material.RoughnessMap, true},
					{"occlusion", source.Occlusion, material.OcclusionMap, true},
					{"height", source.Height, material.HeightMap, true},
					{"emissive", source.Emissive, material.EmissiveMap, false},
					{"metalness", source.Metalness, material.MetalnessMap, true},
					{"packed_pbr", source.PackedPbr, material.PackedPbrMap, true},
					{"scatter", source.Scatter, material.ScatterMap, true},
					{"texture 1", slots[0], material.Texture0, false},
					{"texture 2", slots[1], material.Texture1, false},
				};
				std::string reason;
				for (const Map &map : maps) {
					if (map.Named.empty()) continue;
					if (IsStoreTexture(map.Named)) {
						map.Into = map.Named;
						continue;
					}
					std::string resolved;
					const auto [file, output] = SplitOutput(map.Named);
					if (!Locate(Options, Relative, file, resolved)) {
						reason = "a map is outside the input tree";
					} else if (TextureName(resolved, output, map.Numeric, map.Into, reason)) {
						// A material may be baked before its picture is imported,
						// so this is a warning and the name stands.
						if (!SourceExists(Options.Input / resolved))
							Tell(
								ImportSeverity::Warning,
								map.Key,
								"'" + map.Named + "' is not in the input, so the map draws as if absent"
							);
						continue;
					}
					Tell(ImportSeverity::Error, map.Key, reason);
					sound = false;
				}

				if (!material.PackedPbrMap.empty()) {
					const auto channel = [](const std::string &text, uint8_t fallback) {
						if (text.empty()) return fallback;
						if (text == "r") return uint8_t{0};
						if (text == "g") return uint8_t{1};
						if (text == "b") return uint8_t{2};
						if (text == "a") return uint8_t{3};
						if (text == "none") return uint8_t{255};
						return uint8_t{254};
					};
					// `packed_pbr` alone is conventional ORM: AO/R, roughness/G,
					// metalness/B. Selectors make every other order explicit.
					material.RoughnessChannel = channel(source.PackedRoughness, 1);
					material.OcclusionChannel = channel(source.PackedOcclusion, 0);
					material.HeightChannel = channel(source.PackedHeight, 255);
					material.MetalnessChannel = channel(source.PackedMetalness, 2);
					if (material.RoughnessChannel == 254 || material.OcclusionChannel == 254 ||
						material.HeightChannel == 254 || material.MetalnessChannel == 254) {
						reason = "a packed PBR channel must be r, g, b, a, or none";
						Tell(ImportSeverity::Error, "packed_pbr", reason);
						sound = false;
					}
				}
				// What is wrong is left out and the rest still draws, but the run
				// says it failed. The row repeats the first reason for a caller that
				// only lists rows.
				if (AddMaterial(NameIn(Registry, Relative), material) && !sound) {
					const auto first = std::find_if(Out.Notes.begin(), Out.Notes.end(), [](const Note &note) {
						return note.Severity == ImportSeverity::Error;
					});
					Out.Rows.back().Failure = first->Node + ": " + first->Reason;
					Out.Failures++;
				}
			}

			bool AddMaterial(const std::string &name, const engine::assets::MaterialData &material) {
				engine::core::ByteWriter writer;
				if (!engine::assets::Material::Write(writer, material))
					return Fail("the material is not one the format can hold", name), false;
				Add(name, AssetKind::Material, writer.TakeBytes());
				return true;
			}

			void Model(const Importer &row, const std::vector<std::byte> &bytes) {
				engine::bake::ImportedModel model;
				engine::bake::ImportNote refused;
				std::vector<std::byte> joined;
				{
					const WorkScope work(Called, WorkStage::Decode);
					if (row.Form == engine::assets::ContentForm::Gltf &&
						!engine::bake::PackGltf(
							bytes,
							[this](const std::string &uri, std::vector<std::byte> &out) {
								std::string path;
								if (!Locate(Options, Relative, uri, path) ||
									!SourceExists(Options.Input / path))
									return false;
								out = ReadSource(Options.Input / path);
								return true;
							},
							joined,
							refused.Reason
						))
						return Fail(refused.Reason);
					if (!row.Model(joined.empty() ? bytes : joined, model, refused))
						return Fail(refused.Reason, refused.Node);
				}
				for (engine::bake::ImportNote &note : model.Notes)
					Tell(note.Severity, std::move(note.Node), std::move(note.Reason));
				if (Options.ModelSize > 0.0f && !engine::bake::FitMesh(model.Mesh, Options.ModelSize))
					return Fail("it cannot be fitted to a size, because it has no extent");
				if (!model.MaterialLibrary.empty()) ReadLibrary(model);

				std::string graphFailure;
				ModelParts parts;
				Out.DanglingTextures += ConvertModelParts(
					model,
					Relative,
					{
						[&](const std::string &image, const std::string &material) {
							return FindImage(model, image, material, graphFailure);
						},
						[&](const std::string &image, const std::string &material) {
							return ImagePixels(model, image, material);
						},
					},
					parts,
					Out.Notes
				);
				if (!graphFailure.empty()) return Fail(graphFailure);

				for (auto &[name, texture] : parts.Textures) {
					std::string reason;
					if (!Finish(texture, reason) || !AddTexture(name, texture, reason))
						return Fail(reason, name);
				}
				for (const auto &[name, material] : parts.Materials)
					if (!AddMaterial(name, material)) return;

				const std::string output = NameIn(Registry, Relative);
				const WorkScope work(Called, WorkStage::Mesh);
				if (!engine::assets::OptimizeMesh(model.Mesh))
					return Fail("the imported mesh is not one the format can hold");
				if (Options.MeshLods) Levels(output, model.Mesh);
				engine::core::ByteWriter writer;
				if (!engine::assets::Mesh::WritePacked(writer, model.Mesh))
					return Fail("the imported mesh is not one the format can hold");
				Add(output, AssetKind::Mesh, writer.TakeBytes());
			}

			// The levels an automatic `LODAuto` asks for as it is first created,
			// under the names a client looks for.
			void Levels(const std::string &output, const engine::assets::MeshData &mesh) {
				const WorkScope work(Called, WorkStage::Levels);
				const engine::scene::LODAuto automatic;
				const engine::core::Name base(output);
				for (size_t slot = 0; slot + 1 < engine::scene::LOD_LEVELS; slot++) {
					const engine::core::Name name = engine::scene::AutoMeshLodArtifactName(
						base, static_cast<uint8_t>(slot + 1), automatic.Ratios[slot], automatic.Strategy
					);
					const auto level = [&](DeliveryProfile profile, float ratio) {
						engine::assets::MeshData reduced;
						// Nothing left to take off a small mesh is no fault: the
						// client draws the level above.
						if (!engine::assets::DecimateMesh(mesh, ratio, reduced) ||
							!engine::assets::OptimizeMesh(reduced))
							return;
						engine::core::ByteWriter writer;
						if (engine::assets::Mesh::WritePacked(writer, reduced))
							Add(std::string(name.Text()), AssetKind::Mesh, writer.TakeBytes(), profile);
					};
					// A phone's screen hides twice the error.
					for (const DeliveryProfile profile : Options.Profiles)
						if (profile == DeliveryProfile::Mobile) level(profile, automatic.Ratios[slot] * 0.5f);
					level(DeliveryProfile::Base, automatic.Ratios[slot]);
				}
			}

			// One image a model names. Each is looked up and read once, however
			// many materials name it, and complained about once.
			struct Known {
				ModelImage Image;
				std::optional<TextureData> Pixels;
				bool Read = false;
			};

			void WarnOfImage(const std::string &image, const std::string &material, std::string reason) {
				Tell(ImportSeverity::Warning, material, "its map '" + image + "' " + std::move(reason));
			}

			// Finds one image a model names: inside it, or beside it.
			ModelImage FindImage(
				const engine::bake::ImportedModel &model,
				const std::string &image,
				const std::string &material,
				std::string &graphFailure
			) {
				const auto [known, fresh] = Images.try_emplace(image);
				ModelImage &out = known->second.Image;
				if (!fresh) return out;
				for (const engine::bake::EmbeddedImage &held : model.Embedded)
					if (held.Name == image) {
						out.Found = true;
						return out;
					}

				std::string resolved;
				if (!Locate(Options, Relative, image, resolved)) {
					WarnOfImage(image, material, "is outside the input tree");
					return out;
				}
				// **Checked against the tree.** A reference to something that is
				// not being baked would be a well-formed name for an asset that
				// never exists, and nothing downstream can catch that.
				if (!SourceExists(Options.Input / resolved)) {
					WarnOfImage(
						image, material, "resolves to '" + resolved + "', which is not in the input tree"
					);
					return out;
				}
				if (!TextureName(resolved, {}, false, out.Published, graphFailure)) return out;
				out.Source = resolved;
				out.Found = true;
				return out;
			}

			// The pixels of an image `FindImage` found. Reading one from beside the
			// model makes the model depend on its bytes, so this is asked only
			// where a copy has to be made of them.
			const TextureData *ImagePixels(
				const engine::bake::ImportedModel &model,
				const std::string &image,
				const std::string &material
			) {
				Known &known = Images.at(image);
				if (known.Read) return known.Pixels ? &*known.Pixels : nullptr;
				known.Read = true;

				std::vector<std::byte> beside;
				std::span<const std::byte> bytes;
				std::string name = known.Image.Source;
				if (name.empty()) {
					for (const engine::bake::EmbeddedImage &held : model.Embedded)
						if (held.Name == image) bytes = held.Bytes;
					name = image;
				} else {
					beside = ReadSource(Options.Input / name);
					bytes = beside;
				}
				const Importer *row = Registry.For(name, bytes);
				if (row == nullptr || (!row->Image && !row->Drawing)) {
					WarnOfImage(image, material, "is not an image this reads");
					return nullptr;
				}
				if (!Options.Content.Allows(row->Form)) {
					WarnOfImage(
						image,
						material,
						std::string("is ") + engine::assets::Describe(row->Form) + ", which is turned off"
					);
					return nullptr;
				}
				const WorkScope work(Called, WorkStage::Decode);
				engine::bake::ImportNote refused;
				TextureData pixels;
				if (row->Image ? !row->Image(bytes, pixels, refused)
							   : !row->Drawing(bytes, 0, 0, pixels, refused)) {
					WarnOfImage(image, material, "cannot be read: " + refused.Reason);
					return nullptr;
				}
				known.Pixels = std::move(pixels);
				return &*known.Pixels;
			}

			// Fills an OBJ's submeshes from the library it names.
			//
			// `engine::bake` has no filesystem, so the reader records the
			// `mtllib` name and stops. `newmtl` opens a material, `map_Kd` is its
			// colour map and `Kd` its flat colour.
			void ReadLibrary(engine::bake::ImportedModel &model) {
				const std::string &library = model.MaterialLibrary;
				std::string path;
				if (!Locate(Options, Relative, library, path) || !SourceExists(Options.Input / path))
					return Tell(
						ImportSeverity::Warning,
						library,
						"the material library is not in the input tree, so its submeshes draw untextured"
					);
				const std::vector<std::byte> bytes = ReadSource(Options.Input / path);
				std::istringstream file(
					std::string(reinterpret_cast<const char *>(bytes.data()), bytes.size())
				);
				std::unordered_map<std::string, std::string> maps;
				std::unordered_map<std::string, std::array<float, 3>> colours;
				std::string current;
				std::string line;
				while (std::getline(file, line)) {
					std::istringstream fields(line);
					std::string word;
					if (!(fields >> word)) continue;
					if (word == "newmtl") {
						current.clear();
						fields >> current;
					} else if (word == "map_Kd" && !current.empty()) {
						// The last field, because `map_Kd -s 1 1 1 wood.png` is legal
						// and the name is at the end.
						std::string token;
						std::string last;
						while (fields >> token)
							last = token;
						if (!last.empty()) maps[current] = last;
					} else if (word == "Kd" && !current.empty()) {
						std::array<float, 3> tint{1.0f, 1.0f, 1.0f};
						fields >> tint[0] >> tint[1] >> tint[2];
						colours[current] = tint;
					}
				}
				for (engine::assets::Submesh &submesh : model.Mesh.Submeshes) {
					if (submesh.Material.empty()) continue;
					if (const auto found = maps.find(submesh.Material);
						found != maps.end() && submesh.Texture.empty())
						submesh.Texture = found->second;
					if (const auto tinted = colours.find(submesh.Material); tinted != colours.end())
						std::copy(tinted->second.begin(), tinted->second.end(), submesh.BaseColour);
				}
			}

			const Settings &Options;
			const Roles &Role;
			const std::string &Relative;
			const std::string &Called;
			const std::string Extension;
			const engine::bake::ImporterRegistry &Registry;
			FlipbookSource Layout;
			std::map<std::string, Known> Images;
			CookResult Out;
		};

		// Everything known about a cook before it reads anything.
		//
		// A new setting that reaches an output byte belongs here, and nothing
		// else does: a caller's own business in the key is a cache that never
		// answers.
		ContentHash ActionKey(
			const Settings &settings,
			const Roles &roles,
			const std::string &relative,
			const ContentHash &bytes
		) {
			engine::core::ByteWriter key;
			key.WriteString("cook");
			key.WriteUInt32(COOKER_VERSION);
			key.WriteUInt32(engine::assets::Mesh::PACKED_VERSION);
			key.WriteUInt32(engine::assets::Texture::VERSION);
			key.WriteUInt32(engine::assets::Material::VERSION);
			key.WriteString(settings.ImageGraphOutput);
			key.WriteBool(settings.LiveImageGraphs);
			key.WriteFloat(settings.ModelSize);
			key.WriteUInt32(settings.MaximumTexture);
			key.WriteUInt32(settings.MobileTexture);
			key.WriteUInt32(settings.MapShrink);
			key.WriteFloat(settings.FlipbookFps);
			key.WriteUInt8(settings.FlipbookSide);
			key.WriteUInt16(settings.FlipbookFrames);
			key.WriteBool(settings.Mipmaps);
			key.WriteBool(settings.CopyUnknown);
			key.WriteBool(settings.MeshLods);
			key.WriteUInt32(static_cast<uint32_t>(settings.Profiles.size()));
			for (const DeliveryProfile profile : settings.Profiles)
				key.WriteUInt8(static_cast<uint8_t>(profile));
			key.WriteString(settings.Content.RefusedText());
			// Any reader may be asked for an image inside a model, so all of them
			// are in the key and not only the one that owns the name.
			for (const Importer &row : RegistryOf(settings).Rows()) {
				key.WriteString(row.Name);
				key.WriteUInt32(row.Version);
			}
			// For a graph also the outputs of it that materials name.
			for (const std::set<std::string> *role : {&roles.Numeric, &roles.Display, &roles.Whole}) {
				key.WriteBool(role->contains(relative));
				const std::string outputs = relative + "#";
				for (auto named = role->lower_bound(outputs);
					 named != role->end() && named->starts_with(outputs);
					 ++named)
					key.WriteString(*named);
				key.WriteString({});
			}
			key.WriteString(relative);
			key.WriteRaw(bytes.Digest.data(), bytes.Digest.size());
			return Hasher::Of(key.Bytes());
		}

		// What material sources say about how their pictures are read.
		//
		// Decided over the whole input before `Only` filters it, so rebaking one
		// PBR map keeps the linear format a whole run gave it.
		Roles RolesOf(const Settings &settings, const std::vector<std::string> &sources) {
			Roles roles;
			for (const std::string &material : sources) {
				if (!IsMaterial(ExtensionOf(material))) continue;
				const MaterialSource keys = ReadMaterialSource(ReadSource(settings.Input / material));
				const auto record = [&](const std::string &named, std::set<std::string> &textures) {
					std::string resolved;
					const auto [file, output] = SplitOutput(named);
					if (!named.empty() && Locate(settings, material, file, resolved))
						textures.insert(output.empty() ? resolved : resolved + "#" + output);
				};
				record(keys.Colour, roles.Display);
				record(keys.Emissive, roles.Display);
				for (const std::string *named :
					 {&keys.Normal,
					  &keys.Roughness,
					  &keys.Occlusion,
					  &keys.Height,
					  &keys.Metalness,
					  &keys.PackedPbr,
					  &keys.Scatter}) {
					record(*named, roles.Numeric);
					if (keys.WholeMaps || named == &keys.Scatter) record(*named, roles.Whole);
				}
			}
			return roles;
		}

		// Whether a directory of ours sits inside the art, where walking it would
		// bake our own output again.
		bool Under(const fs::path &directory, const fs::path &file) {
			if (directory.empty()) return false;
			const fs::path relative = file.lexically_relative(directory.lexically_normal());
			return !relative.empty() && *relative.begin() != "..";
		}

		// Puts one source's rows where the settings say, and counts it.
		class Delivery {
		  public:
			Delivery(const Settings &settings, Report &report) : Options(settings), Out(report) {}

			// False when a cached payload turned out damaged. Nothing was reported
			// then, and `damaged` names it.
			bool Take(CookResult &result, const CookCache *cache, ContentHash &damaged) {
				std::vector<Baked> rows;
				std::vector<Note> notes = result.Notes;
				size_t failures = result.Failures;
				size_t written = 0;
				size_t unchanged = 0;
				uint64_t bytes = 0;
				std::string stopped;
				for (size_t index = 0; index < result.Rows.size(); index++) {
					Baked &row = result.Rows[index];
					const ContentHash &hash = result.Payloads[index];
					// A row that names no asset only reports. One that names an asset
					// and a failure is written: it is whole without what failed.
					if (row.Output.empty()) {
						Failed.insert(row.Source);
						rows.push_back(std::move(row));
						continue;
					}
					std::string problem;
					if (const auto held = Names.find(row.Output); held != Names.end()) {
						// Two sources may share a part, such as the linear copy of
						// one normal map. They may not disagree about a name.
						if (held->second.Hash == hash) {
							held->second.Sources.insert(row.Source);
							continue;
						}
						problem = "'" + *held->second.Sources.begin() + "' already gives an asset called " +
								  row.Output;
					} else if (!stopped.empty()) {
						// The asset names what comes before it, so a missing part
						// must not leave a newer asset pointing at nothing.
						problem = "not written, because " + stopped + " was not";
					} else {
						const bool atHand = !row.Payload.empty() || cache == nullptr;
						const bool same = !Options.Output.empty() && Holds(row, hash);
						if (!same && !atHand) {
							auto payload = cache->Payload(hash);
							if (!payload) {
								damaged = hash;
								return false;
							}
							row.Payload = std::move(*payload);
						}
						if (same) {
							unchanged++;
						} else if (!Options.Output.empty()) {
							row.Written =
								PublishImageGraphTexture(Options.Output / row.Output, row.Payload, problem);
							if (row.Written)
								written++;
							else
								stopped = row.Output;
						}
						if (problem.empty()) {
							Names.emplace(row.Output, WrittenOutput{hash, {row.Source}});
							bytes += row.Bytes;
						}
					}
					if (!problem.empty()) {
						failures++;
						notes.push_back({ImportSeverity::Error, row.Source, row.Output, problem});
						row.Failure = std::move(problem);
					}
					if (!row.Failure.empty()) Failed.insert(row.Source);
					// The bytes are the file now, and a whole tree of second copies
					// is a bake that runs out of memory on success.
					if (!Options.Output.empty()) row.Payload = {};
					rows.push_back(std::move(row));
				}
				Out.Failures += failures;
				Out.Refused += result.Refused;
				Out.DanglingTextures += result.DanglingTextures;
				Out.SourceBytes += result.SourceBytes;
				Out.OutputBytes += bytes;
				Out.Written += written;
				Out.Unchanged += unchanged;
				std::move(rows.begin(), rows.end(), std::back_inserter(Out.Assets));
				std::move(notes.begin(), notes.end(), std::back_inserter(Out.Notes));
				return true;
			}

			// Brings the ledger of the output up to date. A whole run also takes
			// away what no source gives any more, so a publish of the output does
			// not carry assets whose art was deleted.
			void Settle(const CookCache &cache, bool whole) {
				OutputLedger ledger = cache.ReadOutputs(Options.Output);
				if (whole) std::erase_if(ledger, [&](const auto &entry) { return Retire(entry); });
				for (const auto &[name, made] : Names) {
					WrittenOutput &entry = ledger[name];
					if (whole || entry.Hash != made.Hash) entry.Sources.clear();
					entry.Hash = made.Hash;
					entry.Sources.insert(made.Sources.begin(), made.Sources.end());
				}
				if (!cache.WriteOutputs(Options.Output, ledger))
					Out.Notes.push_back(
						{ImportSeverity::Warning,
						 {},
						 {},
						 "the build cache could not keep the list of outputs, so old ones may stay"}
					);
			}

		  private:
			// Whether the ledger is done with an entry.
			bool Retire(const OutputLedger::value_type &entry) {
				const auto &[name, written] = entry;
				if (Names.contains(name)) return false;
				// A source that failed keeps what its last good cook gave.
				if (std::any_of(written.Sources.begin(), written.Sources.end(), [&](const auto &source) {
						return Failed.contains(source);
					}))
					return false;
				std::string inside;
				if (!Resolve({}, name, inside) || inside != name) return true;
				const fs::path path = Options.Output / name;
				std::error_code error;
				if (!fs::is_regular_file(path, error)) return true;
				// Somebody else's bytes now, so no longer ours to remove.
				if (Hasher::Of(ReadSource(path)) != written.Hash) return true;
				if (!fs::remove(path, error) || error) {
					Out.Notes.push_back(
						{ImportSeverity::Warning,
						 name,
						 {},
						 "no source gives this output any more, and it cannot be removed"}
					);
					return false;
				}
				Out.Removed++;
				return true;
			}

			bool Holds(const Baked &row, const ContentHash &hash) const {
				std::error_code error;
				const fs::path path = Options.Output / row.Output;
				const uintmax_t size = fs::file_size(path, error);
				return !error && size == row.Bytes && Hasher::Of(ReadSource(path)) == hash;
			}

			const Settings &Options;
			Report &Out;
			OutputLedger Names;
			std::set<std::string> Failed;
		};
	}

	std::string BakedName(std::string_view path) {
		return NameIn(engine::bake::ImporterRegistry::BuiltIn(), path);
	}

	Report Bake(const Settings &settings, std::string &failure) {
		Report report;

		const bool staticFlipbook = settings.FlipbookSide != 0 || settings.FlipbookFrames != 0;
		if (staticFlipbook) {
			const uint32_t side = settings.FlipbookSide;
			const uint32_t cells = side * side;
			const bool powerOfTwoSide = side == 1 || side == 2 || side == 4 || side == 8 || side == 16;
			if (!powerOfTwoSide || settings.FlipbookFrames == 0 || settings.FlipbookFrames > cells ||
				!std::isfinite(settings.FlipbookFps) || settings.FlipbookFps <= 0.0f ||
				settings.FlipbookFps >= 1000.0f) {
				failure =
					"assetc: static flipbook needs side 1, 2, 4, 8 or 16, a frame count within its grid, "
					"and FPS in (0, 1000)";
				return report;
			}
		}

		std::error_code error;
		if (!fs::is_directory(settings.Input, error)) {
			failure = "assetc: " + settings.Input.string() + " is not a directory";
			return report;
		}
		// **No output directory is a run that writes nothing**, not a run
		// rooted at the working directory - `Settings::Output` says so, and
		// creating "" here would have made that an empty path joined onto every
		// name instead.
		if (!settings.Output.empty()) {
			fs::create_directories(settings.Output, error);
			if (error) {
				failure = "assetc: cannot create " + settings.Output.string();
				return report;
			}
		}

		std::optional<CookCache> cache;
		if (!settings.Cache.empty()) {
			cache = CookCache::Open(settings.Cache);
			if (!cache) {
				failure = "assetc: cannot use " + settings.Cache.string() + " as a build cache";
				return report;
			}
		}

		// Sort sources so reports are deterministic across filesystems.
		std::vector<std::string> sources;
		for (const fs::directory_entry &entry : fs::recursive_directory_iterator(settings.Input, error)) {
			const fs::path path = entry.path().lexically_normal();
			if (!entry.is_regular_file() || Under(settings.Cache, path) || Under(settings.Output, path))
				continue;
			sources.push_back(Slashed(entry.path().lexically_relative(settings.Input).generic_string()));
		}
		std::sort(sources.begin(), sources.end());
		const Roles roles = RolesOf(settings, sources);

		// **After the sort, so a filtered run and a whole one agree about what
		// a source is.** Filtering the walk instead would work today and would
		// stop the moment something in the loop depended on a neighbour.
		if (!settings.Only.empty()) {
			std::set<std::string> wanted;
			for (const std::string &only : settings.Only) {
				const std::string source = Slashed(only);
				if (!std::binary_search(sources.begin(), sources.end(), source)) {
					failure = "assetc: " + only + " is not in " + settings.Input.string();
					return report;
				}
				wanted.insert(source);
			}
			sources.assign(wanted.begin(), wanted.end());
		}

		// One reading of each file for the whole run, however many cooks share it.
		std::map<Dependency, ContentHash> states;
		const CookCache::StateOf state = [&](const Dependency &dependency) {
			const auto [held, fresh] = states.try_emplace(dependency);
			if (!fresh) return held->second;
			if (dependency.Kind == Dependency::Way::Bytes) {
				held->second = BytesState(ReadSource(settings.Input / dependency.Name));
			} else if (dependency.Kind == Dependency::Way::Presence) {
				held->second =
					SourceExists(settings.Input / dependency.Name) ? PresentState() : ContentHash{};
			} else {
				// The model's name holds no line break: it came from a walk, and
				// the reference is the rest.
				const size_t line = dependency.Name.find('\n');
				std::string resolved;
				const bool named = settings.ResolveTexture && line != std::string::npos &&
								   settings.ResolveTexture(
									   std::string_view(dependency.Name).substr(0, line),
									   std::string_view(dependency.Name).substr(line + 1),
									   resolved
								   );
				held->second = AnswerState(named ? std::string_view(resolved) : std::string_view());
			}
			return held->second;
		};

		Delivery delivery(settings, report);
		for (size_t index = 0; index < sources.size(); index++) {
			const std::string &relative = sources[index];
			if (settings.Progress && !settings.Progress(index, sources.size(), relative)) {
				report.Cancelled = true;
				break;
			}

			// Named as a person knows it, for the work log.
			const std::string called = settings.Called ? settings.Called(relative) : relative;
			WorkScope work(called, cache ? WorkStage::Check : WorkStage::Cook);
			ContentHash damaged;
			ContentHash action;
			if (cache) {
				const Dependency itself{Dependency::Way::Bytes, relative};
				action = ActionKey(settings, roles, relative, state(itself));
				if (auto found = cache->Find(action, state)) {
					if (delivery.Take(*found, &*cache, damaged)) {
						work.In(found->SourceBytes);
						report.Reused++;
						continue;
					}
					cache->Drop(damaged);
				}
			}

			work.Become(WorkStage::Cook);
			const SourceReads reads(settings.Input);
			CookResult made = Cook(settings, roles, relative, called).Run();
			report.Cooked++;
			work.In(made.SourceBytes);
			for (const Baked &row : made.Rows)
				work.Out(row.Bytes);
			const WorkScope keeping(called, WorkStage::Store);
			if (cache && made.Failures == 0 && made.Refused == 0 &&
				!cache->Store(action, reads.Found(), made))
				made.Notes.push_back(
					{ImportSeverity::Warning, relative, {}, "the build cache could not keep this cook"}
				);
			(void)delivery.Take(made, nullptr, damaged);
		}
		if (!report.Cancelled && settings.Progress && !settings.Progress(sources.size(), sources.size(), {}))
			report.Cancelled = true;
		if (cache && !settings.Output.empty())
			delivery.Settle(*cache, settings.Only.empty() && !report.Cancelled);
		return report;
	}
}
