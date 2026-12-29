#include <engine/imagecodec/Image.hpp>

#include <algorithm>
#include <array>
#include <assetc/ResourcePack.hpp>
#include <charconv>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <miniz.h>
#include <optional>
#include <set>
#include <span>

namespace assetc {
	namespace {
		namespace fs = std::filesystem;
		using engine::assets::TextureData;

		constexpr size_t MAXIMUM_FILE = 64u * 1024u * 1024u;
		constexpr size_t MAXIMUM_TOTAL = 2048u * 1024u * 1024u;
		constexpr size_t MAXIMUM_FILES = 65536;
		// Of a still picture, or of one frame of an animated one.
		constexpr uint32_t MAXIMUM_SIDE = 8192;
		// Decoded pixels of one file, its frames together, and of a whole pack.
		constexpr uint64_t MAXIMUM_PIXELS = uint64_t(MAXIMUM_SIDE) * MAXIMUM_SIDE;
		constexpr uint64_t MAXIMUM_PACK_PIXELS = 64 * MAXIMUM_PIXELS;
		// Letters in a block's name. File systems hold 255, and a map's ending needs some.
		constexpr size_t MAXIMUM_NAME = 200;
		// The first line of a material this importer wrote. Only such files are ever removed.
		constexpr std::string_view MARK = "# read from a block pack; the next import replaces it\n";
		// The endings of the maps beside it.
		constexpr std::array<std::string_view, 5> MAPS{
			".png", "_normal.png", "_pbr.png", "_emissive.png", "_scatter.png"
		};

		double Linear(uint8_t value) {
			const double encoded = value / 255.0;
			return encoded <= 0.04045 ? encoded / 12.92 : std::pow((encoded + 0.055) / 1.055, 2.4);
		}
		std::byte Encoded(double value) {
			value = std::clamp(value, 0.0, 1.0);
			value = value <= 0.0031308 ? value * 12.92 : 1.055 * std::pow(value, 1 / 2.4) - 0.055;
			return std::byte(static_cast<uint8_t>(std::lround(value * 255)));
		}
		std::byte Unit(double value) {
			return std::byte(static_cast<uint8_t>(std::lround(std::clamp(value, 0.0, 1.0) * 255)));
		}

		// Index of refraction and extinction for red, green and blue, from LabPBR's own table:
		// iron, gold, aluminium, chrome, copper, lead, platinum, silver, at 230 and up.
		struct Metal {
			std::array<double, 3> N, K;
		};
		constexpr uint8_t FIRST_METAL = 230;
		constexpr std::array<Metal, 8> METALS{{
			{{2.9114, 2.9497, 2.5845}, {3.0893, 2.9318, 2.7670}},
			{{0.18299, 0.42108, 1.3734}, {3.4242, 2.3459, 1.7704}},
			{{1.3456, 0.96521, 0.61722}, {7.4746, 6.3995, 5.3031}},
			{{3.1071, 3.1812, 2.3230}, {3.3314, 3.3291, 3.1350}},
			{{0.27105, 0.67693, 1.3164}, {3.6092, 2.6248, 2.2921}},
			{{1.9100, 1.8300, 1.4400}, {3.5100, 3.4000, 3.1800}},
			{{2.3757, 2.0847, 1.8453}, {4.2655, 3.7153, 3.1365}},
			{{0.15943, 0.14512, 0.13547}, {3.9291, 3.1900, 2.3808}},
		}};
		// Reflectance of a metal seen head on.
		double Reflectance(double n, double k) {
			return ((n - 1) * (n - 1) + k * k) / ((n + 1) * (n + 1) + k * k);
		}

		TextureData Blank(uint32_t width, uint32_t height) {
			TextureData image;
			image.Width = width;
			image.Height = height;
			image.Format = engine::assets::TextureFormat::RGBA8;
			image.Pixels.resize(size_t(width) * height * 4);
			return image;
		}
		// The four bytes at a place in a picture of `width` by `height`, whatever size the image is.
		std::array<uint8_t, 4>
		Texel(const TextureData &image, uint32_t x, uint32_t y, uint32_t width, uint32_t height) {
			const uint32_t column = static_cast<uint32_t>(uint64_t(x) * image.Width / width);
			const uint32_t row = static_cast<uint32_t>(uint64_t(y) * image.Height / height);
			std::array<uint8_t, 4> texel{};
			std::memcpy(texel.data(), &image.Pixels[(size_t(row) * image.Width + column) * 4], 4);
			return texel;
		}
	}

	BlockMaps
	ConvertLabPbr(const TextureData &colour, const TextureData &normal, const TextureData &specular) {
		BlockMaps maps;
		maps.Colour = colour;
		const bool shaped = !normal.Pixels.empty(), shiny = !specular.Pixels.empty();

		if (shaped) {
			maps.Normal = Blank(normal.Width, normal.Height);
			for (size_t at = 0; at < maps.Normal.Pixels.size(); at += 4) {
				const double x = std::to_integer<int>(normal.Pixels[at]) / 127.5 - 1;
				const double y = 1 - std::to_integer<int>(normal.Pixels[at + 1]) / 127.5;
				const double z = std::sqrt(std::max(1 - x * x - y * y, 0.0));
				const double length = std::max(std::sqrt(x * x + y * y + z * z), 1e-6);
				maps.Normal.Pixels[at] = Unit(x / length * 0.5 + 0.5);
				maps.Normal.Pixels[at + 1] = Unit(y / length * 0.5 + 0.5);
				maps.Normal.Pixels[at + 2] = Unit(z / length * 0.5 + 0.5);
				maps.Normal.Pixels[at + 3] = std::byte{255};
			}
		}
		if (!shaped && !shiny) return maps;

		const uint32_t width = std::max(shaped ? normal.Width : 0, shiny ? specular.Width : 0);
		const uint32_t height = std::max(shaped ? normal.Height : 0, shiny ? specular.Height : 0);
		maps.Packed = Blank(width, height);
		for (uint32_t y = 0; y < height; ++y)
			for (uint32_t x = 0; x < width; ++x) {
				std::byte *out = &maps.Packed.Pixels[(size_t(y) * width + x) * 4];
				std::array<uint8_t, 4> shape{128, 128, 255, 255}, shine{0, 10, 0, 255};
				if (shaped) shape = Texel(normal, x, y, width, height);
				if (shiny) shine = Texel(specular, x, y, width, height);
				// The engine's roughness is the perceptual one, whose square is the lobe's width.
				out[0] = std::byte(static_cast<uint8_t>(255 - shine[0]));
				out[1] = std::byte(shape[2]);
				out[2] = std::byte(static_cast<uint8_t>(shine[1] >= FIRST_METAL ? 255 : 0));
				out[3] = std::byte(shape[3]);
			}
		if (!shiny) return maps;

		// What a texel is decides what its colour means, so colour and emission are worked at the
		// colour's own size.
		TextureData glow = Blank(colour.Width, colour.Height);
		TextureData scatter = Blank(colour.Width, colour.Height);
		bool glows = false, bleeds = false;
		double reflectance = 0, porosity = 0, scattering = 0;
		size_t dielectric = 0;
		for (uint32_t y = 0; y < colour.Height; ++y)
			for (uint32_t x = 0; x < colour.Width; ++x) {
				const size_t at = (size_t(y) * colour.Width + x) * 4;
				const auto shine = Texel(specular, x, y, colour.Width, colour.Height);
				if (shine[1] >= FIRST_METAL) {
					// A named metal tints its own reflectance with the picture. Others take the picture.
					if (const size_t metal = shine[1] - FIRST_METAL; metal < METALS.size())
						for (size_t channel = 0; channel < 3; ++channel)
							maps.Colour.Pixels[at + channel] = Encoded(
								Linear(std::to_integer<uint8_t>(colour.Pixels[at + channel])) *
								Reflectance(METALS[metal].N[channel], METALS[metal].K[channel])
							);
				} else {
					reflectance += shine[1] / 255.0;
					++dielectric;
				}
				double bleed = 0;
				if (shine[2] <= 64)
					porosity += shine[2] / 64.0;
				else
					bleed = (shine[2] - 65) / 190.0;
				scattering += bleed;
				// Nothing goes into a metal.
				if (shine[1] >= FIRST_METAL) bleed = 0;
				bleeds = bleeds || bleed > 0;
				scatter.Pixels[at] = scatter.Pixels[at + 3] = std::byte{255};
				scatter.Pixels[at + 1] = Unit(bleed);
				const double emission = shine[3] == 255 ? 0 : shine[3] / 254.0;
				glows = glows || emission > 0;
				for (size_t channel = 0; channel < 3; ++channel)
					glow.Pixels[at + channel] =
						Encoded(Linear(std::to_integer<uint8_t>(colour.Pixels[at + channel])) * emission);
				glow.Pixels[at + 3] = std::byte{255};
			}
		if (glows) maps.Emissive = std::move(glow);
		if (bleeds) maps.Scatter = std::move(scatter);
		const double texels = double(colour.Width) * colour.Height;
		if (dielectric > 0) maps.Specular = float(std::min(reflectance / double(dielectric) / 0.04, 1.0));
		maps.Porosity = float(porosity / texels);
		maps.Scattering = float(scattering / texels);
		return maps;
	}

	namespace {
		// The files of a pack by their path in it, with `/` between parts.
		class Pack {
		  public:
			bool Open(const fs::path &path, std::string &failure) {
				std::error_code error;
				if (fs::is_directory(path, error)) return List(path, failure);
				File.open(path, std::ios::binary);
				const uint64_t size = File ? fs::file_size(path, error) : 0;
				if (!File || error) {
					failure = "cannot open " + path.string();
					return false;
				}
				Zip.m_pIO_opaque = &File;
				Zip.m_pRead = [](void *from, mz_uint64 at, void *into, size_t count) -> size_t {
					auto &file = *static_cast<std::ifstream *>(from);
					file.clear();
					file.seekg(static_cast<std::streamoff>(at));
					file.read(static_cast<char *>(into), static_cast<std::streamsize>(count));
					return static_cast<size_t>(file.gcount());
				};
				if (!mz_zip_reader_init(&Zip, size, 0)) {
					failure = path.string() + " is neither a folder nor a zip";
					return false;
				}
				Archive = true;
				const mz_uint count = mz_zip_reader_get_num_files(&Zip);
				if (count > MAXIMUM_FILES) {
					failure = "the pack holds more than " + std::to_string(MAXIMUM_FILES) + " files";
					return false;
				}
				for (mz_uint index = 0; index < count; ++index) {
					mz_zip_archive_file_stat stat{};
					if (!mz_zip_reader_file_stat(&Zip, index, &stat) || stat.m_is_directory) continue;
					Files.emplace(stat.m_filename, Place{index, static_cast<size_t>(stat.m_uncomp_size), {}});
				}
				return true;
			}
			~Pack() {
				if (Archive) mz_zip_reader_end(&Zip);
			}
			Pack() = default;
			Pack(const Pack &) = delete;
			Pack &operator=(const Pack &) = delete;

			bool Has(const std::string &name) const {
				return Files.contains(name);
			}
			// Links in a folder. They are never followed: one may lead anywhere on this machine.
			const std::vector<std::string> &Links() const {
				return Linked;
			}
			void Each(const std::function<void(const std::string &)> &visit) const {
				for (const auto &[name, place] : Files)
					visit(name);
			}
			// Empty when the file is missing, over the limit or damaged.
			std::vector<std::byte> Read(const std::string &name) {
				const auto found = Files.find(name);
				if (found == Files.end() || found->second.Bytes > MAXIMUM_FILE ||
					Total + found->second.Bytes > MAXIMUM_TOTAL)
					return {};
				std::vector<std::byte> bytes(found->second.Bytes);
				Total += bytes.size();
				if (Archive) {
					if (!mz_zip_reader_extract_to_mem(
							&Zip, found->second.Index, bytes.data(), bytes.size(), 0
						))
						return {};
				} else {
					std::ifstream file(found->second.Path, std::ios::binary);
					file.read(reinterpret_cast<char *>(bytes.data()), std::streamsize(bytes.size()));
					if (static_cast<size_t>(file.gcount()) != bytes.size()) return {};
				}
				return bytes;
			}

		  private:
			struct Place {
				mz_uint Index = 0;
				size_t Bytes = 0;
				fs::path Path;
			};
			bool List(const fs::path &root, std::string &failure) {
				std::error_code error;
				for (fs::recursive_directory_iterator walk(
						 root, fs::directory_options::skip_permission_denied, error
					 );
					 !error && walk != fs::recursive_directory_iterator();
					 walk.increment(error)) {
					const bool link = walk->is_symlink(error);
					if (!link && !walk->is_regular_file(error)) continue;
					if (Files.size() + Linked.size() == MAXIMUM_FILES) {
						failure = "the pack holds more than " + std::to_string(MAXIMUM_FILES) + " files";
						return false;
					}
					std::string name = walk->path().lexically_relative(root).generic_string();
					if (link)
						Linked.push_back(std::move(name));
					else
						Files.emplace(
							std::move(name),
							Place{0, static_cast<size_t>(walk->file_size(error)), walk->path()}
						);
				}
				// Each step clears the error of the file before it, so this is a folder's.
				if (error) failure = "cannot list " + root.string() + ": " + error.message();
				return !error;
			}

			std::ifstream File;
			mz_zip_archive Zip{};
			bool Archive = false;
			size_t Total = 0;
			std::map<std::string, Place> Files;
			std::vector<std::string> Linked;
		};

		// The size a PNG's first chunk gives, before anything is decoded.
		struct Extent {
			uint32_t Width = 0, Height = 0;
		};
		std::optional<Extent> PngExtent(std::span<const std::byte> bytes) {
			constexpr std::array<uint8_t, 16> HEAD{
				0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R'
			};
			if (bytes.size() < HEAD.size() + 8 || std::memcmp(bytes.data(), HEAD.data(), HEAD.size()) != 0)
				return std::nullopt;
			const auto number = [&](size_t at) {
				uint32_t value = 0;
				for (size_t index = 0; index < 4; ++index)
					value = value << 8 | std::to_integer<uint32_t>(bytes[at + index]);
				return value;
			};
			return Extent{number(HEAD.size()), number(HEAD.size() + 4)};
		}
		// Whether an animated picture is a strip of square frames, one under another.
		bool Strip(uint32_t width, uint32_t height) {
			return width > 0 && height > width && height % width == 0;
		}

		// A pack's own text for a log: a name in an archive may hold any byte.
		std::string Shown(std::string_view text) {
			std::string out(text.substr(0, 512));
			for (char &letter : out)
				if (letter < ' ' || letter > '~') letter = '?';
			return out;
		}
		// A name as a file system that ignores case sees it.
		std::string FileKey(std::string text) {
			for (char &letter : text)
				if (letter >= 'A' && letter <= 'Z') letter = char(letter - 'A' + 'a');
			return text;
		}

		// Removes what an earlier import left in `output` and this one did not write.
		size_t RemoveLeftovers(const fs::path &output, const std::set<std::string> &written) {
			std::vector<std::string> names;
			std::error_code error;
			for (fs::directory_iterator walk(output, error); !error && walk != fs::directory_iterator();
				 walk.increment(error)) {
				if (walk->path().extension() != ".mat") continue;
				std::ifstream file(walk->path(), std::ios::binary);
				std::string first(MARK.size(), '\0');
				file.read(first.data(), std::streamsize(first.size()));
				if (file && first == MARK) names.push_back(walk->path().stem().string());
			}
			size_t removed = 0;
			const auto drop = [&](const std::string &file) {
				if (!written.contains(FileKey(file))) removed += fs::remove(output / file, error) ? 1 : 0;
			};
			for (const std::string &name : names) {
				for (const std::string_view map : MAPS)
					drop(name + std::string(map));
				drop(name + ".mat");
			}
			return removed;
		}

		// Appends `text` with what may not reach the disk as `_`. Only letters, digits and `_-` do,
		// so no name can climb out of the output.
		void AppendSafe(std::string &name, std::string_view text) {
			for (const char letter : text)
				name += (letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z') ||
								(letter >= '0' && letter <= '9') || letter == '-'
							? letter
							: '_';
		}

		// A path in a pack, cut into the folder of its namespace, the namespace and the rest.
		struct PackPath {
			std::string_view Folder, Owner, Rest;
		};
		std::optional<PackPath> SplitPath(std::string_view path) {
			constexpr std::string_view ASSETS = "assets/";
			// An archive of a folder holds the pack one level down.
			const size_t root = path.starts_with(ASSETS) ? 0 : path.find("/assets/");
			if (root == std::string_view::npos) return std::nullopt;
			const size_t from = root == 0 ? ASSETS.size() : root + 1 + ASSETS.size();
			const size_t space = path.find('/', from);
			if (space == std::string_view::npos) return std::nullopt;
			return PackPath{
				path.substr(0, space + 1), path.substr(from, space - from), path.substr(space + 1)
			};
		}

		// The material name of a block's colour texture, or nothing for any other file.
		std::optional<std::string> BlockName(std::string_view path) {
			constexpr std::string_view PNG = ".png";
			const auto split = SplitPath(path);
			if (!split || !path.ends_with(PNG)) return std::nullopt;
			path = split->Rest;
			path.remove_suffix(PNG.size());
			if (path.ends_with("_n") || path.ends_with("_s")) return std::nullopt;
			bool found = false;
			for (const std::string_view folder :
				 {"textures/block/", "textures/blocks/", "optifine/ctm/", "mcpatcher/ctm/"})
				if (!found && path.starts_with(folder)) {
					path.remove_prefix(folder.size());
					found = true;
				}
			if (!found || path.empty()) return std::nullopt;
			std::string name = split->Owner == "minecraft" ? std::string() : std::string(split->Owner) + "_";
			AppendSafe(name, path);
			return name;
		}

		// A connected texture that repeats over several blocks, as a `.properties` file lists it.
		struct Repeat {
			std::string Name;
			uint32_t Across = 0, Down = 0;
			// Paths in the pack, row by row from the top left.
			std::vector<std::string> Tiles;
		};
		// The most blocks one repeat may cover.
		constexpr size_t MAXIMUM_TILES = 256;

		// Reads the connected texture at `path`. Nothing when it does not repeat, and `failure` too
		// when it does in a way that cannot be read.
		std::optional<Repeat>
		RepeatOf(const std::string &path, std::span<const std::byte> bytes, std::string &failure) {
			const auto split = SplitPath(path);
			if (!split || !path.ends_with(".properties") ||
				!(split->Rest.starts_with("optifine/ctm/") || split->Rest.starts_with("mcpatcher/ctm/")))
				return std::nullopt;
			std::map<std::string, std::string, std::less<>> values;
			std::string_view text(reinterpret_cast<const char *>(bytes.data()), bytes.size());
			const auto trimmed = [](std::string_view part) {
				const size_t first = part.find_first_not_of(" \t\r");
				if (first == std::string_view::npos) return std::string_view();
				return part.substr(first, part.find_last_not_of(" \t\r") - first + 1);
			};
			while (!text.empty()) {
				const size_t end = std::min(text.find('\n'), text.size());
				const std::string_view line = trimmed(text.substr(0, end));
				text.remove_prefix(std::min(end + 1, text.size()));
				const size_t equals = line.find('=');
				if (line.starts_with('#') || equals == std::string_view::npos) continue;
				values.emplace(trimmed(line.substr(0, equals)), trimmed(line.substr(equals + 1)));
			}
			if (values["method"] != "repeat") return std::nullopt;

			const auto words = [](std::string_view list) {
				std::vector<std::string_view> out;
				while (!list.empty()) {
					const size_t end = std::min(list.find_first_of(" ,\t"), list.size());
					if (end > 0) out.push_back(list.substr(0, end));
					list.remove_prefix(std::min(end + 1, list.size()));
				}
				return out;
			};
			const auto number = [](std::string_view word) -> std::optional<uint32_t> {
				uint32_t value = 0;
				const auto [end, error] = std::from_chars(word.data(), word.data() + word.size(), value);
				if (error != std::errc() || end != word.data() + word.size()) return std::nullopt;
				return value;
			};
			Repeat repeat;
			repeat.Across = number(values["width"]).value_or(0);
			repeat.Down = number(values["height"]).value_or(0);
			const std::string beside = path.substr(0, path.rfind('/') + 1);
			for (const std::string_view word : words(values["tiles"])) {
				const size_t dash = word.find('-');
				const auto first = number(word.substr(0, dash));
				const auto last = dash == std::string_view::npos ? first : number(word.substr(dash + 1));
				if (first && last) {
					for (uint64_t tile = *first; tile <= *last && repeat.Tiles.size() <= MAXIMUM_TILES;
						 ++tile)
						repeat.Tiles.push_back(beside + std::to_string(tile) + ".png");
				} else {
					std::string tile = (word.starts_with("textures/") ? std::string(split->Folder) : beside);
					tile += word;
					if (!tile.ends_with(".png")) tile += ".png";
					repeat.Tiles.push_back(std::move(tile));
				}
				if (repeat.Tiles.size() > MAXIMUM_TILES) break;
			}
			if (repeat.Tiles.empty() || repeat.Tiles.size() > MAXIMUM_TILES ||
				uint64_t(repeat.Across) * repeat.Down != repeat.Tiles.size()) {
				failure = "its width and height do not lay out its tiles";
				return std::nullopt;
			}
			// It goes by the first block that wears it.
			const auto worn = words(values[values["matchTiles"].empty() ? "matchBlocks" : "matchTiles"]);
			std::string_view name = split->Rest;
			name.remove_prefix(name.rfind('/') + 1);
			name.remove_suffix(std::string_view(".properties").size());
			if (!worn.empty()) name = worn.front();
			if (split->Owner != "minecraft") AppendSafe(repeat.Name, std::string(split->Owner) + "_");
			AppendSafe(repeat.Name, name);
			repeat.Name += "_repeat";
			return repeat;
		}

		bool Write(const fs::path &path, std::span<const std::byte> bytes) {
			std::ofstream file(path, std::ios::binary | std::ios::trunc);
			file.write(
				reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size())
			);
			return static_cast<bool>(file);
		}

		bool WriteImage(const fs::path &path, const TextureData &image, std::string &failure) {
			const engine::imagecodec::Limits limits{
				.MaximumWidth = MAXIMUM_SIDE,
				.MaximumHeight = MAXIMUM_SIDE,
				.MaximumEncodedBytes = size_t(MAXIMUM_SIDE) * MAXIMUM_SIDE * 5,
				.MaximumPixelBytes = size_t(MAXIMUM_SIDE) * MAXIMUM_SIDE * 4,
			};
			std::vector<std::byte> bytes;
			if (!engine::imagecodec::EncodePng(
					image.Width, image.Height, image.Pixels, bytes, failure, 6, limits
				))
				return false;
			if (Write(path, bytes)) return true;
			failure = "cannot write " + path.string();
			return false;
		}
	}

	std::string ResourcePackName(const fs::path &pack) {
		std::error_code error;
		fs::path whole = fs::absolute(pack, error).lexically_normal();
		// A slash at the end leaves an empty last part.
		if (!whole.has_filename()) whole = whole.parent_path();
		std::string name = whole.filename().string();
		constexpr std::string_view ZIP = ".zip";
		if (FileKey(name).ends_with(ZIP) && !fs::is_directory(whole, error))
			name.resize(name.size() - ZIP.size());
		// It becomes a folder's name, and part of the name materials are asked for by.
		for (char &letter : name)
			if (static_cast<unsigned char>(letter) < ' ' || letter == 0x7f ||
				std::string_view("/\\:*?\"<>|").find(letter) != std::string_view::npos)
				letter = '_';
		return name.find_first_not_of(". ") == std::string::npos ? std::string() : name;
	}

	bool ImportResourcePack(
		const fs::path &pack, const fs::path &output, PackReport &report, std::string &failure
	) {
		Pack files;
		if (!files.Open(pack, failure)) return false;
		std::error_code error;
		fs::create_directories(output, error);

		const auto skip = [&](const std::string &path, const std::string &reason) {
			report.Skipped.push_back(Shown(path) + ": " + reason);
		};
		for (const std::string &link : files.Links())
			skip(link, "a link, which is not followed");

		std::vector<std::pair<std::string, std::string>> blocks;
		std::vector<std::string> connected;
		files.Each([&](const std::string &path) {
			if (path.ends_with(".properties")) connected.push_back(path);
			auto name = BlockName(path);
			if (!name) return;
			if (name->size() > MAXIMUM_NAME)
				skip(path, "its name is longer than " + std::to_string(MAXIMUM_NAME) + " letters");
			else
				blocks.emplace_back(path, std::move(*name));
		});
		// The files written, in small letters, since some file systems do not tell the two apart.
		std::set<std::string> written;
		uint64_t pixels = 0;
		struct Pictures {
			TextureData Colour, Normal, Specular;
			uint32_t Frames = 1;
		};
		// The pictures of the block whose colour is at `path`, or nothing when that cannot be read.
		const auto load = [&](const std::string &path) -> std::optional<Pictures> {
			const std::string stem = path.substr(0, path.size() - 4);
			const bool animated = files.Has(path + ".mcmeta");
			uint32_t frames = 1;
			// Reads one picture, and keeps the first frame of an animated one. Each map may have
			// frames of its own size.
			const auto read = [&](const std::string &from, TextureData &image) {
				const auto refuse = [&](const std::string &reason) {
					skip(from, reason);
					image = {};
					return false;
				};
				const std::vector<std::byte> bytes = files.Read(from);
				if (bytes.empty()) return refuse("damaged, or over the size limit");
				const auto extent = PngExtent(bytes);
				if (!extent) return refuse("not a PNG");
				const auto [width, height] = *extent;
				const bool strip = animated && Strip(width, height);
				if (width > MAXIMUM_SIDE || (strip ? width : height) > MAXIMUM_SIDE)
					return refuse("wider or taller than " + std::to_string(MAXIMUM_SIDE));
				const uint64_t area = uint64_t(width) * height;
				if (area > MAXIMUM_PIXELS) return refuse("too many frames for their size");
				if (pixels + area > MAXIMUM_PACK_PIXELS) return refuse("the pack holds too many pixels");
				pixels += area;
				// The whole strip is decoded, so its height is not held to one frame's limit.
				const engine::imagecodec::Limits limits{
					.MaximumWidth = MAXIMUM_SIDE,
					.MaximumHeight = height,
					.MaximumEncodedBytes = MAXIMUM_FILE,
					.MaximumPixelBytes = size_t(MAXIMUM_PIXELS) * 4,
				};
				engine::imagecodec::Image decoded;
				std::string reason;
				if (!engine::imagecodec::Decode(
						bytes, engine::imagecodec::Format::Png, decoded, reason, limits
					))
					return refuse(Shown(reason));
				if (strip) frames = std::max(frames, height / width);
				image.Width = width;
				image.Height = strip ? width : height;
				image.Format = engine::assets::TextureFormat::RGBA8;
				image.Pixels = std::move(decoded.Pixels);
				image.Pixels.resize(size_t(image.Width) * image.Height * 4);
				return true;
			};
			Pictures pictures;
			if (!read(path, pictures.Colour)) return std::nullopt;
			if (files.Has(stem + "_n.png")) (void)read(stem + "_n.png", pictures.Normal);
			if (files.Has(stem + "_s.png")) (void)read(stem + "_s.png", pictures.Specular);
			pictures.Frames = frames;
			return pictures;
		};
		// Writes one block's maps and its material. A name already taken is reported and left out.
		// False when the disk refuses.
		const auto emit = [&](const std::string &path, const std::string &name, const Pictures &pictures) {
			const BlockMaps maps = ConvertLabPbr(pictures.Colour, pictures.Normal, pictures.Specular);
			const std::array<const TextureData *, MAPS.size()> images{
				&maps.Colour, &maps.Normal, &maps.Packed, &maps.Emissive, &maps.Scatter
			};
			std::vector<std::string> own{name + ".mat"};
			for (size_t map = 0; map < MAPS.size(); ++map)
				if (!images[map]->Pixels.empty()) own.push_back(name + std::string(MAPS[map]));
			const auto taken =
				std::ranges::find_if(own, [&](const auto &file) { return written.contains(FileKey(file)); });
			if (taken != own.end()) {
				skip(path, "another block of the pack already gives " + *taken);
				return true;
			}
			for (const std::string &file : own)
				written.insert(FileKey(file));
			for (size_t map = 0; map < MAPS.size(); ++map)
				if (!images[map]->Pixels.empty() &&
					!WriteImage(output / (name + std::string(MAPS[map])), *images[map], failure))
					return false;

			std::string source = std::string(MARK) + "color = " + name + ".png\n";
			if (!maps.Normal.Pixels.empty()) source += "normal = " + name + "_normal.png\n";
			if (!maps.Packed.Pixels.empty()) {
				source += "packed_pbr = " + name + "_pbr.png\n";
				source += pictures.Specular.Pixels.empty()
							  ? "packed_roughness = none\npacked_metalness = none\n"
							  : "packed_roughness = r\npacked_metalness = b\n";
				source += pictures.Normal.Pixels.empty() ? "packed_occlusion = none\npacked_height = none\n"
														 : "packed_occlusion = g\npacked_height = a\n";
			}
			if (!maps.Emissive.Pixels.empty()) source += "emissive = " + name + "_emissive.png\n";
			if (!maps.Scatter.Pixels.empty())
				source += "scatter = " + name + "_scatter.png\nscattering = 1\n";
			if (!pictures.Specular.Pixels.empty())
				source += "specular = " + std::to_string(maps.Specular) + "\n";
			// The material goes last, so one that stands has every map it names.
			if (!Write(output / (name + ".mat"), std::as_bytes(std::span(source)))) {
				failure = "cannot write " + (output / (name + ".mat")).string();
				return false;
			}
			report.Blocks.push_back({
				.Name = name,
				.Width = pictures.Colour.Width,
				.Height = pictures.Colour.Height,
				.Normal = !pictures.Normal.Pixels.empty(),
				.Specular = !pictures.Specular.Pixels.empty(),
				.Glows = !maps.Emissive.Pixels.empty(),
				.Frames = pictures.Frames,
				.Porosity = maps.Porosity,
				.Scattering = maps.Scattering,
			});
			return true;
		};

		for (const auto &[path, name] : blocks)
			if (const auto pictures = load(path); pictures && !emit(path, name, *pictures)) return false;

		// Tiles that repeat over several blocks, put together. Apart, each picture wraps into
		// itself at its edges and shows a line there.
		for (const std::string &path : connected) {
			std::string reason;
			const auto repeat = RepeatOf(path, files.Read(path), reason);
			if (!reason.empty()) skip(path, reason);
			if (!repeat || repeat->Tiles.size() < 2) continue;
			if (repeat->Name.size() > MAXIMUM_NAME) {
				skip(path, "its name is longer than " + std::to_string(MAXIMUM_NAME) + " letters");
				continue;
			}
			Pictures whole;
			// Lays the tile at `index` into `into`, which the first tile gives its size.
			const auto lay = [&](const TextureData &tile, TextureData &into, size_t index) {
				if (index == 0) {
					if (tile.Pixels.empty()) return true;
					if (uint64_t(tile.Width) * repeat->Across > MAXIMUM_SIDE ||
						uint64_t(tile.Height) * repeat->Down > MAXIMUM_SIDE)
						return false;
					into = Blank(tile.Width * repeat->Across, tile.Height * repeat->Down);
				}
				if (tile.Width * repeat->Across != into.Width || tile.Height * repeat->Down != into.Height)
					return false;
				const size_t left = index % repeat->Across * tile.Width;
				const size_t top = index / repeat->Across * tile.Height;
				for (size_t row = 0; row < tile.Height; ++row)
					std::memcpy(
						&into.Pixels[((top + row) * into.Width + left) * 4],
						&tile.Pixels[row * tile.Width * 4],
						size_t(tile.Width) * 4
					);
				return true;
			};
			for (size_t index = 0; index < repeat->Tiles.size() && reason.empty(); ++index) {
				const std::string &from = repeat->Tiles[index];
				const auto tile = files.Has(from) ? load(from) : std::nullopt;
				if (!tile)
					reason = "its tile " + Shown(from) + " is missing or cannot be read";
				else if (!lay(tile->Colour, whole.Colour, index) || !lay(tile->Normal, whole.Normal, index) ||
						 !lay(tile->Specular, whole.Specular, index))
					reason = "its tiles have different sizes or maps, or are too large together";
			}
			if (!reason.empty())
				skip(path, reason);
			else if (!emit(path, repeat->Name, whole))
				return false;
		}
		if (report.Blocks.empty()) {
			failure = "no block texture in " + pack.string();
			return false;
		}
		report.Removed = RemoveLeftovers(output, written);
		return true;
	}
}
