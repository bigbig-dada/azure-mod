#!/usr/bin/env python3
"""Analyze PresentMon/CapFrameX CSV captures for apmod A/B/C comparisons."""

from __future__ import annotations

import argparse
import csv
import json
import math
import statistics
import sys
from dataclasses import asdict, dataclass
from pathlib import Path
from typing import Iterable


class AnalysisError(ValueError):
    pass


@dataclass
class FrameSeries:
    label: str
    path: str
    times: list[float]
    frame_ms: list[float]


@dataclass
class SeriesMetrics:
    label: str
    frames: int
    mean_ms: float
    avg_fps: float
    one_percent_low_ms: float
    one_percent_low_fps: float
    p99_ms: float
    p99_fps: float
    median_ms: float
    max_ms: float
    fps_loss_percent: float | None = None


@dataclass
class SwitchSpike:
    label: str
    switch_seconds: float
    nearest_seconds: float
    frames: int
    max_ms: float
    peak_fps: float
    excess_ms: float
    long_frames: int
    threshold_ms: float


def normalized(name: str) -> str:
    return "".join(character for character in name.lower() if character.isalnum())


def detect_delimiter(sample: str) -> str:
    try:
        return csv.Sniffer().sniff(sample, delimiters=",;").delimiter
    except csv.Error:
        comma = sample.count(",")
        semicolon = sample.count(";")
        if not comma and not semicolon:
            return ","
        return "," if comma >= semicolon else ";"


def find_column(columns: Iterable[str], candidates: Iterable[str]) -> int | None:
    lookup = {normalized(column): index for index, column in enumerate(columns)}
    for candidate in candidates:
        if normalized(candidate) in lookup:
            return lookup[normalized(candidate)]
    return None


def finite_float(value: str, path: Path, row: int, column: str) -> float:
    try:
        result = float(value.strip())
    except ValueError as error:
        raise AnalysisError(f"{path}: row {row}: invalid {column}: {value!r}") from error
    if not math.isfinite(result):
        raise AnalysisError(f"{path}: row {row}: non-finite {column}")
    return result


def read_series(path: Path, label: str) -> FrameSeries:
    try:
        with path.open("r", encoding="utf-8-sig", newline="") as stream:
            sample = stream.read(8192)
            if not sample.strip():
                raise AnalysisError(f"{path}: empty CSV")
            stream.seek(0)
            reader = csv.reader(stream, delimiter=detect_delimiter(sample))
            try:
                columns = next(reader)
            except StopIteration as error:
                raise AnalysisError(f"{path}: missing CSV header") from error
            frame_column = find_column(
                columns,
                ("MsBetweenPresents", "FrameTime", "FrameTimeMs", "Frametime(ms)", "Ms"),
            )
            if frame_column is None:
                raise AnalysisError(f"{path}: no frame-time column found")
            time_column = find_column(columns, ("TimeInSeconds", "Time", "Timestamp", "TimestampMs", "TimeMs"))
            frame_ms: list[float] = []
            times: list[float] = []
            elapsed_ms = 0.0
            time_scale = 1.0
            if time_column is not None:
                name = normalized(columns[time_column])
                time_scale = 0.001 if name in {"timestampms", "timems"} else 1.0
            for row_number, row in enumerate(reader, start=2):
                if not row or all(not cell.strip() for cell in row):
                    continue
                if len(row) != len(columns):
                    raise AnalysisError(f"{path}: row {row_number}: column count differs from header")
                value = finite_float(row[frame_column], path, row_number, columns[frame_column])
                if value <= 0:
                    raise AnalysisError(f"{path}: row {row_number}: frame time must be positive")
                frame_ms.append(value)
                if time_column is not None:
                    times.append(finite_float(row[time_column], path, row_number, columns[time_column]) * time_scale)
                else:
                    times.append(elapsed_ms / 1000.0)
                elapsed_ms += value
    except OSError as error:
        raise AnalysisError(f"{path}: {error}") from error
    if not frame_ms:
        raise AnalysisError(f"{path}: no frame samples")
    if any(later < earlier for earlier, later in zip(times, times[1:])):
        raise AnalysisError(f"{path}: timestamps must be non-decreasing")
    return FrameSeries(label, str(path), times, frame_ms)


def nearest_rank(sorted_values: list[float], percentile: float) -> float:
    return sorted_values[max(0, math.ceil(percentile * len(sorted_values)) - 1)]


def metrics(series: FrameSeries, baseline_fps: float | None = None) -> SeriesMetrics:
    values = series.frame_ms
    mean_ms = statistics.fmean(values)
    avg_fps = 1000.0 / mean_ms
    ordered = sorted(values, reverse=True)
    low_count = max(1, math.ceil(len(values) * 0.01))
    low_ms = statistics.fmean(ordered[:low_count])
    p99_ms = nearest_rank(sorted(values), 0.99)
    loss = None if baseline_fps is None else (baseline_fps - avg_fps) / baseline_fps * 100.0
    return SeriesMetrics(
        series.label,
        len(values),
        mean_ms,
        avg_fps,
        low_ms,
        1000.0 / low_ms,
        p99_ms,
        1000.0 / p99_ms,
        statistics.median(values),
        max(values),
        loss,
    )


def switch_spikes(
    series: FrameSeries,
    series_metrics: SeriesMetrics,
    switch_times: list[float],
    window_ms: float,
) -> list[SwitchSpike]:
    spikes: list[SwitchSpike] = []
    window = window_ms / 1000.0
    threshold = max(2.0 * series_metrics.median_ms, 1000.0 / 60.0)
    for switch in switch_times:
        nearest_index = min(
            range(len(series.times)),
            key=lambda index: abs(series.times[index] - switch),
        )
        selected = [
            index
            for index, timestamp in enumerate(series.times)
            if switch - window <= timestamp <= switch + window
        ]
        if not selected:
            raise AnalysisError(f"{series.path}: no frames within switch window at {switch:.3f}s")
        peak = max(series.frame_ms[index] for index in selected)
        spikes.append(
            SwitchSpike(
                series.label,
                switch,
                series.times[nearest_index],
                len(selected),
                peak,
                1000.0 / peak,
                peak - series_metrics.median_ms,
                sum(series.frame_ms[index] > threshold for index in selected),
                threshold,
            )
        )
    return spikes


def analyze(
    captures: list[Path],
    labels: list[str] | None = None,
    switch_times: list[float] | None = None,
    window_ms: float = 100.0,
) -> dict:
    if labels is not None and len(labels) != len(captures):
        raise AnalysisError("labels must match the number of captures")
    if labels is not None and len(set(labels)) != len(labels):
        raise AnalysisError("labels must be unique")
    if window_ms <= 0 or not math.isfinite(window_ms):
        raise AnalysisError("switch window must be positive")
    names = labels or [chr(ord("A") + index) for index in range(len(captures))]
    series = [read_series(path, name) for path, name in zip(captures, names)]
    baseline = metrics(series[0]).avg_fps
    measured = [metrics(item, None if index == 0 else baseline) for index, item in enumerate(series)]
    switches = switch_times or []
    if any(value < 0 or not math.isfinite(value) for value in switches):
        raise AnalysisError("switch times must be finite and non-negative")
    spikes = [spike for item, values in zip(series, measured) for spike in switch_spikes(item, values, switches, window_ms)]
    return {
        "baseline": names[0],
        "window_ms": window_ms,
        "series": [asdict(item) for item in measured],
        "switches": [asdict(item) for item in spikes],
    }


def render_text(report: dict) -> str:
    lines = [
        f"Baseline: {report['baseline']}",
        "Group  Frames    Avg FPS    1% Low FPS    P99 ms   P99 FPS    Loss vs base",
    ]
    for item in report["series"]:
        loss = "   —" if item["fps_loss_percent"] is None else f"{item['fps_loss_percent']:9.2f}%"
        lines.append(
            f"{item['label']:>5}  {item['frames']:6d}  {item['avg_fps']:10.2f}  "
            f"{item['one_percent_low_fps']:11.2f}  {item['p99_ms']:8.3f}  "
            f"{item['p99_fps']:8.2f}  {loss}"
        )
    if report["switches"]:
        lines.extend(
            [
                "",
                f"Switch spikes (±{report['window_ms']:g} ms):",
                "Group  Switch(s)  Frames  Max ms  Peak FPS  Excess ms  Long frames  Threshold ms",
            ]
        )
        for item in report["switches"]:
            lines.append(
                f"{item['label']:>5}  {item['switch_seconds']:10.3f}  {item['frames']:6d}  "
                f"{item['max_ms']:6.2f}  {item['peak_fps']:8.2f}  {item['excess_ms']:9.2f}  "
                f"{item['long_frames']:11d}  {item['threshold_ms']:12.2f}"
            )
    return "\n".join(lines)


def parse_switches(value: str) -> list[float]:
    if not value.strip():
        return []
    try:
        result = [float(item.strip()) for item in value.split(",") if item.strip()]
    except ValueError as error:
        raise argparse.ArgumentTypeError("switch times must be comma-separated seconds") from error
    if any(not math.isfinite(item) or item < 0 for item in result):
        raise argparse.ArgumentTypeError("switch times must be finite and non-negative")
    return result


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("captures", nargs="+", type=Path, help="CSV captures in baseline-first order")
    parser.add_argument("--labels", nargs="+", help="labels matching captures (default: A, B, C, …)")
    parser.add_argument("--switch-at", type=parse_switches, default=[], help="comma-separated switch times in seconds")
    parser.add_argument("--window-ms", type=float, default=100.0, help="half-width of each switch window")
    parser.add_argument("--json", type=Path, help="also write the complete report as JSON")
    parser.add_argument("--format", choices=("text", "json"), default="text")
    args = parser.parse_args(argv)
    try:
        report = analyze(args.captures, args.labels, args.switch_at, args.window_ms)
        if args.json:
            args.json.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        if args.format == "json":
            print(json.dumps(report, ensure_ascii=False, indent=2))
        else:
            print(render_text(report))
        return 0
    except (AnalysisError, OSError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
