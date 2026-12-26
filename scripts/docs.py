"""The engine's documents: writes what is generated and finds what is wrong. Needs only Python 3.10+.

  python scripts/docs.py build    docs-site/index.md takes the newest entries of CHANGELOG.md, docs-site/assets/docs-pages.js is written from
                                  docs-site/*.md in the order of docs-site/pages.json
  python scripts/docs.py check    links to files that do not exist (documents, source comments, the site), the file list against the repository,
                                  table rows with a wrong number of cells, pages that do not load, generated files that are not up to date.
                                  Ends with 1 when there is a problem (GitHub runs it after every push)
"""
import json, pathlib, re, shutil, subprocess, sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SITE = ROOT / "docs-site"
PAGES_JS = SITE / "assets/docs-pages.js"
NEWS = 12  # entries of the changelog shown on the start page
OWN = {"NoxRHI", "NoxUI", "NoxMCP", "NoxNet", "NoxAudio", "NoxTasks"}
CODE = {".cpp", ".h", ".hpp", ".inl", ".cs", ".slang", ".hlsl", ".hlsli", ".cmake"}
CODE_FOLDERS = ("NoxCore/src/", "NoxEditor/src/", "NoxEditor/assets/shaders/", "NoxRuntime/", "NoxMcp/", "NoxScriptCore/", "Tests/", "cmake/", "NoxCore/CMake/")


def read(path):
    return path.read_text(encoding="utf-8").replace("\r\n", "\n")


def write(path, text):
    old = path.read_bytes() if path.exists() else b""
    data = text.replace("\n", "\r\n") if b"\r\n" in old else text
    if data.encode("utf-8") != old:
        path.write_bytes(data.encode("utf-8"))
        print("written:", path.relative_to(ROOT).as_posix())


def tracked():
    out = subprocess.run(["git", "ls-files", "--cached", "--others", "--exclude-standard"], cwd=ROOT, capture_output=True, text=True, encoding="utf-8").stdout
    return [f for f in out.split("\n") if f and (ROOT / f).is_file()]


# --- build -----------------------------------------------------------------------------------------------------------------------------------

def changelog_entries():
    """The entries of CHANGELOG.md, newest first: a line "- " with the lines that belong to it."""
    entries = []
    for line in read(ROOT / "CHANGELOG.md").split("\n"):
        if line.startswith("- "):
            entries.append(line)
        elif line.startswith("  ") and entries:
            entries[-1] += "\n" + line
    return entries


def index_with_news():
    text = read(SITE / "index.md")
    begin, end = "<!-- news: written by scripts/docs.py from CHANGELOG.md -->", "<!-- end of news -->"
    a, b = text.index(begin) + len(begin), text.index(end)
    return text[:a] + "\n\n" + "\n".join(changelog_entries()[:NEWS]) + "\n\n" + text[b:]


def pipeline(mermaid):
    """The site draws flowcharts as steps: every labelled box of a mermaid chart in order; its first line is the title."""
    steps = []
    for label in re.findall(r'\w+\["([^"]*)"\]', "\n".join(mermaid)):
        title, _, rest = label.partition("\\n")
        title = re.sub(r"^\d+\.\s*", "", title)
        steps.append(f"Step {len(steps) + 1} | {title.replace('|', '/')} | {rest.replace(chr(92) + 'n', '; ').replace('|', '/')}")
    return ["```pipeline", *steps, "```"]


def site_lines(text):
    """Markdown as the site's reader takes it: one line per paragraph and list entry, no Sphinx-only blocks."""
    out, block, kind = [], [], None
    starts = re.compile(r"^\s*([-*|#>]|\d+\.\s|:::|```|<|---)")
    for line in text.split("\n"):
        if kind is not None:
            if line.startswith("```"):
                if kind == "mermaid":
                    out += pipeline(block)
                elif kind != "{toctree}":
                    out += ["```" + kind, *block, "```"]
                kind, block = None, []
            else:
                block.append(line)
            continue
        if line.startswith("```"):
            kind = line[3:].strip()
            continue
        if line.strip().startswith("<!--"):
            continue
        joins = line.strip() and not starts.match(line) and out and out[-1].strip() and not re.match(r"^\s*(\||#|:::|```|<|---)", out[-1])
        if joins:
            out[-1] = out[-1].rstrip() + " " + line.strip()
        else:
            out.append(line.rstrip())
    result = []
    for line in out:
        if line or (result and result[-1]):
            result.append(line)
    while result and not result[-1]:
        result.pop()
    return result


def pages_js(index_text):
    parts = ["// Written by scripts/docs.py from docs-site/*.md and docs-site/pages.json -- do not edit, run: python scripts/docs.py build", "",
             "window.NOX_DOCS_PAGES = ["]
    for page in json.loads(read(SITE / "pages.json")):
        text = index_text if page["id"] == "index" else read(SITE / (page["id"] + ".md"))
        lines = site_lines(text)
        if page["id"] == "file-reference":
            lines += ["", '<div id="master-file-explorer-mount"></div>']
        parts.append("    {")
        parts += [f"        {key}: {json.dumps(page[key], ensure_ascii=False)}," for key in ("id", "section", "title", "badge")]
        parts.append("        markdown: [")
        parts += ["            " + json.dumps(line, ensure_ascii=False) + "," for line in lines]
        parts += ["        ]", "    },"]
    return "\n".join(parts + ["];", ""])


def build():
    index = index_with_news()
    write(SITE / "index.md", index)
    write(PAGES_JS, pages_js(index))


# --- check ----------------------------------------------------------------------------------------------------------------------------------

def exists(target):
    """Whether a path of the repository exists; None when it lies in a library that is not checked out here."""
    target = target.split("#")[0].rstrip("/")
    if (ROOT / target).exists():
        return True
    library = re.match(r"NoxCore/vendors/(\w+)/", target)
    if library and not any((ROOT / "NoxCore/vendors" / library[1]).glob("*")):
        return None
    return False


def check():
    problems = []
    say = lambda where, what: problems.append(f"{where}: {what}")
    files = tracked()
    documents = [f for f in files if f.endswith(".md") and not f.startswith(("NoxCore/vendors/", "NoxEditor/assets/"))]

    # Links of the documents: beside the file, or on GitHub.
    for name in documents + ["docs-site/assets/manual-pages.js"]:
        text = re.sub(r"```.*?```", "", read(ROOT / name), flags=re.S)
        for target in re.findall(r"\]\(([^)\s]+)\)", text):
            github = re.match(r"https://github\.com/VanKalanchoe/(\w+)/(?:blob|tree)/main/(.+)", target)
            if github:
                path = github[2] if github[1] == "Noxiouse" else f"NoxCore/vendors/{github[1]}/{github[2]}"
                if exists(path) is False:
                    say(name, f"links {path}, which does not exist")
            elif target.startswith("file:"):
                say(name, f"links a file of one computer: {target}")
            elif name.endswith(".md") and not re.match(r"[a-z]+:|#", target):
                if not ((ROOT / name).parent / target.split("#")[0]).exists():
                    say(name, f"links {target}, which does not exist")

    # Documents named by path, in the sources and in the documents that are current.
    for name in files:
        path = ROOT / name
        if name.startswith(("NoxCore/vendors/", "docs/archive/", "docs/plans/")) or name in ("CHANGELOG.md", "scripts/docs.py"):
            continue
        if path.suffix in CODE | {".md", ".txt", ".js", ".py", ".bat", ".sh", ".yml", ".yaml"}:
            for target in set(re.findall(r"(?<![\w/.-])docs/[\w./-]+?\.md", path.read_text(encoding="utf-8", errors="replace"))):
                if not (ROOT / target).exists():
                    say(name, f"names {target}, which does not exist")

    # The file list.
    listed = re.findall(r'\{ path: "([^"]+)"', read(SITE / "assets/file-db.js"))
    for path in listed:
        if exists(path) is False:
            say("docs-site/assets/file-db.js", f"lists {path}, which does not exist")
    for path in sorted({p for p in listed if listed.count(p) > 1}):
        say("docs-site/assets/file-db.js", f"lists {path} twice")
    for path in files:
        if path.startswith(CODE_FOLDERS) and pathlib.PurePath(path).suffix in CODE and path not in listed:
            say("docs-site/assets/file-db.js", f"does not list {path}")

    # Every plan has its row in the map.
    readme = read(ROOT / "docs/README.md")
    for plan in sorted((ROOT / "docs/plans").glob("*.md")):
        if f"plans/{plan.name}" not in readme:
            say("docs/README.md", f"has no row for plans/{plan.name}")

    # Tables: a "|" inside a cell gives a row more cells than its header.
    def tables(name, lines):
        width = 0
        for number, line in enumerate(lines, 1):
            line = line.strip()
            if line.startswith("|") and line.endswith("|") and len(line) > 1:
                cells = line.count("|") - 1
                if width and cells != width:
                    say(name, f"line {number}: {cells} cells, the table has {width}: {line[:70]}")
                width = width or cells
            else:
                width = 0
    for page in json.loads(read(SITE / "pages.json")):
        source = SITE / (page["id"] + ".md")
        if not source.exists():
            say("docs-site/pages.json", f"names {page['id']}, which has no .md file")
            continue
        tables(source.relative_to(ROOT).as_posix(), read(source).split("\n"))

    # The pages load, and the manual's tables.
    node = shutil.which("node")
    if node:
        script = """const fs=require('fs'),vm=require('vm');const w={};for(const f of ['docs-pages.js','manual-pages.js','file-db.js'])
vm.runInNewContext(fs.readFileSync('docs-site/assets/'+f,'utf8'),{window:w},{filename:f});
console.log(JSON.stringify(w.NOX_MANUAL_PAGES.map(p=>[p.id,Array.isArray(p.markdown)?p.markdown:String(p.markdown).split('\\n')])))"""
        run = subprocess.run([node, "-e", script], cwd=ROOT, capture_output=True, text=True, encoding="utf-8")
        if run.returncode:
            say("docs-site/assets", "a page file does not load: " + run.stderr.strip().split("\n")[0])
        else:
            for page, lines in json.loads(run.stdout):
                tables(f"manual page {page}", lines)
    else:
        print("node is not installed: the page files were not loaded")

    # What is generated is up to date.
    index = index_with_news()
    if index != read(SITE / "index.md") or pages_js(index) != read(PAGES_JS):
        say("docs-site", "is not up to date, run: python scripts/docs.py build")

    for problem in problems:
        print(problem)
    print(f"{len(documents)} documents, {len(listed)} listed files, {len(problems)} problems")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    if sys.argv[1:] == ["build"]:
        build()
    elif sys.argv[1:] == ["check"]:
        sys.exit(check())
    else:
        sys.exit(__doc__)
