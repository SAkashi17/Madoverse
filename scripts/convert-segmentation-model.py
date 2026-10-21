#!/usr/bin/env python3
"""Converts the CSAIL ADE20K scene-parsing model MobileNetV2dilated + C1_deepsup (PyTorch,
BSD-3-Clause, https://github.com/CSAILVision/semantic-segmentation-pytorch) to ONNX for OpenCV DNN,
with the Python standard library only (no PyTorch, no NumPy).

The checkpoints use PyTorch's legacy serialisation (a sequence of pickles followed by raw tensor
storage). They are read with a restricted unpickler that resolves nothing but an OrderedDict and
PyTorch's tensor-rebuild call (mapped to plain data here), so a checkpoint cannot run code.
BatchNorm layers are folded into the convolutions; the graph is Conv / Clip(0, 6) / Relu / Add
only (opset 10), ending in the class logits at 1/8 resolution (softmax and upsampling are done by
the caller). Input: RGB in [0, 1], normalised with the ImageNet mean and standard deviation.

Usage: convert-segmentation-model.py ENCODER.pth DECODER.pth OUTPUT.onnx [--keys]
"""
import collections
import io
import math
import pickle
import struct
import sys
from array import array

# ---- restricted reading of a legacy PyTorch checkpoint ------------------------------------------


class _Storage:
    def __init__(self, kind, key, count):
        self.kind, self.key, self.count, self.data = kind, key, count, None


class _Tensor:
    def __init__(self, storage, offset, shape, stride):
        self.storage, self.offset, self.shape, self.stride = storage, offset, tuple(shape), tuple(stride)

    def values(self):
        n = 1
        for s in self.shape:
            n *= s
        expected, step = [], 1
        for s in reversed(self.shape):
            expected.insert(0, step)
            step *= s
        if n and tuple(self.stride) != tuple(expected):
            raise ValueError("non-contiguous tensor")
        return self.storage.data[self.offset:self.offset + n]


class _StorageType:
    def __init__(self, name):
        self.name = name


def _rebuild_tensor_v2(storage, offset, size, stride, requires_grad=False, hooks=None, *rest):
    return _Tensor(storage, offset, size, stride)


class _Restricted(pickle.Unpickler):
    def __init__(self, f, storages):
        super().__init__(f)
        self.storages = storages

    def find_class(self, module, name):
        if (module, name) == ("collections", "OrderedDict"):
            return collections.OrderedDict
        if (module, name) in (("torch._utils", "_rebuild_tensor_v2"), ("torch._utils", "_rebuild_tensor")):
            return _rebuild_tensor_v2
        if module == "torch" and name in ("FloatStorage", "LongStorage"):
            return _StorageType(name)
        raise pickle.UnpicklingError(f"refused to load {module}.{name}")

    def persistent_load(self, pid):
        if not (isinstance(pid, tuple) and pid and pid[0] == "storage"):
            raise pickle.UnpicklingError("unexpected persistent id")
        kind, key, _location, count = pid[1], pid[2], pid[3], pid[4]
        if key not in self.storages:
            self.storages[key] = _Storage(kind.name, key, count)
        return self.storages[key]


def load_state_dict(path):
    with open(path, "rb") as f:
        storages = {}
        magic = _Restricted(f, storages).load()
        if magic != 0x1950A86A20F9469CFC6C:
            raise ValueError(f"{path}: not a legacy PyTorch checkpoint")
        if _Restricted(f, storages).load() != 1001:
            raise ValueError(f"{path}: unsupported protocol")
        _Restricted(f, storages).load()  # system information
        state = _Restricted(f, storages).load()
        keys = _Restricted(f, storages).load()
        for key in keys:
            s = storages[key]
            (count,) = struct.unpack("<q", f.read(8))
            if count != s.count:
                raise ValueError(f"storage {key}: {count} elements, expected {s.count}")
            if s.kind == "FloatStorage":
                s.data = array("f")
                s.data.frombytes(f.read(4 * count))
            else:
                s.data = array("q")
                s.data.frombytes(f.read(8 * count))
            if sys.byteorder != "little":
                s.data.byteswap()
        if f.read(1):
            raise ValueError(f"{path}: trailing data")
    return {k.replace("module.", "", 1): v for k, v in state.items()}


# ---- ONNX protobuf writing --------------------------------------------------------------------


def _varint(n):
    out = bytearray()
    n &= (1 << 64) - 1
    while True:
        b = n & 0x7F
        n >>= 7
        out.append(b | (0x80 if n else 0))
        if not n:
            return bytes(out)


def _key(field, wire):
    return _varint((field << 3) | wire)


def _int(field, n):
    return _key(field, 0) + _varint(n)


def _bytes(field, data):
    if isinstance(data, str):
        data = data.encode()
    return _key(field, 2) + _varint(len(data)) + data


def _float(field, x):
    return _key(field, 5) + struct.pack("<f", x)


def attribute(name, value):
    a = _bytes(1, name)
    if isinstance(value, float):
        return a + _float(2, value) + _int(20, 1)
    if isinstance(value, int):
        return a + _int(3, value) + _int(20, 2)
    return a + b"".join(_int(8, v) for v in value) + _int(20, 7)  # INTS


def node(op, inputs, outputs, name, **attrs):
    n = b"".join(_bytes(1, i) for i in inputs) + b"".join(_bytes(2, o) for o in outputs) + _bytes(3, name) + _bytes(4, op)
    return n + b"".join(_bytes(5, attribute(k, v)) for k, v in attrs.items())


def tensor(name, dims, values):
    raw = array("f", values)
    if sys.byteorder != "little":
        raw.byteswap()
    return b"".join(_int(1, d) for d in dims) + _int(2, 1) + _bytes(8, name) + _bytes(9, raw.tobytes())


def value_info(name, dims):
    shape = b"".join(_bytes(1, _int(1, d) if isinstance(d, int) else _bytes(2, d)) for d in dims)
    return _bytes(1, name) + _bytes(2, _bytes(1, _int(1, 1) + _bytes(2, shape)))


# ---- the network -------------------------------------------------------------------------------


class Graph:
    def __init__(self, state):
        self.state, self.nodes, self.inits, self.count = state, [], [], 0

    def fresh(self, stem):
        self.count += 1
        return f"{stem}_{self.count}"

    def conv_bn(self, x, conv, bn, stride, pad, dilation, groups, act):
        """Conv (no bias) + BatchNorm folded, then Clip(0, 6), Relu or nothing."""
        w = self.state[conv + ".weight"]
        o, i, kh, kw = w.shape
        wv = w.values()
        if bn:
            g, b = self.state[bn + ".weight"].values(), self.state[bn + ".bias"].values()
            mean, var = self.state[bn + ".running_mean"].values(), self.state[bn + ".running_var"].values()
            scale = [g[c] / math.sqrt(var[c] + 1e-5) for c in range(o)]
            per = i * kh * kw
            weights = [wv[c * per + k] * scale[c] for c in range(o) for k in range(per)]
            bias = [b[c] - mean[c] * scale[c] for c in range(o)]
        else:
            weights = list(wv)
            bias = list(self.state[conv + ".bias"].values()) if conv + ".bias" in self.state else [0.0] * o
        wn, bname, y = self.fresh(conv + ".w"), self.fresh(conv + ".b"), self.fresh(conv)
        self.inits.append(tensor(wn, [o, i, kh, kw], weights))
        self.inits.append(tensor(bname, [o], bias))
        self.nodes.append(node("Conv", [x, wn, bname], [y], self.fresh("conv"), kernel_shape=[kh, kw], strides=[stride, stride],
                               pads=[pad, pad, pad, pad], dilations=[dilation, dilation], group=groups))
        if act == "relu6":
            z = self.fresh("relu6")
            self.nodes.append(node("Clip", [y], [z], self.fresh("clip"), min=0.0, max=6.0))
            return z
        if act == "relu":
            z = self.fresh("relu")
            self.nodes.append(node("Relu", [y], [z], self.fresh("relu")))
            return z
        return y

    def add(self, a, b):
        y = self.fresh("add")
        self.nodes.append(node("Add", [a, b], [y], self.fresh("add")))
        return y


def build(encoder, decoder):
    g = Graph({**{"encoder." + k: v for k, v in encoder.items()}, **{"decoder." + k: v for k, v in decoder.items()}})
    # MobileNetV2 (t, c, n, s) with the last two stages dilated (dilate_scale 8): output stride 8.
    setting = [(1, 16, 1, 1), (6, 24, 2, 2), (6, 32, 3, 2), (6, 64, 4, 2), (6, 96, 3, 1), (6, 160, 3, 2), (6, 320, 1, 1)]
    x = g.conv_bn("input", "encoder.features.0.0", "encoder.features.0.1", 2, 1, 1, 1, "relu6")
    index, inp = 1, 32
    for t, c, n, s in setting:
        for k in range(n):
            stride = s if k == 0 else 1
            residual = stride == 1 and inp == c
            # features 7..13 dilate by 2, 14..17 by 4; a strided 3x3 conv loses its stride and
            # takes half the dilation (the CSAIL _nostride_dilate rule).
            dilate = 2 if 7 <= index < 14 else 4 if index >= 14 else 1
            if dilate > 1 and stride == 2:
                stride, dil = 1, dilate // 2
            else:
                dil = dilate
            p = f"encoder.features.{index}.conv"
            hidden = inp * t
            if t == 1:
                y = g.conv_bn(x, p + ".0", p + ".1", stride, dil, dil, hidden, "relu6")
                y = g.conv_bn(y, p + ".3", p + ".4", 1, 0, 1, 1, None)
            else:
                y = g.conv_bn(x, p + ".0", p + ".1", 1, 0, 1, 1, "relu6")
                y = g.conv_bn(y, p + ".3", p + ".4", stride, dil, dil, hidden, "relu6")
                y = g.conv_bn(y, p + ".6", p + ".7", 1, 0, 1, 1, None)
            x = g.add(x, y) if residual else y
            inp, index = c, index + 1
    x = g.conv_bn(x, "decoder.cbr.0", "decoder.cbr.1", 1, 1, 1, 1, "relu")
    logits = g.conv_bn(x, "decoder.conv_last", None, 1, 0, 1, 1, None)
    g.nodes.append(node("Identity", [logits], ["logits"], "output"))
    graph = b"".join(_bytes(1, n) for n in g.nodes) + _bytes(2, "ade20k_mobilenetv2dilated_c1")
    graph += b"".join(_bytes(5, t) for t in g.inits)
    graph += _bytes(11, value_info("input", [1, 3, "height", "width"])) + _bytes(12, value_info("logits", [1, 150, "h8", "w8"]))
    model = _int(1, 6) + _bytes(2, "madoverse convert-segmentation-model.py") + _bytes(7, graph) + _bytes(8, _bytes(1, "") + _int(2, 10))
    return model


def main(argv):
    if len(argv) < 4:
        sys.exit(__doc__)
    encoder, decoder = load_state_dict(argv[1]), load_state_dict(argv[2])
    if "--keys" in argv:
        for name, t in list(encoder.items()) + list(decoder.items()):
            print(name, getattr(t, "shape", t))
        return
    with open(argv[3], "wb") as f:
        f.write(build(encoder, decoder))


if __name__ == "__main__":
    main(sys.argv)
