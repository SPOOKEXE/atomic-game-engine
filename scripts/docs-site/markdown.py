"""Markdown to HTML, as the site wants it.

Headings get GitHub's anchors, links between repository files become links between
pages, code is highlighted, and a name of the script API links to its page. A link
that goes nowhere is a problem for the build to report.
"""

import html
import posixpath
import re
from pathlib import Path

from markdown_it import MarkdownIt
from pygments import lex
from pygments.lexers import get_lexer_by_name
from pygments.token import STANDARD_TYPES, Token
from pygments.util import ClassNotFound

SOURCE = "https://github.com/SPOOKEXE/atomic-game-engine/blob/main/"
FRONT_MATTER = re.compile(r"\A---\n(.*?)\n---\n", re.DOTALL)
API_NAME = re.compile(r"(?:Enum\.)?[A-Z]\w+")
API_CODE = re.compile(r"((?:Enum\.)?\w+)(?:[.:](\w+))?(?:\(.*\))?", re.DOTALL)
NEW_INSTANCE = re.compile(r"""(?:Instance\.new|game:GetService)\(["'](\w+)["']\)""")
# HTML the prose uses on purpose. Any other tag is a `<placeholder>` to show.
HTML_TAG = re.compile(r"<!--|</?(?:a|b|br|code|details|div|em|h[1-6]|img|kbd|li|p|strong|sub|summary|sup|ul)\b[^>]*>", re.I)
ALIASES = {"lua": "luau", "console": "shell", "sh": "shell"}


def slug(text: str) -> str:
    """The anchor GitHub gives a heading."""
    return re.sub(r"[^\w\- ]", "", text.strip().lower()).replace(" ", "-")


def summary_of(text: str) -> str:
    """The first plain sentence of a page, for lists and search."""
    match = FRONT_MATTER.match(text)
    text = text[match.end() :] if match else text
    in_code = False
    for block in re.split(r"\n\s*\n", text):
        block = block.strip()
        if block.startswith("```"):
            in_code = not (block.endswith("```") and len(block) > 3)
            continue
        if in_code:
            in_code = not block.endswith("```")
            continue
        block = re.sub(r"^#.*\n?", "", block).strip()
        if not block or block[0] in "|<!-#>" or re.match(r"\*\*Generated|\d+\. ", block):
            continue
        plain = plain_text(block)
        sentence = re.match(r".+?[.!?](?=\s|$)", plain)
        return (sentence[0] if sentence else plain)[:220]
    return ""


def plain_text(text: str) -> str:
    """Markdown without its marks."""
    text = re.sub(r"!?\[([^\]]*)\]\([^)]*\)", r"\1", text)
    return " ".join(re.sub(r"[`*]|<[^>]+>", "", text).split())


class Renderer:
    """Turns text into HTML for one site. `page` is the URL the HTML is for."""

    def __init__(self, root: Path, api):
        self.root = root
        self.api = api
        self.problems: list[str] = []
        # Repository path to URL, for every file that is a page.
        self.urls: dict[str, str] = {}
        # Local pictures the pages show: repository path to URL.
        self.pictures: dict[str, str] = {}
        # Example scripts that are shown as pages of their own.
        self.scripts: set[str] = set()
        # URL to its anchors, and the anchors links ask for, checked at the end.
        self.anchors: dict[str, set[str]] = {}
        self.wanted: list[tuple[str, str, str]] = []
        # URL of a reference entry to the pages whose text names it.
        self.mentions: dict[str, dict[str, int]] = {}
        self.markdown = MarkdownIt("commonmark", {"html": True, "linkify": False}).enable(["table", "strikethrough"])

    # -- links -----------------------------------------------------------------

    @staticmethod
    def relative(url: str, page: str) -> str:
        path, mark, anchor = url.partition("#")
        if path == page:
            return mark + anchor or posixpath.basename(page)
        return posixpath.relpath(path, posixpath.dirname(page) or ".") + mark + anchor

    def link_to(self, target: str, source: str, page: str) -> str:
        """Where a link written in the file `source` goes from the page `page`."""
        if re.match(r"[a-z][a-z0-9+.-]*:|//", target, re.I):
            return target
        path, _, anchor = target.partition("#")
        if not path:
            self.wanted.append((source, page, anchor))
            return target
        file = posixpath.normpath(posixpath.join(posixpath.dirname(source), path))
        url = self.urls.get(file) or self.urls.get(posixpath.join(file, "README.md"))
        if url is None and file.startswith("skills/") and file.endswith((".luau", ".js")) and (self.root / file).is_file():
            url = self.urls[file] = f"examples/{file.removeprefix('skills/').replace('/examples/', '/')}.html"
            self.scripts.add(file)
        if url is not None:
            if anchor:
                self.wanted.append((source, url, anchor))
            return self.relative(url + (f"#{anchor}" if anchor else ""), page)
        if not (self.root / file).exists():
            self.problems.append(f"{source}: link to {target}, which does not exist")
        return SOURCE + file + (f"#{anchor}" if anchor else "")

    def check_anchors(self) -> None:
        for source, url, anchor in self.wanted:
            if url in self.anchors and anchor not in self.anchors[url] and not re.fullmatch(r"L\d+(-L\d+)?", anchor):
                self.problems.append(f"{source}: no heading #{anchor} on {url}")

    # -- the script API in text ------------------------------------------------

    def api_url(self, code: str) -> str | None:
        """The reference page a piece of inline code names, if it names one."""
        made = NEW_INSTANCE.fullmatch(code)
        if made:
            entry = self.api.entries.get(("class", made[1]))
            return entry.url if entry else None
        match = API_CODE.fullmatch(code)
        if match is None:
            return None
        name, member = match[1], match[2]
        if name == "Enum" and member:
            entry, member = self.api.entries.get(("enum", member)), None
        elif name.startswith("Enum."):
            entry = self.api.entries.get(("enum", name[5:]))
            if entry and member not in {item[0] for item in entry.items}:
                return None if member else entry.url
        else:
            entry = {"workspace": self.api.entries.get(("class", "Workspace"))}.get(name) or self.api.find(name)
            if entry and member:
                for owner in [entry, *(self.api.ancestry(entry) if entry.kind == "class" else [])]:
                    if any(row.name == member for row in owner.members):
                        return f"{owner.url}#{member}"
                return None
        if entry is None:
            return None
        return entry.url + (f"#{member}" if member else "")

    def inline_code(self, code: str, page: str) -> str:
        shown = f"<code>{html.escape(code)}</code>"
        url = self.api_url(code)
        if url is None:
            return shown
        target = url.partition("#")[0]
        if target == page and "#" not in url:
            return shown
        pages = self.mentions.setdefault(target, {})
        pages[page] = pages.get(page, 0) + 1
        return f'<a class="api" href="{self.relative(url, page)}">{shown}</a>'

    def type_html(self, spelled: str, page: str) -> str:
        """A type as the declarations spell it, with a link on every known name."""
        out, last = [], 0
        for match in re.finditer(r'"[^"]*"|Enum\.\w+|[A-Za-z_]\w*', spelled):
            out.append(html.escape(spelled[last : match.start()]))
            last, word = match.end(), match[0]
            entry = self.api.by_type.get(word)
            if entry is not None:
                out.append(f'<a href="{self.relative(entry.url, page)}">{html.escape(word)}</a>')
            elif word in self.api.type_names:
                out.append(f'<a href="{self.relative("reference/types.html#" + word, page)}">{word}</a>')
            else:
                out.append(html.escape(word))
        return "".join(out) + html.escape(spelled[last:])

    # -- code ------------------------------------------------------------------

    def code(self, text: str, language: str, page: str) -> str:
        language = ALIASES.get(language, language)
        # An unlabelled block that reads as a command is one.
        try:
            lexer = get_lexer_by_name(language) if language and language != "text" else None
        except ClassNotFound:
            lexer = None
        if lexer is None:
            body = html.escape(text)
        else:
            parts = []
            for kind, value in lex(text, lexer):
                shown = html.escape(value)
                if language in ("luau", "javascript", "js", "ts") and API_NAME.fullmatch(value) and kind in Token.Name:
                    entry = self.api.by_type.get(value)
                    if entry is not None and entry.url != page:
                        shown = f'<a href="{self.relative(entry.url, page)}">{shown}</a>'
                while kind not in STANDARD_TYPES:
                    kind = kind.parent
                css = STANDARD_TYPES[kind]
                parts.append(f'<span class="{css}">{shown}</span>' if css and css != "w" else shown)
            body = "".join(parts)
        label = f'<span class="lang">{html.escape(language)}</span>' if lexer else ""
        return f'<div class="code">{label}<button class="copy" type="button">Copy</button><pre><code>{body.rstrip()}</code></pre></div>\n'

    # -- text ------------------------------------------------------------------

    def inline(self, text: str, source: str, page: str) -> str:
        """One line of Markdown, without a paragraph round it."""
        body, _ = self.text(text, source, page)
        return re.sub(r"\A<p>(.*)</p>\s*\Z", r"\1", body, flags=re.DOTALL)

    def text(self, text: str, source: str, page: str, row_ids: bool = False) -> tuple[str, list[tuple[int, str, str]]]:
        """The HTML of some Markdown and its headings as (level, anchor, title)."""
        match = FRONT_MATTER.match(text)
        if match:
            text = text[match.end() :]
        tokens = self.markdown.parse(text)
        headings, taken = [], {}
        in_heading = None
        for index, token in enumerate(tokens):
            if token.type == "heading_open":
                title = plain_text(tokens[index + 1].content)
                anchor = slug(title)
                count = taken.get(anchor, 0)
                taken[anchor] = count + 1
                if count:
                    anchor = f"{anchor}-{count}"
                token.attrSet("id", anchor)
                headings.append((int(token.tag[1]), anchor, title))
                in_heading = anchor
            elif token.type == "heading_close":
                in_heading = None
            elif token.type == "inline":
                if row_ids and tokens[index - 1].type == "td_open" and tokens[index - 2].type == "tr_open":
                    name = token.content.strip("`")
                    tokens[index - 2].attrSet("id", name)
                    taken[name] = 1
                self._children(token.children or [], source, page, linked=in_heading is not None)
            elif token.type == "html_block":
                token.content = self._html(token.content, source, page)
        self.anchors.setdefault(page, set()).update(taken, (anchor for _, anchor, _ in headings))

        out = []
        for token in tokens:
            if token.type in ("fence", "code_block"):
                out.append(self.code(token.content, token.info.split()[0] if token.info.strip() else "", page))
            elif token.type == "table_open":
                out.append('<div class="table"><table>')
            elif token.type == "table_close":
                out.append("</table></div>")
            elif token.type == "heading_open":
                out.append(f'<{token.tag} id="{token.attrGet("id")}">')
            elif token.type == "heading_close":
                out.append(f"</{token.tag}>\n")
            else:
                out.append(self.markdown.renderer.render([token], self.markdown.options, {}))
        body = "".join(out)
        # Doxygen's notes and GitHub's task boxes.
        body = body.replace("<li>[x] ", '<li class="done">').replace("<li>[_] ", '<li class="open">').replace("<li>[ ] ", '<li class="open">')
        return body, headings

    def _children(self, children, source: str, page: str, linked: bool) -> None:
        depth = 1 if linked else 0
        for child in children:
            if child.type == "link_open":
                child.attrSet("href", self.link_to(str(child.attrGet("href")), source, page))
                depth += 1
            elif child.type == "link_close":
                depth -= 1
            elif child.type == "image":
                child.attrSet("src", self._picture(str(child.attrGet("src")), source, page))
            elif child.type == "code_inline" and depth == 0:
                child.type, child.content = "html_inline", self.inline_code(child.content, page)
            elif child.type == "html_inline":
                child.content = self._html(child.content, source, page)

    def _html(self, content: str, source: str, page: str) -> str:
        if not HTML_TAG.match(content.lstrip()):
            return html.escape(content)
        content = re.sub(r'(<img[^>]*\bsrc=")([^"]+)', lambda m: m[1] + self._picture(m[2], source, page), content)
        return re.sub(r'(<a[^>]*\bhref=")([^"]+)', lambda m: m[1] + self.link_to(m[2], source, page), content)

    def _picture(self, target: str, source: str, page: str) -> str:
        if re.match(r"[a-z]+:", target):
            return target
        file = posixpath.normpath(posixpath.join(posixpath.dirname(source), target))
        if not (self.root / file).is_file():
            self.problems.append(f"{source}: picture {target} does not exist")
            return target
        url = self.pictures.setdefault(file, "media/" + file.replace("/", "-"))
        return self.relative(url, page)
