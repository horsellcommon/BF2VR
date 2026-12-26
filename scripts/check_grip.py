"""Check private desktop GripGeometry captures for a shared E-11 grip frame."""
import csv
import sys
from pathlib import Path

import numpy as np


def inspect(folder):
    with (folder / "draws.csv").open() as stream:
        parts = [r for r in csv.DictReader(stream) if r["part"] in ("weapon","candidate")]
    if not parts:
        print(folder.name, "no matching weapon geometry")
    for row in parts:
        try:
            analyze(folder, row)
        except (ValueError, IndexError, KeyError, OSError, StopIteration) as exc:
            print(folder.name, row["count"], "review", str(exc))


def analyze(folder, row):

    def data(key):
        return (folder / f"buffer-{key}.bin").read_bytes()

    def slot(field, index):
        entry = next(s for s in row[field].split() if s.split(":")[0] == str(index))
        _, key, first, *_ = map(int, entry.split(":"))
        return np.frombuffer(data(key), "<f4").reshape(-1, 4)[first:]

    stride = int(row["stride"])
    dtype = {57: "<u2", 42: "<u4"}[int(row["indexFormat"])]
    start = int(row["indexOffset"]) + int(row["start"]) * np.dtype(dtype).itemsize
    ids = np.unique(np.frombuffer(data(row["ib"]), dtype, int(row["count"]), start))
    vertices = data(row["vb"])
    offset = int(row["offset"])
    size = (len(vertices) - offset) // stride
    xyz = np.ndarray((size, 3), "<f2", vertices, offset, (stride, 2))[ids].astype(float)
    bones = np.ndarray((size, 4), "<u2", vertices, offset + 8, (stride, 2))[ids]
    if not np.isfinite(xyz).all() or np.max(np.abs(xyz)) > 5:
        raise ValueError("unexpected position encoding")
    rigid = (bones == bones[:, :1]).all(axis=1)
    # Check for actual handle support around the measured model-space anchor.
    region = rigid & (np.abs(xyz - [0, -.035, -.030]) < [.035, .045, .036]).all(axis=1)
    if not region.any():
        raise ValueError("no rigid geometry near expected grip")
    values, counts = np.unique(bones[region, 0], return_counts=True)
    bone = int(values[counts.argmax()])
    handle = xyz[region & (bones[:, 0] == bone)]
    base = int(slot("resources", 0).view("<u4")[12, 0]) + 3 * bone
    transform = slot("resources", 2)[base:base + 3]
    view = slot("constants", 2)[2:5]
    frame = view @ np.vstack([transform, [0, 0, 0, 1]])
    grip = frame @ [0, -.035, -.030, 1]
    aligned = np.min(frame.diagonal() * [-1, 1, -1]) > .90
    near = np.linalg.norm(grip - [.116, -.155, -.308]) < .10
    supported = len(handle) >= 12 and np.ptp(handle[:, 1]) > .03
    shared = bone == 6 and aligned and near and supported
    print(folder.name, row["count"], "bone", bone, "samples", len(handle),
          "grip cm", np.round(grip * 100, 1), "shared candidate" if shared else "review")


if __name__ == "__main__":
    for path in sys.argv[1:]:
        for folder in sorted(Path(path).glob("GripGeometry-*")):
            try:
                inspect(folder)
            except (ValueError, IndexError, KeyError, OSError, StopIteration) as exc:
                print(folder.name, "review", str(exc))
