#include <engine/bake/Image.hpp>
#include <engine/imagecodec/Image.hpp>

#include <algorithm>
#include <array>
#include <assetc/ResourcePack.hpp>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <miniz.h>
#include <optional>
#include <span>

namespace assetc {
	namespace {
		namespace fs = std::filesystem;
		using engine::assets::TextureData;

		constexpr size_t MAXIMUM_FILE = 64u * 1024u * 1024u;
		constexpr size_t MAXIMUM_TOTAL = 2048u * 1024u * 1024u;
		constexpr size_t MAXIMUM_FILES = 65536;
		constexpr uint32_t MAXIMUM_SIDE = 8192;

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
		bool glows = false;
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
				if (shine[2] <= 64)
					porosity += shine[2] / 64.0;
				else
					scattering += (shine[2] - 65) / 190.0;
				const double emission = shine[3] == 255 ? 0 : shine[3] / 254.0;
				glows = glows || emission > 0;
				for (size_t channel = 0; channel < 3; ++channel)
					glow.Pixels[at + channel] =
						Encoded(Linear(std::to_integer<uint8_t>(colour.Pixels[at + channel])) * emission);
				glow.Pixels[at + 3] = std::byte{255};
			}
		if (glows) maps.Emissive = std::move(glow);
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
					if (!walk->is_regular_file(error)) continue;
					if (Files.size() == MAXIMUM_FILES) {
						failure = "the pack holds more than " + std::to_string(MAXIMUM_FILES) + " files";
						return false;
					}
					Files.emplace(
						walk->path().lexically_relative(root).generic_string(),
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
		};

		// The material name of a block's colour texture, or nothing for any other file.
		std::optional<std::string> BlockName(std::string_view path) {
			constexpr std::string_view PNG = ".png", ASSETS = "assets/";
			// An archive of a folder holds the pack one level down.
			const size_t root = path.starts_with(ASSETS) ? 0 : path.find("/assets/");
			if (root == std::string_view::npos || !path.ends_with(PNG)) return std::nullopt;
			path.remove_prefix(root == 0 ? ASSETS.size() : root + 1 + ASSETS.size());
			path.remove_suffix(PNG.size());
			if (path.ends_with("_n") || path.ends_with("_s")) return std::nullopt;
			const size_t space = path.find('/');
			if (space == std::string_view::npos) return std::nullopt;
			const std::string_view owner = path.substr(0, space);
			path.remove_prefix(space + 1);
			bool found = false;
			for (const std::string_view folder :
				 {"textures/block/", "textures/blocks/", "optifine/ctm/", "mcpatcher/ctm/"})
				if (!found && path.starts_with(folder)) {
					path.remove_prefix(folder.size());
					found = true;
				}
			if (!found || path.empty()) return std::nullopt;
			std::string name = owner == "minecraft" ? std::string() : std::string(owner) + "_";
			// Only letters, digits and `_-` reach the disk, so no name can climb out of the output.
			for (const char letter : path)
				name += (letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z') ||
								(letter >= '0' && letter <= '9') || letter == '-'
							? letter
							: '_';
			return name;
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

	bool ImportResourcePack(
		const fs::path &pack, const fs::path &output, PackReport &report, std::string &failure
	) {
		Pack files;
		if (!files.Open(pack, failure)) return false;
		std::error_code error;
		fs::create_directories(output, error);

		std::vector<std::pair<std::string, std::string>> blocks;
		files.Each([&](const std::string &path) {
			if (auto name = BlockName(path)) blocks.emplace_back(path, std::move(*name));
		});
		for (const auto &[path, name] : blocks) {
			const std::string stem = path.substr(0, path.size() - 4);
			const auto read = [&](const std::string &from, TextureData &image) {
				std::string reason;
				const std::vector<std::byte> bytes = files.Read(from);
				if (!bytes.empty() && engine::bake::ReadImage(bytes, image, reason) &&
					image.Width <= MAXIMUM_SIDE && image.Height <= MAXIMUM_SIDE)
					return true;
				report.Skipped.push_back(
					from + ": " +
					(bytes.empty()	  ? "damaged, or over the size limit"
					 : reason.empty() ? "wider or taller than " + std::to_string(MAXIMUM_SIDE)
									  : reason)
				);
				image = {};
				return false;
			};
			TextureData colour, normal, specular;
			if (!read(path, colour)) continue;
			if (files.Has(stem + "_n.png")) (void)read(stem + "_n.png", normal);
			if (files.Has(stem + "_s.png")) (void)read(stem + "_s.png", specular);

			// An animated texture is a strip of square frames. Each map is cut to its own first.
			uint32_t frames = 1;
			if (files.Has(path + ".mcmeta") && colour.Height > colour.Width &&
				colour.Height % colour.Width == 0) {
				frames = colour.Height / colour.Width;
				for (TextureData *image : {&colour, &normal, &specular})
					if (image->Width > 0 && image->Height > image->Width) {
						image->Height = image->Width;
						image->Pixels.resize(size_t(image->Width) * image->Width * 4);
					}
			}

			const BlockMaps maps = ConvertLabPbr(colour, normal, specular);
			std::string source = "color = " + name + ".png\n";
			if (!WriteImage(output / (name + ".png"), maps.Colour, failure)) return false;
			if (!maps.Normal.Pixels.empty()) {
				if (!WriteImage(output / (name + "_normal.png"), maps.Normal, failure)) return false;
				source += "normal = " + name + "_normal.png\n";
			}
			if (!maps.Packed.Pixels.empty()) {
				if (!WriteImage(output / (name + "_pbr.png"), maps.Packed, failure)) return false;
				source += "packed_pbr = " + name + "_pbr.png\n";
				source += specular.Pixels.empty() ? "packed_roughness = none\npacked_metalness = none\n"
												  : "packed_roughness = r\npacked_metalness = b\n";
				source += normal.Pixels.empty() ? "packed_occlusion = none\npacked_height = none\n"
												: "packed_occlusion = g\npacked_height = a\n";
			}
			if (!maps.Emissive.Pixels.empty()) {
				if (!WriteImage(output / (name + "_emissive.png"), maps.Emissive, failure)) return false;
				source += "emissive = " + name + "_emissive.png\n";
			}
			if (!specular.Pixels.empty()) source += "specular = " + std::to_string(maps.Specular) + "\n";
			// The material goes last, so one that stands has every map it names.
			if (!Write(output / (name + ".mat"), std::as_bytes(std::span(source)))) {
				failure = "cannot write " + (output / (name + ".mat")).string();
				return false;
			}
			report.Blocks.push_back({
				.Name = name,
				.Width = colour.Width,
				.Height = colour.Height,
				.Normal = !normal.Pixels.empty(),
				.Specular = !specular.Pixels.empty(),
				.Glows = !maps.Emissive.Pixels.empty(),
				.Frames = frames,
				.Porosity = maps.Porosity,
				.Scattering = maps.Scattering,
			});
		}
		if (report.Blocks.empty()) {
			failure = "no block texture in " + pack.string();
			return false;
		}
		return true;
	}
}
