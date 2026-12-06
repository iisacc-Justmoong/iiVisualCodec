"""Exercise the local model API on owned synthetic pixels without opening an app."""
from pathlib import Path
import sys
import iivisualcodec as visual


def descriptor(graph, weights, input_blob, output_blob, side, input_scaling, output_scaling):
    model = visual.NcnnMaskModel()
    model.parameters = Path(graph)
    model.weights = Path(weights)
    model.input_blob = input_blob
    model.output_blob = output_blob
    model.input_width = side
    model.input_height = side
    model.mean = [0.485, 0.456, 0.406]
    model.standard_deviation = [0.229, 0.224, 0.225]
    model.input_scaling = input_scaling
    model.output_scaling = output_scaling
    model.threads = 1
    return model


def main():
    subject_graph, subject_weights, sky_graph, sky_weights = sys.argv[1:]
    pixels = bytes([45, 110, 210, 0, 220, 55, 35, 255] * 16)
    image = visual.Image(8, 4, pixels)
    subject = visual.SubjectSegmentationNcnn(descriptor(subject_graph, subject_weights, "in0", "out0", 320,
        visual.NcnnInputScaling.maximum_channel, visual.NcnnOutputScaling.observed_range))
    sky = visual.SkySegmentationNcnn(descriptor(sky_graph, sky_weights, "input.1", "1959", 384,
        visual.NcnnInputScaling.byte_range, visual.NcnnOutputScaling.unit_interval))
    for backend in (subject, sky):
        result = backend.execute(image)
        assert result.width == 8 and result.height == 4 and len(result.values) == 32
        assert all(result.values[i] == 0 for i in range(0, 32, 2))
        try:
            backend.execute(image, model_bytes=1)
        except ValueError:
            pass
        else:
            raise AssertionError("The Python API ignored its model budget")
    assert image.rgba == pixels


if __name__ == "__main__":
    main()
