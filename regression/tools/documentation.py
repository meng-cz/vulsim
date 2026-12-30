"""A55 checks for the repository and both FULL documentation layouts."""
from pathlib import Path
import re
import subprocess
import tempfile
from urllib.parse import unquote, urlsplit


def git_paths(root, *args):
    names = subprocess.check_output(["git", "ls-files", "-z", *args], cwd=root, text=True)
    return {Path(name) for name in names.split("\0") if name and (root / name).is_file()}


def production_files(root):
    paths = git_paths(root, "--", "src", "tools", "sdk", "vullib")
    return {str(path) for path in paths
            if (path.suffix in {".h", ".hpp", ".cpp", ".sv", ".py"} or path == Path("tools/vulcomp"))
            and path != Path("tools/argparse.hpp")
            and (root / path).resolve() == root / path}


# File references have a single spelling everywhere, including tables and
# headings. Check the rest of each line too, even inside backticks.
ENTRY = re.compile(r"\[([^\[\]]+)\]\(([^()]*)\)")
LOOSE_PATH = re.compile(r"[/\\]|\.[a-zA-Z]|\]\(|\b(?:Makefile|Dockerfile)\b")
REQUIRED = {"src/elaboration/session.cpp", "tools/vulcomp"}


# Match the first opening delimiter so comments inside code (and vice
# versa) cannot hide the rest of the page. Keep offsets and line breaks.
NON_TEXT = re.compile(r"""
    ^[ ]{0,3}(?P<ticks>`{3,})[^\n]*\n.*?(?:^[ ]{0,3}(?P=ticks)`*[ \t]*$|\Z)
  | ^[ ]{0,3}(?P<tildes>~{3,})[^\n]*\n.*?(?:^[ ]{0,3}(?P=tildes)~*[ \t]*$|\Z)
  | <!--.*?(?:-->|\Z)
  | (?P<inline>(?<!`)(?P<mark>`+)(?!`).*?(?<!`)(?P=mark)(?!`))
""", re.M | re.S | re.X)


def markdown_text(body, *, keep_inline=False):
    def mask(match):
        if keep_inline and match["inline"]:
            return match[0]
        return re.sub(r"[^\n]", " ", match[0])

    return NON_TEXT.sub(mask, body)


def check_index(body, sources):
    found = set()
    lines = zip(body.splitlines(), markdown_text(body).splitlines(), strict=True)
    for number, (line, visible) in enumerate(lines, 1):
        for match in ENTRY.finditer(line):
            label, path = match.groups()
            assert (label == path and path in sources and not line[:match.start()].endswith("!")
                    and visible[match.start():match.end()] == match[0]), f"index.ai.md:{number}: {line}"
            found.add(path)
        # Even hidden text must not introduce bare paths.
        assert not LOOSE_PATH.search(ENTRY.sub("", line)), f"index.ai.md:{number}: {line}"
    assert REQUIRED <= found, f"index.ai.md: missing entries {sorted(REQUIRED - found)}"
    return len(found)


# An inline link/image or reference definition may put its destination on
# the next line. Report the destination's own line, including for HTML links.
LINK = re.compile(r"""
    (?:\]\(|^[ ]{0,3}\[[^\]\n]+\]:)[ \t]*(?:\n[ \t]*)?
    (?:<([^>\n]+)>|((?:[^\s()]|\([^()\n]*\))+))
  | <(?:img|a)\s+[^>]*?\b(?:src|href)=["']([^"']+)["']
""", re.I | re.M | re.X)


def page_links(page):
    text = markdown_text(page.read_text())
    for match in LINK.finditer(text):
        position = match.start(match.lastindex)
        yield text.count("\n", 0, position) + 1, match[match.lastindex]


def anchors(page):
    body = page.read_text()
    visible = markdown_text(body)
    result = set(re.findall(r"""<\w+\s+[^>]*?\b(?:id|name)=["']([^"']+)["']""", visible))
    # Inline code contributes to heading text, but cannot declare an HTML ID.
    titles = markdown_text(body, keep_inline=True)
    for line, title in zip(visible.splitlines(), titles.splitlines(), strict=True):
        heading = re.match(r" {0,3}#{1,6}(?=\s)", line)
        if heading:
            title = ENTRY.sub(r"\1", title[heading.end():].strip())
            slug = re.sub(r"[^\w -]", "", title.lower()).replace(" ", "-")
            candidate = slug
            serial = 0
            while candidate in result:
                serial += 1
                candidate = f"{slug}-{serial}"
            result.add(candidate)
    return result


def check_links(root, pages, *, excluded=(), distributed=None):
    """All paths are relative to this one tree, including fragment-only links."""
    headings = {}
    links = fragments = 0
    for relative in sorted(pages):
        page = root / relative
        assert page.is_file() and page.resolve() == page, f"{page}: missing or indirect page"
        for number, link in page_links(page):
            if link.startswith(("https://", "http://", "mailto:")):
                continue
            where = f"{page}:{number}: {link}"
            try:
                url = urlsplit(link)
                path = unquote(url.path)
                assert not (url.scheme or url.netloc or Path(path).is_absolute()), where
                target = page.parent / path if path else page
                target = target.resolve(strict=True)
            except (OSError, RuntimeError, ValueError) as error:
                raise AssertionError(f"{where}: {error}") from error
            assert target.is_relative_to(root), f"{where}: {target} outside {root}"
            assert not any(target.is_relative_to(root / d) for d in excluded), where
            if distributed is not None:
                assert target.relative_to(root) in distributed, f"{where}: not a distributed asset"
            links += 1
            if url.fragment:
                assert target.is_file() and target.suffix.lower() == ".md", where
                if target not in headings:
                    headings[target] = anchors(target)
                assert unquote(url.fragment) in headings[target], f"{where}: missing anchor in {target}"
                fragments += 1
    return dict(pages=len(pages), links=links, anchors=fragments)


def check_rejections(sources, tmp):
    """Mutate small independent fixtures, never live docs or build outputs."""
    def reject(check, evidence, *args, **kwargs):
        try:
            check(*args, **kwargs)
        except AssertionError as error:
            assert evidence in str(error), (evidence, error)
        else:
            raise AssertionError(f"{check.__name__} accepted {evidence}")

    def entry(path):
        return f"[{path}]({path})"

    valid = "\n".join(map(entry, sorted(REQUIRED)))
    check_index(valid, sources)
    for path in ("example/prodcon/Main.utb", "regression/generator_components_v1.py",
                 "regression.sh", "tools/argparse.hpp", "tools/missing.cpp", "src/vulcpp/CMakeLists.txt"):
        for line in (entry(path), f"## {path}", f"| `{path}` |", f"see {path}"):
            reject(check_index, path, valid + "\n" + line, sources)
    reject(check_index, "tools/vulcomp", valid + "\n[tools/vulcomp](tools/vulcomp-core.cpp)", sources)
    reject(check_index, "tools/vulcomp", valid + "\n`[tools/vulcomp](tools/vulcomp)`", sources)
    for path in REQUIRED:
        reject(check_index, path, valid.replace(entry(path), entry("tools/vulcomp-core.cpp")), sources)
        for hidden in ("<!-- {} -->", "```md\n{}\n```", "~~~\n{}\n~~~"):
            reject(check_index, path, valid.replace(entry(path), hidden.format(entry(path))), sources)
    for hidden in ("<!--\nregression.sh\n-->", "```\nregression.sh\n```"):
        reject(check_index, "regression.sh", valid + "\n" + hidden, sources)

    with tempfile.TemporaryDirectory(dir=tmp) as folder:
        tree = Path(folder) / "build"
        (tree / "install").mkdir(parents=True)
        outside = tree.parent / "other.md"
        outside.write_text("# Outside")
        (tree / "borrowed.md").symlink_to(outside)
        (tree / "install/other.md").write_text("# Other")
        page = tree / "demo.md"
        page.write_text("# `Demo`\n[ok](#demo)\n[more](\n  demo.md#demo)\n[ref][k]\n\n[k]:\n  demo.md\n"
                        "<!-- [ignored](missing.md) -->\n```md\n[ignored](missing.md)\n```")
        assert check_links(tree, [page.name]) == dict(pages=1, links=3, anchors=2)
        for body, evidence in (
                ("[bad](\nmissing.md)", "2: missing.md"),
                ("[bad][k]\n\n[k]:\n  missing.md", "4: missing.md"),
                ('`<a id="fake">`\n[bad](#fake)', "2: #fake"),
                ("<!--\n# Fake\n-->\n[bad](#fake)", "4: #fake"),
                ("~~~md\n# Fake\n~~~\n[bad](#fake)", "4: #fake")):
            page.write_text(body)
            reject(check_links, f"demo.md:{evidence}", tree, [page.name])
        for link in ("#missing", "missing.png", "../other.md", "borrowed.md", "install/other.md"):
            page.write_text(f'# Demo\n![bad]({link} "title")')
            allowed = {Path(page.name)} if link.startswith("install/") else None
            reject(check_links, f"demo.md:2: {link}", tree, [page.name], distributed=allowed)


HISTORY = ("doc/component/refactor-status.md", "doc/component/acceptance.json")
ASSETS = ("userguide", "example", "example-component", "doc/component", "config", "sdk", "vullib")


def check_documents(root, package):
    build = root / "build"
    sources = production_files(root)
    metrics = {"indexed_sources": check_index((root / "index.ai.md").read_text(), sources)}
    check_rejections(sources, package.parent)
    pages = git_paths(root, "--cached", "--others", "--exclude-standard", "--", "*.md", ":!third_party/")
    metrics["source"] = check_links(root, pages, excluded=("build",))
    expected = set()
    for page in pages:
        if str(page) in HISTORY:
            continue
        if page.is_relative_to("doc/userguide"):
            page = page.relative_to("doc")
        if any(page.is_relative_to(asset) for asset in ASSETS):
            expected.add(page)
    for name in HISTORY:
        assert (root / name).is_file(), name
    for tree in (build, package):
        for name in (*HISTORY, "userguide/components/10-refactor-status.md"):
            assert not (tree / name).exists(), tree / name
    # Only inspect staged directories in the build tree. Other regression
    # jobs can be writing to sibling directories during this check.
    staged = {p.relative_to(build) for asset in ASSETS for p in (build / asset).rglob("*.md")}
    distributed = {p.relative_to(package) for p in package.rglob("*")}
    installed = {p for p in distributed if p.suffix == ".md"}
    metrics["build"] = check_links(build, expected | staged, distributed=distributed)
    metrics["install"] = check_links(package, expected | installed)
    return metrics
