#pragma once

// The one list of what this module can import.
//
// A row says how to recognise a format and how to read it. Every caller, from
// the command line to the editor, asks a registry which row a file belongs to,
// so a format is added by adding a row and nothing else learns its name.
//
// The built-in rows are fixed. A tool that reads a format of its own copies
// them, adds its row and passes the copy on.
//
// @tier L9 · shared

#include <engine/assets/ContentForm.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/bake/ImportNote.hpp>
#include <engine/bake/Model.hpp>
#include <engine/bake/RobloxModel.hpp>

#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::bake {

	// One format. Exactly one of the four readers is set, and it decides what the
	// format imports to.
	//
	// A reader is given the whole file, trusts nothing in it, leaves its output
	// alone on failure and says why in the note. It must be safe to call from
	// several threads at once.
	struct Importer {
		// What reports, settings and `--importers` call it.
		std::string Name;

		// Raised when the reader's result for the same bytes changes, so a build
		// cache cooks its files again.
		uint32_t Version = 1;

		// Lowercase, without the dot.
		std::vector<std::string> Extensions;

		// The content form a policy is asked about when the bytes, and not the
		// name, identified the file. `Unknown` for a format of the caller's own,
		// which a policy then judges by the file's name.
		assets::ContentForm Form = assets::ContentForm::Unknown;

		// Whether these leading bytes are this format. Unset for one with no
		// signature, which only a name can find.
		std::function<bool(std::span<const std::byte> bytes)> Sniff;

		// Geometry, with its materials and embedded images.
		std::function<bool(std::span<const std::byte> bytes, ImportedModel &out, ImportNote &failure)> Model;

		// A picture with pixels of its own.
		std::function<bool(std::span<const std::byte> bytes, assets::TextureData &out, ImportNote &failure)>
			Image;

		// A picture with none, which is drawn at the size asked for. Zero by zero
		// means the size the document states.
		std::function<bool(
			std::span<const std::byte> bytes,
			uint32_t width,
			uint32_t height,
			assets::TextureData &out,
			ImportNote &failure
		)>
			Drawing;

		// A tree of instances, which a world is built from.
		std::function<bool(std::span<const std::byte> bytes, RobloxModel &out, ImportNote &failure)> Scene;
	};

	// The importers a caller can use, in the order they are asked.
	class ImporterRegistry {
	  public:
		// The formats this module reads itself.
		//
		// @threadsafe
		static const ImporterRegistry &BuiltIn();

		// Adds a row in front of the ones already here, so a caller's importer
		// wins an extension it shares with a built-in one.
		//
		// @return `false` when the row has no name, no reader, more than one
		//         reader, neither an extension nor a signature, or a name that
		//         is already taken.
		bool Add(Importer row);

		// The row a file belongs to.
		//
		// A signature is evidence and a name is a claim, so bytes are asked
		// first. The name decides between rows whose signatures both match, and
		// finds the formats that have none.
		//
		// @param name  The file's name or path.
		// @param bytes The file, or empty when only the name is known.
		// @return The row, or null. Valid until the registry changes.
		const Importer *For(std::string_view name, std::span<const std::byte> bytes) const;

		// The row whose extension `name` carries, whatever the file holds. What
		// a directory walk uses to decide which files to open.
		const Importer *ForName(std::string_view name) const;

		// The row called `importer`, or null.
		const Importer *Named(std::string_view importer) const;

		std::span<const Importer> Rows() const {
			return Table;
		}

	  private:
		std::vector<Importer> Table;
	};
}
