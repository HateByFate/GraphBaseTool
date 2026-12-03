#!/usr/bin/env python3
"""Рендер headless-демо алгоритмов: SVG-кадры -> GIF для README.

Требуется собранный проект и ImageMagick 7 (`magick`). GUI, дисплей и ffmpeg не
нужны: кадры детерминированные, их рисуют примеры `dijkstra_trace` и
`trace_algorithms`.

Целевой GIF подменяется только после успешной проверки результата, чтобы
сломанный рендер не испортил закоммиченный файл.

Пример:
    python3 scripts/render_demo.py                 # все демо
    python3 scripts/render_demo.py --algo astar    # только A*
    python3 scripts/render_demo.py --algo all --delay 12
"""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from dataclasses import dataclass
from pathlib import Path


@dataclass(frozen=True)
class Demo:
    name: str
    binary: str
    output: str
    # По умолчанию: прореживание кадров и задержка (1/100 с). У матриц и
    # таблиц расстояний кадров мало, их не прореживаем и держим дольше.
    stride: int = 1
    delay: int = 10
    # Аргументы, если бинарь не принимает каталог кадров напрямую.
    cli_algo: str | None = None


DEMOS: dict[str, Demo] = {
    "dijkstra": Demo(
        name="dijkstra",
        binary="dijkstra_trace",
        output="docs/images/dijkstra_grid.gif",
        stride=2,
        delay=10,
    ),
    "astar": Demo(
        name="astar",
        binary="trace_algorithms",
        output="docs/images/astar_grid.gif",
        stride=2,
        delay=8,
        cli_algo="astar",
    ),
    "bellman-ford": Demo(
        name="bellman-ford",
        binary="trace_algorithms",
        output="docs/images/bellman_ford.gif",
        stride=1,
        delay=70,
        cli_algo="bellman-ford",
    ),
    "floyd-warshall": Demo(
        name="floyd-warshall",
        binary="trace_algorithms",
        output="docs/images/floyd_warshall.gif",
        stride=1,
        delay=70,
        cli_algo="floyd-warshall",
    ),
}


def configure_output() -> None:
    """Русские сообщения не должны падать в cp1251-консоли Windows."""
    for stream in (sys.stdout, sys.stderr):
        reconfigure = getattr(stream, "reconfigure", None)
        if reconfigure is not None:
            reconfigure(encoding="utf-8", errors="replace")


def find_binary(root: Path, name: str) -> Path | None:
    candidates = []
    for folder in ("build/bin", "build/bin/Release", "build/Release", "build"):
        candidates.append(root / folder / name)
        candidates.append(root / folder / (name + ".exe"))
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


def render_one(root: Path, demo: Demo, magick: str, args: argparse.Namespace) -> Path:
    binary = find_binary(root, demo.binary)
    if binary is None:
        raise SystemExit(
            f"не найден {demo.binary}: собери проект (cmake --build build)")

    frames_dir = Path(tempfile.mkdtemp(prefix=f"graphbase-{demo.name}-"))
    out_path = Path(args.out) if args.out else root / demo.output
    if not out_path.is_absolute():
        out_path = root / out_path
    temp_gif = out_path.with_name(out_path.name + ".tmp.gif")
    try:
        if demo.cli_algo is None:
            command = [str(binary), str(frames_dir)]
        else:
            command = [str(binary), "--algo", demo.cli_algo, "--out", str(frames_dir)]
        run_checked(command)

        svg_frames = sorted(frames_dir.glob("frame_*.svg"))
        if not svg_frames:
            raise SystemExit(f"кадры не найдены в {frames_dir}")

        # Финальный кадр с путём/ответом не должен потеряться при прореживании.
        stride = max(1, args.stride if args.stride is not None else demo.stride)
        selected = svg_frames[::stride]
        if selected[-1] != svg_frames[-1]:
            selected.append(svg_frames[-1])
        svg_frames = selected

        # Один процесс на все кадры: десятки отдельных запусков ImageMagick
        # слишком медленные. -depth 8: 16-битные PNG раздувают GIF без выигрыша.
        run_checked([magick, "mogrify", "-format", "png", "-depth", "8"]
                    + [str(svg) for svg in svg_frames])
        png_frames = [svg.with_suffix(".png") for svg in svg_frames]
        for png in png_frames:
            if not png.is_file() or png.stat().st_size == 0:
                raise SystemExit(f"не удалось растеризовать {png}")

        out_path.parent.mkdir(parents=True, exist_ok=True)
        delay = args.delay if args.delay is not None else demo.delay
        command = [magick, "-delay", str(delay), "-loop", "0"]
        command.extend(str(png) for png in png_frames)
        command.extend(["-layers", "Optimize", str(temp_gif)])
        run_checked(command)

        frames_in_gif = count_frames(magick, temp_gif)
        if frames_in_gif != len(png_frames):
            raise SystemExit(
                f"GIF содержит {frames_in_gif} кадров вместо {len(png_frames)}: "
                "не подменяю целевой файл")
        if temp_gif.stat().st_size < 1024:
            raise SystemExit("GIF подозрительно мал: не подменяю целевой файл")

        os.replace(temp_gif, out_path)
        size_kb = out_path.stat().st_size / 1024.0
        print(f"{demo.name}: кадров {len(png_frames)}, GIF {out_path} ({size_kb:.1f} КБ)")
        if args.keep_frames:
            print(f"  временные кадры: {frames_dir}")
        return out_path
    finally:
        if temp_gif.exists():
            temp_gif.unlink()
        if not args.keep_frames:
            shutil.rmtree(frames_dir, ignore_errors=True)


def main() -> int:
    configure_output()

    parser = argparse.ArgumentParser(description="SVG-кадры -> GIF для README")
    parser.add_argument("--algo", choices=[*DEMOS, "all"], default="all",
                        help="какое демо рендерить (по умолчанию all)")
    parser.add_argument("--out", help="куда положить GIF (только для одного --algo)")
    parser.add_argument("--delay", type=int,
                        help="задержка кадра в 1/100 секунды (по умолчанию — на алгоритм)")
    parser.add_argument("--stride", type=int,
                        help="брать каждый N-й кадр (по умолчанию — на алгоритм)")
    parser.add_argument("--keep-frames", action="store_true",
                        help="не удалять временный каталог с SVG/PNG")
    args = parser.parse_args()

    if args.out and args.algo == "all":
        parser.error("--out имеет смысл только с конкретным --algo")

    root = Path(__file__).resolve().parent.parent
    magick = find_magick()
    if magick is None:
        sys.stderr.write("не найден ImageMagick: нужен `magick` в PATH\n")
        return 1
    run_checked([magick, "-version"])

    names = list(DEMOS) if args.algo == "all" else [args.algo]
    for name in names:
        render_one(root, DEMOS[name], magick, args)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
