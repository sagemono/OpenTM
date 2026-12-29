"""MkDocs hooks that make the website out of README.md and docs/.

Both are written to be read on GitHub, so their links are relative to the
repository. These hooks leave the files alone and change the links on the way.
"""

import re
from pathlib import Path

from mkdocs.structure.files import File

ROOT = Path(__file__).resolve().parents[2]


def on_files(files, config):
    """Add what is outside docs/: the README as the home page, and its picture."""
    readme = (ROOT / "README.md").read_text(encoding="utf-8")
    readme = readme.replace("](docs/", "](")
    # Other files of the repository are not on the website.
    readme = readme.replace("](resources/", f"]({config.repo_url}/blob/main/resources/")
    files.append(File.generated(config, "index.md", content=readme))
    files.append(
        File.generated(config, "assets/app.png", abs_src_path=str(ROOT / "assets/app.png"))
    )
    return files


def on_page_markdown(markdown, page, config, files):
    """Point ../../releases and ../../issues at the repository."""
    return re.sub(r"\]\((?:\.\./)+(releases|issues)\b", rf"]({config.repo_url}/\1", markdown)


def on_serve(server, config, builder):
    """Rebuild for these as well, not only for docs/."""
    server.watch(str(ROOT / "README.md"))
    server.watch(str(ROOT / "assets"))
    return server
