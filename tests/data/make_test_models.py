"""Makes the two tiny stand-in models the ML tests run (python with the onnx package):

subject_test.onnx  input_image [1,3,64,64]  -> output_image [1,1,64,64]: 12 * (mean of the channels) - 6, a logit that's
                   high where the picture is bright, as BiRefNet's output is high over the subject.
depth_test.onnx    pixel_values [1,3,h,w]   -> predicted_depth [1,h,w]: the mean of the channels, so brighter is nearer,
                   with the sizes left open as Depth Anything's are.
"""
import onnx
from onnx import TensorProto, helper

def save(graph, name):
    model = helper.make_model(graph, opset_imports=[helper.make_opsetid("", 17)], producer_name="compositor-tests")
    model.ir_version = 8
    onnx.checker.check_model(model)
    onnx.save(model, name)

scale = helper.make_tensor("scale", TensorProto.FLOAT, [], [12.0])
shift = helper.make_tensor("shift", TensorProto.FLOAT, [], [6.0])
save(helper.make_graph(
    [helper.make_node("ReduceMean", ["input_image"], ["mean"], axes=[1], keepdims=1),
     helper.make_node("Mul", ["mean", "scale"], ["scaled"]),
     helper.make_node("Sub", ["scaled", "shift"], ["output_image"])],
    "subject", [helper.make_tensor_value_info("input_image", TensorProto.FLOAT, [1, 3, 64, 64])],
    [helper.make_tensor_value_info("output_image", TensorProto.FLOAT, [1, 1, 64, 64])], [scale, shift]), "subject_test.onnx")

save(helper.make_graph(
    [helper.make_node("ReduceMean", ["pixel_values"], ["predicted_depth"], axes=[1], keepdims=0)],
    "depth", [helper.make_tensor_value_info("pixel_values", TensorProto.FLOAT, [1, 3, "h", "w"])],
    [helper.make_tensor_value_info("predicted_depth", TensorProto.FLOAT, [1, "h", "w"])]), "depth_test.onnx")
