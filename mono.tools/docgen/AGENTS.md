# mono.tools/docgen - module invariants

Builds the documentation site from the plain `//` comments in public headers and the repository's Markdown. For
writing comments, read [`docs/CODE_DOCUMENTING.md`](../../docs/CODE_DOCUMENTING.md).

`just docs` builds the site, `just docs-serve` serves it, `just docs-check` fails on a malformed comment, a dangling
link or an undocumented public entity, and `just docs-pages` regenerates `pages/Modules.md` from the graph and the
`AGENTS.md` files. Never edit that page by hand.

## The filter

Doxygen reads only marked comments, so the filter rewrites them on the way in. The sources on disk never change.

- The line count must not change. Doxygen numbers source links from the filtered text, so one extra line puts every
  link one line out on a page that still looks right. `@file` is therefore written over the blank line beside the
  opening comment. The first case in `tests/Filter.cpp` holds this. Do not weaken it.
- A comment after code becomes `///<`. Plain `///` would attach it to the next member.
- A placeholder-shaped `<word>` is escaped, because Doxygen drops it as an HTML tag. Literal HTML in a comment is
  therefore not supported. Includes, template arguments and comparisons are left alone.
- Wire it with `FILTER_PATTERNS = *.hpp=...`, never `INPUT_FILTER`. The input includes Markdown, and C++ rules would
  rewrite the `//` in a URL.

## The site

- Only `include/` is documented. `src/` and `app/` are private and do not belong on an API page.
- The sidebar comes from the category pages' `@subpage` lists. Add a new guide to its category: configure rejects
  malformed, missing, multi-parent and cyclic entries, but does not notice an unlinked page.
- The HTML header is generated on each run by the installed Doxygen. A checked-in one breaks on another version.
- Doxygen is not a build prerequisite. Without it the `docs` target still exists and says how to install it.

## `docs-check` needs two passes

`EXTRACT_ALL = YES` silently disables `WARN_IF_UNDOCUMENTED`. The site pass needs the first, and the coverage pass needs
the second. `Doxyfile.check.in` is the same configuration with that switched. Do not fold it into `Doxyfile.in`: the
log goes clean and checks nothing.
