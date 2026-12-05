import struct

import numpy as np


def parse_icc(path):
    raw = path.read_bytes()
    tags = {}
    for i in range(struct.unpack_from(">I", raw, 128)[0]):
        name, offset, size = struct.unpack_from(">4sII", raw, 132 + 12 * i)
        tags[name.decode()] = raw[offset : offset + size]

    def fixed(tag, n):
        return np.array(struct.unpack_from(">" + "i" * n, tags[tag], 8)) / 65536

    adaptation = fixed("chad", 9).reshape(3, 3)
    native = np.linalg.solve(
        adaptation, np.array([fixed(t, 3) for t in ("rXYZ", "gXYZ", "bXYZ")]).T
    )
    return dict(
        native_matrix=native.tolist(),
        xy=(native[:2] / native.sum(axis=0)).T.tolist(),
        pcs_white=fixed("wtpt", 3).tolist(),
        chad=adaptation.tolist(),
        gamma=[
            struct.unpack_from(">i", tags[t], 12)[0] / 65536
            for t in ("rTRC", "gTRC", "bTRC")
        ],
        luminance=fixed("lumi", 3).tolist(),
    )
