import json
import shutil
from pathlib import Path

package = Path(__file__).resolve().parent.parent
manifest = json.loads((package / "package.json").read_text(encoding="utf-8"))
project = "Quail CSV"
release = manifest["version"]
author = "Vincent La"
copyright = "2026, Vincent La"

extensions = ["myst_parser"]
myst_heading_anchors = 3
exclude_patterns = ["_build"]
templates_path = ["_templates"]
html_theme = "furo"
html_title = project
html_theme_options = {
    "light_css_variables": {
        "color-brand-primary": "#a64116", "color-brand-content": "#9e3d14",
        "color-background-primary": "#fffdf9", "color-background-secondary": "#f9f5ec",
        "color-foreground-primary": "#1c223e", "color-foreground-secondary": "#52586e",
    },
    "dark_css_variables": {
        "color-brand-primary": "#ffb576", "color-brand-content": "#ffb576",
        "color-background-primary": "#171c30", "color-background-secondary": "#20263e",
        "color-foreground-primary": "#fff5df", "color-foreground-secondary": "#cdc9c3",
    },
}
html_css_files = ["docs.css"]
html_favicon = "_static/quail.png"

# Keep the ESM entry point, its relative imports and both binaries together.
if not (package / "dist/index.js").is_file():
    raise RuntimeError("Run npm run build in javascript/ before building the docs.")
html_static_path = ["_static", "../dist"]
html_extra_path = ["../LICENSE"]


def copy_comparisons(app, exception):
    if exception or app.builder.format != "html":
        return
    static = Path(app.outdir) / "_static"
    for report in ("typing.json", "strings.json"):
        shutil.copyfile(package / "benchmarks" / report, static / report)
    shutil.copytree(package / "node_modules/svgplot-wasm", static / "svgplot",
                    ignore=shutil.ignore_patterns("*.d.ts", "README.md", "package.json"),
                    dirs_exist_ok=True)


def setup(app):
    app.connect("build-finished", copy_comparisons)
