#!/usr/bin/env python3
"""Validate the Ardashir static documentation site and repository Markdown doc links."""

from html.parser import HTMLParser
from pathlib import Path
import re
import sys
from urllib.parse import urldefrag


ROOT = Path(__file__).resolve().parents[2]
DOCS = ROOT / "Docs"

MARKDOWN_LINK_RE = re.compile(r"\[[^\]]+\]\(([^)\s]+)\)")
REMOVED_DOC_SEGMENTS = (
    "Docs/stories/",
)


class HtmlInspector(HTMLParser):
    def __init__(self):
        super().__init__()
        self.ids = set()
        self.refs = []
        self.has_title = False
        self.has_h1 = False
        self.svg_count = 0
        self._in_title = False
        self.title_text = []

    def handle_starttag(self, tag, attrs):
        attr_map = dict(attrs)
        if "id" in attr_map and attr_map["id"]:
            self.ids.add(attr_map["id"])
        if tag == "title":
            self._in_title = True
        elif tag == "h1":
            self.has_h1 = True
        elif tag == "svg":
            self.svg_count += 1
        for key in ("href", "src"):
            val = attr_map.get(key)
            if val:
                self.refs.append((tag, key, val))

    def handle_endtag(self, tag):
        if tag == "title":
            self._in_title = False
            if "".join(self.title_text).strip():
                self.has_title = True

    def handle_data(self, data):
        if self._in_title:
            self.title_text.append(data)


def validate_html_site(errors):
    if not (DOCS / ".nojekyll").is_file():
        errors.append("Missing Docs/.nojekyll required for GitHub Pages.")
    if not (DOCS / "index.html").is_file():
        errors.append("Missing Docs/index.html entry point.")

    html_files = sorted(DOCS.rglob("*.html"))
    if len(html_files) < 2:
        errors.append(f"Expected documentation home and module pages under Docs/, found {len(html_files)}.")
        return

    parsed = {}
    for path in html_files:
        inspector = HtmlInspector()
        text = path.read_text(encoding="utf-8")
        inspector.feed(text)
        parsed[path.resolve()] = inspector
        rel = path.relative_to(ROOT).as_posix()
        if not inspector.has_title:
            errors.append(f"{rel}: missing non-empty <title>.")
        if not inspector.has_h1:
            errors.append(f"{rel}: missing <h1> heading.")
        for svg_match in re.finditer(r"<svg[\s\S]*?</svg>", text):
            bad_tags = re.findall(r"<(code|strong|em)\b", svg_match.group(0))
            if bad_tags:
                errors.append(f"{rel}: invalid HTML tag(s) {sorted(set(bad_tags))} inside <svg> (use <tspan>).")

    for path, inspector in parsed.items():
        rel = path.relative_to(ROOT).as_posix()
        for tag, attr, raw in inspector.refs:
            if raw.startswith(("http://", "https://", "mailto:", "javascript:", "data:")):
                continue
            target_str, frag = urldefrag(raw)
            if not target_str:
                if frag and frag not in inspector.ids:
                    errors.append(f"{rel}: broken in-page anchor #{frag}.")
                continue
            if target_str.startswith("Examples/"):
                continue
            resolved = (path.parent / target_str).resolve()
            if not resolved.is_relative_to(DOCS.resolve()):
                errors.append(f"{rel}: link escapes Docs/ root: {raw}")
                continue
            if not resolved.exists():
                errors.append(f"{rel}: broken {tag}[{attr}] target: {raw}")
                continue
            if frag and resolved in parsed:
                # API reference pages materialize #api-* anchors dynamically in JS.
                if resolved.name == "api-reference.html" and frag.startswith("api-"):
                    continue
                if frag not in parsed[resolved].ids:
                    errors.append(f"{rel}: broken fragment #{frag} in {raw}")

    print(f"Validated {len(html_files)} HTML pages under Docs/ ({sum(i.svg_count for i in parsed.values())} inline SVGs).")


def validate_markdown_doc_links(errors):
    md_files = [ROOT / "README.md"]
    for folder in ("Conventions", "Integrations", "Source"):
        base = ROOT / folder
        if base.is_dir():
            for md in sorted(base.rglob("*.md")):
                if "ThirdParty" not in md.parts:
                    md_files.append(md)

    checked = 0
    for md in md_files:
        if not md.is_file():
            continue
        text = md.read_text(encoding="utf-8")
        rel_md = md.relative_to(ROOT).as_posix()
        for seg in REMOVED_DOC_SEGMENTS:
            if seg in text:
                errors.append(f"{rel_md}: still references removed doc path '{seg}'.")
        for match in MARKDOWN_LINK_RE.finditer(text):
            raw = match.group(1)
            if raw.startswith(("http://", "https://", "mailto:", "#")):
                continue
            target_str, frag = urldefrag(raw)
            if not target_str:
                continue
            resolved = (md.parent / target_str).resolve()
            if resolved.is_relative_to(DOCS.resolve()):
                checked += 1
                if not resolved.exists():
                    errors.append(f"{rel_md}: broken link into Docs/: {raw}")
                elif frag and resolved.suffix == ".html":
                    ins = HtmlInspector()
                    ins.feed(resolved.read_text(encoding="utf-8"))
                    if frag not in ins.ids:
                        errors.append(f"{rel_md}: broken Docs/ anchor #{frag} in {raw}")

    print(f"Checked {checked} Markdown links into Docs/ across {len(md_files)} Markdown files.")


def main():
    errors = []
    validate_html_site(errors)
    validate_markdown_doc_links(errors)
    if errors:
        print("\nDocumentation validation FAILED:", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        return 1
    print("Documentation validation PASSED with 0 errors.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
