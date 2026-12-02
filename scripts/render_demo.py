#!/usr/bin/env python3
"""Рендер headless-демо Дейкстры: SVG-кадры -> GIF для README.

Требуется собранный `build/bin/dijkstra_trace` и ImageMagick 7 (`magick`).
GUI, дисплей и ffmpeg не нужны: кадры детерминированные.

Целевой GIF подменяется только после успешной проверки результата, чтобы
сломанный рендер не испортил закоммиченный файл.

Пример:
    python3 scripts/render_demo.py
    python3 scripts/render_demo.py --out /tmp/demo.gif --delay 8
"""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

BINARY_NAME = "dijkstra_trace"


def configure_output() -> None:
    """Русские сообщения не должны падать в cp1251-консоли Windows."""
    for stream in (sys.stdout, sys.stderr):
        reconfigure = getattr(stream, "reconfigure", None)
        if reconfigure is not None:
            reconfigure(encoding="utf-8", errors="replace")


def find_binary(root: Path, explicit: str | None) -> Path | None:
    if explicit:
        path = Path(explicit)
        return path if path.is_file() else None
    candidates = []
    for folder in ("build/bin", "build/bin/Release", "build/Release", "build"):
        candidates.append(root / folder / BINARY_NAME)
        candidates.append(root / folder / (BINARY_NAME + ".exe"))
    for path in candidates:
        if path.is_file():
            return path
    return None


def find_magick() -> str | None:
    # Только IM7: в IM6 identify/mogrify — отдельные бинарники, и `magick ...`
    # синтаксис не работает. Fallback на convert давал бы непонятную ошибку.
    return shutil.which("magick")


def run_checked(command: list[str]) -> subprocess.CompletedProcess:
    result = subprocess.run(command, capture_output=True, text=True,
                            encoding="utf-8", errors="replace")
    if result.returncode != 0:
        sys.stderr.write(result.stdout or "")
        sys.stderr.write(result.stderr or "")
        raise SystemExit(f"команда завершилась с кодом {result.returncode}: {' '.join(command)}")
    return result


def count_frames(magick: str, gif_path: Path) -> int:
    result = run_checked([magick, "identify", str(gif_path)])
    return sum(1 for line in result.stdout.splitlines() if line.strip())


def main() -> int:
    configure_output()

    parser = argparse.ArgumentParser(description="SVG-кадры dijkstra_trace -> GIF")
    parser.add_argument("--binary", help="путь к dijkstra_trace (по умолчанию ищем в build/)")
    parser.add_argument("--out", default="docs/images/dijkstra_grid.gif",
                        help="куда положить GIF (по умолчанию docs/images/dijkstra_grid.gif)")
    parser.add_argument("--delay", type=int, default=10,
                        help="задержка кадра в 1/100 секунды (по умолчанию 10)")
    parser.add_argument("--stride", type=int, default=2,
                        help="брать каждый N-й кадр (по умолчанию 2: внутренний "
                             "SVG-рендерер ImageMagick медленный, а для GIF разницы нет)")
    parser.add_argument("--keep-frames", action="store_true",
                        help="не удалять временный каталог с SVG/PNG")
    args = parser.parse_args()

    root = Path(__file__).resolve().parent.parent
    binary = find_binary(root, args.binary)
    if binary is None:
        sys.stderr.write(
            f"не найден {BINARY_NAME}: собери проект (cmake --build build) "
            "или передай --binary\n")
        return 1

    magick = find_magick()
    if magick is None:
        sys.stderr.write("не найден ImageMagick: нужен `magick` в PATH\n")
        return 1
    run_checked([magick, "-version"])

    frames_dir = Path(tempfile.mkdtemp(prefix="graphbase-demo-"))
    out_path = Path(args.out)
    if not out_path.is_absolute():
        out_path = root / out_path
    # Расширение важно: по нему ImageMagick выбирает формат выходного файла.
    temp_gif = out_path.with_name(out_path.name + ".tmp.gif")
    try:
        run_checked([str(binary), str(frames_dir)])
        svg_frames = sorted(frames_dir.glob("frame_*.svg"))
        if not svg_frames:
            sys.stderr.write(f"кадры не найдены в {frames_dir}\n")
            return 1
        # Финальный кадр с путём не должен потеряться при прореживании.
        stride = max(1, args.stride)
        selected = svg_frames[::stride]
        if selected[-1] != svg_frames[-1]:
            selected.append(svg_frames[-1])
        svg_frames = selected

        # Один процесс на все кадры: 97 отдельных запусков ImageMagick слишком медленные.
        # -depth 8: 16-битные PNG раздувают GIF без выигрыша в качестве.
        run_checked([magick, "mogrify", "-format", "png", "-depth", "8"]
                    + [str(svg) for svg in svg_frames])
        png_frames = [svg.with_suffix(".png") for svg in svg_frames]
        for png in png_frames:
            if not png.is_file() or png.stat().st_size == 0:
                sys.stderr.write(f"не удалось растеризовать {png}\n")
                return 1

        out_path.parent.mkdir(parents=True, exist_ok=True)
        command = [magick, "-delay", str(args.delay), "-loop", "0"]
        command.extend(str(png) for png in png_frames)
        command.extend(["-layers", "Optimize", str(temp_gif)])
        run_checked(command)

        frames_in_gif = count_frames(magick, temp_gif)
        if frames_in_gif != len(png_frames):
            sys.stderr.write(
                f"GIF содержит {frames_in_gif} кадров вместо {len(png_frames)}: "
                "не подменяю целевой файл\n")
            return 1
        if temp_gif.stat().st_size < 1024:
            sys.stderr.write("GIF подозрительно мал: не подменяю целевой файл\n")
            return 1

        os.replace(temp_gif, out_path)
        size_kb = out_path.stat().st_size / 1024.0
        print(f"кадров: {len(png_frames)}, GIF: {out_path} ({size_kb:.1f} КБ)")
        if args.keep_frames:
            print(f"временные кадры: {frames_dir}")
        return 0
    finally:
        if temp_gif.exists():
            temp_gif.unlink()
        if not args.keep_frames:
            shutil.rmtree(frames_dir, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
