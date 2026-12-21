#!/usr/bin/env python3
"""Render a HUST HTML slide deck into a 16:9 PDF using headless Chromium."""

from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
from pathlib import Path


def find_browser() -> str:
    for candidate in ("chromium", "google-chrome", "chromium-browser"):
        path = shutil.which(candidate)
        if path:
            return path
    raise RuntimeError("Không tìm thấy Chromium/Chrome trong PATH.")


def build_pdf(input_html: Path, output_pdf: Path, budget_ms: int = 8000) -> None:
    if not input_html.is_file():
        raise FileNotFoundError(f"Không tìm thấy file HTML: {input_html}")

    output_pdf.parent.mkdir(parents=True, exist_ok=True)
    browser = find_browser()
    cmd = [
        browser,
        "--headless",
        "--disable-gpu",
        "--no-sandbox",
        "--user-data-dir=/tmp/chromium-hust-slide-pdf",
        "--run-all-compositor-stages-before-draw",
        f"--virtual-time-budget={budget_ms}",
        f"--print-to-pdf={output_pdf.resolve()}",
        "--no-pdf-header-footer",
        input_html.resolve().as_uri(),
    ]
    result = subprocess.run(cmd, capture_output=True, text=True)
    if result.returncode != 0 or not output_pdf.is_file():
        raise RuntimeError(
            f"Xuất PDF thất bại (exit={result.returncode}):\n{result.stderr}"
        )
    size_kb = output_pdf.stat().st_size / 1024
    print(f"OK: Đã xuất {output_pdf} ({size_kb:.1f} KB)")


def main() -> int:
    parser = argparse.ArgumentParser(description="Export HUST HTML slides to PDF")
    parser.add_argument("input_html", type=Path, help="Đường dẫn file slides.html")
    parser.add_argument("output_pdf", type=Path, help="Đường dẫn file slides.pdf")
    parser.add_argument(
        "--budget-ms",
        type=int,
        default=8000,
        help="Thời gian chờ JS (KaTeX/Mermaid) render (mặc định: 8000ms)",
    )
    args = parser.parse_args()
    try:
        build_pdf(args.input_html, args.output_pdf, args.budget_ms)
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
