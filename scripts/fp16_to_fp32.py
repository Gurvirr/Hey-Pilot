"""Up-convert fp16 ONNX models to fp32 so they run correctly on the CUDA EP.

The fp16 Parakeet model is correct on CPU but overflows on the plain CUDA
execution provider. Casting all fp16 tensors/types back to fp32 yields a model
that runs correctly AND fast on the GPU. Large tensors are saved as external
data (ONNX has a 2 GB protobuf limit).

Usage: python scripts/fp16_to_fp32.py <src_dir> <dst_dir>
"""
import os
import sys
import numpy as np
import onnx
from onnx import TensorProto, numpy_helper, AttributeProto


def fix_tensor(t):
    if t.data_type == TensorProto.FLOAT16:
        arr = numpy_helper.to_array(t).astype(np.float32)
        t.CopyFrom(numpy_helper.from_array(arr, t.name))


def walk(graph):
    for init in graph.initializer:
        fix_tensor(init)
    for node in graph.node:
        for attr in node.attribute:
            if attr.name == "to" and attr.type == AttributeProto.INT and attr.i == TensorProto.FLOAT16:
                attr.i = TensorProto.FLOAT
            if attr.type == AttributeProto.TENSOR:
                fix_tensor(attr.t)
            if attr.type == AttributeProto.TENSORS:
                for t in attr.tensors:
                    fix_tensor(t)
            if attr.type == AttributeProto.GRAPH:
                walk(attr.g)
            if attr.type == AttributeProto.GRAPHS:
                for sg in attr.graphs:
                    walk(sg)
    for vi in list(graph.input) + list(graph.output) + list(graph.value_info):
        tt = vi.type.tensor_type
        if tt.elem_type == TensorProto.FLOAT16:
            tt.elem_type = TensorProto.FLOAT


def convert(src, dst):
    m = onnx.load(src, load_external_data=True)
    walk(m.graph)
    onnx.save_model(m, dst, save_as_external_data=True,
                    all_tensors_to_one_file=True,
                    location=os.path.basename(dst) + ".data")
    print("saved", dst)


def main():
    src_dir, dst_dir = sys.argv[1], sys.argv[2]
    os.makedirs(dst_dir, exist_ok=True)
    for base in ("encoder", "decoder", "joiner"):
        convert(os.path.join(src_dir, base + ".fp16.onnx"),
                os.path.join(dst_dir, base + ".onnx"))
    # copy tokens
    import shutil
    shutil.copy(os.path.join(src_dir, "tokens.txt"), os.path.join(dst_dir, "tokens.txt"))
    print("done")


if __name__ == "__main__":
    main()
